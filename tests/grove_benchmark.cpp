#include "core/Engine.hpp"
#include "servers/interface/EditorUI.hpp"
#include "servers/rendering/RenderingServer.hpp"
#include <crescendo/Camera.hpp>
#include <crescendo/GroveVegetation.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {
using namespace Crescendo;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

double Percentile(std::vector<double> values, double p) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const double rank = p * static_cast<double>(values.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(std::floor(rank));
    const std::size_t hi = std::min(values.size() - 1, lo + 1);
    const double t = rank - static_cast<double>(lo);
    return values[lo] * (1.0 - t) + values[hi] * t;
}

double ReadStatusKiB(const char* key) {
    std::ifstream input("/proc/self/status");
    std::string line;
    const std::string prefix = std::string(key) + ":";
    while (std::getline(input, line)) {
        if (line.rfind(prefix, 0) != 0) continue;
        std::istringstream stream(line.substr(prefix.size()));
        double kib = 0.0;
        stream >> kib;
        return kib;
    }
    return 0.0;
}

void Fail(const std::string& message) {
    std::cerr << "benchmark error: " << message << '\n';
    std::exit(1);
}

bool ParseInt(const char* text, int& out) {
    char* end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (!end || *end != '\0' || value < 0 || value > 1000000) return false;
    out = static_cast<int>(value);
    return true;
}
} // namespace

int main(int argc, char** argv) {
    fs::path project;
    int instances = 1000;
    int frames = 8;
    bool gpuCulling = true;
    bool windEnabled = true;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--project" && i + 1 < argc) project = argv[++i];
        else if (arg == "--instances" && i + 1 < argc) {
            if (!ParseInt(argv[++i], instances) || instances < 1) Fail("invalid --instances");
        } else if (arg == "--frames" && i + 1 < argc) {
            if (!ParseInt(argv[++i], frames) || frames < 1) Fail("invalid --frames");
        } else if (arg == "--gpu" && i + 1 < argc) {
            const std::string mode = argv[++i];
            if (mode == "1" || mode == "on") gpuCulling = true;
            else if (mode == "0" || mode == "off") gpuCulling = false;
            else Fail("--gpu expects 0 or 1");
        } else if (arg == "--wind" && i + 1 < argc) {
            const std::string mode = argv[++i];
            if (mode == "1" || mode == "on") windEnabled = true;
            else if (mode == "0" || mode == "off") windEnabled = false;
            else Fail("--wind expects 0 or 1");
        } else {
            Fail("usage: crescendo_grove_benchmark --project DIR --instances N [--frames F] [--gpu 0|1] [--wind 0|1]");
        }
    }
    if (project.empty() || !fs::is_regular_file(project / "species.tree"))
        Fail("--project must point at a fixture directory containing species.tree");

    const std::string cacheRoot = (fs::temp_directory_path() /
        ("crescendo-grove-bench-" + std::to_string(Clock::now().time_since_epoch().count()))).string();
    SDL_setenv("XDG_CONFIG_HOME", (cacheRoot + "/config").c_str(), 1);
    SDL_setenv("XDG_CACHE_HOME", (cacheRoot + "/cache").c_str(), 1);

    Engine engine(nullptr, nullptr);
    if (!engine.Initialize("Grove Forest Benchmark", 640, 480, project.lexically_normal().string(),
                           std::make_unique<RenderingServer>(std::make_unique<EditorUI>())))
        Fail("engine did not initialize");
    auto* renderer = dynamic_cast<RenderingServer*>(engine.renderer.get());
    if (!renderer) Fail("no native renderer");
    renderer->SetMSAASamples(VK_SAMPLE_COUNT_1_BIT);
    auto& vegetation = engine.scene.vegetation;
    std::string error;
    if (!vegetation.LoadSpecies("species.tree", &error))
        Fail("could not load benchmark species: " + error);
    vegetation.settings.wind.enabled = windEnabled;
    const std::string speciesPath = vegetation.SpeciesList().front().path;
    const auto& species = vegetation.SpeciesList().front().prepared;
    if (species.variants.empty() || species.variants.front().lods.empty())
        Fail("benchmark species has no prepared LOD");
    uint64_t lod0Triangles = 0;
    for (const auto& mesh : species.variants.front().lods.front().meshes)
        lod0Triangles += mesh.indices.size() / 3;

    const int side = std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(instances)))));
    const double spacing = 4.0;
    const double extent = static_cast<double>(side) * spacing;
    vegetation.settings.cull.gpuCulling = gpuCulling;
    vegetation.settings.cull.maxVisibleInstances = std::min<std::size_t>(instances, Grove::MaxGroveInstances);
    vegetation.settings.cull.maxShadowInstances = std::min<std::size_t>(instances, Grove::MaxGroveInstances);
    vegetation.settings.cull.maxDistance = extent * 2.5 + 200.0;
    vegetation.settings.cull.shadowDistance = std::min(180.0, extent * 0.75 + 40.0);
    vegetation.settings.cull.lodDistances = {40.0, 120.0};
    vegetation.settings.cull.crossfadeMeters = 4.0;
    vegetation.settings.cull.castShadows = true;
    vegetation.settings.impostorDistance = 0.0;
    const int variantCount = static_cast<int>(species.variants.size());
    std::vector<Grove::Placement> placements;
    placements.reserve(static_cast<std::size_t>(instances));
    for (int i = 0; i < instances; ++i) {
        Grove::Placement placement;
        placement.id = "bench_" + std::to_string(i);
        placement.species = speciesPath;
        placement.variant = static_cast<uint32_t>(i % variantCount);
        const double x = (static_cast<double>(i % side) - static_cast<double>(side - 1) * 0.5) * spacing;
        const double y = (static_cast<double>(i / side) - static_cast<double>(side - 1) * 0.5) * spacing;
        placement.position = {x, y, 0.0};
        placement.yawDegrees = static_cast<float>((i * 137) % 360);
        placement.scale = 0.9f + static_cast<float>(i % 7) * 0.03f;
        placement.tint = glm::vec4(0.9f + static_cast<float>(i % 5) * 0.025f,
                                   0.95f, 0.85f + static_cast<float>(i % 3) * 0.05f, 1.0f);
        placement.windPhase = static_cast<float>(i % 17) * 0.37f;
        placements.push_back(std::move(placement));
    }
    if (!vegetation.AddPlacements(std::move(placements), &error))
        Fail("could not add benchmark placements: " + error);
    if (!vegetation.RebuildCells(&error)) Fail("could not rebuild benchmark cells: " + error);

    Camera* camera = renderer->GetMainCamera();
    if (!camera) Fail("no camera");
    const double cameraDistance = std::max(36.0, extent * 0.55);
    camera->Position = {0.0, -cameraDistance, std::max(6.0, cameraDistance * 0.08)};
    camera->fov = 70.0f;
    camera->nearClip = 0.3f;
    camera->farClip = static_cast<float>(extent * 4.0 + 500.0);
    camera->LookAt({0.0, 0.0, 2.0});

    const double aspect = 640.0 / 480.0;
    const auto projection = glm::perspective(glm::radians(static_cast<double>(camera->fov)), aspect,
        static_cast<double>(camera->farClip), static_cast<double>(camera->nearClip));
    const auto viewMatrix = glm::lookAt(camera->Position,
        camera->Position + glm::dvec3(camera->Front), glm::dvec3(camera->Up));
    Grove::SelectionView selectionView;
    selectionView.cameraPosition = camera->Position;
    selectionView.frustum = Grove::Frustum::FromViewProjection(glm::dmat4(projection * viewMatrix));
    Grove::CullState cullState;

    const double rssBefore = ReadStatusKiB("VmRSS") / 1024.0;
    engine.Render(); // Warm pipelines, descriptors, and the first frame-slot uploads.
    const int actualFrames = instances >= 50000 ? std::max(1, std::min(frames, 3)) : frames;
    std::vector<double> frameMs;
    std::vector<double> cpuSelectionMs;
    frameMs.reserve(static_cast<std::size_t>(actualFrames));
    cpuSelectionMs.reserve(static_cast<std::size_t>(actualFrames));
    Grove::RenderStats stats{};
    for (int frame = 0; frame < actualFrames; ++frame) {
        const auto cpuStart = Clock::now();
        const auto selection = vegetation.Select(selectionView, &cullState);
        const auto cpuEnd = Clock::now();
        cpuSelectionMs.push_back(std::chrono::duration<double, std::milli>(cpuEnd - cpuStart).count());
        if (selection.visible.size() > vegetation.settings.cull.maxVisibleInstances)
            Fail("selection exceeded budget");
        const auto renderStart = Clock::now();
        engine.Render();
        const auto renderEnd = Clock::now();
        frameMs.push_back(std::chrono::duration<double, std::milli>(renderEnd - renderStart).count());
        stats = renderer->GetGroveStats();
    }
    const double rssAfter = ReadStatusKiB("VmRSS") / 1024.0;
    const double peakRss = ReadStatusKiB("VmHWM") / 1024.0;

    std::cout << std::fixed << std::setprecision(3);
    std::cout << "{\"instances\":" << instances
              << ",\"lod0_triangles\":" << lod0Triangles
              << ",\"gpu_culling\":" << (gpuCulling ? "true" : "false")
              << ",\"frames\":" << actualFrames
              << ",\"visible_instances\":" << stats.visibleInstances
              << ",\"shadow_instances\":" << stats.shadowInstances
              << ",\"visible_before_budget\":" << stats.culling.visibleBeforeBudget
              << ",\"dropped_visible\":" << stats.culling.droppedVisible
              << ",\"visible_lods\":[" << stats.culling.visibleLods[0] << ','
              << stats.culling.visibleLods[1] << ',' << stats.culling.visibleLods[2] << ']'
              << ",\"visible_crossfade\":" << stats.culling.visibleCrossfade
              << ",\"visible_impostors\":" << stats.culling.visibleImpostors
              << ",\"visible_draws\":" << stats.visibleDraws
              << ",\"shadow_draws\":" << stats.shadowDraws
              << ",\"gpu_cull_dispatches\":" << stats.gpuCullDispatches
              << ",\"gpu_cull_finalize_dispatches\":" << stats.gpuCullFinalizeDispatches
              << ",\"gpu_cull_draws\":" << stats.gpuCullDraws
              << ",\"gpu_cull_fallback\":" << (stats.gpuCullFallback ? "true" : "false")
              << ",\"uploaded_visible_bytes\":" << stats.uploadedVisibleBytes
              << ",\"uploaded_shadow_bytes\":" << stats.uploadedShadowBytes
              << ",\"cpu_select_ms_p50\":" << Percentile(cpuSelectionMs, 0.50)
              << ",\"cpu_select_ms_p95\":" << Percentile(cpuSelectionMs, 0.95)
              << ",\"frame_ms_p50\":" << Percentile(frameMs, 0.50)
              << ",\"frame_ms_p95\":" << Percentile(frameMs, 0.95)
              << ",\"frame_ms_p99\":" << Percentile(frameMs, 0.99)
              << ",\"rss_before_mb\":" << rssBefore
              << ",\"rss_after_mb\":" << rssAfter
              << ",\"peak_rss_mb\":" << peakRss
              << "}\n";
    engine.Shutdown();
    return 0;
}

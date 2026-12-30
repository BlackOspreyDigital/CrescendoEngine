#include "core/Engine.hpp"
#include "servers/interface/EditorUI.hpp"
#include "servers/rendering/RenderingServer.hpp"
#include <crescendo/Camera.hpp>
#include <crescendo/GroveVegetation.hpp>
#include <SDL2/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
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

bool ParseBool(const std::string& text) {
    return text == "1" || text == "on" || text == "true";
}

struct Options {
    fs::path project;
    int instances = 1000;
    int frames = 12;
    int warmup = 2;
    bool gpuCulling = true;
    bool resident = false;
    bool hiZ = false;
    int width = 640;
    int height = 480;
    int msaa = 1;
    bool windEnabled = true;
    bool vsync = false;
    double windTime = -1.0;
    std::string scenario = "stationary";
    std::string layout = "dense";
    std::string scene;
};

struct Pose {
    glm::dvec3 position{0.0};
    glm::dvec3 target{0.0};
};

Pose ScenarioPose(const Options& options, int frame, double extentX, double extentY,
                  double cameraDistance, bool roadside) {
    const double time = static_cast<double>(frame) / 60.0;
    const double speed = options.scenario == "traverse100" ? 100.0 / 3.6 :
        options.scenario == "traverse200" ? 200.0 / 3.6 :
        options.scenario == "traverse300" ? 300.0 / 3.6 :
        options.scenario == "slow" ? 5.0 : 0.0;
    if (options.scenario == "rotation") {
        const double angle = time * glm::radians(120.0);
        if (roadside) {
            return {{0.0, 0.0, 10.0},
                    {std::cos(angle) * std::min(extentX * 0.25, 120.0),
                     std::sin(angle) * std::min(extentX * 0.25, 120.0), 2.0}};
        }
        return {{0.0, -cameraDistance, std::max(6.0, cameraDistance * 0.08)},
                {std::cos(angle) * std::min(extentX * 0.25, 120.0),
                 std::sin(angle) * std::min(extentY * 0.25, 120.0), 2.0}};
    }
    if (options.scenario == "teleport") {
        const int phase = (frame / 4) % 4;
        if (roadside) {
            const double xs[4] = {-extentX * 0.45, extentX * 0.10, -extentX * 0.10, extentX * 0.45};
            const double x = xs[phase];
            return {{x, 0.0, 2.5}, {x + std::min(extentX * 0.20, 120.0), 0.0, 2.0}};
        }
        const double half = extentX * 0.5;
        if (phase == 0) return {{0.0, -cameraDistance, std::max(6.0, cameraDistance * 0.08)}, {0.0, 0.0, 2.0}};
        if (phase == 1) return {{-half, 0.0, 3.0}, {0.0, 0.0, 2.0}};
        if (phase == 2) return {{half, 0.0, 3.0}, {0.0, 0.0, 2.0}};
        return {{0.0, extentY * 0.5, std::max(6.0, cameraDistance * 0.25)}, {0.0, 0.0, 2.0}};
    }
    if (speed > 0.0 || options.scenario == "dense" || options.scenario == "sparse") {
        if (roadside) {
            const double start = -extentX * 0.5;
            const double x = start + std::max(speed, options.scenario == "sparse" ? 0.0 : 0.0) * time;
            return {{x, 0.0, 2.5}, {x + std::min(extentX * 0.2, 100.0), 0.0, 2.0}};
        }
        const double start = -extentX * 0.5;
        const double x = start + speed * time;
        return {{x, 0.0, 3.0}, {x + std::min(extentX * 0.2, 120.0), 0.0, 2.0}};
    }
    if (roadside) {
        return {{-extentX * 0.5, 0.0, 3.0}, {std::min(extentX * 0.2, 120.0), 0.0, 2.0}};
    }
    const double height = std::max(6.0, cameraDistance * 0.08);
    if (options.scenario == "shadow") {
        return {{0.0, -cameraDistance * 0.75, height}, {0.0, 0.0, 2.0}};
    }
    return {{0.0, -cameraDistance, height}, {0.0, 0.0, 2.0}};
}
} // namespace

int main(int argc, char** argv) {
    Options options;
    bool layoutExplicit = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--project" && i + 1 < argc) options.project = argv[++i];
        else if (arg == "--instances" && i + 1 < argc) {
            if (!ParseInt(argv[++i], options.instances) || options.instances < 1) Fail("invalid --instances");
        } else if (arg == "--frames" && i + 1 < argc) {
            if (!ParseInt(argv[++i], options.frames) || options.frames < 1) Fail("invalid --frames");
        } else if (arg == "--warmup" && i + 1 < argc) {
            if (!ParseInt(argv[++i], options.warmup)) Fail("invalid --warmup");
        } else if (arg == "--gpu" && i + 1 < argc) {
            const std::string mode = argv[++i];
            if (mode == "1" || mode == "on" || mode == "true") options.gpuCulling = true;
            else if (mode == "0" || mode == "off" || mode == "false") options.gpuCulling = false;
            else Fail("--gpu expects 0 or 1");
        } else if (arg == "--resident" && i + 1 < argc) {
            const std::string mode = argv[++i];
            if (mode == "1" || mode == "on" || mode == "true") options.resident = true;
            else if (mode == "0" || mode == "off" || mode == "false") options.resident = false;
            else Fail("--resident expects 0 or 1");
        } else if (arg == "--hiz" && i + 1 < argc) {
            const std::string mode = argv[++i];
            if (mode == "1" || mode == "on" || mode == "true") options.hiZ = true;
            else if (mode == "0" || mode == "off" || mode == "false") options.hiZ = false;
            else Fail("--hiz expects 0 or 1");
        } else if (arg == "--width" && i + 1 < argc) {
            if (!ParseInt(argv[++i], options.width) || options.width < 64) Fail("invalid --width");
        } else if (arg == "--height" && i + 1 < argc) {
            if (!ParseInt(argv[++i], options.height) || options.height < 64) Fail("invalid --height");
        } else if (arg == "--msaa" && i + 1 < argc) {
            if (!ParseInt(argv[++i], options.msaa) ||
                (options.msaa != 1 && options.msaa != 2 && options.msaa != 4 && options.msaa != 8))
                Fail("invalid --msaa");
        } else if (arg == "--wind" && i + 1 < argc) {
            options.windEnabled = ParseBool(argv[++i]);
        } else if (arg == "--vsync" && i + 1 < argc) {
            options.vsync = ParseBool(argv[++i]);
        } else if (arg == "--wind-time" && i + 1 < argc) {
            try {
                const std::string value = argv[++i];
                std::size_t parsed = 0;
                options.windTime = std::stod(value, &parsed);
                if (parsed != value.size() || !std::isfinite(options.windTime) || options.windTime < 0.0)
                    Fail("invalid --wind-time");
            } catch (...) {
                Fail("invalid --wind-time");
            }
        } else if (arg == "--scenario" && i + 1 < argc) {
            options.scenario = argv[++i];
        } else if (arg == "--layout" && i + 1 < argc) {
            options.layout = argv[++i];
            layoutExplicit = true;
        } else if (arg == "--scene" && i + 1 < argc) {
            options.scene = argv[++i];
        } else {
            Fail("usage: crescendo_grove_benchmark --project DIR --instances N [--frames F] [--warmup W] "
                 "[--gpu 0|1] [--resident 0|1] [--hiz 0|1] [--width W] [--height H] [--msaa 1|2|4|8] "
                 "[--wind 0|1] [--vsync 0|1] [--wind-time SECONDS] "
                 "[--scenario stationary|slow|traverse100|traverse200|traverse300|rotation|teleport|dense|sparse|shadow] "
                 "[--layout dense|roadside] [--scene FILE]");
        }
    }
    if (options.project.empty() || !fs::is_regular_file(options.project / "species.tree"))
        Fail("--project must point at a fixture directory containing species.tree");
    if (options.resident && !options.gpuCulling) Fail("--resident 1 requires GPU culling");
    if (options.hiZ && !options.resident) Fail("--hiz 1 requires --resident 1");
    const std::vector<std::string> scenarios{"stationary", "slow", "traverse100", "traverse200",
        "traverse300", "rotation", "teleport", "dense", "sparse", "shadow"};
    if (std::find(scenarios.begin(), scenarios.end(), options.scenario) == scenarios.end())
        Fail("unknown --scenario");
    if (!layoutExplicit && options.scenario == "sparse") options.layout = "roadside";
    if (options.layout != "dense" && options.layout != "roadside") Fail("unknown --layout");

    const std::string cacheRoot = (fs::temp_directory_path() /
        ("crescendo-grove-bench-" + std::to_string(Clock::now().time_since_epoch().count()))).string();
    SDL_setenv("XDG_CONFIG_HOME", (cacheRoot + "/config").c_str(), 1);
    SDL_setenv("XDG_CACHE_HOME", (cacheRoot + "/cache").c_str(), 1);

    Engine engine(nullptr, nullptr);
    if (!engine.Initialize("Grove Forest Benchmark", options.width, options.height,
                           options.project.lexically_normal().string(),
                           std::make_unique<RenderingServer>(std::make_unique<EditorUI>())))
        Fail("engine did not initialize");
    auto* renderer = dynamic_cast<RenderingServer*>(engine.renderer.get());
    if (!renderer) Fail("no native renderer");
    if (SDL_Window* window = engine.displayServer.get_window()) {
        SDL_SetWindowSize(window, options.width, options.height);
        SDL_PumpEvents();
    }
    renderer->SetMSAASamples(options.msaa == 8 ? VK_SAMPLE_COUNT_8_BIT
        : (options.msaa == 4 ? VK_SAMPLE_COUNT_4_BIT
        : (options.msaa == 2 ? VK_SAMPLE_COUNT_2_BIT : VK_SAMPLE_COUNT_1_BIT)));
    renderer->SetVSyncEnabled(options.vsync);
    if (options.windTime >= 0.0) renderer->SetSimulationTimeOverride(options.windTime);
    if (!options.scene.empty()) {
        if (!engine.OpenProject((options.project / options.scene).string(), options.project.string()))
            Fail("could not open benchmark scene: " + options.scene);
    }
    auto& vegetation = engine.scene.vegetation;
    std::string error;
    if (!vegetation.LoadSpecies("species.tree", &error))
        Fail("could not load benchmark species: " + error);
    vegetation.settings.wind.enabled = options.windEnabled;
    const std::string speciesPath = vegetation.SpeciesList().front().path;
    const auto& species = vegetation.SpeciesList().front().prepared;
    if (species.variants.empty() || species.variants.front().lods.empty())
        Fail("benchmark species has no prepared LOD");
    uint64_t lod0Triangles = 0;
    for (const auto& mesh : species.variants.front().lods.front().meshes)
        lod0Triangles += mesh.indices.size() / 3;

    const bool roadside = options.layout == "roadside";
    const int side = std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(options.instances)))));
    const int rows = 4;
    const int perRow = std::max(1, (options.instances + rows - 1) / rows);
    const double spacing = 4.0;
    const double extentX = roadside ? static_cast<double>(perRow) * spacing
                                    : static_cast<double>(side) * spacing;
    const double extentY = roadside ? static_cast<double>(rows - 1) * 12.0
                                    : static_cast<double>(side) * spacing;
    const int variantCount = static_cast<int>(species.variants.size());
    std::vector<Grove::Placement> placements;
    placements.reserve(static_cast<std::size_t>(options.instances));
    for (int i = 0; i < options.instances; ++i) {
        Grove::Placement placement;
        placement.id = "bench_" + std::to_string(i);
        placement.species = speciesPath;
        placement.variant = static_cast<uint32_t>(i % variantCount);
        if (roadside) {
            const int row = i % rows;
            const int col = i / rows;
            placement.position = {(static_cast<double>(col) - static_cast<double>(perRow - 1) * 0.5) * spacing,
                                  (static_cast<double>(row) - static_cast<double>(rows - 1) * 0.5) * 12.0,
                                  0.0};
        } else {
            placement.position = {(static_cast<double>(i % side) - static_cast<double>(side - 1) * 0.5) * spacing,
                                  (static_cast<double>(i / side) - static_cast<double>(side - 1) * 0.5) * spacing,
                                  0.0};
        }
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

    const uint32_t maxSelection = static_cast<uint32_t>(
        std::min<std::size_t>(static_cast<std::size_t>(options.instances), Grove::MaxGroveInstances));
    // Leave room for off-frustum shadow casters in the bounded resident pool.
    const uint32_t visibleBudget = options.resident
        ? maxSelection
        : (maxSelection > 4096u ? maxSelection - 4096u : maxSelection);
    const double spatialExtent = std::max(extentX, extentY);
    vegetation.settings.cull.gpuCulling = options.gpuCulling;
    vegetation.settings.cull.maxVisibleInstances = visibleBudget;
    vegetation.settings.cull.maxShadowInstances = maxSelection;
    vegetation.settings.cull.maxDistance = roadside ? 900.0 : spatialExtent * 2.5 + 200.0;
    vegetation.settings.cull.shadowDistance = options.scenario == "shadow"
        ? std::max(180.0, spatialExtent * 0.55 + 80.0)
        : std::min(180.0, spatialExtent * 0.75 + 40.0);
    vegetation.settings.cull.lodDistances = {40.0, 120.0};
    vegetation.settings.cull.crossfadeMeters = 4.0;
    vegetation.settings.cull.castShadows = true;
    vegetation.settings.impostorDistance = 0.0;
    vegetation.settings.gpuResident.enabled = options.resident;
    vegetation.settings.gpuResident.gpuDrivenSelection = options.resident;
    vegetation.settings.cull.hiZOcclusion = options.hiZ;
    vegetation.settings.cull.hysteresisMeters = 0.0;
    vegetation.settings.gpuResident.maxResidentInstances = maxSelection;
    vegetation.settings.gpuResident.maxResidentBytes =
        std::max<uint64_t>(1ULL, static_cast<uint64_t>(maxSelection) * 112ULL);

    Camera* camera = renderer->GetMainCamera();
    if (!camera) Fail("no camera");
    const double cameraDistance = std::max(36.0, spatialExtent * 0.55);
    camera->fov = 70.0f;
    camera->nearClip = 0.3f;
    camera->farClip = static_cast<float>(spatialExtent * 4.0 + 500.0);
    if (!roadside && (options.scene == "occluded_scene.json" || options.scene == "partial_scene.json")) {
        const double wallY = -extentY * 0.5 - 2.0;
        const double wallGap = std::max(1.0, cameraDistance - std::abs(wallY));
        const double halfViewWidth = wallGap * std::tan(glm::radians(70.0 * 0.5)) *
            (static_cast<double>(options.width) / options.height);
        for (auto* ent : engine.scene.entities) {
            if (!ent) continue;
            if (ent->targetName == "BenchmarkFullWall") {
                ent->origin.y = wallY;
            } else if (ent->targetName == "BenchmarkPartialWall") {
                ent->origin.y = wallY;
                ent->origin.x = -halfViewWidth * 0.5;
                ent->scale.x = static_cast<float>(halfViewWidth / 26.0);
            }
        }
    }
    const auto applyCamera = [&](int frame) {
        const Pose pose = ScenarioPose(options, frame, extentX, extentY, cameraDistance, roadside);
        camera->Position = pose.position;
        camera->LookAt(pose.target);
    };

    const double rssBefore = ReadStatusKiB("VmRSS") / 1024.0;
    applyCamera(0);
    for (int warmup = 0; warmup < options.warmup; ++warmup) engine.Render();

    std::vector<double> frameMs;
    std::vector<double> completeFrameMs;
    std::vector<double> cpuSelectionMs;
    std::vector<double> cpuPreparationMs;
    std::vector<double> uploadedVisibleBytes;
    std::vector<double> uploadedShadowBytes;
    std::vector<double> uploadedResidentBytes;
    std::vector<double> uploadedSelectionBytes;
    std::vector<double> uploadedBatchParamsBytes;
    std::vector<double> gpuUploadMs;
    std::vector<double> gpuShadowCullMs;
    std::vector<double> gpuShadowFinalizeMs;
    std::vector<double> gpuShadowRenderMs;
    std::vector<double> gpuColorCullMs;
    std::vector<double> gpuColorFinalizeMs;
    std::vector<double> gpuColorRenderMs;
    std::vector<double> gpuOpaqueMs;
    std::vector<double> gpuHiZBuildMs;
    std::vector<double> gpuFrameMs;
    std::vector<double> gpuImpostorMs;
    std::vector<double> gpuTotalMs;
    frameMs.reserve(static_cast<std::size_t>(options.frames));
    Grove::RenderStats stats{};
    for (int frame = 0; frame < options.frames; ++frame) {
        applyCamera(frame);
        const auto renderStart = Clock::now();
        engine.Render();
        const auto renderEnd = Clock::now();
        frameMs.push_back(std::chrono::duration<double, std::milli>(renderEnd - renderStart).count());
        stats = renderer->GetGroveStats();
        completeFrameMs.push_back(stats.completeFrameMs);
        cpuSelectionMs.push_back(stats.lastSelectionMs);
        cpuPreparationMs.push_back(stats.lastPreparationMs);
        uploadedVisibleBytes.push_back(stats.uploadedVisibleBytes);
        uploadedShadowBytes.push_back(stats.uploadedShadowBytes);
        uploadedResidentBytes.push_back(stats.uploadedResidentBytes);
        uploadedSelectionBytes.push_back(stats.uploadedSelectionBytes);
        uploadedBatchParamsBytes.push_back(stats.uploadedGpuBatchParamsBytes);
        gpuUploadMs.push_back(stats.gpuUploadMs);
        gpuShadowCullMs.push_back(stats.gpuShadowCullMs);
        gpuShadowFinalizeMs.push_back(stats.gpuShadowFinalizeMs);
        gpuShadowRenderMs.push_back(stats.gpuShadowRenderMs);
        gpuColorCullMs.push_back(stats.gpuColorCullMs);
        gpuColorFinalizeMs.push_back(stats.gpuColorFinalizeMs);
        gpuColorRenderMs.push_back(stats.gpuColorRenderMs);
        gpuOpaqueMs.push_back(stats.gpuOpaqueMs);
        gpuHiZBuildMs.push_back(stats.gpuHiZBuildMs);
        gpuFrameMs.push_back(stats.gpuFrameMs);
        gpuImpostorMs.push_back(stats.gpuImpostorMs);
        gpuTotalMs.push_back(stats.gpuTotalMs);
    }
    const double rssAfter = ReadStatusKiB("VmRSS") / 1024.0;
    const double peakRss = ReadStatusKiB("VmHWM") / 1024.0;
    const double frameP50 = Percentile(frameMs, 0.50);
    const double spikeThreshold = std::max(frameP50 * 3.0, frameP50 + 2.0);
    uint32_t streamingSpikes = 0;
    double maxFrameMs = 0.0;
    for (double value : frameMs) {
        maxFrameMs = std::max(maxFrameMs, value);
        if (value > spikeThreshold) ++streamingSpikes;
    }

    const auto p50 = [&](const std::vector<double>& values) { return Percentile(values, 0.50); };
    const auto p95 = [&](const std::vector<double>& values) { return Percentile(values, 0.95); };
    const auto maxOf = [&](const std::vector<double>& values) {
        return values.empty() ? 0.0 : *std::max_element(values.begin(), values.end());
    };
    std::cout << std::fixed << std::setprecision(3);
    std::cout << "{\"instances\":" << options.instances
              << ",\"layout\":\"" << options.layout << "\""
              << ",\"scenario\":\"" << options.scenario << "\""
              << ",\"scene\":\"" << options.scene << "\""
              << ",\"lod0_triangles\":" << lod0Triangles
              << ",\"gpu_culling\":" << (options.gpuCulling ? "true" : "false")
              << ",\"resident\":" << (options.resident ? "true" : "false")
              << ",\"hiz\":" << (options.hiZ ? "true" : "false")
              << ",\"hiz_active\":" << (stats.hiZOcclusion ? "true" : "false")
              << ",\"hiz_fallback\":" << (stats.hiZOcclusionFallback ? "true" : "false")
              << ",\"hiz_levels\":" << stats.hiZPyramidLevels
              << ",\"hiz_build_dispatches\":" << stats.hiZBuildDispatches
              << ",\"hiz_culled_candidate_batch_tests\":" << stats.hiZCulledCandidates
              << ",\"width\":" << options.width
              << ",\"height\":" << options.height
              << ",\"msaa\":" << options.msaa
              << ",\"vsync\":" << (options.vsync ? "true" : "false")
              << ",\"wind_time\":" << options.windTime
              << ",\"frames\":" << options.frames
              << ",\"warmup\":" << options.warmup
              << ",\"visible_instances\":" << stats.visibleInstances
              << ",\"gpu_driven_selection\":" << (stats.gpuDrivenSelection ? "true" : "false")
              << ",\"gpu_driven_fallback\":" << (stats.gpuDrivenFallback ? "true" : "false")
              << ",\"gpu_driven_candidates\":" << stats.gpuDrivenCandidates
              << ",\"gpu_driven_batches\":" << stats.gpuDrivenBatches
              << ",\"uploaded_gpu_batch_params_bytes_p50\":" << p50(uploadedBatchParamsBytes)
              << ",\"shadow_instances\":" << stats.shadowInstances
              << ",\"visible_before_budget\":" << stats.culling.visibleBeforeBudget
              << ",\"dropped_visible\":" << stats.culling.droppedVisible
              << ",\"visible_lods\":[" << stats.culling.visibleLods[0] << ','
              << stats.culling.visibleLods[1] << ',' << stats.culling.visibleLods[2] << ']'
              << ",\"visible_crossfade\":" << stats.culling.visibleCrossfade
              << ",\"visible_impostors\":" << stats.culling.visibleImpostors
              << ",\"visible_draws\":" << stats.visibleDraws
              << ",\"shadow_draws\":" << stats.shadowDraws
              << ",\"dispatch_count\":" << stats.gpuCullDispatches
              << ",\"gpu_cull_dispatches\":" << stats.gpuCullDispatches
              << ",\"gpu_cull_finalize_dispatches\":" << stats.gpuCullFinalizeDispatches
              << ",\"gpu_cull_draws\":" << stats.gpuCullDraws
              << ",\"gpu_cull_fallback\":" << (stats.gpuCullFallback ? "true" : "false")
              << ",\"total_resident_instances\":" << stats.residentInstances
              << ",\"resident_capacity\":" << stats.residentCapacity
              << ",\"resident_memory_bytes\":" << stats.residentBytes
              << ",\"resident_backing_bytes\":" << stats.residentBackingBytes
              << ",\"resident_staging_bytes\":" << stats.residentStagingBytes
              << ",\"resident_selection_bytes\":" << stats.residentSelectionBytes
              << ",\"gpu_resident\":" << (stats.gpuResident ? "true" : "false")
              << ",\"gpu_resident_fallback\":" << (stats.gpuResidentFallback ? "true" : "false")
              << ",\"resident_overflow\":" << stats.residentOverflow
              << ",\"resident_evictions\":" << stats.residentEvictions
              << ",\"resident_pending_retirees\":" << stats.residentPendingRetirees
              << ",\"uploaded_visible_bytes_p50\":" << p50(uploadedVisibleBytes)
              << ",\"uploaded_shadow_bytes_p50\":" << p50(uploadedShadowBytes)
              << ",\"uploaded_resident_bytes_p50\":" << p50(uploadedResidentBytes)
              << ",\"uploaded_resident_bytes_max\":" << maxOf(uploadedResidentBytes)
              << ",\"uploaded_selection_bytes_p50\":" << p50(uploadedSelectionBytes)
              << ",\"uploaded_total_bytes_p50\":"
              << p50(uploadedVisibleBytes) + p50(uploadedShadowBytes) +
                 p50(uploadedResidentBytes) + p50(uploadedSelectionBytes)
              << ",\"uploaded_total_bytes_max\":"
              << maxOf(uploadedVisibleBytes) + maxOf(uploadedShadowBytes) +
                 maxOf(uploadedResidentBytes) + maxOf(uploadedSelectionBytes)
              << ",\"cpu_select_ms_p50\":" << p50(cpuSelectionMs)
              << ",\"cpu_select_ms_p95\":" << p95(cpuSelectionMs)
              << ",\"cpu_preparation_ms_p50\":" << p50(cpuPreparationMs)
              << ",\"cpu_preparation_ms_p95\":" << p95(cpuPreparationMs)
              << ",\"frame_ms_p50\":" << frameP50
              << ",\"frame_ms_p95\":" << p95(frameMs)
              << ",\"frame_ms_p99\":" << Percentile(frameMs, 0.99)
              << ",\"max_frame_ms\":" << maxFrameMs
              << ",\"streaming_spikes\":" << streamingSpikes
              << ",\"complete_frame_ms_p50\":" << p50(completeFrameMs)
              << ",\"complete_frame_ms_p95\":" << p95(completeFrameMs)
              << ",\"complete_frame_ms_p99\":" << Percentile(completeFrameMs, 0.99)
              << ",\"gpu_timing_available\":" << (stats.gpuTimingAvailable ? "true" : "false")
              << ",\"gpu_upload_ms_p50\":" << p50(gpuUploadMs)
              << ",\"gpu_shadow_cull_ms_p50\":" << p50(gpuShadowCullMs)
              << ",\"gpu_shadow_finalize_ms_p50\":" << p50(gpuShadowFinalizeMs)
              << ",\"gpu_shadow_render_ms_p50\":" << p50(gpuShadowRenderMs)
              << ",\"gpu_color_cull_ms_p50\":" << p50(gpuColorCullMs)
              << ",\"gpu_color_cull_ms_p95\":" << p95(gpuColorCullMs)
              << ",\"gpu_color_cull_ms_p99\":" << Percentile(gpuColorCullMs, 0.99)
              << ",\"gpu_color_finalize_ms_p50\":" << p50(gpuColorFinalizeMs)
              << ",\"gpu_color_render_ms_p50\":" << p50(gpuColorRenderMs)
              << ",\"gpu_color_render_ms_p95\":" << p95(gpuColorRenderMs)
              << ",\"gpu_color_render_ms_p99\":" << Percentile(gpuColorRenderMs, 0.99)
              << ",\"gpu_opaque_ms_p50\":" << p50(gpuOpaqueMs)
              << ",\"gpu_opaque_ms_p95\":" << p95(gpuOpaqueMs)
              << ",\"gpu_opaque_ms_p99\":" << Percentile(gpuOpaqueMs, 0.99)
              << ",\"gpu_hiz_build_ms_p50\":" << p50(gpuHiZBuildMs)
              << ",\"gpu_hiz_build_ms_p95\":" << p95(gpuHiZBuildMs)
              << ",\"gpu_hiz_build_ms_p99\":" << Percentile(gpuHiZBuildMs, 0.99)
              << ",\"gpu_frame_ms_p50\":" << p50(gpuFrameMs)
              << ",\"gpu_frame_ms_p95\":" << p95(gpuFrameMs)
              << ",\"gpu_frame_ms_p99\":" << Percentile(gpuFrameMs, 0.99)
              << ",\"gpu_impostor_ms_p50\":" << p50(gpuImpostorMs)
              << ",\"gpu_total_ms_p50\":" << p50(gpuTotalMs)
              << ",\"rss_before_mb\":" << rssBefore
              << ",\"rss_after_mb\":" << rssAfter
              << ",\"peak_rss_mb\":" << peakRss
              << "}\n";
    engine.Shutdown();
    return 0;
}

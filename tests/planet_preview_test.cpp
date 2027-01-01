#include "core/Engine.hpp"
#include "modules/voxel/VoxelGenerator.hpp"
#include "modules/voxel/PlanetMeshExtractor.hpp"
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include "scene/components/MeshRendererComponent.hpp"
#include "scene/components/TransformComponent.hpp"
#include "servers/interface/EditorUI.hpp"
#include "servers/rendering/RenderingServer.hpp"

#include <crescendo/Camera.hpp>
#include <crescendo/PlanetCamera.hpp>
#include <crescendo/PlanetChunk.hpp>
#include <crescendo/PlanetStreaming.hpp>
#include <crescendo/Scene.hpp>

#include <SDL2/SDL.h>
#include <SDL2/SDL_vulkan.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace Crescendo;
namespace fs = std::filesystem;

namespace {
constexpr int kCaptureFrame = 5;
constexpr uint64_t kFixtureSeed = 42;
constexpr int kFixtureResolution = 64;

struct PpmInfo {
    int width = 0;
    int height = 0;
    int minChannel = 255;
    int maxChannel = 0;
};

bool ReadPpmInfo(const fs::path& path, PpmInfo& info) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    std::string magic;
    input >> magic;
    if (magic != "P6") return false;
    std::string token;
    const auto nextToken = [&]() {
        token.clear();
        char ch = 0;
        while (input.get(ch)) {
            if (ch == '#') {
                std::string ignored;
                std::getline(input, ignored);
                continue;
            }
            if (!std::isspace(static_cast<unsigned char>(ch))) {
                token.push_back(ch);
                break;
            }
        }
        while (input.get(ch)) {
            if (std::isspace(static_cast<unsigned char>(ch))) break;
            token.push_back(ch);
        }
    };
    std::string widthToken;
    std::string heightToken;
    std::string maxToken;
    nextToken();
    widthToken = token;
    nextToken();
    heightToken = token;
    nextToken();
    maxToken = token;
    info.width = std::atoi(widthToken.c_str());
    info.height = std::atoi(heightToken.c_str());
    if (info.width <= 0 || info.height <= 0 || std::atoi(maxToken.c_str()) != 255) return false;
    // nextToken consumed the delimiter whitespace after maxval.
    const size_t pixelCount = static_cast<size_t>(info.width) * info.height * 3;
    std::vector<unsigned char> pixels(pixelCount);
    input.read(reinterpret_cast<char*>(pixels.data()), static_cast<std::streamsize>(pixelCount));
    if (input.gcount() != static_cast<std::streamsize>(pixelCount)) return false;
    for (unsigned char value : pixels) {
        info.minChannel = std::min(info.minChannel, static_cast<int>(value));
        info.maxChannel = std::max(info.maxChannel, static_cast<int>(value));
    }
    return true;
}

void ApplyCamera(Camera& camera, const std::string& name, float radius) {
    camera.WorldUp = glm::vec3(0.0f, 1.0f, 0.0f);
    camera.fov = 55.0f;
    camera.nearClip = 5.0f;
    camera.farClip = radius * 16.0f;
    const auto direction = [](float x, float y, float z) { return glm::normalize(glm::dvec3(x, y, z)); };
    const glm::dvec3 litUp = direction(0.35, 0.25, 0.90);
    const auto surfaceCamera = [&](double angle, double altitude) {
        const glm::dvec3 tangent = glm::normalize(glm::cross(litUp, glm::dvec3(0.0, 1.0, 0.0)));
        const glm::dvec3 targetDirection = glm::normalize(
            litUp * std::cos(angle) + tangent * std::sin(angle));
        camera.Position = litUp * (static_cast<double>(radius) + altitude);
        camera.LookAt(targetDirection * static_cast<double>(radius));
    };
    if (name.rfind("hierarchy", 0) == 0 || name == "chunk-render" || name == "chunk-orbit") {
        camera.Position = litUp * static_cast<double>(radius * 2.4);
        camera.LookAt({0.0, 0.0, 0.0});
    } else if (name == "near-orbit") {
        camera.Position = direction(-0.65, 0.50, 0.70) * static_cast<double>(radius * 1.75);
        camera.LookAt({0.0, 0.0, 0.0});
    } else if (name == "horizon") {
        surfaceCamera(0.25, 5000.0);
    } else if (name == "close") {
        surfaceCamera(0.10, 3000.0);
    } else {
        camera.Position = litUp * static_cast<double>(radius * 3.2);
        camera.LookAt({0.0, 0.0, 0.0});
    }
}

int RunChild(const std::string& fixture, int width, int height, int msaa, const std::string& cameraName) {
    const fs::path cachePath = fs::temp_directory_path() /
        ("crescendo-planet-preview-" + std::to_string(SDL_GetTicks64()));
    const std::string cache = cachePath.string();
    struct CacheCleanup {
        fs::path path;
        ~CacheCleanup() {
            std::error_code error;
            fs::remove_all(path, error);
        }
    } cacheCleanup{cachePath};
    SDL_setenv("XDG_CONFIG_HOME", (cache + "/config").c_str(), 1);
    SDL_setenv("XDG_CACHE_HOME", (cache + "/cache").c_str(), 1);

    Engine engine(nullptr, nullptr);
    if (!engine.Initialize("Planet Preview", width, height, fixture,
                           std::make_unique<RenderingServer>(std::make_unique<EditorUI>())))
        return 77;
    auto* renderer = dynamic_cast<RenderingServer*>(engine.renderer.get());
    if (!renderer) return 78;
    if (SDL_Window* window = engine.displayServer.get_window()) {
        SDL_SetWindowSize(window, width, height);
        SDL_PumpEvents();
    }
    renderer->SetMSAASamples(msaa == 4 ? VK_SAMPLE_COUNT_4_BIT
        : (msaa == 2 ? VK_SAMPLE_COUNT_2_BIT : VK_SAMPLE_COUNT_1_BIT));
    renderer->SetVSyncEnabled(false);
    renderer->SetSimulationTimeOverride(0.0f);
    if (!engine.OpenProject((fs::path(fixture) / "scene.json").string(), fixture))
        return 79;

    CBaseEntity* planet = engine.scene.CreateEntity("prop_dynamic");
    planet->targetName = "Voxel Planet Preview";
    planet->AddComponent<TransformComponent>();
    planet->AddComponent<MeshRendererComponent>();
    auto* planetComponent = planet->AddComponent<Voxel::VoxelPlanetComponent>();
    planetComponent->settings.radius = 25000.0f;
    planetComponent->settings.amplitude = 1500.0f;
    planetComponent->settings.frequency = 0.00005f;
    planetComponent->settings.octaves = 4;
    planetComponent->settings.seed = kFixtureSeed;
    planetComponent->previewResolution = kFixtureResolution;
    planetComponent->atmosphereIntensity = 6.0f;

    Camera* camera = renderer->GetMainCamera();
    if (!camera) return 80;
    ApplyCamera(*camera, cameraName, planetComponent->settings.radius);

    const bool chunkRender = cameraName == "chunk-render" || cameraName == "chunk-orbit";
    std::unique_ptr<RendererPlanetChunkSink> chunkSink;
    std::unique_ptr<PlanetChunkStreamer> chunkStreamer;
    Voxel::ChunkMesh mesh;
    planet->origin = {0.0, 0.0, 0.0};
    planet->albedoColor = glm::vec3(0.36f, 0.38f, 0.34f);
    planet->roughness = 0.92f;
    planet->metallic = 0.0f;
    planet->emission = 0.0f;
    if (chunkRender) {
        planetComponent->diagnostics.seed = planetComponent->settings.seed;
        planet->modelIndex = -1;
        engine.scene.RefreshCaches();
        if (cameraName == "chunk-orbit") {
            PlanetViewCoordinates view;
            view.localDirection = glm::normalize(glm::dvec3(0.35, 0.25, 0.90));
            view.altitude = static_cast<double>(planetComponent->settings.radius) * 1.4;
            view.headingDegrees = 0.0f;
            view.pitchDegrees = -75.0f;
            PlanetCameraPose pose;
            if (!ResolvePlanetCameraPose(planetComponent->settings,
                    PlanetReferenceFrame::FromEntity(*planet), view, pose)) return 91;
            ApplyPlanetCameraPose(pose, *camera);
        }

        PlanetChunkHierarchySettings hierarchySettings;
        hierarchySettings.cellsPerChunk = 6;
        hierarchySettings.maxLevel = 3;
        hierarchySettings.radialBandCount = 1;
        PlanetChunkSelectionSettings selection;
        selection.cameraLocalPosition = camera->Position;
        selection.maxLevel = 3;
        selection.maxChunks = 24;
        selection.splitThreshold = 0.16f;
        selection.hysteresis = 0.1f;
        PlanetStreamingSettings streamingSettings;
        streamingSettings.workerThreads = 2;
        streamingSettings.maxPendingJobs = 8;
        streamingSettings.cellsPerChunk = 6;
        streamingSettings.maxResidentChunks = 32;
        streamingSettings.maxResidentBytes = 64ULL * 1024ULL * 1024ULL;
        streamingSettings.maxReadyBytes = 64ULL * 1024ULL * 1024ULL;
        streamingSettings.maxUploadsPerUpdate = 64;
        streamingSettings.maxUploadBytesPerUpdate = 64ULL * 1024ULL * 1024ULL;
        planetComponent->streamingHierarchy = hierarchySettings;
        planetComponent->streamingSelection = selection;
        planetComponent->streaming = streamingSettings;
        planetComponent->streaming.enabled = false;
        chunkSink = std::make_unique<RendererPlanetChunkSink>(*renderer);
        chunkStreamer = std::make_unique<PlanetChunkStreamer>(
            planetComponent->settings, hierarchySettings, selection, streamingSettings, chunkSink.get());
        const std::size_t expectedChunks =
            PlanetChunkHierarchy(planetComponent->settings, hierarchySettings).Select(selection).size();
        PlanetStreamingStats streamingStats;
        for (int attempt = 0; attempt < 5000; ++attempt) {
            chunkStreamer->Update(camera->Position);
            streamingStats = chunkStreamer->Stats();
            if (streamingStats.residentChunks >= expectedChunks && streamingStats.pendingJobs == 0) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::cerr << "[planet-preview] chunk-stream expected=" << expectedChunks
                  << " resident=" << streamingStats.residentChunks
                  << " pending=" << streamingStats.pendingJobs
                  << " bytes=" << streamingStats.residentBytes << "\n";
        if (expectedChunks == 0 || streamingStats.residentChunks < expectedChunks) return 82;
    } else {
        if (cameraName.rfind("hierarchy", 0) == 0) {
            PlanetChunkSelectionSettings selection;
            selection.cameraLocalPosition = camera->Position;
            selection.maxLevel = 3;
            selection.maxChunks = 24;
            selection.splitThreshold = 0.16f;
            selection.hysteresis = 0.1f;
            PlanetChunkHierarchySettings hierarchySettings;
            hierarchySettings.cellsPerChunk = 6;
            hierarchySettings.maxLevel = 3;
            hierarchySettings.radialBandCount = 1;
            mesh = Voxel::PlanetMeshExtractor::GenerateHierarchyPreview(
                planetComponent->settings, selection, hierarchySettings, 6,
                cameraName == "hierarchy-debug");
        } else {
            mesh = Voxel::VoxelGenerator::GeneratePlanetMesh(
                planetComponent->settings, planetComponent->previewResolution);
        }
        planetComponent->diagnostics.generatorVersion = mesh.generatorVersion;
        planetComponent->diagnostics.rings = mesh.rings;
        planetComponent->diagnostics.sectors = mesh.sectors;
        planetComponent->diagnostics.gridResolution = mesh.gridResolution;
        planetComponent->diagnostics.seed = mesh.seed;
        planetComponent->diagnostics.evaluatedCells = mesh.evaluatedCells;
        planetComponent->diagnostics.chunkCount = mesh.chunkCount;
        planetComponent->diagnostics.vertexCount = static_cast<uint32_t>(mesh.vertices.size());
        planetComponent->diagnostics.indexCount = static_cast<uint32_t>(mesh.indices.size());
        planetComponent->diagnostics.triangleCount = mesh.triangleCount;
        planetComponent->diagnostics.skippedDegenerateTriangles = mesh.skippedDegenerateTriangles;
        planetComponent->diagnostics.normalFallbacks = mesh.normalFallbacks;
        planetComponent->diagnostics.nonFiniteNormals = mesh.nonFiniteNormals;
        planet->modelIndex = renderer->acquireMesh("PROCEDURAL", "VoxelPlanet", mesh.vertices, mesh.indices);
    }

    for (int frame = 0; frame <= kCaptureFrame; ++frame) engine.Render();
    if (chunkRender) {
        const PlanetRenderStats renderStats = renderer->GetPlanetRenderStats();
        std::cerr << "[planet-preview] chunk-render enabled=" << renderStats.enabled
                  << " resident=" << renderStats.residentChunks
                  << " visible=" << renderStats.visibleChunks
                  << " frustum=" << renderStats.frustumCulled
                  << " horizon=" << renderStats.horizonCulled
                  << " skipped=" << renderStats.skippedNoFrame
                  << " draws=" << renderStats.drawCalls
                  << " shadows=" << renderStats.shadowDraws
                  << " triangles=" << renderStats.submittedTriangles
                  << " bytes=" << renderStats.residentBytes << "\n";
        if (!renderStats.enabled || renderStats.visibleChunks == 0 || renderStats.drawCalls == 0 ||
            renderStats.residentChunks == 0 || renderStats.residentBytes == 0) return 83;

        if (SDL_Window* window = engine.displayServer.get_window()) {
            SDL_SetWindowSize(window, std::max(64, width / 2), std::max(36, height / 2));
            SDL_PumpEvents();
        }
        for (int frame = 0; frame < 2; ++frame) engine.Render();
        const PlanetRenderStats resizedStats = renderer->GetPlanetRenderStats();
        std::cerr << "[planet-preview] chunk-resize visible=" << resizedStats.visibleChunks
                  << " draws=" << resizedStats.drawCalls
                  << " shadows=" << resizedStats.shadowDraws << "\n";
        if (!resizedStats.enabled || resizedStats.visibleChunks == 0 || resizedStats.drawCalls == 0)
            return 84;

        PlanetChunkKey orphanKey;
        orphanKey.planetId = PlanetAllocateId();
        orphanKey.face = PlanetCubeFace::PositiveX;
        orphanKey.level = 0;
        orphanKey.x = 0;
        orphanKey.y = 0;
        orphanKey.radialBand = 0;
        Vertex vertex{};
        vertex.normal = {0.0f, 0.0f, 1.0f};
        const std::vector<Vertex> orphanVertices = {vertex, vertex, vertex};
        const std::vector<uint32_t> orphanIndices = {0, 1, 2};
        const uint64_t orphanHandle = renderer->acquirePlanetChunkMesh(
            orphanKey, 1, orphanVertices, orphanIndices);
        if (orphanHandle == 0) return 85;
        engine.Render();
        const PlanetRenderStats orphanStats = renderer->GetPlanetRenderStats();
        if (orphanStats.skippedNoFrame == 0 ||
            orphanStats.residentChunks <= resizedStats.residentChunks) return 86;
        renderer->releasePlanetChunkMesh(orphanHandle);
        renderer->releasePlanetChunkMesh(orphanHandle);
        engine.Render();
        const PlanetRenderStats releasedStats = renderer->GetPlanetRenderStats();
        if (releasedStats.residentChunks != resizedStats.residentChunks ||
            releasedStats.skippedNoFrame != 0) return 87;
        std::cerr << "[planet-preview] chunk-lifecycle orphanSkipped=1 releasedResident="
                  << releasedStats.residentChunks << "\n";

        const PlanetId externalId = PlanetAllocateId();
        PlanetReferenceFrame externalFrame;
        externalFrame.origin = {0.0, 0.0, 0.0};
        externalFrame.orientation = {1.0, 0.0, 0.0, 0.0};
        externalFrame.scale = {1.0, 1.0, 1.0};
        renderer->setPlanetReferenceFrame(externalId, externalFrame, 25000.0f);
        PlanetChunkKey externalKey;
        externalKey.planetId = externalId;
        externalKey.face = PlanetCubeFace::PositiveX;
        externalKey.level = 0;
        externalKey.x = 0;
        externalKey.y = 0;
        externalKey.radialBand = 0;
        const glm::dvec3 externalCenter =
            camera->Position + glm::dvec3(camera->Front) * 100.0;
        std::vector<Vertex> externalVertices(3);
        for (Vertex& vertex : externalVertices) {
            vertex.pos = glm::vec3(externalCenter);
            vertex.normal = {0.0f, 0.0f, 1.0f};
        }
        externalVertices[0].pos += glm::vec3(-8.0f, -8.0f, 0.0f);
        externalVertices[1].pos += glm::vec3(8.0f, -8.0f, 0.0f);
        externalVertices[2].pos += glm::vec3(0.0f, 8.0f, 0.0f);
        const std::vector<uint32_t> externalIndices = {0, 1, 2};
        const uint64_t externalHandle = renderer->acquirePlanetChunkMesh(
            externalKey, 7, externalVertices, externalIndices);
        if (externalHandle == 0) return 88;
        engine.Render();
        const PlanetRenderStats externalStats = renderer->GetPlanetRenderStats();
        if (externalStats.residentChunks != resizedStats.residentChunks + 1 ||
            externalStats.visibleChunks != resizedStats.visibleChunks + 1 ||
            externalStats.drawCalls != resizedStats.drawCalls + 1) return 89;
        renderer->releasePlanetChunkMesh(externalHandle);
        engine.Render();
        const PlanetRenderStats externalReleased = renderer->GetPlanetRenderStats();
        if (externalReleased.residentChunks != resizedStats.residentChunks ||
            externalReleased.drawCalls != resizedStats.drawCalls) return 90;
        std::cerr << "[planet-preview] chunk-external-frame drawDelta=1 releasedOk=1\n";
    }
    int drawableWidth = 0;
    int drawableHeight = 0;
    if (SDL_Window* window = engine.displayServer.get_window())
        SDL_Vulkan_GetDrawableSize(window, &drawableWidth, &drawableHeight);
    std::cerr << "[planet-preview] camera=" << cameraName
              << " seed=" << mesh.seed
              << " generatorVersion=" << mesh.generatorVersion
              << " grid=" << mesh.gridResolution
              << " cells=" << mesh.evaluatedCells
              << " chunks=" << mesh.chunkCount
              << " vertices=" << mesh.vertices.size()
              << " triangles=" << mesh.triangleCount
              << " skipped=" << mesh.skippedDegenerateTriangles
              << " fallbacks=" << mesh.normalFallbacks
              << " nonFiniteNormals=" << mesh.nonFiniteNormals
              << " drawable=" << drawableWidth << "x" << drawableHeight << "\n";
    if (chunkStreamer) chunkStreamer->Shutdown();
    chunkStreamer.reset();
    chunkSink.reset();
    if (chunkRender && planetComponent) {
        planetComponent->streaming.enabled = true;
        PlanetStreamingStats runtimeStats;
        for (int attempt = 0; attempt < 2000; ++attempt) {
            engine.Render();
            runtimeStats = renderer->GetPlanetStreamingStats(planetComponent->settings.id);
            if (runtimeStats.residentChunks > 0 && runtimeStats.pendingJobs == 0) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (runtimeStats.residentChunks == 0) return 91;
        engine.Render();
        const PlanetRenderStats runtimeRender = renderer->GetPlanetRenderStats();
        if (!runtimeRender.enabled || runtimeRender.visibleChunks == 0 ||
            runtimeRender.residentChunks == 0 || runtimeRender.drawCalls == 0) return 92;
        planetComponent->streaming.enabled = false;
        engine.Render();
        const PlanetRenderStats released = renderer->GetPlanetRenderStats();
        if (released.residentChunks != 0) return 93;
        std::cerr << "[planet-preview] runtime-stream resident=" << runtimeStats.residentChunks
                  << " visible=" << runtimeRender.visibleChunks
                  << " draws=" << runtimeRender.drawCalls
                  << " batched=" << runtimeRender.batchedChunks
                  << " batches=" << runtimeRender.batchDraws << "\n";
        if (runtimeRender.batchedChunks == 0 || runtimeRender.batchDraws == 0 ||
            runtimeRender.drawCalls > runtimeRender.visibleChunks) return 94;
    }
    engine.Shutdown();
    return 0;
}

bool RunScreenshot(const fs::path& exe, const fs::path& fixture, const fs::path& shotDir,
                   int width, int height, int msaa, const std::string& cameraName) {
    fs::remove_all(shotDir);
    fs::create_directories(shotDir);
    const fs::path logPath = shotDir / "child.log";
    const std::string engineRoot = fs::absolute(exe).parent_path().string();
    std::ostringstream command;
    command << "CRESCENDO_ENGINE_ROOT='" << engineRoot << "' "
            << "VK_INSTANCE_LAYERS=VK_LAYER_LUNARG_screenshot "
            << "VK_SCREENSHOT_FRAMES=" << kCaptureFrame << " "
            << "VK_SCREENSHOT_DIR='" << shotDir.string() << "' "
            << "'" << fs::absolute(exe).string() << "' "
            << "--child '" << fixture.string() << "' " << width << ' ' << height << ' '
            << msaa << " '" << cameraName << "' > '" << logPath.string() << "' 2>&1";
    if (std::system(command.str().c_str()) != 0) return false;
    std::ifstream log(logPath);
    std::string line;
    bool sawSummary = false;
    while (std::getline(log, line)) {
        if (line.rfind("[planet-preview]", 0) == 0) {
            std::cerr << line << "\n";
            sawSummary = true;
        }
    }
    return sawSummary && fs::is_regular_file(shotDir / (std::to_string(kCaptureFrame) + ".ppm"));
}

} // namespace

int main(int argc, char** argv) {
    if (argc >= 7 && std::string(argv[1]) == "--child") {
        const std::string fixture = argv[2];
        const int width = std::atoi(argv[3]);
        const int height = std::atoi(argv[4]);
        const int msaa = std::atoi(argv[5]);
        const std::string cameraName = argv[6];
        return RunChild(fixture, width, height, msaa, cameraName);
    }

    fs::path outputDir;
    for (int i = 1; i + 1 < argc; i++) {
        if (std::string(argv[i]) == "--output") outputDir = fs::weakly_canonical(argv[i + 1]);
    }

    const fs::path fixture = fs::weakly_canonical(CRESCENDO_PLANET_PREVIEW_FIXTURE);
    if (!fs::is_regular_file(fixture / "scene.json")) {
        std::cerr << "missing planet preview fixture: " << fixture << "\n";
        return 77;
    }
    const fs::path exe = fs::absolute(argv[0]);
    const fs::path root = outputDir.empty()
        ? fs::temp_directory_path() / ("crescendo-planet-preview-parent-" + std::to_string(SDL_GetTicks64()))
        : outputDir;
    fs::create_directories(root);

    const std::vector<std::string> cameras = {"full", "near-orbit", "horizon", "close",
                                               "hierarchy", "hierarchy-debug", "chunk-render",
                                               "chunk-orbit"};
    constexpr int width = 800;
    constexpr int height = 450;
    int failures = 0;
    for (const std::string& cameraName : cameras) {
        const fs::path shotDir = root / cameraName;
        if (!RunScreenshot(exe, fixture, shotDir, width, height, 1, cameraName)) {
            std::cerr << "planet preview child failed for camera " << cameraName << "\n";
            ++failures;
            continue;
        }
        PpmInfo info;
        if (!ReadPpmInfo(shotDir / (std::to_string(kCaptureFrame) + ".ppm"), info)) {
            std::cerr << "planet preview screenshot is missing or malformed for " << cameraName << "\n";
            ++failures;
            continue;
        }
        if (info.width != width || info.height != height) {
            std::cerr << "planet preview screenshot size is " << info.width << "x" << info.height
                      << ", expected " << width << "x" << height << "\n";
            ++failures;
            continue;
        }
        if (info.maxChannel - info.minChannel < 16) {
            std::cerr << "planet preview screenshot looks blank for " << cameraName << "\n";
            ++failures;
            continue;
        }
        std::cout << "[planet-preview] captured " << cameraName << " " << info.width << "x" << info.height
                  << " range=" << info.minChannel << ".." << info.maxChannel << "\n";
    }
    if (outputDir.empty()) fs::remove_all(root);
    if (failures > 0) {
        std::cerr << "planet preview visual fixture failed (" << failures << " cameras)\n";
        return 1;
    }
    std::cout << "planet preview visual fixture passed\n";
    return 0;
}

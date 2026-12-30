#include "core/Engine.hpp"
#include "servers/interface/EditorUI.hpp"
#include "servers/rendering/RenderingServer.hpp"
#include <crescendo/Camera.hpp>
#include <crescendo/GroveVegetation.hpp>

#include <SDL2/SDL.h>
#include <SDL2/SDL_vulkan.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace Crescendo;
namespace fs = std::filesystem;

namespace {
constexpr int kCaptureFrame = 5;

struct PpmImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels;
};

bool ReadPpm(const fs::path& path, PpmImage& image) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    std::string magic;
    input >> magic;
    if (magic != "P6") return false;
    const auto readToken = [&](std::string& token) {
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
    readToken(widthToken);
    readToken(heightToken);
    readToken(maxToken);
    image.width = std::atoi(widthToken.c_str());
    image.height = std::atoi(heightToken.c_str());
    const int maxValue = std::atoi(maxToken.c_str());
    if (image.width <= 0 || image.height <= 0 || maxValue != 255) return false;
    image.pixels.resize(static_cast<size_t>(image.width) * image.height * 3);
    input.read(reinterpret_cast<char*>(image.pixels.data()),
               static_cast<std::streamsize>(image.pixels.size()));
    return input.gcount() == static_cast<std::streamsize>(image.pixels.size());
}

int RunChild(const std::string& fixture, int width, int height, int msaa, const std::string& camera,
             bool hiZ) {
    const std::string cache = (fs::temp_directory_path() /
        ("crescendo-hiz-parity-" + std::to_string(SDL_GetTicks64()))).string();
    SDL_setenv("XDG_CONFIG_HOME", (cache + "/config").c_str(), 1);
    SDL_setenv("XDG_CACHE_HOME", (cache + "/cache").c_str(), 1);

    Engine engine(nullptr, nullptr);
    if (!engine.Initialize("Grove Hi-Z Parity", width, height, fixture,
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
    renderer->SetSimulationTimeOverride(0.5);
    if (!engine.OpenProject((fs::path(fixture) / "scene.json").string(), fixture))
        return 79;
    auto& vegetation = engine.scene.vegetation;
    vegetation.settings.gpuResident.enabled = true;
    vegetation.settings.gpuResident.maxResidentInstances = 64;
    vegetation.settings.gpuResident.maxResidentBytes = 64ULL * 112ULL;
    vegetation.settings.gpuResident.gpuDrivenSelection = true;
    vegetation.settings.cull.hiZOcclusion = hiZ;
    vegetation.settings.cull.hysteresisMeters = 0.0;
    vegetation.settings.impostorDistance = 0.0;
    vegetation.settings.cull.castShadows = true;

    Camera* cameraObj = renderer->GetMainCamera();
    if (!cameraObj) return 80;
    cameraObj->fov = 75.0f;
    cameraObj->nearClip = 0.2f;
    cameraObj->farClip = 300.0f;
    const auto applyCamera = [&](int frame) {
        if (camera == "occluded") {
            cameraObj->Position = {-8.0, -24.0, 5.0};
            cameraObj->LookAt({-8.0, 0.0, 2.0});
        } else if (camera == "gap") {
            cameraObj->Position = {0.0, -24.0, 5.0};
            cameraObj->LookAt({0.0, 0.0, 2.0});
        } else if (camera == "dynamic") {
            const double xs[4] = {0.0, -8.0, 8.0, 0.0};
            const double x = xs[frame % 4];
            cameraObj->Position = {x, -24.0, 5.0};
            cameraObj->LookAt({x, 0.0, 2.0});
        } else {
            cameraObj->Position = {0.0, -24.0, 5.0};
            cameraObj->LookAt({0.0, 0.0, 2.0});
        }
    };
    Grove::RenderStats stats{};
    for (int frame = 0; frame <= kCaptureFrame; ++frame) {
        applyCamera(frame);
        engine.Render();
        stats = renderer->GetGroveStats();
    }
    int drawableWidth = 0;
    int drawableHeight = 0;
    if (SDL_Window* window = engine.displayServer.get_window()) {
        SDL_Vulkan_GetDrawableSize(window, &drawableWidth, &drawableHeight);
    }
    std::cerr << "[hiz-parity] hiZRequested=" << (hiZ ? 1 : 0)
              << " active=" << (stats.hiZOcclusion ? 1 : 0)
              << " fallback=" << (stats.hiZOcclusionFallback ? 1 : 0)
              << " levels=" << stats.hiZPyramidLevels
              << " builds=" << stats.hiZBuildDispatches
              << " culled=" << stats.hiZCulledCandidates
              << " candidates=" << stats.gpuDrivenCandidates
              << " batches=" << stats.gpuDrivenBatches
              << " draws=" << stats.gpuCullDraws << "/" << stats.visibleDraws
              << " drawable=" << drawableWidth << "x" << drawableHeight << "\n";
    engine.Shutdown();
    return 0;
}

struct RunResult {
    bool ok = false;
    int culled = 0;
    bool active = false;
    bool fallback = false;
    int drawableWidth = 0;
    int drawableHeight = 0;
};

RunResult RunScreenshot(const fs::path& exe, const fs::path& fixture, const fs::path& root,
                        int width, int height, int msaa, const std::string& camera, bool hiZ) {
    const fs::path shotDir = root / ("shot-" + camera + "-" + std::to_string(width) + "x" +
        std::to_string(height) + "-msaa" + std::to_string(msaa) + (hiZ ? "-on" : "-off"));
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
            << msaa << " '" << camera << "' " << (hiZ ? 1 : 0)
            << " > '" << logPath.string() << "' 2>&1";
    const int rc = std::system(command.str().c_str());
    RunResult result;
    std::ifstream log(logPath);
    std::string line;
    while (std::getline(log, line)) {
        if (line.rfind("[hiz-parity]", 0) != 0) continue;
        std::istringstream stream(line);
        std::string token;
        while (stream >> token) {
            const auto value = [&](const char* key) {
                return std::atoi(token.c_str() + std::string(key).size());
            };
            if (token.rfind("active=", 0) == 0) result.active = value("active=") != 0;
            else if (token.rfind("fallback=", 0) == 0) result.fallback = value("fallback=") != 0;
            else if (token.rfind("culled=", 0) == 0) result.culled = value("culled=");
            else if (token.rfind("drawable=", 0) == 0) {
                const std::string size = token.substr(9);
                const auto x = size.find('x');
                if (x != std::string::npos) {
                    result.drawableWidth = std::atoi(size.substr(0, x).c_str());
                    result.drawableHeight = std::atoi(size.substr(x + 1).c_str());
                }
            }
        }
    }
    result.ok = rc == 0;
    return result;
}

bool CompareScreenshots(const fs::path& offDir, const fs::path& onDir, int width, int height,
                        int& maxDiff, double& meanDiff, int& differingPixels) {
    const fs::path offPath = offDir / (std::to_string(kCaptureFrame) + ".ppm");
    const fs::path onPath = onDir / (std::to_string(kCaptureFrame) + ".ppm");
    PpmImage a;
    PpmImage b;
    if (!ReadPpm(offPath, a) || !ReadPpm(onPath, b)) {
        std::cerr << "missing screenshot: " << offPath << " / " << onPath << "\n";
        return false;
    }
    if (a.width != width || a.height != height) {
        std::cerr << "rendered screenshot is " << a.width << "x" << a.height
                  << ", expected " << width << "x" << height << "\n";
        return false;
    }
    if (a.width != b.width || a.height != b.height || a.pixels.size() != b.pixels.size()) {
        std::cerr << "screenshot dimensions differ: " << a.width << "x" << a.height
                  << " vs " << b.width << "x" << b.height << "\n";
        return false;
    }
    // Compare the scene viewport interior, excluding editor panels and FPS text.
    const int x0 = std::max(0, a.width * 18 / 100);
    const int x1 = std::min(a.width, a.width * 68 / 100);
    const int y0 = std::max(0, a.height * 12 / 100);
    const int y1 = std::min(a.height, a.height * 82 / 100);
    maxDiff = 0;
    differingPixels = 0;
    double sum = 0.0;
    long long samples = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const size_t offset = (static_cast<size_t>(y) * a.width + x) * 3;
            int pixelDiff = 0;
            for (int c = 0; c < 3; ++c) {
                const int diff = std::abs(static_cast<int>(a.pixels[offset + c]) -
                                          static_cast<int>(b.pixels[offset + c]));
                maxDiff = std::max(maxDiff, diff);
                pixelDiff = std::max(pixelDiff, diff);
                sum += diff;
                ++samples;
            }
            if (pixelDiff > 0) ++differingPixels;
        }
    }
    meanDiff = samples > 0 ? sum / static_cast<double>(samples) : 0.0;
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (argc >= 8 && std::string(argv[1]) == "--child") {
        const std::string fixture = argv[2];
        const int width = std::atoi(argv[3]);
        const int height = std::atoi(argv[4]);
        const int msaa = std::atoi(argv[5]);
        const std::string camera = argv[6];
        const bool hiZ = std::atoi(argv[7]) != 0;
        (void)argc;
        return RunChild(fixture, width, height, msaa, camera, hiZ);
    }
    const fs::path fixture = fs::weakly_canonical(CRESCENDO_GROVE_HIZ_FIXTURE);
    if (!fs::is_regular_file(fixture / "scene.json")) {
        std::cerr << "missing Hi-Z fixture: " << fixture << "\n";
        return 77;
    }
    const fs::path exe = fs::absolute(argv[0]);
    const fs::path root = fs::temp_directory_path() /
        ("crescendo-hiz-parity-parent-" + std::to_string(SDL_GetTicks64()));
    fs::create_directories(root);

    struct Config {
        int width;
        int height;
        int msaa;
        std::string camera;
        bool expectOcclusion;
    };
    const std::vector<Config> configs = {
        {641, 479, 1, "occluded", true},
        {641, 479, 4, "default", false},
        {1279, 719, 1, "gap", false},
        {1366, 768, 1, "dynamic", false},
        {640, 480, 2, "occluded", true},
    };
    int failures = 0;
    for (const auto& config : configs) {
        const RunResult off = RunScreenshot(exe, fixture, root, config.width, config.height,
                                            config.msaa, config.camera, false);
        const RunResult on = RunScreenshot(exe, fixture, root, config.width, config.height,
                                           config.msaa, config.camera, true);
        if (!off.ok || !on.ok) {
            std::cerr << "Hi-Z parity child process failed for " << config.width << "x" << config.height
                      << " msaa " << config.msaa << " camera " << config.camera << "\n";
            ++failures;
            continue;
        }
        const std::string suffix = std::to_string(config.width) + "x" + std::to_string(config.height) +
            "-msaa" + std::to_string(config.msaa);
        const fs::path offDir = root / ("shot-" + config.camera + "-" + suffix + "-off");
        const fs::path onDir = root / ("shot-" + config.camera + "-" + suffix + "-on");
        int maxDiff = 0;
        int differingPixels = 0;
        double meanDiff = 0.0;
        if (!CompareScreenshots(offDir, onDir, config.width, config.height, maxDiff, meanDiff,
                                differingPixels)) {
            ++failures;
            continue;
        }
        std::cout << "[hiz-parity] " << config.width << "x" << config.height
                  << " msaa=" << config.msaa << " camera=" << config.camera
                  << " active=" << (on.active ? 1 : 0)
                  << " fallback=" << (on.fallback ? 1 : 0)
                  << " culled=" << on.culled
                  << " max_pixel_diff=" << maxDiff
                  << " differing_pixels=" << differingPixels
                  << " mean_diff=" << meanDiff << "\n";
        if (config.msaa > 1 && on.fallback) {
            std::cout << "[hiz-parity] MSAA conservative MIN resolve unavailable; safe fallback verified\n";
        } else if (!on.active || on.fallback) {
            std::cerr << "Hi-Z was not active for the parity config\n";
            ++failures;
            continue;
        }
        if (config.expectOcclusion && on.culled <= 0) {
            std::cerr << "expected Hi-Z culled candidate evaluations in occluded camera\n";
            ++failures;
            continue;
        }
        // Allow at most tiny raster/readback differences; observed parity is exact.
        if (maxDiff > 2 || differingPixels > 8) {
            std::cerr << "Hi-Z on/off screenshots differ beyond tolerance\n";
            ++failures;
        }
    }
    fs::remove_all(root);
    if (failures > 0) {
        std::cerr << "Hi-Z parity test failed (" << failures << " configs)\n";
        return 1;
    }
    std::cout << "Hi-Z screenshot parity passed\n";
    return 0;
}

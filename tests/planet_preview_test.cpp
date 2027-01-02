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
#include <crescendo/PlanetSurface.hpp>
#include <crescendo/Scene.hpp>

#include <SDL2/SDL.h>
#include <SDL2/SDL_vulkan.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace Crescendo;
namespace fs = std::filesystem;

namespace {
constexpr int kCaptureFrame = 5;
constexpr int kLightingCaptureFrame = 500;
constexpr uint64_t kFixtureSeed = 42;
constexpr int kFixtureResolution = 64;
constexpr glm::dvec3 kOutlineOrigin{100018017.0, -100018023.0, 100000027.0};
constexpr std::array<glm::vec3, 3> kOutlineTriangle{{
    {-82.0f, -100.0f, -55.0f}, {72.0f, -100.0f, -47.0f}, {-13.0f, -100.0f, 64.0f},
}};
constexpr std::array<double, 2> kOutlineCameraX{0.25, 42.25};
constexpr double kOutlineCameraY = -400.0;
constexpr float kOutlineFov = 45.0f;

// Present the real scene texture fullscreen, with a selection independent of editor input.
class OutlinePresentation final : public NativePresentation {
public:
    int outlinedIndex = -1;

    void Initialize(RenderingServer* renderer, SDL_Window* window, VkInstance instance,
                    VkPhysicalDevice physicalDevice, VkDevice device, VkQueue graphicsQueue,
                    uint32_t queueFamily, VkRenderPass renderPass, uint32_t imageCount) override {
        view.Initialize(renderer, window, instance, physicalDevice, device, graphicsQueue,
                        queueFamily, renderPass, imageCount);
    }
    void Shutdown(VkDevice device) override { view.Shutdown(device); }
    void Prepare(Scene* scene, Camera& camera, VkDescriptorSet viewportDescriptor,
                 EngineState& state, const ProjectFrame& frame) override {
        view.Prepare(scene, camera, viewportDescriptor, state, frame);
    }
    void Render(VkCommandBuffer command) override { view.Render(command); }
    VkDescriptorSet RegisterTexture(VkSampler sampler, VkImageView image) override {
        return view.RegisterTexture(sampler, image);
    }
    void UnregisterTexture(VkDescriptorSet descriptor) override { view.UnregisterTexture(descriptor); }
    glm::vec2 GetViewportSize() const override { return view.GetViewportSize(); }
    int GetOutlinedEntityIndex() const override { return outlinedIndex; }
    void SetTagEditorMode(bool enabled) override { view.SetTagEditorMode(enabled); }
    void SetProjectRoot(const std::string& root) override { view.SetProjectRoot(root); }
    void PrepareProjectChange() override { view.PrepareProjectChange(); }
    void ReleaseProjectResources() override { view.ReleaseProjectResources(); }

private:
    EditorUI view{true};
};

struct PpmInfo {
    int width = 0;
    int height = 0;
    int minChannel = 255;
    int maxChannel = 0;
};

bool ReadPpmInfo(const fs::path& path, PpmInfo& info, std::vector<unsigned char>* outputPixels = nullptr) {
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
    if (outputPixels) {
        *outputPixels = std::move(pixels);
    } else {
        for (unsigned char value : pixels) {
            info.minChannel = std::min(info.minChannel, static_cast<int>(value));
            info.maxChannel = std::max(info.maxChannel, static_cast<int>(value));
        }
    }
    return true;
}

bool CheckLightingCapture(const fs::path& path, const std::string& mode, float minMedianLuma) {
    PpmInfo info;
    std::vector<unsigned char> pixels;
    if (!ReadPpmInfo(path, info, &pixels)) {
        std::cerr << "[lighting] missing or invalid capture " << path << '\n';
        return false;
    }
    const int x0 = info.width * 34 / 100;
    const int x1 = info.width * 66 / 100;
    const int y0 = info.height * 8 / 100;
    const int y1 = info.height * 88 / 100;
    std::vector<float> subject;
    subject.reserve(static_cast<size_t>(x1 - x0) * static_cast<size_t>(y1 - y0));
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const size_t at = (static_cast<size_t>(y) * static_cast<size_t>(info.width) + static_cast<size_t>(x)) * 3;
            const float r = pixels[at];
            const float g = pixels[at + 1];
            const float b = pixels[at + 2];
            const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
            // Terrain is brighter in the day case; foliage and its shadows stay below this band.
            if (luma < 105.0f) subject.push_back(luma);
        }
    }
    if (subject.size() < 400) {
        std::cerr << "[lighting] " << mode << " capture has no visible foliage/terrain subject\n";
        return false;
    }
    std::sort(subject.begin(), subject.end());
    const float median = subject[subject.size() / 2];
    const float p90 = subject[subject.size() * 9 / 10];
    std::cout << "[lighting] " << mode << " subject=" << subject.size()
              << " medianLuma=" << median << " p90=" << p90 << '\n';
    if (median < minMedianLuma || p90 < minMedianLuma + 8.0f) {
        std::cerr << "[lighting] " << mode << " capture is too dark (median " << median
                  << ", expected at least " << minMedianLuma << ")\n";
        return false;
    }
    return true;
}

bool CheckOutlineEdges(const fs::path& path, double cameraX) {
    PpmInfo info;
    std::vector<unsigned char> pixels;
    if (!ReadPpmInfo(path, info, &pixels)) {
        std::cerr << "Missing or invalid outline capture: " << path << '\n';
        return false;
    }

    const auto yellowNear = [&](const glm::dvec2& point) {
        const int x = static_cast<int>(point.x);
        const int y = static_cast<int>(point.y);
        for (int row = std::max(0, y - 2); row <= std::min(info.height - 1, y + 2); ++row) {
            for (int col = std::max(0, x - 2); col <= std::min(info.width - 1, x + 2); ++col) {
                const size_t i = (static_cast<size_t>(row) * info.width + col) * 3;
                if (pixels[i] >= 200 && pixels[i + 1] >= 170 && pixels[i + 2] + 70 < pixels[i + 1])
                    return true;
            }
        }
        return false;
    };

    // The camera looks along +Y with +Z up. Project the known triangle independently of the renderer.
    const glm::dvec2 center(info.width * 0.5, info.height * 0.5);
    const double focalLength = center.y / std::tan(glm::radians(kOutlineFov * 0.5));
    std::array<glm::dvec2, 3> corners{};
    for (size_t i = 0; i < corners.size(); ++i) {
        const auto& p = kOutlineTriangle[i];
        corners[i] = center + glm::dvec2(p.x - cameraX, -p.z) * (focalLength / (p.y - kOutlineCameraY));
    }
    for (size_t i = 0; i < corners.size(); ++i) {
        for (double fraction : {0.25, 0.5, 0.75}) {
            const auto sample = glm::mix(corners[i], corners[(i + 1) % corners.size()], fraction);
            if (!yellowNear(sample)) {
                std::cerr << "No yellow outline at terrain edge (" << sample.x << ", " << sample.y
                          << ") in " << path << '\n';
                return false;
            }
        }
    }
    if (yellowNear((corners[0] + corners[1] + corners[2]) / 3.0)) {
        std::cerr << "Unexpected yellow outline inside the terrain triangle in " << path << '\n';
        return false;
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

int RunOutlineChild(Engine& engine, RenderingServer& renderer, OutlinePresentation& presentation,
                    CBaseEntity& planet, Voxel::VoxelPlanetComponent& component) {
    planet.origin = kOutlineOrigin;
    component.settings.radius = 100.0f;
    component.settings.amplitude = 0.0f;
    component.streaming.enabled = true;
    // Feed one deterministic resident chunk while keeping the camera beyond automatic LOD selection.
    component.streamingSelection.maxViewDistance = 1.0;
    const auto preview = Voxel::VoxelGenerator::GeneratePlanetMesh(component.settings, 16);
    planet.modelIndex = renderer.acquireMesh("PROCEDURAL", "VoxelPlanet", preview.vertices, preview.indices);
    if (planet.modelIndex < 0) return 92;

    std::vector<Vertex> vertices(kOutlineTriangle.size());
    for (size_t i = 0; i < vertices.size(); ++i) {
        vertices[i].pos = kOutlineTriangle[i];
        vertices[i].normal = {0.0f, -1.0f, 0.0f};
    }
    const PlanetChunkKey key{component.settings.id, PlanetCubeFace::NegativeY};
    const uint64_t handle = renderer.acquirePlanetChunkMesh(key, 0, vertices, {0, 1, 2});
    if (!handle) return 93;

    engine.scene.RefreshCaches();
    presentation.outlinedIndex = planet.index;
    Camera& camera = *renderer.GetMainCamera();
    camera.fov = kOutlineFov;
    camera.SetRotation({0.0f, 90.0f, 0.0f});
    camera.Position = kOutlineOrigin + glm::dvec3(kOutlineCameraX[0], kOutlineCameraY, 0.0);
    for (int frame = 0; frame <= kCaptureFrame; ++frame) engine.Render();
    const bool drewFirst = renderer.GetPlanetRenderStats().submittedTriangles == 1;

    camera.Position.x = kOutlineOrigin.x + kOutlineCameraX[1];
    engine.Render();
    const bool drewSecond = renderer.GetPlanetRenderStats().submittedTriangles == 1;
    renderer.releasePlanetChunkMesh(handle);
    if (!drewFirst || !drewSecond) {
        std::cerr << "Expected one solid terrain triangle in each outline capture\n";
        return 94;
    }
    std::cerr << "[planet-preview] outlined one submitted terrain triangle at two camera positions\n";
    return 0;
}

int RunHandoffChild(Engine& engine, RenderingServer& renderer) {
    CBaseEntity* planet = nullptr;
    Voxel::VoxelPlanetComponent* component = nullptr;
    for (auto* entity : engine.scene.entities) {
        if (auto* candidate = entity->GetComponent<Voxel::VoxelPlanetComponent>()) {
            planet = entity;
            component = candidate;
            break;
        }
    }
    if (!component) return 95;

    const auto id = component->settings.id;
    const auto face = PlanetCubeFace::PositiveX;
    const PlanetChunkHierarchy hierarchy(component->settings, component->streamingHierarchy);
    const auto root = hierarchy.RootKey(face);
    const auto children = hierarchy.Children(root);
    constexpr unsigned coarse = 1;
    constexpr unsigned fine = 0x1e;
    auto& selection = component->streamingSelection;
    auto& streaming = component->streaming;
    selection.maxLevel = 0;
    selection.maxChunks = 9;  // Six roots, or five roots and the four +X children.
    streaming.maxResidentChunks = selection.maxChunks;
    streaming.maxUploadsPerUpdate = 1;
    streaming.retirementDelayFrames = 3;
    streaming.generateCollision = false;

    Camera& camera = *renderer.GetMainCamera();
    camera.Position = planet->origin + glm::dvec3(3.0 * component->settings.radius, 0, 0);
    camera.LookAt(planet->origin);
    const auto submitted = [&] {
        unsigned mask = 0;
        for (const auto& key : renderer.GetSubmittedPlanetChunkKeys()) {
            if (key.planetId != id || key.face != face) continue;
            const auto child = std::find(children.begin(), children.end(), key);
            if (key != root && child == children.end())
                throw std::runtime_error("unexpected +X LOD in the submitted cover");
            const unsigned bit = key == root ? coarse : 2u << (child - children.begin());
            if (mask & bit) throw std::runtime_error("duplicate submitted +X chunk");
            mask |= bit;
        }
        return mask;
    };
    const auto pump = [&](const char* phase, unsigned before, unsigned after, const auto& done) {
        for (int attempt = 0; attempt < 120; ++attempt) {
            engine.Render();
            const unsigned mask = submitted();
            if (mask != before && mask != after)
                throw std::runtime_error(std::string(phase) + ": submitted +X has a hole or overlap (mask " +
                    std::to_string(mask) + ')');
            if (done(mask, renderer.GetPlanetStreamingStats(id))) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        throw std::runtime_error(std::string(phase) + ": timed out waiting for handoff");
    };
    const auto checkSubmittedMeshes = [&](bool refined) {
        std::vector<PlanetChunkKey> cover;
        for (int i = 0; i < PlanetCubeFaceCount; ++i) {
            const auto key = hierarchy.RootKey(static_cast<PlanetCubeFace>(i));
            if (refined && key == root) cover.insert(cover.end(), children.begin(), children.end());
            else cover.push_back(key);
        }
        std::vector<uint8_t> masks;
        if (!hierarchy.TransitionMasks(cover, masks)) throw std::runtime_error("unbalanced fixture cover");
        const PlanetDensityField field(component->settings);
        uint64_t expectedTriangles = 0;
        uint64_t unstitchedTriangles = 0;
        for (const auto& key : renderer.GetSubmittedPlanetChunkKeys()) {
            if (key.planetId != id) continue;
            const auto found = std::find(cover.begin(), cover.end(), key);
            if (found == cover.end()) throw std::runtime_error("submitted a key outside the fixture cover");
            const auto mask = masks[found - cover.begin()];
            const auto regular = Voxel::PlanetMeshExtractor::ExtractChunk(
                field, hierarchy, key, streaming.cellsPerChunk).triangleCount;
            unstitchedTriangles += regular;
            expectedTriangles += mask ? Voxel::PlanetMeshExtractor::ExtractChunk(
                field, hierarchy, key, streaming.cellsPerChunk, mask).triangleCount : regular;
        }
        if (refined && expectedTriangles == unstitchedTriangles)
            throw std::runtime_error("fixture did not submit a mixed-LOD transition");
        if (renderer.GetPlanetRenderStats().submittedTriangles != expectedTriangles)
            throw std::runtime_error("submitted triangle counts do not match the stitched cover");
    };
    const auto ready = [](unsigned, const PlanetStreamingStats& stats) { return stats.readyChunks > 0; };
    const auto drained = [](unsigned, const PlanetStreamingStats& stats) {
        return stats.pendingJobs == 0 && stats.readyChunks == 0;
    };
    try {
        pump("coarse warmup", 0, coarse, [](unsigned mask, const PlanetStreamingStats& stats) {
            return mask == coarse && stats.residentChunks == 6;
        });

        selection.maxLevel = 1;
        streaming.maxUploadsPerUpdate = 0;
        pump("delayed refinement", coarse, coarse, ready);
        streaming.maxUploadsPerUpdate = 1;
        pump("partially uploaded refinement", coarse, coarse, [](unsigned, const PlanetStreamingStats& stats) {
            return stats.residentChunks > 6;
        });
        selection.maxLevel = 0;
        pump("refinement reversal", coarse, coarse, [&](unsigned mask, const PlanetStreamingStats& stats) {
            return drained(mask, stats) && stats.residentChunks == 6;
        });

        selection.maxLevel = 1;
        pump("refinement", coarse, fine, [](unsigned mask, const PlanetStreamingStats& stats) {
            return mask == fine && stats.residentChunks == 9;
        });
        checkSubmittedMeshes(true);

        selection.maxLevel = 0;
        streaming.maxUploadsPerUpdate = 0;
        pump("delayed coarsening at full residency", fine, fine, ready);
        selection.maxLevel = 1;
        pump("coarsening reversal", fine, fine, drained);
        selection.maxLevel = 0;
        streaming.maxUploadsPerUpdate = 1;
        pump("coarsening at full residency", fine, coarse, [](unsigned mask, const PlanetStreamingStats& stats) {
            return mask == coarse && stats.residentChunks == 6;
        });
        if (renderer.GetPlanetRenderStats().residentChunks <= 6)
            throw std::runtime_error("coarsening did not exercise deferred retirement");
        checkSubmittedMeshes(false);
    } catch (const std::exception& error) {
        std::cerr << "[planet-handoff] " << error.what() << '\n';
        return 96;
    }
    std::cout << "[planet-handoff] submitted complete +X cover across refinement, coarsening, delays and reversals\n";
    return 0;
}

int RunGroveWorldScatter(Engine& engine, RenderingServer& renderer) {
    for (auto* entity : engine.scene.entities) {
        auto* planet = entity->GetComponent<Voxel::VoxelPlanetComponent>();
        if (!planet || planet->planetScatterLayers.empty()) continue;
        const auto& layer = planet->planetScatterLayers.front();
        const auto frame = planet->ReferenceFrame();
        SurfaceQuery query;
        query.position = frame.ToWorld(glm::normalize(glm::dvec3(-1.0, -1.0, 0.0)) *
            static_cast<double>(planet->settings.radius));
        SurfaceSample surface;
        if (!SamplePlanetSurface(planet->settings, frame, query, surface)) return 97;
        auto& camera = *renderer.GetMainCamera();
        const glm::dvec3 up(surface.up);
        const auto ahead = glm::normalize(glm::cross(glm::dvec3(0.0, 0.0, 1.0), up));
        camera.WorldUp = surface.up;
        camera.Position = surface.position + up * 100.0 - ahead * 120.0;
        camera.LookAt(surface.position + ahead * 200.0);
        const auto settle = [&]() {
            int quiet = 0;
            for (int attempt = 0; attempt < 320 && quiet < 6; ++attempt) {
                engine.Update();
                engine.Render();
                const auto stats = renderer.GetGroveStats();
                const auto streaming = renderer.GetPlanetStreamingStats(planet->settings.id);
                if (layer.providerPlacements > layer.streaming.maxResidentInstances) return false;
                const bool ready = streaming.pendingJobs == 0 && streaming.readyChunks == 0 &&
                    planet->planetScatterStats.pendingJobs == 0 &&
                    layer.providerPlacements > 0 && stats.speciesCount >= 2 && stats.gpuResident &&
                    stats.gpuDrivenSelection && stats.residentInstances > 0 && stats.gpuCullDraws > 0 &&
                    stats.planetTerrainProjected > 0 && stats.planetTerrainDeferred == 0;
                quiet = ready ? quiet + 1 : 0;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return quiet >= 6;
        };
        const auto validateRoots = [&](const char* phase) -> bool {
            const auto stats = renderer.GetGroveStats();
            if (stats.planetTerrainProjected == 0 || stats.planetTerrainDeferred != 0) {
                std::cerr << "[groveworld-scatter] " << phase
                          << " has missing terrain support (" << stats.planetTerrainProjected << " projected, "
                          << stats.planetTerrainDeferred << " deferred)\n";
                return false;
            }
            const auto& canonical = engine.scene.vegetation.Placements();
            const auto& resolved = renderer.GetGroveRenderPlacements();
            const auto& overrides = renderer.GetGroveRenderOverrides();
            if (resolved.size() != canonical.size() || overrides.size() != canonical.size()) {
                std::cerr << "[groveworld-scatter] " << phase << " root cache size mismatch\n";
                return false;
            }
            std::vector<PlanetChunkKey> resident;
            uint64_t revision = 0;
            if (!renderer.GetPlanetChunkResidencySnapshot(planet->settings.id, resident, revision)) return false;
            PlanetChunkHierarchy hierarchy(planet->settings, planet->streamingHierarchy);
            std::vector<uint8_t> masks;
            if (!hierarchy.TransitionMasks(resident, masks)) return false;
            PlanetDensityField field(planet->settings);
            struct Patch {
                Voxel::ChunkMesh mesh;
            };
            std::vector<Patch> patches;
            patches.reserve(resident.size());
            for (std::size_t i = 0; i < resident.size(); ++i) {
                patches.push_back({Voxel::PlanetMeshExtractor::ExtractChunk(
                    field, hierarchy, resident[i], planet->streaming.cellsPerChunk, masks[i])});
            }
            int checked = 0;
            int misses = 0;
            double maxMove = 0.0;
            double maxError = 0.0;
            for (std::size_t i = 0; i < canonical.size(); ++i) {
                if (canonical[i].planetId != planet->settings.id) continue;
                if (!overrides[i].drawable) continue;
                ++checked;
                maxMove = std::max(maxMove, glm::distance(canonical[i].position, resolved[i].position));
                const glm::dvec3 local = frame.ToLocal(resolved[i].position);
                const double radius = glm::length(local);
                if (!(radius > 1e-9)) {
                    ++misses;
                    continue;
                }
                const glm::dvec3 direction = local / radius;
                double bestT = -1.0;
                for (const auto& patch : patches) {
                    for (std::size_t k = 0; k + 2 < patch.mesh.indices.size(); k += 3) {
                        const auto at = [&](std::size_t j) {
                            return glm::dvec3(patch.mesh.vertices[patch.mesh.indices[k + j]].pos);
                        };
                        const glm::dvec3 a = at(0);
                        const glm::dvec3 e1 = at(1) - a;
                        const glm::dvec3 e2 = at(2) - a;
                        const glm::dvec3 p = glm::cross(direction, e2);
                        const double det = glm::dot(e1, p);
                        if (std::abs(det) < 1e-12) continue;
                        const glm::dvec3 tvec = -a;
                        const double u = glm::dot(tvec, p) / det;
                        if (u < -1e-7 || u > 1.0000001) continue;
                        const glm::dvec3 q = glm::cross(tvec, e1);
                        const double w = glm::dot(direction, q) / det;
                        if (w < -1e-7 || u + w > 1.0000001) continue;
                        const double t = glm::dot(e2, q) / det;
                        if (t > bestT) bestT = t;
                    }
                }
                if (bestT > 0.0) maxError = std::max(maxError, std::abs(radius - bestT));
                else ++misses;
            }
            if (checked == 0 || misses != 0 || maxMove < 1.0 || maxError > 0.05) {
                std::cerr << "[groveworld-scatter] " << phase << " roots checked=" << checked
                          << " misses=" << misses << " maxMove=" << maxMove
                          << " maxRadialError=" << maxError << '\n';
                return false;
            }
            std::cout << "[groveworld-scatter] " << phase << " roots=" << checked
                      << " maxCorrection=" << maxMove << " maxRadialError=" << maxError
                      << " indirectDraws=" << stats.gpuCullDraws << '\n';
            return true;
        };

        if (!settle() || !validateRoots("loaded")) {
            std::cerr << "[groveworld-scatter] missing streamed preset draws: " << layer.error << '\n';
            return 99;
        }
        const int originalMaxLevel = planet->streamingSelection.maxLevel;
        if (originalMaxLevel > 0) {
            planet->streamingSelection.maxLevel = 0;
            if (!settle() || !validateRoots("coarsened")) return 99;
        }
        if (originalMaxLevel > 0) {
            planet->streamingSelection.maxLevel = originalMaxLevel;
            if (!settle() || !validateRoots("restored")) return 99;
        }
        return 0;
    }
    std::cerr << "[groveworld-scatter] project has no configured planetary scatter layer\n";
    return 99;
}

int RunLightingCase(Engine& engine, RenderingServer& renderer, bool steep) {
    int renderedFrames = 0;
    CBaseEntity* planetEntity = nullptr;
    Voxel::VoxelPlanetComponent* planet = nullptr;
    for (auto* entity : engine.scene.entities) {
        if (auto* candidate = entity->GetComponent<Voxel::VoxelPlanetComponent>()) {
            planetEntity = entity;
            planet = candidate;
            break;
        }
    }
    if (!planetEntity || !planet) return 90;
    auto& environment = engine.scene.environment;
    environment.primaryPlanetId = planet->settings.id;
    renderer.setActivePlanet(planet->settings.id);
    if (steep) {
        planetEntity->angles = {25.0f, 40.0f, 70.0f};
    } else {
        environment.enableTimeOfDay = true;
        environment.timeOfDayHours = 6.0f;
    }

    const auto settle = [&]() {
        int quiet = 0;
        for (int attempt = 0; attempt < 380 && quiet < 8; ++attempt) {
            engine.Update();
            engine.Render();
            ++renderedFrames;
            const auto streaming = renderer.GetPlanetStreamingStats(planet->settings.id);
            const bool layerReady = planet->planetScatterLayers.empty() ||
                (planet->planetScatterLayers.front().providerPlacements > 0 &&
                 planet->planetScatterStats.pendingJobs == 0);
            const bool ready = streaming.pendingJobs == 0 && streaming.readyChunks == 0 && layerReady;
            quiet = ready ? quiet + 1 : 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return quiet >= 8;
    };
    if (!settle()) {
        std::cerr << "[lighting] scene did not settle for " << (steep ? "steep" : "terminator") << '\n';
        return 91;
    }

    const auto& placements = renderer.GetGroveRenderPlacements();
    const auto frame = planet->ReferenceFrame();
    Grove::Placement target;
    bool found = false;
    double bestScore = 1e9;
    const glm::dvec3 toSun = steep ? glm::dvec3(0.0) :
        glm::normalize(glm::mat3_cast(glm::normalize(frame.orientation)) * glm::dvec3(0.0, 1.0, 0.0));
    for (const auto& placement : placements) {
        if (placement.planetId != planet->settings.id) continue;
        if (steep) {
            target = placement;
            found = true;
            break;
        }
        const double score = std::abs(glm::dot(frame.WorldUpAt(placement.position), toSun) - 0.08);
        if (score < bestScore) {
            bestScore = score;
            target = placement;
            found = true;
        }
    }
    if (!found) {
        std::cerr << "[lighting] no Grove placement was available\n";
        return 92;
    }

    const glm::dvec3 up = frame.WorldUpAt(target.position);
    glm::dvec3 tangent = glm::cross(glm::dvec3(0.0, 0.0, 1.0), up);
    if (glm::length(tangent) < 1e-4) tangent = glm::cross(glm::dvec3(1.0, 0.0, 0.0), up);
    tangent = glm::normalize(tangent);
    auto& camera = *renderer.GetMainCamera();
    camera.WorldUp = glm::vec3(up);
    camera.Position = target.position + up * 3.0 - tangent * 14.0;
    camera.LookAt(target.position + up * 4.5);
    while (renderedFrames <= kLightingCaptureFrame) {
        engine.Update();
        engine.Render();
        ++renderedFrames;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::cerr << "[planet-preview] lighting capture " << (steep ? "steep" : "terminator")
              << " placements=" << placements.size() << '\n';
    return 0;
}

int RunChild(const std::string& fixture, int width, int height, int msaa, const std::string& cameraName) {
    const fs::path cachePath = fs::temp_directory_path() /
        ("crescendo-planet-preview-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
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

    auto outline = cameraName == "outline" ? std::make_unique<OutlinePresentation>() : nullptr;
    auto* outlineView = outline.get();
    std::unique_ptr<NativePresentation> presentation = std::move(outline);
    const bool groveWorld = cameraName == "grove-scatter";
    const bool lighting = cameraName == "lighting-steep" || cameraName == "lighting-terminator";
    if (!presentation) presentation = std::make_unique<EditorUI>(cameraName == "handoff" || groveWorld || lighting);

    Engine engine(nullptr, nullptr);
    if (!engine.Initialize("Planet Preview", width, height, fixture,
                           std::make_unique<RenderingServer>(std::move(presentation))))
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
    const bool handoff = cameraName == "handoff";
    if (!engine.OpenProject((fs::path(fixture) / (handoff || groveWorld || lighting ? "scenes/main.json" : "scene.json")).string(), fixture))
        return 79;
    if (handoff) return RunHandoffChild(engine, *renderer);
    if (groveWorld) return RunGroveWorldScatter(engine, *renderer);
    if (lighting) return RunLightingCase(engine, *renderer, cameraName == "lighting-steep");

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

    if (outlineView) return RunOutlineChild(engine, *renderer, *outlineView, *planet, *planetComponent);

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
                   int width, int height, int msaa, const std::string& cameraName,
                   int captureFrame = kCaptureFrame) {
    fs::remove_all(shotDir);
    fs::create_directories(shotDir);
    const fs::path logPath = shotDir / "child.log";
    const std::string engineRoot = fs::absolute(exe).parent_path().string();
    std::ostringstream command;
    command << "CRESCENDO_ENGINE_ROOT='" << engineRoot << "' "
            << "VK_INSTANCE_LAYERS=VK_LAYER_LUNARG_screenshot "
            << "VK_SCREENSHOT_FRAMES=" << captureFrame;
    if (cameraName == "outline") command << ',' << kCaptureFrame + 1;
    command << " VK_SCREENSHOT_DIR='" << shotDir.string() << "' "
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
    return sawSummary && fs::is_regular_file(shotDir / (std::to_string(captureFrame) + ".ppm"));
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
    bool outline = false;
    bool lighting = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--outline") outline = true;
        else if (std::string(argv[i]) == "--lighting") lighting = true;
        else if (std::string(argv[i]) == "--output" && i + 1 < argc)
            outputDir = fs::weakly_canonical(argv[++i]);
    }

    const fs::path fixture = fs::weakly_canonical(CRESCENDO_PLANET_PREVIEW_FIXTURE);
    if (!fs::is_regular_file(fixture / "scene.json")) {
        std::cerr << "missing planet preview fixture: " << fixture << "\n";
        return 77;
    }
    const fs::path exe = fs::absolute(argv[0]);
    const fs::path root = outputDir.empty()
        ? fs::temp_directory_path() / ("crescendo-planet-preview-parent-" +
              std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))
        : outputDir;
    fs::create_directories(root);

    constexpr int width = 800;
    constexpr int height = 450;
    if (lighting) {
        const fs::path lightingFixture = fixture.parent_path() / "planet_groveworld_foliage";
        bool failed = false;
        for (const auto& [mode, minMedian] : std::array<std::pair<std::string, float>, 2>{{
                {"lighting-steep", 45.0f}, {"lighting-terminator", 25.0f}}}) {
            const fs::path shotDir = root / mode;
            if (!RunScreenshot(exe, lightingFixture, shotDir, width, height, 1, mode, kLightingCaptureFrame) ||
                !CheckLightingCapture(shotDir / (std::to_string(kLightingCaptureFrame) + ".ppm"), mode, minMedian)) {
                std::cerr << "[lighting] capture failed for " << mode << '\n';
                failed = true;
            }
        }
        if (outputDir.empty()) fs::remove_all(root);
        if (failed) return 1;
        std::cout << "planet lighting regression passed\n";
        return 0;
    }
    if (outline) {
        const fs::path shotDir = root / "outline";
        if (!RunScreenshot(exe, fixture, shotDir, width, height, 1, "outline")) {
            std::cerr << "Outline capture failed; child log: " << shotDir / "child.log" << '\n';
            return 1;
        }
        for (size_t i = 0; i < kOutlineCameraX.size(); ++i) {
            if (!CheckOutlineEdges(shotDir / (std::to_string(kCaptureFrame + i) + ".ppm"), kOutlineCameraX[i]))
                return 1;
        }
        std::cout << "[planet-preview] streamed triangle outline aligned at both camera positions\n";
        if (outputDir.empty()) fs::remove_all(root);
        return 0;
    }

    const std::vector<std::string> cameras = {"full", "near-orbit", "horizon", "close",
                                               "hierarchy", "hierarchy-debug", "chunk-render",
                                               "chunk-orbit"};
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

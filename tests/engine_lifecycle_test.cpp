#include "core/Engine.hpp"
#include "IO/ConfigManager.hpp"
#include "IO/MaterialLibrary.hpp"
#include "IO/SceneSerializer.hpp"
#include "IO/VirtualFileSystem.hpp"
#include "deps/json/json.hpp"
#include "modules/gltf/AssetLoader.hpp"
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include "servers/audio/SoundSynth.hpp"
#include "servers/interface/EditorInspectors.hpp"
#include "servers/interface/EditorUI.hpp"
#include "servers/rendering/RenderingServer.hpp"
#include <crescendo/Billboard.hpp>
#include <crescendo/components/RoadSplineComponent.hpp>

#include "stb_image_write.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <numeric>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace Crescendo;
namespace fs = std::filesystem;

namespace {
    int failures = 0;

    void expect(bool condition, const std::string& message) {
        if (!condition) {
            ++failures;
            std::cerr << "FAIL: " << message << "\n";
        } else {
            std::cout << "PASS: " << message << "\n";
        }
    }

    struct FluxLifecycleProbe final : ProjectSession {
        static inline Flux::Runtime* runtime = nullptr;
        static inline Flux::EffectHandle handle;
        static inline bool liveDuringShutdown = false;
        static inline bool advancedDuringUpdate = false;
        static inline std::vector<Billboard> billboards;
        static inline std::size_t billboardGathers = 0;

        ProjectSessionPolicy PolicyFor(const Scene&) const override { return {true}; }
        bool Initialize(const ProjectSessionContext& context, glm::vec3) override {
            Flux::EmitterDefinition emitter;
            emitter.bursts = {{0.0, 1}, {Flux::FixedStepClock::StepSeconds, 1}};
            std::vector<Flux::EmitterDefinition> emitters;
            emitters.push_back(std::move(emitter));
            runtime = &context.flux;
            handle = runtime->Create(std::make_shared<const Flux::EffectDefinition>(1.0, false, std::move(emitters)));
            return runtime->Play(handle);
        }
        void Update(const ProjectSessionContext& context, float, float) override {
            const auto status = context.flux.Status(handle);
            advancedDuringUpdate |= status && status->time > 0.0 && status->particles == 2;
        }
        void GatherBillboards(BillboardSink& sink) const override {
            ++billboardGathers;
            if (billboards.empty()) {
                sink.Submit(nullptr, 0);
                return;
            }
            const auto midpoint = billboards.size() / 2;
            if (midpoint) sink.Submit(billboards.data(), midpoint);
            sink.Submit(billboards.data() + midpoint, billboards.size() - midpoint);
        }
        void Shutdown() override {
            const auto status = runtime->Status(handle);
            liveDuringShutdown = status && status->particles == 2;
        }
    };

    std::unique_ptr<ProjectSession> MakeFluxLifecycleProbe(const Scene&) {
        return std::make_unique<FluxLifecycleProbe>();
    }

    RenderingServer* native_renderer(Engine& engine) {
        return dynamic_cast<RenderingServer*>(engine.renderer.get());
    }

    void dump(const std::string& tag, const RenderingServer::ProjectResourceStats& stats) {
        std::cout << "STATS " << tag
                  << " textures=" << stats.textureBankEntries
                  << " textureMap=" << stats.textureMapEntries
                  << " textureCache=" << stats.textureCacheEntries
                  << " meshCache=" << stats.meshCacheEntries
                  << " meshMap=" << stats.meshMapEntries
                  << " meshes=" << stats.meshEntries
                  << " externalMaterial=" << stats.externalMaterialTextureEntries
                  << " imgui=" << stats.imguiTextureEntries
                  << " projectMaterials=" << stats.projectMaterials
                  << " projectPrograms=" << stats.projectPrograms
                  << " projectPipelines=" << stats.projectPipelines
                  << " retiredProject=" << stats.retiredProjectResources
                  << " sphere=" << stats.materialSphere
                  << " preview=" << stats.materialTexturePreview
                  << " skyDefault=" << stats.skyDefault << "\n";
    }

    bool baseline(const RenderingServer::ProjectResourceStats& stats) {
        return stats.textureBankEntries == 0 && stats.textureMapEntries == 0 &&
               stats.textureCacheEntries == 0 && stats.meshCacheEntries == 0 &&
               stats.meshMapEntries == 0 && stats.meshEntries == 0 &&
               stats.externalMaterialTextureEntries == 0 && stats.imguiTextureEntries == 0 &&
               stats.projectMaterials == 0 && stats.projectPrograms == 0 &&
               stats.projectPipelines == 0 && stats.retiredProjectResources == 0 &&
               !stats.materialSphere && !stats.materialTexturePreview && stats.skyDefault;
    }

    bool same_stats(const RenderingServer::ProjectResourceStats& a,
                    const RenderingServer::ProjectResourceStats& b) {
        return a.textureBankEntries == b.textureBankEntries &&
               a.textureMapEntries == b.textureMapEntries &&
               a.textureCacheEntries == b.textureCacheEntries &&
               a.meshCacheEntries == b.meshCacheEntries &&
               a.meshMapEntries == b.meshMapEntries &&
               a.meshEntries == b.meshEntries &&
               a.externalMaterialTextureEntries == b.externalMaterialTextureEntries &&
               a.imguiTextureEntries == b.imguiTextureEntries &&
               a.projectMaterials == b.projectMaterials &&
               a.projectPrograms == b.projectPrograms &&
               a.projectPipelines == b.projectPipelines &&
               a.retiredProjectResources == b.retiredProjectResources &&
               a.materialSphere == b.materialSphere &&
               a.materialTexturePreview == b.materialTexturePreview &&
               a.skyDefault == b.skyDefault;
    }

    uint32_t find_model_index_count(RenderingServer& renderer, Scene& scene, int* outIndex = nullptr) {
        for (auto* entity : scene.entities) {
            if (!entity || entity->modelIndex < 0) continue;
            if (static_cast<size_t>(entity->modelIndex) >= renderer.meshes.size()) continue;
            if (outIndex) *outIndex = entity->modelIndex;
            return renderer.meshes[entity->modelIndex].indexCount;
        }
        return 0;
    }

    void write_text(const fs::path& path, const std::string& text) {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << text;
    }

    std::string read_text(const fs::path& path) {
        std::ifstream input(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    }

    void write_png(const fs::path& path, int width, int height, unsigned char r,
                   unsigned char g, unsigned char b) {
        std::vector<unsigned char> pixels(static_cast<size_t>(width) * height * 4);
        for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i) {
            pixels[i * 4 + 0] = r;
            pixels[i * 4 + 1] = g;
            pixels[i * 4 + 2] = b;
            pixels[i * 4 + 3] = 255;
        }
        fs::create_directories(path.parent_path());
        if (!stbi_write_png(path.string().c_str(), width, height, 4, pixels.data(), width * 4))
            throw std::runtime_error("stbi_write_png failed: " + path.string());
    }

    void write_hdr(const fs::path& path) {
        std::vector<float> pixels(4 * 4 * 3, 0.5f);
        for (size_t i = 0; i < pixels.size(); i += 3) {
            pixels[i] = 0.8f;
            pixels[i + 1] = 0.7f;
            pixels[i + 2] = 0.6f;
        }
        fs::create_directories(path.parent_path());
        if (!stbi_write_hdr(path.string().c_str(), 4, 4, 3, pixels.data()))
            throw std::runtime_error("stbi_write_hdr failed: " + path.string());
    }

    void write_u16(std::ofstream& out, uint16_t value) {
        out.write(reinterpret_cast<const char*>(&value), sizeof(value));
    }
    void write_u32(std::ofstream& out, uint32_t value) {
        out.write(reinterpret_cast<const char*>(&value), sizeof(value));
    }

    void write_wav(const fs::path& path) {
        constexpr uint32_t sampleRate = 44100;
        constexpr uint32_t sampleCount = 2205;
        constexpr uint16_t channels = 1;
        constexpr uint16_t bitsPerSample = 16;
        const uint32_t dataSize = sampleCount * channels * (bitsPerSample / 8);
        const uint32_t riffSize = 36 + dataSize;
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write("RIFF", 4);
        write_u32(out, riffSize);
        out.write("WAVE", 4);
        out.write("fmt ", 4);
        write_u32(out, 16);
        write_u16(out, 1);
        write_u16(out, channels);
        write_u32(out, sampleRate);
        write_u32(out, sampleRate * channels * (bitsPerSample / 8));
        write_u16(out, channels * (bitsPerSample / 8));
        write_u16(out, bitsPerSample);
        out.write("data", 4);
        write_u32(out, dataSize);
        for (uint32_t i = 0; i < sampleCount; ++i) {
            const float phase = static_cast<float>(i) / static_cast<float>(sampleRate);
            const int16_t sample = static_cast<int16_t>(std::sin(phase * 6.2831853f * 440.0f) * 4000.0f);
            write_u16(out, static_cast<uint16_t>(sample));
        }
    }

    void append_bytes(std::vector<char>& buffer, const void* data, size_t size) {
        const auto* bytes = static_cast<const char*>(data);
        buffer.insert(buffer.end(), bytes, bytes + size);
    }

    void write_gltf(const fs::path& gltfPath, const std::string& binUri,
                    const std::string& imageUri, int triangles, const char* nodes = R"([{"mesh":0}])",
                    bool emissive = false, const char* materialOptions = "", float alphaFactor = 1.0f) {
        const int vertexCount = triangles * 3;
        std::vector<float> positions(static_cast<size_t>(vertexCount) * 3, 0.0f);
        std::vector<float> uvs(static_cast<size_t>(vertexCount) * 2, 0.0f);
        std::vector<uint16_t> indices(static_cast<size_t>(vertexCount));
        std::iota(indices.begin(), indices.end(), static_cast<uint16_t>(0));
        float maxX = 0.0f;
        for (int triangle = 0; triangle < triangles; ++triangle) {
            for (int v = 0; v < 3; ++v) {
                const int index = triangle * 3 + v;
                positions[index * 3 + 0] = (v == 1 ? 1.0f : 0.0f) + triangle * 2.0f;
                positions[index * 3 + 1] = (v == 2 ? 1.0f : 0.0f);
                positions[index * 3 + 2] = 0.0f;
                uvs[index * 2 + 0] = (v == 1 ? 1.0f : 0.0f);
                uvs[index * 2 + 1] = (v == 2 ? 1.0f : 0.0f);
                maxX = std::max(maxX, positions[index * 3 + 0]);
            }
        }
        const size_t positionBytes = positions.size() * sizeof(float);
        const size_t uvBytes = uvs.size() * sizeof(float);
        const size_t indexBytes = indices.size() * sizeof(uint16_t);
        std::vector<char> buffer;
        append_bytes(buffer, positions.data(), positionBytes);
        append_bytes(buffer, uvs.data(), uvBytes);
        append_bytes(buffer, indices.data(), indexBytes);

        const fs::path binPath = (gltfPath.parent_path() / binUri).lexically_normal();
        fs::create_directories(binPath.parent_path());
        {
            std::ofstream out(binPath, std::ios::binary | std::ios::trunc);
            out.write(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        }

        std::ostringstream json;
        json << "{"
             << "\"asset\":{\"version\":\"2.0\"},"
             << "\"scene\":0,"
             << "\"scenes\":[{\"nodes\":[0]}],"
             << "\"nodes\":" << nodes << ","
             << "\"buffers\":[{\"uri\":\"" << binUri << "\",\"byteLength\":" << buffer.size() << "}],"
             << "\"bufferViews\":["
             << "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":" << positionBytes << "},"
             << "{\"buffer\":0,\"byteOffset\":" << positionBytes << ",\"byteLength\":" << uvBytes << "},"
             << "{\"buffer\":0,\"byteOffset\":" << (positionBytes + uvBytes)
             << ",\"byteLength\":" << indexBytes << "}],"
             << "\"accessors\":["
             << "{\"bufferView\":0,\"componentType\":5126,\"count\":" << vertexCount
             << ",\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[" << maxX << ",1,0]},"
             << "{\"bufferView\":1,\"componentType\":5126,\"count\":" << vertexCount
             << ",\"type\":\"VEC2\"},"
             << "{\"bufferView\":2,\"componentType\":5123,\"count\":" << vertexCount
             << ",\"type\":\"SCALAR\"}],"
             << "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"TEXCOORD_0\":1},"
             << "\"indices\":2,\"material\":0}]}],"
             << "\"materials\":[{\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":0},"
             << "\"baseColorFactor\":[1,1,1," << alphaFactor << "]}"
             << (emissive ? ",\"emissiveFactor\":[0.7,0.5,0.2]" : "") << materialOptions << "}],"
             << "\"textures\":[{\"source\":0}],"
             << "\"images\":[{\"uri\":\"" << imageUri << "\"}]"
             << "}";
        write_text(gltfPath, json.str());
    }

    void write_project(const fs::path& root, const std::string& label, int triangles,
                       int textureSize, unsigned char r, unsigned char g, unsigned char b) {
        write_text(root / "project.crescendo",
                   "[Project]\nname = 'Fixture " + label + "'\nstartup_scene = 'scenes/main.json'\n");
        write_text(root / "scenes/main.json",
                   "{\"SceneName\":\"Fixture " + label + "\",\"Entities\":[]}\n");
        write_text(root / "scenes/nested/nested.json",
                   "{\"SceneName\":\"Nested " + label + "\",\"Entities\":[]}\n");
        write_gltf(root / "assets/models/shared.gltf", "meshes/shared.bin", "../textures/shared.png", triangles);
        write_png(root / "assets/textures/shared.png", textureSize, textureSize, r, g, b);
        write_png(root / "assets/ui/shared.png", textureSize, textureSize, r, g, b);
        write_hdr(root / "assets/skies/sky.hdr");
        write_wav(root / "assets/audio/test.wav");
    }

    void write_sidecar_fixture(const fs::path& root) {
        write_gltf(root / "assets/models/sub/sidecar.gltf", "../meshes/tri.bin",
                   "../textures/sidecar.png", 1,
                   R"([{"children":[1,3]},{"translation":[2,0,0],"children":[2]},
                       {"translation":[3,0,0],"mesh":0},{"translation":[-2,0,0]}])");
        write_png(root / "assets/models/textures/sidecar.png", 2, 2, 0, 255, 0);
    }

    struct TemporaryTree {
        fs::path root;
        fs::path originalCwd;

        TemporaryTree() : originalCwd(fs::current_path()) {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            root = fs::temp_directory_path() / ("crescendo-engine-test-" + std::to_string(stamp));
            std::error_code error;
            fs::remove_all(root, error);
            fs::create_directories(root);
        }

        ~TemporaryTree() {
            std::error_code error;
            fs::current_path(originalCwd, error);
            fs::remove_all(root, error);
        }
    };
}

int main() {
#ifndef _WIN32
    if (!std::getenv("DISPLAY") && !std::getenv("WAYLAND_DISPLAY")) {
        std::cerr << "SKIP: Engine lifecycle test requires a display server (DISPLAY or WAYLAND_DISPLAY).\n";
        return 77;
    }
#endif

    TemporaryTree fixture;
    const fs::path base = fixture.root;
    const fs::path A = base / "A";
    const fs::path B = base / "B";
    write_project(A, "A", 1, 4, 255, 0, 0);
    write_project(B, "B", 2, 8, 0, 0, 255);
    write_sidecar_fixture(A);
    fs::copy_file(fs::path(CRESCENDO_PROJECT_TEXTURE_FIXTURE), A / "assets/textures/project_color.ktx2");
    write_text(A / "assets/textures/invalid.png", "not an image");
    write_text(A / "scenes/bad_entities.json", "{\"SceneName\":\"Bad\",\"Entities\":[null]}\n");
    write_text(A / "scenes/malformed.json", "{\"SceneName\":\"Broken\",\"Entities\":[\n");
    write_text(base / "outside/secret.glb", "outside");
    fs::create_directory_symlink(base / "outside", B / "link_out");
    write_text(B / "scenes/invalid_namespace.json",
               "{\"SceneName\":\"InvalidNamespace\",\"Entities\":[{\"ClassName\":\"prop_static\","
               "\"TargetName\":\"BadNamespace\",\"ModelPath\":\"engine://assets/models/shared.gltf\","
               "\"Transform\":{\"Position\":[0,0,0],\"Rotation\":[0,0,0],\"Scale\":[1,1,1]}}]}\n");
    write_text(B / "scenes/escaping_reference.json",
               "{\"SceneName\":\"EscapingReference\",\"Entities\":[{\"ClassName\":\"prop_static\","
               "\"TargetName\":\"BadEscape\",\"ModelPath\":\"project://../outside/secret.glb\","
               "\"Transform\":{\"Position\":[0,0,0],\"Rotation\":[0,0,0],\"Scale\":[1,1,1]}}]}\n");
    write_text(B / "scenes/malformed_reference.json",
               "{\"SceneName\":\"MalformedReference\",\"Entities\":[{\"ClassName\":\"prop_static\","
               "\"TargetName\":\"BadMalformed\",\"ModelPath\":\"project://\","
               "\"Transform\":{\"Position\":[0,0,0],\"Rotation\":[0,0,0],\"Scale\":[1,1,1]}}]}\n");
    write_text(B / "scenes/symlink_reference.json",
               "{\"SceneName\":\"SymlinkReference\",\"Entities\":[{\"ClassName\":\"prop_static\","
               "\"TargetName\":\"BadSymlink\",\"ModelPath\":\"link_out/secret.glb\","
               "\"Transform\":{\"Position\":[0,0,0],\"Rotation\":[0,0,0],\"Scale\":[1,1,1]}}]}\n");
    write_text(B / "scenes/missing_required_model.json",
               "{\"SceneName\":\"MissingRequiredModel\",\"Entities\":[{\"ClassName\":\"prop_static\","
               "\"TargetName\":\"MissingModel\",\"ModelPath\":\"assets/models/missing.glb\","
               "\"Transform\":{\"Position\":[0,0,0],\"Rotation\":[0,0,0],\"Scale\":[1,1,1]}}]}\n");
    write_text(B / "scenes/optional_missing_texture.json",
               "{\"SceneName\":\"OptionalMissingTexture\",\"Entities\":[{\"ClassName\":\"prop_static\","
               "\"TargetName\":\"OptionalTexture\",\"Material\":{\"TextureOverrides\":{\"BaseColor\":\"assets/textures/missing.png\"}},"
               "\"Transform\":{\"Position\":[0,0,0],\"Rotation\":[0,0,0],\"Scale\":[1,1,1]}}]}\n");

    const auto fixtureRoot = fs::canonical(base);
    if (SDL_setenv("XDG_CONFIG_HOME", (fixtureRoot / "userconfig").string().c_str(), 1) != 0 ||
        SDL_setenv("XDG_CACHE_HOME", (fixtureRoot / "usercache").string().c_str(), 1) != 0) {
        std::cerr << "FAIL: could not isolate lifecycle test settings and cache\n";
        return 1;
    }

    Engine engine(&MakeFluxLifecycleProbe);
    expect(engine.Initialize("Phase2Harness", 1280, 720, "",
                             std::make_unique<RenderingServer>(std::make_unique<EditorUI>())), "engine initialize");
    auto* renderer = native_renderer(engine);
    expect(renderer != nullptr, "native renderer available");
    if (!renderer) return 1;
    const auto initial = renderer->GetProjectResourceStats();
    dump("initial", initial);
    expect(baseline(initial), "initial renderer projection resources baseline");
    expect(engine.currentProjectRoot.empty(), "no active project after neutral initialize");

    expect(engine.OpenProject((A / "scenes/main.json").string(), A.string()), "load project A");
    expect(fs::path(engine.currentProjectRoot) == fs::canonical(A), "project A root canonical");
    expect(engine.scene.name == "Fixture A", "project A scene loaded");

    const int textureA = renderer->acquireTexture("assets/textures/shared.png");
    expect(textureA > 0, "project A texture acquired");
    const auto previewA = renderer->requestMaterialTexturePreview(textureA, 0, MaterialTextureChannel::RGB, false);
    expect(previewA.texture != VK_NULL_HANDLE && previewA.sourceExtent.width == 4 &&
               previewA.sourceExtent.height == 4,
           "project A texture preview has 4x4 extent");
    expect(renderer->getImGuiTextureID("assets/ui/shared.png") != nullptr,
           "project A ImGui texture descriptor cached");

    AssetLoader::loadModel(renderer, "assets/models/shared.gltf", &engine.scene);
    int modelA = -1;
    const uint32_t countA = find_model_index_count(*renderer, engine.scene, &modelA);
    expect(modelA >= 0 && countA > 0, "project A model acquired");
    {
        // All materials use the same PNG. Equal effective thresholds share mips even
        // across model paths, while opaque color and a higher threshold do not.
        const auto maskedTexture = [&](const char* name, const char* alpha, float factor) {
            const std::string path = std::string("assets/models/") + name + ".gltf";
            write_gltf(A / path, "meshes/mask.bin", "../textures/shared.png", 1,
                       R"([{"mesh":0}])", false, alpha, factor);
            const auto textures = AssetLoader::loadMaterialTextures(renderer, {path, 0, 0});
            return textures ? (*textures)[0] : 0;
        };
        const auto opaque = AssetLoader::loadMaterialTextures(renderer, {"assets/models/shared.gltf", 0, 0});
        const int mask = maskedTexture("mask", R"(,"alphaMode":"MASK","alphaCutoff":0.5)", 1.0f);
        const int sameMask = maskedTexture("same-mask", R"(,"alphaMode":"MASK","alphaCutoff":0.25)", 0.5f);
        const int stricterMask = maskedTexture("stricter-mask", R"(,"alphaMode":"MASK","alphaCutoff":0.5)", 0.75f);
        expect(opaque && (*opaque)[0] > 0 && mask > 0 && mask == sameMask && mask != (*opaque)[0] &&
                   stricterMask > 0 && stricterMask != mask && stricterMask != (*opaque)[0],
               "shared glTF PNG caches MASK mip variants by effective cutoff and keeps opaque color separate");
    }
    const size_t entitiesBeforeSidecar = engine.scene.entities.size();
    AssetLoader::loadModel(renderer, "assets/models/sub/sidecar.gltf", &engine.scene);
    const bool importedHierarchy = engine.scene.entities.size() == entitiesBeforeSidecar + 4;
    expect(importedHierarchy, "project A model-relative glTF hierarchy loaded");
    expect(renderer->meshes.back().indexCount == 3, "sidecar glTF mesh has expected triangle");
    if (importedHierarchy) {
        auto* root = engine.scene.entities[entitiesBeforeSidecar];
        auto* branch = engine.scene.entities[entitiesBeforeSidecar + 1];
        auto* mesh = engine.scene.entities[entitiesBeforeSidecar + 2];
        auto* sibling = engine.scene.entities[entitiesBeforeSidecar + 3];
        auto* physics = engine.scene.physics;
        const glm::dvec3 groupDelta(4.0, 7.0, 3.0);
        TranslateEntityHierarchy(*root, groupDelta, physics);
        expect(root->origin == groupDelta && branch->origin == groupDelta + glm::dvec3(2, 0, 0) &&
                   mesh->origin == groupDelta + glm::dvec3(5, 0, 0) &&
                   sibling->origin == groupDelta + glm::dvec3(-2, 0, 0),
               "moving an imported root translates every descendant without changing offsets");

        const glm::dvec3 branchDelta(-1.0, 2.0, 5.0);
        TranslateEntityHierarchy(*branch, branchDelta, physics);
        const glm::dvec3 meshPosition = groupDelta + branchDelta + glm::dvec3(5, 0, 0);
        expect(root->origin == groupDelta && sibling->origin == groupDelta + glm::dvec3(-2, 0, 0) &&
                   branch->origin == groupDelta + branchDelta + glm::dvec3(2, 0, 0) &&
                   mesh->origin == meshPosition,
               "moving an imported child leaves its ancestors and siblings in place");

        const auto body = physics->entityBodyMap.find(mesh->index);
        expect(body != physics->entityBodyMap.end() &&
                   physics->bodyInterface->GetPosition(body->second) ==
                       JPH::RVec3(meshPosition.x, meshPosition.y, meshPosition.z),
               "the translated grandchild's collider follows its mesh");

        const auto meshRotationBefore = glm::quat(glm::radians(mesh->angles));
        const auto quarterTurn = glm::angleAxis(glm::half_pi<float>(), glm::vec3(0, 0, 1));
        const auto branchOffset = branch->origin - root->origin;
        const auto meshOffset = mesh->origin - root->origin;
        const auto siblingOffset = sibling->origin - root->origin;
        const auto rotatedOffset = [](const glm::dvec3& offset) {
            return glm::dvec3(-offset.y, offset.x, offset.z);
        };
        const auto near = [](const glm::dvec3& actual, const glm::dvec3& expected) {
            return glm::length(actual - expected) < 1e-5;
        };
        SetEntityHierarchyRotationScale(*root, root->angles + glm::vec3(0, 0, 90), root->scale, physics);
        expect(near(root->origin, groupDelta) &&
                   near(branch->origin, groupDelta + rotatedOffset(branchOffset)) &&
                   near(mesh->origin, groupDelta + rotatedOffset(meshOffset)) &&
                   near(sibling->origin, groupDelta + rotatedOffset(siblingOffset)) &&
                   std::abs(glm::dot(glm::quat(glm::radians(mesh->angles)), quarterTurn * meshRotationBefore)) > 0.99999f,
               "rotating an imported root orbits and reorients all descendants");

        const auto branchPivot = branch->origin;
        const auto siblingBeforeScale = sibling->origin;
        const glm::vec3 meshScaleBefore = mesh->scale;
        const glm::vec3 scaleFactors(2, 3, 4);
        const auto branchBasis = glm::dquat(glm::radians(glm::dvec3(branch->angles)));
        const auto meshRelative = glm::conjugate(branchBasis) * (mesh->origin - branchPivot);
        const auto scaledPosition = branchPivot + branchBasis * (meshRelative * glm::dvec3(scaleFactors));
        SetEntityHierarchyRotationScale(*branch, branch->angles, branch->scale * scaleFactors, physics);
        expect(near(root->origin, groupDelta) && near(branch->origin, branchPivot) &&
                   near(sibling->origin, siblingBeforeScale) && near(mesh->origin, scaledPosition) &&
                   near(mesh->scale, meshScaleBefore * scaleFactors),
               "scaling a rotated child in its own axes resizes and repositions only its descendants");

        if (body != physics->entityBodyMap.end()) {
            const auto position = physics->bodyInterface->GetPosition(body->second);
            const auto rotation = physics->bodyInterface->GetRotation(body->second);
            const auto shape = physics->bodyInterface->GetShape(body->second);
            const auto bounds = shape->GetLocalBounds();
            expect(near(glm::dvec3(position.GetX(), position.GetY(), position.GetZ()), scaledPosition) &&
                       std::abs(glm::dot(glm::quat(rotation.GetW(), rotation.GetX(), rotation.GetY(), rotation.GetZ()),
                                         quarterTurn * meshRotationBefore)) > 0.99999f &&
                       near(PhysicsServer::ToGlm(bounds.mMax - bounds.mMin),
                            glm::abs(meshScaleBefore * scaleFactors) * glm::vec3(1, 1, 0)),
                   "the grandchild collider follows the new pose and dimensions");
        }
    }

    bool allCanonicalModelPaths = true;
    size_t canonicalModelCount = 0;
    for (const auto* entity : engine.scene.entities) {
        if (!entity || entity->modelPath.empty()) continue;
        ++canonicalModelCount;
        if (entity->modelPath.rfind("project://", 0) != 0) allCanonicalModelPaths = false;
    }
    expect(canonicalModelCount > 0 && allCanonicalModelPaths,
           "loaded model paths use canonical project references");

    CBaseEntity materialReferenceCheck;
    materialReferenceCheck.materialTextureOverrides[0] = (A / "assets/textures/shared.png").string();
    nlohmann::json materialReferenceRecord;
    expect(WriteMaterial(materialReferenceRecord, materialReferenceCheck),
           "material serialization accepts in-project absolute texture reference");
    expect(materialReferenceRecord["Material"]["TextureOverrides"]["BaseColor"] ==
               "project://assets/textures/shared.png",
           "material texture override serializes as canonical project URI");

    const fs::path portableScene = A / "scenes/portable.json";
    SceneSerializer serializer(&engine.scene, renderer);
    expect(serializer.Serialize(portableScene.string()), "portable scene serialization succeeds");
    bool savedPortable = true;
    size_t savedModelPaths = 0;
    try {
        std::ifstream input(portableScene);
        nlohmann::json saved;
        input >> saved;
        for (const auto& entity : saved.at("Entities")) {
            if (!entity.contains("ModelPath")) continue;
            ++savedModelPaths;
            if (entity.at("ModelPath").get<std::string>().rfind("project://", 0) != 0)
                savedPortable = false;
        }
    } catch (const std::exception&) {
        savedPortable = false;
    }
    expect(savedModelPaths > 0 && savedPortable, "saved scene model references are portable project URIs");

    Scene roundtripScene;
    SceneSerializer roundtripSerializer(&roundtripScene, renderer);
    expect(roundtripSerializer.Deserialize(portableScene.string()), "portable scene deserialization succeeds");
    bool roundtripCanonical = !roundtripScene.entities.empty();
    for (const auto* entity : roundtripScene.entities) {
        if (entity && !entity->modelPath.empty() && entity->modelPath.rfind("project://", 0) != 0)
            roundtripCanonical = false;
    }
    expect(roundtripCanonical, "roundtripped scene keeps canonical project references");

    Scene absoluteImportScene;
    AssetLoader::loadModel(renderer, (A / "assets/models/shared.gltf").string(), &absoluteImportScene);
    bool absoluteImportCanonical = !absoluteImportScene.entities.empty();
    for (const auto* entity : absoluteImportScene.entities) {
        if (entity && !entity->modelPath.empty() && entity->modelPath.rfind("project://", 0) != 0)
            absoluteImportCanonical = false;
    }
    expect(absoluteImportCanonical, "AssetLoader canonicalizes absolute in-project import paths");

    Scene invalidReferenceScene;
    CBaseEntity* invalidReferenceEntity = invalidReferenceScene.CreateEntity("prop_static");
    invalidReferenceEntity->modelPath = (base / "outside/model.gltf").string();
    invalidReferenceEntity->modelMesh = 0;
    invalidReferenceEntity->modelPrimitive = 0;
    const fs::path protectedScene = A / "scenes/protected.json";
    const std::string protectedSceneText = "{\"SceneName\":\"Preserved\",\"Entities\":[]}\n";
    write_text(protectedScene, protectedSceneText);
    SceneSerializer invalidReferenceSerializer(&invalidReferenceScene, renderer);
    expect(!invalidReferenceSerializer.Serialize(protectedScene.string()),
           "scene serialization rejects out-of-project model references");
    expect(read_text(protectedScene) == protectedSceneText,
           "invalid scene reference does not partially overwrite saved scene");

    TextureFiltering filtering;
    filtering.texture = TextureFilter::Nearest;
    filtering.mip = TextureFilter::Linear;
    expect(ConfigManager::saveTextureFiltering(A.string(), filtering), "project texture filtering config persists");
    const auto reloadedFiltering = ConfigManager::loadTextureFiltering(A.string());
    expect(reloadedFiltering.texture == TextureFilter::Nearest && reloadedFiltering.mip == TextureFilter::Linear,
           "project texture filtering config reloads through VFS");

    ShadowSettings shadowSettings;
    shadowSettings.atlasResolution = 1024;
    shadowSettings.rectangleDistance = 42.0f;
    shadowSettings.rectangleEdgeBlend = 0.25f;
    expect(ConfigManager::saveShadowSettings(A.string(), shadowSettings), "project shadow config persists");
    const auto reloadedShadows = ConfigManager::loadShadowSettings(A.string(), 150.0f);
    expect(reloadedShadows.atlasResolution == 1024 && std::fabs(reloadedShadows.rectangleDistance - 42.0f) < 0.01f,
           "project shadow config reloads through VFS");

    RetroRenderingSettings retroSettings;
    retroSettings.enabled = true;
    retroSettings.renderHeight = 240;
    retroSettings.nearestUpscaling = false;
    retroSettings.orderedDither = false;
    retroSettings.quantize5Bit = false;
    expect(ConfigManager::saveRetroRendering(A.string(), retroSettings), "project retro config persists");
    const auto reloadedRetro = ConfigManager::loadRetroRendering(A.string());
    expect(reloadedRetro.enabled && reloadedRetro.renderHeight == 240 && !reloadedRetro.nearestUpscaling,
           "project retro config reloads through VFS");

    CBaseEntity presetSource;
    presetSource.albedoColor = glm::vec3(0.25f, 0.5f, 0.75f);
    presetSource.roughness = 0.42f;
    presetSource.metallic = 0.33f;
    expect(MaterialLibrary::Save("PortablePreset", presetSource).empty(),
           "material preset saves through project VFS");
    std::string libraryError;
    const auto presets = MaterialLibrary::List(libraryError);
    expect(libraryError.empty() && std::find(presets.begin(), presets.end(), "PortablePreset") != presets.end(),
           "material preset appears in VFS directory listing");
    CBaseEntity restoredPreset;
    expect(MaterialLibrary::Apply("PortablePreset", restoredPreset, *renderer).empty(),
           "material preset applies through project VFS");
    expect(glm::distance(restoredPreset.albedoColor, presetSource.albedoColor) < 1e-4f &&
               std::fabs(restoredPreset.roughness - presetSource.roughness) < 1e-4f,
           "material preset restores saved fields");

    SynthSoundParams synthPreset = SoundSynth::GetPresetLaser();
    synthPreset.baseFreq = 432.0f;
    synthPreset.targetFilepath = "project://assets/audio/portable_sound.wav";
    expect(SoundSynth::SavePresetFile("project://tags/audio/laser_preset.json", synthPreset),
           "synth preset saves through project VFS");
    SynthSoundParams loadedSynth;
    expect(SoundSynth::LoadPresetFile("project://tags/audio/laser_preset.json", loadedSynth) &&
               std::fabs(loadedSynth.baseFreq - 432.0f) < 0.01f,
           "synth preset reloads through project VFS");
    const std::vector<int16_t> exportPcm(128, 0);
    expect(SoundSynth::WriteWavFile("project://assets/audio/export_test.wav", exportPcm, 44100),
           "WAV export writes through project VFS");
    expect(VirtualFileSystem::Get().FileSize("project://assets/audio/export_test.wav").value_or(0) >= 44,
           "WAV export exists at project cache path");
    expect(SoundSynth::WriteWavFile((A / "assets/audio/absolute_export.wav").string(), exportPcm, 44100),
           "WAV export accepts explicit external absolute path");
    engine.audioServer.GenerateProceduralSounds(true);
    expect(VirtualFileSystem::Get().Exists("project://assets/audio/footstep.wav") &&
               VirtualFileSystem::Get().FileSize("project://assets/audio/footstep.wav").value_or(0) > 0,
           "procedural audio generates into project VFS");

    if (!engine.scene.entities.empty()) {
        const auto* materialEntity = engine.scene.entities.back();
        expect(materialEntity != nullptr, "material entity available");
        if (materialEntity) {
            const VkDescriptorSet thumbnail = renderer->requestMaterialThumbnail(*materialEntity, 0);
            expect(thumbnail != VK_NULL_HANDLE, "material thumbnail preview descriptor created");
            const VkDescriptorSet sphere = renderer->requestMaterialSphere(*materialEntity, 0.45f, 0.18f);
            expect(sphere != VK_NULL_HANDLE, "Material Studio descriptor created");
        }
    }
    const auto statsA = renderer->GetProjectResourceStats();
    dump("projectA", statsA);
    expect(statsA.textureBankEntries > 0 && statsA.textureMapEntries > 0, "project A textures tracked");
    expect(statsA.meshEntries > 0 && statsA.meshMapEntries > 0, "project A meshes tracked");
    expect(statsA.imguiTextureEntries > 0, "project A ImGui descriptors tracked");
    expect(statsA.materialSphere && statsA.materialTexturePreview && statsA.skyDefault,
           "project A preview/default sky state");

    renderer->loadSkybox("assets/skies/sky.hdr", &engine.scene);
    const auto statsSky = renderer->GetProjectResourceStats();
    expect(!statsSky.skyDefault, "HDR sky resource replaces default sky");
    expect(engine.audioServer.LoadAmbientSound("assets/audio/test.wav"), "project A audio resolved and loaded");
    engine.audioServer.PlayAmbientSound();
    expect(engine.audioServer.LoadSpatialEmitter("assets/audio/test.wav", glm::vec3(0.0f)),
           "project A spatial audio resolved and loaded");
    engine.audioServer.PlaySpatialEmitters();
    engine.audioServer.StartVehicleEngine("assets/audio/test.wav", 1.0f);
    engine.audioServer.StartTireScrub("assets/audio/test.wav");
    expect(engine.audioServer.HasAmbientSound() && engine.audioServer.HasSpatialEmitters() &&
               engine.audioServer.HasVehicleEngineSound() && engine.audioServer.HasTireScrubSound(),
           "project A audio resources active before switch");

    {
        write_gltf(A / "assets/models/lamp.gltf", "meshes/lamp.bin",
                   "../textures/shared.png", 1, R"([{"mesh":0}])", true);
        auto* roadEntity = engine.scene.CreateEntity("road_spline");
        auto* road = roadEntity->AddComponent<RoadSplineComponent>(*renderer, engine.scene);
        RoadSplineSettings roadSettings;
        roadSettings.points = {{{0, 0, 0}}, {{60, 0, 0}}};
        roadSettings.lights.model = "assets/models/lamp.gltf";
        roadSettings.lights.spacing = 20.0f;
        const auto environmentBeforeRoadLightTest = engine.scene.environment;
        engine.scene.environment.enableTimeOfDay = false;
        const char* placed = road->Commit(roadSettings);
        const auto& fixtures = road->LightFixtures();
        expect(!placed && fixtures.size() == 6 &&
                   glm::distance(fixtures[0]->origin, glm::dvec3(10, -7.5, 0)) < 1e-6 &&
                   glm::distance(fixtures[4]->origin, glm::dvec3(50, -7.5, 0)) < 1e-6 &&
                   fixtures[1]->SpotDirection().y > 0.0f && fixtures[1]->SpotDirection().z < 0.0f,
               "road light fixtures repeat along the right edge and aim down toward the road");
        expect(fixtures[0]->emissiveRadiance.r > 0.5f && fixtures[1]->emission == 4.0f,
               "track lamp materials and emitters start lit outside time-of-day");
        engine.scene.environment.skyType = SkyType::Procedural;
        engine.scene.environment.enableTimeOfDay = true;
        engine.scene.environment.timeOfDayHours = 12.0f;
        engine.Render();
        expect(glm::length(fixtures[0]->emissiveRadiance) == 0.0f && fixtures[1]->emission == 0.0f,
               "track lamps and emitters turn dark during procedural daylight");
        engine.scene.environment.timeOfDayHours = 20.0f;
        engine.Render();
        expect(fixtures[0]->emissiveRadiance.r > 0.5f && fixtures[1]->emission == 4.0f,
               "track lamps restore at night");
        engine.scene.environment.timeOfDayHours = 6.0f;
        engine.Render();
        expect(fixtures[0]->emissiveRadiance.r == 0.0f && fixtures[1]->emission == 0.0f,
               "track lamps stay dark at sunrise and turn off at 06:00");
        engine.scene.environment.timeOfDayHours = 18.0f;
        engine.Render();
        expect(fixtures[0]->emissiveRadiance.r > 0.5f && fixtures[1]->emission == 4.0f,
               "track lamps turn on at 18:00");
        engine.scene.environment = environmentBeforeRoadLightTest;
        road->SyncLighting(engine.scene.environment);

        roadSettings.lights.model = "assets/models/sub/sidecar.gltf";
        roadSettings.width = 14.0f;
        const char* swapped = road->Commit(roadSettings);
        const int swappedMesh = fixtures.empty() ? -1 : fixtures.front()->modelIndex;
        expect(!swapped && swappedMesh >= 0 && swappedMesh != modelA && fixtures.size() == 6 &&
                   glm::distance(fixtures.front()->origin, glm::dvec3(10, -14.5, 0)) < 1e-6,
               "swapping the light model replaces its mesh and preserves the replacement's glTF node offset");

        auto badModel = road->Settings();
        badModel.lights.model = "assets/models/missing.glb";
        expect(road->Commit(std::move(badModel)) &&
                   road->Settings().lights.model == "project://assets/models/sub/sidecar.gltf" &&
                   !fixtures.empty() && fixtures.front()->modelIndex == swappedMesh,
               "a failed model swap leaves the committed lights in place");

        const auto litScene = A / "scenes/lit-road.json";
        expect(serializer.Serialize(litScene.string()), "save a scene with road lights");
        {
            Scene restored;
            SceneSerializer restoredSerializer(&restored, renderer);
            expect(restoredSerializer.Deserialize(litScene.string()), "reload a scene with road lights");
            const auto* restoredRoad = restored.entities.empty() ? nullptr :
                restored.entities.back()->GetComponent<RoadSplineComponent>();
            expect(restored.entities.size() == engine.scene.entities.size() && restoredRoad &&
                       restoredRoad->Settings().lights == road->Settings().lights &&
                       restoredRoad->LightFixtures().size() == 6,
                   "road light settings round-trip and regenerate without saving duplicate scene entities");
        }
        engine.Render();

        roadSettings.lights.model.clear();
        expect(!road->Commit(roadSettings) && fixtures.empty(), "removing the model removes its poles and emitters");
        engine.scene.DeleteEntity(roadEntity->index);
    }
    renderer->SetMSAASamples(VK_SAMPLE_COUNT_1_BIT);
    renderer->SetMSAASamples(VK_SAMPLE_COUNT_4_BIT);
    expect(renderer->msaaSamples == VK_SAMPLE_COUNT_4_BIT, "MSAA switched 1x -> 4x");

    expect(engine.OpenProject((B / "scenes/main.json").string(), B.string()), "switch to project B");
    expect(fs::path(engine.currentProjectRoot) == fs::canonical(B), "project B root canonical");
    expect(engine.scene.name == "Fixture B", "project B scene loaded");
    const auto statsAfterSwitch = renderer->GetProjectResourceStats();
    dump("afterSwitchToB", statsAfterSwitch);
    expect(baseline(statsAfterSwitch), "project B starts from clean renderer baseline after switch");
    expect(!engine.audioServer.HasAmbientSound() && !engine.audioServer.HasSpatialEmitters() &&
               !engine.audioServer.HasVehicleEngineSound() && !engine.audioServer.HasTireScrubSound(),
           "project switch stops and clears outgoing audio");

    const int textureB = renderer->acquireTexture("assets/textures/shared.png");
    expect(textureB > 0, "project B texture acquired");
    const auto previewB = renderer->requestMaterialTexturePreview(textureB, 0, MaterialTextureChannel::RGB, false);
    expect(previewB.texture != VK_NULL_HANDLE && previewB.sourceExtent.width == 8 &&
               previewB.sourceExtent.height == 8,
           "project B texture preview has 8x8 extent");
    expect(renderer->getImGuiTextureID("assets/ui/shared.png") != nullptr,
           "project B ImGui texture descriptor cached");

    AssetLoader::loadModel(renderer, "assets/models/shared.gltf", &engine.scene);
    int modelB = -1;
    const uint32_t countB = find_model_index_count(*renderer, engine.scene, &modelB);
    expect(modelB >= 0 && countB > 0 && countB != countA, "project B model differs from project A model");
    const auto statsB = renderer->GetProjectResourceStats();
    dump("projectB", statsB);
    renderer->loadSkybox("assets/skies/sky.hdr", &engine.scene);
    engine.Render();

    expect(engine.OpenProject((A / "scenes/nested/nested.json").string(), ""),
           "nested scene opens using manifest root");
    expect(fs::path(engine.currentProjectRoot) == fs::canonical(A), "nested scene keeps project A root");
    expect(engine.scene.name == "Nested A", "nested scene loaded");

    expect(engine.OpenProject((A / "scenes/main.json").string(), A.string()),
           "reopen project A before invalid request");
    const std::string currentRoot = engine.currentProjectRoot;
    const std::string currentSceneName = engine.scene.name;
    expect(!engine.OpenProject((A / "scenes/missing.json").string(), A.string()),
           "missing scene preflight fails");
    expect(engine.currentProjectRoot == currentRoot && engine.scene.name == currentSceneName,
           "missing scene preserves current project");
    expect(!engine.OpenProject((A / "scenes/malformed.json").string(), A.string()),
           "malformed scene preflight fails");
    expect(engine.currentProjectRoot == currentRoot && engine.scene.name == currentSceneName,
           "malformed scene preserves current project");

    const auto expect_preflight_reject = [&](const fs::path& candidateScene, const fs::path& candidateRoot,
                                             const std::string& label) {
        const std::string activeRoot = engine.currentProjectRoot;
        const std::string activeName = engine.scene.name;
        const size_t activeEntities = engine.scene.entities.size();
        const auto activeStats = renderer->GetProjectResourceStats();
        expect(!engine.OpenProject(candidateScene.string(), candidateRoot.string()),
               label + " candidate rejected by preflight");
        expect(engine.currentProjectRoot == activeRoot && engine.scene.name == activeName &&
                   engine.scene.entities.size() == activeEntities &&
                   VirtualFileSystem::Get().GetProjectRoot() == activeRoot &&
                   same_stats(renderer->GetProjectResourceStats(), activeStats) &&
                   !VirtualFileSystem::Get().ReadFile("project://assets/textures/shared.png").empty(),
               label + " preserves active project and resources");
    };
    expect_preflight_reject(B / "scenes/invalid_namespace.json", B, "invalid namespace");
    expect_preflight_reject(B / "scenes/escaping_reference.json", B, "escaping project reference");
    expect_preflight_reject(B / "scenes/malformed_reference.json", B, "malformed project reference");
    expect_preflight_reject(B / "scenes/symlink_reference.json", B, "symlink escape reference");
    expect_preflight_reject(B / "scenes/missing_required_model.json", B, "missing required model");
    expect(SceneSerializer::ValidateProjectFile((B / "scenes/optional_missing_texture.json").string(), B.string()),
           "optional missing texture reference is accepted by preflight");

    expect(!engine.OpenProject((A / "scenes/bad_entities.json").string(), A.string()),
           "post-teardown restore failure returns false");
    expect(engine.currentProjectRoot.empty(), "post-teardown failure restores neutral project root");
    const auto statsRecovered = renderer->GetProjectResourceStats();
    dump("postTeardownRecovery", statsRecovered);
    expect(baseline(statsRecovered), "post-teardown recovery restores renderer baseline");

    const auto playWithFlux = [&]() {
        FluxLifecycleProbe::liveDuringShutdown = false;
        FluxLifecycleProbe::advancedDuringUpdate = false;
        engine.currentState = EngineState::Playing;
        engine.Update();
        const auto handle = FluxLifecycleProbe::handle;
        const auto status = FluxLifecycleProbe::runtime ? FluxLifecycleProbe::runtime->Status(handle) : std::nullopt;
        expect(status && status->particles == 1, "Play exposes a live scene-owned Flux effect");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        do {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            engine.Update();
        } while (!FluxLifecycleProbe::advancedDuringUpdate && std::chrono::steady_clock::now() < deadline);
        expect(FluxLifecycleProbe::advancedDuringUpdate,
               "Engine advances automatic Flux and fires the delayed burst before session Update");
        return handle;
    };
    const auto expectFluxTeardown = [&](Flux::EffectHandle handle) {
        expect(FluxLifecycleProbe::liveDuringShutdown && FluxLifecycleProbe::runtime &&
                   !FluxLifecycleProbe::runtime->Status(handle),
               "session Shutdown sees its Flux effect, then Engine invalidates the handle");
    };

    const auto expectBillboardFrame = [&](std::size_t submitted, std::size_t accepted,
                                          std::size_t invalid, std::size_t overflow, std::size_t draws,
                                          bool gathers, const std::string& label) {
        const auto previousGathers = FluxLifecycleProbe::billboardGathers;
        engine.Render();
        const auto stats = renderer->GetBillboardStats();
        constexpr std::size_t packedStride = 56;
        const bool matches = stats.submitted == submitted && stats.accepted == accepted &&
                             stats.invalid == invalid && stats.overflow == overflow &&
                             stats.drawCalls == draws &&
                             stats.uploadedBytes == accepted * packedStride &&
                             std::isfinite(stats.preparationMicroseconds) && stats.preparationMicroseconds >= 0.0 &&
                             FluxLifecycleProbe::billboardGathers - previousGathers == (gathers ? 1u : 0u);
        if (!matches) {
            std::cerr << "Billboard stats: submitted=" << stats.submitted << " accepted=" << stats.accepted
                      << " invalid=" << stats.invalid << " overflow=" << stats.overflow
                      << " draws=" << stats.drawCalls << " bytes=" << stats.uploadedBytes
                      << " preparationUs=" << stats.preparationMicroseconds
                      << " gathers=" << FluxLifecycleProbe::billboardGathers - previousGathers << "\n";
        }
        expect(matches, label);
    };

    auto& billboards = FluxLifecycleProbe::billboards;
    auto& billboardRenderer = *engine.renderer;
    const auto spriteFor = [](BillboardMaterialId material, glm::vec4 uv = {0, 0, 1, 1}) {
        Billboard sprite;
        sprite.material = material;
        sprite.uvRect = uv;
        return sprite;
    };
    const BillboardMaterialDesc billboardPng{{"assets/textures/shared.png", MaterialTextureRole::Color}};
    const BillboardMaterialDesc billboardMissing{{"assets/textures/missing.png", MaterialTextureRole::Color}};
    const auto testBillboardMaterials = [&]() {
        const auto expectTextureDelta = [&](const RenderingServer::ProjectResourceStats& before,
                                            std::size_t added, const std::string& label) {
            const auto after = renderer->GetProjectResourceStats();
            expect(after.textureBankEntries == before.textureBankEntries + added &&
                       after.textureMapEntries == before.textureMapEntries + added &&
                       after.textureCacheEntries == before.textureCacheEntries + added, label);
        };
        const auto expectRejected = [&](const BillboardMaterialDesc& desc, const std::string& label) {
            const auto result = billboardRenderer.RegisterBillboardMaterial(desc);
            expect(!result && result.id == 0 && !result.error.empty(), label + ": " + result.error);
        };

        const auto initialTextures = renderer->GetProjectResourceStats();
        expectRejected({}, "reject an empty billboard texture");
        expectRejected(billboardMissing, "reject a missing billboard texture");
        expectRejected({{"assets/textures/invalid.png", MaterialTextureRole::Color}},
                       "reject an undecodable billboard texture");
        expectRejected({{"project://../B/assets/textures/shared.png", MaterialTextureRole::Color}},
                       "reject a billboard texture outside the project");
        expectRejected({{billboardPng.texture.path, MaterialTextureRole::Normal}},
                       "reject the Normal role for a billboard texture");
        expectRejected({{billboardPng.texture.path, static_cast<MaterialTextureRole>(99)}},
                       "reject an unknown billboard texture role");
        expectRejected({billboardPng.texture, -1.0f}, "reject negative billboard emissive intensity");
        expectRejected({billboardPng.texture, std::numeric_limits<float>::infinity()},
                       "reject infinite billboard emissive intensity");
        expectRejected({billboardPng.texture, std::numeric_limits<float>::quiet_NaN()},
                       "reject NaN billboard emissive intensity");
        expect(!billboardRenderer.UpdateBillboardMaterial(0, billboardPng) &&
                   !billboardRenderer.ReleaseBillboardMaterial(0),
               "procedural material zero cannot be updated or released");
        expectTextureDelta(initialTextures, 0, "invalid billboard registrations leave the texture cache unchanged");

        const auto color = billboardRenderer.RegisterBillboardMaterial(billboardPng);
        expect(color && color.id != 0, "register a color billboard PNG: " + color.error);
        expectTextureDelta(initialTextures, 1, "first billboard PNG loads one project texture");
        const auto zeroEmissive = billboardRenderer.RegisterBillboardMaterial(
            {{"project://assets/textures/shared.png", MaterialTextureRole::Color}, 0.0f});
        expect(zeroEmissive && zeroEmissive.id != color.id,
               "the same billboard PNG may back an independent non-emissive material: " + zeroEmissive.error);
        expectTextureDelta(initialTextures, 1, "canonical billboard texture paths share a cache entry");
        const int colorTexture = renderer->acquireMaterialTexture(billboardPng.texture.path, MaterialTextureRole::Color);
        expect(colorTexture > 0 && renderer->materialTextureIsSrgb(colorTexture),
               "billboard color PNG uses the shared sRGB bank");
        expectTextureDelta(initialTextures, 1, "other project materials reuse the billboard texture");

        const auto data = billboardRenderer.RegisterBillboardMaterial(
            {{billboardPng.texture.path, MaterialTextureRole::Data}, 2.0f});
        expect(data && data.id != color.id && data.id != zeroEmissive.id,
               "register a data billboard from the same PNG: " + data.error);
        expectTextureDelta(initialTextures, 2, "color and data billboard textures occupy separate cache entries");
        const int dataTexture = renderer->acquireMaterialTexture(billboardPng.texture.path, MaterialTextureRole::Data);
        expect(dataTexture > 0 && dataTexture != colorTexture && !renderer->materialTextureIsSrgb(dataTexture),
               "billboard data PNG uses the shared linear bank");
        expectTextureDelta(initialTextures, 2, "acquiring billboard color and data textures incurs no reupload");

        const BillboardMaterialDesc ktxDesc{{"assets/textures/project_color.ktx2", MaterialTextureRole::Color}};
        expectRejected({{ktxDesc.texture.path, MaterialTextureRole::Data}},
                       "reject a KTX2 whose transfer does not match the billboard texture role");
        expectTextureDelta(initialTextures, 2, "mismatched KTX2 transfer leaves the texture cache unchanged");
        const auto ktx = billboardRenderer.RegisterBillboardMaterial(ktxDesc);
        expect(ktx && ktx.id != 0, "register a color billboard KTX2: " + ktx.error);
        expectTextureDelta(initialTextures, 3, "registering the KTX2 adds one project texture");

        const float nan = std::numeric_limits<float>::quiet_NaN();
        billboards = {
            {},
            spriteFor(color.id, {0.125f, 0.25f, 0.875f, 0.75f}),
            spriteFor(data.id),
            spriteFor(color.id),
            spriteFor(zeroEmissive.id),
            {},
            spriteFor(ktx.id, {-0.01f, 0.0f, 1.0f, 1.0f}),
            spriteFor(ktx.id, {0.0f, 0.75f, 1.0f, 0.25f}),
            spriteFor(ktx.id, {0.0f, 0.0f, 1.0f, 1.01f}),
            spriteFor(ktx.id, {0.0f, 0.0f, nan, 1.0f}),
            spriteFor(ktx.id, {0.75f, 0.0f, 0.25f, 1.0f}),
            spriteFor(0, {0.0f, 0.0f, 1.0f, std::numeric_limits<float>::infinity()}),
        };
        expectBillboardFrame(12, 6, 6, 0, 4, true,
                             "mixed billboards draw once per accepted handle and reject invalid UVs");
        auto farSprite = spriteFor(color.id);
        farSprite.center = {10000, 0, 0};
        billboards.assign(BillboardCapacity, farSprite);
        const std::array<BillboardMaterialId, 5> materialIds{color.id, data.id, ktx.id, zeroEmissive.id, 0};
        for (const std::size_t batches : {1, 2, 5}) {
            for (std::size_t i = 0; i < billboards.size(); ++i)
                billboards[i].material = materialIds[i % batches];
            expectBillboardFrame(BillboardCapacity, BillboardCapacity, 0, 0, batches, true,
                                 "full-capacity textured batch count");
            const auto stats = renderer->GetBillboardStats();
            std::cout << "Billboard materials: " << batches << " materials, " << stats.drawCalls
                      << " draws, " << stats.uploadedBytes << " bytes, " << stats.preparationMicroseconds
                      << " us renderer CPU preparation\n";
        }
        billboards.assign(BillboardCapacity, farSprite);
        billboards.push_back(spriteFor(ktx.id));
        billboards.push_back(spriteFor(data.id, {0.0f, 0.0f, nan, 1.0f}));
        expectBillboardFrame(BillboardCapacity + 2, BillboardCapacity, 1, 1, 1, true,
                             "overflow and invalid billboards do not introduce extra material batches");

        // Both textures are already resident, so replacement need not wait for an upload.
        const auto replaced = billboardRenderer.UpdateBillboardMaterial(color.id, ktxDesc);
        expect(replaced && replaced.id == color.id, "replace a submitted billboard material in place: " + replaced.error);
        billboards = {spriteFor(color.id), spriteFor(ktx.id)};
        expectBillboardFrame(2, 2, 0, 0, 2, true, "updated and original KTX2 handles draw independently");
        const auto missing = billboardRenderer.UpdateBillboardMaterial(color.id, billboardMissing);
        expect(!missing && !missing.error.empty(), "reject a missing billboard replacement: " + missing.error);
        expectBillboardFrame(2, 2, 0, 0, 2, true, "failed replacement leaves the submitted material usable");
        expectTextureDelta(initialTextures, 3, "replacing a material retains all project-cached textures");

        const auto originalFiltering = renderer->GetMaterialTextureFiltering();
        auto alternateFiltering = originalFiltering;
        alternateFiltering.texture = originalFiltering.texture == TextureFilter::Nearest
            ? TextureFilter::Linear : TextureFilter::Nearest;
        expect(renderer->SetMaterialTextureFiltering(alternateFiltering),
               "change project texture filtering with active billboard materials");
        expectBillboardFrame(2, 2, 0, 0, 2, true, "existing textured billboards draw after sampler replacement");
        expect(renderer->SetMaterialTextureFiltering(originalFiltering), "restore project texture filtering");
        expectBillboardFrame(2, 2, 0, 0, 2, true, "existing textured billboards draw after restoring filtering");

        const auto originalRetro = renderer->GetRetroRendering();
        auto resized = originalRetro;
        resized.enabled = true;
        resized.renderHeight = originalRetro.renderHeight == 270 ? 240 : 270;
        renderer->SetRetroRendering(resized);
        expectBillboardFrame(2, 2, 0, 0, 2, true, "textured billboard batches survive viewport resize");
        renderer->SetRetroRendering(originalRetro);
        renderer->SetMSAASamples(VK_SAMPLE_COUNT_1_BIT);
        expectBillboardFrame(2, 2, 0, 0, 2, true, "textured billboard batches survive 1x MSAA rebuild");
        renderer->SetMSAASamples(VK_SAMPLE_COUNT_4_BIT);
        expectBillboardFrame(2, 2, 0, 0, 2, true, "textured billboard batches survive 4x MSAA rebuild");

        expect(billboardRenderer.ReleaseBillboardMaterial(color.id), "release a submitted billboard material");
        expect(!billboardRenderer.ReleaseBillboardMaterial(color.id) &&
                   !billboardRenderer.UpdateBillboardMaterial(color.id, billboardPng),
               "a released billboard handle cannot be reused for release or update");
        expectBillboardFrame(2, 1, 1, 0, 1, true, "released handles no longer draw when resubmitted");

        std::vector<BillboardMaterialId> issued{color.id, zeroEmissive.id, data.id, ktx.id};
        bool allRegisteredAndReleased = true;
        for (int n = 0; n < 160; ++n) {
            const auto material = billboardRenderer.RegisterBillboardMaterial(billboardPng);
            allRegisteredAndReleased &= static_cast<bool>(material);
            if (material) allRegisteredAndReleased &= billboardRenderer.ReleaseBillboardMaterial(material.id);
            issued.push_back(material.id);
        }
        std::sort(issued.begin(), issued.end());
        expect(allRegisteredAndReleased && issued.front() != 0 &&
                   std::adjacent_find(issued.begin(), issued.end()) == issued.end(),
               "repeated registrations issue unique IDs even when materials are immediately released");
        expectTextureDelta(initialTextures, 3, "repeated registration and release reuse project-cached images");

        billboards.assign(1, Billboard{});
        return ktx.id; // Keep the material live until project reset.
    };

    BillboardMaterialId billboardMaterialA = 0;
    BillboardMaterialId billboardMaterialB = 0;
    for (int i = 0; i < 3; ++i) {
        expect(engine.OpenProject((A / "scenes/main.json").string(), A.string()), "repeated switch open A");
        const auto effectA = playWithFlux();
        if (i == 0) {
            auto* camera = renderer->GetMainCamera();
            camera->SetPosition({0, -3, 3});
            camera->LookAt(glm::dvec3(0));

            for (std::size_t count : {0, 1, 96, 1024, 4096, 8192, 8193, 16384}) {
                const auto oldSize = billboards.size();
                billboards.resize(count);
                for (auto j = oldSize; j < count; ++j) {
                    billboards[j] = {
                        {0.016 * static_cast<double>(j % 128) - 1.0, 0.0,
                         0.016 * static_cast<double>(j / 128) - 1.0},
                        {0.012f, 0.008f}, 0.3f, {1.5f, 0.75f, 0.3f, 0.75f},
                    };
                }
                const auto accepted = std::min(count, BillboardCapacity);
                expectBillboardFrame(count, accepted, 0, count - accepted, accepted == 0 ? 0 : 1, true,
                                     "billboard frame at submitted count " + std::to_string(count));
                const auto stats = renderer->GetBillboardStats();
                std::cout << "Billboards: " << stats.submitted << " submitted, " << stats.accepted
                          << " accepted, " << stats.overflow << " overflow, " << stats.drawCalls
                          << " draw(s), " << stats.uploadedBytes << " bytes, "
                          << stats.preparationMicroseconds << " us renderer CPU preparation\n";
            }

            billboards.resize(BillboardCapacity + 3);
            billboards.front().size.x = 0.0f;
            billboards.back().color.w = std::numeric_limits<float>::quiet_NaN();
            expectBillboardFrame(BillboardCapacity + 3, BillboardCapacity, 2, 1, 1, true,
                                 "invalid billboards neither consume capacity nor count as overflow");

            billboards.assign(8, Billboard{});
            billboards[0].center.x = std::numeric_limits<double>::infinity();
            billboards[1].size.x = 0.0f;
            billboards[2].roll = std::numeric_limits<float>::quiet_NaN();
            billboards[4].size.y = -1.0f;
            billboards[5].size.x = std::numeric_limits<float>::infinity();
            billboards[6].color.w = std::numeric_limits<float>::quiet_NaN();
            billboards[7].center.y = std::numeric_limits<double>::max();
            expectBillboardFrame(8, 1, 7, 0, 1, true, "billboard validation keeps only the valid entry");

            billboards.clear();
            expectBillboardFrame(0, 0, 0, 0, 0, true, "empty gather does not reuse previous frame's billboards");
            billboards.assign(1, Billboard{});
            engine.currentState = EngineState::Paused;
            engine.Update();
            expectBillboardFrame(1, 1, 0, 0, 1, true, "paused play still gathers billboards");

            auto retro = renderer->GetRetroRendering();
            retro.enabled = true;
            retro.renderHeight = retro.renderHeight == 270 ? 240 : 270;
            renderer->SetRetroRendering(retro);
            expectBillboardFrame(1, 1, 0, 0, 1, true, "billboards render after viewport target resize");
            renderer->SetMSAASamples(VK_SAMPLE_COUNT_1_BIT);
            expectBillboardFrame(1, 1, 0, 0, 1, true, "billboards render after switching to 1x MSAA");
            renderer->SetMSAASamples(VK_SAMPLE_COUNT_4_BIT);
            expectBillboardFrame(1, 1, 0, 0, 1, true, "billboards render after switching to 4x MSAA");
            engine.currentState = EngineState::Playing;
            engine.Update();
            expectBillboardFrame(1, 1, 0, 0, 1, true, "resuming play continues gathering billboards");
            billboardMaterialA = testBillboardMaterials();
        }
        expect(!engine.OpenProject((A / "scenes/missing.json").string(), A.string()) &&
                   FluxLifecycleProbe::runtime && FluxLifecycleProbe::runtime->Status(effectA),
               "failed preflight leaves active Flux effects intact");
        expect(renderer->acquireTexture("assets/textures/shared.png") > 0, "repeated switch acquire A texture");
        expect(renderer->getImGuiTextureID("assets/ui/shared.png") != nullptr,
               "repeated switch acquire A ImGui descriptor");
        AssetLoader::loadModel(renderer, "assets/models/shared.gltf", &engine.scene);
        expect(engine.OpenProject((B / "scenes/main.json").string(), B.string()), "repeated switch open B");
        expectFluxTeardown(effectA);
        if (i == 0) expectBillboardFrame(0, 0, 0, 0, 0, false, "reloaded project has no stale billboard draw");
        const auto effectB = playWithFlux();
        if (i == 0) {
            expectBillboardFrame(1, 1, 0, 0, 1, true, "reloaded project gathers billboards in play");
            const auto material = billboardRenderer.RegisterBillboardMaterial(billboardPng);
            billboardMaterialB = material.id;
            expect(material && billboardMaterialB != billboardMaterialA,
                   "the next project registers a new billboard material ID: " + material.error);
            expect(!billboardRenderer.UpdateBillboardMaterial(billboardMaterialA, billboardPng) &&
                       !billboardRenderer.ReleaseBillboardMaterial(billboardMaterialA),
                   "switching projects invalidates live billboard materials from the previous project");
            billboards = {spriteFor(billboardMaterialA), spriteFor(billboardMaterialB), {}};
            expectBillboardFrame(3, 2, 1, 0, 2, true, "new project draws only its local and procedural materials");
        }
        expect(FluxLifecycleProbe::runtime && !FluxLifecycleProbe::runtime->Status(effectA),
               "new scene never revives an old Flux handle");
        expect(renderer->acquireTexture("assets/textures/shared.png") > 0, "repeated switch acquire B texture");
        expect(renderer->getImGuiTextureID("assets/ui/shared.png") != nullptr,
               "repeated switch acquire B ImGui descriptor");
        if (i == 0) {
            engine.currentState = EngineState::Editor;
            engine.Update();
            expectFluxTeardown(effectB);
            expectBillboardFrame(0, 0, 0, 0, 0, false, "stopped project has no stale billboard draw");
            billboards.clear();
        }
        engine.CloseProject();
        if (i != 0) expectFluxTeardown(effectB);
        const auto closed = renderer->GetProjectResourceStats();
        dump("closed_" + std::to_string(i), closed);
        expect(baseline(closed), "close project restores renderer baseline");
        if (i == 0) {
            const auto noProject = billboardRenderer.RegisterBillboardMaterial(billboardPng);
            expect(!noProject && !noProject.error.empty(), "cannot register a billboard material without a project");
            expect(!billboardRenderer.UpdateBillboardMaterial(billboardMaterialB, billboardPng) &&
                       !billboardRenderer.ReleaseBillboardMaterial(billboardMaterialB),
                   "closing the project invalidates its billboard materials");
        }
        expect(engine.currentProjectRoot.empty(), "close project clears project root");
        expect(!VirtualFileSystem::Get().HasProject() && !VirtualFileSystem::Get().IsMounted(),
               "close project clears VFS context and archive");
    }

    engine.CloseProject();
    const fs::path relocated = base / "relocatedA";
    std::error_code copyError;
    fs::copy(A, relocated, fs::copy_options::recursive, copyError);
    expect(!copyError && fs::exists(relocated / "scenes/portable.json"), "fixture project copies to new root");
    expect(engine.OpenProject((relocated / "scenes/portable.json").string(), relocated.string()),
           "relocated project scene opens");
    expect(fs::path(engine.currentProjectRoot) == fs::canonical(relocated),
           "relocated project root is canonical");
    bool relocatedCanonical = !engine.scene.entities.empty();
    for (const auto* entity : engine.scene.entities) {
        if (entity && !entity->modelPath.empty() && entity->modelPath.rfind("project://", 0) != 0)
            relocatedCanonical = false;
    }
    expect(relocatedCanonical, "relocated scene keeps canonical project model references");
    const int relocatedTexture = renderer->acquireTexture("assets/textures/shared.png");
    expect(relocatedTexture > 0, "relocated project texture loads");
    const size_t relocatedBeforeSidecar = engine.scene.entities.size();
    AssetLoader::loadModel(renderer, "assets/models/sub/sidecar.gltf", &engine.scene);
    expect(engine.scene.entities.size() > relocatedBeforeSidecar && renderer->meshes.back().indexCount == 3,
           "relocated glTF model and sidecar load");
    std::string relocatedLibraryError;
    const auto relocatedPresets = MaterialLibrary::List(relocatedLibraryError);
    expect(relocatedLibraryError.empty() &&
               std::find(relocatedPresets.begin(), relocatedPresets.end(), "PortablePreset") != relocatedPresets.end(),
           "relocated project material preset is listed");
    CBaseEntity relocatedApplied;
    expect(MaterialLibrary::Apply("PortablePreset", relocatedApplied, *renderer).empty() &&
               std::fabs(relocatedApplied.roughness - presetSource.roughness) < 1e-4f,
           "relocated project material preset applies");
    expect(ConfigManager::loadTextureFiltering(relocated.string()).texture == TextureFilter::Nearest,
           "relocated project configuration reloads");

    {
        const fs::path shaderDir = relocated / "shaders";
        fs::create_directories(shaderDir);
        for (const char* name : {"project_material.vert.spv", "project_material.frag.spv",
                                 "project_material_textured.vert.spv", "project_material_textured.frag.spv"}) {
            fs::copy_file(fs::path(CRESCENDO_PROJECT_SHADER_FIXTURES) / name, shaderDir / name);
        }

        ProjectMaterialDesc desc;
        desc.vertexShader = "shaders/project_material.vert.spv";
        desc.fragmentShader = "shaders/missing.frag.spv";
        const auto missing = renderer->RegisterProjectMaterial(desc);
        expect(!missing && missing.error.find("not found") != std::string::npos,
               "missing fragment stage reports project asset error");
        desc.fragmentShader = desc.vertexShader;
        const auto wrongStage = renderer->RegisterProjectMaterial(desc);
        expect(!wrongStage && !wrongStage.error.empty(), "vertex stage cannot be used as fragment");

        desc.fragmentShader = "shaders/project_material.frag.spv";
        desc.cull = ProjectCull::None;
        const auto opaque = renderer->RegisterProjectMaterial(desc);
        expect(static_cast<bool>(opaque), "opaque custom material registers: " + opaque.error);
        desc.blend = ProjectBlend::Alpha;
        expect(!renderer->RegisterProjectMaterial(desc), "blended depth writes are rejected");
        desc.depthWrite = false;
        const auto alpha = renderer->RegisterProjectMaterial(desc);
        expect(static_cast<bool>(alpha), "alpha custom material registers: " + alpha.error);
        desc.blend = ProjectBlend::Additive;
        const auto additive = renderer->RegisterProjectMaterial(desc);
        expect(static_cast<bool>(additive), "additive custom material registers: " + additive.error);
        desc.vertexShader = "project://shaders/project_material.vert.spv";
        expect(renderer->RegisterProjectMaterial(desc).id == additive.id,
               "the same canonical shader references and render state share a material");

        std::vector<Vertex> triangle(3);
        triangle[0].pos = {-0.45f, -0.45f, 0};
        triangle[1].pos = {0.45f, -0.45f, 0};
        triangle[2].pos = {0, 0.45f, 0};
        const int mesh = renderer->setProceduralMesh(-1, triangle, {0,1,2});
        expect(mesh >= 0, "upload project shader test geometry");
        auto* camera = renderer->GetMainCamera();
        camera->SetPosition({0, -3, 3});
        camera->LookAt(glm::dvec3(0));
        int index = 0;
        for (auto material : {opaque.id, alpha.id, additive.id, additive.id}) {
            auto* ent = engine.scene.CreateEntity("prop_dynamic");
            ent->modelIndex = mesh;
            ent->origin = {0.6 * (index - 1), 0, 0.1 * index};
            ent->projectMaterial = std::make_unique<ProjectMaterialBinding>();
            ent->projectMaterial->material = material;
            ent->projectMaterial->parameters.Set(0, glm::vec4(0.5f * ++index, 0.2f, 0.5f, 0.75f));
        }
        engine.Render();
        renderer->SetMSAASamples(VK_SAMPLE_COUNT_1_BIT);
        engine.Render();

        write_png(relocated / "assets/textures/replacement.png", 4, 4, 200, 80, 255);
        ProjectMaterialDesc textured;
        textured.vertexShader = "shaders/project_material_textured.vert.spv";
        textured.fragmentShader = "shaders/project_material_textured.frag.spv";
        textured.blend = ProjectBlend::Additive;
        textured.cull = ProjectCull::None;
        textured.depthWrite = false;
        textured.textures[0].path = "assets/textures/missing.png";
        textured.textures[0].role = MaterialTextureRole::Color;
        const auto missingTexture = renderer->RegisterProjectMaterial(textured);
        expect(!missingTexture && missingTexture.error.find("Texture binding 0") != std::string::npos,
               "missing project texture reports a binding diagnostic: " + missingTexture.error);
        textured.textures[0].path = "assets/textures/shared.png";
        textured.textures[0].role = MaterialTextureRole::Color;
        textured.textures[1].path = "assets/textures/shared.png";
        textured.textures[1].role = MaterialTextureRole::Data;
        const auto texturedMaterial = renderer->RegisterProjectMaterial(textured);
        expect(static_cast<bool>(texturedMaterial), "textured project material registers: " + texturedMaterial.error);
        expect(texturedMaterial.id != additive.id, "texture configuration distinguishes project materials");
        textured.vertexShader = "project://shaders/project_material_textured.vert.spv";
        expect(renderer->RegisterProjectMaterial(textured).id == texturedMaterial.id,
               "canonical texture configuration shares a project material");
        auto invalidRole = textured;
        invalidRole.textures[0].path = "assets/textures/replacement.png";
        invalidRole.textures[0].role = static_cast<MaterialTextureRole>(99);
        const auto rejectedRole = renderer->RegisterProjectMaterial(invalidRole);
        expect(!rejectedRole && rejectedRole.error.find("role") != std::string::npos,
               "unknown project texture role is rejected");

        const int replacementTextureId = renderer->acquireMaterialTexture(
            "assets/textures/replacement.png", MaterialTextureRole::Color);
        expect(replacementTextureId > 0 && renderer->materialTextureIsSrgb(replacementTextureId),
               "sRGB project texture uses the material texture bank");

        auto* texturedEntity = engine.scene.CreateEntity("prop_dynamic");
        texturedEntity->modelIndex = mesh;
        texturedEntity->projectMaterial = std::make_unique<ProjectMaterialBinding>();
        texturedEntity->projectMaterial->material = texturedMaterial.id;
        texturedEntity->projectMaterial->parameters.Set(0, glm::vec4(1.5f, 0.0f, 0.0f, 0.0f));
        engine.Render();
        {
            const auto stats = renderer->GetProjectResourceStats();
            const std::string detail = "programs=" + std::to_string(stats.projectPrograms) +
                " pipelines=" + std::to_string(stats.projectPipelines);
            expect(stats.projectPrograms == 4 && stats.projectPipelines == 7,
                   "textured and untextured shaders share program caches without extra pipelines: " + detail);
        }

        write_png(relocated / "assets/textures/rejected.png", 4, 4, 180, 20, 50);
        auto rejected = textured.textures;
        rejected[0].path = "assets/textures/rejected.png";
        rejected[1].path = "assets/textures/missing.png";
        const auto beforeRejection = renderer->GetProjectResourceStats();
        const auto rejectedTextures = renderer->UpdateProjectMaterialTextures(texturedMaterial.id, rejected);
        const auto afterRejection = renderer->GetProjectResourceStats();
        expect(!rejectedTextures && rejectedTextures.error.find("Texture binding 1") != std::string::npos &&
               beforeRejection.textureBankEntries == afterRejection.textureBankEntries &&
               beforeRejection.textureCacheEntries == afterRejection.textureCacheEntries &&
               renderer->RegisterProjectMaterial(textured).id == texturedMaterial.id,
               "a failing later binding preserves the material and does not consume a texture bank slot");

        auto replacement = textured.textures;
        replacement[0].path = "assets/textures/replacement.png";
        replacement[0].role = MaterialTextureRole::Data;
        const auto replaced = renderer->UpdateProjectMaterialTextures(texturedMaterial.id, replacement);
        expect(replaced && replaced.id == texturedMaterial.id,
               "project texture replacement preserves material identity: " + replaced.error);
        expect(renderer->UpdateProjectMaterialTextures(texturedMaterial.id, replacement).id == texturedMaterial.id,
               "unchanged project texture replacement is idempotent");
        const auto beforeBurst = renderer->GetProjectResourceStats();
        bool burstSucceeded = true;
        for (int i = 0; i < 160; ++i) {
            const auto& bindings = i % 2 ? replacement : textured.textures;
            burstSucceeded &= renderer->UpdateProjectMaterialTextures(texturedMaterial.id, bindings).id == texturedMaterial.id;
        }
        const auto afterBurst = renderer->GetProjectResourceStats();
        expect(burstSucceeded && beforeBurst.retiredProjectResources == afterBurst.retiredProjectResources &&
               beforeBurst.textureBankEntries == afterBurst.textureBankEntries,
               "replacing bindings repeatedly between frames reuses never-submitted sets and cached textures");
        textured.textures = replacement;
        engine.Render();
        engine.Render();
        expect(renderer->GetProjectResourceStats().retiredProjectResources == 0,
               "replaced project descriptor sets are freed after frame fences");

        auto withKtx = replacement;
        withKtx[0].path = "assets/textures/project_color.ktx2";
        withKtx[0].role = MaterialTextureRole::Color;
        const auto ktxUpdated = renderer->UpdateProjectMaterialTextures(texturedMaterial.id, withKtx);
        expect(ktxUpdated && ktxUpdated.id == texturedMaterial.id,
               "sRGB KTX2 project texture binds through the material texture manager: " + ktxUpdated.error);
        auto wrongKtxRole = withKtx;
        wrongKtxRole[0].role = MaterialTextureRole::Data;
        const auto ktxMismatch = renderer->UpdateProjectMaterialTextures(texturedMaterial.id, wrongKtxRole);
        expect(!ktxMismatch && ktxMismatch.error.find("transfer does not match") != std::string::npos,
               "KTX2 transfer and role mismatch is rejected: " + ktxMismatch.error);
        textured.textures = withKtx;
        engine.Render();
        engine.Render();
        expect(renderer->GetProjectResourceStats().retiredProjectResources == 0,
               "KTX2 replacement retires the previous descriptor set");

        const auto beforeReload = renderer->GetProjectResourceStats();
        const auto reloadedShaders = renderer->ReloadProjectMaterials();
        expect(reloadedShaders && reloadedShaders.reloaded == beforeReload.projectPrograms &&
               reloadedShaders.failed == 0,
               "reload rebuilds every registered project shader program: " + reloadedShaders.error);
        const auto afterReload = renderer->GetProjectResourceStats();
        expect(afterReload.projectPipelines == beforeReload.projectPipelines,
               "reload keeps pipeline count bounded");
        expect(afterReload.retiredProjectResources > 0, "reload defers old pipeline retirement");
        bool reloadBurstSucceeded = true;
        for (int i = 0; i < 12; ++i)
            reloadBurstSucceeded &= static_cast<bool>(renderer->ReloadProjectMaterials());
        expect(reloadBurstSucceeded &&
               renderer->GetProjectResourceStats().retiredProjectResources == afterReload.retiredProjectResources,
               "reloads without an intervening draw do not accumulate never-submitted pipelines");
        engine.Render();
        engine.Render();
        expect(renderer->GetProjectResourceStats().retiredProjectResources == 0,
               "retired project pipelines release after frame fences");

        const fs::path texturedFragment = shaderDir / "project_material_textured.frag.spv";
        const std::string workingFragment = read_text(texturedFragment);
        write_text(texturedFragment, "broken spir-v");
        const auto failedReload = renderer->ReloadProjectMaterials();
        expect(failedReload.failed == 1 && failedReload.reloaded == beforeReload.projectPrograms - 1 &&
               failedReload.error.find("project_material_textured.frag.spv") != std::string::npos,
               "failed reload reports diagnostics and keeps other shaders: " + failedReload.error);
        bool invalidBurstReported = true;
        const auto afterInvalid = renderer->GetProjectResourceStats();
        for (int i = 0; i < 8; ++i) {
            const auto invalid = renderer->ReloadProjectMaterials();
            invalidBurstReported &= invalid.failed == 1 && invalid.reloaded == failedReload.reloaded;
        }
        expect(invalidBurstReported &&
               renderer->GetProjectResourceStats().retiredProjectResources == afterInvalid.retiredProjectResources,
               "repeated invalid reloads preserve the working program without accumulating pipelines");
        {
            const auto stats = renderer->GetProjectResourceStats();
            const bool sameMaterial = renderer->RegisterProjectMaterial(textured).id == texturedMaterial.id;
            const std::string detail = "sameMaterial=" + std::to_string(sameMaterial) +
                " pipelines=" + std::to_string(stats.projectPipelines) +
                " expected=" + std::to_string(beforeReload.projectPipelines);
            expect(sameMaterial && stats.projectPipelines == beforeReload.projectPipelines,
                   "failed reload preserves the last working shader: " + detail);
        }
        engine.Render();
        write_text(texturedFragment, workingFragment);
        const auto recoveredReload = renderer->ReloadProjectMaterials();
        expect(recoveredReload && recoveredReload.reloaded == beforeReload.projectPrograms &&
               recoveredReload.failed == 0,
               "reload recovers after restoring valid SPIR-V: " + recoveredReload.error);
        engine.Render();
        engine.Render();
        expect(renderer->GetProjectResourceStats().retiredProjectResources == 0,
               "recovered reload retires previous pipelines");
        for (int reload = 0; reload < 3; ++reload) {
            const auto repeated = renderer->ReloadProjectMaterials();
            expect(repeated && repeated.failed == 0, "repeated project shader reload succeeds: " + repeated.error);
            engine.Render();
            engine.Render();
        }
        {
            const auto stats = renderer->GetProjectResourceStats();
            expect(stats.projectMaterials == beforeReload.projectMaterials &&
                   stats.projectPrograms == beforeReload.projectPrograms &&
                   stats.projectPipelines == beforeReload.projectPipelines &&
                   stats.retiredProjectResources == 0,
                   "repeated reloads do not accumulate materials, pipelines or pending retirements");
        }

        // Exhaust the material quota with distinct configurations, without
        // exhausting the texture bank. A live material can still be edited.
        const std::array<ProjectTextureConfig, 3> choices{{
            {}, {"assets/textures/shared.png", MaterialTextureRole::Color},
            {"assets/textures/shared.png", MaterialTextureRole::Data}
        }};
        std::string capacityError;
        for (unsigned combination = 0; combination < 81; ++combination) {
            auto candidate = textured;
            unsigned digits = combination;
            for (auto& slot : candidate.textures) {
                slot = choices[digits % choices.size()];
                digits /= choices.size();
            }
            const auto registered = renderer->RegisterProjectMaterial(candidate);
            if (!registered) {
                capacityError = registered.error;
                break;
            }
        }
        expect(capacityError.find("Project material limit reached") != std::string::npos &&
               renderer->RegisterProjectMaterial(textured).id == texturedMaterial.id,
               "material exhaustion is diagnosed without breaking existing registrations: " + capacityError);
        engine.Render();
        expect(renderer->UpdateProjectMaterialTextures(texturedMaterial.id, replacement).id == texturedMaterial.id,
               "descriptor headroom allows replacing an in-flight binding at the material limit");
        expect(renderer->SetMaterialTextureFiltering({TextureFilter::Linear, TextureFilter::Linear}),
               "changing the sampler retires descriptor sets before updating active project materials");
        engine.Render();

        const auto scenePath = relocated / "scenes/main.json";
        expect(engine.OpenProject(scenePath.string(), relocated.string()), "reload project after custom draws");
        const auto reloaded = renderer->RegisterProjectMaterial(desc);
        expect(reloaded && reloaded.id != additive.id, "scene reload releases the old project material IDs");
    }

    Scene spawnAuthoring;
    CBaseEntity* authoredSpawn = spawnAuthoring.CreateEntity("spawn_point");
    authoredSpawn->targetName = "SpawnPoint";
    authoredSpawn->origin = glm::dvec3(4.0, 5.0, 6.0);
    authoredSpawn->scale = glm::vec3(1.0f);
    const fs::path spawnScenePath = relocated / "scenes/spawn.json";
    SceneSerializer spawnSerializer(&spawnAuthoring, renderer);
    expect(spawnSerializer.Serialize(spawnScenePath.string()), "asset-free spawn point scene serializes");
    Scene spawnReload;
    SceneSerializer spawnDeserializer(&spawnReload, renderer);
    expect(spawnDeserializer.Deserialize(spawnScenePath.string()), "asset-free spawn point scene deserializes");
    const CBaseEntity* reloadedSpawn = spawnReload.entities.size() == 1
        ? spawnReload.entities.front() : nullptr;
    expect(reloadedSpawn && reloadedSpawn->className == "spawn_point" &&
               reloadedSpawn->targetName == "SpawnPoint" &&
               reloadedSpawn->modelPath.empty() && reloadedSpawn->modelIndex < 0 &&
               glm::distance(reloadedSpawn->origin, authoredSpawn->origin) < 1e-6,
           "generic player spawn survives serialization without assets");

    {
        auto* scatterEntity = engine.scene.CreateEntity("prop_dynamic");
        auto* scatterPlanet = scatterEntity->AddComponent<Voxel::VoxelPlanetComponent>();
        scatterPlanet->settings.radius = 25000.0f;
        scatterPlanet->settings.seed = 12345;
        Voxel::PlanetGroveScatterLayer scatterLayer;
        scatterLayer.enabled = true;
        scatterLayer.recipe = "engine_planet_scatter";
        scatterLayer.streaming.loadRadius = 420.0;
        scatterLayer.streaming.unloadRadius = 520.0;
        scatterLayer.streaming.maxResidentCells = 4;
        scatterLayer.streaming.maxResidentInstances = 256;
        scatterPlanet->planetScatterLayers.push_back(scatterLayer);
        const glm::dvec3 cameraPos = renderer->GetMainCamera()->GetPositionDouble();
        scatterEntity->origin = cameraPos - glm::dvec3(
            static_cast<double>(scatterPlanet->settings.radius) + 200.0, 0.0, 0.0);
        scatterEntity->scale = glm::vec3(1.0f);

        Grove::PreparedSpecies species;
        species.id = "engine_scatter_tree";
        species.sources.push_back({"assets/tree.gltf", 0, 0});
        Grove::PreparedVariant variant;
        variant.placements.push_back({0, -1, glm::dmat4(1.0)});
        Grove::PreparedLod lod;
        lod.bounds.min = glm::vec3(-1.0f, -1.0f, 0.0f);
        lod.bounds.max = glm::vec3(1.0f, 1.0f, 4.0f);
        Grove::PreparedMesh mesh;
        mesh.materialSource = 0;
        mesh.vertices.push_back({});
        mesh.indices = {0, 0, 0};
        lod.meshes.push_back(std::move(mesh));
        variant.lods.push_back(std::move(lod));
        species.variants.push_back(std::move(variant));
        Grove::ScatterRecipe recipe;
        recipe.id = "engine_planet_scatter";
        recipe.species = species.id;
        recipe.seed = 1234;
        recipe.densityPerHectare = 50.0;
        recipe.cellSize = 256.0;
        recipe.maxSlopeDegrees = 89.0;
        recipe.minHeight = -100000.0;
        recipe.maxHeight = 100000.0;
        recipe.scaleMin = 0.8;
        recipe.scaleMax = 1.2;
        recipe.surface.enabled = true;
        recipe.surface.allowedLayers = {"planet_lowland", "planet_rock", "planet_highland"};
        recipe.surface.minAllowedWeight = 0.99f;
        std::string scatterError;
        auto secondSpecies = species;
        secondSpecies.id = "engine_scatter_preset";
        secondSpecies.variants.push_back(secondSpecies.variants.front());
        scatterPlanet->planetScatterLayers[0].streaming.placement.presets =
            {{species.id, 0.0}, {secondSpecies.id, 1.0}};
        const bool scatterConfigured =
            engine.scene.vegetation.AddSpecies(species.id, species, &scatterError) &&
            engine.scene.vegetation.AddSpecies(secondSpecies.id, secondSpecies, &scatterError) &&
            engine.scene.vegetation.AddScatterRecipe(recipe, &scatterError);
        expect(scatterConfigured, "Engine scatter test configured vegetation: " + scatterError);
        engine.scene.RefreshCaches();
        if (scatterConfigured) {
            engine.Update();
            const std::string providerId =
                PlanetGroveProviderId(scatterPlanet->settings.id, recipe.id);
            expect(engine.scene.vegetation.ProviderPlacementCount(providerId) > 0,
                   "Engine orchestrates planet Grove scatter providers");
            bool usedSecondVariant = false;
            for (const auto& placement : engine.scene.vegetation.Placements()) {
                if (placement.planetId != scatterPlanet->settings.id || placement.owner != recipe.id) continue;
                expect(placement.species == secondSpecies.id, "weighted planet layer ignores a zero-weight preset");
                usedSecondVariant |= placement.variant == 1;
            }
            expect(usedSecondVariant, "planet layer uses the selected preset's prepared variant count");
            expect(scatterPlanet->planetScatterActive &&
                   scatterPlanet->planetScatterProviderId == providerId &&
                   scatterPlanet->planetScatterProviderPlacements > 0 &&
                   scatterPlanet->planetScatterStats.residentCells > 0 &&
                   scatterPlanet->planetScatterError.empty(),
                   "Engine publishes live planet scatter diagnostics");
            const uint64_t vegetationRevision = engine.scene.vegetation.Revision();
            engine.Update();
            expect(engine.scene.vegetation.Revision() == vegetationRevision,
                   "Engine planet scatter sync is stable across unchanged frames");

            scatterPlanet->planetScatterLayers[0].streaming.requireResidentTerrain = true;
            engine.Update();
            expect(engine.scene.vegetation.ProviderPlacementCount(providerId) == 0 &&
                   scatterPlanet->planetScatterActive &&
                   scatterPlanet->planetScatterStats.terrainGating &&
                   scatterPlanet->planetScatterStats.terrainResidentChunks == 0,
                   "Engine terrain-gated planet scatter waits for resident terrain");
            PlanetStreamingStats terrainStats;
            for (int frame = 0; frame < 120; ++frame) {
                engine.Render();
                terrainStats = renderer->GetPlanetStreamingStats(scatterPlanet->settings.id);
                if (terrainStats.residentChunks > 0) break;
            }
            expect(terrainStats.residentChunks > 0,
                   "Engine renderer streams planet terrain chunks for scatter gating");
            engine.Update();
            expect(engine.scene.vegetation.ProviderPlacementCount(providerId) > 0 &&
                   scatterPlanet->planetScatterStats.terrainResidentChunks > 0,
                   "renderer terrain residency events unlock planet scatter");

            scatterPlanet->streaming.generateCollision = true;
            PlanetStreamingStats collisionStats;
            for (int frame = 0; frame < 120; ++frame) {
                engine.Render();
                collisionStats = renderer->GetPlanetStreamingStats(scatterPlanet->settings.id);
                if (collisionStats.collisionChunks > 0 && collisionStats.residentChunks > 0) break;
            }
            expect(collisionStats.collisionChunks > 0 && collisionStats.residentChunks > 0,
                   "Engine creates Jolt colliders for streamed planet chunks");
            scatterPlanet->streaming.generateCollision = false;
            engine.Render();
            const PlanetStreamingStats releasedCollisionStats =
                renderer->GetPlanetStreamingStats(scatterPlanet->settings.id);
            expect(releasedCollisionStats.collisionChunks == 0,
                   "Engine releases planet chunk colliders when collision is disabled");

            scatterPlanet->planetScatterLayers[0].recipe = "missing_engine_recipe";
            engine.Update();
            expect(!scatterPlanet->planetScatterActive &&
                   scatterPlanet->planetScatterError.find("missing_engine_recipe") != std::string::npos &&
                   engine.scene.vegetation.ProviderPlacementCount(providerId) == 0,
                   "Engine reports missing planet scatter recipes in diagnostics");
            scatterPlanet->planetScatterLayers[0].recipe = recipe.id;
            scatterPlanet->planetScatterLayers[0].streaming.requireResidentTerrain = false;
            engine.Update();

            Grove::ScatterRecipe understoryRecipe = recipe;
            understoryRecipe.id = "engine_planet_understory";
            understoryRecipe.seed = 777;
            understoryRecipe.densityPerHectare = 20.0;
            expect(engine.scene.vegetation.AddScatterRecipe(understoryRecipe, &scatterError),
                   "Engine multi-layer scatter test added understory recipe: " + scatterError);
            Voxel::PlanetGroveScatterLayer understoryLayer;
            understoryLayer.enabled = true;
            understoryLayer.recipe = understoryRecipe.id;
            understoryLayer.streaming.loadRadius = 420.0;
            understoryLayer.streaming.unloadRadius = 520.0;
            understoryLayer.streaming.maxResidentCells = 4;
            understoryLayer.streaming.maxResidentInstances = 256;
            scatterPlanet->planetScatterLayers.push_back(understoryLayer);
            engine.Update();
            const std::string understoryProvider =
                PlanetGroveProviderId(scatterPlanet->settings.id, understoryRecipe.id);
            expect(engine.scene.vegetation.ProviderPlacementCount(providerId) > 0 &&
                   engine.scene.vegetation.ProviderPlacementCount(understoryProvider) > 0 &&
                   scatterPlanet->planetScatterLayers.size() == 2 &&
                   scatterPlanet->planetScatterLayers[0].active &&
                   scatterPlanet->planetScatterLayers[1].active &&
                   scatterPlanet->planetScatterLayers[0].providerPlacements > 0 &&
                   scatterPlanet->planetScatterLayers[1].providerPlacements > 0,
                   "Engine orchestrates multiple scatter recipe layers per planet");
            scatterPlanet->planetScatterLayers[1].streaming.maxResidentCells = 3;
            engine.Update();
            expect(engine.scene.vegetation.ProviderPlacementCount(providerId) > 0 &&
                   engine.scene.vegetation.ProviderPlacementCount(understoryProvider) > 0 &&
                   scatterPlanet->planetScatterLayers[0].active &&
                   scatterPlanet->planetScatterLayers[1].active,
                   "Engine incrementally reconciles edited scatter layer settings");
            scatterPlanet->planetScatterLayers.pop_back();
            engine.Update();
            expect(engine.scene.vegetation.ProviderPlacementCount(understoryProvider) == 0 &&
                   engine.scene.vegetation.ProviderPlacementCount(providerId) > 0,
                   "Engine removes stale scatter layer providers after layer removal");

            engine.scene.DeleteEntity(scatterEntity->index);
            engine.scene.RefreshCaches();
            engine.Update();
            expect(engine.scene.vegetation.ProviderPlacementCount(providerId) == 0,
                   "Engine removes planet scatter provider when the planet is deleted");
        }
    }

    engine.CloseProject();
    const auto relocatedClosed = renderer->GetProjectResourceStats();
    expect(baseline(relocatedClosed), "relocated project closure restores renderer baseline");

    expect(engine.OpenProject((B / "scenes/main.json").string(), B.string()), "open project before shutdown");
    const auto lastEffect = playWithFlux();
    engine.Shutdown();
    expectFluxTeardown(lastEffect);
    expect(!VirtualFileSystem::Get().HasProject(), "shutdown clears VFS project");
    std::cout << (failures == 0 ? "All Engine lifecycle tests passed.\n" : "Engine lifecycle tests failed.\n");
    return failures == 0 ? 0 : 1;
}

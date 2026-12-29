#include "core/Engine.hpp"
#include "IO/SceneSerializer.hpp"
#include <crescendo/GroveImpostor.hpp>
#include <crescendo/GroveProcedural.hpp>
#include "deps/stb/stb_image_write.h"
#include "servers/interface/EditorUI.hpp"
#include "servers/rendering/RenderingServer.hpp"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

using namespace Crescendo;
namespace fs = std::filesystem;

namespace {
void Expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

RenderingServer* NativeRenderer(Engine& engine) {
    return dynamic_cast<RenderingServer*>(engine.renderer.get());
}

struct FixtureCleanup {
    fs::path root;
    ~FixtureCleanup() {
        // Keep the generated build fixture available for repeated CTest runs.
        (void)root;
    }
};
} // namespace

int main() {
    const fs::path project = std::filesystem::weakly_canonical(CRESCENDO_GROVE_RENDER_FIXTURE);
    Expect(fs::is_regular_file(project / "scene.json"), "Grove render fixture project is missing");
    const auto cacheRoot = fs::temp_directory_path() / ("crescendo-grove-render-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(cacheRoot);
    SDL_setenv("XDG_CONFIG_HOME", (cacheRoot / "config").string().c_str(), 1);
    SDL_setenv("XDG_CACHE_HOME", (cacheRoot / "cache").string().c_str(), 1);

    Engine engine(nullptr, nullptr);
    Expect(engine.Initialize("Grove Vegetation Render Test", 640, 480, "",
                             std::make_unique<RenderingServer>(std::make_unique<EditorUI>())),
           "Grove render test engine did not initialize");
    auto* renderer = NativeRenderer(engine);
    Expect(renderer != nullptr, "Grove render test has no native renderer");
    Expect(engine.OpenProject((project / "scene.json").string(), project.string()),
           "Grove render test project did not load");
    Expect(engine.scene.vegetation.SpeciesList().size() == 1,
           "vegetation species were not loaded from the scene");
    Expect(engine.scene.vegetation.Placements().size() == 9,
           "vegetation placements were not loaded from the scene");
    Expect(engine.scene.vegetation.ScatterRecipes().size() == 1 &&
           engine.scene.vegetation.ScatterRecipes().front().exclusions.size() == 2,
           "vegetation scatter recipe and exclusions were not loaded from the scene");
    Expect(engine.scene.GroveCollisionBodyCount() == 9,
           "static trunk collision bodies were not created while loading the scene");
    const CBaseEntity* ground = nullptr;
    for (const auto* entity : engine.scene.entities) {
        if (entity && entity->targetName == "Ground") ground = entity;
    }
    Expect(ground && ground->modelIndex >= 0 && ground->alphaMode == CBaseEntity::AlphaMode::Opaque,
           "Grove render fixture ground entity did not restore as an opaque mesh");
    {
        const fs::path roundTripPath = cacheRoot / "roundtrip.json";
        SceneSerializer writer(&engine.scene, renderer);
        Expect(writer.Serialize(roundTripPath.string()), "vegetation scene did not serialize");
        Scene roundTrip;
        SceneSerializer reader(&roundTrip, renderer);
        Expect(reader.Deserialize(roundTripPath.string()), "vegetation scene did not deserialize");
        Expect(roundTrip.vegetation.SpeciesList().size() == 1 && roundTrip.vegetation.Placements().size() == 9 &&
               roundTrip.vegetation.ScatterRecipes().size() == 1 && roundTrip.vegetation.CellsValid(),
               "vegetation layer did not round-trip through scene serialization");
        Expect(roundTrip.vegetation.settings.wind.enabled &&
               std::abs(roundTrip.vegetation.settings.wind.strength - 0.08f) < 1e-5f &&
               std::abs(roundTrip.vegetation.settings.wind.flutterFrequency - 2.5f) < 1e-5f,
               "Grove wind settings did not round-trip through scene serialization");
        Expect(std::abs(roundTrip.vegetation.Placements().back().windPhase -
                        static_cast<float>(std::fmod(8 * 0.7, 6.283185307))) < 1e-4f,
               "manual placement wind phase did not round-trip through scene serialization");
    }

    Camera* camera = renderer->GetMainCamera();
    Expect(camera != nullptr, "Grove render test has no camera");
    camera->Position = {0.0, -24.0, 5.0};
    camera->fov = 80.0f;
    camera->farClip = 300.0f;
    camera->LookAt({0.0, 0.0, 2.0});
    engine.Render();
    auto stats = renderer->GetGroveStats();
    Expect(stats.enabled && stats.speciesCount == 1 && stats.materialCount == 2,
           "instanced vegetation material batch metadata is wrong");
    Expect(stats.visibleInstances == 9 && stats.shadowInstances == 9,
           "instanced vegetation culling did not select all nine visible/shadow instances");
    Expect(stats.visibleDraws == 6 && stats.shadowDraws == 24,
           "instanced vegetation did not batch the three variants into the expected draw count");
    Expect(stats.uploadedVisibleBytes == 9 * 96, "visible instance buffer was not uploaded with the expected byte count");
    Expect(stats.culling.visibleLods[0] == 9, "near instances did not select LOD0");
    Expect(stats.windEnabled, "Grove wind settings were not active in the renderer");
    Expect(stats.gpuCulling && !stats.gpuCullFallback && stats.gpuCullDispatches == 15 &&
           stats.gpuCullFinalizeDispatches == 15 && stats.gpuCullDraws == 30,
           "native Grove GPU culling did not dispatch, finalize and draw the expected indirect batches");
    bool windWeightAuthored = false;
    for (const auto& variant : engine.scene.vegetation.SpeciesList().front().prepared.variants) {
        for (const auto& lod : variant.lods) {
            for (const auto& mesh : lod.meshes) {
                for (const auto& vertex : mesh.vertices) {
                    windWeightAuthored |= vertex.windWeight > 0.01f;
                }
            }
        }
    }
    Expect(windWeightAuthored, "the _GROVE_WIND vertex attribute was not loaded into prepared geometry");

    const auto& impostorSpecies = engine.scene.vegetation.SpeciesList().front();
    Grove::ImpostorSettings impostorSettings;
    impostorSettings.variant = 0;
    impostorSettings.lod = 0;
    impostorSettings.azimuthCount = 8;
    impostorSettings.viewResolution = 64;
    impostorSettings.padding = 3;
    const auto generatedImpostor = Grove::GenerateImpostor(impostorSpecies.prepared, impostorSettings);
    Expect(generatedImpostor && generatedImpostor.atlas.width == 512 && generatedImpostor.atlas.height == 64 &&
           generatedImpostor.metadata->alphaCoverage > 0.0 &&
           generatedImpostor.metadata->mipLevels > 1,
           "offline impostor atlas generation failed its basic coverage/layout checks");
    const fs::path impostorPng = project / "assets/oak.impostor.png";
    const fs::path impostorJson = project / "assets/oak.impostor.json";
    Expect(stbi_write_png(impostorPng.string().c_str(), static_cast<int>(generatedImpostor.atlas.width),
                          static_cast<int>(generatedImpostor.atlas.height), 4,
                          generatedImpostor.atlas.rgba.data(),
                          static_cast<int>(generatedImpostor.atlas.width * 4)) != 0,
           "could not write impostor atlas fixture PNG");
    {
        std::ofstream out(impostorJson);
        out << Grove::ImpostorMetadataToJson(*generatedImpostor.metadata, "project://assets/oak.impostor.png") << '\n';
    }
    std::string impostorError;
    Expect(engine.scene.vegetation.SetSpeciesImpostor(impostorSpecies.path,
                                                      "project://assets/oak.impostor.json", &impostorError),
           impostorError.empty() ? "could not attach impostor sidecar" : impostorError.c_str());
    engine.scene.vegetation.settings.impostorDistance = 1.0;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.impostorInstances == 9 && stats.impostorDraws == 1 &&
           stats.visibleInstances == 0 && stats.shadowInstances == 0 &&
           stats.culling.visibleImpostors == 9,
           "far impostor billboard instances were not selected and uploaded as a shadowless batch");
    camera->Position = {24.0 * 0.382683432, -24.0 * 0.923879533, 5.0};
    camera->LookAt({0.0, 0.0, 2.0});
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.impostorInstances == 9 && stats.impostorDraws == 1,
           "off-axis impostor angular blending render did not keep the expected batch");
    camera->Position = {0.0, -24.0, 5.0};
    camera->LookAt({0.0, 0.0, 2.0});
    engine.scene.vegetation.settings.impostorDistance = 0.0;
    engine.Render();

    camera->Position = {0.0, -24.0, 5.0};
    camera->fov = 80.0f;
    camera->farClip = 300.0f;
    camera->LookAt({0.0, 0.0, 2.0});
    camera->Position = {0.0, -24.0, 5.0};
    camera->fov = 80.0f;
    camera->farClip = 300.0f;
    camera->LookAt({0.0, 0.0, 2.0});


    camera->Position = {0.0, -24.0, 5.0};
    camera->LookAt({0.0, 0.0, 2.0});
    engine.scene.vegetation.settings.cull.gpuCulling = false;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(!stats.gpuCulling && stats.visibleInstances == 9 && stats.visibleDraws == 6,
           "CPU fallback path changed culling or draw counts");
    engine.scene.vegetation.settings.cull.gpuCulling = true;
    engine.scene.vegetation.settings.cull.lodDistances = {25.0, 60.0};
    engine.scene.vegetation.settings.cull.crossfadeMeters = 10.0;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.visibleCrossfade == 3 && stats.shadowCrossfade == 3,
           "LOD crossfade did not select the expected transition instances");
    Expect(stats.visibleInstances == 12 && stats.shadowInstances == 12,
           "LOD crossfade did not upload complementary tier instances");
    Expect(stats.visibleDraws == 12 && stats.shadowDraws == 48,
           "LOD crossfade did not draw both tiers in color and shadow passes");

    engine.scene.vegetation.settings.cull.crossfadeMeters = 0.0;
    engine.scene.vegetation.settings.cull.lodDistances = {5.0, 10.0};
    std::string error;
    Expect(engine.scene.vegetation.RebuildCells(&error), "LOD fixture cell rebuild failed");
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.culling.visibleLods[2] == 9 && stats.culling.shadowLods[2] == 9,
           "distance LOD selection did not advance all instances to LOD2");

    camera->Position = {0.0, -24.0, 5.0};
    camera->LookAt({0.0, -100.0, 5.0});
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.visibleInstances == 0 && stats.visibleDraws == 0,
           "off-frustum vegetation was still submitted to the color pass");
    Expect(stats.culling.culledFrustum == 9,
           "off-frustum vegetation placements were not rejected by the color frustum");

    camera->Position = {0.0, -24.0, 5.0};
    camera->LookAt({0.0, 0.0, 2.0});
    renderer->SetMSAASamples(VK_SAMPLE_COUNT_1_BIT);
    engine.Render();
    Expect(renderer->GetGroveStats().visibleInstances == 9, "Grove instances disappeared at 1x MSAA");
    renderer->SetMSAASamples(VK_SAMPLE_COUNT_4_BIT);
    engine.Render();
    Expect(renderer->GetGroveStats().visibleInstances == 9, "Grove instances disappeared after 4x MSAA rebuild");

    engine.scene.vegetation.settings.enabled = false;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(!stats.enabled && stats.visibleInstances == 0 && stats.shadowInstances == 0 &&
           stats.visibleDraws == 0 && stats.gpuCullDispatches == 0,
           "disabled Grove vegetation still rendered instances or cull work");
    engine.scene.SyncGroveCollision();
    Expect(engine.scene.GroveCollisionBodyCount() == 0,
           "disabled Grove vegetation kept static collision bodies");
    engine.scene.vegetation.settings.enabled = true;
    engine.scene.SyncGroveCollision();
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.enabled && stats.visibleInstances == 9 && engine.scene.GroveCollisionBodyCount() == 9,
           "re-enabled Grove vegetation did not restore rendering and collision");

    // Native procedural tree preview: upload, re-upload with changed camera/wireframe,
    // and release through project close while the editor would still be open.
    const auto previewDefinition = Grove::MakeProceduralPreset(Grove::ProceduralPreset::Broadleaf);
    const auto previewVariant = Grove::GenerateProceduralVariant(previewDefinition, 0);
    Expect(bool(previewVariant) && !previewVariant.variant->lods.empty(),
           "procedural preview fixture did not generate");
    const auto& previewLod = previewVariant.variant->lods.front();
    const auto previewDescriptor = renderer->requestGroveTreePreview(
        1, &previewLod, &previewDefinition.materials, 0.65f, 0.22f, 12.0f, {0.0f, 0.0f, 4.0f}, false);
    Expect(previewDescriptor != VK_NULL_HANDLE, "Grove preview did not allocate a display texture");
    engine.Render();
    const auto previewDescriptor2 = renderer->requestGroveTreePreview(
        2, &previewLod, &previewDefinition.materials, 1.25f, 0.35f, 18.0f, {0.0f, 0.0f, 6.0f}, true);
    Expect(previewDescriptor2 != VK_NULL_HANDLE, "Grove preview did not keep a display texture across frames");
    engine.Render();

    engine.CloseProject();
    const auto resources = renderer->GetProjectResourceStats();
    Expect(resources.groveSpecies == 0 && resources.groveMeshes == 0,
           "project close did not release Grove GPU resources");
    Expect(engine.scene.GroveCollisionBodyCount() == 0,
           "project close did not release Grove static trunk collision bodies");
    engine.Shutdown();
    std::error_code ignored;
    fs::remove(impostorPng, ignored);
    fs::remove(impostorJson, ignored);
    fs::remove_all(cacheRoot, ignored);
    std::cout << "Grove instanced rendering, culling, LOD and lifecycle passed\n";
    return 0;
}

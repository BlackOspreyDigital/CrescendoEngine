#include "core/Engine.hpp"
#include "IO/SceneSerializer.hpp"
#include <crescendo/GroveImpostor.hpp>
#include <crescendo/GroveProcedural.hpp>
#include "deps/stb/stb_image_write.h"
#include "servers/interface/EditorUI.hpp"
#include "servers/rendering/GrovePreview.hpp"
#include "servers/rendering/RenderingServer.hpp"

#include <algorithm>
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

void TestPreviewGeometryMapping() {
    const auto definition = Grove::MakeProceduralPreset(Grove::ProceduralPreset::Birch);
    const auto generated = Grove::GenerateProceduralLod(definition, 0, 0);
    Expect(bool(generated), "Birch preview geometry fixture did not generate");
    const auto& lod = *generated.lod;
    std::vector<std::string> groupNames;
    for (const auto& mesh : lod.meshes) {
        for (const auto& range : mesh.groupRanges) {
            if (!range.group.empty() && std::find(groupNames.begin(), groupNames.end(), range.group) == groupNames.end())
                groupNames.push_back(range.group);
        }
    }
    std::sort(groupNames.begin(), groupNames.end());
    std::vector<bool> groupIsFoliage(groupNames.size(), false);
    for (const auto& [groupId, stats] : lod.groupStats) {
        const auto it = std::find(groupNames.begin(), groupNames.end(), groupId);
        if (it != groupNames.end()) groupIsFoliage[static_cast<std::size_t>(it - groupNames.begin())] = stats.foliage;
    }
    GrovePreviewGeometry geometry;
    std::string error;
    Expect(BuildGrovePreviewGeometry(lod.meshes, definition.materials, groupNames, groupIsFoliage, geometry, &error),
           ("preview geometry builder failed: " + error).c_str());
    Expect(geometry.vertices.size() == lod.stats.vertices && geometry.indices.size() == lod.stats.indices,
           "preview geometry builder lost vertices or indices");
    std::size_t drawCursor = 0;
    std::size_t expectedIndexCursor = 0;
    std::size_t meshVertexBase = 0;
    bool sawNonZeroRangeBase = false;
    for (const auto& mesh : lod.meshes) {
        if (mesh.vertices.empty() || mesh.indices.empty()) continue;
        for (const auto& range : mesh.groupRanges) {
            if (range.indexCount == 0 || range.vertexCount == 0) continue;
            if (range.baseVertex > 0) sawNonZeroRangeBase = true;
            Expect(drawCursor < geometry.draws.size(), "preview geometry builder emitted too few draws");
            const auto& draw = geometry.draws[drawCursor++];
            Expect(draw.firstIndex == expectedIndexCursor && draw.indexCount == range.indexCount &&
                   draw.vertexOffset == 0, "preview draw range is not mapped to the combined index buffer");
            Expect(draw.materialIndex < definition.materials.size() &&
                   definition.materials[draw.materialIndex].id == mesh.material,
                   "preview draw material index is wrong");
            const auto groupIt = std::find(groupNames.begin(), groupNames.end(), range.group);
            Expect(groupIt != groupNames.end() &&
                   draw.groupIndex == static_cast<uint32_t>(groupIt - groupNames.begin()),
                   "preview draw group provenance is wrong");
            const bool expectedFoliage = groupIsFoliage[draw.groupIndex];
            Expect(draw.foliage == expectedFoliage, "preview draw foliage flag is wrong");
            for (uint32_t i = 0; i < range.indexCount; ++i) {
                const uint32_t sourceIndex = mesh.indices[range.firstIndex + i];
                Expect(sourceIndex >= range.baseVertex && sourceIndex < range.baseVertex + range.vertexCount,
                       "source range references a vertex outside its batch slice");
                const uint32_t combinedIndex = geometry.indices[draw.firstIndex + i];
                Expect(combinedIndex == meshVertexBase + sourceIndex,
                       "preview index remapping applied the wrong vertex base");
                Expect(geometry.vertices[combinedIndex].pos == mesh.vertices[sourceIndex].position,
                       "preview index remapping resolved the wrong source vertex");
            }
            expectedIndexCursor += range.indexCount;
        }
        meshVertexBase += mesh.vertices.size();
    }
    Expect(drawCursor == geometry.draws.size() && expectedIndexCursor == geometry.indices.size(),
           "preview draw ranges do not cover the combined index buffer");
    Expect(sawNonZeroRangeBase, "Birch preview fixture did not exercise a later group range offset");
    auto invalidIndex = lod;
    invalidIndex.meshes.back().indices.front() = static_cast<uint32_t>(invalidIndex.meshes.back().vertices.size());
    Expect(!BuildGrovePreviewGeometry(invalidIndex.meshes, definition.materials, groupNames, groupIsFoliage,
                                      geometry, &error), "preview geometry builder accepted an out-of-range index");
    auto invalidMaterial = definition.materials;
    invalidMaterial.erase(invalidMaterial.begin() + 1);
    Expect(!BuildGrovePreviewGeometry(lod.meshes, invalidMaterial, groupNames, groupIsFoliage, geometry, &error),
           "preview geometry builder accepted an unknown material reference");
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
    TestPreviewGeometryMapping();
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

    // Dynamic preview size, shading modes, grid, wind, lighting/background and
    // group-highlight provenance, including bounded reallocation and retirement.
    std::string highlightGroup;
    for (const auto& mesh : previewLod.meshes) {
        if (!mesh.groupRanges.empty()) {
            highlightGroup = mesh.groupRanges.front().group;
            break;
        }
    }
    Expect(!highlightGroup.empty(), "procedural preview geometry has no group provenance to highlight");
    GrovePreviewRenderOptions previewOptions;
    previewOptions.width = 320;
    previewOptions.height = 180;
    previewOptions.wireframe = true;
    previewOptions.shadedWireframe = true;
    previewOptions.showGrid = true;
    previewOptions.background = {0.18f, 0.22f, 0.28f};
    previewOptions.lightDirection = {0.2f, -0.6f, 0.7f};
    previewOptions.windTime = 1.25f;
    previewOptions.windStrength = 1.0f;
    previewOptions.highlightGroup = highlightGroup;
    const auto sizedDescriptor = renderer->requestGroveTreePreview(
        3, &previewLod, &previewDefinition.materials, 0.8f, 0.3f, 14.0f, {0.0f, 0.0f, 4.0f}, previewOptions);
    Expect(sizedDescriptor != VK_NULL_HANDLE, "dynamic Grove preview did not allocate a display texture");
    engine.Render();
    auto previewResources = renderer->GetProjectResourceStats();
    Expect(previewResources.grovePreview && previewResources.grovePreviewWidth == 320 &&
           previewResources.grovePreviewHeight == 180 && previewResources.grovePreviewResizes >= 1,
           "Grove preview did not resize to the requested panel dimensions");

    previewOptions.width = 640;
    previewOptions.height = 360;
    previewOptions.wireframe = false;
    previewOptions.shadedWireframe = false;
    previewOptions.showGrid = false;
    previewOptions.windStrength = 0.0f;
    previewOptions.highlightGroup.clear();
    previewOptions.foliageOnly = false;
    previewOptions.branchesOnly = false;
    previewOptions.cardWireframe = false;
    previewOptions.showDebugMarkers = false;
    const auto resizedDescriptor = renderer->requestGroveTreePreview(
        3, &previewLod, &previewDefinition.materials, 0.8f, 0.3f, 14.0f, {0.0f, 0.0f, 4.0f}, previewOptions);
    Expect(resizedDescriptor != VK_NULL_HANDLE, "resized Grove preview did not allocate a display texture");
    engine.Render();
    previewResources = renderer->GetProjectResourceStats();
    Expect(previewResources.grovePreviewWidth == 640 && previewResources.grovePreviewHeight == 360 &&
           previewResources.grovePreviewResizes >= 2,
           "Grove preview resize did not replace render targets frame-safely");

    // Phase 11C foliage/branch isolation, card wireframe overlay and debug markers.
    previewOptions.width = 384;
    previewOptions.height = 256;
    previewOptions.foliageOnly = true;
    previewOptions.cardWireframe = true;
    previewOptions.showDebugMarkers = true;
    previewOptions.highlightGroup = highlightGroup;
    const auto foliageOverlayDescriptor = renderer->requestGroveTreePreview(
        30, &previewLod, &previewDefinition.materials, 0.7f, 0.25f, 13.0f, {0.0f, 0.0f, 4.0f}, previewOptions);
    Expect(foliageOverlayDescriptor != VK_NULL_HANDLE,
           "foliage-only/card-wireframe/marker preview did not allocate a display texture");
    engine.Render();
    previewResources = renderer->GetProjectResourceStats();
    Expect(previewResources.grovePreviewWidth == 384 && previewResources.grovePreviewHeight == 256,
           "foliage overlay preview did not apply requested dimensions");
    previewOptions.foliageOnly = false;
    previewOptions.branchesOnly = true;
    previewOptions.cardWireframe = false;
    previewOptions.showDebugMarkers = false;
    previewOptions.highlightGroup.clear();
    const auto branchOnlyDescriptor = renderer->requestGroveTreePreview(
        31, &previewLod, &previewDefinition.materials, 0.7f, 0.25f, 13.0f, {0.0f, 0.0f, 4.0f}, previewOptions);
    Expect(branchOnlyDescriptor != VK_NULL_HANDLE,
           "branch-only preview did not keep a display texture");
    engine.Render();
    previewOptions.branchesOnly = false;
    previewOptions.foliageOnly = false;
    previewOptions.cardWireframe = false;
    previewOptions.showDebugMarkers = false;
    previewOptions.isolateGroup = highlightGroup;
    const auto isolatedDescriptor = renderer->requestGroveTreePreview(
        33, &previewLod, &previewDefinition.materials, 0.7f, 0.25f, 13.0f, {0.0f, 0.0f, 4.0f}, previewOptions);
    Expect(isolatedDescriptor != VK_NULL_HANDLE, "isolated-group preview did not keep a display texture");
    engine.Render();
    previewOptions.isolateGroup.clear();

    // Phase 11D canopy/skeleton/whorl/attachment/ground overlays and runtime backface culling.
    previewOptions.showCanopyEnvelope = true;
    previewOptions.showBranchSkeleton = true;
    previewOptions.showWhorlLevels = true;
    previewOptions.showAttachments = true;
    previewOptions.showGroundPlane = true;
    previewOptions.respectBackfaceCulling = true;
    const auto overlayDescriptor = renderer->requestGroveTreePreview(
        34, &previewLod, &previewDefinition.materials, 0.7f, 0.25f, 13.0f, {0.0f, 0.0f, 4.0f}, previewOptions);
    Expect(overlayDescriptor != VK_NULL_HANDLE, "overlay/backface-culled preview did not keep a display texture");
    engine.Render();
    const auto whorlPreviewDefinition = Grove::MakeProceduralPreset(Grove::ProceduralPreset::Pine);
    const auto whorlPreviewVariant = Grove::GenerateProceduralVariant(whorlPreviewDefinition, 0);
    Expect(bool(whorlPreviewVariant) && !whorlPreviewVariant.variant->lods.empty(),
           "Pine whorl preview fixture did not generate");
    const auto& whorlPreviewLod = whorlPreviewVariant.variant->lods.front();
    const auto whorlDescriptor = renderer->requestGroveTreePreview(
        35, &whorlPreviewLod, &whorlPreviewDefinition.materials, 0.7f, 0.25f, 13.0f, {0.0f, 0.0f, 4.0f}, previewOptions);
    Expect(whorlDescriptor != VK_NULL_HANDLE, "whorl overlay preview did not keep a display texture");
    engine.Render();
    previewOptions.showCanopyEnvelope = false;
    previewOptions.showBranchSkeleton = false;
    previewOptions.showWhorlLevels = false;
    previewOptions.showAttachments = false;
    previewOptions.showGroundPlane = false;
    previewOptions.respectBackfaceCulling = false;
    previewOptions.width = 640;
    previewOptions.height = 360;
    const auto restoredPreviewDescriptor = renderer->requestGroveTreePreview(
        32, &previewLod, &previewDefinition.materials, 0.7f, 0.25f, 13.0f, {0.0f, 0.0f, 4.0f}, previewOptions);
    Expect(restoredPreviewDescriptor != VK_NULL_HANDLE, "restored preview did not allocate a display texture");
    engine.Render();

    // Oversized requests clamp to the bounded allocation limit while preserving aspect.
    previewOptions.width = 8192;
    previewOptions.height = 4096;
    previewOptions.wireframe = true;
    previewOptions.shadedWireframe = false;
    previewOptions.showGrid = true;
    renderer->requestGroveTreePreview(
        3, &previewLod, &previewDefinition.materials, 0.8f, 0.3f, 14.0f, {0.0f, 0.0f, 4.0f}, previewOptions);
    engine.Render();
    previewResources = renderer->GetProjectResourceStats();
    Expect(previewResources.grovePreviewWidth == 2048 && previewResources.grovePreviewHeight == 1024,
           "oversized Grove preview request was not clamped to the resource bound");

    // Cycle sizes/content while the preview stays open; each frame retires its old image safely.
    for (int iteration = 0; iteration < 4; ++iteration) {
        previewOptions.width = (iteration % 2 == 0) ? 256u : 480u;
        previewOptions.height = (iteration % 2 == 0) ? 144u : 270u;
        previewOptions.wireframe = iteration % 2 != 0;
        previewOptions.shadedWireframe = iteration % 2 != 0;
        previewOptions.showGrid = iteration % 2 == 0;
        previewOptions.highlightGroup = iteration % 2 == 0 ? highlightGroup : std::string{};
        const auto cycleDescriptor = renderer->requestGroveTreePreview(
            static_cast<uint64_t>(4 + iteration), &previewLod, &previewDefinition.materials,
            0.65f + 0.1f * static_cast<float>(iteration), 0.22f, 12.0f, {0.0f, 0.0f, 4.0f}, previewOptions);
        Expect(cycleDescriptor != VK_NULL_HANDLE, "Grove preview size/content cycle lost its display texture");
        engine.Render();
    }
    previewResources = renderer->GetProjectResourceStats();
    Expect(previewResources.grovePreview && previewResources.grovePreviewWidth == 480 &&
           previewResources.grovePreviewHeight == 270 && previewResources.grovePreviewResizes >= 5,
           "Grove preview did not keep the final resized dimensions");

    engine.CloseProject();
    const auto resources = renderer->GetProjectResourceStats();
    Expect(resources.groveSpecies == 0 && resources.groveMeshes == 0,
           "project close did not release Grove GPU resources");
    Expect(!resources.grovePreview, "project close did not release Grove preview GPU resources");
    Expect(engine.scene.GroveCollisionBodyCount() == 0,
           "project close did not release Grove static trunk collision bodies");

    // Reopen the project and recreate the preview to verify repeated open/close lifecycles.
    Expect(engine.OpenProject((project / "scene.json").string(), project.string()),
           "Grove render project did not reopen after preview release");
    previewOptions.width = 256;
    previewOptions.height = 144;
    previewOptions.wireframe = false;
    previewOptions.showCanopyEnvelope = false;
    previewOptions.showBranchSkeleton = false;
    previewOptions.showWhorlLevels = false;
    previewOptions.showAttachments = false;
    previewOptions.showGroundPlane = false;
    previewOptions.respectBackfaceCulling = false;
    previewOptions.shadedWireframe = false;
    previewOptions.showGrid = true;
    previewOptions.windStrength = 0.35f;
    previewOptions.windTime = 2.0f;
    previewOptions.highlightGroup = highlightGroup;
    const auto reopenedDescriptor = renderer->requestGroveTreePreview(
        99, &previewLod, &previewDefinition.materials, 0.7f, 0.25f, 13.0f, {0.0f, 0.0f, 4.0f}, previewOptions);
    Expect(reopenedDescriptor != VK_NULL_HANDLE,
           "Grove preview did not recreate cleanly after project reopen");
    engine.Render();
    previewResources = renderer->GetProjectResourceStats();
    Expect(previewResources.grovePreview && previewResources.grovePreviewWidth == 256 &&
           previewResources.grovePreviewHeight == 144,
           "reopened Grove preview did not restore its render targets");
    engine.CloseProject();
    engine.Shutdown();
    std::error_code ignored;
    fs::remove(impostorPng, ignored);
    fs::remove(impostorJson, ignored);
    fs::remove_all(cacheRoot, ignored);
    std::cout << "Grove instanced rendering, culling, LOD and lifecycle passed\n";
    return 0;
}

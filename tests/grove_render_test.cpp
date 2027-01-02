#include "core/Engine.hpp"
#include "IO/GroveSceneSerializer.hpp"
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

void TestResidentSettingsValidation() {
    nlohmann::json scene = {
        {"SchemaVersion", 1},
        {"Vegetation", {
            {"SchemaVersion", 1},
            {"GPUResident", {
                {"Enabled", true},
                {"MaxResidentInstances", 0},
                {"MaxResidentBytes", 0}
            }}
        }}
    };
    Grove::Vegetation vegetation;
    std::string error;
    Expect(!GroveSceneSerializer::Load(scene, vegetation, &error) && error.find("GPUResident") != std::string::npos,
           "invalid GPU-resident budgets were accepted by the Grove scene serializer");
    nlohmann::json badDriven = {
        {"SchemaVersion", 1},
        {"Vegetation", {
            {"SchemaVersion", 1},
            {"GPUResident", {
                {"Enabled", true},
                {"MaxResidentInstances", 1024},
                {"MaxResidentBytes", 1024 * 128},
                {"GPUDrivenSelection", "yes"}
            }}
        }}
    };
    Expect(!GroveSceneSerializer::Load(badDriven, vegetation, &error) &&
           error.find("GPUDrivenSelection") != std::string::npos,
           "non-boolean GPUDrivenSelection was accepted by the Grove scene serializer");
    nlohmann::json badHiZ = badDriven;
    badHiZ["Vegetation"]["GPUResident"]["GPUDrivenSelection"] = true;
    badHiZ["Vegetation"]["HiZOcclusion"] = "yes";
    Expect(!GroveSceneSerializer::Load(badHiZ, vegetation, &error) &&
           error.find("HiZOcclusion") != std::string::npos,
           "non-boolean HiZOcclusion was accepted by the Grove scene serializer");
}

void TestResidentCameraPrecision() {
    Grove::Placement placement;
    placement.id = "far_precision_probe";
    placement.position = {1'000'000'128.25, -2'000'000'256.5, 12.75};
    placement.yawDegrees = 37.0f;
    placement.scale = 1.25f;
    placement.tint = {0.8f, 0.9f, 0.7f, 1.0f};
    const double expectedAnchorX = std::floor(placement.position.x / 256.0) * 256.0;
    const double expectedAnchorY = std::floor(placement.position.y / 256.0) * 256.0;
    const double expectedAnchorZ = std::floor(placement.position.z / 256.0) * 256.0;
    const GroveResidentPlanetInfo planetInfo{placement.position + glm::dvec3(0.0, 0.0, 100.0), 18000.0f};
    const auto record = GroveResidentStorage::BuildRecord(placement, 1.0f, planetInfo);
    Expect(record.anchorHigh.x == static_cast<float>(expectedAnchorX) &&
           record.anchorHigh.y == static_cast<float>(expectedAnchorY) &&
           record.model[3].x == static_cast<float>(placement.position.x - expectedAnchorX) &&
           record.model[3].y == static_cast<float>(placement.position.y - expectedAnchorY),
           "resident instance anchor decomposition is not aligned/deterministic");
    const glm::dvec3 expectedPlanetRelative = planetInfo.center -
        glm::dvec3(expectedAnchorX, expectedAnchorY, expectedAnchorZ);
    Expect(record.planet.w == planetInfo.radius &&
           glm::length(glm::vec3(record.planet) - glm::vec3(expectedPlanetRelative)) < 1e-2f,
           "resident instance did not preserve exact per-placement planet center/radius");
    const glm::dvec3 camera = placement.position + glm::dvec3(3.0, -4.0, 2.0);
    glm::vec4 high;
    glm::vec4 low;
    GroveResidentStorage::SplitCameraOrigin(camera, high, low);
    const glm::vec3 relative = GroveResidentStorage::ResolveCameraRelativePosition(record, high, low);
    const glm::vec3 expected = glm::vec3(placement.position - camera);
    Expect(glm::length(relative - expected) < 1e-3f,
           "camera-relative anchor decomposition lost large-world precision");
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
    TestResidentSettingsValidation();
    TestResidentCameraPrecision();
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
    {
        std::string recipeError;
        const Grove::ScatterRecipe originalRecipe = engine.scene.vegetation.ScatterRecipes().front();
        Grove::ScatterRecipe filtered = originalRecipe;
        filtered.surface.enabled = true;
        filtered.surface.allowedLayers = {"grass"};
        filtered.surface.excludedLayers = {"base"};
        filtered.surface.minAllowedWeight = 0.6;
        filtered.surface.excludedThreshold = 0.1;
        filtered.surface.densityFromWeight = 0.35;
        filtered.surface.edgeClearance = 2.5;
        Expect(engine.scene.vegetation.UpdateScatterRecipe(0, filtered, &recipeError),
               recipeError.empty() ? "could not apply surface filter recipe" : recipeError.c_str());
        const fs::path surfaceRoundTripPath = cacheRoot / "surface_roundtrip.json";
        SceneSerializer writer(&engine.scene, renderer);
        Expect(writer.Serialize(surfaceRoundTripPath.string()), "surface-filtered scene did not serialize");
        Scene roundTrip;
        SceneSerializer reader(&roundTrip, renderer);
        Expect(reader.Deserialize(surfaceRoundTripPath.string()), "surface-filtered scene did not deserialize");
        Expect(roundTrip.vegetation.ScatterRecipes().size() == 1,
               "surface-filtered scatter recipe did not round-trip");
        const auto& loaded = roundTrip.vegetation.ScatterRecipes().front().surface;
        Expect(loaded.enabled && loaded.allowedLayers == std::vector<std::string>{"grass"} &&
               loaded.excludedLayers == std::vector<std::string>{"base"} &&
               std::abs(loaded.minAllowedWeight - 0.6) < 1e-6 &&
               std::abs(loaded.excludedThreshold - 0.1) < 1e-6 &&
               std::abs(loaded.densityFromWeight - 0.35) < 1e-6 &&
               std::abs(loaded.edgeClearance - 2.5) < 1e-6,
               "surface filter settings did not round-trip through scene serialization");
        Expect(engine.scene.vegetation.UpdateScatterRecipe(0, originalRecipe, &recipeError),
               recipeError.empty() ? "could not restore original scatter recipe" : recipeError.c_str());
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
    Expect(stats.uploadedVisibleBytes == 9 * 112, "visible instance buffer was not uploaded with the expected byte count");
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

    // Phase 11E: persistent GPU-resident instance storage. The first frame uploads
    // each unique placement once; stationary frames upload only compact selection
    // entries, and placement/capacity changes fall back safely when necessary.
    engine.scene.vegetation.settings.gpuResident.enabled = true;
    engine.scene.vegetation.settings.gpuResident.maxResidentInstances = 64;
    engine.scene.vegetation.settings.gpuResident.maxResidentBytes = 64ULL * 128ULL;
    engine.scene.vegetation.settings.gpuResident.gpuDrivenSelection = true;
    engine.scene.vegetation.settings.cull.hiZOcclusion = true;
    {
        const fs::path residentRoundTripPath = cacheRoot / "resident_roundtrip.json";
        SceneSerializer writer(&engine.scene, renderer);
        Expect(writer.Serialize(residentRoundTripPath.string()), "resident vegetation scene did not serialize");
        Scene roundTrip;
        SceneSerializer reader(&roundTrip, renderer);
        Expect(reader.Deserialize(residentRoundTripPath.string()), "resident vegetation scene did not deserialize");
        Expect(roundTrip.vegetation.settings.gpuResident.enabled &&
               roundTrip.vegetation.settings.gpuResident.maxResidentInstances == 64 &&
               roundTrip.vegetation.settings.gpuResident.maxResidentBytes == 64ULL * 128ULL &&
               roundTrip.vegetation.settings.gpuResident.gpuDrivenSelection &&
               roundTrip.vegetation.settings.cull.hiZOcclusion,
               "GPU-resident settings did not round-trip through scene serialization");
    }
    engine.scene.vegetation.settings.gpuResident.gpuDrivenSelection = false;
    engine.scene.vegetation.settings.cull.hiZOcclusion = false;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && !stats.gpuResidentFallback,
           "GPU-resident Grove path was not active for the resident storage test");
    Expect(stats.residentInstances == 9 && stats.residentCapacity == 64 &&
           stats.residentBytes == 64ULL * 128ULL,
           "GPU-resident storage did not allocate the expected instance records");
    Expect(stats.visibleInstances == 9 && stats.shadowInstances == 9 &&
           stats.visibleDraws == 6 && stats.shadowDraws == 24,
           "GPU-resident rendering changed visible/shadow instance or draw counts");
    Expect(stats.uploadedVisibleBytes == 0 && stats.uploadedShadowBytes == 0,
           "GPU-resident first frame unexpectedly used legacy full-instance uploads");
    Expect(stats.uploadedResidentBytes == 9u * 128u && stats.uploadedSelectionBytes == 18u * 8u,
           "GPU-resident first frame did not upload one record per placement plus selections");
    Expect(std::isfinite(stats.lastSelectionMs) && stats.lastSelectionMs >= 0.0 &&
           std::isfinite(stats.lastPreparationMs) && stats.lastPreparationMs >= 0.0 &&
           std::isfinite(stats.completeFrameMs) && stats.completeFrameMs >= 0.0,
           "CPU Grove preparation/timing metrics were invalid");
    if (stats.gpuTimingAvailable) {
        Expect(std::isfinite(stats.gpuUploadMs) && std::isfinite(stats.gpuTotalMs) &&
               std::isfinite(stats.gpuShadowFinalizeMs) && std::isfinite(stats.gpuColorFinalizeMs) &&
               stats.gpuUploadMs >= 0.0 && stats.gpuShadowCullMs >= 0.0 &&
               stats.gpuShadowFinalizeMs >= 0.0 &&
               stats.gpuShadowRenderMs >= 0.0 && stats.gpuColorCullMs >= 0.0 &&
               stats.gpuColorFinalizeMs >= 0.0 && stats.gpuColorRenderMs >= 0.0 &&
               stats.gpuImpostorMs >= 0.0 && stats.gpuTotalMs >= 0.0 &&
               std::isfinite(stats.gpuOpaqueMs) && std::isfinite(stats.gpuHiZBuildMs) &&
               std::isfinite(stats.gpuFrameMs) && stats.gpuOpaqueMs >= 0.0 &&
               stats.gpuHiZBuildMs >= 0.0 && stats.gpuFrameMs >= 0.0,
               "GPU timestamp measurements were not finite/non-negative");
    }
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && !stats.gpuResidentFallback &&
           stats.uploadedResidentBytes == 0 && stats.uploadedVisibleBytes == 0 &&
           stats.uploadedShadowBytes == 0 && stats.uploadedSelectionBytes == 18u * 8u &&
           stats.residentInstances == 9,
           "stationary GPU-resident forest re-uploaded persistent instance records");

    camera->Position = {4.0, -24.0, 5.0};
    camera->LookAt({0.0, 0.0, 2.0});
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && stats.uploadedResidentBytes == 0 && stats.uploadedVisibleBytes == 0 &&
           stats.visibleInstances == 9 && stats.shadowInstances == 9,
           "camera movement forced a persistent instance upload or changed visibility");
    camera->Position = {0.0, -24.0, 5.0};
    camera->LookAt({0.0, 0.0, 2.0});

    auto movedPlacement = engine.scene.vegetation.Placements().front();
    const std::string movedId = movedPlacement.id;
    movedPlacement.position.x += 0.25;
    std::string placementError;
    Expect(engine.scene.vegetation.UpdatePlacement(movedPlacement, &placementError),
           placementError.empty() ? "could not update resident placement" : placementError.c_str());
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && stats.uploadedResidentBytes == 128u && stats.uploadedVisibleBytes == 0 &&
           stats.residentEvictions >= 1 && stats.visibleInstances == 9,
           "modified placement did not perform a dirty resident record upload");
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.uploadedResidentBytes == 0 && stats.residentInstances == 9 &&
           stats.visibleInstances == 9,
           "unchanged replacement record was uploaded again");

    auto variantPlacement = engine.scene.vegetation.Placements().front();
    const uint32_t originalVariant = variantPlacement.variant;
    variantPlacement.variant = (originalVariant + 1u) % 3u;
    Expect(engine.scene.vegetation.UpdatePlacement(variantPlacement, &placementError),
           placementError.empty() ? "could not update resident placement variant" : placementError.c_str());
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && !stats.gpuResidentFallback &&
           stats.uploadedResidentBytes == 128u && stats.residentEvictions >= 1 &&
           stats.visibleInstances == 9,
           "placement variant change did not dirty-upload its resident record");
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.uploadedResidentBytes == 0 && stats.residentInstances == 9,
           "unchanged resident record was uploaded again after a variant change");
    variantPlacement.variant = originalVariant;
    Expect(engine.scene.vegetation.UpdatePlacement(variantPlacement, &placementError),
           placementError.empty() ? "could not restore resident placement variant" : placementError.c_str());
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && stats.uploadedResidentBytes == 128u && stats.visibleInstances == 9,
           "restored resident placement variant did not dirty-upload its record");

    const auto removedPlacement = engine.scene.vegetation.Placements().front();
    Expect(engine.scene.vegetation.RemovePlacement(removedPlacement.id, &placementError),
           placementError.empty() ? "could not remove resident placement" : placementError.c_str());
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && stats.uploadedResidentBytes == 0 && stats.visibleInstances == 8 &&
           stats.residentInstances <= 8 && stats.residentPendingRetirees >= 1 && stats.residentEvictions >= 1,
           "streamed placement removal did not evict its persistent record safely");
    Expect(engine.scene.vegetation.AddPlacement(removedPlacement, &placementError),
           placementError.empty() ? "could not restore removed placement" : placementError.c_str());
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && stats.visibleInstances == 9 && stats.uploadedResidentBytes == 128u,
           "streamed insertion did not dirty-upload the new resident record");

    // Capacity exhaustion must fall back to the legacy path for affected batches
    // without dropping geometry, while restoring the budget recovers residency.
    engine.scene.vegetation.settings.gpuResident.maxResidentInstances = 3;
    engine.scene.vegetation.settings.gpuResident.maxResidentBytes = 3ULL * 128ULL;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResidentFallback && stats.residentOverflow > 0 &&
           stats.residentInstances <= 3 && stats.visibleInstances == 9 &&
           stats.visibleDraws == 6 && stats.uploadedVisibleBytes > 0,
           "GPU-resident capacity exhaustion did not fall back cleanly");
    engine.scene.vegetation.settings.gpuResident.maxResidentInstances = 64;
    engine.scene.vegetation.settings.gpuResident.maxResidentBytes = 64ULL * 128ULL;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && !stats.gpuResidentFallback && stats.visibleInstances == 9 &&
           stats.visibleDraws == 6 && stats.shadowDraws == 24,
           "GPU-resident path did not recover after increasing capacity");

    // Resident crossfade stays within the same nine persistent records.
    engine.scene.vegetation.settings.cull.lodDistances = {25.0, 60.0};
    engine.scene.vegetation.settings.cull.crossfadeMeters = 10.0;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && !stats.gpuResidentFallback && stats.visibleInstances == 12 &&
           stats.shadowInstances == 12 && stats.residentInstances == 9 &&
           stats.uploadedResidentBytes == 0 && stats.uploadedSelectionBytes == 24u * 8u,
           "GPU-resident crossfade duplicated persistent records or used legacy uploads");
    engine.scene.vegetation.settings.cull.crossfadeMeters = 0.0;
    engine.scene.vegetation.settings.cull.lodDistances = {35.0, 90.0};
    renderer->SetMSAASamples(VK_SAMPLE_COUNT_1_BIT);
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && !stats.gpuResidentFallback && stats.visibleInstances == 9,
           "GPU-resident storage did not survive the 1x MSAA rebuild");
    renderer->SetMSAASamples(VK_SAMPLE_COUNT_4_BIT);
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && !stats.gpuResidentFallback && stats.visibleInstances == 9,
           "GPU-resident storage did not survive the 4x MSAA rebuild");
    const auto originalRetro = renderer->GetRetroRendering();
    auto resizedRetro = originalRetro;
    resizedRetro.enabled = true;
    resizedRetro.renderHeight = originalRetro.renderHeight == 270 ? 240 : 270;
    renderer->SetRetroRendering(resizedRetro);
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && !stats.gpuResidentFallback && stats.visibleInstances == 9,
           "GPU-resident storage did not survive viewport target resize");
    renderer->SetRetroRendering(originalRetro);
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && !stats.gpuResidentFallback && stats.visibleInstances == 9,
           "GPU-resident storage did not recover after viewport target restore");
    engine.scene.vegetation.settings.cull.gpuCulling = false;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(!stats.gpuResident && stats.gpuResidentFallback && stats.visibleInstances == 9 &&
           stats.visibleDraws == 6 && stats.uploadedVisibleBytes == 9 * 112,
           "CPU fallback path with resident storage enabled was not preserved");
    engine.scene.vegetation.settings.cull.gpuCulling = true;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && !stats.gpuResidentFallback && stats.visibleInstances == 9,
           "GPU-resident path did not recover after re-enabling GPU culling");
    // Phase 11F: GPU-driven visibility/LOD selection compacts active resident slots
    // without per-frame CPU selection or selection-list uploads.
    engine.scene.vegetation.settings.gpuResident.gpuDrivenSelection = true;
    engine.scene.vegetation.settings.cull.hysteresisMeters = 0.0;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && !stats.gpuResidentFallback &&
           stats.gpuDrivenSelection && !stats.gpuDrivenFallback &&
           stats.gpuDrivenCandidates == 9 && stats.gpuDrivenBatches > 0 &&
           stats.uploadedGpuBatchParamsBytes > 0 && stats.uploadedSelectionBytes == 0 &&
           stats.uploadedVisibleBytes == 0 && stats.uploadedShadowBytes == 0 &&
           stats.uploadedResidentBytes == 0 && stats.residentInstances == 9 &&
           stats.gpuCullDispatches > 0 && stats.gpuCullFinalizeDispatches > 0 &&
           stats.gpuCullDraws > 0,
           "GPU-driven selection did not compact resident slots or upload selection lists");
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuDrivenSelection && !stats.gpuDrivenFallback &&
           stats.uploadedResidentBytes == 0 && stats.uploadedSelectionBytes == 0 &&
           stats.uploadedGpuBatchParamsBytes > 0,
           "stationary GPU-driven frame uploaded persistent or selection records");
    engine.scene.vegetation.settings.cull.hiZOcclusion = true;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuDrivenSelection && !stats.gpuDrivenFallback &&
           stats.hiZOcclusion && !stats.hiZOcclusionFallback &&
           stats.hiZPyramidLevels > 1 &&
           stats.hiZBuildDispatches == stats.hiZPyramidLevels &&
           stats.gpuCullDraws > 0 &&
           stats.uploadedSelectionBytes == 0 && stats.uploadedVisibleBytes == 0,
           "Hi-Z occlusion culling did not build its pyramid or stay on the GPU-driven path");
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.hiZOcclusion && !stats.hiZOcclusionFallback &&
           stats.hiZBuildDispatches == stats.hiZPyramidLevels,
           "stationary Hi-Z frame did not rebuild the current-frame depth pyramid");
    renderer->SetMSAASamples(VK_SAMPLE_COUNT_4_BIT);
    engine.Render();
    stats = renderer->GetGroveStats();
    const bool msaaHiZActive = stats.hiZOcclusion && !stats.hiZOcclusionFallback;
    Expect(stats.gpuDrivenSelection &&
           (msaaHiZActive
                ? (stats.hiZBuildDispatches == stats.hiZPyramidLevels && stats.hiZPyramidLevels > 1)
                : (stats.hiZOcclusionFallback && !stats.hiZOcclusion && stats.hiZBuildDispatches == 0)),
           "Hi-Z MSAA handling did not stay conservatively active or fall back safely");
    renderer->SetMSAASamples(VK_SAMPLE_COUNT_1_BIT);
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuDrivenSelection && stats.hiZOcclusion && !stats.hiZOcclusionFallback &&
           stats.hiZBuildDispatches == stats.hiZPyramidLevels,
           "Hi-Z resources did not survive restoring the 1x viewport");
    engine.scene.vegetation.settings.cull.hiZOcclusion = false;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuDrivenSelection && !stats.hiZOcclusion,
           "disabling Hi-Z did not restore plain GPU-driven selection");
    // Crossfade and placement edits stay on the GPU-driven path and keep resident
    // metadata/slot state in sync.
    engine.scene.vegetation.settings.cull.lodDistances = {25.0, 60.0};
    engine.scene.vegetation.settings.cull.crossfadeMeters = 10.0;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && stats.gpuDrivenSelection && !stats.gpuDrivenFallback &&
           stats.uploadedSelectionBytes == 0 && stats.uploadedVisibleBytes == 0 &&
           stats.uploadedGpuBatchParamsBytes > 0 && stats.gpuDrivenBatches > 0,
           "GPU-driven crossfade batch selection did not stay resident/surface driven");
    engine.scene.vegetation.settings.cull.crossfadeMeters = 0.0;
    engine.scene.vegetation.settings.cull.lodDistances = {35.0, 90.0};
    auto gpuDrivenEdit = engine.scene.vegetation.Placements().front();
    gpuDrivenEdit.position.x += 0.25;
    Expect(engine.scene.vegetation.UpdatePlacement(gpuDrivenEdit, &placementError),
           placementError.empty() ? "could not update GPU-driven placement" : placementError.c_str());
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuDrivenSelection && !stats.gpuDrivenFallback &&
           stats.uploadedResidentBytes == 128u && stats.gpuDrivenCandidates == 9,
           "GPU-driven placement update did not upload its resident record");
    const std::string gpuDrivenRemovedId = gpuDrivenEdit.id;
    Expect(engine.scene.vegetation.RemovePlacement(gpuDrivenRemovedId, &placementError),
           placementError.empty() ? "could not remove GPU-driven placement" : placementError.c_str());
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuDrivenSelection && stats.gpuDrivenCandidates == 8 &&
           stats.residentPendingRetirees >= 1,
           "GPU-driven placement removal did not retire its resident slot");
    Expect(engine.scene.vegetation.AddPlacement(gpuDrivenEdit, &placementError),
           placementError.empty() ? "could not restore GPU-driven placement" : placementError.c_str());
    gpuDrivenEdit.position.x -= 0.25;
    Expect(engine.scene.vegetation.UpdatePlacement(gpuDrivenEdit, &placementError),
           placementError.empty() ? "could not restore GPU-driven placement position" : placementError.c_str());
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuDrivenSelection && stats.gpuDrivenCandidates == 9,
           "GPU-driven placement restore did not return to the active resident set");

    engine.scene.vegetation.settings.cull.maxVisibleInstances = 4;
    engine.scene.vegetation.settings.cull.hiZOcclusion = true;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuDrivenFallback && !stats.gpuDrivenSelection &&
           stats.hiZOcclusionFallback && !stats.hiZOcclusion &&
           stats.visibleInstances == 4 && stats.visibleDraws > 0 &&
           !stats.gpuDrivenBatches,
           "GPU-driven selection did not fall back when the CPU budget could drop candidates");
    engine.scene.vegetation.settings.cull.hiZOcclusion = false;
    engine.scene.vegetation.settings.cull.maxVisibleInstances = 8192;
    engine.scene.vegetation.settings.cull.hysteresisMeters = 1.5;
    engine.scene.vegetation.settings.gpuResident.gpuDrivenSelection = false;
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && !stats.gpuDrivenSelection && !stats.gpuDrivenFallback &&
           stats.visibleInstances == 9,
           "CPU-selected resident rendering did not recover after GPU-driven testing");

    engine.scene.vegetation.settings.gpuResident.enabled = false;
    engine.Render();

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
    auto planetImpostor = engine.scene.vegetation.Placements().front();
    const auto originalPlanetImpostor = planetImpostor;
    planetImpostor.up = glm::normalize(glm::vec3(0.35f, 0.15f, 0.92f));
    planetImpostor.yawDegrees = 37.0f;
    planetImpostor.planetId = 42;
    planetImpostor.regionId = 7;
    Expect(engine.scene.vegetation.UpdatePlacement(planetImpostor, &impostorError),
           impostorError.empty() ? "could not orient planet impostor fixture" : impostorError.c_str());
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.impostorInstances == 9 && stats.impostorDraws == 1,
           "planet-oriented impostor fixture did not render in the expected batch");
    Expect(engine.scene.vegetation.UpdatePlacement(originalPlanetImpostor, &impostorError),
           impostorError.empty() ? "could not restore impostor fixture orientation" : impostorError.c_str());
    engine.Render();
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
    engine.scene.vegetation.settings.gpuResident.enabled = true;
    camera->Position = {0.0, -24.0, 5.0};
    camera->LookAt({0.0, 0.0, 2.0});
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && !stats.gpuResidentFallback && stats.visibleInstances == 9 &&
           stats.visibleDraws == 6 && stats.residentInstances <= 9,
           "GPU-resident storage did not recover cleanly after project close/reopen");

    // Roll back partially acquired resident records when a whole batch cannot fit.
    // Removing six placements leaves the three variant-0 placements; adding 60 copies
    // fills a 64-record budget to 63 active records, leaving exactly one free slot.
    engine.scene.vegetation.settings.gpuResident.maxResidentInstances = 64;
    engine.scene.vegetation.settings.gpuResident.maxResidentBytes = 64ULL * 128ULL;
    std::vector<std::string> removeIds;
    for (const auto& placement : engine.scene.vegetation.Placements()) {
        if (placement.variant != 0) removeIds.push_back(placement.id);
    }
    for (const auto& id : removeIds) {
        Expect(engine.scene.vegetation.RemovePlacement(id, &placementError),
               placementError.empty() ? "could not remove placement for rollback test" : placementError.c_str());
    }
    engine.Render();
    auto rollbackBase = engine.scene.vegetation.Placements().front();
    for (int i = 0; i < 60; ++i) {
        Grove::Placement extra = rollbackBase;
        extra.id = "resident_rollback_extra_" + std::to_string(i);
        Expect(engine.scene.vegetation.AddPlacement(extra, &placementError),
               placementError.empty() ? "could not add placement for rollback test" : placementError.c_str());
    }
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResident && !stats.gpuResidentFallback && stats.residentInstances == 63 &&
           stats.residentCapacity == 64 && stats.visibleInstances == 63,
           "rollback setup did not fill the resident budget to capacity minus one");
    auto rollbackPlacements = engine.scene.vegetation.Placements();
    for (int i = 0; i < 3; ++i) {
        Grove::Placement updated = rollbackPlacements[i];
        updated.position.x += 0.5;
        Expect(engine.scene.vegetation.UpdatePlacement(updated, &placementError),
               placementError.empty() ? "could not update placement for rollback test" : placementError.c_str());
    }
    engine.Render();
    stats = renderer->GetGroveStats();
    Expect(stats.gpuResidentFallback && stats.residentOverflow > 0 &&
           stats.uploadedResidentBytes == 0 && stats.uploadedVisibleBytes > 0 &&
           stats.visibleInstances == 63 && stats.residentInstances <= 61,
           "partially acquired resident batch was not rolled back on capacity exhaustion");
    engine.CloseProject();
    engine.Shutdown();
    std::error_code ignored;
    fs::remove(impostorPng, ignored);
    fs::remove(impostorJson, ignored);
    fs::remove_all(cacheRoot, ignored);
    std::cout << "Grove instanced rendering, culling, LOD and lifecycle passed\n";
    return 0;
}

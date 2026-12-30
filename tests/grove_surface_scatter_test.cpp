#include <crescendo/GroveVegetation.hpp>
#include <crescendo/IRenderer.hpp>
#include <crescendo/PhysicsServer.hpp>
#include <crescendo/Scene.hpp>
#include <crescendo/Surface.hpp>
#include <crescendo/components/TerrainComponent.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace Crescendo;
using namespace Crescendo::Grove;

constexpr double Epsilon = 1e-6;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

class FakeRenderer final : public IRenderer {
public:
    bool initialize(DisplayServer*) override { return true; }
    bool isInitialized() const override { return true; }
    void shutdown() override {}
    void render(Scene*, SceneManager*, EngineState&, const ProjectFrame&) override {}
    Camera* GetMainCamera() override { return nullptr; }
    int acquireMesh(const std::string&, const std::string&, const std::vector<Vertex>&,
                    const std::vector<uint32_t>&) override { return 0; }
    int setProceduralMesh(int meshID, const std::vector<Vertex>& vertices,
                          const std::vector<uint32_t>& indices) override {
        if (vertices.empty() || indices.empty()) return 0;
        return meshID >= 0 ? meshID : ++nextMesh;
    }
    bool updateMesh(int, const std::vector<Vertex>&) override { return true; }
    int acquireTexture(const std::string&) override { return 0; }

private:
    int nextMesh = 0;
};

PreparedSpecies MakeSpecies() {
    PreparedSpecies species;
    species.id = "surface_tree";
    species.sources.push_back({"assets/tree.gltf", 0, 0});
    for (uint32_t v = 0; v < 2; ++v) {
        PreparedVariant variant;
        variant.placements.push_back({0, -1, glm::dmat4(1.0)});
        for (uint32_t l = 0; l < 2; ++l) {
            PreparedLod lod;
            lod.bounds.min = glm::vec3(-1.0f, -1.0f, 0.0f);
            lod.bounds.max = glm::vec3(1.0f, 1.0f, 4.0f - static_cast<float>(l));
            PreparedMesh mesh;
            mesh.materialSource = 0;
            mesh.vertices.push_back({});
            mesh.indices = {0, 0, 0};
            lod.meshes.push_back(std::move(mesh));
            variant.lods.push_back(std::move(lod));
        }
        species.variants.push_back(std::move(variant));
    }
    return species;
}

bool SamePlacement(const Placement& a, const Placement& b) {
    return a.id == b.id && a.species == b.species && a.variant == b.variant &&
        a.position == b.position && a.yawDegrees == b.yawDegrees && a.scale == b.scale &&
        a.tint == b.tint && a.owner == b.owner && a.windPhase == b.windPhase;
}

bool SamePlacements(const std::vector<Placement>& a, const std::vector<Placement>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!SamePlacement(a[i], b[i])) return false;
    }
    return true;
}

Heightfield MakeField(glm::dvec2 size, glm::ivec2 cells, double height,
                      const std::function<void(Heightfield&, int, int, size_t)>& paint = {}) {
    Heightfield field;
    field.size = size;
    field.cells = cells;
    const int stride = cells.x + 1;
    field.heights.resize(static_cast<std::size_t>(stride * (cells.y + 1)),
                         static_cast<float>(height));
    if (paint) {
        field.surfaceWeights.resize(field.heights.size(), glm::vec2(0.0f));
        for (int y = 0; y <= cells.y; ++y) {
            for (int x = 0; x <= cells.x; ++x) {
                paint(field, x, y, static_cast<std::size_t>(y * stride + x));
            }
        }
    }
    return field;
}

TerrainComponent* AddTerrain(Scene& scene, FakeRenderer& renderer, Heightfield field) {
    CBaseEntity* entity = scene.CreateEntity();
    entity->origin = {0.0, 0.0, 0.0};
    TerrainComponent* terrain = entity->AddComponent<TerrainComponent>(renderer, scene);
    const char* error = terrain->Commit(std::move(field));
    Require(error == nullptr, std::string("terrain commit failed: ") + (error ? error : ""));
    return terrain;
}

ScatterRecipe BaseRecipe(const std::string& id, const std::string& species, double density,
                         double cellSize, double minSpacing) {
    ScatterRecipe recipe;
    recipe.id = id;
    recipe.species = species;
    recipe.seed = 4242;
    recipe.densityPerHectare = density;
    recipe.cellSize = cellSize;
    recipe.minSpacing = minSpacing;
    recipe.maxSlopeDegrees = 45.0;
    recipe.roadShoulder = 0.0;
    recipe.roadSafetySetback = 0.0;
    recipe.treeRadius = 0.0;
    recipe.scaleMin = 1.0;
    recipe.scaleMax = 1.0;
    return recipe;
}

void FinishScene(Scene& scene, PhysicsServer& physics) {
    scene.Clear();
    physics.ClearEntityBodies();
}

void CheckSurfaceSamplingAndTransform() {
    Heightfield field = MakeField({64.0, 64.0}, {8, 8}, 0.0,
        [](Heightfield& f, int x, int y, size_t index) {
            const double grass = std::clamp((x + y) / 16.0, 0.0, 1.0);
            const double dirt = std::clamp((8 - x) / 32.0, 0.0, 0.25);
            f.surfaceWeights[index] = {static_cast<float>(grass), static_cast<float>(dirt)};
        });
    for (int y = 0; y <= 8; ++y) {
        for (int x = 0; x <= 8; ++x) {
            field.heights[static_cast<size_t>(y * 9 + x)] =
                static_cast<float>(0.1 * x + 0.05 * y);
        }
    }

    SurfaceTransform transform = SurfaceTransform::FromEntity({10.0, -4.0, 2.0}, {}, {1.0f, 1.0f, 1.0f});
    HeightfieldSurfaceSampler sampler(field, transform, 17);
    std::vector<std::string> names;
    sampler.LayerNames(names);
    Require(names.size() == 3 && names[0] == "base" && names[1] == "grass" && names[2] == "dirt",
            "heightfield surface layer names are not the stable base/grass/dirt identifiers");
    Require(sampler.HasLayer("grass") && !sampler.HasLayer("gravel"),
            "surface layer lookup did not distinguish present and missing layers");

    // Query at local (2.5, 1.25): cell (0,0), u=0.3125, v=0.15625 with u+v <= 1.
    SurfaceSample sample;
    SurfaceQuery query;
    query.position = {12.5, -2.75, 3.0};
    Require(sampler.Sample(query, sample) && sample.valid, "scaled/translated heightfield sample was invalid");
    Require(std::abs(sample.position.x - 12.5) < Epsilon && std::abs(sample.position.y + 2.75) < Epsilon,
            "surface sample world position did not match the query grid point");
    const double expectedHeight = 2.0 + (1.0 - 0.3125 - 0.15625) * 0.0 + 0.3125 * 0.1 + 0.15625 * 0.05;
    Require(std::abs(sample.position.z - expectedHeight) < 1e-4,
            "surface height interpolation did not match the render-mesh diagonal");
    const double ha = std::clamp(0.0 / 16.0, 0.0, 1.0);
    const double hb = std::clamp(1.0 / 16.0, 0.0, 1.0);
    const double hc = std::clamp(1.0 / 16.0, 0.0, 1.0);
    const double expectedGrass = (1.0 - 0.3125 - 0.15625) * ha + 0.3125 * hb + 0.15625 * hc;
    Require(std::abs(sample.Weight(SurfaceLayerIdOf("grass")) - expectedGrass) < 1e-5,
            "surface grass weight did not match shader diagonal interpolation");
    Require(std::abs(sample.BaseWeight() + sample.Weight(SurfaceLayerIdOf("grass")) +
                     sample.Weight(SurfaceLayerIdOf("dirt")) - 1.0f) < 1e-4,
            "surface normalized weights did not sum to one");
    Require(sample.up.z > 0.999f && sample.normal.z > 0.9f,
            "heightfield surface up/normal were not world-space Z-up");
    Require(sample.revision == 17, "surface sample did not carry the sampler revision");

    // Rotated + scaled transformed terrain.
    SurfaceTransform rotated;
    rotated.origin = {5.0, 7.0, 1.0};
    rotated.rotation = glm::angleAxis(glm::radians(90.0), glm::dvec3(0.0, 0.0, 1.0));
    rotated.scale = glm::dvec3(2.0, 2.0, 1.0);
    const glm::dvec3 worldQuery = rotated.ToWorld({2.0, 1.0, 0.0});
    HeightfieldSurfaceSampler rotatedSampler(field, rotated, 3);
    SurfaceSample rotatedSample;
    SurfaceQuery rotatedQuery;
    rotatedQuery.position = {worldQuery.x, worldQuery.y, rotated.origin.z};
    Require(rotatedSampler.Sample(rotatedQuery, rotatedSample) && rotatedSample.valid,
            "transformed heightfield surface sample was invalid");
    Require(std::abs(rotatedSample.position.x - worldQuery.x) < 1e-5 &&
            std::abs(rotatedSample.position.y - worldQuery.y) < 1e-5,
            "transformed heightfield sample position was not world-space");
    Require(rotatedSample.up.z > 0.999f, "rotated Z-up terrain lost its world up vector");

    CompositeSurfaceSampler composite;
    composite.AddSampler(std::make_shared<HeightfieldSurfaceSampler>(field, SurfaceTransform{}, 4));
    composite.AddSampler(std::make_shared<HeightfieldSurfaceSampler>(field, rotated, 9));
    std::vector<std::string> compositeNames;
    composite.LayerNames(compositeNames);
    Require(compositeNames.size() == 3 && composite.HasLayer("base"),
            "composite surface sampler did not deduplicate layer names");
    SurfaceSample compositeSample;
    SurfaceQuery compositeQuery;
    compositeQuery.position = {1.0, 1.0, 0.0};
    Require(composite.Sample(compositeQuery, compositeSample) && compositeSample.valid,
            "composite surface sampler could not sample the first provider");
}

void CheckGrassOnlyAsphaltRejection() {
    PhysicsServer physics;
    physics.Initialize();
    FakeRenderer renderer;
    try {
        Scene scene;
        scene.physics = &physics;
        // Left half grass, right half unpainted base material (asphalt).
        Heightfield field = MakeField({64.0, 64.0}, {16, 16}, 0.0,
            [](Heightfield& f, int x, int, size_t index) {
                f.surfaceWeights[index] = {x < 8 ? 1.0f : 0.0f, 0.0f};
            });
        TerrainComponent* terrain = AddTerrain(scene, renderer, field);
        scene.RefreshCaches();

        Vegetation& vegetation = scene.vegetation;
        std::string error;
        Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
        ScatterRecipe recipe = BaseRecipe("grass_only", "tree.tree", 900.0, 16.0, 0.0);
        recipe.surface.enabled = true;
        recipe.surface.allowedLayers = {"grass"};
        recipe.surface.excludedLayers = {"base"};
        recipe.surface.minAllowedWeight = 0.5;
        recipe.surface.excludedThreshold = 0.05;
        Require(vegetation.AddScatterRecipe(recipe, &error), error);
        ScatterStats stats;
        Require(vegetation.RebuildScatter(scene, true, &stats, &error), error);
        Require(stats.placed > 0 && stats.rejectedSurface > 0,
                "grass-only filter did not place on grass or reject asphalt candidates");
        Require(stats.rejectedSurfaceMissing == 0, "valid terrain surface was reported missing");
        for (const auto& placement : vegetation.Placements()) {
            Require(placement.position.x < 32.0 - 1e-4,
                    "grass-only scatter placed vegetation on unpainted asphalt");
        }

        // A grass-only recipe without density modulation on all-grass terrain matches unfiltered.
        Heightfield allGrass = MakeField({64.0, 64.0}, {16, 16}, 0.0,
            [](Heightfield& f, int, int, size_t index) { f.surfaceWeights[index] = {1.0f, 0.0f}; });
        Require(terrain->Commit(allGrass) == nullptr, "could not restore all-grass terrain");
        Vegetation unfiltered;
        Vegetation filtered;
        Require(unfiltered.AddSpecies("tree.tree", MakeSpecies(), &error), error);
        Require(filtered.AddSpecies("tree.tree", MakeSpecies(), &error), error);
        ScatterRecipe plain = recipe;
        plain.surface.enabled = false;
        Require(unfiltered.AddScatterRecipe(plain, &error), error);
        Require(filtered.AddScatterRecipe(recipe, &error), error);
        Require(unfiltered.RebuildScatter(scene, true, nullptr, &error), error);
        Require(filtered.RebuildScatter(scene, true, nullptr, &error), error);
        Require(!unfiltered.Placements().empty() &&
                SamePlacements(unfiltered.Placements(), filtered.Placements()),
                "grass filter changed deterministic output on an entirely grass terrain");

        // Entirely base/asphalt terrain must stay completely clear.
        Heightfield allAsphalt = MakeField({64.0, 64.0}, {16, 16}, 0.0,
            [](Heightfield& f, int, int, size_t index) { f.surfaceWeights[index] = {0.0f, 0.0f}; });
        Require(terrain->Commit(allAsphalt) == nullptr, "could not paint all-asphalt terrain");
        ScatterStats asphaltStats;
        Require(filtered.RebuildScatter(scene, true, &asphaltStats, &error), error);
        Require(filtered.Placements().empty() && asphaltStats.rejectedSurface == asphaltStats.candidates,
                "asphalt terrain was not rejected by a grass-only surface filter");

        // A missing allowed layer rejects every candidate safely.
        ScatterRecipe missing = recipe;
        missing.id = "missing_layer";
        missing.surface.allowedLayers = {"gravel"};
        missing.surface.excludedLayers.clear();
        Require(ValidateScatterRecipe(missing, &error), error);
        Vegetation missingVegetation;
        Require(missingVegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
        Require(missingVegetation.AddScatterRecipe(missing, &error), error);
        ScatterStats missingStats;
        Require(missingVegetation.RebuildScatter(scene, true, &missingStats, &error), error);
        Require(missingVegetation.Placements().empty() &&
                missingStats.rejectedSurfaceMissing == missingStats.candidates &&
                missingStats.rejectedSurface == missingStats.candidates,
                "explicitly filtered recipe did not reject a missing landscape layer");
        FinishScene(scene, physics);

        // A scene with no landscape at all also rejects cleanly.
        Scene empty;
        empty.physics = &physics;
        Vegetation noTerrain;
        Require(noTerrain.AddSpecies("tree.tree", MakeSpecies(), &error), error);
        ScatterRecipe noTerrainRecipe = recipe;
        noTerrainRecipe.id = "no_terrain";
        Require(noTerrain.AddScatterRecipe(noTerrainRecipe, &error), error);
        ScatterStats emptyStats;
        Require(noTerrain.RebuildScatter(empty, true, &emptyStats, &error), error);
        Require(noTerrain.Placements().empty(), "filtered recipe placed trees without landscape surface data");
        FinishScene(empty, physics);

        ScatterRecipe invalid = recipe;
        invalid.surface.allowedLayers = {"grass"};
        invalid.surface.excludedLayers = {"grass"};
        Require(!ValidateScatterRecipe(invalid, &error), "overlapping allowed/excluded layers were accepted");
        invalid = recipe;
        invalid.surface.minAllowedWeight = 1.5;
        Require(!ValidateScatterRecipe(invalid, &error), "out-of-range minimum allowed weight was accepted");
        invalid = recipe;
        invalid.surface.edgeClearance = -1.0;
        Require(!ValidateScatterRecipe(invalid, &error), "negative surface edge clearance was accepted");
        physics.Cleanup();
    } catch (const std::exception& error) {
        physics.Cleanup();
        std::cerr << "Surface scatter test failed: " << error.what() << '\n';
        std::exit(1);
    }
}

void CheckDensityModulationAndEdgeClearance() {
    PhysicsServer physics;
    physics.Initialize();
    FakeRenderer renderer;
    try {
        Scene scene;
        scene.physics = &physics;
        Heightfield field = MakeField({64.0, 64.0}, {64, 64}, 0.0,
            [](Heightfield& f, int x, int, size_t index) {
                const float grass = std::clamp(static_cast<float>(x) / 64.0f, 0.0f, 1.0f);
                f.surfaceWeights[index] = {grass, 0.0f};
            });
        AddTerrain(scene, renderer, field);

        Vegetation& vegetation = scene.vegetation;
        std::string error;
        Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
        ScatterRecipe uniform = BaseRecipe("gradient_uniform", "tree.tree", 1200.0, 16.0, 0.0);
        uniform.surface.enabled = true;
        uniform.surface.allowedLayers = {"grass"};
        uniform.surface.minAllowedWeight = 0.1;
        ScatterStats uniformStats;
        Require(vegetation.AddScatterRecipe(uniform, &error), error);
        Require(vegetation.RebuildScatter(scene, true, &uniformStats, &error), error);
        const auto uniformPlacements = vegetation.Placements();
        Require(!uniformPlacements.empty() && uniformStats.rejectedSurface > 0,
                "gradient surface did not reject low-weight candidates or place on grass");

        ScatterRecipe modulated = uniform;
        modulated.surface.densityFromWeight = 1.0;
        Require(vegetation.UpdateScatterRecipe(0, modulated, &error), error);
        ScatterStats modulatedStats;
        Require(vegetation.RebuildScatter(scene, true, &modulatedStats, &error), error);
        Require(vegetation.Placements().size() < uniformPlacements.size() &&
                modulatedStats.rejectedSurfaceDensity > 0,
                "density modulation from layer weight did not reduce placement density");
        std::set<std::string> uniformIds;
        for (const auto& placement : uniformPlacements) uniformIds.insert(placement.id);
        for (const auto& placement : vegetation.Placements()) {
            Require(uniformIds.find(placement.id) != uniformIds.end(),
                    "density modulation changed deterministic candidate identities");
        }

        // Hard boundary: grass on x < 32, base on x >= 32.
        Heightfield split = MakeField({64.0, 64.0}, {64, 64}, 0.0,
            [](Heightfield& f, int x, int, size_t index) {
                f.surfaceWeights[index] = {x < 32 ? 1.0f : 0.0f, 0.0f};
            });
        auto* terrain = scene.entities.front()->GetComponent<TerrainComponent>();
        Require(terrain->Commit(split) == nullptr, "could not commit split grass/asphalt terrain");
        ScatterRecipe edge = BaseRecipe("edge_clear", "tree.tree", 800.0, 16.0, 0.0);
        edge.surface.enabled = true;
        edge.surface.allowedLayers = {"grass"};
        edge.surface.minAllowedWeight = 0.5;
        edge.surface.edgeClearance = 3.0;
        Require(vegetation.UpdateScatterRecipe(0, edge, &error), error);
        ScatterStats edgeStats;
        Require(vegetation.RebuildScatter(scene, true, &edgeStats, &error), error);
        Require(!vegetation.Placements().empty() && edgeStats.rejectedSurfaceEdge > 0,
                "surface edge clearance rejected nothing or removed all grass placements");
        for (const auto& placement : vegetation.Placements()) {
            Require(placement.position.x <= 32.0 - 3.0 + 1e-4,
                    "surface edge clearance placed vegetation inside the material boundary margin");
        }
        FinishScene(scene, physics);
        physics.Cleanup();
    } catch (const std::exception& error) {
        physics.Cleanup();
        std::cerr << "Surface filter test failed: " << error.what() << '\n';
        std::exit(1);
    }
}

void CheckIncrementalPaintingUndoRedoAndStreaming() {
    PhysicsServer physics;
    physics.Initialize();
    FakeRenderer renderer;
    try {
        Scene scene;
        scene.physics = &physics;
        Heightfield original = MakeField({64.0, 64.0}, {16, 16}, 0.0,
            [](Heightfield& f, int, int, size_t index) { f.surfaceWeights[index] = {1.0f, 0.0f}; });
        TerrainComponent* terrain = AddTerrain(scene, renderer, original);
        Vegetation& vegetation = scene.vegetation;
        std::string error;
        Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
        Placement manual{"manual_surface", "tree.tree", 0, {12.0, 12.0, 0.0}, 0.0f, 1.0f,
                         {1.0f, 1.0f, 1.0f, 1.0f}, ""};
        Require(vegetation.AddPlacement(manual, &error), error);
        ScatterRecipe recipe = BaseRecipe("paint_grass", "tree.tree", 900.0, 16.0, 0.0);
        recipe.surface.enabled = true;
        recipe.surface.allowedLayers = {"grass"};
        recipe.surface.minAllowedWeight = 0.5;
        Require(vegetation.AddScatterRecipe(recipe, &error), error);
        ScatterStats initial;
        Require(vegetation.RebuildScatter(scene, true, &initial, &error), error);
        Require(initial.cellsRebuilt == 16 && vegetation.Placements().size() > 1,
                "initial surface scatter build did not cover all cells");
        const auto originalPlacements = vegetation.Placements();
        const uint64_t revisionBefore = scene.SurfaceRevision();

        // Paint asphalt over a small region in the middle of the tile.
        Heightfield painted = terrain->Data();
        Require(ApplyTerrainPaint(painted, {24.0, 24.0}, 6.0f, 4.0f, TerrainPaint::Base),
                "asphalt paint did not change terrain weights");
        const uint64_t revisionAfterPaint = terrain->SurfaceRevision() + 1;
        Require(terrain->Commit(painted) == nullptr, "painted terrain commit failed");
        Require(scene.SurfaceRevision() != revisionBefore && terrain->SurfaceRevision() == revisionAfterPaint,
                "terrain surface revision did not change after painting");
        ScatterStats paintedStats;
        Require(vegetation.RebuildScatter(scene, false, &paintedStats, &error), error);
        Require(paintedStats.cellsRebuilt > 0 && paintedStats.cellsRebuilt < initial.cellsRebuilt,
                "paint commit rebuilt the whole forest instead of affected dirty cells");
        Require(vegetation.FindPlacement("manual_surface") != nullptr,
                "live terrain paint removed a manual placement");
        Require(vegetation.Placements().size() < originalPlacements.size(),
                "painting asphalt over grass did not remove generated vegetation");
        for (const auto& placement : vegetation.Placements()) {
            if (!placement.owner.empty()) {
                Require(glm::length(glm::dvec2(placement.position.x, placement.position.y) -
                                    glm::dvec2(24.0, 24.0)) > 1.0,
                        "generated vegetation survived inside the painted asphalt area");
            }
        }
        const auto paintedPlacements = vegetation.Placements();

        // Undo: restore the saved heights/weights and rebuild only dirty cells.
        Require(terrain->Commit(original) == nullptr, "undo terrain commit failed");
        ScatterStats undoStats;
        Require(vegetation.RebuildScatter(scene, false, &undoStats, &error), error);
        Require(undoStats.cellsRebuilt > 0 && undoStats.cellsRebuilt < initial.cellsRebuilt &&
                SamePlacements(originalPlacements, vegetation.Placements()),
                "undoing terrain paint did not deterministically restore vegetation");

        // Redo: the same painted edit reproduces the same placements and dirty cells.
        Require(terrain->Commit(painted) == nullptr, "redo terrain commit failed");
        ScatterStats redoStats;
        Require(vegetation.RebuildScatter(scene, false, &redoStats, &error), error);
        Require(redoStats.cellsRebuilt == paintedStats.cellsRebuilt &&
                SamePlacements(paintedPlacements, vegetation.Placements()),
                "redoing terrain paint was not deterministic");

        // Async streaming with a surface filter invalidates stale results after terrain changes.
        vegetation.settings.streaming.enabled = true;
        vegetation.settings.streaming.async = true;
        vegetation.settings.streaming.loadRadius = 200.0;
        vegetation.settings.streaming.unloadRadius = 220.0;
        vegetation.settings.streaming.maxResidentCells = 64;
        vegetation.settings.streaming.maxResidentInstances = 10000;
        // Start on all-grass terrain.
        Require(terrain->Commit(original) == nullptr, "could not restore grass terrain for streaming");
        StreamingStats first;
        Require(vegetation.UpdateStreaming(scene, {32.0, 32.0, 0.0}, &first, &error), error);
        // Paint the whole tile to asphalt while the async worker is pending; the stale job must be dropped.
        Heightfield asphaltField = terrain->Data();
        for (auto& weight : asphaltField.surfaceWeights) weight = glm::vec2(0.0f);
        Require(terrain->Commit(asphaltField) == nullptr, "could not paint all asphalt during streaming");
        StreamingStats settled;
        bool published = false;
        for (int phase = 0; phase < 3 && !published; ++phase) {
            for (int spin = 0; spin < 200000 && vegetation.StreamingPending(); ++spin) {
                Require(vegetation.UpdateStreaming(scene, {32.0, 32.0, 0.0}, &first, &error), error);
                std::this_thread::yield();
            }
            Require(!vegetation.StreamingPending(), "stale async surface job did not finish");
            Require(vegetation.UpdateStreaming(scene, {32.0, 32.0, 0.0}, &settled, &error), error);
            published = !vegetation.StreamingPending() && settled.updateSerial > 0;
        }
        Require(published, "async streaming never published a post-edit surface result");
        Require(vegetation.Placements().size() == 1 &&
                vegetation.Placements().front().id == "manual_surface" &&
                vegetation.FindPlacement("manual_surface") != nullptr,
                "stale async streaming results survived a terrain material change");
        FinishScene(scene, physics);
        physics.Cleanup();
    } catch (const std::exception& error) {
        physics.Cleanup();
        std::cerr << "Surface paint/streaming test failed: " << error.what() << '\n';
        std::exit(1);
    }
}

void CheckTerrainMoveInvalidation() {
    PhysicsServer physics;
    physics.Initialize();
    FakeRenderer renderer;
    try {
        Scene scene;
        scene.physics = &physics;
        Heightfield field = MakeField({64.0, 64.0}, {16, 16}, 0.0,
            [](Heightfield& f, int, int, size_t index) { f.surfaceWeights[index] = {1.0f, 0.0f}; });
        TerrainComponent* terrain = AddTerrain(scene, renderer, field);
        scene.RefreshCaches();

        std::string error;
        Require(scene.vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
        ScatterRecipe recipe = BaseRecipe("moved_tile", "tree.tree", 900.0, 16.0, 0.0);
        recipe.surface.enabled = true;
        recipe.surface.allowedLayers = {"grass"};
        recipe.surface.excludedLayers = {"base"};
        recipe.surface.minAllowedWeight = 0.5;
        Require(scene.vegetation.AddScatterRecipe(recipe, &error), error);
        ScatterStats initial;
        Require(scene.vegetation.RebuildScatter(scene, true, &initial, &error), error);
        Require(!scene.vegetation.Placements().empty(),
                "initial terrain did not produce placements for the move test");
        const uint64_t revisionBefore = scene.SurfaceRevision();

        terrain->owner->origin.x += 32.0;
        Require(terrain->Commit(terrain->Data()) == nullptr, "moving terrain commit failed");
        Require(scene.SurfaceRevision() != revisionBefore,
                "moving a terrain tile did not advance the scene surface revision");
        SurfaceQuery oldQuery;
        oldQuery.position = {8.0, 8.0, 0.0};
        SurfaceSample oldSample;
        Require(!scene.SampleSurface(oldQuery, oldSample),
                "surface sampling still reported the old terrain footprint after moving the tile");
        SurfaceQuery newQuery;
        newQuery.position = {40.0, 8.0, 0.0};
        SurfaceSample newSample;
        Require(scene.SampleSurface(newQuery, newSample) && newSample.valid,
                "surface sampling did not report the moved terrain footprint");

        ScatterStats moved;
        Require(scene.vegetation.RebuildScatter(scene, false, &moved, &error), error);
        Require(moved.cellsRebuilt > 0,
                "moving a terrain tile did not dirty scatter cells for incremental rebuild");
        Require(!scene.vegetation.Placements().empty(),
                "moving a terrain tile removed all vegetation instead of regenerating at the new location");
        for (const auto& placement : scene.vegetation.Placements()) {
            Require(placement.position.x >= 32.0 - 1e-4,
                    "moving a terrain tile left generated vegetation at the old world location");
        }
        FinishScene(scene, physics);
        physics.Cleanup();
    } catch (const std::exception& error) {
        physics.Cleanup();
        std::cerr << "Terrain move invalidation test failed: " << error.what() << '\n';
        std::exit(1);
    }
}

} // namespace

int main() {
    try {
        CheckSurfaceSamplingAndTransform();
        CheckGrassOnlyAsphaltRejection();
        CheckDensityModulationAndEdgeClearance();
        CheckIncrementalPaintingUndoRedoAndStreaming();
        CheckTerrainMoveInvalidation();
        std::cout << "Grove surface sampling, material filters, edge clearance, paint invalidation, terrain move and streaming passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Grove surface scatter test failed: " << error.what() << '\n';
        return 1;
    }
}

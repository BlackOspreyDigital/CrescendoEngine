#include <crescendo/GroveVegetation.hpp>
#include <crescendo/IRenderer.hpp>
#include <crescendo/PhysicsServer.hpp>
#include <crescendo/Scene.hpp>
#include <crescendo/components/RoadSplineComponent.hpp>
#include <crescendo/components/TerrainComponent.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <chrono>

namespace {

using namespace Crescendo;
using namespace Crescendo::Grove;

constexpr double Epsilon = 1e-9;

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
                    const std::vector<uint32_t>&) override {
        return 0;
    }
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
    species.id = "test_tree";
    species.sources.push_back({"assets/tree.gltf", 0, 0});
    for (uint32_t v = 0; v < 2; ++v) {
        PreparedVariant variant;
        variant.placements.push_back({0, -1, glm::dmat4(1.0)});
        for (uint32_t l = 0; l < 3; ++l) {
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
        a.tint == b.tint && a.owner == b.owner;
}

bool SamePlacements(const std::vector<Placement>& a, const std::vector<Placement>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!SamePlacement(a[i], b[i])) return false;
    }
    return true;
}

TerrainComponent* AddTerrain(Scene& scene, FakeRenderer& renderer, glm::dvec3 origin,
                             glm::dvec2 size, glm::ivec2 cells, double baseHeight, double slopeX) {
    Heightfield field;
    field.size = size;
    field.cells = cells;
    field.heights.resize(static_cast<std::size_t>((cells.x + 1) * (cells.y + 1)));
    for (int y = 0; y <= cells.y; ++y) {
        for (int x = 0; x <= cells.x; ++x) {
            const double localX = size.x * (static_cast<double>(x) / cells.x);
            field.heights[static_cast<std::size_t>(y * (cells.x + 1) + x)] =
                static_cast<float>(baseHeight + slopeX * localX);
        }
    }
    CBaseEntity* entity = scene.CreateEntity();
    entity->origin = origin;
    TerrainComponent* terrain = entity->AddComponent<TerrainComponent>(renderer, scene);
    const char* error = terrain->Commit(std::move(field));
    Require(error == nullptr, std::string("terrain commit failed: ") + (error ? error : ""));
    return terrain;
}

void FinishScene(Scene& scene, PhysicsServer& physics) {
    scene.Clear();
    physics.ClearEntityBodies();
}

ScatterRecipe BaseRecipe(const std::string& id, const std::string& species, uint64_t seed,
                         double density, double cellSize, double minSpacing) {
    ScatterRecipe recipe;
    recipe.id = id;
    recipe.species = species;
    recipe.seed = seed;
    recipe.densityPerHectare = density;
    recipe.cellSize = cellSize;
    recipe.minSpacing = minSpacing;
    recipe.maxSlopeDegrees = 30.0;
    recipe.roadShoulder = 0.0;
    recipe.roadSafetySetback = 0.0;
    recipe.treeRadius = 0.5;
    recipe.scaleMin = 0.8;
    recipe.scaleMax = 1.2;
    return recipe;
}

double DistanceToSegment(glm::dvec2 point, glm::dvec2 a, glm::dvec2 b) {
    const glm::dvec2 ab = b - a;
    const double lengthSq = glm::dot(ab, ab);
    if (lengthSq <= 1e-18) return glm::length(point - a);
    const double t = std::clamp(glm::dot(point - a, ab) / lengthSq, 0.0, 1.0);
    return glm::length(point - (a + ab * t));
}

bool PointInPolygon(glm::dvec2 point, const std::vector<glm::dvec2>& points) {
    bool inside = false;
    for (std::size_t i = 0, j = points.size() - 1; i < points.size(); j = i++) {
        const auto& a = points[i];
        const auto& b = points[j];
        if (((a.y > point.y) != (b.y > point.y)) &&
            point.x < (b.x - a.x) * (point.y - a.y) / (b.y - a.y) + a.x) {
            inside = !inside;
        }
    }
    return inside;
}

void CheckDeterministicOrder(PhysicsServer& physics, FakeRenderer& renderer) {
    Scene scene;
    scene.physics = &physics;
    AddTerrain(scene, renderer, {0.0, 0.0, 0.0}, {64.0, 64.0}, {8, 8}, 2.0, 0.0);

    Vegetation first;
    Vegetation second;
    std::string error;
    Require(first.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    Require(second.AddSpecies("tree.tree", MakeSpecies(), &error), error);

    const ScatterRecipe alpha = BaseRecipe("alpha", "tree.tree", 101, 500.0, 32.0, 0.0);
    const ScatterRecipe beta = BaseRecipe("beta", "tree.tree", 202, 500.0, 32.0, 0.0);
    const Placement manual{"manual", "tree.tree", 0, {5.0, 7.0, 2.0}, 15.0f, 1.1f,
                           {1.0f, 1.0f, 1.0f, 1.0f}, ""};

    Require(first.AddPlacement(manual, &error), error);
    Require(first.AddScatterRecipe(alpha, &error), error);
    Require(first.AddScatterRecipe(beta, &error), error);
    Require(second.AddScatterRecipe(beta, &error), error);
    Require(second.AddScatterRecipe(alpha, &error), error);
    Require(second.AddPlacement(manual, &error), error);

    ScatterStats firstStats;
    Require(first.RebuildScatter(scene, true, &firstStats, &error), error);
    Require(second.RebuildScatter(scene, true, nullptr, &error), error);
    Require(firstStats.cellsConsidered == 8 && firstStats.cellsRebuilt == 8,
            "determinism scene did not build both recipes' four cells");
    Require(firstStats.candidates > 0 && firstStats.placed == firstStats.candidates,
            "flat terrain without exclusions rejected scatter candidates");
    Require(firstStats.placed == first.Placements().size() - 1,
            "placed count did not match generated placements plus one manual placement");
    Require(first.Placements().front().id == "manual" &&
            second.Placements().front().id == "manual",
            "manual placement was not kept before generated placements");

    const Placement* firstManual = first.FindPlacement("manual");
    Require(firstManual && SamePlacement(*firstManual, manual), "manual placement changed during scatter");
    for (const auto& placement : first.Placements()) {
        Require(std::abs(placement.position.z - 2.0) < Epsilon,
                "scatter placement was not sampled from the terrain height");
        if (placement.id == "manual") continue;
        Require(placement.owner == "alpha" || placement.owner == "beta",
                "generated placement lost its recipe owner");
    }

    const auto indexById = [](const Vegetation& vegetation) {
        std::map<std::string, Placement> indexed;
        for (const auto& placement : vegetation.Placements()) indexed.emplace(placement.id, placement);
        return indexed;
    };
    const auto firstById = indexById(first);
    const auto secondById = indexById(second);
    Require(firstById.size() == secondById.size(), "recipe declaration order changed placement count");
    for (const auto& [id, placement] : firstById) {
        const auto found = secondById.find(id);
        Require(found != secondById.end() && SamePlacement(placement, found->second),
                "recipe declaration order changed generated candidate '" + id + "'");
    }

    const std::vector<Placement> before = first.Placements();
    Require(first.RebuildScatter(scene, true, &firstStats, &error), error);
    Require(SamePlacements(before, first.Placements()), "rebuilding from scratch changed scatter candidates");
    FinishScene(scene, physics);
}

void CheckSlopeAndHeightRejection(PhysicsServer& physics, FakeRenderer& renderer) {
    Scene scene;
    scene.physics = &physics;
    TerrainComponent* terrain =
        AddTerrain(scene, renderer, {0.0, 0.0, 0.0}, {64.0, 64.0}, {8, 8}, 0.0, 0.5);

    Vegetation vegetation;
    std::string error;
    Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    ScatterRecipe recipe = BaseRecipe("slope", "tree.tree", 303, 400.0, 32.0, 0.0);
    recipe.maxSlopeDegrees = 15.0;
    Require(vegetation.AddScatterRecipe(recipe, &error), error);

    ScatterStats rejectedSlope;
    Require(vegetation.RebuildScatter(scene, true, &rejectedSlope, &error), error);
    Require(rejectedSlope.candidates > 0 && rejectedSlope.rejectedSlope == rejectedSlope.candidates &&
            rejectedSlope.placed == 0 && rejectedSlope.rejectedTerrain == 0,
            "steep terrain candidates were not rejected by max slope");
    Require(vegetation.Placements().empty(), "steep slope rejection still produced placements");

    ScatterRecipe relaxed = recipe;
    relaxed.maxSlopeDegrees = 35.0;
    Require(vegetation.UpdateScatterRecipe(0, relaxed, &error), error);
    ScatterStats accepted;
    Require(vegetation.RebuildScatter(scene, true, &accepted, &error), error);
    Require(accepted.candidates == rejectedSlope.candidates && accepted.placed == accepted.candidates &&
            accepted.rejectedSlope == 0,
            "gentle slope did not accept all valid candidates");
    Require(!vegetation.Placements().empty(), "gentle slope produced no placements");
    for (const auto& placement : vegetation.Placements()) {
        const auto height = terrain->HeightAt({placement.position.x, placement.position.y});
        Require(height.has_value() && std::abs(*height - 0.5 * placement.position.x) < 1e-6,
                "ramp terrain height was not sampled correctly");
        Require(std::abs(placement.position.z - *height) < 1e-6,
                "placement Z did not follow terrain height");
    }

    ScatterRecipe heightLimited = relaxed;
    heightLimited.minHeight = 40.0;
    heightLimited.maxHeight = 50.0;
    Require(vegetation.UpdateScatterRecipe(0, heightLimited, &error), error);
    ScatterStats rejectedHeight;
    Require(vegetation.RebuildScatter(scene, true, &rejectedHeight, &error), error);
    Require(rejectedHeight.candidates > 0 && rejectedHeight.rejectedHeight == rejectedHeight.candidates &&
            rejectedHeight.placed == 0,
            "height range rejection did not discard terrain candidates");
    FinishScene(scene, physics);
}

void CheckRoadExclusion(PhysicsServer& physics, FakeRenderer& renderer) {
    Scene scene;
    scene.physics = &physics;
    AddTerrain(scene, renderer, {0.0, 0.0, 0.0}, {64.0, 64.0}, {8, 8}, 0.0, 0.0);

    CBaseEntity* roadEntity = scene.CreateEntity();
    RoadSplineComponent* road = roadEntity->AddComponent<RoadSplineComponent>(renderer, scene);
    RoadSplineSettings roadSettings;
    roadSettings.points = {{glm::dvec3(-10.0, 32.0, 0.0)}, {glm::dvec3(74.0, 32.0, 0.0)}};
    roadSettings.width = 4.0f;
    roadSettings.metersPerTile = 4.0f;
    roadSettings.turnBarriers = true;
    roadSettings.turnBarrierOffset = 15.0f;
    const char* roadError = road->Commit(roadSettings);
    Require(roadError == nullptr, std::string("road commit failed: ") + (roadError ? roadError : ""));
    Require(road->Samples().size() >= 2, "committed road has no samples");

    Vegetation vegetation;
    std::string error;
    Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    ScatterRecipe recipe = BaseRecipe("road", "tree.tree", 404, 2000.0, 16.0, 0.0);
    recipe.includeRoadBarriers = true;
    Require(vegetation.AddScatterRecipe(recipe, &error), error);

    const glm::dvec2 roadA(-10.0, 32.0);
    const glm::dvec2 roadB(74.0, 32.0);
    const double baseMargin = 2.0 + recipe.roadShoulder + recipe.roadSafetySetback + recipe.treeRadius;
    const double barrierMargin = baseMargin + 15.0;

    ScatterStats withBarriers;
    Require(vegetation.RebuildScatter(scene, true, &withBarriers, &error), error);
    Require(withBarriers.rejectedRoad > 0 && withBarriers.placed > 0,
            "road exclusion did not reject candidates or left no candidates outside the road");
    for (const auto& placement : vegetation.Placements()) {
        Require(placement.owner == "road", "road terrain generated a placement with the wrong owner");
        const double distance = DistanceToSegment(
            {placement.position.x, placement.position.y}, roadA, roadB);
        Require(distance > barrierMargin - Epsilon,
                "placement was generated inside the road barrier clearance");
    }

    ScatterRecipe withoutBarriers = recipe;
    withoutBarriers.includeRoadBarriers = false;
    Require(vegetation.UpdateScatterRecipe(0, withoutBarriers, &error), error);
    ScatterStats noBarriers;
    Require(vegetation.RebuildScatter(scene, true, &noBarriers, &error), error);
    Require(noBarriers.placed > withBarriers.placed && noBarriers.rejectedRoad < withBarriers.rejectedRoad,
            "disabling road barriers did not allow candidates in the barrier band");
    bool foundBarrierBandPlacement = false;
    for (const auto& placement : vegetation.Placements()) {
        const double distance = DistanceToSegment(
            {placement.position.x, placement.position.y}, roadA, roadB);
        Require(distance > baseMargin - Epsilon, "placement was generated inside the paved road corridor");
        if (distance > baseMargin + Epsilon && distance <= barrierMargin + Epsilon) {
            foundBarrierBandPlacement = true;
        }
    }
    Require(foundBarrierBandPlacement,
            "disabling barrier exclusion produced no placement between road and barrier clearance");
    FinishScene(scene, physics);
}

void CheckRoadEdgeBandsAndClustering(PhysicsServer& physics, FakeRenderer& renderer) {
    Scene scene;
    scene.physics = &physics;
    AddTerrain(scene, renderer, {0.0, 0.0, 0.0}, {128.0, 64.0}, {16, 8}, 0.0, 0.0);
    CBaseEntity* roadEntity = scene.CreateEntity();
    RoadSplineComponent* road = roadEntity->AddComponent<RoadSplineComponent>(renderer, scene);
    RoadSplineSettings roadSettings;
    roadSettings.points = {{glm::dvec3(-10.0, 32.0, 0.0)}, {glm::dvec3(138.0, 32.0, 0.0)}};
    roadSettings.width = 4.0f;
    roadSettings.metersPerTile = 4.0f;
    Require(road->Commit(roadSettings) == nullptr, "road-edge band road commit failed");

    Vegetation vegetation;
    std::string error;
    Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    ScatterRecipe recipe = BaseRecipe("edge_band", "tree.tree", 515, 800.0, 16.0, 0.0);
    recipe.roadShoulder = 0.0;
    recipe.roadSafetySetback = 0.0;
    recipe.treeRadius = 0.0;
    recipe.includeRoadBarriers = false;
    recipe.minRoadEdgeDistance = 5.0;
    recipe.maxRoadEdgeDistance = 10.0;
    Require(vegetation.AddScatterRecipe(recipe, &error), error);
    ScatterStats bandStats;
    Require(vegetation.RebuildScatter(scene, true, &bandStats, &error), error);
    Require(!vegetation.Placements().empty() && bandStats.rejectedRoad > 0,
            "road-edge band produced no placements or rejected nothing");
    for (const auto& placement : vegetation.Placements()) {
        const double centerDistance = std::abs(placement.position.y - 32.0);
        Require(centerDistance >= 2.0 + 5.0 - 1e-6 && centerDistance <= 2.0 + 10.0 + 1e-6,
                "road-edge band placement was outside [5, 10] meters from the paved edge");
    }
    ScatterRecipe invalid = recipe;
    invalid.minRoadEdgeDistance = 12.0;
    invalid.maxRoadEdgeDistance = 8.0;
    Require(!ValidateScatterRecipe(invalid, &error), "inverted road-edge distance band was accepted");
    invalid = recipe;
    invalid.densityVariation = 1.5;
    Require(!ValidateScatterRecipe(invalid, &error), "out-of-range density variation was accepted");
    FinishScene(scene, physics);

    Scene clusterScene;
    clusterScene.physics = &physics;
    AddTerrain(clusterScene, renderer, {0.0, 0.0, 0.0}, {256.0, 256.0}, {8, 8}, 0.0, 0.0);
    Vegetation uniform;
    Vegetation clustered;
    Require(uniform.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    Require(clustered.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    ScatterRecipe uniformRecipe = BaseRecipe("uniform", "tree.tree", 616, 200.0, 32.0, 0.0);
    ScatterRecipe clusteredRecipe = uniformRecipe;
    clusteredRecipe.id = "clustered";
    clusteredRecipe.densityVariation = 0.8;
    clusteredRecipe.clusterScale = 48.0;
    Require(uniform.AddScatterRecipe(uniformRecipe, &error), error);
    Require(clustered.AddScatterRecipe(clusteredRecipe, &error), error);
    Require(uniform.RebuildScatter(clusterScene, true, nullptr, &error), error);
    Require(clustered.RebuildScatter(clusterScene, true, nullptr, &error), error);
    Require(!uniform.Placements().empty() && !clustered.Placements().empty(),
            "density clustering produced an empty forest");
    Require(!SamePlacements(uniform.Placements(), clustered.Placements()),
            "density variation did not change deterministic scatter output");
    const auto clusteredBefore = clustered.Placements();
    Require(clustered.RebuildScatter(clusterScene, true, nullptr, &error), error);
    Require(SamePlacements(clusteredBefore, clustered.Placements()),
            "clustered scatter was not deterministic across rebuilds");

    const auto uniformBefore = uniform.Placements();
    uniform.settings.enabled = false;
    Require(uniform.RebuildScatter(clusterScene, true, nullptr, &error), error);
    Require(uniform.Placements().empty(), "disabled Grove rebuild kept generated scatter placements");
    uniform.settings.enabled = true;
    Require(uniform.RebuildScatter(clusterScene, true, nullptr, &error), error);
    Require(SamePlacements(uniformBefore, uniform.Placements()),
            "re-enabling Grove scatter did not restore deterministic placements");
    FinishScene(clusterScene, physics);
}

void CheckExclusionShapes(PhysicsServer& physics, FakeRenderer& renderer) {
    Scene scene;
    scene.physics = &physics;
    AddTerrain(scene, renderer, {0.0, 0.0, 0.0}, {64.0, 64.0}, {8, 8}, 3.0, 0.0);

    Vegetation vegetation;
    std::string error;
    Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    ScatterRecipe recipe = BaseRecipe("shapes", "tree.tree", 505, 2000.0, 16.0, 0.0);

    ScatterExclusion circle;
    circle.shape = ScatterExclusion::Shape::Circle;
    circle.center = {16.0, 16.0};
    circle.radius = 6.0;
    circle.margin = 2.0;
    recipe.exclusions.push_back(circle);

    ScatterExclusion polygon;
    polygon.shape = ScatterExclusion::Shape::Polygon;
    polygon.points = {{40.0, 10.0}, {56.0, 10.0}, {56.0, 30.0}, {40.0, 30.0}};
    polygon.margin = 1.0;
    recipe.exclusions.push_back(polygon);

    Require(vegetation.AddScatterRecipe(recipe, &error), error);
    ScatterStats stats;
    Require(vegetation.RebuildScatter(scene, true, &stats, &error), error);
    Require(stats.rejectedExclusion > 0 && stats.placed > 0,
            "circle/polygon exclusions did not reject candidates while keeping outside placements");
    for (const auto& placement : vegetation.Placements()) {
        const glm::dvec2 xy(placement.position.x, placement.position.y);
        Require(std::abs(placement.position.z - 3.0) < Epsilon,
                "exclusion scene placement height is wrong");
        Require(glm::length(xy - circle.center) > circle.radius + circle.margin - Epsilon,
                "placement was generated inside the circle exclusion");
        Require(!PointInPolygon(xy, polygon.points),
                "placement was generated inside the polygon exclusion");
        double edgeDistance = 1e30;
        for (std::size_t i = 0; i < polygon.points.size(); ++i) {
            edgeDistance = std::min(edgeDistance, DistanceToSegment(
                xy, polygon.points[i], polygon.points[(i + 1) % polygon.points.size()]));
        }
        Require(edgeDistance > polygon.margin - Epsilon,
                "placement was generated inside the polygon exclusion margin");
    }
    FinishScene(scene, physics);
}

void CheckSeamSpacingManualAndToggle(PhysicsServer& physics, FakeRenderer& renderer) {
    Scene scene;
    scene.physics = &physics;
    AddTerrain(scene, renderer, {0.0, 0.0, 0.0}, {64.0, 64.0}, {8, 8}, 2.0, 0.0);

    Vegetation vegetation;
    std::string error;
    Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    const Placement manual{"manual_tree", "tree.tree", 0, {7.3, 9.2, 2.0}, 25.0f, 1.35f,
                           {0.9f, 1.0f, 0.95f, 1.0f}, ""};
    Require(vegetation.AddPlacement(manual, &error), error);
    ScatterRecipe recipe = BaseRecipe("seam", "tree.tree", 606, 1200.0, 16.0, 5.0);
    Require(vegetation.AddScatterRecipe(recipe, &error), error);

    ScatterStats stats;
    Require(vegetation.RebuildScatter(scene, true, &stats, &error), error);
    Require(stats.placed > 0 && stats.rejectedSpacing > 0,
            "min spacing did not reject any crowded candidates");
    const Placement* preserved = vegetation.FindPlacement("manual_tree");
    Require(preserved && SamePlacement(*preserved, manual),
            "manual placement was moved or removed by scatter rebuild");

    std::set<std::pair<int, int>> generatedCells;
    for (const auto& placement : vegetation.Placements()) {
        if (placement.id == manual.id) continue;
        Require(placement.owner == recipe.id, "generated placement has the wrong owner");
        generatedCells.emplace(
            static_cast<int>(std::floor(placement.position.x / recipe.cellSize)),
            static_cast<int>(std::floor(placement.position.y / recipe.cellSize)));
    }
    Require(generatedCells.size() >= 2, "seam spacing test did not span multiple scatter cells");

    const auto& placements = vegetation.Placements();
    for (std::size_t i = 0; i < placements.size(); ++i) {
        for (std::size_t j = i + 1; j < placements.size(); ++j) {
            const glm::dvec2 delta(placements[j].position.x - placements[i].position.x,
                                   placements[j].position.y - placements[i].position.y);
            Require(glm::length(delta) >= recipe.minSpacing - Epsilon,
                    "neighbor candidates violated min spacing across cell seams or a manual placement");
        }
    }

    const std::vector<Placement> beforeToggle = vegetation.Placements();
    ScatterRecipe disabled = recipe;
    disabled.enabled = false;
    Require(vegetation.UpdateScatterRecipe(0, disabled, &error), error);
    ScatterStats disabledStats;
    Require(vegetation.RebuildScatter(scene, false, &disabledStats, &error), error);
    Require(disabledStats.skippedDisabled == 1, "disabled recipe was not reported as skipped");
    Require(vegetation.Placements().size() == 1 && SamePlacement(vegetation.Placements().front(), manual),
            "disabling a recipe did not remove only its generated placements");
    Require(!vegetation.HasDirtyScatter(), "disabled recipe left scatter marked dirty");

    Require(vegetation.UpdateScatterRecipe(0, recipe, &error), error);
    ScatterStats reenabledStats;
    Require(vegetation.RebuildScatter(scene, false, &reenabledStats, &error), error);
    Require(reenabledStats.skippedDisabled == 0 &&
            SamePlacements(beforeToggle, vegetation.Placements()),
            "re-enabling a recipe did not deterministically restore its placements");

    Require(vegetation.RemoveScatterRecipe(0, &error), error);
    ScatterStats removedStats;
    Require(vegetation.RebuildScatter(scene, false, &removedStats, &error), error);
    Require(vegetation.ScatterRecipes().empty(), "recipe removal did not erase the recipe");
    Require(vegetation.Placements().size() == 1 && SamePlacement(vegetation.Placements().front(), manual),
            "removing a recipe disturbed manual placements or left generated placements");
    Require(!vegetation.HasDirtyScatter(), "removed recipe left scatter marked dirty");
    FinishScene(scene, physics);
}

void CheckIncrementalDirtyRebuild(PhysicsServer& physics, FakeRenderer& renderer) {
    Scene scene;
    scene.physics = &physics;
    AddTerrain(scene, renderer, {0.0, 0.0, 0.0}, {64.0, 64.0}, {8, 8}, 1.5, 0.0);

    Vegetation vegetation;
    std::string error;
    Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    ScatterRecipe recipe = BaseRecipe("dirty", "tree.tree", 707, 800.0, 16.0, 0.0);
    Require(vegetation.AddScatterRecipe(recipe, &error), error);

    ScatterStats initial;
    Require(vegetation.RebuildScatter(scene, true, &initial, &error), error);
    Require(initial.cellsConsidered == 16 && initial.cellsRebuilt == 16,
            "initial scatter build did not rebuild all terrain cells");
    Require(vegetation.Placements().size() > 0, "incremental test generated no placements");
    const std::vector<Placement> before = vegetation.Placements();

    vegetation.MarkScatterDirtyPoint({24.0, 24.0}, 0.01);
    Require(vegetation.HasDirtyScatter(), "dirty point did not mark scatter dirty");
    ScatterStats pointStats;
    Require(vegetation.RebuildScatter(scene, false, &pointStats, &error), error);
    Require(pointStats.cellsConsidered == 16 && pointStats.cellsRebuilt == 1,
            "point dirty rebuild touched cells outside the marked cell");
    Require(!vegetation.HasDirtyScatter(), "scatter stayed dirty after incremental rebuild");
    Require(SamePlacements(before, vegetation.Placements()),
            "incremental rebuild of an unchanged cell altered placements");

    vegetation.MarkScatterDirtyBounds({0.0, 0.0}, {16.0, 16.0});
    Require(vegetation.HasDirtyScatter(), "dirty bounds did not mark scatter dirty");
    ScatterStats boundsStats;
    Require(vegetation.RebuildScatter(scene, false, &boundsStats, &error), error);
    Require(boundsStats.cellsConsidered == 16 && boundsStats.cellsRebuilt == 4,
            "bounds dirty rebuild did not limit itself to the overlapping cells");
    Require(SamePlacements(before, vegetation.Placements()),
            "bounds rebuild changed deterministic placements");
    FinishScene(scene, physics);
}

void CheckRapidEditStress(PhysicsServer& physics, FakeRenderer& renderer) {
    Scene scene;
    scene.physics = &physics;
    TerrainComponent* terrain = AddTerrain(scene, renderer, {0.0, 0.0, 0.0}, {128.0, 128.0}, {16, 16}, 1.0, 0.0);
    CBaseEntity* roadEntity = scene.CreateEntity();
    RoadSplineComponent* road = roadEntity->AddComponent<RoadSplineComponent>(renderer, scene);
    RoadSplineSettings roadSettings;
    roadSettings.points = {{glm::dvec3(-12.0, 48.0, 0.0)}, {glm::dvec3(140.0, 48.0, 0.0)}};
    roadSettings.width = 4.0f;
    roadSettings.metersPerTile = 4.0f;
    Require(road->Commit(roadSettings) == nullptr, "rapid stress road commit failed");

    Vegetation& vegetation = scene.vegetation;
    std::string error;
    Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    ScatterRecipe recipe = BaseRecipe("rapid", "tree.tree", 909, 500.0, 16.0, 0.0);
    Require(vegetation.AddScatterRecipe(recipe, &error), error);
    Require(vegetation.RebuildScatter(scene, true, nullptr, &error), error);
    const double roadMargin = 2.0 + recipe.roadShoulder + recipe.roadSafetySetback + recipe.treeRadius;
    for (int edit = 0; edit < 8; ++edit) {
        Heightfield next = terrain->Data();
        for (std::size_t i = 0; i < next.heights.size(); ++i) {
            next.heights[i] = 1.0f + 0.25f * std::sin(static_cast<float>(i * 0.17 + edit));
        }
        Require(terrain->Commit(std::move(next)) == nullptr, "rapid terrain edit failed");
        ScatterStats terrainStats;
        Require(vegetation.RebuildScatter(scene, false, &terrainStats, &error), error);
        Require(!vegetation.HasDirtyScatter() && terrainStats.cellsRebuilt > 0,
                "rapid terrain edit did not rebuild its dirty cells");

        roadSettings.points[0].position.y = 48.0 + edit * 3.0;
        roadSettings.points[1].position.y = 48.0 + edit * 3.0;
        Require(road->Commit(roadSettings) == nullptr, "rapid road edit failed");
        ScatterStats roadStats;
        Require(vegetation.RebuildScatter(scene, false, &roadStats, &error), error);
        Require(!vegetation.HasDirtyScatter() && roadStats.cellsRebuilt > 0,
                "rapid road edit did not rebuild its dirty cells");
        const glm::dvec2 currentRoadA(roadSettings.points[0].position.x, roadSettings.points[0].position.y);
        const glm::dvec2 roadB(roadSettings.points[1].position.x, roadSettings.points[1].position.y);
        for (const auto& placement : vegetation.Placements()) {
            Require(DistanceToSegment({placement.position.x, placement.position.y}, currentRoadA, roadB) >
                        roadMargin - Epsilon,
                    "rapid road edit left a placement inside the new road corridor");
        }
    }
    FinishScene(scene, physics);
}

bool PlacementNear(const std::vector<Placement>& placements, glm::dvec3 point, double radius) {
    const double radiusSq = radius * radius;
    for (const auto& placement : placements) {
        const glm::dvec3 delta = placement.position - point;
        if (glm::dot(delta, delta) <= radiusSq) return true;
    }
    return false;
}

void CheckHighSpeedStreaming(PhysicsServer& physics, FakeRenderer& renderer) {
    for (const double kmh : {60.0, 120.0, 200.0, 300.0}) {
        Scene scene;
        scene.physics = &physics;
        AddTerrain(scene, renderer, {0.0, 0.0, 0.0}, {1024.0, 1024.0}, {64, 64}, 2.0, 0.0);
        Vegetation vegetation;
        std::string error;
        Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
        ScatterRecipe recipe = BaseRecipe(("fast_" + std::to_string(static_cast<int>(kmh))).c_str(),
            "tree.tree", 4242, 120.0, 32.0, 0.0);
        Require(vegetation.AddScatterRecipe(recipe, &error), error);
        auto& streaming = vegetation.settings.streaming;
        streaming.enabled = true;
        streaming.async = true;
        streaming.loadRadius = 96.0;
        streaming.unloadRadius = 120.0;
        streaming.predictiveSeconds = 1.0;
        streaming.maxResidentCells = 48;
        streaming.maxResidentInstances = 12000;
        Require(vegetation.RebuildScatter(scene, true, nullptr, &error), error);

        const double dt = 1.0 / 60.0;
        const double speed = kmh / 3.6;
        glm::dvec3 position(128.0, 128.0, 2.0);
        int gapFrames = 0;
        int maxGapRun = 0;
        int gapRun = 0;
        int loadedFrames = 0;
        int appliedSerial = 0;
        uint64_t lastSerial = 0;
        constexpr int frames = 180;
        for (int frame = 0; frame < frames; ++frame) {
            glm::dvec3 velocity(0.0);
            if (frame < 70) velocity = {speed, 0.0, 0.0};
            else if (frame < 100) velocity = {0.0, speed, 0.0}; // sharp hairpin / direction change
            else if (frame < 130) velocity = {-speed, 0.0, 0.0};
            else if (frame < 145) velocity = {0.0, -speed, 0.0};
            else velocity = {0.0, 0.0, 0.0};
            if (frame == 145) position = {720.0, 720.0, 2.0}; // respawn / teleport
            else position += velocity * dt;
            StreamingStats stats;
            Require(vegetation.UpdateStreaming(scene, position, velocity, &stats, &error), error);
            if (stats.loadedThisUpdate > 0) ++loadedFrames;
            if (stats.updateSerial != lastSerial) {
                lastSerial = stats.updateSerial;
                ++appliedSerial;
            }
            if (frame >= 25) {
                const glm::dvec3 probe = position + velocity * 0.45;
                if (!PlacementNear(vegetation.Placements(), probe, 52.0)) {
                    ++gapFrames;
                    ++gapRun;
                    maxGapRun = std::max(maxGapRun, gapRun);
                } else {
                    gapRun = 0;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        // Let one final predictive job publish after the respawn/teleport.
        for (int spin = 0; spin < 100000 && vegetation.StreamingPending(); ++spin) {
            StreamingStats stats;
            Require(vegetation.UpdateStreaming(scene, position, glm::dvec3(0.0), &stats, &error), error);
            std::this_thread::yield();
        }
        Require(!vegetation.StreamingPending(), "high-speed async job did not finish");
        StreamingStats finalStats;
        Require(vegetation.UpdateStreaming(scene, position, glm::dvec3(0.0), &finalStats, &error), error);
        Require(appliedSerial > 0 && loadedFrames > 0 && finalStats.residentInstances > 0,
                "high-speed streaming produced no async publish or resident instances");
        Require(PlacementNear(vegetation.Placements(), position, 120.0),
                "streaming left the camera without populated vegetation after a high-speed route");
        Require(maxGapRun < 60,
                "streaming starved ahead of a " + std::to_string(static_cast<int>(kmh)) + " km/h camera");
        (void)gapFrames;
        FinishScene(scene, physics);
    }
}

void CheckForestStreaming(PhysicsServer& physics, FakeRenderer& renderer) {
    Scene scene;
    scene.physics = &physics;
    AddTerrain(scene, renderer, {0.0, 0.0, 0.0}, {128.0, 128.0}, {16, 16}, 2.0, 0.0);

    Vegetation vegetation;
    std::string error;
    Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    const Placement manual{"manual_stream", "tree.tree", 0, {8.0, 8.0, 2.0}, 10.0f, 1.0f,
                           {1.0f, 1.0f, 1.0f, 1.0f}, ""};
    Require(vegetation.AddPlacement(manual, &error), error);
    ScatterRecipe recipe = BaseRecipe("stream", "tree.tree", 808, 800.0, 32.0, 0.0);
    Require(vegetation.AddScatterRecipe(recipe, &error), error);
    vegetation.settings.streaming.enabled = true;
    vegetation.settings.streaming.loadRadius = 100.0;
    vegetation.settings.streaming.unloadRadius = 110.0;
    vegetation.settings.streaming.maxResidentCells = 4;
    vegetation.settings.streaming.maxResidentInstances = 10000;

    StreamingStats first;
    Require(vegetation.UpdateStreaming(scene, {8.0, 8.0, 2.0}, &first, &error), error);
    Require(first.enabled && first.residentCells == 4 && first.skippedBudget > 0 && first.residentInstances > 0,
            "streaming budget did not clamp resident cells or produce instanced placements");
    const Placement* kept = vegetation.FindPlacement("manual_stream");
    Require(kept && SamePlacement(*kept, manual), "streaming removed or moved a manual placement");
    Require(vegetation.Placements().size() == first.residentInstances + 1,
            "streamed generated placements and manual placements did not match the active budget");
    const std::vector<Placement> loaded = vegetation.Placements();

    StreamingStats unloaded;
    Require(vegetation.UpdateStreaming(scene, {2000.0, 2000.0, 2.0}, &unloaded, &error), error);
    Require(unloaded.residentCells == 0 && unloaded.residentInstances == 0 && unloaded.unloadedThisUpdate == 4,
            "moving far away did not unload streamed cells");
    Require(vegetation.Placements().size() == 1 && SamePlacement(vegetation.Placements().front(), manual),
            "unloaded scatter cells left generated placements active");

    StreamingStats reloaded;
    Require(vegetation.UpdateStreaming(scene, {8.0, 8.0, 2.0}, &reloaded, &error), error);
    Require(reloaded.loadedThisUpdate == 4 && SamePlacements(loaded, vegetation.Placements()),
            "reloading streamed cells was not deterministic");

    StreamingStats idle;
    Require(vegetation.UpdateStreaming(scene, {8.0, 8.0, 2.0}, &idle, &error), error);
    Require(idle.loadedThisUpdate == 0 && idle.unloadedThisUpdate == 0 &&
            idle.residentCells == reloaded.residentCells && SamePlacements(loaded, vegetation.Placements()),
            "unchanged camera streaming update reloaded cells");

    // The async path performs candidate preparation on a worker and publishes deterministically.
    Vegetation asyncVegetation;
    Require(asyncVegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    Require(asyncVegetation.AddPlacement(manual, &error), error);
    Require(asyncVegetation.AddScatterRecipe(recipe, &error), error);
    asyncVegetation.settings.streaming = vegetation.settings.streaming;
    asyncVegetation.settings.streaming.async = true;
    StreamingStats asyncStats;
    Require(asyncVegetation.UpdateStreaming(scene, {8.0, 8.0, 2.0}, &asyncStats, &error), error);
    for (int spin = 0; spin < 100000 && asyncVegetation.StreamingPending(); ++spin) {
        Require(asyncVegetation.UpdateStreaming(scene, {8.0, 8.0, 2.0}, &asyncStats, &error), error);
        std::this_thread::yield();
    }
    Require(!asyncVegetation.StreamingPending(), "async streaming worker did not complete");
    Require(asyncVegetation.UpdateStreaming(scene, {8.0, 8.0, 2.0}, &asyncStats, &error), error);
    Require(asyncStats.enabled && asyncStats.async && asyncStats.pendingJobs == 0 &&
            asyncStats.residentCells == first.residentCells &&
            SamePlacements(loaded, asyncVegetation.Placements()),
            "async streaming did not match deterministic synchronous streaming output");
    FinishScene(scene, physics);
}

} // namespace

int main() {
    PhysicsServer physics;
    physics.Initialize();
    FakeRenderer renderer;
    try {
        CheckDeterministicOrder(physics, renderer);
        CheckSlopeAndHeightRejection(physics, renderer);
        CheckRoadExclusion(physics, renderer);
        CheckRoadEdgeBandsAndClustering(physics, renderer);
        CheckExclusionShapes(physics, renderer);
        CheckSeamSpacingManualAndToggle(physics, renderer);
        CheckIncrementalDirtyRebuild(physics, renderer);
        CheckRapidEditStress(physics, renderer);
        CheckForestStreaming(physics, renderer);
        CheckHighSpeedStreaming(physics, renderer);
        physics.Cleanup();
        std::cout << "Grove scatter determinism, terrain, road, exclusions, spacing, async and high-speed streaming passed\n";
        return 0;
    } catch (const std::exception& error) {
        physics.Cleanup();
        std::cerr << "Grove scatter test failed: " << error.what() << '\n';
        return 1;
    }
}

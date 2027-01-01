#include <crescendo/Planet.hpp>
#include <crescendo/PlanetBiome.hpp>
#include <crescendo/PlanetGrove.hpp>
#include <crescendo/PlanetStreaming.hpp>
#include <crescendo/PlanetSurface.hpp>
#include <crescendo/Scene.hpp>
#include "IO/GroveSceneSerializer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace Crescendo;

namespace {
void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

class TestPlanetTerrainSink final : public PlanetChunkSink {
public:
    uint64_t AcquireChunk(const PlanetChunkKey&, uint64_t,
                          std::vector<Vertex>&&, std::vector<uint32_t>&&) override {
        return ++nextHandle_;
    }
    void ReleaseChunk(uint64_t) override {}

private:
    uint64_t nextHandle_ = 0;
};

PlanetDefinition TestPlanet() {
    PlanetDefinition definition;
    definition.id = PlanetAllocateId();
    definition.seed = 91;
    definition.radius = 25000.0f;
    definition.amplitude = 1800.0f;
    definition.frequency = 0.00005f;
    definition.octaves = 4;
    return definition;
}

Grove::ScatterRecipe TestRecipe() {
    Grove::ScatterRecipe recipe;
    recipe.id = "planet_trees";
    recipe.species = "oak";
    recipe.seed = 1234;
    recipe.densityPerHectare = 50.0;
    recipe.cellSize = 256.0;
    recipe.minSpacing = 0.0;
    recipe.maxSlopeDegrees = 89.0;
    recipe.minHeight = -100000.0;
    recipe.maxHeight = 100000.0;
    recipe.scaleMin = 0.8;
    recipe.scaleMax = 1.2;
    recipe.surface.enabled = true;
    recipe.surface.allowedLayers = {"planet_lowland", "planet_rock", "planet_highland"};
    recipe.surface.minAllowedWeight = 0.99;
    return recipe;
}

void CheckPlacementOrientation() {
    Grove::Placement legacy;
    legacy.position = {100.0, 200.0, 300.0};
    legacy.yawDegrees = 30.0f;
    legacy.scale = 2.0f;
    const glm::dmat3 legacyBasis = Grove::PlacementOrientationBasis(legacy);
    const double yaw = glm::radians(30.0);
    const glm::dvec3 expectedRight(std::cos(yaw), std::sin(yaw), 0.0);
    const glm::dvec3 expectedForward(-std::sin(yaw), std::cos(yaw), 0.0);
    Require(glm::length(legacyBasis[0] - expectedRight) < 1e-9,
            "legacy Grove placement right axis changed");
    Require(glm::length(legacyBasis[1] - expectedForward) < 1e-9,
            "legacy Grove placement forward axis changed");
    Require(glm::length(legacyBasis[2] - glm::dvec3(0.0, 0.0, 1.0)) < 1e-9,
            "legacy Grove placement up axis changed");
    const glm::dmat4 model = Grove::PlacementModelMatrix(legacy, {90.0, 190.0, 290.0});
    Require(glm::length(glm::dvec3(model[3]) - glm::dvec3(10.0, 10.0, 10.0)) < 1e-9,
            "Grove placement camera-relative translation is wrong");
    Require(glm::length(glm::dvec3(model[2]) - glm::dvec3(0.0, 0.0, 2.0)) < 1e-9,
            "Grove placement scale/up axis is wrong");

    Grove::Placement tilted;
    tilted.position = {10.0, 20.0, 30.0};
    tilted.up = glm::normalize(glm::vec3(1.0f, 0.0f, 1.0f));
    tilted.yawDegrees = 75.0f;
    tilted.scale = 1.5f;
    const glm::dmat3 basis = Grove::PlacementOrientationBasis(tilted);
    Require(std::abs(glm::length(basis[0]) - 1.0) < 1e-9 &&
            std::abs(glm::length(basis[1]) - 1.0) < 1e-9 &&
            std::abs(glm::length(basis[2]) - 1.0) < 1e-9,
            "tilted Grove placement basis is not orthonormal");
    Require(glm::length(basis[2] - glm::dvec3(tilted.up)) < 1e-5,
            "tilted Grove placement up axis does not match placement up");
    Require(std::abs(glm::dot(basis[0], basis[2])) < 1e-9 &&
            std::abs(glm::dot(basis[1], basis[2])) < 1e-9,
            "tilted Grove placement basis is not tangent");
    Require(glm::length(glm::cross(basis[0], basis[1]) - basis[2]) < 1e-9,
            "tilted Grove placement basis is not right-handed");
    const glm::dmat4 tiltedModel = Grove::PlacementModelMatrix(tilted, {9.0, 19.0, 29.0});
    Require(glm::length(glm::dvec3(tiltedModel[2]) -
            glm::dvec3(tilted.up) * 1.5) < 1e-4,
            "tilted Grove placement model up/scale is wrong");
}

void CheckCellIdentityAndGeneration() {
    const PlanetDefinition definition = TestPlanet();
    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {2000000.5, -500000.25, 900000.75}, {10.0f, -20.0f, 30.0f},
        {1.0f, 1.0f, 1.0f});
    const glm::dvec3 direction = glm::normalize(glm::dvec3(0.3, -0.6, 0.75));
    const glm::dvec3 worldPoint = frame.ToWorld(
        direction * static_cast<double>(definition.radius));

    const int level256 = PlanetGroveScatterLevel(definition, 256.0);
    const int level64 = PlanetGroveScatterLevel(definition, 64.0);
    Require(level256 >= 0 && level256 <= 20 && level64 >= level256,
            "planet Grove scatter level selection is not monotonic");
    Require(PlanetGroveScatterLevel(definition, 0.0) == 0,
            "invalid cell size did not produce level zero");

    PlanetChunkKey cell;
    Require(PlanetGroveCellForWorld(definition, frame, 256.0, worldPoint, cell),
            "planet Grove cell mapping failed");
    Require(cell.planetId == definition.id && cell.radialBand == 0 &&
            cell.level == level256, "planet Grove cell identity is wrong");
    const uint64_t grid = 1ULL << cell.level;
    Require(cell.x >= 0 && cell.y >= 0 &&
            static_cast<uint64_t>(cell.x) < grid && static_cast<uint64_t>(cell.y) < grid,
            "planet Grove cell coordinates are out of bounds");
    PlanetChunkKey repeatCell;
    Require(PlanetGroveCellForWorld(definition, frame, 256.0, worldPoint, repeatCell) &&
            repeatCell == cell, "planet Grove cell mapping is not deterministic");
    Require(cell.Hash() != 0, "planet Grove cell hash is zero");

    const Grove::ScatterRecipe recipe = TestRecipe();
    Require(Grove::ValidateScatterRecipe(recipe),
            "planet Grove test recipe is invalid");
    Grove::ScatterStats stats;
    std::string error;
    const std::vector<Grove::Placement> first =
        GeneratePlanetGroveCell(definition, frame, recipe, 3, cell, &stats, &error);
    Require(error.empty(), "planet Grove cell generation failed: " + error);
    Require(!first.empty(), "planet Grove cell generated no placements");
    Require(stats.cellsConsidered == 1 && stats.cellsRebuilt == 1,
            "planet Grove cell statistics did not count the cell");
    Require(stats.candidates >= first.size() && stats.placed == first.size(),
            "planet Grove cell statistics do not match placements");

    Grove::ScatterStats repeatStats;
    const std::vector<Grove::Placement> second =
        GeneratePlanetGroveCell(definition, frame, recipe, 3, cell, &repeatStats, &error);
    Require(error.empty() && second.size() == first.size(),
            "planet Grove generation is not deterministic in size");
    std::set<std::string> ids;
    for (std::size_t i = 0; i < first.size(); ++i) {
        const Grove::Placement& placement = first[i];
        Require(placement.id == second[i].id && placement.position == second[i].position &&
                placement.up == second[i].up && placement.yawDegrees == second[i].yawDegrees &&
                placement.scale == second[i].scale && placement.windPhase == second[i].windPhase,
                "planet Grove placement is not deterministic");
        Require(ids.insert(placement.id).second, "planet Grove placement id is duplicated");
        Require(placement.id.size() <= Grove::MaxPlacementIdLength,
                "planet Grove placement id is too long");
        Require(placement.owner == recipe.id && placement.species == recipe.species &&
                placement.variant < 3, "planet Grove placement metadata is wrong");
        Require(placement.planetId == definition.id && placement.regionId == cell.Hash(),
                "planet Grove placement region identity is wrong");
        Require(std::abs(glm::length(placement.up) - 1.0f) < 1e-5f,
                "planet Grove placement up is not normalized");
        const glm::dvec3 radial = glm::normalize(
            frame.orientation * (frame.scale * glm::normalize(frame.ToLocal(placement.position))));
        Require(glm::dot(glm::dvec3(placement.up), radial) > 0.999,
                "planet Grove placement up is not radial");
        Require(placement.yawDegrees >= 0.0f && placement.yawDegrees < 360.0f &&
                placement.windPhase >= 0.0f && placement.windPhase <= 6.3f,
                "planet Grove placement yaw/wind phase is out of range");
        SurfaceSample surface;
        SurfaceQuery query;
        query.position = placement.position;
        PlanetBiomeSurfaceSampler sampler(definition, frame);
        Require(sampler.Sample(query, surface) &&
                glm::length(surface.position - placement.position) < 1e-3,
                "planet Grove placement is not on the terrain surface");
    }
    Require(repeatStats.placed == stats.placed && repeatStats.candidates == stats.candidates,
            "planet Grove repeat statistics differ");

    Grove::ScatterRecipe missingRecipe = recipe;
    missingRecipe.surface.allowedLayers = {"grass"};
    Grove::ScatterStats missingStats;
    const auto missing = GeneratePlanetGroveCell(
        definition, frame, missingRecipe, 1, cell, &missingStats, &error);
    Require(error.empty() && missing.empty() && missingStats.rejectedSurfaceMissing > 0,
            "planet Grove missing layer filter was not reported");

    Grove::ScatterRecipe steepRecipe = recipe;
    steepRecipe.maxSlopeDegrees = 0.0;
    Grove::ScatterStats steepStats;
    const auto steep = GeneratePlanetGroveCell(
        definition, frame, steepRecipe, 1, cell, &steepStats, &error);
    Require(error.empty() && steepStats.rejectedSlope > 0,
            "planet Grove slope rejection was not reported");

    Grove::ScatterRecipe exclusionRecipe = recipe;
    exclusionRecipe.exclusions.push_back({});
    Require(GeneratePlanetGroveCell(
        definition, frame, exclusionRecipe, 1, cell, nullptr, &error).empty() &&
        !error.empty(), "planet Grove accepted unsupported world-XY exclusions");

    PlanetChunkKey invalidCell = cell;
    invalidCell.planetId = PlanetAllocateId();
    error.clear();
    Require(GeneratePlanetGroveCell(
        definition, frame, recipe, 1, invalidCell, nullptr, &error).empty() &&
        !error.empty(), "planet Grove accepted a foreign planet cell");
}

Grove::PreparedSpecies BudgetSpecies() {
    Grove::PreparedSpecies species;
    species.id = "budget_tree";
    species.sources.push_back({"assets/tree.gltf", 0, 0});
    species.castShadows = true;
    Grove::PreparedVariant variant;
    variant.placements.push_back({0, -1, glm::dmat4(1.0)});
    for (uint32_t lod = 0; lod < 2; ++lod) {
        Grove::PreparedLod tier;
        tier.bounds.min = glm::vec3(-1.0f, -1.0f, 0.0f);
        tier.bounds.max = glm::vec3(1.0f, 1.0f, 4.0f - static_cast<float>(lod));
        Grove::PreparedMesh mesh;
        mesh.materialSource = 0;
        mesh.vertices.push_back({});
        mesh.indices = {0, 0, 0};
        tier.meshes.push_back(std::move(mesh));
        variant.lods.push_back(std::move(tier));
    }
    species.variants.push_back(std::move(variant));
    return species;
}

void CheckRegionCapacityBudgets() {
    Grove::Vegetation vegetation;
    std::string error;
    Require(vegetation.AddSpecies("budget_tree", BudgetSpecies(), &error),
            "region budget test species failed: " + error);
    auto add = [&](const std::string& id, glm::dvec3 position, uint64_t region) {
        Grove::Placement placement;
        placement.id = "budget_" + id;
        placement.species = "budget_tree";
        placement.position = position;
        placement.regionId = region;
        Require(vegetation.AddPlacement(std::move(placement), &error),
                "region budget placement failed: " + error);
    };
    for (int i = 0; i < 6; ++i) {
        add("r1_" + std::to_string(i), {static_cast<double>(i) * 3.0, 0.0, 0.0}, 101);
        add("r2_" + std::to_string(i), {0.0, static_cast<double>(i) * 3.0, 0.0}, 202);
    }
    for (int i = 0; i < 4; ++i)
        add("legacy_" + std::to_string(i), {0.0, -static_cast<double>(i) * 3.0, 0.0}, 0);

    Grove::SelectionView view;
    view.cameraPosition = {0.0, 0.0, 8.0};
    view.frustum.planes = {
        glm::dvec4(1.0, 0.0, 0.0, 1000.0),
        glm::dvec4(-1.0, 0.0, 0.0, 1000.0),
        glm::dvec4(0.0, 1.0, 0.0, 1000.0),
        glm::dvec4(0.0, -1.0, 0.0, 1000.0),
        glm::dvec4(0.0, 0.0, 1.0, 1000.0),
        glm::dvec4(0.0, 0.0, -1.0, 1000.0)
    };
    Grove::CullSettings cull;
    cull.maxDistance = 1000.0;
    cull.shadowDistance = 1000.0;
    cull.castShadows = true;
    cull.maxVisibleInstances = 100;
    cull.maxShadowInstances = 100;
    cull.maxVisibleInstancesPerRegion = 2;
    cull.maxShadowInstancesPerRegion = 1;
    cull.lodDistances = {10.0, 20.0};
    const Grove::Selection selection = vegetation.Select(view, cull);
    Require(selection.stats.regions == 2,
            "region budget test did not count distinct planetary regions");
    Require(selection.stats.visibleBeforeBudget == 16 &&
            selection.stats.visible == 8 &&
            selection.stats.regionBudgetDroppedVisible == 8 &&
            selection.stats.droppedVisible == 8,
            "visible per-region capacity budget was not enforced");
    Require(selection.stats.shadowBeforeBudget == 16 &&
            selection.stats.shadow == 6 &&
            selection.stats.regionBudgetDroppedShadow == 10 &&
            selection.stats.droppedShadow == 10,
            "shadow per-region capacity budget was not enforced");
    std::map<uint64_t, uint32_t> visiblePerRegion;
    for (const Grove::InstanceRef& ref : selection.visible) {
        const auto& placement = vegetation.Placements()[ref.placement];
        ++visiblePerRegion[placement.regionId];
    }
    Require(visiblePerRegion[101] == 2 && visiblePerRegion[202] == 2 &&
            visiblePerRegion[0] == 4,
            "per-region visible selection counts are wrong or legacy region was capped");

    // Zero budgets preserve legacy global-only selection.
    cull.maxVisibleInstancesPerRegion = 0;
    cull.maxShadowInstancesPerRegion = 0;
    const Grove::Selection unlimited = vegetation.Select(view, cull);
    Require(unlimited.visible.size() == 16 && unlimited.shadow.size() == 16 &&
            unlimited.stats.regionBudgetDroppedVisible == 0 &&
            unlimited.stats.regionBudgetDroppedShadow == 0,
            "disabled per-region budgets changed legacy selection");
}

void CheckResolvedSelectionOverrides() {
    Grove::Vegetation vegetation;
    std::string error;
    Require(vegetation.AddSpecies("budget_tree", BudgetSpecies(), &error), error);
    for (const char* id : {"deferred", "moved"}) {
        Grove::Placement placement;
        placement.id = id;
        placement.species = "budget_tree";
        placement.position = {id[0] == 'd' ? 0.0 : 10.0, 0.0, 0.0};
        Require(vegetation.AddPlacement(placement, &error), error);
    }
    Grove::SelectionView view;
    view.frustum.planes = {
        glm::dvec4(1.0, 0.0, 0.0, 1000.0), glm::dvec4(-1.0, 0.0, 0.0, 1000.0),
        glm::dvec4(0.0, 1.0, 0.0, 1000.0), glm::dvec4(0.0, -1.0, 0.0, 1000.0),
        glm::dvec4(0.0, 0.0, 1.0, 1000.0), glm::dvec4(0.0, 0.0, -1.0, 1000.0)
    };
    Grove::CullSettings cull;
    cull.castShadows = false;
    cull.maxDistance = 25.0;
    cull.lodDistances = {10.0, 20.0};
    std::vector<Grove::PlacementRenderOverride> overrides = {
        {{0.0, 0.0, 0.0}, {{-1.0, -1.0, 0.0}, {1.0, 1.0, 4.0}}, false},
        {{40.0, 0.0, 0.0}, {{39.0, -1.0, 0.0}, {41.0, 1.0, 4.0}}, true}
    };
    const Grove::Selection far = vegetation.Select(view, cull, nullptr, overrides);
    Require(far.visible.empty(), "override position or deferred root was ignored during selection");
    cull.maxDistance = 100.0;
    const Grove::Selection moved = vegetation.Select(view, cull, nullptr, overrides);
    Require(moved.visible.size() == 1 && moved.visible.front().placement == 1,
        "resolved placement selection did not expose the supported root");
}

void CheckRegionBudgetSerialization() {
    std::string error;
    const nlohmann::json scene = {
        {"SchemaVersion", 1},
        {"Vegetation", {
            {"SchemaVersion", 1},
            {"MaxVisibleInstancesPerRegion", static_cast<uint32_t>(5)},
            {"MaxShadowInstancesPerRegion", static_cast<uint32_t>(3)},
            {"GPUResident", {
                {"Enabled", false},
                {"MaxResidentInstances", static_cast<uint32_t>(1024)},
                {"MaxResidentBytes", static_cast<uint64_t>(1024)},
                {"MaxResidentInstancesPerRegion", static_cast<uint32_t>(7)}
            }}
        }}
    };
    nlohmann::json invalidVisible = scene;
    invalidVisible["Vegetation"]["MaxVisibleInstancesPerRegion"] = Grove::MaxGroveInstances + 1;
    Grove::Vegetation rejected;
    Require(!GroveSceneSerializer::Load(invalidVisible, rejected, &error) &&
            error.find("MaxVisibleInstancesPerRegion") != std::string::npos,
            "oversized visible per-region budget was accepted");
    nlohmann::json invalidShadow = scene;
    invalidShadow["Vegetation"]["MaxShadowInstancesPerRegion"] = Grove::MaxGroveInstances + 1;
    Require(!GroveSceneSerializer::Load(invalidShadow, rejected, &error) &&
            error.find("MaxShadowInstancesPerRegion") != std::string::npos,
            "oversized shadow per-region budget was accepted");
    nlohmann::json invalidResident = scene;
    invalidResident["Vegetation"]["GPUResident"]["MaxResidentInstancesPerRegion"] =
        Grove::MaxGroveInstances + 1;
    Require(!GroveSceneSerializer::Load(invalidResident, rejected, &error) &&
            error.find("GPUResident") != std::string::npos,
            "oversized resident per-region budget was accepted");
}

void CheckSeededPresetsAcrossCellBoundaries() {
    auto definition = TestPlanet();
    PlanetReferenceFrame frame;
    auto recipe = TestRecipe();
    recipe.minSpacing = 18.0;
    const int level = PlanetGroveScatterLevel(definition, recipe.cellSize);
    const PlanetChunkHierarchy hierarchy(definition, {1, level, 1});
    const auto cell = hierarchy.MakeKey(PlanetCubeFace::PositiveX, level, 0, 0);
    PlanetGrovePlacementSettings settings;
    settings.presets = {{"oak", 3.0, 2}, {"pine", 1.0, 4}};
    settings.normalAlignment = 1.0;
    settings.randomYaw = false;
    const auto generate = [&](const PlanetChunkKey& key) {
        return GeneratePlanetGroveCell(definition, frame, recipe, 1, key, nullptr, nullptr, settings);
    };
    std::set<std::string> ids;
    const auto placements = generate(cell);
    const auto repeated = generate(cell);
    Require(!placements.empty() && repeated.size() == placements.size(),
        "seeded palette produced no deterministic placements");
    unsigned oak = 0;
    unsigned pine = 0;
    PlanetBiomeSurfaceSampler sampler(definition, frame);
    for (std::size_t i = 0; i < placements.size(); ++i) {
        const auto& tree = placements[i];
        const auto& again = repeated[i];
        Require(tree.id == again.id && tree.species == again.species && tree.variant == again.variant &&
            tree.position == again.position && tree.scale == again.scale,
            "seeded palette changed regenerated placements");
        Require(ids.insert(tree.id).second && tree.yawDegrees == 0.0f, "duplicate placement or nonzero fixed yaw");
        if (tree.species == "oak" && tree.variant < 2) ++oak;
        else if (tree.species == "pine" && tree.variant < 4) ++pine;
        else Require(false, "palette selected an invalid species or variant");
        SurfaceQuery query;
        query.position = tree.position;
        SurfaceSample sample;
        Require(sampler.Sample(query, sample) && glm::distance(sample.position, tree.position) < 1e-6 &&
            glm::dot(sample.normal, tree.up) > 0.9999f,
            "normal-aligned tree does not match the sampled planet surface");
    }
    for (std::size_t i = 0; i < placements.size(); ++i)
        for (std::size_t j = 0; j < i; ++j)
            Require(glm::distance(placements[i].position, placements[j].position) >= recipe.minSpacing,
                "spacing failed within the owning region");
    bool checkedSameFace = false;
    bool checkedOtherFace = false;
    for (const auto& neighbor : hierarchy.Neighbors(cell)) {
        const auto adjacent = generate(neighbor);
        if (adjacent.empty()) continue;
        checkedSameFace |= neighbor.face == cell.face;
        checkedOtherFace |= neighbor.face != cell.face;
        for (const auto& tree : adjacent) {
            Require(ids.insert(tree.id).second, "placement ID is shared across regions");
            for (const auto& current : placements)
                Require(glm::distance(tree.position, current.position) >= recipe.minSpacing,
                    "spacing failed across a region or cube-face seam");
        }
    }
    Require(checkedSameFace && checkedOtherFace, "fixture did not exercise both seam types");
    Require(oak + pine == placements.size(), "palette did not account for all placements");
    const double spacing = recipe.minSpacing;
    recipe.minSpacing = 0.0;
    const auto unthinned = generate(cell);
    const auto unthinnedOak = std::count_if(unthinned.begin(), unthinned.end(), [](const auto& tree) {
        return tree.species == "oak";
    });
    Require(unthinnedOak > static_cast<std::ptrdiff_t>(unthinned.size() / 2) &&
        static_cast<std::size_t>(unthinnedOak) < unthinned.size(),
        "weighted palette did not prefer oak while still selecting pine");
    bool wouldBreakFaceSpacing = false;
    bool wouldBreakRegionSpacing = false;
    for (const auto& neighbor : hierarchy.Neighbors(cell)) {
        const auto adjacent = generate(neighbor);
        for (const auto& tree : adjacent) {
            for (const auto& current : unthinned) {
                if (glm::distance(tree.position, current.position) >= spacing) continue;
                if (neighbor.face == cell.face) wouldBreakRegionSpacing = true;
                else wouldBreakFaceSpacing = true;
            }
        }
    }
    Require(wouldBreakRegionSpacing && wouldBreakFaceSpacing,
        "unthinned fixture did not reproduce a spacing conflict across both seam types");
    recipe.minSpacing = spacing;

    const auto sharesPosition = [&](const auto& changed) {
        return std::any_of(changed.begin(), changed.end(), [&](const auto& candidate) {
            return std::any_of(placements.begin(), placements.end(), [&](const auto& original) {
                return candidate.position == original.position;
            });
        });
    };
    ++definition.seed;
    const auto reseededPlanet = generate(cell);
    Require(!reseededPlanet.empty() && !sharesPosition(reseededPlanet),
        "planet seed did not influence placement positions");
    --definition.seed;
    ++recipe.seed;
    const auto reseededFoliage = generate(cell);
    Require(!reseededFoliage.empty() && !sharesPosition(reseededFoliage),
        "foliage seed did not influence placement positions");

    --recipe.seed;
    PlanetGroveScatterStreamingSettings streamSettings;
    streamSettings.placement = settings;
    streamSettings.maxResidentCells = 4;
    PlanetGroveScatterStreamer streamer(definition, frame, recipe, 1, streamSettings);
    const auto camera = glm::normalize(placements.front().position) * (static_cast<double>(definition.radius) + 80.0);
    std::string error;
    Require(streamer.Update(camera, &error), error);
    const auto first = streamer.Placements();
    Require(!first.empty(), "weighted streamer did not load placements");
    Require(streamer.Update(-camera, &error) && streamer.Update(camera, &error), error);
    const auto& regenerated = streamer.Placements();
    Require(first.size() == regenerated.size(), "weighted placements changed count after unloading");
    for (std::size_t i = 0; i < first.size(); ++i)
        Require(first[i].id == regenerated[i].id && first[i].position == regenerated[i].position &&
            first[i].species == regenerated[i].species && first[i].variant == regenerated[i].variant,
            "weighted placement identity changed after reloading its region");
}

void CheckPlanetGroveStreaming() {
    const PlanetDefinition definition = TestPlanet();
    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {500000.0, -250000.0, 100000.0}, {10.0f, 20.0f, 30.0f}, {1.0f, 1.0f, 1.0f});
    Grove::Vegetation vegetation;
    std::string error;
    Require(vegetation.AddSpecies("oak", BudgetSpecies(), &error),
            "streaming provider species failed: " + error);
    Grove::ScatterRecipe recipe = TestRecipe();
    recipe.species = "oak";
    recipe.densityPerHectare = 10.0;
    recipe.surface.allowedLayers = {"planet_lowland", "planet_rock", "planet_highland"};
    recipe.surface.minAllowedWeight = 0.99;
    PlanetGroveScatterStreamingSettings settings;
    settings.loadRadius = 420.0;
    settings.unloadRadius = 520.0;
    settings.maxResidentCells = 6;
    settings.maxResidentInstances = 2000;
    PlanetGroveScatterStreamer streamer(definition, frame, recipe, 1, settings);
    const glm::dvec3 direction = glm::normalize(glm::dvec3(0.2, -0.7, 0.6));
    const glm::dvec3 cameraWorld = frame.ToWorld(
        direction * static_cast<double>(definition.radius + 200.0));
    Require(streamer.Update(cameraWorld, &error),
            "planet Grove scatter streamer update failed: " + error);
    const PlanetGroveScatterStreamingStats firstStats = streamer.Stats();
    Require(firstStats.residentCells > 0 && firstStats.placements > 0,
            "planet Grove scatter streamer produced no cells or placements");
    Require(firstStats.loadedCells == firstStats.residentCells &&
            firstStats.generatedCells == firstStats.residentCells,
            "planet Grove scatter streamer load statistics are wrong");
    Require(streamer.ResidentCells().size() == firstStats.residentCells,
            "planet Grove scatter resident cell list does not match stats");
    std::set<uint64_t> residentRegions;
    for (const PlanetChunkKey& cell : streamer.ResidentCells())
        residentRegions.insert(cell.Hash());
    for (const Grove::Placement& placement : streamer.Placements()) {
        Require(placement.planetId == definition.id &&
                residentRegions.find(placement.regionId) != residentRegions.end(),
                "planet Grove streamed placement has a foreign region");
    }
    Require(streamer.SyncToVegetation(vegetation, &error),
            "planet Grove sync to vegetation failed: " + error);
    Require(vegetation.ProviderPlacementCount(recipe.id) == streamer.Placements().size() &&
            vegetation.Placements().size() == streamer.Placements().size(),
            "Grove vegetation provider placement count is wrong");

    const std::vector<Grove::Placement> firstPlacements = streamer.Placements();
    Require(streamer.Update(cameraWorld, &error),
            "planet Grove scatter streamer repeat update failed: " + error);
    const PlanetGroveScatterStreamingStats repeatStats = streamer.Stats();
    Require(repeatStats.loadedCells == 0 && repeatStats.unloadedCells == 0 &&
            repeatStats.generatedCells == firstStats.generatedCells,
            "planet Grove scatter streamer regenerated resident cells unnecessarily");
    Require(streamer.Placements().size() == firstPlacements.size(),
            "planet Grove scatter repeat update changed placement count");

    Scene emptyScene;
    Require(vegetation.RebuildScatter(emptyScene, true, nullptr, &error),
            "Grove RebuildScatter did not preserve provider placements: " + error);
    Require(vegetation.ProviderPlacementCount(recipe.id) == firstPlacements.size() &&
            vegetation.Placements().size() == firstPlacements.size(),
            "Grove scatter rebuild dropped provider-owned planet placements");

    const glm::dvec3 opposite = frame.ToWorld(
        -direction * static_cast<double>(definition.radius + 200.0));
    Require(streamer.Update(opposite, &error),
            "planet Grove scatter streamer teleport update failed: " + error);
    const PlanetGroveScatterStreamingStats movedStats = streamer.Stats();
    Require(movedStats.residentCells > 0 && movedStats.unloadedCells > 0,
            "planet Grove scatter streamer did not replace old resident cells");
    Require(streamer.SyncToVegetation(vegetation, &error),
            "planet Grove teleport sync failed: " + error);
    Require(vegetation.ProviderPlacementCount(recipe.id) == streamer.Placements().size(),
            "Grove provider placements were not replaced after teleport");
    std::set<std::string> movedIds;
    for (const Grove::Placement& placement : streamer.Placements()) movedIds.insert(placement.id);
    for (const Grove::Placement& old : firstPlacements)
        Require(movedIds.find(old.id) == movedIds.end(),
                "planet Grove teleport retained a stale placement id");

    streamer.Clear();
    Require(streamer.SyncToVegetation(vegetation, &error),
            "planet Grove clear sync failed: " + error);
    Require(vegetation.ProviderPlacementCount(recipe.id) == 0 &&
            vegetation.Placements().empty(),
            "planet Grove clear left provider placements in Grove");
}

void CheckPlanetGroveAsyncStreaming() {
    const PlanetDefinition definition = TestPlanet();
    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {500000.0, -250000.0, 100000.0}, {10.0f, 20.0f, 30.0f}, {1.0f, 1.0f, 1.0f});
    Grove::ScatterRecipe recipe = TestRecipe();
    recipe.species = "oak";
    recipe.densityPerHectare = 10.0;
    recipe.surface.allowedLayers = {"planet_lowland", "planet_rock", "planet_highland"};
    recipe.surface.minAllowedWeight = 0.99;
    PlanetGroveScatterStreamingSettings syncSettings;
    syncSettings.loadRadius = 420.0;
    syncSettings.unloadRadius = 520.0;
    syncSettings.maxResidentCells = 6;
    syncSettings.maxResidentInstances = 2000;
    PlanetGroveScatterStreamingSettings asyncSettings = syncSettings;
    asyncSettings.async = true;
    asyncSettings.workerThreads = 2;
    asyncSettings.maxPendingJobs = 3;
    const glm::dvec3 direction = glm::normalize(glm::dvec3(0.2, -0.7, 0.6));
    const glm::dvec3 cameraWorld = frame.ToWorld(
        direction * static_cast<double>(definition.radius + 200.0));
    std::string error;

    PlanetGroveScatterStreamer syncStreamer(definition, frame, recipe, 1, syncSettings);
    Require(syncStreamer.Update(cameraWorld, &error),
            "synchronous parity streamer update failed: " + error);
    const std::vector<Grove::Placement> syncPlacements = syncStreamer.Placements();
    Require(!syncPlacements.empty(), "synchronous parity streamer produced no placements");

    PlanetGroveScatterStreamer asyncStreamer(definition, frame, recipe, 1, asyncSettings);
    Require(asyncStreamer.Update(cameraWorld, &error),
            "async planet Grove scatter update failed: " + error);
    const PlanetGroveScatterStreamingStats queuedStats = asyncStreamer.Stats();
    Require(queuedStats.async && queuedStats.pendingJobs <= 3 && asyncStreamer.Pending(),
            "async planet Grove scatter did not queue bounded pending jobs");

    bool settled = false;
    for (int i = 0; i < 600; ++i) {
        Require(asyncStreamer.Update(cameraWorld, &error),
                "async planet Grove scatter pump update failed: " + error);
        const PlanetGroveScatterStreamingStats stats = asyncStreamer.Stats();
        if (!asyncStreamer.Pending() && stats.residentCells == syncStreamer.Stats().residentCells) {
            settled = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    Require(settled, "async planet Grove scatter did not settle to synchronous residency");
    const std::vector<Grove::Placement>& asyncPlacements = asyncStreamer.Placements();
    Require(asyncPlacements.size() == syncPlacements.size(),
            "async planet Grove scatter placement count differs from synchronous path");
    for (std::size_t i = 0; i < syncPlacements.size(); ++i) {
        Require(asyncPlacements[i].id == syncPlacements[i].id &&
                asyncPlacements[i].planetId == syncPlacements[i].planetId &&
                asyncPlacements[i].regionId == syncPlacements[i].regionId &&
                asyncPlacements[i].position == syncPlacements[i].position &&
                asyncPlacements[i].up == syncPlacements[i].up,
                "async planet Grove scatter placement differs from synchronous path");
    }

    const uint32_t settledGenerated = asyncStreamer.Stats().generatedCells;
    Require(asyncStreamer.Update(cameraWorld, &error),
            "async planet Grove scatter repeat update failed: " + error);
    Require(!asyncStreamer.Pending() &&
            asyncStreamer.Stats().generatedCells == settledGenerated,
            "async planet Grove scatter regenerated resident cells unnecessarily");

    const glm::dvec3 opposite = frame.ToWorld(
        -direction * static_cast<double>(definition.radius + 200.0));
    PlanetGroveScatterStreamer oppositeSync(definition, frame, recipe, 1, syncSettings);
    Require(oppositeSync.Update(opposite, &error),
            "opposite synchronous streamer update failed: " + error);
    PlanetGroveScatterStreamer movingStreamer(definition, frame, recipe, 1, asyncSettings);
    Require(movingStreamer.Update(cameraWorld, &error),
            "async streamer initial update before teleport failed: " + error);
    Require(movingStreamer.Update(opposite, &error),
            "async streamer teleport update failed: " + error);
    bool movedSettled = false;
    for (int i = 0; i < 600; ++i) {
        Require(movingStreamer.Update(opposite, &error),
                "async streamer teleport pump failed: " + error);
        if (!movingStreamer.Pending() &&
            movingStreamer.Stats().residentCells == oppositeSync.Stats().residentCells) {
            movedSettled = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    Require(movedSettled, "async planet Grove scatter teleport did not settle");
    Require(movingStreamer.Placements().size() == oppositeSync.Placements().size(),
            "async teleport placements differ from synchronous path");
    std::set<std::string> oldIds;
    for (const Grove::Placement& placement : asyncPlacements) oldIds.insert(placement.id);
    for (const Grove::Placement& placement : movingStreamer.Placements()) {
        Require(oldIds.find(placement.id) == oldIds.end(),
                "async teleport retained a stale placement id");
    }

    Grove::Vegetation vegetation;
    Require(vegetation.AddSpecies("oak", BudgetSpecies(), &error),
            "async provider species failed: " + error);
    Require(asyncStreamer.SyncToVegetation(vegetation, &error),
            "async sync to vegetation failed: " + error);
    Require(vegetation.ProviderPlacementCount(recipe.id) == asyncStreamer.Placements().size(),
            "async provider placement count is wrong");
    asyncStreamer.Clear();
    Require(asyncStreamer.SyncToVegetation(vegetation, &error),
            "async clear sync failed: " + error);
    Require(vegetation.ProviderPlacementCount(recipe.id) == 0 &&
            vegetation.Placements().empty(),
            "async clear left provider placements in Grove");

    PlanetGroveScatterStreamer shutdownStreamer(definition, frame, recipe, 1, asyncSettings);
    Require(shutdownStreamer.Update(cameraWorld, &error),
            "shutdown streamer update failed: " + error);
    Require(shutdownStreamer.Pending(), "shutdown test did not queue async work");
    shutdownStreamer.Shutdown();
    Require(!shutdownStreamer.Pending(), "shutdown left pending async jobs");
    Require(!shutdownStreamer.Update(cameraWorld, &error) && !error.empty(),
            "shutdown streamer accepted another update");
}

void CheckPlanetTangentWind() {
    const glm::vec3 legacy = PlanetGroveTangentWind(
        {0.0f, 0.0f, 1.0f}, {0.0f, 2.0f, 0.0f});
    Require(glm::length(legacy - glm::vec3(0.0f, 1.0f, 0.0f)) < 1e-5f,
            "legacy Z-up tangent wind changed");

    const glm::vec3 up = glm::normalize(glm::vec3(1.0f, 1.0f, 1.0f));
    const glm::vec3 wind = glm::normalize(glm::vec3(1.0f, 0.0f, 0.0f));
    const glm::vec3 tangent = PlanetGroveTangentWind(up, wind);
    const glm::vec3 expected = glm::normalize(wind - up * glm::dot(wind, up));
    Require(glm::length(tangent - expected) < 1e-5f &&
            std::abs(glm::dot(tangent, up)) < 1e-5f &&
            std::abs(glm::length(tangent) - 1.0f) < 1e-5f,
            "tilted planet tangent wind was not projected into the surface plane");

    Require(glm::length(PlanetGroveTangentWind(up, up)) < 1e-6f &&
            glm::length(PlanetGroveTangentWind(up, -up)) < 1e-6f,
            "wind parallel to the planet normal should be calm");
    Require(glm::length(PlanetGroveTangentWind({0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}) -
                        glm::vec3(1.0f, 0.0f, 0.0f)) < 1e-5f,
            "degenerate up did not fall back to legacy Z-up wind");
    Require(glm::length(PlanetGroveTangentWind(up, {0.0f, 0.0f, 0.0f})) < 1e-6f,
            "zero wind direction was not rejected");
}

void CheckPlanetGroveTerrainResidency() {
    const PlanetDefinition definition = TestPlanet();
    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {500000.0, -250000.0, 100000.0}, {10.0f, 20.0f, 30.0f}, {1.0f, 1.0f, 1.0f});
    Grove::ScatterRecipe recipe = TestRecipe();
    recipe.species = "oak";
    recipe.densityPerHectare = 10.0;
    recipe.surface.allowedLayers = {"planet_lowland", "planet_rock", "planet_highland"};
    recipe.surface.minAllowedWeight = 0.99;
    PlanetGroveScatterStreamingSettings settings;
    settings.loadRadius = 420.0;
    settings.unloadRadius = 520.0;
    settings.maxResidentCells = 6;
    settings.maxResidentInstances = 2000;
    const glm::dvec3 direction = glm::normalize(glm::dvec3(0.2, -0.7, 0.6));
    const glm::dvec3 cameraLocal = direction * static_cast<double>(definition.radius + 200.0);
    const glm::dvec3 cameraWorld = frame.ToWorld(cameraLocal);
    std::string error;

    PlanetChunkHierarchySettings hierarchySettings;
    hierarchySettings.cellsPerChunk = 4;
    hierarchySettings.maxLevel = 2;
    hierarchySettings.radialBandCount = 1;
    PlanetChunkHierarchy hierarchy(definition, hierarchySettings);
    PlanetChunkKey scatterCell;
    Require(PlanetGroveCellForWorld(definition, frame, recipe.cellSize, cameraWorld, scatterCell),
            "terrain residency test could not map the camera cell");
    const PlanetChunkKey terrainRoot = hierarchy.RootKey(scatterCell.face);

    PlanetGroveScatterStreamer streamer(definition, frame, recipe, 1, settings);
    streamer.SetTerrainResidencyGating(true);
    Require(streamer.TerrainResidencyGatingEnabled(), "terrain residency gating did not enable");
    Require(streamer.Update(cameraWorld, &error),
            "gated scatter update without terrain failed: " + error);
    Require(streamer.ResidentCells().empty() && streamer.Placements().empty() &&
            streamer.Stats().terrainGating && streamer.Stats().terrainResidentChunks == 0,
            "scatter streamer loaded cells without resident terrain");

    PlanetChunkResidencyEvent loaded;
    loaded.key = terrainRoot;
    loaded.streamRevision = 3;
    loaded.chunkRevision = 5;
    loaded.handle = 11;
    loaded.change = PlanetChunkResidencyChange::Loaded;
    streamer.ApplyTerrainResidencyEvent(loaded);
    Require(streamer.ResidentTerrainChunks() == 1, "terrain Loaded event was not tracked");
    Require(streamer.Update(cameraWorld, &error),
            "gated scatter update with resident terrain failed: " + error);
    const std::vector<Grove::Placement> firstPlacements = streamer.Placements();
    Require(!streamer.ResidentCells().empty() && !firstPlacements.empty(),
            "terrain-gated scatter produced no resident cells or placements");

    Grove::Vegetation vegetation;
    Require(vegetation.AddSpecies("oak", BudgetSpecies(), &error),
            "terrain residency provider species failed: " + error);
    Require(streamer.SyncToVegetation(vegetation, &error) &&
            vegetation.ProviderPlacementCount(recipe.id) == firstPlacements.size(),
            "terrain-gated provider sync count is wrong");

    const uint64_t ignoredBefore = streamer.Stats().terrainIgnoredEvents;
    PlanetChunkResidencyEvent staleStreamLoad = loaded;
    staleStreamLoad.streamRevision = 2;
    streamer.ApplyTerrainResidencyEvent(staleStreamLoad);
    PlanetChunkResidencyEvent staleChunkEvict = loaded;
    staleChunkEvict.chunkRevision = 4;
    staleChunkEvict.change = PlanetChunkResidencyChange::Evicted;
    streamer.ApplyTerrainResidencyEvent(staleChunkEvict);
    Require(streamer.Stats().terrainIgnoredEvents == ignoredBefore + 2 &&
            streamer.ResidentTerrainChunks() == 1 && !streamer.ResidentCells().empty(),
            "stale terrain residency events were not ignored");

    PlanetChunkResidencyEvent evicted = loaded;
    evicted.change = PlanetChunkResidencyChange::Evicted;
    streamer.ApplyTerrainResidencyEvent(evicted);
    Require(streamer.ResidentTerrainChunks() == 0 && streamer.ResidentCells().empty() &&
            streamer.Placements().empty() && streamer.Stats().terrainEvictedCells > 0,
            "terrain Evicted event did not prune scatter cells");
    Require(streamer.SyncToVegetation(vegetation, &error) &&
            vegetation.ProviderPlacementCount(recipe.id) == 0,
            "terrain eviction did not clear Grove provider placements");

    PlanetChunkResidencyEvent reloaded = loaded;
    reloaded.streamRevision = 4;
    reloaded.chunkRevision = 1;
    streamer.ApplyTerrainResidencyEvent(reloaded);
    Require(streamer.Update(cameraWorld, &error), "reloaded terrain scatter update failed: " + error);
    Require(streamer.Placements().size() == firstPlacements.size(),
            "reloaded terrain changed deterministic scatter placement count");
    for (std::size_t i = 0; i < firstPlacements.size(); ++i) {
        Require(streamer.Placements()[i].id == firstPlacements[i].id,
                "reloaded terrain changed deterministic scatter placement identity");
    }

    streamer.ReplaceTerrainResidency({terrainRoot}, 5);
    Require(streamer.ResidentTerrainChunks() == 1, "ReplaceTerrainResidency did not prime terrain");
    streamer.ReplaceTerrainResidency({}, 4);
    Require(streamer.Stats().terrainIgnoredEvents > ignoredBefore + 2 &&
            streamer.ResidentTerrainChunks() == 1,
            "stale ReplaceTerrainResidency revision was accepted");
    streamer.ReplaceTerrainResidency({}, 6);
    Require(streamer.ResidentTerrainChunks() == 0 && streamer.ResidentCells().empty() &&
            streamer.Placements().empty(),
            "ReplaceTerrainResidency did not prune uncovered cells immediately");

    PlanetGroveScatterStreamingSettings asyncSettings = settings;
    asyncSettings.async = true;
    asyncSettings.workerThreads = 1;
    asyncSettings.maxPendingJobs = 4;
    PlanetGroveScatterStreamer asyncStreamer(definition, frame, recipe, 1, asyncSettings);
    asyncStreamer.SetTerrainResidencyGating(true);
    PlanetChunkResidencyEvent asyncLoaded = loaded;
    asyncLoaded.streamRevision = 1;
    asyncLoaded.chunkRevision = 1;
    asyncStreamer.ApplyTerrainResidencyEvent(asyncLoaded);
    Require(asyncStreamer.Update(cameraWorld, &error),
            "async gated scatter update failed: " + error);
    Require(asyncStreamer.Pending(), "async gated scatter did not queue cell work");
    PlanetChunkResidencyEvent asyncEvicted = asyncLoaded;
    asyncEvicted.change = PlanetChunkResidencyChange::Evicted;
    asyncStreamer.ApplyTerrainResidencyEvent(asyncEvicted);
    for (int i = 0; i < 600 && asyncStreamer.Pending(); ++i) {
        Require(asyncStreamer.Update(cameraWorld, &error),
                "async gated scatter pump failed: " + error);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    Require(!asyncStreamer.Pending() && asyncStreamer.ResidentCells().empty() &&
            asyncStreamer.Placements().empty(),
            "async terrain eviction left stale scatter cells or pending work");

    PlanetChunkSelectionSettings selection;
    selection.minLevel = 0;
    selection.maxLevel = 2;
    selection.maxChunks = 2;
    selection.splitThreshold = 0.22f;
    selection.hysteresis = 0.1f;
    selection.cameraLocalPosition = cameraLocal;
    PlanetStreamingSettings streamSettings;
    streamSettings.enabled = true;
    streamSettings.workerThreads = 1;
    streamSettings.maxPendingJobs = 2;
    streamSettings.cellsPerChunk = 4;
    streamSettings.maxResidentChunks = 8;
    streamSettings.maxResidentBytes = 16ULL * 1024ULL * 1024ULL;
    streamSettings.maxReadyBytes = 16ULL * 1024ULL * 1024ULL;
    streamSettings.maxUploadsPerUpdate = 2;
    streamSettings.maxUploadBytesPerUpdate = 4ULL * 1024ULL * 1024ULL;
    TestPlanetTerrainSink sink;
    PlanetChunkStreamer chunkStreamer(definition, hierarchySettings, selection, streamSettings, &sink);
    PlanetGroveScatterStreamer gatedStreamer(definition, frame, recipe, 1, settings);
    gatedStreamer.SetTerrainResidencyGating(true);
    chunkStreamer.SetResidencyCallback([&](const PlanetChunkResidencyEvent& event) {
        gatedStreamer.ApplyTerrainResidencyEvent(event);
    });
    bool chunkReady = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        chunkStreamer.Update(cameraLocal);
        if (chunkStreamer.Stats().residentChunks > 0 && !chunkStreamer.Pending()) {
            chunkReady = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Require(chunkReady, "terrain chunk streamer did not produce resident surface chunks");
    Require(gatedStreamer.ResidentTerrainChunks() > 0,
            "PlanetChunkStreamer residency callback did not reach scatter streamer");
    Require(gatedStreamer.Update(cameraWorld, &error),
            "callback-gated scatter update failed: " + error);
    Require(gatedStreamer.Stats().residentCells > 0 && !gatedStreamer.Placements().empty(),
            "PlanetChunkStreamer residency did not enable scatter generation");
    chunkStreamer.Invalidate();
    Require(gatedStreamer.ResidentTerrainChunks() == 0 && gatedStreamer.ResidentCells().empty() &&
            gatedStreamer.Placements().empty(),
            "PlanetChunkStreamer invalidation did not prune Grove scatter cells");
    chunkStreamer.Shutdown();
}

void CheckPlanetGroveCoordinator() {
    const PlanetDefinition planetA = TestPlanet();
    const PlanetDefinition planetB = TestPlanet();
    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {500000.0, -250000.0, 100000.0}, {10.0f, 20.0f, 30.0f}, {1.0f, 1.0f, 1.0f});
    Grove::ScatterRecipe recipe = TestRecipe();
    recipe.species = "oak";
    recipe.densityPerHectare = 10.0;
    recipe.surface.allowedLayers = {"planet_lowland", "planet_rock", "planet_highland"};
    recipe.surface.minAllowedWeight = 0.99;
    PlanetGroveScatterStreamingSettings settings;
    settings.loadRadius = 420.0;
    settings.unloadRadius = 520.0;
    settings.maxResidentCells = 6;
    settings.maxResidentInstances = 2000;
    const glm::dvec3 direction = glm::normalize(glm::dvec3(0.2, -0.7, 0.6));
    const glm::dvec3 cameraWorld = frame.ToWorld(
        direction * static_cast<double>(planetA.radius + 200.0));
    std::string error;

    const std::string providerA = PlanetGroveProviderId(planetA.id, recipe.id);
    const std::string providerB = PlanetGroveProviderId(planetB.id, recipe.id);
    Require(!providerA.empty() && providerA.size() <= 64 && providerA != providerB &&
            PlanetGroveProviderId(planetA.id, recipe.id) == providerA,
            "planet Grove provider ids are not deterministic/unique");

    PlanetGroveScatterCoordinator coordinator;
    Require(coordinator.AddPlanet(planetA, frame, recipe, 1, settings, &error),
            "coordinator could not add planet A: " + error);
    Require(!coordinator.AddPlanet(planetA, frame, recipe, 1, settings, &error) &&
            !error.empty(), "coordinator accepted a duplicate planet");
    Require(coordinator.AddPlanet(planetB, frame, recipe, 1, settings, &error),
            "coordinator could not add planet B: " + error);
    Require(coordinator.PlanetCount() == 2 && coordinator.HasPlanet(planetA.id) &&
            coordinator.HasPlanet(planetB.id) && !coordinator.Pending(),
            "coordinator planet registry state is wrong");
    Require(coordinator.ProviderIdForPlanet(planetA.id) == providerA &&
            coordinator.ProviderIdForPlanet(planetB.id) == providerB,
            "coordinator provider mapping is wrong");
    Require(coordinator.Update(cameraWorld, &error),
            "coordinator multi-planet update failed: " + error);
    const PlanetGroveScatterStreamer* streamA = coordinator.FindPlanet(planetA.id);
    const PlanetGroveScatterStreamer* streamB = coordinator.FindPlanet(planetB.id);
    Require(streamA && streamB && !streamA->ResidentCells().empty() &&
            !streamB->ResidentCells().empty() &&
            !streamA->Placements().empty() && !streamB->Placements().empty(),
            "coordinator did not stream both planets");

    Grove::Vegetation vegetation;
    Require(vegetation.AddSpecies("oak", BudgetSpecies(), &error),
            "coordinator provider species failed: " + error);
    Require(coordinator.SyncToVegetation(vegetation, &error),
            "coordinator multi-planet provider sync failed: " + error);
    const size_t countA = streamA->Placements().size();
    const size_t countB = streamB->Placements().size();
    Require(vegetation.ProviderPlacementCount(providerA) == countA &&
            vegetation.ProviderPlacementCount(providerB) == countB &&
            vegetation.Placements().size() == countA + countB,
            "coordinator provider buckets collided in Grove: A=" +
            std::to_string(vegetation.ProviderPlacementCount(providerA)) + "/" + std::to_string(countA) +
            " B=" + std::to_string(vegetation.ProviderPlacementCount(providerB)) + "/" +
            std::to_string(countB) + " total=" + std::to_string(vegetation.Placements().size()));
    const uint64_t syncedRevision = vegetation.Revision();
    Require(coordinator.SyncToVegetation(vegetation, &error) &&
            vegetation.Revision() == syncedRevision,
            "coordinator unchanged sync churned Grove vegetation revision");

    PlanetGroveScatterStreamingSettings gated = settings;
    gated.requireResidentTerrain = true;
    PlanetGroveScatterCoordinator gatedCoordinator;
    Require(gatedCoordinator.AddPlanet(planetA, frame, recipe, 1, gated, &error) &&
            gatedCoordinator.AddPlanet(planetB, frame, recipe, 1, gated, &error),
            "gated coordinator add failed: " + error);
    PlanetChunkHierarchySettings hierarchySettings;
    hierarchySettings.cellsPerChunk = 4;
    hierarchySettings.maxLevel = 2;
    hierarchySettings.radialBandCount = 1;
    auto rootChunkFor = [&](const PlanetDefinition& definition) {
        PlanetChunkKey cell;
        Require(PlanetGroveCellForWorld(definition, frame, recipe.cellSize, cameraWorld, cell),
                "coordinator terrain root cell mapping failed");
        return PlanetChunkHierarchy(definition, hierarchySettings).RootKey(cell.face);
    };
    PlanetChunkResidencyEvent eventA;
    eventA.key = rootChunkFor(planetA);
    eventA.streamRevision = 1;
    eventA.chunkRevision = 1;
    eventA.handle = 1;
    eventA.change = PlanetChunkResidencyChange::Loaded;
    PlanetChunkResidencyEvent eventB = eventA;
    eventB.key = rootChunkFor(planetB);
    eventB.handle = 2;
    gatedCoordinator.ApplyTerrainResidencyEvent(eventA);
    Require(gatedCoordinator.Update(cameraWorld, &error),
            "gated coordinator update A failed: " + error);
    Require(gatedCoordinator.FindPlanet(planetA.id)->Placements().size() == countA &&
            gatedCoordinator.FindPlanet(planetB.id)->Placements().empty(),
            "coordinator terrain gating leaked across planets");
    gatedCoordinator.ApplyTerrainResidencyEvent(eventB);
    Require(gatedCoordinator.Update(cameraWorld, &error),
            "gated coordinator update B failed: " + error);
    Require(gatedCoordinator.SyncToVegetation(vegetation, &error),
            "gated coordinator sync failed: " + error);
    Require(vegetation.ProviderPlacementCount(providerA) == countA &&
            vegetation.ProviderPlacementCount(providerB) == countB,
            "gated coordinator provider counts are wrong");
    eventA.change = PlanetChunkResidencyChange::Evicted;
    gatedCoordinator.ApplyTerrainResidencyEvent(eventA);
    Require(gatedCoordinator.SyncToVegetation(vegetation, &error),
            "gated coordinator eviction sync failed: " + error);
    Require(gatedCoordinator.FindPlanet(planetA.id)->Placements().empty() &&
            !gatedCoordinator.FindPlanet(planetB.id)->Placements().empty() &&
            vegetation.ProviderPlacementCount(providerA) == 0 &&
            vegetation.ProviderPlacementCount(providerB) == countB,
            "coordinator terrain eviction affected the wrong planet provider");

    Require(coordinator.RemovePlanet(planetA.id, &vegetation, &error),
            "coordinator failed to remove planet A: " + error);
    Require(coordinator.PlanetCount() == 1 && !coordinator.HasPlanet(planetA.id) &&
            coordinator.HasPlanet(planetB.id) &&
            vegetation.ProviderPlacementCount(providerA) == 0 &&
            vegetation.ProviderPlacementCount(providerB) == countB,
            "coordinator removal did not preserve the remaining planet provider");

    PlanetGroveScatterStreamingSettings asyncSettings = settings;
    asyncSettings.async = true;
    asyncSettings.workerThreads = 1;
    asyncSettings.maxPendingJobs = 4;
    PlanetGroveScatterCoordinator asyncCoordinator;
    Require(asyncCoordinator.AddPlanet(planetA, frame, recipe, 1, asyncSettings, &error) &&
            asyncCoordinator.Update(cameraWorld, &error) && asyncCoordinator.Pending(),
            "coordinator async planet did not queue work");
    asyncCoordinator.Shutdown();
    Require(!asyncCoordinator.Pending() && asyncCoordinator.PlanetCount() == 0,
            "coordinator shutdown left pending work or planets");

    Grove::ScatterRecipe shrubRecipe = recipe;
    shrubRecipe.id = "planet_shrub_scatter";
    shrubRecipe.seed += 17;
    shrubRecipe.densityPerHectare = 5.0;
    const std::string understoryProvider =
        PlanetGroveProviderId(planetA.id, shrubRecipe.id);
    PlanetGroveScatterCoordinator layeredCoordinator;
    Require(layeredCoordinator.AddPlanetLayer(planetA, frame, recipe, 1, settings, &error) &&
            layeredCoordinator.AddPlanetLayer(planetA, frame, shrubRecipe, 1, settings, &error),
            "coordinator could not add multiple layers to one planet: " + error);
    Require(layeredCoordinator.PlanetCount() == 1 &&
            layeredCoordinator.PlanetLayerCount() == 2 &&
            layeredCoordinator.HasPlanet(planetA.id) &&
            layeredCoordinator.HasPlanetLayer(planetA.id, recipe.id) &&
            layeredCoordinator.HasPlanetLayer(planetA.id, shrubRecipe.id) &&
            layeredCoordinator.FindPlanetLayer(planetA.id, recipe.id) &&
            layeredCoordinator.FindPlanetLayer(planetA.id, shrubRecipe.id) &&
            PlanetGroveProviderId(planetA.id, recipe.id) != understoryProvider,
            "coordinator multi-layer registry state is wrong");
    Require(layeredCoordinator.Update(cameraWorld, &error) &&
            layeredCoordinator.SyncToVegetation(vegetation, &error),
            "coordinator multi-layer update/sync failed: " + error);
    const PlanetGroveScatterStreamer* oakLayerStream =
        layeredCoordinator.FindPlanetLayer(planetA.id, recipe.id);
    const PlanetGroveScatterStreamer* shrubLayerStream =
        layeredCoordinator.FindPlanetLayer(planetA.id, shrubRecipe.id);
    const size_t oakCount = vegetation.ProviderPlacementCount(providerA);
    const size_t shrubCount = vegetation.ProviderPlacementCount(understoryProvider);
    Require(oakLayerStream && shrubLayerStream && oakCount > 0 && shrubCount > 0 &&
            vegetation.ProviderPlacementCount(providerA) ==
                oakLayerStream->Placements().size() &&
            vegetation.ProviderPlacementCount(understoryProvider) ==
                shrubLayerStream->Placements().size(),
            "coordinator multi-layer providers collided or were empty");
    const uint64_t layeredRevision = vegetation.Revision();
    Require(layeredCoordinator.SyncToVegetation(vegetation, &error) &&
            vegetation.Revision() == layeredRevision,
            "unchanged multi-layer sync churned vegetation revision");
    Require(layeredCoordinator.RemovePlanetLayer(planetA.id, recipe.id, &vegetation, &error),
            "coordinator failed to remove one planet scatter layer: " + error);
    Require(layeredCoordinator.PlanetCount() == 1 &&
            layeredCoordinator.PlanetLayerCount() == 1 &&
            !layeredCoordinator.HasPlanetLayer(planetA.id, recipe.id) &&
            layeredCoordinator.HasPlanetLayer(planetA.id, shrubRecipe.id) &&
            vegetation.ProviderPlacementCount(providerA) == 0 &&
            vegetation.ProviderPlacementCount(understoryProvider) == shrubCount,
            "coordinator layer removal did not preserve sibling layer provider");
    Require(layeredCoordinator.RemovePlanet(planetA.id, &vegetation, &error) &&
            layeredCoordinator.PlanetCount() == 0 &&
            vegetation.ProviderPlacementCount(understoryProvider) == 0,
            "coordinator removed planet still owned a layer provider");

    PlanetGroveScatterCoordinator replaceCoordinator;
    Require(replaceCoordinator.AddPlanetLayer(planetA, frame, recipe, 1, settings, &error) &&
            replaceCoordinator.AddPlanetLayer(planetA, frame, shrubRecipe, 1, settings, &error),
            "replace coordinator could not add layers: " + error);
    const PlanetGroveScatterStreamer* preservedOak =
        replaceCoordinator.FindPlanetLayer(planetA.id, recipe.id);
    const PlanetGroveScatterStreamer* replacedShrub =
        replaceCoordinator.FindPlanetLayer(planetA.id, shrubRecipe.id);
    Grove::ScatterRecipe revisedShrub = shrubRecipe;
    revisedShrub.seed += 99;
    Require(preservedOak && replacedShrub &&
            replaceCoordinator.AddPlanetLayer(planetA, frame, revisedShrub, 1, settings, &error),
            "coordinator could not replace one scatter layer: " + error);
    Require(replaceCoordinator.FindPlanetLayer(planetA.id, recipe.id) == preservedOak &&
            replaceCoordinator.FindPlanetLayer(planetA.id, shrubRecipe.id) != replacedShrub &&
            replaceCoordinator.PlanetLayerCount() == 2,
            "replacing one scatter layer churned a sibling layer");
    replaceCoordinator.Shutdown();
}

} // namespace

int main() {
    try {
        CheckPlacementOrientation();
        CheckCellIdentityAndGeneration();
        CheckSeededPresetsAcrossCellBoundaries();
        CheckRegionCapacityBudgets();
        CheckResolvedSelectionOverrides();
        CheckRegionBudgetSerialization();
        CheckPlanetGroveStreaming();
        CheckPlanetGroveAsyncStreaming();
        CheckPlanetTangentWind();
        CheckPlanetGroveTerrainResidency();
        CheckPlanetGroveCoordinator();
        std::cout << "planet Grove placement tests passed\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "planet Grove placement tests failed: " << exception.what() << "\n";
        return 1;
    }
}

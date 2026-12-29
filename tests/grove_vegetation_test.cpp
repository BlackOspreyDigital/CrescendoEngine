#include <crescendo/GroveVegetation.hpp>

#include <iostream>
#include <stdexcept>
#include <string>

using namespace Crescendo::Grove;

namespace {
void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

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

Frustum WideFrustum() {
    Frustum f;
    f.planes = {glm::dvec4(1, 0, 0, 200), glm::dvec4(-1, 0, 0, 200),
                glm::dvec4(0, 1, 0, 200), glm::dvec4(0, -1, 0, 200),
                glm::dvec4(0, 0, 1, 100), glm::dvec4(0, 0, -1, 10)};
    return f;
}

SelectionView ViewAt(glm::dvec3 camera, const Frustum& frustum = WideFrustum(),
                     const std::vector<Frustum>& shadows = {}) {
    SelectionView view;
    view.cameraPosition = camera;
    view.frustum = frustum;
    for (std::size_t i = 0; i < shadows.size() && i < view.shadowFrusta.size(); ++i)
        view.shadowFrusta[i] = shadows[i];
    view.shadowFrustumCount = static_cast<uint32_t>(std::min(shadows.size(), view.shadowFrusta.size()));
    return view;
}

void CheckFrustum() {
    const Frustum identity = Frustum::FromViewProjection(glm::dmat4(1.0));
    Require(identity.ContainsPoint({0.0, 0.0, 0.5}) && !identity.ContainsPoint({2.0, 0.0, 0.5}) &&
            !identity.ContainsPoint({0.0, 0.0, -0.5}), "clip-volume plane extraction accepted outside points");
    Require(identity.IntersectsAabb({-0.5, -0.5, 0.0}, {0.5, 0.5, 1.0}) &&
            !identity.IntersectsAabb({1.5, -0.5, 0.0}, {2.0, 0.5, 1.0}), "AABB plane test is wrong");
}

void CheckCellsAndCulling() {
    Vegetation vegetation;
    vegetation.settings.cellSize = 10.0;
    vegetation.settings.cull.lodDistances = {20.0, 60.0};
    vegetation.settings.cull.maxDistance = 100.0;
    vegetation.settings.cull.shadowDistance = 80.0;
    std::string error;
    Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    Require(vegetation.AddPlacement({"near", "tree.tree", 0, {0, 0, 0}, 0.0f, 1.0f, {1, 1, 1, 1}}, &error), error);
    Require(vegetation.AddPlacement({"far", "tree.tree", 1, {0, 50, 0}, 0.0f, 1.0f, {1, 1, 1, 1}}, &error), error);
    Require(vegetation.AddPlacement({"side", "tree.tree", 0, {50, 0, 0}, 0.0f, 1.0f, {1, 1, 1, 1}}, &error), error);
    Require(vegetation.AddPlacement({"outside", "tree.tree", 0, {0, 150, 0}, 0.0f, 1.0f, {1, 1, 1, 1}}, &error), error);
    Require(!vegetation.AddPlacement({"bad", "tree.tree", 0, {0, 0, 0}, 0.0f, -1.0f, {1, 1, 1, 1}}, &error),
            "negative scale was accepted");
    Require(!vegetation.AddPlacement({"near", "tree.tree", 0, {0, 0, 0}, 0.0f, 1.0f, {1, 1, 1, 1}}, &error),
            "duplicate placement was accepted");
    Require(!vegetation.AddPlacement({"missing", "absent.tree", 0, {0, 0, 0}, 0.0f, 1.0f, {1, 1, 1, 1}}, &error),
            "unknown species was accepted");
    Require(vegetation.RebuildCells(&error), error);
    Require(vegetation.Cells().size() == 4, "placements were not binned by floor(XY/CellSize)");
    Require(vegetation.Cells()[0].x == 0 && vegetation.Cells()[0].y == 0 &&
            vegetation.Cells()[0].min.x <= -1.0 && vegetation.Cells()[0].max.z >= 4.0,
            "cell bounds do not include transformed placement bounds");

    Frustum narrow = WideFrustum();
    narrow.planes[0] = glm::dvec4(1, 0, 0, 10); // x >= -10
    narrow.planes[1] = glm::dvec4(-1, 0, 0, 10); // x <= 10
    const Frustum shadowOnly = WideFrustum();
    const Selection selection = vegetation.Select(ViewAt({0, -5, 1}, narrow, {shadowOnly}), {});
    Require(selection.stats.placements == 4 && selection.stats.cellsTotal == 4 &&
            selection.stats.cellsTested == 3 && selection.stats.cellsCulledFrustum == 0 &&
            selection.stats.cellsCulledDistance == 1,
            "cell culling statistics do not reflect the test setup");
    Require(selection.visible.size() == 2, "visible list did not contain the two in-frustum trees");
    Require(selection.shadow.size() == 3, "shadow list did not keep an offscreen caster or dropped out-of-range trees");
    bool sawNear = false, sawFar = false, sawSide = false;
    for (const auto& ref : selection.visible) {
        sawNear |= ref.placement == 0 && ref.lod == 0;
        sawFar |= ref.placement == 1 && ref.lod == 1;
        sawSide |= ref.placement == 2;
    }
    Require(sawNear && sawFar && !sawSide, "visible LOD selection did not preserve expected tiers");
    bool shadowSide = false;
    for (const auto& ref : selection.shadow) shadowSide |= ref.placement == 2;
    Require(shadowSide, "offscreen shadow caster missing from separate shadow list");
    Require(selection.stats.visibleLods[0] == 1 && selection.stats.visibleLods[1] == 1,
            "per-tier visible counts are incorrect");
}

void CheckHysteresisAndBudget() {
    Vegetation vegetation;
    vegetation.settings.cellSize = 1000.0;
    vegetation.settings.cull.lodDistances = {20.0, 60.0};
    vegetation.settings.cull.hysteresisMeters = 2.0;
    vegetation.settings.cull.maxDistance = 300.0;
    vegetation.settings.cull.maxVisibleInstances = 3;
    vegetation.settings.cull.castShadows = false;
    std::string error;
    Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    Require(vegetation.AddPlacement({"center", "tree.tree", 0, {0, 0, 0}, 0.0f, 1.0f, {1, 1, 1, 1}}, &error), error);
    CullState state;
    const auto lodAt = [&](double distance) {
        auto selection = vegetation.Select(ViewAt({0, -distance, 0}), &state);
        Require(selection.visible.size() == 1, "single tree was not visible during hysteresis check");
        return selection.visible.front().lod;
    };
    Require(lodAt(15) == 0, "near tree did not select LOD0");
    Require(lodAt(21) == 0, "hysteresis failed to hold LOD0 near the tier boundary");
    Require(lodAt(23) == 1, "tree did not enter LOD1 beyond hysteresis");
    Require(lodAt(19) == 1, "hysteresis failed to hold LOD1 while moving closer");
    Require(lodAt(17) == 0, "tree did not return to LOD0 across hysteresis");
    Require(lodAt(63) == 2, "tree did not select the missing-boundary fallback tier");
    Require(lodAt(59) == 2, "hysteresis failed on the upper LOD boundary");
    Require(lodAt(53) == 1, "tree did not leave the upper LOD tier");

    Vegetation budget;
    budget.settings.cellSize = 1000.0;
    budget.settings.cull.maxDistance = 1000.0;
    budget.settings.cull.maxVisibleInstances = 3;
    Require(budget.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    for (int i = 0; i < 8; ++i) {
        Require(budget.AddPlacement({"p" + std::to_string(i), "tree.tree", 0,
                                      {0, static_cast<double>(i * 10), 0}, 0.0f, 1.0f, {1, 1, 1, 1}}, &error), error);
    }
    const auto selected = budget.Select(ViewAt({0, -100, 0}), {});
    Require(selected.visible.size() == 3 && selected.stats.droppedVisible == 5 &&
            selected.visible[0].placement == 0 && selected.visible[1].placement == 1 && selected.visible[2].placement == 2,
            "budget overflow did not keep the nearest instances in deterministic order");

    const uint64_t firstHash = HashPreparedSpecies(MakeSpecies());
    auto changed = MakeSpecies();
    changed.variants[0].lods[0].meshes[0].indices[0] = 1;
    Require(firstHash != HashPreparedSpecies(changed), "prepared content hash ignored index changes");
}

void CheckScreenSpaceAndBatchInsertion() {
    Vegetation vegetation;
    vegetation.settings.cellSize = 1000.0;
    std::string error;
    Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    auto invalidStiffness = MakeSpecies();
    invalidStiffness.windStiffness = 0.1f;
    Require(!vegetation.AddSpecies("bad.tree", invalidStiffness, &error),
            "invalid species wind stiffness was accepted");
    auto stiff = MakeSpecies();
    stiff.windStiffness = 1.5f;
    Require(HashPreparedSpecies(MakeSpecies()) != HashPreparedSpecies(stiff),
            "prepared hash ignored species wind stiffness");
    auto noShadow = MakeSpecies();
    noShadow.castShadows = false;
    Require(HashPreparedSpecies(MakeSpecies()) != HashPreparedSpecies(noShadow),
            "prepared hash ignored species shadow-casting flag");

    std::vector<Placement> batch;
    batch.push_back({"small", "tree.tree", 0, {30.0, 0.0, 0.0}, 0.0f, 1.0f, {1, 1, 1, 1}});
    batch.push_back({"large", "tree.tree", 0, {-30.0, 0.0, 0.0}, 0.0f, 4.0f, {1, 1, 1, 1}});
    Require(vegetation.AddPlacements(batch, &error), error);
    Require(vegetation.Placements().size() == 2, "bulk placement insert skipped placements");
    std::vector<Placement> duplicate = {{"large", "tree.tree", 0, {0, 0, 0}, 0.0f, 1.0f, {1, 1, 1, 1}}};
    Require(!vegetation.AddPlacements(std::move(duplicate), &error),
            "bulk placement insert accepted a duplicate id");
    Require(vegetation.Placements().size() == 2, "failed bulk insert partially mutated placements");
    Require(vegetation.RebuildCells(&error), error);

    CullSettings config;
    config.lodDistances = {20.0, 60.0};
    config.maxDistance = 100.0;
    config.castShadows = false;
    config.screenSpaceLod = true;
    config.screenSpaceReferenceHeight = 4.0;
    const auto selection = vegetation.Select(ViewAt({0.0, 0.0, 0.0}), config, nullptr);
    uint32_t smallLod = 99, largeLod = 99;
    for (const auto& ref : selection.visible) {
        if (ref.placement == 0) smallLod = ref.lod;
        if (ref.placement == 1) largeLod = ref.lod;
    }
    Require(smallLod == 1 && largeLod == 0,
            "screen-space LOD scaling did not keep the larger tree in a nearer tier");

    auto otherSpecies = MakeSpecies();
    otherSpecies.id = "other";
    Require(vegetation.AddSpecies("other.tree", otherSpecies, &error), error);
    auto moved = vegetation.Placements()[0];
    moved.species = "other.tree";
    Require(vegetation.UpdatePlacement(moved, &error), error);
    const auto refreshed = vegetation.Select(ViewAt({0.0, 0.0, 0.0}), config, nullptr);
    uint32_t movedSpecies = 99;
    for (const auto& ref : refreshed.visible) {
        if (ref.placement == 0) movedSpecies = ref.species;
    }
    Require(movedSpecies == 1, "selection species cache was not invalidated by a placement species update");

    Vegetation unshadowed;
    unshadowed.settings.cellSize = 1000.0;
    Require(unshadowed.AddSpecies("tree.tree", noShadow, &error), error);
    Require(unshadowed.AddPlacement({"noshadow", "tree.tree", 0, {0, 0, 0}, 0.0f, 1.0f, {1, 1, 1, 1}},
                                    &error), error);
    CullSettings shadowConfig;
    shadowConfig.lodDistances = {20.0, 60.0};
    shadowConfig.maxDistance = 100.0;
    shadowConfig.shadowDistance = 100.0;
    shadowConfig.castShadows = true;
    const auto noShadowSelection = unshadowed.Select(ViewAt({0.0, 0.0, 0.0}), shadowConfig, nullptr);
    Require(noShadowSelection.visible.size() == 1 && noShadowSelection.shadow.empty(),
            "cast_shadows=false species still entered the shadow selection");

    vegetation.settings.enabled = false;
    const auto disabled = vegetation.Select(ViewAt({0.0, 0.0, 0.0}), config, nullptr);
    Require(disabled.visible.empty() && disabled.shadow.empty(),
            "disabled Grove vegetation still returned renderable selection");
    vegetation.settings.enabled = true;
    Require(!vegetation.Select(ViewAt({0.0, 0.0, 0.0}), config, nullptr).visible.empty(),
            "re-enabled Grove vegetation did not resume selection");
}

void CheckWindAndCrossfade() {
    Vegetation vegetation;
    vegetation.settings.cellSize = 1000.0;
    vegetation.settings.cull.lodDistances = {20.0, 60.0};
    vegetation.settings.cull.crossfadeMeters = 4.0;
    vegetation.settings.cull.maxDistance = 300.0;
    std::string error;
    Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    Require(vegetation.AddPlacement({"center", "tree.tree", 0, {0, 0, 0}, 0.0f, 1.0f, {1, 1, 1, 1}}, &error), error);
    const auto midpoint = vegetation.Select(ViewAt({0, -20, 0}), {});
    Require(midpoint.visible.size() == 1 && midpoint.visible[0].lod == 0 && midpoint.visible[0].lodNext == 1 &&
            std::abs(midpoint.visible[0].lodBlend - 0.5f) < 1e-4f,
            "LOD boundary did not select a midpoint crossfade pair");
    Require(midpoint.shadow.size() == 1 && midpoint.shadow[0].lodNext == 1 &&
            std::abs(midpoint.shadow[0].lodBlend - 0.5f) < 1e-4f,
            "shadow LOD crossfade did not match the color boundary");
    Require(midpoint.stats.visibleCrossfade == 1 && midpoint.stats.shadowCrossfade == 1,
            "crossfade statistics did not record transitioning instances");
    const auto near = vegetation.Select(ViewAt({0, -17, 0}), {});
    Require(near.visible.size() == 1 && near.visible[0].lod == 0 && near.visible[0].lodBlend == 0.0f,
            "tree outside the crossfade band did not keep a single LOD tier");
    const auto upperQuarter = vegetation.Select(ViewAt({0, -21, 0}), {});
    Require(upperQuarter.visible.size() == 1 && upperQuarter.visible[0].lod == 0 &&
            upperQuarter.visible[0].lodNext == 1 && std::abs(upperQuarter.visible[0].lodBlend - 0.75f) < 1e-4f,
            "upper crossfade half did not increase the higher-tier weight");

    // Wind expands conservative culling bounds but must not move the authored rest placement.
    Vegetation wind;
    wind.settings.cellSize = 1000.0;
    wind.settings.wind.enabled = false;
    auto windSpecies = MakeSpecies();
    windSpecies.variants[0].lods[0].meshes[0].vertices[0].windWeight = 1.0f;
    Require(wind.AddSpecies("tree.tree", std::move(windSpecies), &error), error);
    Require(wind.AddPlacement({"center", "tree.tree", 0, {0, 0, 0}, 0.0f, 1.0f, {1, 1, 1, 1}}, &error), error);
    Require(wind.RebuildCells(&error), error);
    const auto idleBounds = wind.Cells().front();
    WindSettings gust;
    gust.enabled = true;
    gust.direction = {1.0f, 0.0f};
    gust.strength = 0.20f;
    gust.gustStrength = 0.15f;
    gust.flutterAmplitude = 0.20f;
    Require(wind.SetWindSettings(gust, &error), error);
    Require(wind.Cells().size() == 1 &&
            (wind.Cells().front().max.x > idleBounds.max.x + 0.1 ||
             wind.Cells().front().max.y > idleBounds.max.y + 0.1 ||
             wind.Cells().front().max.z > idleBounds.max.z + 0.1),
            "wind did not conservatively expand placement and cell bounds");
    Require(wind.Placements().front().position == glm::dvec3(0.0),
            "wind moved the authored rest placement");
    WindSettings bad = gust;
    bad.direction = {0.0f, 0.0f};
    Require(!wind.SetWindSettings(bad, &error), "zero wind direction was accepted");

    auto changed = MakeSpecies();
    const uint64_t baseHash = HashPreparedSpecies(changed);
    changed.variants[0].lods[0].meshes[0].vertices[0].windWeight = 0.5f;
    Require(HashPreparedSpecies(changed) != baseHash, "prepared content hash ignored wind weights");
}

void CheckBoundsAndValidation() {
    Vegetation vegetation;
    std::string error;
    auto bad = MakeSpecies();
    bad.variants[0].lods[0].bounds.min.z = 99.0f;
    Require(!vegetation.AddSpecies("bad.tree", std::move(bad), &error), "inverted bounds were accepted");
    Require(vegetation.AddSpecies("tree.tree", MakeSpecies(), &error), error);
    Require(vegetation.AddPlacement({"scaled", "tree.tree", 1, {10, 20, 3}, 90.0f, 2.0f, {1, 1, 1, 1}}, &error), error);
    Require(vegetation.RebuildCells(&error), error);
    const auto& cell = vegetation.Cells().front();
    Require(cell.min.x <= 8.0 && cell.min.x >= 7.999 && cell.min.y >= 18.0 && cell.max.y <= 22.001,
            "yaw/scale transform did not conservatively expand placement bounds");
    vegetation.settings.cellSize = 0.0;
    Require(!vegetation.RebuildCells(&error), "zero cell size was accepted");
}
} // namespace

int main() try {
    CheckFrustum();
    CheckCellsAndCulling();
    CheckHysteresisAndBudget();
    CheckScreenSpaceAndBatchInsertion();
    CheckWindAndCrossfade();
    CheckBoundsAndValidation();
    std::cout << "Grove spatial cells, culling, LOD selection and budgets passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "Grove vegetation test failed: " << error.what() << '\n';
    return 1;
}

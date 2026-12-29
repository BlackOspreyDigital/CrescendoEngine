#include <crescendo/GroveVegetation.hpp>
#include <crescendo/PhysicsServer.hpp>
#include <crescendo/Scene.hpp>

#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace Crescendo;
using namespace Crescendo::Grove;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

PreparedSpecies MakeSpecies(std::optional<TrunkCapsule> collision = std::nullopt) {
    PreparedSpecies species;
    species.id = "test_tree";
    species.collision = collision;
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

Placement Place(const std::string& id, const std::string& species, glm::dvec3 position, float scale = 1.0f) {
    return {id, species, 0, position, 0.0f, scale, {1.0f, 1.0f, 1.0f, 1.0f}, ""};
}

std::optional<glm::dvec3> CastRay(const Scene& scene, glm::dvec3 start, glm::dvec3 displacement) {
    const JPH::RRayCast ray(JPH::RVec3(start.x, start.y, start.z),
                            JPH::Vec3(displacement.x, displacement.y, displacement.z));
    JPH::RayCastResult hit;
    if (!scene.physics->physicsSystem->GetNarrowPhaseQuery().CastRay(ray, hit)) return std::nullopt;
    return start + displacement * static_cast<double>(hit.mFraction);
}

bool HitsAt(const Scene& scene, glm::dvec3 start, glm::dvec3 displacement) {
    return CastRay(scene, start, displacement).has_value();
}

void CheckBodyCountAndDisabledCollision(PhysicsServer& physics) {
    Scene scene;
    scene.physics = &physics;
    std::string error;
    Require(scene.vegetation.AddSpecies("with.tree", MakeSpecies(TrunkCapsule{0.3, 3.0}), &error), error);
    Require(scene.vegetation.AddSpecies("bare.tree", MakeSpecies(), &error), error);
    Require(scene.vegetation.AddPlacement(Place("a", "with.tree", {0.0, 0.0, 0.0}), &error), error);
    Require(scene.vegetation.AddPlacement(Place("b", "with.tree", {6.0, 0.0, 0.0}), &error), error);
    Require(scene.vegetation.AddPlacement(Place("bare", "bare.tree", {12.0, 0.0, 0.0}), &error), error);

    scene.SyncGroveCollision();
    Require(scene.GroveCollisionBodyCount() == 2,
            "static trunk body count did not match placements with a collision recipe");
    Require(HitsAt(scene, {0.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "first trunk capsule was not present in physics");
    Require(HitsAt(scene, {6.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "second trunk capsule was not present in physics");
    Require(!HitsAt(scene, {12.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "species without a collision recipe created a body");

    scene.vegetation.settings.enableCollision = false;
    scene.SyncGroveCollision();
    Require(scene.GroveCollisionBodyCount() == 0, "disabling vegetation collision kept trunk bodies");
    Require(!HitsAt(scene, {0.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "disabling vegetation collision left a trunk collider in physics");

    scene.vegetation.settings.enableCollision = true;
    scene.SyncGroveCollision();
    Require(scene.GroveCollisionBodyCount() == 2, "re-enabling collision did not recreate trunk bodies");
    Require(HitsAt(scene, {0.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "re-enabled trunk collider was not recreated");

    scene.Clear();
    Require(scene.GroveCollisionBodyCount() == 0, "Scene::Clear did not clear grove bodies");

    Scene bareScene;
    bareScene.physics = &physics;
    Require(bareScene.vegetation.AddSpecies("bare.tree", MakeSpecies(), &error), error);
    Require(bareScene.vegetation.AddPlacement(Place("only_bare", "bare.tree", {0.0, 0.0, 0.0}), &error), error);
    bareScene.SyncGroveCollision();
    Require(bareScene.GroveCollisionBodyCount() == 0,
            "scene containing only species without a collision recipe created bodies");
    Require(!HitsAt(bareScene, {0.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "species without a collision recipe still produced a hittable body");
}

void CheckScaledVerticalCapsule(PhysicsServer& physics) {
    Scene scene;
    scene.physics = &physics;
    std::string error;
    Require(scene.vegetation.AddSpecies("tall.tree", MakeSpecies(TrunkCapsule{0.25, 4.0}), &error), error);
    Require(scene.vegetation.AddPlacement(Place("tall", "tall.tree", {10.0, 20.0, 3.0}, 2.0f), &error), error);
    scene.SyncGroveCollision();
    Require(scene.GroveCollisionBodyCount() == 1, "scaled tree did not create one trunk body");

    const double baseZ = 3.0;
    const double scaledHeight = 8.0;
    const double scaledRadius = 0.5;
    const auto topHit = CastRay(scene, {10.0, 20.0, 15.0}, {0.0, 0.0, -10.0});
    Require(topHit.has_value(), "vertical ray along the trunk axis missed the capsule");
    Require(std::abs(topHit->z - (baseZ + scaledHeight)) < 1e-3,
            "scaled capsule top is not at base + scaled full height; capsule orientation or scale is wrong");

    const double upperZ = baseZ + scaledHeight * 0.85;
    const auto sideHit = CastRay(scene, {5.0, 20.0, upperZ}, {10.0, 0.0, 0.0});
    Require(sideHit.has_value(), "horizontal ray through the upper trunk missed the vertical capsule");
    Require(std::abs(sideHit->x - (10.0 - scaledRadius)) < 0.02,
            "horizontal ray hit does not match the scaled capsule radius");
    const auto sideHitY = CastRay(scene, {10.0, 25.0, upperZ}, {0.0, -10.0, 0.0});
    Require(sideHitY.has_value() && std::abs(sideHitY->y - (20.0 + scaledRadius)) < 0.02,
            "orthogonal horizontal ray did not hit the scaled vertical capsule");

    Require(!HitsAt(scene, {11.2, 20.0, 15.0}, {0.0, 0.0, -10.0}),
            "downward ray just outside the radius hit the capsule");
    Require(!HitsAt(scene, {10.0, 21.2, 15.0}, {0.0, 0.0, -10.0}),
            "downward ray outside the radius hit the capsule along a horizontal axis");
    Require(!HitsAt(scene, {10.0, 20.0, baseZ + scaledHeight + 1.0}, {0.0, 0.0, -0.5}),
            "ray above the scaled capsule top hit the body");
    scene.Clear();
}

void CheckStaleBodiesUpdateRemoveAndClear(PhysicsServer& physics) {
    Scene scene;
    scene.physics = &physics;
    std::string error;
    Require(scene.vegetation.AddSpecies("tree.tree", MakeSpecies(TrunkCapsule{0.3, 3.0}), &error), error);
    Require(scene.vegetation.AddPlacement(Place("p", "tree.tree", {0.0, 0.0, 0.0}), &error), error);
    Require(scene.vegetation.AddPlacement(Place("q", "tree.tree", {20.0, 0.0, 0.0}), &error), error);
    scene.SyncGroveCollision();
    Require(scene.GroveCollisionBodyCount() == 2, "initial placement bodies were not created");
    Require(HitsAt(scene, {0.0, 0.0, 10.0}, {0.0, 0.0, -10.0}) &&
            HitsAt(scene, {20.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "initial capsule bodies were not hittable");

    Placement moved = *scene.vegetation.FindPlacement("p");
    moved.position = {50.0, 0.0, 0.0};
    Require(scene.vegetation.UpdatePlacement(moved, &error), error);
    scene.SyncGroveCollision();
    Require(scene.GroveCollisionBodyCount() == 2, "placement update changed body count");
    Require(!HitsAt(scene, {0.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "stale capsule remained at the placement's old position after update");
    Require(HitsAt(scene, {50.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "capsule was not recreated at the updated placement position");
    Require(HitsAt(scene, {20.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "unrelated placement body was lost after update");

    Require(scene.vegetation.RemovePlacement("q", &error), error);
    scene.SyncGroveCollision();
    Require(scene.GroveCollisionBodyCount() == 1, "placement removal did not remove its body");
    Require(!HitsAt(scene, {20.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "stale capsule remained after placement removal");
    Require(HitsAt(scene, {50.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "remaining placement body was removed with the deleted placement");

    Require(scene.vegetation.RemovePlacement("p", &error), error);
    scene.SyncGroveCollision();
    Require(scene.GroveCollisionBodyCount() == 0 && !HitsAt(scene, {50.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "removing the last placement left a stale capsule body");

    Require(scene.vegetation.AddPlacement(Place("p2", "tree.tree", {30.0, 0.0, 0.0}), &error), error);
    scene.SyncGroveCollision();
    Require(scene.GroveCollisionBodyCount() == 1 && HitsAt(scene, {30.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "new placement after removing all did not create its capsule");
    scene.ClearGroveCollision();
    Require(scene.GroveCollisionBodyCount() == 0 && !HitsAt(scene, {30.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "ClearGroveCollision did not destroy the static trunk bodies");
    scene.SyncGroveCollision();
    Require(scene.GroveCollisionBodyCount() == 1 && HitsAt(scene, {30.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "SyncGroveCollision did not rebuild bodies after ClearGroveCollision");

    scene.Clear();
    Require(scene.GroveCollisionBodyCount() == 0 && !HitsAt(scene, {30.0, 0.0, 10.0}, {0.0, 0.0, -10.0}),
            "Scene::Clear did not destroy stale static trunk bodies");
}

} // namespace

int main() {
    PhysicsServer physics;
    physics.Initialize();
    try {
        CheckBodyCountAndDisabledCollision(physics);
        CheckScaledVerticalCapsule(physics);
        CheckStaleBodiesUpdateRemoveAndClear(physics);
        physics.Cleanup();
        std::cout << "Grove static trunk collision count, orientation, scaling and lifecycle passed\n";
        return 0;
    } catch (const std::exception& error) {
        physics.Cleanup();
        std::cerr << "Grove collision test failed: " << error.what() << '\n';
        return 1;
    }
}

#include "Scene.hpp"
#include "servers/physics/PhysicsServer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>

#include <glm/gtc/quaternion.hpp>
#include <glm/trigonometric.hpp>

namespace Crescendo {
namespace {
    constexpr std::size_t MaxGroveCollisionBodies = 1024;
}

void Scene::SyncGroveCollision(PhysicsServer* physicsServer) {
    PhysicsServer* target = physicsServer ? physicsServer : physics;
    const bool enabled = vegetation.settings.enableCollision && vegetation.settings.enabled;
    const uint64_t revision = vegetation.Revision();

    if (target && target->bodyInterface && target == groveCollisionPhysics &&
        revision == groveCollisionRevision && enabled == groveCollisionEnabled) {
        return;
    }

    const auto destroyOwned = [&] {
        if (groveCollisionPhysics && groveCollisionPhysics->bodyInterface) {
            for (const uint32_t body : groveCollisionBodies) {
                if (body != 0) groveCollisionPhysics->DestroyCollider(body);
            }
        }
        groveCollisionBodies.clear();
    };

    if (!target || !target->bodyInterface || !enabled) {
        destroyOwned();
        if (target && target->bodyInterface && !enabled) {
            groveCollisionPhysics = target;
            groveCollisionRevision = revision;
            groveCollisionEnabled = false;
        } else {
            groveCollisionPhysics = nullptr;
            groveCollisionRevision = 0;
            groveCollisionEnabled = false;
        }
        return;
    }

    destroyOwned();
    const glm::quat rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    bool truncated = false;
    for (const auto& placement : vegetation.Placements()) {
        const auto* species = vegetation.FindSpecies(placement.species);
        if (!species || !species->prepared.collision) continue;
        if (groveCollisionBodies.size() >= MaxGroveCollisionBodies) {
            truncated = true;
            break;
        }
        const auto& capsule = *species->prepared.collision;
        const double scale = static_cast<double>(placement.scale);
        const double radius = capsule.radius * scale;
        const double height = capsule.height * scale;
        const glm::dvec3 center = placement.position + glm::dvec3(0.0, 0.0, height * 0.5);
        const float halfHeight = static_cast<float>(std::max(0.0, height * 0.5 - radius));
        const uint32_t body = target->CreateStaticCapsuleBody(
            center, halfHeight, static_cast<float>(radius), rotation, 0.0f);
        if (body != 0) groveCollisionBodies.push_back(body);
    }
    if (truncated) {
        std::cerr << "[Grove] Collision body limit (" << MaxGroveCollisionBodies
                  << ") reached; additional planted colliders were skipped.\n";
    }

    groveCollisionPhysics = target;
    groveCollisionRevision = revision;
    groveCollisionEnabled = true;
}

void Scene::ClearGroveCollision() {
    if (groveCollisionPhysics && groveCollisionPhysics->bodyInterface) {
        for (const uint32_t body : groveCollisionBodies) {
            if (body != 0) groveCollisionPhysics->DestroyCollider(body);
        }
    }
    groveCollisionBodies.clear();
    groveCollisionPhysics = nullptr;
    groveCollisionRevision = 0;
    groveCollisionEnabled = false;
}

std::size_t Scene::GroveCollisionBodyCount() const {
    return groveCollisionBodies.size();
}
}

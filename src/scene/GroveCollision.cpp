#include "Scene.hpp"
#include "servers/physics/PhysicsServer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <unordered_map>
#include <string>
#include <vector>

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

    const auto destroyEntry = [](PhysicsServer* physicsServer, GroveCollisionEntry& entry) {
        if (physicsServer && physicsServer->bodyInterface && entry.body != 0)
            physicsServer->DestroyCollider(entry.body);
        entry.body = 0;
    };
    const auto destroyAll = [&] {
        for (auto& entry : groveCollisionEntries) destroyEntry(groveCollisionPhysics, entry);
        groveCollisionEntries.clear();
    };

    if (target != groveCollisionPhysics) destroyAll();
    if (!target || !target->bodyInterface || !enabled) {
        destroyAll();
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

    struct Desired {
        std::string id;
        std::string species;
        glm::dvec3 position{0.0};
        glm::vec3 up{0.0f, 0.0f, 1.0f};
        float scale = 1.0f;
        const Grove::TrunkCapsule* capsule = nullptr;
    };
    std::vector<Desired> desired;
    desired.reserve(groveCollisionEntries.size());
    bool truncated = false;
    for (const auto& placement : vegetation.Placements()) {
        const auto* species = vegetation.FindSpecies(placement.species);
        if (!species || !species->prepared.collision) continue;
        if (desired.size() >= MaxGroveCollisionBodies) {
            truncated = true;
            break;
        }
        desired.push_back({placement.id, placement.species, placement.position,
            glm::length(placement.up) > 1e-6f ? glm::normalize(placement.up)
                : glm::vec3(0.0f, 0.0f, 1.0f),
            placement.scale, &*species->prepared.collision});
    }

    std::unordered_map<std::string, size_t> existingById;
    existingById.reserve(groveCollisionEntries.size());
    for (size_t i = 0; i < groveCollisionEntries.size(); ++i)
        existingById.emplace(groveCollisionEntries[i].id, i);
    std::vector<bool> keep(groveCollisionEntries.size(), false);
    std::vector<GroveCollisionEntry> next;
    next.reserve(desired.size());
    const auto alignZToUp = [](glm::vec3 up) {
        up = glm::normalize(up);
        const float cosine = std::clamp(up.z, -1.0f, 1.0f);
        if (cosine > 0.9999f) return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        if (cosine < -0.9999f)
            return glm::angleAxis(glm::pi<float>(), glm::vec3(1.0f, 0.0f, 0.0f));
        const glm::vec3 axis = glm::normalize(glm::cross(glm::vec3(0.0f, 0.0f, 1.0f), up));
        return glm::angleAxis(std::acos(cosine), axis);
    };
    const glm::quat zUpCapsule = glm::angleAxis(glm::radians(90.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    for (const auto& item : desired) {
        GroveCollisionEntry entry;
        entry.id = item.id;
        entry.species = item.species;
        entry.position = item.position;
        entry.scale = item.scale;
        const auto found = existingById.find(item.id);
        if (found != existingById.end()) {
            const size_t index = found->second;
            const auto& existing = groveCollisionEntries[index];
            if (!keep[index] && existing.species == item.species &&
                existing.position == item.position && existing.scale == item.scale) {
                entry.body = existing.body;
                keep[index] = true;
            }
        }
        if (entry.body == 0) {
            const double scale = static_cast<double>(item.scale);
            const double radius = item.capsule->radius * scale;
            const double height = item.capsule->height * scale;
            const glm::dvec3 center = item.position + glm::dvec3(0.0, 0.0, height * 0.5);
            const float halfHeight = static_cast<float>(std::max(0.0, height * 0.5 - radius));
            const glm::quat rotation = alignZToUp(item.up) * zUpCapsule;
            entry.body = target->CreateStaticCapsuleBody(
                center, halfHeight, static_cast<float>(radius), rotation, 0.0f);
        }
        if (entry.body != 0) next.push_back(std::move(entry));
    }
    for (size_t i = 0; i < groveCollisionEntries.size(); ++i) {
        if (!keep[i]) destroyEntry(target, groveCollisionEntries[i]);
    }
    if (truncated) {
        std::cerr << "[Grove] Collision body limit (" << MaxGroveCollisionBodies
                  << ") reached; additional planted colliders were skipped.\n";
    }
    groveCollisionEntries = std::move(next);
    groveCollisionPhysics = target;
    groveCollisionRevision = revision;
    groveCollisionEnabled = true;
}

void Scene::ClearGroveCollision() {
    if (groveCollisionPhysics && groveCollisionPhysics->bodyInterface) {
        for (const auto& entry : groveCollisionEntries) {
            if (entry.body != 0) groveCollisionPhysics->DestroyCollider(entry.body);
        }
    }
    groveCollisionEntries.clear();
    groveCollisionPhysics = nullptr;
    groveCollisionRevision = 0;
    groveCollisionEnabled = false;
}

std::size_t Scene::GroveCollisionBodyCount() const {
    return groveCollisionEntries.size();
}
}

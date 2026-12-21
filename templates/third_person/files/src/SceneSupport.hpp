#pragma once

#include <crescendo/BaseEntity.hpp>
#include <crescendo/IRenderer.hpp>
#include <crescendo/PhysicsServer.hpp>
#include <crescendo/Scene.hpp>
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

namespace GameTemplate {

struct IgnoreBodyFilter final : JPH::BodyFilter {
    explicit IgnoreBodyFilter(JPH::BodyID body) : ignored(body) {}
    bool ShouldCollide(const JPH::BodyID& id) const override { return id != ignored; }
    JPH::BodyID ignored;
};

inline std::vector<Vertex> UnitCubeVertices() {
    std::vector<Vertex> vertices;
    vertices.reserve(24);
    auto addFace = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d,
                       glm::vec3 normal, glm::vec3 tangent, glm::vec3 bitangent) {
        const glm::vec3 positions[4] = {a, b, c, d};
        const glm::vec2 uvs[4] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
        for (int i = 0; i < 4; ++i) {
            Vertex vertex{};
            vertex.pos = positions[i];
            vertex.color = glm::vec3(1.0f);
            vertex.normal = normal;
            vertex.texCoord = uvs[i];
            vertex.texCoord1 = glm::vec2(0.0f);
            vertex.tangent = tangent;
            vertex.bitangent = bitangent;
            vertex.lightmapUV = glm::vec2(0.0f);
            vertex.alpha = 1.0f;
            vertices.push_back(vertex);
        }
    };

    addFace({-0.5f, -0.5f, 0.5f}, {0.5f, -0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}, {-0.5f, 0.5f, 0.5f},
            {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
    addFace({-0.5f, -0.5f, -0.5f}, {-0.5f, 0.5f, -0.5f}, {0.5f, 0.5f, -0.5f}, {0.5f, -0.5f, -0.5f},
            {0.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
    addFace({0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}, {0.5f, -0.5f, 0.5f},
            {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
    addFace({-0.5f, -0.5f, -0.5f}, {-0.5f, -0.5f, 0.5f}, {-0.5f, 0.5f, 0.5f}, {-0.5f, 0.5f, -0.5f},
            {-1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
    addFace({-0.5f, 0.5f, -0.5f}, {-0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, -0.5f},
            {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
    addFace({-0.5f, -0.5f, -0.5f}, {0.5f, -0.5f, -0.5f}, {0.5f, -0.5f, 0.5f}, {-0.5f, -0.5f, 0.5f},
            {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});

    return vertices;
}

inline std::vector<uint32_t> UnitCubeIndices() {
    std::vector<uint32_t> indices;
    indices.reserve(36);
    for (uint32_t face = 0; face < 6; ++face) {
        const uint32_t base = face * 4;
        indices.push_back(base + 0);
        indices.push_back(base + 1);
        indices.push_back(base + 2);
        indices.push_back(base + 0);
        indices.push_back(base + 2);
        indices.push_back(base + 3);
    }
    return indices;
}

inline int CreateCubeMesh(Crescendo::IRenderer& renderer) {
    return renderer.setProceduralMesh(-1, UnitCubeVertices(), UnitCubeIndices());
}

inline void ReleaseMesh(Crescendo::IRenderer* renderer, int meshId) {
    if (renderer && meshId >= 0) {
        renderer->setProceduralMesh(meshId, {}, {});
    }
}

inline Crescendo::CBaseEntity* AddBox(Crescendo::Scene& scene,
                                      Crescendo::IRenderer& renderer,
                                      Crescendo::PhysicsServer* physics,
                                      int meshId,
                                      const char* name,
                                      const glm::vec3& center,
                                      const glm::vec3& size,
                                      const glm::vec3& color,
                                      bool dynamicBody,
                                      float roughness = 0.85f) {
    (void)renderer;
    Crescendo::CBaseEntity* entity = scene.CreateEntity(dynamicBody ? "prop_dynamic" : "prop_static");
    entity->targetName = name ? name : "";
    entity->origin = glm::dvec3(center);
    entity->angles = glm::vec3(0.0f);
    entity->scale = size;
    entity->modelIndex = meshId;
    entity->albedoColor = color;
    entity->roughness = roughness;
    entity->metallic = 0.0f;
    entity->emission = 0.0f;
    entity->normalStrength = 0.0f;
    entity->alpha = 1.0f;
    entity->alphaMode = Crescendo::CBaseEntity::AlphaMode::Opaque;
    entity->doubleSided = true;
    entity->visible = true;
    if (physics) {
        physics->CreateBox(entity->index, center, size, dynamicBody);
    }
    return entity;
}

inline JPH::BodyID FindBody(const Crescendo::PhysicsServer& physics, int entityIndex) {
    const auto found = physics.entityBodyMap.find(entityIndex);
    return found == physics.entityBodyMap.end() ? JPH::BodyID() : found->second;
}

inline glm::vec3 BodyPosition(const Crescendo::PhysicsServer& physics, JPH::BodyID body) {
    if (!physics.bodyInterface || body.IsInvalid()) return glm::vec3(0.0f);
    const JPH::Vec3 position = physics.bodyInterface->GetPosition(body);
    return glm::vec3(position.GetX(), position.GetY(), position.GetZ());
}

inline bool IsGrounded(const Crescendo::PhysicsServer& physics, JPH::BodyID body, float rayDistance) {
    if (!physics.physicsSystem || body.IsInvalid()) return false;
    const JPH::Vec3 position = physics.bodyInterface->GetPosition(body);
    const JPH::RRayCast ray(JPH::RVec3(position.GetX(), position.GetY(), position.GetZ()),
                            JPH::Vec3(0.0f, 0.0f, -rayDistance));
    JPH::RayCastResult hit;
    const IgnoreBodyFilter filter(body);
    return physics.physicsSystem->GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, filter);
}

inline void DriveBody(Crescendo::PhysicsServer& physics,
                      JPH::BodyID body,
                      const glm::vec3& horizontalVelocity,
                      float verticalVelocity,
                      bool keepVertical,
                      bool upright = true) {
    if (!physics.bodyInterface || body.IsInvalid()) return;
    JPH::BodyInterface* interface = physics.bodyInterface;
    JPH::Vec3 velocity = interface->GetLinearVelocity(body);
    velocity.SetX(horizontalVelocity.x);
    velocity.SetY(horizontalVelocity.y);
    if (!keepVertical) velocity.SetZ(verticalVelocity);
    interface->SetLinearVelocity(body, velocity);
    interface->SetAngularVelocity(body, JPH::Vec3::sZero());
    if (upright) interface->SetRotation(body, JPH::Quat::sIdentity(), JPH::EActivation::Activate);
    interface->ActivateBody(body);
}

inline void AddArena(Crescendo::Scene& scene,
                     Crescendo::IRenderer& renderer,
                     Crescendo::PhysicsServer& physics,
                     int meshId,
                     float halfSize,
                     float wallHeight = 3.0f) {
    AddBox(scene, renderer, &physics, meshId, "Ground", {0.0f, 0.0f, -0.5f},
           {halfSize * 2.0f, halfSize * 2.0f, 1.0f}, {0.24f, 0.29f, 0.28f}, false, 0.95f);
    const float wallThickness = 1.0f;
    const float wallZ = wallHeight * 0.5f;
    AddBox(scene, renderer, &physics, meshId, "ArenaWall_North", {0.0f, halfSize, wallZ},
           {halfSize * 2.0f, wallThickness, wallHeight}, {0.42f, 0.46f, 0.50f}, false);
    AddBox(scene, renderer, &physics, meshId, "ArenaWall_South", {0.0f, -halfSize, wallZ},
           {halfSize * 2.0f, wallThickness, wallHeight}, {0.42f, 0.46f, 0.50f}, false);
    AddBox(scene, renderer, &physics, meshId, "ArenaWall_East", {halfSize, 0.0f, wallZ},
           {wallThickness, halfSize * 2.0f, wallHeight}, {0.42f, 0.46f, 0.50f}, false);
    AddBox(scene, renderer, &physics, meshId, "ArenaWall_West", {-halfSize, 0.0f, wallZ},
           {wallThickness, halfSize * 2.0f, wallHeight}, {0.42f, 0.46f, 0.50f}, false);
}

} // namespace GameTemplate

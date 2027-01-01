#pragma once

#include <glm/vec3.hpp>
#include <vector>

namespace Crescendo {
    class CBaseEntity;
    class Component;
    class PhysicsServer;
    class Camera;
    class PlanetOrbitController;
    namespace Grove { struct ScatterRecipe; }
    namespace Voxel { class VoxelPlanetComponent; }

    void DrawPlanetCameraInspector(const Voxel::VoxelPlanetComponent& planet,
                                   PlanetOrbitController& controller, Camera& camera);
    void DrawPlanetSurfaceAndBiomeInspector(Voxel::VoxelPlanetComponent& planet);
    void DrawPlanetBiomeAssetInspector(Voxel::VoxelPlanetComponent& planet);
    void DrawPlanetScatterInspector(Voxel::VoxelPlanetComponent& planet,
                                    const std::vector<Grove::ScatterRecipe>& recipes);
    void TranslateEntityHierarchy(CBaseEntity& entity, const glm::dvec3& delta, PhysicsServer* physics);
    void SetEntityHierarchyRotationScale(CBaseEntity& entity, const glm::vec3& angles,
                                         glm::vec3 scale, PhysicsServer* physics);
    void DrawEntityTransformInspector(CBaseEntity& entity, PhysicsServer* physics, bool showScale);
    void DrawComponentInspector(Component& component, PhysicsServer* physics);
    void DrawMaterialInspector(CBaseEntity& material);
}

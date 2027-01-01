#pragma once
#include "deps/json/json.hpp"
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include <glm/glm.hpp>
#include <string>

namespace Crescendo {
    class CBaseEntity;
}

namespace Crescendo::PlanetSceneSerializer {
    constexpr int SceneSchemaVersion = PlanetSchemaVersion;

    nlohmann::json Serialize(const Voxel::VoxelPlanetComponent& component,
                             glm::dvec3 origin, glm::vec3 angles, glm::vec3 scale);
    bool Validate(const nlohmann::json& data, std::string* error = nullptr);
    bool Deserialize(const nlohmann::json& data, Voxel::VoxelPlanetComponent& component,
                     CBaseEntity& entity, std::string* error = nullptr);
}

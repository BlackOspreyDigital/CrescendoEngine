#pragma once

#include <crescendo/GroveVegetation.hpp>
#include "deps/json/json.hpp"
#include <string>

namespace Crescendo::GroveSceneSerializer {

// active VFS: parse the optional scene-level "Vegetation" node and load/prepare species.
bool Load(const nlohmann::json& sceneJson, Grove::Vegetation& vegetation, std::string* error = nullptr);

// candidate project root: validate structure and referenced .tree/glTF files without changing the active project.
bool Validate(const nlohmann::json& sceneJson, const std::string& projectRoot, std::string* error = nullptr);

// Returns the "Vegetation" node, or null JSON when the layer has no species/placements.
nlohmann::json Serialize(const Grove::Vegetation& vegetation, std::string* error = nullptr);
nlohmann::json SerializeScatterRecipe(const Grove::ScatterRecipe& recipe, std::string* error = nullptr);

} // namespace Crescendo::GroveSceneSerializer

#include "IO/SceneSerializer.hpp"
#include "IO/MaterialLibrary.hpp"
#include "IO/VirtualFileSystem.hpp"
#include "IO/GroveSceneSerializer.hpp"
#include "IO/PlanetSceneSerializer.hpp"
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include "scene/components/RoadSplineComponent.hpp"
#include "scene/components/TerrainComponent.hpp"
#include "deps/json/json.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <unordered_map>
#include <utility>

using json = nlohmann::json;

namespace Crescendo {
    namespace {
        std::string canonicalReference(const std::string& reference, const char* field, const char* owner, bool& valid) {
            if (reference.empty()) return {};
            std::string error;
            const std::string canonical = VirtualFileSystem::Get().CanonicalProjectReference(reference, &error);
            if (canonical.empty()) {
                std::cerr << "[Serializer] Invalid " << field << " '" << reference << "' on '"
                    << (owner ? owner : "") << "': " << error << '\n';
                valid = false;
            }
            return canonical;
        }

        bool writeSceneFile(const std::string& filepath, const std::string& contents) {
            auto& vfs = VirtualFileSystem::Get();
            if (filepath.find("://") != std::string::npos)
                return vfs.WriteFile(filepath, contents.data(), contents.size());
            const std::string projectUri = vfs.CanonicalProjectReference(filepath);
            if (!projectUri.empty())
                return vfs.WriteFile(projectUri, contents.data(), contents.size());
            const auto external = VirtualFileSystem::ResolveExternalPath(filepath);
            if (external.empty()) return false;
            std::ofstream file(external, std::ios::binary | std::ios::trunc);
            if (!file.is_open()) return false;
            file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
            return file.good();
        }
    }

    bool SceneSerializer::Serialize(const std::string& filepath) {
        json outData;
        outData["SceneName"] = m_Scene->name;
        const auto& env = m_Scene->environment;
        outData["Environment"]["Fog"] = {
            {"Enabled", env.enableFog},
            {"Color", {env.fogColor.r, env.fogColor.g, env.fogColor.b}},
            {"Density", env.fogColor.a},
            {"Falloff", env.fogParams.x},
            {"MaxOpacity", env.fogParams.y},
            {"StartDistance", env.fogParams.z},
            {"Height", env.fogParams.w}
        };

        outData["Environment"]["Clouds"] = {
            {"Enabled", env.enableSkyClouds},
            {"ScrollSpeed", env.skyCloudSpeed},
            {"Type", static_cast<int>(env.skyCloudType)},
            {"Coverage", env.skyCloudControls.coverage},
            {"Opacity", env.skyCloudControls.opacity},
            {"Size", env.skyCloudControls.size},
            {"Height", env.skyCloudControls.height},
            {"HeightOffset", env.skyCloudControls.heightOffset},
            {"WindHeading", env.skyCloudControls.windHeading},
            {"RainIntensity", env.rainIntensity}
        };
        outData["Environment"]["TimeOfDay"] = {
            {"Enabled", env.enableTimeOfDay},
            {"Hours", env.timeOfDayHours}
        };
        outData["Environment"]["PrimaryPlanet"] = {
            {"Id", env.primaryPlanetId}
        };
        outData["Environment"]["StarMap"] = {
            {"Enabled", env.enableStarMap},
            {"Intensity", env.starMapIntensity}
        };
        std::string vegetationError;
        const auto vegetationJson = GroveSceneSerializer::Serialize(m_Scene->vegetation, &vegetationError);
        if (!vegetationError.empty()) {
            std::cerr << "[Serializer] " << vegetationError << '\n';
            return false;
        }
        if (!vegetationJson.is_null()) outData["Vegetation"] = vegetationJson;

        std::unordered_map<const CBaseEntity*, size_t> recordIndices;
        size_t recordIndex = 0;
        for (const auto* ent : m_Scene->entities) {
            if (ent) recordIndices.emplace(ent, recordIndex++);
        }
        auto& entitiesArray = outData["Entities"] = json::array();

        for (auto* ent : m_Scene->entities) {
            if (!ent) continue;

            json entityJson;
            entityJson["TargetName"]                    = ent->targetName;
            entityJson["ClassName"]                     = ent->className;
            bool referencesValid = true;
            const std::string modelPath = canonicalReference(ent->modelPath, "ModelPath", ent->targetName.c_str(), referencesValid);
            if (!referencesValid) return false;
            const std::string vfxPath = canonicalReference(ent->vfxPath, "VfxPath", ent->targetName.c_str(), referencesValid);
            if (!referencesValid) return false;
            if (!modelPath.empty() && ent->modelMesh >= 0 && ent->modelPrimitive >= 0) {
                entityJson["ModelPath"] = modelPath;
                entityJson["Mesh"] = ent->modelMesh;
                entityJson["Primitive"] = ent->modelPrimitive;
            }
            if (!vfxPath.empty()) entityJson["VfxPath"] = vfxPath;
            const auto parent = recordIndices.find(ent->moveParent);
            if (parent != recordIndices.end()) entityJson["Parent"] = parent->second;

            // Transform
            entityJson["Transform"]["Position"]         = { ent->origin.x, ent->origin.y, ent->origin.z };
            entityJson["Transform"]["Rotation"]         = { ent->angles.x, ent->angles.y, ent->angles.z };
            entityJson["Transform"]["Scale"]            = { ent->scale.x, ent->scale.y, ent->scale.z };

            std::string materialError;
            if (!WriteMaterial(entityJson, *ent, &materialError)) {
                std::cerr << "[Serializer] " << materialError << " on '" << ent->targetName << "'\n";
                return false;
            }

            if (ent->className == "light_spot") {
                entityJson["SpotLight"] = {
                    {"Range", ent->spotLight.range},
                    {"InnerCone", ent->spotLight.innerCone},
                    {"OuterCone", ent->spotLight.outerCone}
                };
            } else if (ent->className == "light_area_rect") {
                entityJson["AreaLightCastsShadow"] = ent->areaLightCastsShadow;
                if (ent->areaLightRange > 0.0f) entityJson["AreaLightRange"] = ent->areaLightRange;
            } else if (ent->className == "light_probe") {
                const auto& probe = ent->ambientProbe;
                entityJson["AmbientProbe"] = {
                    {"Enabled", probe.enabled}, {"Intensity", probe.intensity},
                    {"SkyReflection", probe.skyReflection}, {"BlendDistance", probe.blendDistance},
                    {"WeatherShelter", probe.weatherShelter}
                };
            }

            if (ent->roadTerrain) entityJson["RoadTerrain"] = true;
            if (const auto* planet = ent->GetComponent<Crescendo::Voxel::VoxelPlanetComponent>()) {
                entityJson["Planet"] = PlanetSceneSerializer::Serialize(
                    *planet, ent->origin, ent->angles, ent->scale);
            }
            if (const auto* terrain = ent->GetComponent<TerrainComponent>()) {
                const auto& field = terrain->Data();
                auto changes = json::array();
                for (size_t i = 0; i < field.heights.size(); ++i) {
                    if (field.heights[i] != 0.0f) changes.push_back({i, field.heights[i]});
                }
                entityJson["Heightfield"] = {
                    {"Size", {field.size.x, field.size.y}},
                    {"Cells", {field.cells.x, field.cells.y}},
                    {"Heights", std::move(changes)}
                };
                if (ent->emissiveRadiance != glm::vec3(0.0f)) {
                    const auto& rgb = ent->emissiveRadiance;
                    entityJson["Heightfield"]["EmissiveRadiance"] = {rgb.r, rgb.g, rgb.b};
                }
                auto weights = json::array();
                for (size_t i = 0; i < field.surfaceWeights.size(); ++i) {
                    const auto w = field.surfaceWeights[i];
                    if (w != glm::vec2(0.0f)) weights.push_back({i, w.x, w.y});
                }
                const std::string grassTexture = canonicalReference(field.grassTexture, "GrassTexture", ent->targetName.c_str(), referencesValid);
                const std::string dirtTexture = canonicalReference(field.dirtTexture, "DirtTexture", ent->targetName.c_str(), referencesValid);
                if (!referencesValid) return false;
                entityJson["Heightfield"]["Surface"] = {
                    {"GrassTexture", grassTexture}, {"GrassTileMeters", field.grassTileMeters},
                    {"DirtTexture", dirtTexture}, {"DirtTileMeters", field.dirtTileMeters},
                    {"Weights", std::move(weights)}
                };
                if (field.surfaceAnchor) {
                    const auto anchor = *field.surfaceAnchor;
                    entityJson["Heightfield"]["Surface"]["Anchor"] = {anchor.x, anchor.y};
                }
            }
            if (const auto* spline = ent->GetComponent<RoadSplineComponent>()) {
                const auto& road = spline->Settings();
                auto points = json::array();
                for (const auto& point : road.points) {
                    const auto& p = point.position;
                    auto entry = json::array({p.x, p.y, p.z});
                    if (point.bankDegrees != 0.0) entry.push_back(point.bankDegrees);
                    points.push_back(std::move(entry));
                }
                const std::string asphalt = canonicalReference(road.asphalt, "Asphalt", ent->targetName.c_str(), referencesValid);
                if (!referencesValid) return false;
                entityJson["RoadSpline"] = {
                    {"Points", std::move(points)}, {"Width", road.width},
                    {"MetersPerTile", road.metersPerTile}, {"Asphalt", asphalt},
                    {"EdgeLines", road.edgeLines}, {"CornerCurbs", road.cornerCurbs},
                    {"ClosedLoop", road.closedLoop}, {"StartFinish", road.startFinish}, {"TurnBarriers", road.turnBarriers},
                    {"TurnBarrierOffset", road.turnBarrierOffset}
                };
                if (!road.lights.model.empty()) {
                    const auto& lights = road.lights;
                    const auto model = canonicalReference(lights.model, "RoadSpline.Lights.Model",
                        ent->targetName.c_str(), referencesValid);
                    if (!referencesValid) return false;
                    entityJson["RoadSpline"]["Lights"] = {
                        {"Model", model}, {"Spacing", lights.spacing}, {"Setback", lights.setback},
                        {"Height", lights.height}, {"ModelYaw", lights.modelYaw}, {"Intensity", lights.intensity}
                    };
                }
            }

            entitiesArray.push_back(std::move(entityJson));
        }

        // Write to file with pretty-printing (4 spaces)
        if (writeSceneFile(filepath, outData.dump(4))) {
            std::cout << "[Serializer] Successfully saved scene to " << filepath << std::endl;
            return true;
        }

        std::cerr << "[Serializer] Failed to open " << filepath << " for writing!" << std::endl;
        return false;
    }
}

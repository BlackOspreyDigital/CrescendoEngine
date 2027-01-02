#include "SceneSerializer.hpp"
#include "scene/Scene.hpp"
#include "scene/TerrainTiles.hpp"
#include "modules/gltf/AssetLoader.hpp"
#include "scene/components/TransformComponent.hpp"
#include "scene/components/MeshRendererComponent.hpp"
#include "scene/components/RoadSplineComponent.hpp"
#include "scene/components/TerrainComponent.hpp"
#include "IO/MaterialLibrary.hpp"
#include "IO/GroveSceneSerializer.hpp"
#include "IO/PlanetSceneSerializer.hpp"
#include "IO/VirtualFileSystem.hpp"
#include "modules/voxel/VoxelGenerator.hpp"
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include "servers/physics/PhysicsServer.hpp"
#include <crescendo/FluxAsset.hpp>
#include "deps/json/json.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <unordered_map>

using json = nlohmann::json;

namespace Crescendo {
    namespace {
        bool readPhysicalSceneFile(const std::filesystem::path& path, std::string& contents) {
            std::ifstream file(path, std::ios::binary);
            if (!file.is_open()) return false;
            contents.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
            return true;
        }

        bool readSceneFile(const std::string& filepath, std::string& contents) {
            auto& vfs = VirtualFileSystem::Get();
            if (filepath.find("://") != std::string::npos) {
                const auto bytes = vfs.ReadFile(filepath);
                if (bytes.empty()) return false;
                contents.assign(bytes.begin(), bytes.end());
                return true;
            }
            const std::string projectUri = vfs.CanonicalProjectReference(filepath);
            if (!projectUri.empty()) {
                const auto bytes = vfs.ReadFile(projectUri);
                if (bytes.empty()) return false;
                contents.assign(bytes.begin(), bytes.end());
                return true;
            }
            const auto external = VirtualFileSystem::ResolveExternalPath(filepath);
            return !external.empty() && readPhysicalSceneFile(external, contents);
        }
    }

    SceneSerializer::SceneSerializer(Scene* scene, IRenderer* renderer) 
        : m_Scene(scene), m_Renderer(renderer) {
    }

    bool SceneSerializer::ValidateFile(const std::string& filepath, std::string* error) {
        auto fail = [&](const std::string& message) {
            if (error) *error = message;
            return false;
        };
        std::string contents;
        if (!readSceneFile(filepath, contents)) return fail("Could not open scene file: " + filepath);
        json inData;
        try {
            inData = json::parse(contents);
        } catch (const json::exception& exception) {
            return fail("Invalid scene JSON: " + std::string(exception.what()));
        }
        if (!inData.contains("Entities") || !inData.at("Entities").is_array())
            return fail("Scene file has no Entities array: " + filepath);
        if (error) error->clear();
        return true;
    }

    bool SceneSerializer::ValidateProjectFile(const std::string& filepath, const std::string& projectRoot,
        std::string* error) {
        auto fail = [&](const std::string& message) {
            if (error) *error = message;
            return false;
        };
        const std::string canonicalRoot = VirtualFileSystem::CanonicalizeProjectRoot(projectRoot);
        if (canonicalRoot.empty()) return fail("Candidate project root is not a valid directory: " + projectRoot);
        std::error_code directoryError;
        if (!std::filesystem::is_directory(canonicalRoot, directoryError))
            return fail("Candidate project root is not a directory: " + projectRoot);

        std::string sceneError;
        const auto scene = VirtualFileSystem::ResolveProjectReferenceForRoot(canonicalRoot, filepath, &sceneError);
        if (!scene) return fail("Could not resolve scene file in candidate project: " + sceneError);
        std::error_code sceneFileError;
        if (!std::filesystem::is_regular_file(scene.physicalPath, sceneFileError))
            return fail("Scene file does not exist or is not readable: " + scene.physicalPath.string());

        std::string contents;
        if (!readPhysicalSceneFile(scene.physicalPath, contents))
            return fail("Could not open scene file: " + scene.physicalPath.string());
        json inData;
        try {
            inData = json::parse(contents);
        } catch (const json::exception& exception) {
            return fail("Invalid scene JSON: " + std::string(exception.what()));
        }
        if (!inData.contains("Entities") || !inData.at("Entities").is_array())
            return fail("Scene file has no Entities array: " + scene.physicalPath.string());

        const auto validateReference = [&](const std::string& raw, const char* field,
                                           const std::string& owner, bool required) {
            if (raw.empty()) return true;
            std::string referenceError;
            const auto resolved = VirtualFileSystem::ResolveProjectReferenceForRoot(canonicalRoot, raw, &referenceError);
            if (!resolved) {
                return fail(std::string("Invalid ") + field + " '" + raw + "' on '" + owner + "': " + referenceError);
            }
            if (required) {
                std::error_code fileError;
                if (!std::filesystem::is_regular_file(resolved.physicalPath, fileError)) {
                    return fail(std::string("Required ") + field + " is missing on '" + owner + "': " + raw);
                }
            }
            return true;
        };

        const auto validateVfxAsset = [&](const std::string& raw, const std::string& owner) {
            if (raw.empty()) return true;
            if (!validateReference(raw, "VfxPath", owner, true)) return false;
            std::string referenceError;
            const auto resolved = VirtualFileSystem::ResolveProjectReferenceForRoot(canonicalRoot, raw, &referenceError);
            if (!resolved)
                return fail("Invalid VfxPath '" + raw + "' on '" + owner + "': " + referenceError);
            std::error_code sizeError;
            const auto size = std::filesystem::file_size(resolved.physicalPath, sizeError);
            if (sizeError || size > Flux::MaxVfxFileBytes)
                return fail("Invalid VfxPath '" + raw + "' on '" + owner + "': asset is unreadable or exceeds the size limit");
            std::string contents;
            if (!readPhysicalSceneFile(resolved.physicalPath, contents))
                return fail("Could not open VfxPath asset '" + raw + "' on '" + owner + "'");
            const auto parsed = Flux::Asset::Parse(contents);
            if (!parsed || !parsed.asset)
                return fail("Invalid VfxPath asset '" + raw + "' on '" + owner + "': " + parsed.error);
            for (const auto& material : parsed.asset->materials) {
                if (material.kind != Flux::AssetMaterialKind::Texture) continue;
                std::string textureError;
                const auto texture = VirtualFileSystem::ResolveProjectReferenceForRoot(
                    canonicalRoot, material.texture, &textureError);
                if (!texture)
                    return fail("Invalid texture '" + material.texture + "' in VfxPath asset '" + raw +
                                "' on '" + owner + "': " + textureError);
                std::error_code textureFileError;
                if (!std::filesystem::is_regular_file(texture.physicalPath, textureFileError))
                    return fail("Required texture '" + material.texture + "' is missing in VfxPath asset '" + raw +
                                "' on '" + owner + "'");
            }
            return true;
        };

        for (const auto& item : inData.at("Entities")) {
            // Preserve existing post-teardown handling for structurally invalid
            // entity records; preflight here is limited to serialized references.
            if (!item.is_object()) continue;
            const std::string owner = item.value("TargetName", std::string("<unnamed>"));

            if (item.contains("ModelPath")) {
                if (!item.at("ModelPath").is_string())
                    return fail("Malformed ModelPath on '" + owner + "'");
                if (!validateReference(item.at("ModelPath").get<std::string>(), "ModelPath", owner, true))
                    return false;
            }
            if (item.contains("VfxPath")) {
                if (!item.at("VfxPath").is_string())
                    return fail("Malformed VfxPath on '" + owner + "'");
                if (!validateVfxAsset(item.at("VfxPath").get<std::string>(), owner))
                    return false;
            }
            if (const auto planet = item.find("Planet"); planet != item.end()) {
                std::string planetError;
                if (!PlanetSceneSerializer::Validate(*planet, &planetError))
                    return fail("Invalid Planet on '" + owner + "': " + planetError);
            }

            const auto material = item.find("Material");
            if (material != item.end() && material->is_object()) {
                if (const auto overrides = material->find("TextureOverrides");
                    overrides != material->end() && overrides->is_object()) {
                    for (const auto& [key, value] : overrides->items()) {
                        if (!value.is_string()) continue;
                        // Missing override files intentionally fall back to the
                        // imported binding; invalid/escaping references are rejected.
                        if (!validateReference(value.get<std::string>(), key.c_str(), owner, false))
                            return false;
                    }
                }
                if (const auto source = material->find("TextureSource");
                    source != material->end() && source->is_object()) {
                    const auto modelPath = source->find("ModelPath");
                    if (modelPath == source->end() || !modelPath->is_string() || modelPath->get_ref<const std::string&>().empty()) {
                        return fail("Material TextureSource has no ModelPath on '" + owner + "'");
                    }
                    if (!validateReference(modelPath->get<std::string>(), "TextureSource.ModelPath", owner, true))
                        return false;
                }
            }

            const auto heightfield = item.find("Heightfield");
            if (heightfield != item.end() && heightfield->is_object()) {
                const auto surface = heightfield->find("Surface");
                if (surface != heightfield->end() && surface->is_object()) {
                    for (const char* key : {"GrassTexture", "DirtTexture"}) {
                        const auto layer = surface->find(key);
                        if (layer == surface->end() || !layer->is_string()) continue;
                        // Terrain textures degrade to untextured layers when absent.
                        if (!validateReference(layer->get<std::string>(), key, owner, false)) return false;
                    }
                }
            }

            const auto road = item.find("RoadSpline");
            if (road != item.end() && road->is_object()) {
                const auto asphalt = road->find("Asphalt");
                if (asphalt != road->end() && asphalt->is_string()) {
                    // Missing asphalt texture falls back to an untextured road.
                    if (!validateReference(asphalt->get<std::string>(), "Asphalt", owner, false)) return false;
                }
                if (const auto lighting = road->find("Lights"); lighting != road->end()) {
                    if (!lighting->is_object())
                        return fail("Malformed RoadSpline.Lights on '" + owner + "'");
                    const auto model = lighting->find("Model");
                    if (model == lighting->end() || !model->is_string() || model->get_ref<const std::string&>().empty())
                        return fail("RoadSpline.Lights has no Model on '" + owner + "'");
                    if (!validateReference(model->get_ref<const std::string&>(), "RoadSpline.Lights.Model", owner, true))
                        return false;
                }
            }
        }

        if (!GroveSceneSerializer::Validate(inData, canonicalRoot, error)) return false;
        if (error) error->clear();
        return true;
    }

    bool SceneSerializer::Deserialize(const std::string &filepath) {
        std::string contents;
        if (!readSceneFile(filepath, contents)) {
            std::cerr << "[Serializer] Failed to open " << filepath << " for reading!" << std::endl;
            return false;
        }

        json inData;
        EnvironmentSettings savedEnvironment;
        try {
            inData = json::parse(contents);
            if (const auto env = inData.find("Environment"); env != inData.end()) {
                if (const auto fog = env->find("Fog"); fog != env->end()) {
                    savedEnvironment.enableFog = fog->value("Enabled", savedEnvironment.enableFog);
                    if (const auto color = fog->find("Color"); color != fog->end()) {
                        savedEnvironment.fogColor.r = color->at(0).get<float>();
                        savedEnvironment.fogColor.g = color->at(1).get<float>();
                        savedEnvironment.fogColor.b = color->at(2).get<float>();
                    }
                    savedEnvironment.fogColor.a = fog->value("Density", savedEnvironment.fogColor.a);
                    savedEnvironment.fogParams.x = fog->value("Falloff", savedEnvironment.fogParams.x);
                    savedEnvironment.fogParams.y = fog->value("MaxOpacity", savedEnvironment.fogParams.y);
                    savedEnvironment.fogParams.z = fog->value("StartDistance", savedEnvironment.fogParams.z);
                    savedEnvironment.fogParams.w = fog->value("Height", savedEnvironment.fogParams.w);
                }
                if (const auto clouds = env->find("Clouds"); clouds != env->end()) {
                    savedEnvironment.enableSkyClouds = clouds->value("Enabled", savedEnvironment.enableSkyClouds);
                    savedEnvironment.skyCloudSpeed = std::clamp(
                        clouds->value("ScrollSpeed", savedEnvironment.skyCloudSpeed), 0.0f, 40.0f);
                    savedEnvironment.skyCloudType = static_cast<SkyCloudType>(std::clamp(
                        clouds->value("Type", 0), 0, static_cast<int>(SkyCloudType::Storm)));
                    auto& controls = savedEnvironment.skyCloudControls;
                    controls.coverage = std::clamp(clouds->value("Coverage", controls.coverage), 0.0f, SkyCloudControls::maxCoverage);
                    controls.opacity = std::clamp(clouds->value("Opacity", controls.opacity), 0.0f, 1.0f);
                    controls.size = std::clamp(clouds->value("Size", controls.size), SkyCloudControls::minSize, SkyCloudControls::maxSize);
                    controls.height = std::clamp(clouds->value("Height", controls.height),
                        SkyCloudControls::minCloudHeight, SkyCloudControls::maxCloudHeight);
                    controls.heightOffset = std::clamp(clouds->value("HeightOffset", controls.heightOffset),
                        SkyCloudControls::minHeightOffset, SkyCloudControls::maxHeightOffset);
                    controls.windHeading = std::clamp(clouds->value("WindHeading", controls.windHeading), 0.0f, SkyCloudControls::fullTurn);
                    savedEnvironment.rainIntensity = std::clamp(
                        clouds->value("RainIntensity", savedEnvironment.rainIntensity), 0.0f, 1.0f);
                }
                if (const auto clock = env->find("TimeOfDay"); clock != env->end()) {
                    savedEnvironment.enableTimeOfDay = clock->value("Enabled", savedEnvironment.enableTimeOfDay);
                    savedEnvironment.timeOfDayHours = std::clamp(clock->value("Hours", savedEnvironment.timeOfDayHours), 0.0f, 24.0f);
                }
                if (const auto primary = env->find("PrimaryPlanet"); primary != env->end() && primary->is_object()) {
                    savedEnvironment.primaryPlanetId = primary->value("Id", savedEnvironment.primaryPlanetId);
                }
                if (const auto stars = env->find("StarMap"); stars != env->end()) {
                    savedEnvironment.enableStarMap = stars->value("Enabled", savedEnvironment.enableStarMap);
                    savedEnvironment.starMapIntensity = std::clamp(
                        stars->value("Intensity", savedEnvironment.starMapIntensity), 0.0f, 5.0f);
                }
            }
        } catch (const json::exception& e) {
            std::cerr << "[Serializer] Invalid scene JSON: " << e.what() << '\n';
            return false;
        }

        const auto entities = inData.find("Entities");
        if (entities == inData.end() || !entities->is_array()) {
            std::cerr << "[Serializer] No entity list in " << filepath << '\n';
            return false;
        }

        if (m_Scene->physics)
            m_Scene->physics->ClearEntityBodies();
        m_Scene->Clear();
        m_Scene->name = inData.value("SceneName", m_Scene->name);
        // Missing environment sections default per scene rather than inheriting the last map's settings.
        auto& env = m_Scene->environment;
        env.enableFog = savedEnvironment.enableFog;
        env.fogColor = savedEnvironment.fogColor;
        env.fogParams = savedEnvironment.fogParams;
        env.skyColor = savedEnvironment.skyColor;
        env.groundColor = savedEnvironment.groundColor;
        env.enableSkyClouds = savedEnvironment.enableSkyClouds;
        env.skyCloudSpeed = savedEnvironment.skyCloudSpeed;
        env.skyCloudType = savedEnvironment.skyCloudType;
        env.skyCloudControls = savedEnvironment.skyCloudControls;
        env.rainIntensity = savedEnvironment.rainIntensity;
        env.enableTimeOfDay = savedEnvironment.enableTimeOfDay;
        env.timeOfDayHours = savedEnvironment.timeOfDayHours;
        env.primaryPlanetId = savedEnvironment.primaryPlanetId;
        env.enableStarMap = savedEnvironment.enableStarMap;
        env.starMapIntensity = savedEnvironment.starMapIntensity;

        std::vector<CBaseEntity *> records(entities->size());
        std::unordered_map<std::string, std::vector<CBaseEntity *>> assets;
        size_t missingSources = 0;
        bool restored = true;
        std::string vegetationError;
        if (!GroveSceneSerializer::Load(inData, m_Scene->vegetation, &vegetationError)) {
            std::cerr << "[Serializer] Vegetation: " << vegetationError << '\n';
            restored = false;
        }

        // Create the saved entities and set their absolute transforms before baking colliders.
        for (size_t i = 0; i < records.size(); ++i) {
            const auto &item = (*entities)[i];
            const auto className = item.value("ClassName", "prop_static");
            std::string vfxPath = item.value("VfxPath", "");
            if (!vfxPath.empty()) {
                std::string referenceError;
                const std::string canonical = VirtualFileSystem::Get().CanonicalProjectReference(vfxPath, &referenceError);
                if (canonical.empty()) {
                    std::cerr << "[Serializer] Invalid VfxPath '" << vfxPath << "' on '"
                              << item.value("TargetName", "") << "': " << referenceError << '\n';
                    restored = false;
                }
                vfxPath = canonical;
            }
            std::string modelPath = item.value("ModelPath", "");
            if (!modelPath.empty()) {
                std::string referenceError;
                const std::string canonical = VirtualFileSystem::Get().CanonicalProjectReference(modelPath, &referenceError);
                if (canonical.empty()) {
                    std::cerr << "[Serializer] Invalid ModelPath '" << modelPath << "' on '"
                        << item.value("TargetName", "") << "': " << referenceError << '\n';
                    restored = false;
                }
                modelPath = canonical;
            }
            const bool hasPrimitive = !modelPath.empty() && item.contains("Mesh") && item.contains("Primitive");
            CBaseEntity *ent = nullptr;

            if (!modelPath.empty() && !hasPrimitive) {
                // Legacy model records store absolute Euler angles, including any manual axis correction.
                const auto transform = item.find("Transform");
                const bool storedRotation = transform != item.end() && transform->contains("Rotation");
                const auto orientation =
                    storedRotation ? AssetLoader::GltfOrientation::AsAuthored : AssetLoader::GltfOrientation::ZUp;
                const auto priorCount = m_Scene->entities.size();
                AssetLoader::loadModel(m_Renderer, modelPath, m_Scene, orientation);
                for (size_t i = m_Scene->entities.size(); i > priorCount; --i) {
                    auto *imported = m_Scene->entities[i - 1];
                    if (imported->className != "light_point") {
                        ent = imported;
                        break;
                    }
                }
            } else {
                ent = m_Scene->CreateEntity(className);
                if (hasPrimitive) {
                    ent->modelPath = modelPath;
                    ent->modelMesh = item.value("Mesh", -1);
                    ent->modelPrimitive = item.value("Primitive", -1);
                    ent->AddComponent<TransformComponent>();
                    ent->AddComponent<MeshRendererComponent>();
                    assets[modelPath].push_back(ent);
                } else if (item.value("ModelIndex", -1) >= 0) {
                    ++missingSources;
                }
            }

            records[i] = ent;
            if (!ent) {
                restored = false;
                continue;
            }

            ent->targetName = item.value("TargetName", "Unnamed Entity");
            ent->vfxPath = vfxPath;
            if (item.contains("Transform")) {
                auto &t = item["Transform"];
                if (t.contains("Position") && t["Position"].is_array()) {
                    ent->origin = glm::dvec3(t["Position"][0], t["Position"][1], t["Position"][2]);
                }
                if (t.contains("Rotation") && t["Rotation"].is_array()) {
                    ent->angles = glm::vec3(t["Rotation"][0], t["Rotation"][1], t["Rotation"][2]);
                }
                if (t.contains("Scale") && t["Scale"].is_array()) {
                    ent->scale = glm::vec3(t["Scale"][0], t["Scale"][1], t["Scale"][2]);
                }
            }

            if (m_Scene->physics && !hasPrimitive && !modelPath.empty()) {
                m_Scene->physics->ResetBody(ent->index, ent->origin, ent->angles);
            }
        }

        for (const auto &asset : assets) {
            if (!AssetLoader::restoreModel(m_Renderer, asset.first, m_Scene, asset.second))
                restored = false;
        }

        // Apply overrides after the source material and its textures have been bound.
        for (size_t i = 0; i < records.size(); ++i) {
            auto *ent = records[i];
            if (!ent)
                continue;
            const auto &item = (*entities)[i];
            const size_t parent = item.value("Parent", records.size());
            if (parent < records.size() && records[parent]) {
                auto* ancestor = records[parent];
                while (ancestor && ancestor != ent) ancestor = ancestor->moveParent;
                if (!ancestor && ent->moveParent != records[parent]) {
                    if (ent->moveParent) {
                        auto& siblings = ent->moveParent->children;
                        siblings.erase(std::remove(siblings.begin(), siblings.end(), ent), siblings.end());
                    }
                    ent->moveParent = records[parent];
                    ent->moveParent->children.push_back(ent);
                }
            }

            if (!RestoreMaterial(item, *ent, *m_Renderer)) restored = false;

            if (ent->className == "env_sky") {
                const auto material = item.find("Material");
                const bool hasMaterial = material != item.end() && material->is_object();
                if (!hasMaterial || !material->contains("Albedo"))
                    ent->albedoColor = m_Scene->environment.skyColor;
                const auto volume = item.find("Volume");
                if (volume == item.end() || !volume->is_object() ||
                    !volume->contains("AttColor"))
                    ent->attenuationColor = m_Scene->environment.groundColor;
            }

            if (const auto planetData = item.find("Planet"); planetData != item.end()) {
                try {
                    if (!ent->HasComponent<TransformComponent>())
                        ent->AddComponent<TransformComponent>();
                    if (!ent->HasComponent<MeshRendererComponent>())
                        ent->AddComponent<MeshRendererComponent>();
                    auto* planet = ent->AddComponent<Crescendo::Voxel::VoxelPlanetComponent>();
                    std::string planetError;
                    if (!PlanetSceneSerializer::Deserialize(*planetData, *planet, *ent, &planetError)) {
                        std::cerr << "[Serializer] Invalid planet '" << ent->targetName << "': "
                                  << planetError << '\n';
                        restored = false;
                    } else if (m_Renderer) {
                        const auto mesh = Voxel::VoxelGenerator::GeneratePlanetMesh(
                            planet->settings, planet->previewResolution);
                        planet->diagnostics.generatorVersion = mesh.generatorVersion;
                        planet->diagnostics.rings = mesh.rings;
                        planet->diagnostics.sectors = mesh.sectors;
                        planet->diagnostics.gridResolution = mesh.gridResolution;
                        planet->diagnostics.seed = mesh.seed;
                        planet->diagnostics.evaluatedCells = mesh.evaluatedCells;
                        planet->diagnostics.chunkCount = mesh.chunkCount;
                        planet->diagnostics.vertexCount = static_cast<uint32_t>(mesh.vertices.size());
                        planet->diagnostics.indexCount = static_cast<uint32_t>(mesh.indices.size());
                        planet->diagnostics.triangleCount = mesh.triangleCount;
                        planet->diagnostics.skippedDegenerateTriangles = mesh.skippedDegenerateTriangles;
                        planet->diagnostics.normalFallbacks = mesh.normalFallbacks;
                        planet->diagnostics.nonFiniteNormals = mesh.nonFiniteNormals;
                        ent->modelIndex = m_Renderer->acquireMesh("PROCEDURAL", "VoxelPlanet",
                            mesh.vertices, mesh.indices);
                    }
                } catch (const json::exception& error) {
                    std::cerr << "[Serializer] Invalid planet '" << ent->targetName << "': "
                              << error.what() << '\n';
                    restored = false;
                }
            }

            if (ent->className == "light_spot") {
                const auto spot = item.find("SpotLight");
                if (spot != item.end() && spot->is_object()) {
                    auto &settings = ent->spotLight;
                    settings.range = std::max(SpotLightSettings::minRange, spot->value("Range", settings.range));
                    settings.outerCone =
                        std::clamp(spot->value("OuterCone", settings.outerCone), SpotLightSettings::minOuterCone,
                                   SpotLightSettings::maxOuterCone);
                    settings.innerCone =
                        std::clamp(spot->value("InnerCone", settings.innerCone), 0.0f, settings.outerCone);
                }
            }

            if (ent->className == "light_area_rect") {
                ent->areaLightCastsShadow = item.value("AreaLightCastsShadow", false);
                ent->areaLightRange = std::max(0.0f, item.value("AreaLightRange", 0.0f));
            }
            if (ent->className == "light_probe") {
                const auto data = item.find("AmbientProbe");
                if (data != item.end() && data->is_object()) {
                    auto& probe = ent->ambientProbe;
                    probe.enabled = data->value("Enabled", probe.enabled);
                    probe.weatherShelter = data->value("WeatherShelter", probe.weatherShelter);
                    probe.intensity = std::clamp(data->value("Intensity", probe.intensity), 0.0f, 4.0f);
                    probe.skyReflection = std::clamp(data->value("SkyReflection", probe.skyReflection), 0.0f, 2.0f);
                    probe.blendDistance = std::max(0.0f, data->value("BlendDistance", probe.blendDistance));
                }
            }

        }

        // Resolve terrain neighbors only once every heightfield has been restored.
        const std::vector<TerrainTileView> noNeighbors;
        for (size_t i = 0; i < records.size(); ++i) {
            auto* ent = records[i];
            if (!ent) continue;
            const auto& item = (*entities)[i];
            ent->roadTerrain = item.value("RoadTerrain", false);
            if (ent->className == "landscape_terrain") {
                try {
                    const auto& data = item.at("Heightfield");
                    const auto& size = data.at("Size");
                    const auto& cells = data.at("Cells");
                    Heightfield field;
                    field.size = {size.at(0).get<double>(), size.at(1).get<double>()};
                    field.cells = {cells.at(0).get<int>(), cells.at(1).get<int>()};
                    if (glm::any(glm::lessThan(field.cells, glm::ivec2(1))) ||
                        glm::any(glm::greaterThan(field.cells, glm::ivec2(Heightfield::maxCells)))) {
                        std::cerr << "[Serializer] Landscape grid must have 1–256 cells per axis.\n";
                        restored = false;
                        continue;
                    }
                    field.heights.resize((field.cells.x + 1) * (field.cells.y + 1));
                    for (const auto& change : data.at("Heights")) {
                        const auto index = change.at(0).get<size_t>();
                        if (index >= field.heights.size()) {
                            throw json::out_of_range::create(401, "Heightfield sample is outside the grid", &change);
                        }
                        field.heights[index] = change.at(1).get<float>();
                    }
                    if (const auto layers = data.find("Surface"); layers != data.end()) {
                        const auto canonicalizeLayer = [&](const char* key, std::string& value) {
                            if (value.empty()) return;
                            std::string referenceError;
                            const std::string canonical = VirtualFileSystem::Get().CanonicalProjectReference(value, &referenceError);
                            if (canonical.empty()) {
                                std::cerr << "[Serializer] Invalid " << key << " '" << value << "' on '"
                                    << ent->targetName << "': " << referenceError << '\n';
                                restored = false;
                            }
                            value = canonical;
                        };
                        field.grassTexture = layers->value("GrassTexture", field.grassTexture);
                        field.dirtTexture = layers->value("DirtTexture", field.dirtTexture);
                        canonicalizeLayer("GrassTexture", field.grassTexture);
                        canonicalizeLayer("DirtTexture", field.dirtTexture);
                        field.grassTileMeters = layers->value("GrassTileMeters", field.grassTileMeters);
                        field.dirtTileMeters = layers->value("DirtTileMeters", field.dirtTileMeters);
                        if (const auto anchor = layers->find("Anchor"); anchor != layers->end())
                            field.surfaceAnchor = glm::dvec2(anchor->at(0).get<double>(), anchor->at(1).get<double>());
                        const auto& weights = layers->at("Weights");
                        if (!weights.empty()) field.surfaceWeights.resize(field.heights.size(), glm::vec2(0.0f));
                        for (const auto& weight : weights) {
                            const auto index = weight.at(0).get<size_t>();
                            if (index >= field.surfaceWeights.size()) {
                                throw json::out_of_range::create(401, "Terrain material sample is outside the grid", &weight);
                            }
                            field.surfaceWeights[index] = {weight.at(1).get<float>(), weight.at(2).get<float>()};
                        }
                    }
                    if (const auto tint = data.find("EmissiveRadiance"); tint != data.end()) {
                        ent->emissiveRadiance = {tint->at(0).get<float>(), tint->at(1).get<float>(), tint->at(2).get<float>()};
                    }
                    auto* terrain = ent->AddComponent<TerrainComponent>(*m_Renderer, *m_Scene);
                    if (const char* error = terrain->Commit(std::move(field), &noNeighbors)) {
                        std::cerr << "[Serializer] Landscape '" << ent->targetName << "': " << error << '\n';
                        restored = false;
                    }
                } catch (const json::exception& error) {
                    std::cerr << "[Serializer] Invalid landscape '" << ent->targetName << "': " << error.what() << '\n';
                    restored = false;
                }
            }
            if (ent->className != "road_spline") continue;

            auto* spline = ent->AddComponent<RoadSplineComponent>(*m_Renderer, *m_Scene);
            RoadSplineSettings settings;
            const auto data = item.find("RoadSpline");
            try {
                if (data != item.end()) {
                    settings.width = data->value("Width", settings.width);
                    settings.metersPerTile = data->value("MetersPerTile", settings.metersPerTile);
                    settings.asphalt = data->value("Asphalt", settings.asphalt);
                    if (!settings.asphalt.empty()) {
                        std::string referenceError;
                        const std::string canonical = VirtualFileSystem::Get().CanonicalProjectReference(settings.asphalt, &referenceError);
                        if (canonical.empty()) {
                            std::cerr << "[Serializer] Invalid Asphalt '" << settings.asphalt << "' on '"
                                << ent->targetName << "': " << referenceError << '\n';
                            restored = false;
                        }
                        settings.asphalt = canonical;
                    }
                    settings.edgeLines = data->value("EdgeLines", settings.edgeLines);
                    settings.cornerCurbs = data->value("CornerCurbs", settings.cornerCurbs);
                    settings.closedLoop = data->value("ClosedLoop", settings.closedLoop);
                    settings.startFinish = data->value("StartFinish", settings.startFinish);
                    settings.turnBarriers = data->value("TurnBarriers", settings.turnBarriers);
                    settings.turnBarrierOffset = data->value("TurnBarrierOffset", settings.turnBarrierOffset);
                    if (const auto lighting = data->find("Lights"); lighting != data->end()) {
                        auto& lights = settings.lights;
                        lights.model = lighting->at("Model").get<std::string>();
                        lights.spacing = lighting->value("Spacing", lights.spacing);
                        lights.setback = lighting->value("Setback", lights.setback);
                        lights.height = lighting->value("Height", lights.height);
                        lights.modelYaw = lighting->value("ModelYaw", lights.modelYaw);
                        lights.intensity = lighting->value("Intensity", lights.intensity);
                    }
                    for (const auto& p : data->at("Points")) {
                        settings.points.push_back({
                            {p.at(0).get<double>(), p.at(1).get<double>(), p.at(2).get<double>()},
                            p.size() > 3 ? p.at(3).get<double>() : 0.0
                        });
                    }
                }
                if (const char* error = spline->Commit(std::move(settings))) {
                    std::cerr << "[Serializer] Road '" << ent->targetName << "': " << error << '\n';
                    restored = false;
                }
            } catch (const json::exception& error) {
                std::cerr << "[Serializer] Invalid road '" << ent->targetName << "': " << error.what() << '\n';
                restored = false;
            }
        }

        if (const auto* error = RefreshTerrainMeshes(*m_Scene)) {
            std::cerr << "[Serializer] Landscape seams: " << error << '\n';
            restored = false;
        }
        if (!m_Scene->vegetation.ScatterRecipes().empty()) {
            std::string scatterError;
            if (!m_Scene->vegetation.RebuildScatter(*m_Scene, true, nullptr, &scatterError)) {
                std::cerr << "[Serializer] Vegetation scatter: " << scatterError << '\n';
                restored = false;
            }
        }
        m_Scene->RefreshCaches();
        if (m_Scene->physics) m_Scene->SyncGroveCollision();
        if (missingSources) {
            std::cerr << "[Serializer] " << missingSources
                      << " meshes only have legacy renderer IDs; reimport their source assets and save again.\n";
            restored = false;
        }
        if (restored)
            std::cout << "[Serializer] Successfully loaded " << m_Scene->entities.size() << " entities.\n";
        return restored;
    }
}
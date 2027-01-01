#include "IO/GroveSceneSerializer.hpp"
#include "IO/VirtualFileSystem.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>

using Json = nlohmann::json;
namespace fs = std::filesystem;

namespace Crescendo::GroveSceneSerializer {
namespace {

bool Fail(std::string* error, const std::string& message) {
    if (error) *error = message;
    return false;
}

bool IsFiniteNumber(const Json& value) {
    return value.is_number() && std::isfinite(value.get<double>());
}

bool ReadNumber(const Json& object, const char* key, double& out, bool required, std::string& error,
                const std::string& path) {
    const auto it = object.find(key);
    if (it == object.end()) {
        if (required) error = path + "." + key + " is required";
        return !required;
    }
    if (!IsFiniteNumber(*it)) {
        error = path + "." + key + " must be a finite number";
        return false;
    }
    out = it->get<double>();
    return true;
}

bool ReadUnsigned(const Json& object, const char* key, uint32_t& out, bool required, std::string& error,
                  const std::string& path) {
    const auto it = object.find(key);
    if (it == object.end()) {
        if (required) error = path + "." + key + " is required";
        return !required;
    }
    if (!it->is_number_unsigned() || it->get<uint64_t>() > std::numeric_limits<uint32_t>::max()) {
        error = path + "." + key + " must be an unsigned 32-bit integer";
        return false;
    }
    out = static_cast<uint32_t>(it->get<uint64_t>());
    return true;
}
bool ReadUnsigned64(const Json& object, const char* key, uint64_t& out, bool required, std::string& error,
                    const std::string& path) {
    const auto it = object.find(key);
    if (it == object.end()) {
        if (required) error = path + "." + key + " is required";
        return !required;
    }
    if (!it->is_number_unsigned()) {
        error = path + "." + key + " must be an unsigned 64-bit integer";
        return false;
    }
    out = it->get<uint64_t>();
    return true;
}

bool ReadPoint2D(const Json& value, glm::dvec2& out, std::string& error, const std::string& path) {
    if (!value.is_array() || value.size() != 2) return Fail(&error, path + " must have 2 numbers");
    if (!IsFiniteNumber(value[0]) || !IsFiniteNumber(value[1]))
        return Fail(&error, path + " must contain finite numbers");
    out = glm::dvec2(value[0].get<double>(), value[1].get<double>());
    return true;
}

bool ReadFloatArray(const Json& object, const char* key, size_t count, float* out, bool required,
                    std::string& error, const std::string& path) {
    const auto it = object.find(key);
    if (it == object.end()) {
        if (required) error = path + "." + key + " is required";
        return !required;
    }
    if (!it->is_array() || it->size() != count) {
        error = path + "." + key + " must have " + std::to_string(count) + " numbers";
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!IsFiniteNumber((*it)[i])) {
            error = path + "." + key + " must contain finite numbers";
            return false;
        }
        out[i] = static_cast<float>((*it)[i].get<double>());
    }
    return true;
}

bool ReadSettings(const Json& root, Grove::VegetationSettings& settings, std::string& error) {
    const std::string path = "Vegetation";
    if (const auto enabled = root.find("Enabled"); enabled != root.end()) {
        if (!enabled->is_boolean()) return Fail(&error, path + ".Enabled must be boolean");
        settings.enabled = enabled->get<bool>();
    }
    if (root.contains("CellSize")) {
        double value = settings.cellSize;
        if (!ReadNumber(root, "CellSize", value, false, error, path)) return false;
        if (value <= 0.0 || value > 1'000'000.0) return Fail(&error, path + ".CellSize must be positive and bounded");
        settings.cellSize = value;
    }
    auto& cull = settings.cull;
    if (root.contains("LodDistances")) {
        const auto& distances = root.at("LodDistances");
        if (!distances.is_array() || distances.size() > Grove::MaxTreeLods - 1)
            return Fail(&error, path + ".LodDistances must be an array of at most two distances");
        cull.lodDistances.clear();
        for (const auto& item : distances) {
            if (!IsFiniteNumber(item) || item.get<double>() <= 0.0)
                return Fail(&error, path + ".LodDistances must contain positive finite numbers");
            const double distance = item.get<double>();
            if (!cull.lodDistances.empty() && distance <= cull.lodDistances.back())
                return Fail(&error, path + ".LodDistances must be strictly ascending");
            cull.lodDistances.push_back(distance);
        }
    }
    double value = cull.maxDistance;
    if (!ReadNumber(root, "MaxDistance", value, false, error, path)) return false;
    if (value < 0.0) return Fail(&error, path + ".MaxDistance must not be negative");
    cull.maxDistance = value;
    value = cull.shadowDistance;
    if (!ReadNumber(root, "ShadowDistance", value, false, error, path)) return false;
    if (value < 0.0) return Fail(&error, path + ".ShadowDistance must not be negative");
    cull.shadowDistance = value;
    value = cull.hysteresisMeters;
    if (!ReadNumber(root, "HysteresisMeters", value, false, error, path)) return false;
    if (value < 0.0) return Fail(&error, path + ".HysteresisMeters must not be negative");
    cull.hysteresisMeters = value;
    uint32_t count = cull.maxVisibleInstances;
    if (!ReadUnsigned(root, "MaxVisibleInstances", count, false, error, path)) return false;
    cull.maxVisibleInstances = count;
    count = cull.maxShadowInstances;
    if (!ReadUnsigned(root, "MaxShadowInstances", count, false, error, path)) return false;
    cull.maxShadowInstances = count;
    count = cull.maxVisibleInstancesPerRegion;
    if (!ReadUnsigned(root, "MaxVisibleInstancesPerRegion", count, false, error, path)) return false;
    if (count > Grove::MaxGroveInstances)
        return Fail(&error, path + ".MaxVisibleInstancesPerRegion exceeds the Grove instance limit");
    cull.maxVisibleInstancesPerRegion = count;
    count = cull.maxShadowInstancesPerRegion;
    if (!ReadUnsigned(root, "MaxShadowInstancesPerRegion", count, false, error, path)) return false;
    if (count > Grove::MaxGroveInstances)
        return Fail(&error, path + ".MaxShadowInstancesPerRegion exceeds the Grove instance limit");
    cull.maxShadowInstancesPerRegion = count;
    if (const auto cast = root.find("CastShadows"); cast != root.end()) {
        if (!cast->is_boolean()) return Fail(&error, path + ".CastShadows must be boolean");
        cull.castShadows = cast->get<bool>();
    }
    if (const auto collision = root.find("Collision"); collision != root.end()) {
        if (!collision->is_boolean()) return Fail(&error, path + ".Collision must be boolean");
        settings.enableCollision = collision->get<bool>();
    }
    if (root.contains("CrossfadeMeters")) {
        double value = cull.crossfadeMeters;
        if (!ReadNumber(root, "CrossfadeMeters", value, false, error, path)) return false;
        if (value < 0.0 || value > 10'000.0)
            return Fail(&error, path + ".CrossfadeMeters must be finite and between 0 and 10000");
        cull.crossfadeMeters = value;
    }
    if (const auto gpuCulling = root.find("GPUCulling"); gpuCulling != root.end()) {
        if (!gpuCulling->is_boolean()) return Fail(&error, path + ".GPUCulling must be boolean");
        cull.gpuCulling = gpuCulling->get<bool>();
    }
    if (const auto hiZ = root.find("HiZOcclusion"); hiZ != root.end()) {
        if (!hiZ->is_boolean()) return Fail(&error, path + ".HiZOcclusion must be boolean");
        cull.hiZOcclusion = hiZ->get<bool>();
    }
    if (const auto screen = root.find("ScreenSpaceLOD"); screen != root.end()) {
        if (!screen->is_boolean()) return Fail(&error, path + ".ScreenSpaceLOD must be boolean");
        cull.screenSpaceLod = screen->get<bool>();
    }
    if (root.contains("ScreenSpaceReferenceHeight")) {
        double reference = cull.screenSpaceReferenceHeight;
        if (!ReadNumber(root, "ScreenSpaceReferenceHeight", reference, false, error, path)) return false;
        if (reference < 0.1 || reference > 1000.0)
            return Fail(&error, path + ".ScreenSpaceReferenceHeight must be between 0.1 and 1000");
        cull.screenSpaceReferenceHeight = reference;
    }
    if (root.contains("ImpostorHysteresisMeters")) {
        double hysteresis = cull.impostorHysteresisMeters;
        if (!ReadNumber(root, "ImpostorHysteresisMeters", hysteresis, false, error, path)) return false;
        if (hysteresis < 0.0 || hysteresis > 10000.0)
            return Fail(&error, path + ".ImpostorHysteresisMeters must be between 0 and 10000");
        cull.impostorHysteresisMeters = hysteresis;
    }
    if (root.contains("ImpostorDistance")) {
        double value = settings.impostorDistance;
        if (!ReadNumber(root, "ImpostorDistance", value, false, error, path)) return false;
        if (value < 0.0 || value > 1'000'000.0)
            return Fail(&error, path + ".ImpostorDistance must be finite and between 0 and 1000000");
        settings.impostorDistance = value;
    }
    if (const auto streamingNode = root.find("Streaming"); streamingNode != root.end()) {
        if (!streamingNode->is_object()) return Fail(&error, path + ".Streaming must be an object");
        const std::string streamingPath = path + ".Streaming";
        Grove::StreamingSettings streaming = settings.streaming;
        if (const auto enabled = streamingNode->find("Enabled"); enabled != streamingNode->end()) {
            if (!enabled->is_boolean()) return Fail(&error, streamingPath + ".Enabled must be boolean");
            streaming.enabled = enabled->get<bool>();
        }
        if (const auto async = streamingNode->find("Async"); async != streamingNode->end()) {
            if (!async->is_boolean()) return Fail(&error, streamingPath + ".Async must be boolean");
            streaming.async = async->get<bool>();
        }
        if (!ReadNumber(*streamingNode, "LoadRadius", streaming.loadRadius, false, error, streamingPath) ||
            !ReadNumber(*streamingNode, "UnloadRadius", streaming.unloadRadius, false, error, streamingPath) ||
            !ReadNumber(*streamingNode, "PredictiveSeconds", streaming.predictiveSeconds, false, error, streamingPath))
            return false;
        if (!ReadUnsigned(*streamingNode, "MaxResidentCells", streaming.maxResidentCells, false, error, streamingPath) ||
            !ReadUnsigned(*streamingNode, "MaxResidentInstances", streaming.maxResidentInstances, false, error, streamingPath))
            return false;
        if (streaming.loadRadius <= 0.0 || !std::isfinite(streaming.loadRadius) ||
            streaming.unloadRadius < streaming.loadRadius || !std::isfinite(streaming.unloadRadius) ||
            streaming.predictiveSeconds < 0.0 || streaming.predictiveSeconds > 10.0 ||
            !std::isfinite(streaming.predictiveSeconds) ||
            streaming.maxResidentCells == 0 || streaming.maxResidentCells > Grove::MaxGroveCells ||
            streaming.maxResidentInstances == 0 || streaming.maxResidentInstances > Grove::MaxGrovePlacements)
            return Fail(&error, streamingPath + " has invalid radii or residency budgets");
        settings.streaming = streaming;
    }
    if (const auto windNode = root.find("Wind"); windNode != root.end()) {
        if (!windNode->is_object()) return Fail(&error, path + ".Wind must be an object");
        const std::string windPath = path + ".Wind";
        Grove::WindSettings wind = settings.wind;
        if (const auto enabled = windNode->find("Enabled"); enabled != windNode->end()) {
            if (!enabled->is_boolean()) return Fail(&error, windPath + ".Enabled must be boolean");
            wind.enabled = enabled->get<bool>();
        }
        if (const auto direction = windNode->find("Direction"); direction != windNode->end()) {
            glm::dvec2 value;
            if (!ReadPoint2D(*direction, value, error, windPath + ".Direction")) return false;
            wind.direction = glm::vec2(value);
        }
        double strength = wind.strength;
        double gustStrength = wind.gustStrength;
        double frequency = wind.frequency;
        double flutterFrequency = wind.flutterFrequency;
        double flutterAmplitude = wind.flutterAmplitude;
        if (!ReadNumber(*windNode, "Strength", strength, false, error, windPath) ||
            !ReadNumber(*windNode, "GustStrength", gustStrength, false, error, windPath) ||
            !ReadNumber(*windNode, "Frequency", frequency, false, error, windPath) ||
            !ReadNumber(*windNode, "FlutterFrequency", flutterFrequency, false, error, windPath) ||
            !ReadNumber(*windNode, "FlutterAmplitude", flutterAmplitude, false, error, windPath))
            return false;
        wind.strength = static_cast<float>(strength);
        wind.gustStrength = static_cast<float>(gustStrength);
        wind.frequency = static_cast<float>(frequency);
        wind.flutterFrequency = static_cast<float>(flutterFrequency);
        wind.flutterAmplitude = static_cast<float>(flutterAmplitude);
        if (!Grove::ValidateWindSettings(wind, &error)) return Fail(&error, windPath + ": " + error);
        settings.wind = wind;
    }
    if (const auto residentNode = root.find("GPUResident"); residentNode != root.end()) {
        if (!residentNode->is_object()) return Fail(&error, path + ".GPUResident must be an object");
        const std::string residentPath = path + ".GPUResident";
        Grove::GpuResidentSettings resident = settings.gpuResident;
        if (const auto enabled = residentNode->find("Enabled"); enabled != residentNode->end()) {
            if (!enabled->is_boolean()) return Fail(&error, residentPath + ".Enabled must be boolean");
            resident.enabled = enabled->get<bool>();
        }
        if (const auto driven = residentNode->find("GPUDrivenSelection"); driven != residentNode->end()) {
            if (!driven->is_boolean())
                return Fail(&error, residentPath + ".GPUDrivenSelection must be boolean");
            resident.gpuDrivenSelection = driven->get<bool>();
        }
        if (!ReadUnsigned(*residentNode, "MaxResidentInstances", resident.maxResidentInstances, false, error,
                          residentPath) ||
            !ReadUnsigned64(*residentNode, "MaxResidentBytes", resident.maxResidentBytes, false, error,
                            residentPath))
            return false;
        if (!ReadUnsigned(*residentNode, "MaxResidentInstancesPerRegion",
                resident.maxResidentInstancesPerRegion, false, error, residentPath))
            return false;
        if (resident.maxResidentInstances == 0 || resident.maxResidentInstances > Grove::MaxGroveInstances ||
            resident.maxResidentBytes == 0 || resident.maxResidentBytes > (1ULL << 30) ||
            resident.maxResidentInstancesPerRegion > Grove::MaxGroveInstances)
            return Fail(&error, residentPath + " has invalid resident instance budgets");
        settings.gpuResident = resident;
    }
    return true;
}

bool Resolve(const std::string& root, const std::string& reference, bool validateOnly,
             std::string& canonical, fs::path& physical, std::string& error) {
    if (validateOnly) {
        const auto resolved = VirtualFileSystem::ResolveProjectReferenceForRoot(root, reference, &error);
        if (!resolved) return false;
        canonical = resolved.resourceId;
        physical = resolved.physicalPath;
        return true;
    }
    canonical = VirtualFileSystem::Get().CanonicalProjectReference(reference, &error);
    return !canonical.empty();
}

bool LoadOrValidate(const Json& sceneJson, const std::string* candidateRoot, Grove::Vegetation* target,
                    std::string* outError) {
    const auto root = sceneJson.find("Vegetation");
    if (root == sceneJson.end()) {
        if (target) target->Clear();
        return true;
    }
    if (!root->is_object()) return Fail(outError, "Vegetation must be an object");
    const bool validateOnly = candidateRoot != nullptr;
    if (!validateOnly && !target) return Fail(outError, "vegetation target is missing");
    Grove::VegetationSettings settings;
    std::string error;
    if (!ReadSettings(*root, settings, error)) return Fail(outError, error);
    const auto version = root->find("SchemaVersion");
    if (version == root->end() || !version->is_number_unsigned() || version->get<uint64_t>() != 1)
        return Fail(outError, "Vegetation.SchemaVersion must be 1");

    if (!validateOnly) {
        target->Clear();
        target->settings = settings;
    }

    std::set<std::string> declaredSpecies;
    const auto speciesNode = root->find("Species");
    if (speciesNode != root->end()) {
        if (!speciesNode->is_array()) return Fail(outError, "Vegetation.Species must be an array");
        if (speciesNode->size() > 1024) return Fail(outError, "Vegetation.Species exceeds the species limit");
        std::size_t index = 0;
        for (const auto& entry : *speciesNode) {
            const std::string path = "Vegetation.Species[" + std::to_string(index++) + "]";
            if (!entry.is_string()) return Fail(outError, path + " must be a project path");
            const std::string reference = entry.get<std::string>();
            if (reference.empty() || fs::path(reference).is_absolute())
                return Fail(outError, path + " must be a project-relative or project:// path");
            std::string canonical;
            fs::path physical;
            if (!Resolve(validateOnly ? *candidateRoot : std::string(), reference, validateOnly, canonical, physical, error))
                return Fail(outError, path + ": " + error);
            if (!declaredSpecies.insert(canonical).second)
                return Fail(outError, path + " duplicates species '" + canonical + "'");
            if (validateOnly) {
                std::error_code sizeError;
                const auto size = fs::file_size(physical, sizeError);
                if (sizeError || size > Grove::MaxTreeFileBytes)
                    return Fail(outError, path + " is unreadable or exceeds the .tree size limit");
                std::ifstream file(physical, std::ios::binary);
                if (!file) return Fail(outError, path + " could not be opened");
                std::string contents((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
                const auto parsed = Grove::TreeAsset::Parse(contents);
                if (!parsed || !parsed.asset) return Fail(outError, path + ": " + parsed.error);
                for (const auto& part : parsed.asset->parts) {
                    for (const auto& model : part.lods) {
                        const auto resolvedModel = VirtualFileSystem::ResolveProjectReferenceForRoot(
                            *candidateRoot, model, &error);
                        if (!resolvedModel) return Fail(outError, path + " model '" + model + "': " + error);
                        std::error_code modelError;
                        if (!fs::is_regular_file(resolvedModel.physicalPath, modelError))
                            return Fail(outError, path + " model is missing: " + model);
                    }
                }
            } else {
                if (!target->LoadSpecies(canonical, &error)) return Fail(outError, path + ": " + error);
            }
        }
    }

    const auto placementsNode = root->find("Placements");
    if (placementsNode != root->end()) {
        if (!placementsNode->is_array()) return Fail(outError, "Vegetation.Placements must be an array");
        if (placementsNode->size() > Grove::MaxGrovePlacements)
            return Fail(outError, "Vegetation.Placements exceeds the placement limit");
        std::set<std::string> placementIds;
        std::size_t index = 0;
        for (const auto& item : *placementsNode) {
            const std::string path = "Vegetation.Placements[" + std::to_string(index++) + "]";
            if (!item.is_object()) return Fail(outError, path + " must be an object");
            const auto idNode = item.find("Id");
            const auto speciesRefNode = item.find("Species");
            if (idNode == item.end() || !idNode->is_string())
                return Fail(outError, path + ".Id must be a string");
            if (speciesRefNode == item.end() || !speciesRefNode->is_string())
                return Fail(outError, path + ".Species must be a string");
            Grove::Placement placement;
            placement.id = idNode->get<std::string>();
            if (!placementIds.insert(placement.id).second)
                return Fail(outError, path + " duplicates placement id '" + placement.id + "'");
            const std::string speciesReference = speciesRefNode->get<std::string>();
            if (speciesReference.empty() || fs::path(speciesReference).is_absolute())
                return Fail(outError, path + ".Species must be a project-relative or project:// path");
            fs::path unused;
            if (!Resolve(validateOnly ? *candidateRoot : std::string(), speciesReference, validateOnly,
                         placement.species, unused, error))
                return Fail(outError, path + ".Species: " + error);
            if (declaredSpecies.find(placement.species) == declaredSpecies.end() &&
                !validateOnly) {
                // Loading declared species above canonicalized the same path; compare directly.
                if (!target->FindSpecies(placement.species))
                    return Fail(outError, path + ".Species is not listed in Vegetation.Species");
            } else if (validateOnly && declaredSpecies.find(placement.species) == declaredSpecies.end()) {
                return Fail(outError, path + ".Species is not listed in Vegetation.Species");
            }
            if (!ReadUnsigned(item, "Variant", placement.variant, false, error, path))
                return Fail(outError, error);
            const auto position = item.find("Position");
            float values[4]{};
            if (position == item.end() || !position->is_array() || position->size() != 3)
                return Fail(outError, path + ".Position must have 3 numbers");
            for (size_t i = 0; i < 3; ++i) {
                if (!IsFiniteNumber((*position)[i])) return Fail(outError, path + ".Position must contain finite numbers");
                values[i] = static_cast<float>((*position)[i].get<double>());
            }
            placement.position = glm::dvec3(values[0], values[1], values[2]);
            float yaw = 0.0f;
            if (const auto it = item.find("YawDegrees"); it != item.end()) {
                if (!IsFiniteNumber(*it)) return Fail(outError, path + ".YawDegrees must be finite");
                yaw = static_cast<float>(it->get<double>());
            }
            float scale = 1.0f;
            if (const auto it = item.find("Scale"); it != item.end()) {
                if (!IsFiniteNumber(*it)) return Fail(outError, path + ".Scale must be finite");
                scale = static_cast<float>(it->get<double>());
            }
            placement.yawDegrees = yaw;
            placement.scale = scale;
            float tint[4]{1.0f, 1.0f, 1.0f, 1.0f};
            if (!ReadFloatArray(item, "Tint", 4, tint, false, error, path)) return Fail(outError, error);
            placement.tint = glm::vec4(tint[0], tint[1], tint[2], tint[3]);
            if (const auto phase = item.find("WindPhase"); phase != item.end()) {
                if (!IsFiniteNumber(*phase)) return Fail(outError, path + ".WindPhase must be finite");
                placement.windPhase = static_cast<float>(phase->get<double>());
            }
            if (const auto upIt = item.find("Up"); upIt != item.end()) {
                if (!upIt->is_array() || upIt->size() != 3 ||
                    !IsFiniteNumber((*upIt)[0]) || !IsFiniteNumber((*upIt)[1]) ||
                    !IsFiniteNumber((*upIt)[2]))
                    return Fail(outError, path + ".Up must contain 3 finite numbers");
                placement.up = glm::vec3((*upIt)[0].get<float>(), (*upIt)[1].get<float>(),
                    (*upIt)[2].get<float>());
                if (glm::length(placement.up) <= 1e-6f)
                    return Fail(outError, path + ".Up must be non-zero");
            }
            if (!ReadUnsigned64(item, "PlanetId", placement.planetId, false, error, path))
                return Fail(outError, error);
            if (!ReadUnsigned64(item, "RegionId", placement.regionId, false, error, path))
                return Fail(outError, error);
            if (!validateOnly && !target->AddPlacement(std::move(placement), &error))
                return Fail(outError, path + ": " + error);
        }
    }

    const auto scatterNode = root->find("Scatter");
    if (scatterNode != root->end()) {
        if (!scatterNode->is_array()) return Fail(outError, "Vegetation.Scatter must be an array");
        std::set<std::string> scatterIds;
        std::size_t index = 0;
        for (const auto& item : *scatterNode) {
            const std::string path = "Vegetation.Scatter[" + std::to_string(index++) + "]";
            if (!item.is_object()) return Fail(outError, path + " must be an object");
            const auto idNode = item.find("Id");
            const auto speciesNode = item.find("Species");
            if (idNode == item.end() || !idNode->is_string())
                return Fail(outError, path + ".Id must be a string");
            if (speciesNode == item.end() || !speciesNode->is_string())
                return Fail(outError, path + ".Species must be a string");
            Grove::ScatterRecipe recipe;
            recipe.id = idNode->get<std::string>();
            const std::string speciesReference = speciesNode->get<std::string>();
            if (speciesReference.empty() || fs::path(speciesReference).is_absolute())
                return Fail(outError, path + ".Species must be a project-relative or project:// path");
            fs::path unused;
            if (!Resolve(validateOnly ? *candidateRoot : std::string(), speciesReference, validateOnly,
                         recipe.species, unused, error))
                return Fail(outError, path + ".Species: " + error);
            if (declaredSpecies.find(recipe.species) == declaredSpecies.end())
                return Fail(outError, path + ".Species is not listed in Vegetation.Species");
            if (!ReadUnsigned64(item, "Seed", recipe.seed, false, error, path))
                return Fail(outError, error);
            if (!ReadNumber(item, "DensityPerHectare", recipe.densityPerHectare, false, error, path) ||
                !ReadNumber(item, "CellSize", recipe.cellSize, false, error, path) ||
                !ReadNumber(item, "MinSpacing", recipe.minSpacing, false, error, path) ||
                !ReadNumber(item, "MaxSlopeDegrees", recipe.maxSlopeDegrees, false, error, path) ||
                !ReadNumber(item, "MinHeight", recipe.minHeight, false, error, path) ||
                !ReadNumber(item, "MaxHeight", recipe.maxHeight, false, error, path) ||
                 !ReadNumber(item, "RoadShoulder", recipe.roadShoulder, false, error, path) ||
                 !ReadNumber(item, "RoadSafetySetback", recipe.roadSafetySetback, false, error, path) ||
                 !ReadNumber(item, "TreeRadius", recipe.treeRadius, false, error, path) ||
                 !ReadNumber(item, "MinRoadEdgeDistance", recipe.minRoadEdgeDistance, false, error, path) ||
                 !ReadNumber(item, "MaxRoadEdgeDistance", recipe.maxRoadEdgeDistance, false, error, path) ||
                 !ReadNumber(item, "DensityVariation", recipe.densityVariation, false, error, path) ||
                 !ReadNumber(item, "ClusterScale", recipe.clusterScale, false, error, path) ||
                 !ReadNumber(item, "ScaleMin", recipe.scaleMin, false, error, path) ||
                !ReadNumber(item, "ScaleMax", recipe.scaleMax, false, error, path))
                return Fail(outError, error);
            if (const auto it = item.find("IncludeRoadBarriers"); it != item.end()) {
                if (!it->is_boolean())
                    return Fail(outError, path + ".IncludeRoadBarriers must be boolean");
                recipe.includeRoadBarriers = it->get<bool>();
            }
            if (const auto it = item.find("Enabled"); it != item.end()) {
                if (!it->is_boolean()) return Fail(outError, path + ".Enabled must be boolean");
                recipe.enabled = it->get<bool>();
            }
            if (const auto exclusions = item.find("Exclusions"); exclusions != item.end()) {
                if (!exclusions->is_array())
                    return Fail(outError, path + ".Exclusions must be an array");
                std::size_t exclusionIndex = 0;
                for (const auto& entry : *exclusions) {
                    const std::string exclusionPath =
                        path + ".Exclusions[" + std::to_string(exclusionIndex++) + "]";
                    if (!entry.is_object())
                        return Fail(outError, exclusionPath + " must be an object");
                    const auto shapeNode = entry.find("Shape");
                    if (shapeNode == entry.end() || !shapeNode->is_string())
                        return Fail(outError, exclusionPath + ".Shape must be \"Circle\" or \"Polygon\"");
                    Grove::ScatterExclusion exclusion;
                    const std::string shape = shapeNode->get<std::string>();
                    if (shape == "Circle") {
                        exclusion.shape = Grove::ScatterExclusion::Shape::Circle;
                        if (const auto center = entry.find("Center"); center != entry.end()) {
                            if (!ReadPoint2D(*center, exclusion.center, error, exclusionPath + ".Center"))
                                return Fail(outError, error);
                        }
                        if (!ReadNumber(entry, "Radius", exclusion.radius, false, error, exclusionPath))
                            return Fail(outError, error);
                    } else if (shape == "Polygon") {
                        exclusion.shape = Grove::ScatterExclusion::Shape::Polygon;
                        if (const auto points = entry.find("Points"); points != entry.end()) {
                            if (!points->is_array())
                                return Fail(outError, exclusionPath + ".Points must be an array");
                            std::size_t pointIndex = 0;
                            for (const auto& point : *points) {
                                const std::string pointPath = exclusionPath + ".Points[" +
                                    std::to_string(pointIndex++) + "]";
                                glm::dvec2 parsed;
                                if (!ReadPoint2D(point, parsed, error, pointPath))
                                    return Fail(outError, error);
                                exclusion.points.push_back(parsed);
                            }
                        }
                    } else {
                        return Fail(outError, exclusionPath + ".Shape must be \"Circle\" or \"Polygon\"");
                    }
                    if (!ReadNumber(entry, "Margin", exclusion.margin, false, error, exclusionPath))
                        return Fail(outError, error);
                    recipe.exclusions.push_back(std::move(exclusion));
                }
            }
            if (const auto surfaceNode = item.find("Surface"); surfaceNode != item.end()) {
                if (!surfaceNode->is_object())
                    return Fail(outError, path + ".Surface must be an object");
                const std::string surfacePath = path + ".Surface";
                auto& surface = recipe.surface;
                if (const auto it = surfaceNode->find("Enabled"); it != surfaceNode->end()) {
                    if (!it->is_boolean()) return Fail(outError, surfacePath + ".Enabled must be boolean");
                    surface.enabled = it->get<bool>();
                }
                const auto readLayers = [&](const char* key, std::vector<std::string>& out) -> bool {
                    const auto it = surfaceNode->find(key);
                    if (it == surfaceNode->end()) return true;
                    if (!it->is_array()) return Fail(outError, surfacePath + "." + key + " must be an array");
                    out.clear();
                    for (const auto& layer : *it) {
                        if (!layer.is_string())
                            return Fail(outError, surfacePath + "." + key + " entries must be strings");
                        out.push_back(layer.get<std::string>());
                    }
                    return true;
                };
                if (!readLayers("AllowedLayers", surface.allowedLayers) ||
                    !readLayers("ExcludedLayers", surface.excludedLayers))
                    return false;
                if (!ReadNumber(*surfaceNode, "MinAllowedWeight", surface.minAllowedWeight, false, error, surfacePath) ||
                    !ReadNumber(*surfaceNode, "ExcludedThreshold", surface.excludedThreshold, false, error, surfacePath) ||
                    !ReadNumber(*surfaceNode, "DensityFromWeight", surface.densityFromWeight, false, error, surfacePath) ||
                    !ReadNumber(*surfaceNode, "EdgeClearance", surface.edgeClearance, false, error, surfacePath))
                    return Fail(outError, error);
            }
            if (!Grove::ValidateScatterRecipe(recipe, &error))
                return Fail(outError, path + ": " + error);
            if (!scatterIds.insert(recipe.id).second)
                return Fail(outError, path + " duplicates scatter id '" + recipe.id + "'");
            if (!validateOnly && !target->AddScatterRecipe(std::move(recipe), &error))
                return Fail(outError, path + ": " + error);
        }
    }
    if (!validateOnly && !target->RebuildCells(&error)) return Fail(outError, error);
    return true;
}

} // namespace

bool Load(const Json& sceneJson, Grove::Vegetation& vegetation, std::string* error) {
    return LoadOrValidate(sceneJson, nullptr, &vegetation, error);
}

bool Validate(const Json& sceneJson, const std::string& projectRoot, std::string* error) {
    return LoadOrValidate(sceneJson, &projectRoot, nullptr, error);
}

Json Serialize(const Grove::Vegetation& vegetation, std::string* error) {
    if (vegetation.SpeciesList().empty() && vegetation.Placements().empty() &&
        vegetation.ScatterRecipes().empty())
        return Json();
    Json result;
    result["SchemaVersion"] = 1;
    result["Enabled"] = vegetation.settings.enabled;
    result["CellSize"] = vegetation.settings.cellSize;
    result["LodDistances"] = Json::array();
    for (double distance : vegetation.settings.cull.lodDistances) result["LodDistances"].push_back(distance);
    result["MaxDistance"] = vegetation.settings.cull.maxDistance;
    result["ShadowDistance"] = vegetation.settings.cull.shadowDistance;
    result["HysteresisMeters"] = vegetation.settings.cull.hysteresisMeters;
    result["MaxVisibleInstances"] = vegetation.settings.cull.maxVisibleInstances;
    result["MaxShadowInstances"] = vegetation.settings.cull.maxShadowInstances;
    result["MaxVisibleInstancesPerRegion"] = vegetation.settings.cull.maxVisibleInstancesPerRegion;
    result["MaxShadowInstancesPerRegion"] = vegetation.settings.cull.maxShadowInstancesPerRegion;
    result["CastShadows"] = vegetation.settings.cull.castShadows;
    result["Collision"] = vegetation.settings.enableCollision;
    result["CrossfadeMeters"] = vegetation.settings.cull.crossfadeMeters;
    result["GPUCulling"] = vegetation.settings.cull.gpuCulling;
    result["HiZOcclusion"] = vegetation.settings.cull.hiZOcclusion;
    result["ScreenSpaceLOD"] = vegetation.settings.cull.screenSpaceLod;
    result["ScreenSpaceReferenceHeight"] = vegetation.settings.cull.screenSpaceReferenceHeight;
    result["ImpostorHysteresisMeters"] = vegetation.settings.cull.impostorHysteresisMeters;
    result["ImpostorDistance"] = vegetation.settings.impostorDistance;
    const auto& streaming = vegetation.settings.streaming;
    result["Streaming"] = {
        {"Enabled", streaming.enabled},
        {"Async", streaming.async},
        {"LoadRadius", streaming.loadRadius},
        {"UnloadRadius", streaming.unloadRadius},
        {"PredictiveSeconds", streaming.predictiveSeconds},
        {"MaxResidentCells", streaming.maxResidentCells},
        {"MaxResidentInstances", streaming.maxResidentInstances}
    };
    const auto& resident = vegetation.settings.gpuResident;
    result["GPUResident"] = {
        {"Enabled", resident.enabled},
        {"MaxResidentInstances", resident.maxResidentInstances},
        {"MaxResidentBytes", resident.maxResidentBytes},
        {"MaxResidentInstancesPerRegion", resident.maxResidentInstancesPerRegion},
        {"GPUDrivenSelection", resident.gpuDrivenSelection}
    };
    const auto& wind = vegetation.settings.wind;
    result["Wind"] = {
        {"Enabled", wind.enabled},
        {"Direction", {wind.direction.x, wind.direction.y}},
        {"Strength", wind.strength},
        {"GustStrength", wind.gustStrength},
        {"Frequency", wind.frequency},
        {"FlutterFrequency", wind.flutterFrequency},
        {"FlutterAmplitude", wind.flutterAmplitude}
    };

    auto& species = result["Species"] = Json::array();
    for (const auto& entry : vegetation.SpeciesList()) {
        const std::string canonical = VirtualFileSystem::Get().CanonicalProjectReference(entry.path, nullptr);
        if (canonical.empty()) {
            Fail(error, "Vegetation species path is not a valid project reference: " + entry.path);
            return Json();
        }
        species.push_back(canonical);
    }
    auto& placements = result["Placements"] = Json::array();
    for (const auto& placement : vegetation.Placements()) {
        // Scatter-generated placements are deterministic from their recipes and are rebaked on load.
        if (!placement.owner.empty()) continue;
        const std::string canonical = VirtualFileSystem::Get().CanonicalProjectReference(placement.species, nullptr);
        if (canonical.empty()) {
            Fail(error, "Vegetation placement '" + placement.id + "' has an invalid species reference");
            return Json();
        }
        Json item;
        item["Id"] = placement.id;
        item["Species"] = canonical;
        item["Variant"] = placement.variant;
        item["Position"] = {placement.position.x, placement.position.y, placement.position.z};
        item["YawDegrees"] = placement.yawDegrees;
        item["Scale"] = placement.scale;
        item["Tint"] = {placement.tint.r, placement.tint.g, placement.tint.b, placement.tint.a};
        item["WindPhase"] = placement.windPhase;
        if (placement.up != glm::vec3(0.0f, 0.0f, 1.0f))
            item["Up"] = {placement.up.x, placement.up.y, placement.up.z};
        if (placement.planetId != 0) item["PlanetId"] = placement.planetId;
        if (placement.regionId != 0) item["RegionId"] = placement.regionId;
        placements.push_back(std::move(item));
    }
    const auto& recipes = vegetation.ScatterRecipes();
    if (!recipes.empty()) {
        auto& scatter = result["Scatter"] = Json::array();
        for (const auto& recipe : recipes) {
            const std::string canonical =
                VirtualFileSystem::Get().CanonicalProjectReference(recipe.species, nullptr);
            if (canonical.empty()) {
                Fail(error, "Vegetation scatter recipe '" + recipe.id + "' has an invalid species reference");
                return Json();
            }
            Json item;
            item["Id"] = recipe.id;
            item["Species"] = canonical;
            item["Seed"] = recipe.seed;
            item["DensityPerHectare"] = recipe.densityPerHectare;
            item["CellSize"] = recipe.cellSize;
            item["MinSpacing"] = recipe.minSpacing;
            item["MaxSlopeDegrees"] = recipe.maxSlopeDegrees;
            item["MinHeight"] = recipe.minHeight;
            item["MaxHeight"] = recipe.maxHeight;
             item["RoadShoulder"] = recipe.roadShoulder;
             item["RoadSafetySetback"] = recipe.roadSafetySetback;
             item["TreeRadius"] = recipe.treeRadius;
             item["MinRoadEdgeDistance"] = recipe.minRoadEdgeDistance;
             item["MaxRoadEdgeDistance"] = recipe.maxRoadEdgeDistance;
             item["DensityVariation"] = recipe.densityVariation;
             item["ClusterScale"] = recipe.clusterScale;
             item["ScaleMin"] = recipe.scaleMin;
            item["ScaleMax"] = recipe.scaleMax;
            item["IncludeRoadBarriers"] = recipe.includeRoadBarriers;
            item["Enabled"] = recipe.enabled;
            const auto& surface = recipe.surface;
            const bool surfaceSerialized = surface.enabled || !surface.allowedLayers.empty() ||
                !surface.excludedLayers.empty() || surface.minAllowedWeight != 0.5 ||
                surface.excludedThreshold != 0.05 || surface.densityFromWeight != 0.0 ||
                surface.edgeClearance != 0.0;
            if (surfaceSerialized) {
                item["Surface"] = {
                    {"Enabled", surface.enabled},
                    {"AllowedLayers", surface.allowedLayers},
                    {"ExcludedLayers", surface.excludedLayers},
                    {"MinAllowedWeight", surface.minAllowedWeight},
                    {"ExcludedThreshold", surface.excludedThreshold},
                    {"DensityFromWeight", surface.densityFromWeight},
                    {"EdgeClearance", surface.edgeClearance}
                };
            }
            auto& exclusions = item["Exclusions"] = Json::array();
            for (const auto& exclusion : recipe.exclusions) {
                Json entry;
                if (exclusion.shape == Grove::ScatterExclusion::Shape::Circle) {
                    entry["Shape"] = "Circle";
                    entry["Center"] = {exclusion.center.x, exclusion.center.y};
                    entry["Radius"] = exclusion.radius;
                } else {
                    entry["Shape"] = "Polygon";
                    auto& points = entry["Points"] = Json::array();
                    for (const auto& point : exclusion.points) points.push_back({point.x, point.y});
                }
                entry["Margin"] = exclusion.margin;
                exclusions.push_back(std::move(entry));
            }
            scatter.push_back(std::move(item));
        }
    }
    return result;
}

} // namespace Crescendo::GroveSceneSerializer

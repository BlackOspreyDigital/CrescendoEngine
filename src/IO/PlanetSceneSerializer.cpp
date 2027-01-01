#include "IO/PlanetSceneSerializer.hpp"
#include <crescendo/BaseEntity.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace Crescendo::PlanetSceneSerializer {
    namespace {
        using Json = nlohmann::json;

        bool Fail(std::string* error, const std::string& message) {
            if (error) *error = message;
            return false;
        }

        bool IsFiniteNumber(const Json& value) {
            return value.is_number() && std::isfinite(value.get<double>());
        }

        bool ReadBool(const Json& object, const char* key, bool& out, bool required,
                      std::string& error, const std::string& path) {
            const auto it = object.find(key);
            if (it == object.end()) {
                if (required) error = path + "." + key + " is required";
                return !required;
            }
            if (!it->is_boolean()) {
                error = path + "." + key + " must be a boolean";
                return false;
            }
            out = it->get<bool>();
            return true;
        }

        bool ReadNumber(const Json& object, const char* key, double& out, bool required,
                        std::string& error, const std::string& path) {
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

        bool ReadU64(const Json& object, const char* key, uint64_t& out, bool required,
                     std::string& error, const std::string& path) {
            const auto it = object.find(key);
            if (it == object.end()) {
                if (required) error = path + "." + key + " is required";
                return !required;
            }
            if (!it->is_number_integer() || it->get<long long>() < 0) {
                error = path + "." + key + " must be a non-negative integer";
                return false;
            }
            out = it->get<uint64_t>();
            return true;
        }

        bool ReadInt(const Json& object, const char* key, int& out, bool required,
                     std::string& error, const std::string& path) {
            const auto it = object.find(key);
            if (it == object.end()) {
                if (required) error = path + "." + key + " is required";
                return !required;
            }
            if (!it->is_number_integer()) {
                error = path + "." + key + " must be an integer";
                return false;
            }
            const auto value = it->get<long long>();
            if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max()) {
                error = path + "." + key + " is outside the integer range";
                return false;
            }
            out = static_cast<int>(value);
            return true;
        }

        bool ReadVec3(const Json& value, glm::dvec3& out, std::string& error, const std::string& path) {
            if (!value.is_array() || value.size() != 3 ||
                !value.at(0).is_number() || !value.at(1).is_number() || !value.at(2).is_number() ||
                !std::isfinite(value.at(0).get<double>()) ||
                !std::isfinite(value.at(1).get<double>()) ||
                !std::isfinite(value.at(2).get<double>())) {
                error = path + " must be an array of three finite numbers";
                return false;
            }
            out = {value.at(0).get<double>(), value.at(1).get<double>(), value.at(2).get<double>()};
            return true;
        }

        bool ParseComponent(const Json& data, Voxel::VoxelPlanetComponent& out,
                            bool& hasFrame, glm::dvec3& origin, glm::vec3& angles, glm::vec3& scale,
                            std::string& error) {
            if (!data.is_object()) return Fail(&error, "Planet must be an object");
            int schema = PlanetSchemaVersion;
            if (!ReadInt(data, "SchemaVersion", schema, true, error, "Planet")) return false;
            if (schema < 1 || schema > static_cast<int>(PlanetSchemaVersion))
                return Fail(&error, "Planet.SchemaVersion " + std::to_string(schema) +
                    " is not supported (expected 1.." + std::to_string(PlanetSchemaVersion) + ")");

            Voxel::VoxelPlanetComponent parsed;
            auto& settings = parsed.settings;
            if (!ReadU64(data, "Id", settings.id, true, error, "Planet")) return false;
            if (settings.id == InvalidPlanetId)
                return Fail(&error, "Planet.Id must be nonzero");
            if (!ReadU64(data, "Seed", settings.seed, true, error, "Planet")) return false;
            if (!ReadU64(data, "Revision", settings.revision, false, error, "Planet")) return false;

            double value = 0.0;
            if (!ReadNumber(data, "Radius", value, true, error, "Planet")) return false;
            settings.radius = static_cast<float>(value);
            if (!ReadNumber(data, "Amplitude", value, true, error, "Planet")) return false;
            settings.amplitude = static_cast<float>(value);
            if (!ReadNumber(data, "Frequency", value, true, error, "Planet")) return false;
            settings.frequency = static_cast<float>(value);
            if (!ReadInt(data, "Octaves", settings.octaves, true, error, "Planet")) return false;
            if (!ReadInt(data, "MaxLOD", settings.maxLOD, false, error, "Planet")) return false;
            if (!ReadNumber(data, "SplitThreshold", value, false, error, "Planet")) return false;
            if (data.contains("SplitThreshold")) settings.splitThreshold = static_cast<float>(value);
            if (!ReadNumber(data, "CaveAmplitude", value, false, error, "Planet")) return false;
            if (data.contains("CaveAmplitude")) settings.caveAmplitude = static_cast<float>(value);
            if (!ReadNumber(data, "CaveFrequency", value, false, error, "Planet")) return false;
            if (data.contains("CaveFrequency")) settings.caveFrequency = static_cast<float>(value);
            if (!ReadInt(data, "CaveOctaves", settings.caveOctaves, false, error, "Planet")) return false;
            if (!ReadInt(data, "PreviewResolution", parsed.previewResolution, false, error, "Planet")) return false;
            if (const auto biome = data.find("Biome"); biome != data.end()) {
                if (!biome->is_object()) return Fail(&error, "Planet.Biome must be an object");
                const auto readBiome = [&](const char* key, float& target) {
                    if (!biome->contains(key)) return true;
                    double biomeValue = 0.0;
                    if (!ReadNumber(*biome, key, biomeValue, false, error, "Planet.Biome")) return false;
                    target = static_cast<float>(biomeValue);
                    return true;
                };
                if (!readBiome("RockSlopeStart", settings.biome.rockSlopeStart) ||
                    !readBiome("RockSlopeEnd", settings.biome.rockSlopeEnd) ||
                    !readBiome("RockNoiseInfluence", settings.biome.rockNoiseInfluence) ||
                    !readBiome("RockHighlandReduction", settings.biome.rockHighlandReduction) ||
                    !readBiome("HighlandAltitudeStart", settings.biome.highlandAltitudeStart) ||
                    !readBiome("HighlandAltitudeEnd", settings.biome.highlandAltitudeEnd) ||
                    !readBiome("HighlandNoiseInfluence", settings.biome.highlandNoiseInfluence))
                    return false;
            }
            if (const auto biomeAsset = data.find("BiomeAsset"); biomeAsset != data.end()) {
                if (!biomeAsset->is_string())
                    return Fail(&error, "Planet.BiomeAsset must be a string");
                parsed.biomeAssetPath = biomeAsset->get<std::string>();
            }
            if (const auto streaming = data.find("Streaming"); streaming != data.end()) {
                if (!streaming->is_object()) return Fail(&error, "Planet.Streaming must be an object");
                const auto readBool = [&](const char* key, bool& target) {
                    const auto it = streaming->find(key);
                    if (it == streaming->end()) return true;
                    if (!it->is_boolean()) {
                        error = std::string("Planet.Streaming.") + key + " must be a boolean";
                        return false;
                    }
                    target = it->get<bool>();
                    return true;
                };
                if (!readBool("Enabled", parsed.streaming.enabled) ||
                    !readBool("GenerateCollision", parsed.streaming.generateCollision) ||
                    !ReadInt(*streaming, "WorkerThreads", parsed.streaming.workerThreads, false, error, "Planet.Streaming") ||
                    !ReadInt(*streaming, "MaxPendingJobs", parsed.streaming.maxPendingJobs, false, error, "Planet.Streaming") ||
                    !ReadInt(*streaming, "CellsPerChunk", parsed.streaming.cellsPerChunk, false, error, "Planet.Streaming") ||
                    !ReadInt(*streaming, "MaxResidentChunks", parsed.streaming.maxResidentChunks, false, error, "Planet.Streaming") ||
                    !ReadU64(*streaming, "MaxResidentBytes", parsed.streaming.maxResidentBytes, false, error, "Planet.Streaming") ||
                    !ReadU64(*streaming, "MaxReadyBytes", parsed.streaming.maxReadyBytes, false, error, "Planet.Streaming") ||
                    !ReadInt(*streaming, "MaxUploadsPerUpdate", parsed.streaming.maxUploadsPerUpdate, false, error, "Planet.Streaming") ||
                    !ReadU64(*streaming, "MaxUploadBytesPerUpdate", parsed.streaming.maxUploadBytesPerUpdate, false, error, "Planet.Streaming") ||
                    !readBool("ParentRetention", parsed.streaming.parentRetention) ||
                    !ReadInt(*streaming, "RetirementDelayFrames", parsed.streaming.retirementDelayFrames, false, error, "Planet.Streaming"))
                    return false;
                if (!ReadNumber(*streaming, "TeleportDistance", value, false, error, "Planet.Streaming")) return false;
                if (streaming->contains("TeleportDistance"))
                    parsed.streaming.teleportDistance = static_cast<float>(value);
                if (!ReadInt(*streaming, "HierarchyCellsPerChunk", parsed.streamingHierarchy.cellsPerChunk, false, error, "Planet.Streaming") ||
                    !ReadInt(*streaming, "HierarchyMaxLevel", parsed.streamingHierarchy.maxLevel, false, error, "Planet.Streaming") ||
                    !ReadInt(*streaming, "RadialBandCount", parsed.streamingHierarchy.radialBandCount, false, error, "Planet.Streaming") ||
                    !ReadInt(*streaming, "SelectionMinLevel", parsed.streamingSelection.minLevel, false, error, "Planet.Streaming") ||
                    !ReadInt(*streaming, "SelectionMaxLevel", parsed.streamingSelection.maxLevel, false, error, "Planet.Streaming") ||
                    !ReadInt(*streaming, "MaxChunks", parsed.streamingSelection.maxChunks, false, error, "Planet.Streaming"))
                    return false;
                if (!ReadNumber(*streaming, "SplitThreshold", value, false, error, "Planet.Streaming")) return false;
                if (streaming->contains("SplitThreshold"))
                    parsed.streamingSelection.splitThreshold = static_cast<float>(value);
                if (!ReadNumber(*streaming, "Hysteresis", value, false, error, "Planet.Streaming")) return false;
                if (streaming->contains("Hysteresis"))
                    parsed.streamingSelection.hysteresis = static_cast<float>(value);
                if (!ReadNumber(*streaming, "SelectionLodBias", value, false, error, "Planet.Streaming")) return false;
                if (streaming->contains("SelectionLodBias"))
                    parsed.streamingSelection.lodBias = static_cast<float>(value);
                if (!ReadNumber(*streaming, "TargetPixelSize", value, false, error, "Planet.Streaming")) return false;
                if (streaming->contains("TargetPixelSize"))
                    parsed.streamingSelection.targetPixelSize = static_cast<float>(value);
                if (!ReadNumber(*streaming, "ViewportHeight", value, false, error, "Planet.Streaming")) return false;
                if (streaming->contains("ViewportHeight"))
                    parsed.streamingSelection.viewportHeight = static_cast<float>(value);
                if (!ReadNumber(*streaming, "VerticalFovDegrees", value, false, error, "Planet.Streaming")) return false;
                if (streaming->contains("VerticalFovDegrees"))
                    parsed.streamingSelection.verticalFovDegrees = static_cast<float>(value);
                if (!ReadNumber(*streaming, "MaxViewDistance", value, false, error, "Planet.Streaming")) return false;
                if (streaming->contains("MaxViewDistance"))
                    parsed.streamingSelection.maxViewDistance = value;
            }

            const auto readScatterLayer = [&](const Json& object,
                                               Voxel::PlanetGroveScatterLayer& layer,
                                               const std::string& path) {
                if (!object.is_object()) return Fail(&error, path + " must be an object");
                if (!ReadBool(object, "Enabled", layer.enabled, false, error, path)) return false;
                if (const auto recipe = object.find("Recipe"); recipe != object.end()) {
                    if (!recipe->is_string())
                        return Fail(&error, path + ".Recipe must be a string");
                    layer.recipe = recipe->get<std::string>();
                }
                if (!ReadNumber(object, "LoadRadius", value, false, error, path)) return false;
                if (object.contains("LoadRadius")) layer.streaming.loadRadius = value;
                if (!ReadNumber(object, "UnloadRadius", value, false, error, path)) return false;
                if (object.contains("UnloadRadius")) layer.streaming.unloadRadius = value;
                int integerValue = 0;
                if (!ReadInt(object, "MaxResidentCells", integerValue, false, error, path)) return false;
                if (object.contains("MaxResidentCells"))
                    layer.streaming.maxResidentCells = integerValue > 0 ?
                        static_cast<uint32_t>(integerValue) : 1u;
                if (!ReadInt(object, "MaxResidentInstances", integerValue, false, error, path)) return false;
                if (object.contains("MaxResidentInstances"))
                    layer.streaming.maxResidentInstances = integerValue > 0 ?
                        static_cast<uint32_t>(integerValue) : 1u;
                if (!ReadBool(object, "Async", layer.streaming.async, false, error, path)) return false;
                if (!ReadInt(object, "WorkerThreads", integerValue, false, error, path)) return false;
                if (object.contains("WorkerThreads"))
                    layer.streaming.workerThreads = std::clamp(integerValue, 1, 4);
                if (!ReadInt(object, "MaxPendingJobs", integerValue, false, error, path)) return false;
                if (object.contains("MaxPendingJobs"))
                    layer.streaming.maxPendingJobs = std::clamp(integerValue, 1, 64);
                if (!ReadBool(object, "RequireResidentTerrain", layer.streaming.requireResidentTerrain,
                              false, error, path)) return false;
                auto& placement = layer.streaming.placement;
                if (!ReadNumber(object, "NormalAlignment", placement.normalAlignment, false, error, path) ||
                    !ReadBool(object, "RandomYaw", placement.randomYaw, false, error, path))
                    return false;
                if (const auto presets = object.find("Presets"); presets != object.end()) {
                    if (!presets->is_array() || presets->size() > PlanetGrovePlacementSettings::MaxPresets)
                        return Fail(&error, path + ".Presets must be an array of at most 16 presets");
                    for (const auto& item : *presets) {
                        if (!item.is_object() || !item.contains("Species") || !item["Species"].is_string())
                            return Fail(&error, path + ".Presets entries must contain a Species path");
                        PlanetGrovePresetWeight preset;
                        preset.species = item["Species"].get<std::string>();
                        if (!ReadNumber(item, "Weight", preset.weight, false, error, path + ".Presets")) return false;
                        placement.presets.push_back(std::move(preset));
                    }
                }
                std::string placementError;
                if (!ValidatePlanetGrovePlacementSettings(placement, &placementError))
                    return Fail(&error, path + ": " + placementError);
                layer.streaming.loadRadius = std::max(0.0, layer.streaming.loadRadius);
                layer.streaming.unloadRadius = std::max(layer.streaming.loadRadius,
                    layer.streaming.unloadRadius);
                return true;
            };
            if (const auto scatter = data.find("Scatter"); scatter != data.end()) {
                if (!scatter->is_object()) return Fail(&error, "Planet.Scatter must be an object");
                if (const auto layers = scatter->find("Layers"); layers != scatter->end()) {
                    if (!layers->is_array())
                        return Fail(&error, "Planet.Scatter.Layers must be an array");
                    for (std::size_t i = 0; i < layers->size(); ++i) {
                        Voxel::PlanetGroveScatterLayer layer;
                        if (!readScatterLayer(layers->at(i), layer,
                                "Planet.Scatter.Layers[" + std::to_string(i) + "]"))
                            return false;
                        parsed.planetScatterLayers.push_back(std::move(layer));
                    }
                } else {
                    Voxel::PlanetGroveScatterLayer layer;
                    if (!readScatterLayer(*scatter, layer, "Planet.Scatter")) return false;
                    if (layer.enabled || !layer.recipe.empty())
                        parsed.planetScatterLayers.push_back(std::move(layer));
                }
            }

            if (!ReadNumber(data, "AtmosphereCeiling", value, false, error, "Planet")) return false;
            if (data.contains("AtmosphereCeiling")) parsed.atmosphereCeiling = static_cast<float>(value);
            if (!ReadNumber(data, "AtmosphereFloor", value, false, error, "Planet")) return false;
            if (data.contains("AtmosphereFloor")) parsed.atmosphereFloor = static_cast<float>(value);
            if (!ReadNumber(data, "AtmosphereIntensity", value, false, error, "Planet")) return false;
            if (data.contains("AtmosphereIntensity")) parsed.atmosphereIntensity = static_cast<float>(value);
            if (!ReadNumber(data, "Mie", value, false, error, "Planet")) return false;
            if (data.contains("Mie")) parsed.mie = static_cast<float>(value);
            if (const auto rayleigh = data.find("Rayleigh"); rayleigh != data.end()) {
                glm::dvec3 rgb;
                if (!ReadVec3(*rayleigh, rgb, error, "Planet.Rayleigh")) return false;
                parsed.rayleigh = glm::vec3(static_cast<float>(rgb.x), static_cast<float>(rgb.y),
                    static_cast<float>(rgb.z));
            }
            const auto readAppearanceColor = [&](const char* key, glm::vec3& target) {
                const auto it = data.find(key);
                if (it == data.end()) return true;
                glm::dvec3 rgb;
                if (!ReadVec3(*it, rgb, error, std::string("Planet.") + key)) return false;
                target = glm::vec3(static_cast<float>(rgb.x), static_cast<float>(rgb.y),
                    static_cast<float>(rgb.z));
                return true;
            };
            if (!readAppearanceColor("SurfaceLowlandColor", parsed.appearance.lowlandColor) ||
                !readAppearanceColor("SurfaceRockColor", parsed.appearance.rockColor) ||
                !readAppearanceColor("SurfaceHighlandColor", parsed.appearance.highlandColor))
                return false;
            if (!ReadNumber(data, "SurfaceDetailStrength", value, false, error, "Planet")) return false;
            if (data.contains("SurfaceDetailStrength"))
                parsed.appearance.detailStrength = static_cast<float>(value);
            if (!ReadNumber(data, "AtmosphereRimStrength", value, false, error, "Planet")) return false;
            if (data.contains("AtmosphereRimStrength"))
                parsed.appearance.atmosphereRimStrength = static_cast<float>(value);
            if (!ReadNumber(data, "SurfaceRoughness", value, false, error, "Planet")) return false;
            if (data.contains("SurfaceRoughness"))
                parsed.appearance.roughness = static_cast<float>(value);

            if (const auto frame = data.find("ReferenceFrame"); frame != data.end()) {
                if (!frame->is_object()) return Fail(&error, "Planet.ReferenceFrame must be an object");
                const auto originIt = frame->find("Origin");
                const auto rotationIt = frame->find("Rotation");
                const auto scaleIt = frame->find("Scale");
                if (originIt == frame->end() || rotationIt == frame->end() || scaleIt == frame->end())
                    return Fail(&error, "Planet.ReferenceFrame requires Origin, Rotation and Scale");
                if (!ReadVec3(*originIt, origin, error, "Planet.ReferenceFrame.Origin")) return false;
                glm::dvec3 rotation;
                glm::dvec3 frameScale;
                if (!ReadVec3(*rotationIt, rotation, error, "Planet.ReferenceFrame.Rotation")) return false;
                if (!ReadVec3(*scaleIt, frameScale, error, "Planet.ReferenceFrame.Scale")) return false;
                if (std::abs(frameScale.x) <= 1e-12 || std::abs(frameScale.y) <= 1e-12 ||
                    std::abs(frameScale.z) <= 1e-12)
                    return Fail(&error, "Planet.ReferenceFrame.Scale components must be nonzero");
                angles = glm::vec3(static_cast<float>(rotation.x), static_cast<float>(rotation.y),
                    static_cast<float>(rotation.z));
                scale = glm::vec3(static_cast<float>(frameScale.x), static_cast<float>(frameScale.y),
                    static_cast<float>(frameScale.z));
                hasFrame = true;
            }

            std::string validationError;
            if (!parsed.Validate(&validationError)) return Fail(&error, validationError);
            if (!hasFrame) {
                origin = out.owner ? out.owner->origin : glm::dvec3(0.0);
                angles = out.owner ? out.owner->angles : glm::vec3(0.0f);
                scale = out.owner ? out.owner->scale : glm::vec3(1.0f);
            }
            out.settings = parsed.settings;
            out.previewResolution = parsed.previewResolution;
            out.atmosphereCeiling = parsed.atmosphereCeiling;
            out.atmosphereFloor = parsed.atmosphereFloor;
            out.atmosphereIntensity = parsed.atmosphereIntensity;
            out.rayleigh = parsed.rayleigh;
            out.mie = parsed.mie;
            out.appearance = parsed.appearance;
            out.biomeAssetPath = parsed.biomeAssetPath;
            out.biomeAssetHash = 0;
            out.streamingHierarchy = parsed.streamingHierarchy;
            out.streamingSelection = parsed.streamingSelection;
            out.streaming = parsed.streaming;
            out.planetScatterLayers = std::move(parsed.planetScatterLayers);
            error.clear();
            return true;
        }
    }

    nlohmann::json Serialize(const Voxel::VoxelPlanetComponent& component,
                             glm::dvec3 origin, glm::vec3 angles, glm::vec3 scale) {
        const auto& settings = component.settings;
        nlohmann::json out;
        out["SchemaVersion"] = SceneSchemaVersion;
        out["Id"] = settings.id;
        out["Seed"] = settings.seed;
        out["Revision"] = settings.revision;
        out["Radius"] = settings.radius;
        out["Amplitude"] = settings.amplitude;
        out["Frequency"] = settings.frequency;
        out["Octaves"] = settings.octaves;
        out["MaxLOD"] = settings.maxLOD;
        out["SplitThreshold"] = settings.splitThreshold;
        out["CaveAmplitude"] = settings.caveAmplitude;
        out["CaveFrequency"] = settings.caveFrequency;
        out["CaveOctaves"] = settings.caveOctaves;
        out["BiomeAsset"] = component.biomeAssetPath;
        out["Biome"] = {
            {"RockSlopeStart", settings.biome.rockSlopeStart},
            {"RockSlopeEnd", settings.biome.rockSlopeEnd},
            {"RockNoiseInfluence", settings.biome.rockNoiseInfluence},
            {"RockHighlandReduction", settings.biome.rockHighlandReduction},
            {"HighlandAltitudeStart", settings.biome.highlandAltitudeStart},
            {"HighlandAltitudeEnd", settings.biome.highlandAltitudeEnd},
            {"HighlandNoiseInfluence", settings.biome.highlandNoiseInfluence}
        };
        out["Streaming"] = {
            {"Enabled", component.streaming.enabled},
            {"GenerateCollision", component.streaming.generateCollision},
            {"WorkerThreads", component.streaming.workerThreads},
            {"MaxPendingJobs", component.streaming.maxPendingJobs},
            {"CellsPerChunk", component.streaming.cellsPerChunk},
            {"MaxResidentChunks", component.streaming.maxResidentChunks},
            {"MaxResidentBytes", component.streaming.maxResidentBytes},
            {"MaxReadyBytes", component.streaming.maxReadyBytes},
            {"MaxUploadsPerUpdate", component.streaming.maxUploadsPerUpdate},
            {"MaxUploadBytesPerUpdate", component.streaming.maxUploadBytesPerUpdate},
            {"ParentRetention", component.streaming.parentRetention},
            {"RetirementDelayFrames", component.streaming.retirementDelayFrames},
            {"TeleportDistance", component.streaming.teleportDistance},
            {"HierarchyCellsPerChunk", component.streamingHierarchy.cellsPerChunk},
            {"HierarchyMaxLevel", component.streamingHierarchy.maxLevel},
            {"RadialBandCount", component.streamingHierarchy.radialBandCount},
            {"SelectionMinLevel", component.streamingSelection.minLevel},
            {"SelectionMaxLevel", component.streamingSelection.maxLevel},
            {"MaxChunks", component.streamingSelection.maxChunks},
            {"SplitThreshold", component.streamingSelection.splitThreshold},
            {"Hysteresis", component.streamingSelection.hysteresis},
            {"SelectionLodBias", component.streamingSelection.lodBias},
            {"TargetPixelSize", component.streamingSelection.targetPixelSize},
            {"ViewportHeight", component.streamingSelection.viewportHeight},
            {"VerticalFovDegrees", component.streamingSelection.verticalFovDegrees},
            {"MaxViewDistance", component.streamingSelection.maxViewDistance}
        };
        nlohmann::json scatterLayers = nlohmann::json::array();
        for (const auto& layer : component.planetScatterLayers) {
            scatterLayers.push_back({
                {"Enabled", layer.enabled},
                {"Recipe", layer.recipe},
                {"LoadRadius", layer.streaming.loadRadius},
                {"UnloadRadius", layer.streaming.unloadRadius},
                {"MaxResidentCells", layer.streaming.maxResidentCells},
                {"MaxResidentInstances", layer.streaming.maxResidentInstances},
                {"Async", layer.streaming.async},
                {"WorkerThreads", layer.streaming.workerThreads},
                {"MaxPendingJobs", layer.streaming.maxPendingJobs},
                {"RequireResidentTerrain", layer.streaming.requireResidentTerrain}
            });
            auto& item = scatterLayers.back();
            const auto& placement = layer.streaming.placement;
            if (placement.normalAlignment != 0.0) item["NormalAlignment"] = placement.normalAlignment;
            if (!placement.randomYaw) item["RandomYaw"] = false;
            if (!placement.presets.empty()) {
                auto& presets = item["Presets"] = nlohmann::json::array();
                for (const auto& preset : placement.presets)
                    presets.push_back({{"Species", preset.species}, {"Weight", preset.weight}});
            }
        }
        out["Scatter"] = {{"Layers", std::move(scatterLayers)}};
        out["PreviewResolution"] = component.previewResolution;
        out["AtmosphereCeiling"] = component.atmosphereCeiling;
        out["AtmosphereFloor"] = component.atmosphereFloor;
        out["AtmosphereIntensity"] = component.atmosphereIntensity;
        out["Rayleigh"] = {component.rayleigh.x, component.rayleigh.y, component.rayleigh.z};
        out["Mie"] = component.mie;
        out["SurfaceLowlandColor"] = {component.appearance.lowlandColor.x,
            component.appearance.lowlandColor.y, component.appearance.lowlandColor.z};
        out["SurfaceRockColor"] = {component.appearance.rockColor.x,
            component.appearance.rockColor.y, component.appearance.rockColor.z};
        out["SurfaceHighlandColor"] = {component.appearance.highlandColor.x,
            component.appearance.highlandColor.y, component.appearance.highlandColor.z};
        out["SurfaceDetailStrength"] = component.appearance.detailStrength;
        out["AtmosphereRimStrength"] = component.appearance.atmosphereRimStrength;
        out["SurfaceRoughness"] = component.appearance.roughness;
        out["ReferenceFrame"] = {
            {"Origin", {origin.x, origin.y, origin.z}},
            {"Rotation", {angles.x, angles.y, angles.z}},
            {"Scale", {scale.x, scale.y, scale.z}}
        };
        return out;
    }

    bool Validate(const nlohmann::json& data, std::string* error) {
        Voxel::VoxelPlanetComponent component;
        bool hasFrame = false;
        glm::dvec3 origin(0.0);
        glm::vec3 angles(0.0f);
        glm::vec3 scale(1.0f);
        std::string localError;
        const bool valid = ParseComponent(data, component, hasFrame, origin, angles, scale, localError);
        if (!valid) return Fail(error, localError);
        if (error) error->clear();
        return true;
    }

    bool Deserialize(const nlohmann::json& data, Voxel::VoxelPlanetComponent& component,
                     CBaseEntity& entity, std::string* error) {
        bool hasFrame = false;
        glm::dvec3 origin(0.0);
        glm::vec3 angles(0.0f);
        glm::vec3 scale(1.0f);
        std::string localError;
        if (!ParseComponent(data, component, hasFrame, origin, angles, scale, localError))
            return Fail(error, localError);
        if (hasFrame) {
            entity.origin = origin;
            entity.angles = angles;
            entity.scale = scale;
        }
        if (!component.biomeAssetPath.empty()) {
            std::string assetError;
            if (!component.RefreshBiomeAsset(true, &assetError))
                return Fail(error, "Planet.BiomeAsset: " + assetError);
        }
        component.diagnostics = {};
        if (error) error->clear();
        return true;
    }
}

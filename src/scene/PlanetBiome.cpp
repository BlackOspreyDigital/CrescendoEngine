#include <crescendo/PlanetBiome.hpp>
#include <crescendo/PlanetDensity.hpp>
#include <crescendo/PlanetSurface.hpp>
#include <crescendo/VirtualFileSystem.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include "deps/json/json.hpp"

namespace Crescendo {
    namespace {
        bool FiniteVec3(glm::dvec3 value) {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        bool ValidFrame(const PlanetReferenceFrame& frame) {
            const double orientationLength = glm::length(frame.orientation);
            if (!std::isfinite(orientationLength) || orientationLength <= 1e-12) return false;
            if (!FiniteVec3(frame.origin) || !FiniteVec3(frame.scale)) return false;
            return std::abs(frame.scale.x) > 1e-12 && std::abs(frame.scale.y) > 1e-12 &&
                std::abs(frame.scale.z) > 1e-12;
        }

        float Hash31(glm::vec3 p) {
            p = glm::fract(p * 0.1031f);
            p += glm::vec3(glm::dot(p, glm::vec3(p.y, p.z, p.x) + 33.33f));
            return glm::fract((p.x + p.y) * p.z);
        }

        float ValueNoise(glm::vec3 p) {
            const glm::vec3 i = glm::floor(p);
            glm::vec3 f = glm::fract(p);
            f = f * f * (3.0f - 2.0f * f);
            const float n000 = Hash31(i + glm::vec3(0.0f, 0.0f, 0.0f));
            const float n100 = Hash31(i + glm::vec3(1.0f, 0.0f, 0.0f));
            const float n010 = Hash31(i + glm::vec3(0.0f, 1.0f, 0.0f));
            const float n110 = Hash31(i + glm::vec3(1.0f, 1.0f, 0.0f));
            const float n001 = Hash31(i + glm::vec3(0.0f, 0.0f, 1.0f));
            const float n101 = Hash31(i + glm::vec3(1.0f, 0.0f, 1.0f));
            const float n011 = Hash31(i + glm::vec3(0.0f, 1.0f, 1.0f));
            const float n111 = Hash31(i + glm::vec3(1.0f, 1.0f, 1.0f));
            const float nx00 = glm::mix(n000, n100, f.x);
            const float nx10 = glm::mix(n010, n110, f.x);
            const float nx01 = glm::mix(n001, n101, f.x);
            const float nx11 = glm::mix(n011, n111, f.x);
            return glm::mix(glm::mix(nx00, nx10, f.y), glm::mix(nx01, nx11, f.y), f.z);
        }

        float Fbm(glm::vec3 p) {
            float sum = 0.0f;
            float amplitude = 0.5f;
            for (int i = 0; i < 3; ++i) {
                sum += amplitude * ValueNoise(p);
                p = p * 2.03f + glm::vec3(13.1f, 7.7f, 5.3f);
                amplitude *= 0.5f;
            }
            return sum / 0.875f;
        }

        float SeedPhase(const PlanetDefinition& definition) {
            const double seed = static_cast<double>(definition.seed % 1000003ULL);
            return static_cast<float>(std::fmod(seed * 0.6180339887498949, 1.0));
        }

        using Json = nlohmann::json;

        bool FailAsset(std::string* error, const std::string& message) {
            if (error) *error = message;
            return false;
        }

        bool ReadAssetNumber(const Json& object, const char* key, float& out, bool required,
                             std::string* error, const std::string& path) {
            const auto it = object.find(key);
            if (it == object.end()) {
                if (required) return FailAsset(error, path + "." + key + " is required");
                return true;
            }
            if (!it->is_number() || !std::isfinite(it->get<double>()))
                return FailAsset(error, path + "." + key + " must be a finite number");
            const double value = it->get<double>();
            if (value < -std::numeric_limits<float>::max() || value > std::numeric_limits<float>::max())
                return FailAsset(error, path + "." + key + " is outside the float range");
            out = static_cast<float>(value);
            return true;
        }

        bool ReadAssetColor(const Json& object, const char* key, glm::vec3& out,
                            std::string* error, const std::string& path) {
            const auto it = object.find(key);
            if (it == object.end()) return true;
            if (!it->is_array() || it->size() != 3 ||
                !it->at(0).is_number() || !it->at(1).is_number() || !it->at(2).is_number())
                return FailAsset(error, path + "." + key + " must be an RGB array");
            const double r = it->at(0).get<double>();
            const double g = it->at(1).get<double>();
            const double b = it->at(2).get<double>();
            if (!std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b))
                return FailAsset(error, path + "." + key + " must contain finite numbers");
            out = glm::vec3(static_cast<float>(r), static_cast<float>(g), static_cast<float>(b));
            return true;
        }
    }

    bool PlanetBiomeAsset::Validate(std::string* error) const {
        if (schemaVersion != PlanetBiomeAssetSchemaVersion)
            return FailAsset(error, "Biome asset schema version " + std::to_string(schemaVersion) +
                " is not supported");
        if (id.empty()) return FailAsset(error, "Biome asset id must not be empty");
        if (!biome.Validate(error)) return false;
        if (!appearance.Validate(error)) return false;
        if (error) error->clear();
        return true;
    }

    bool ParsePlanetBiomeAssetJson(std::string_view text, PlanetBiomeAsset& out,
                                   std::string* error) {
        if (error) error->clear();
        try {
            const Json json = Json::parse(text.begin(), text.end());
            if (!json.is_object()) return FailAsset(error, "Biome asset must be a JSON object");
            PlanetBiomeAsset asset;
            const auto schema = json.find("SchemaVersion");
            if (schema == json.end() || !schema->is_number_integer())
                return FailAsset(error, "Biome asset SchemaVersion is required");
            const long long version = schema->get<long long>();
            if (version < 1 || version > static_cast<long long>(PlanetBiomeAssetSchemaVersion))
                return FailAsset(error, "Biome asset SchemaVersion is not supported");
            asset.schemaVersion = static_cast<uint32_t>(version);
            const auto id = json.find("Id");
            if (id == json.end() || !id->is_string() || id->get<std::string>().empty())
                return FailAsset(error, "Biome asset Id must be a non-empty string");
            asset.id = id->get<std::string>();
            if (const auto biome = json.find("Biome"); biome != json.end()) {
                if (!biome->is_object()) return FailAsset(error, "Biome asset Biome must be an object");
                if (!ReadAssetNumber(*biome, "RockSlopeStart", asset.biome.rockSlopeStart, false, error, "Biome") ||
                    !ReadAssetNumber(*biome, "RockSlopeEnd", asset.biome.rockSlopeEnd, false, error, "Biome") ||
                    !ReadAssetNumber(*biome, "RockNoiseInfluence", asset.biome.rockNoiseInfluence, false, error, "Biome") ||
                    !ReadAssetNumber(*biome, "RockHighlandReduction", asset.biome.rockHighlandReduction, false, error, "Biome") ||
                    !ReadAssetNumber(*biome, "HighlandAltitudeStart", asset.biome.highlandAltitudeStart, false, error, "Biome") ||
                    !ReadAssetNumber(*biome, "HighlandAltitudeEnd", asset.biome.highlandAltitudeEnd, false, error, "Biome") ||
                    !ReadAssetNumber(*biome, "HighlandNoiseInfluence", asset.biome.highlandNoiseInfluence, false, error, "Biome"))
                    return false;
            }
            if (const auto surface = json.find("Surface"); surface != json.end()) {
                if (!surface->is_object()) return FailAsset(error, "Biome asset Surface must be an object");
                if (!ReadAssetColor(*surface, "LowlandColor", asset.appearance.lowlandColor, error, "Surface") ||
                    !ReadAssetColor(*surface, "RockColor", asset.appearance.rockColor, error, "Surface") ||
                    !ReadAssetColor(*surface, "HighlandColor", asset.appearance.highlandColor, error, "Surface") ||
                    !ReadAssetNumber(*surface, "DetailStrength", asset.appearance.detailStrength, false, error, "Surface") ||
                    !ReadAssetNumber(*surface, "AtmosphereRimStrength", asset.appearance.atmosphereRimStrength, false, error, "Surface") ||
                    !ReadAssetNumber(*surface, "Roughness", asset.appearance.roughness, false, error, "Surface"))
                    return false;
            }
            if (!asset.Validate(error)) return false;
            out = std::move(asset);
            return true;
        } catch (const std::exception& exception) {
            return FailAsset(error, std::string("invalid biome asset JSON: ") + exception.what());
        }
    }

    std::string SerializePlanetBiomeAssetJson(const PlanetBiomeAsset& asset) {
        Json json;
        json["SchemaVersion"] = asset.schemaVersion;
        json["Id"] = asset.id;
        json["Biome"] = {
            {"RockSlopeStart", asset.biome.rockSlopeStart},
            {"RockSlopeEnd", asset.biome.rockSlopeEnd},
            {"RockNoiseInfluence", asset.biome.rockNoiseInfluence},
            {"RockHighlandReduction", asset.biome.rockHighlandReduction},
            {"HighlandAltitudeStart", asset.biome.highlandAltitudeStart},
            {"HighlandAltitudeEnd", asset.biome.highlandAltitudeEnd},
            {"HighlandNoiseInfluence", asset.biome.highlandNoiseInfluence}
        };
        json["Surface"] = {
            {"LowlandColor", {asset.appearance.lowlandColor.x, asset.appearance.lowlandColor.y, asset.appearance.lowlandColor.z}},
            {"RockColor", {asset.appearance.rockColor.x, asset.appearance.rockColor.y, asset.appearance.rockColor.z}},
            {"HighlandColor", {asset.appearance.highlandColor.x, asset.appearance.highlandColor.y, asset.appearance.highlandColor.z}},
            {"DetailStrength", asset.appearance.detailStrength},
            {"AtmosphereRimStrength", asset.appearance.atmosphereRimStrength},
            {"Roughness", asset.appearance.roughness}
        };
        return json.dump(2);
    }

    bool LoadPlanetBiomeAsset(const std::string& uri, PlanetBiomeAsset& out,
                              std::string* error) {
        const std::vector<char> bytes = VirtualFileSystem::Get().ReadFile(uri);
        if (bytes.empty()) return FailAsset(error, "Biome asset could not be read: " + uri);
        return ParsePlanetBiomeAssetJson(std::string_view(bytes.data(), bytes.size()), out, error);
    }

    bool SavePlanetBiomeAsset(const std::string& uri, const PlanetBiomeAsset& asset,
                              std::string* error) {
        if (!asset.Validate(error)) return false;
        const std::string text = SerializePlanetBiomeAssetJson(asset) + "\n";
        if (!VirtualFileSystem::Get().WriteFile(uri, text.data(), text.size()))
            return FailAsset(error, "Biome asset could not be written: " + uri);
        if (error) error->clear();
        return true;
    }

    bool ApplyPlanetBiomeAsset(const PlanetBiomeAsset& asset, PlanetDefinition& definition,
                               PlanetSurfaceAppearance& appearance, std::string* error) {
        if (!asset.Validate(error)) return false;
        definition.biome = asset.biome;
        appearance = asset.appearance;
        if (error) error->clear();
        return true;
    }

    PlanetBiomeAsset MakePlanetBiomeAsset(const std::string& id,
                                          const PlanetDefinition& definition,
                                          const PlanetSurfaceAppearance& appearance) {
        PlanetBiomeAsset asset;
        asset.id = id;
        asset.biome = definition.biome;
        asset.appearance = appearance;
        return asset;
    }

    PlanetBiomeSample SamplePlanetBiome(const PlanetDefinition& definition,
                                        const PlanetReferenceFrame& frame,
                                        glm::dvec3 worldPosition,
                                        uint64_t revision) {
        PlanetBiomeSample out;
        if (!ValidFrame(frame) || !FiniteVec3(worldPosition)) return out;
        std::string validationError;
        if (!definition.Validate(&validationError)) return out;

        const glm::dvec3 local = frame.ToLocal(worldPosition);
        if (!FiniteVec3(local)) return out;
        const double localLength = glm::length(local);
        if (!std::isfinite(localLength) || localLength <= 1e-9) return out;
        const glm::dvec3 localDirection = local / localLength;
        PlanetDensityField field(definition);
        const double surfaceRadius = field.SurfaceRadiusAt(localDirection);
        if (!std::isfinite(surfaceRadius) || surfaceRadius <= 0.0) return out;
        const glm::dvec3 localSurface = localDirection * surfaceRadius;
        glm::dvec3 localNormal = field.EvaluateGradient(localSurface);
        const double normalLength = glm::length(localNormal);
        if (!std::isfinite(normalLength) || normalLength <= 1e-9) {
            localNormal = localDirection;
        } else {
            localNormal /= normalLength;
        }
        const glm::dvec3 worldSurface = frame.ToWorld(localSurface);
        if (!FiniteVec3(worldSurface)) return out;
        const glm::dvec3 worldNormal = frame.ToWorldNormal(localNormal);
        const glm::dvec3 worldUp = frame.WorldUpAt(worldSurface);
        if (!FiniteVec3(worldNormal) || !FiniteVec3(worldUp)) return out;

        const float radius = std::max(definition.radius, 1.0f);
        const float amplitude = std::max(definition.amplitude, 1.0f);
        const float seedPhase = SeedPhase(definition);
        const float altitude = std::clamp(
            static_cast<float>((surfaceRadius - static_cast<double>(definition.radius)) /
                static_cast<double>(amplitude)), -0.35f, 1.25f);
        const float slope = std::clamp(
            1.0f - static_cast<float>(glm::dot(worldNormal, worldUp)), 0.0f, 1.0f);

        const glm::vec3 q = glm::vec3(localSurface / static_cast<double>(radius));
        const glm::vec3 seedOffset(seedPhase * 17.13f, seedPhase * 29.71f, seedPhase * 43.19f);
        const float broad = Fbm(q * 6.0f + seedOffset);
        const float mid = Fbm(q * 19.0f - seedOffset * 1.31f);

        const PlanetBiomeSettings& authored = definition.biome;
        float rock = std::clamp(
            glm::smoothstep(authored.rockSlopeStart, authored.rockSlopeEnd,
                slope + (mid - 0.5f) * authored.rockNoiseInfluence), 0.0f, 1.0f);
        float highland = std::clamp(
            glm::smoothstep(authored.highlandAltitudeStart, authored.highlandAltitudeEnd,
                altitude + (broad - 0.5f) * authored.highlandNoiseInfluence) *
                (1.0f - rock * authored.rockHighlandReduction), 0.0f, 1.0f);
        if (rock + highland > 1.0f) {
            const float scale = 1.0f / (rock + highland);
            rock *= scale;
            highland *= scale;
        }
        const float lowland = std::max(0.0f, 1.0f - rock - highland);
        const float total = lowland + rock + highland;
        if (total > 1e-6f) {
            const float inverse = 1.0f / total;
            out.lowlandWeight = lowland * inverse;
            out.rockWeight = rock * inverse;
            out.highlandWeight = highland * inverse;
        } else {
            out.lowlandWeight = 1.0f;
        }

        const float latitude = 1.0f - std::clamp(
            static_cast<float>(std::abs(localDirection.z)), 0.0f, 1.0f);
        const float altitudeClimate = std::clamp(altitude, 0.0f, 1.0f);
        const float moistureNoise = (broad - 0.5f) * 0.25f + (mid - 0.5f) * 0.15f;

        out.valid = true;
        out.position = worldSurface;
        out.normal = glm::vec3(worldNormal);
        out.up = glm::vec3(worldUp);
        out.revision = revision != 0 ? revision : PlanetSurfaceRevision(definition, frame);
        out.altitude = altitude;
        out.slope = slope;
        out.temperature = std::clamp(0.12f + 0.78f * latitude - altitudeClimate * 0.42f,
            0.0f, 1.0f);
        out.moisture = std::clamp(0.18f + 0.48f * out.lowlandWeight + 0.14f * latitude -
            0.22f * out.rockWeight + moistureNoise, 0.0f, 1.0f);
        if (out.rockWeight >= out.lowlandWeight && out.rockWeight >= out.highlandWeight)
            out.dominant = PlanetBiomeKind::Rock;
        else if (out.highlandWeight >= out.lowlandWeight)
            out.dominant = PlanetBiomeKind::Highland;
        else
            out.dominant = PlanetBiomeKind::Lowland;
        return out;
    }

    void PlanetBiomeLayerNames(std::vector<std::string>& out) {
        const std::string names[] = {
            std::string(SurfacePlanetLowlandLayerName),
            std::string(SurfacePlanetRockLayerName),
            std::string(SurfacePlanetHighlandLayerName)
        };
        for (const std::string& name : names) {
            if (std::find(out.begin(), out.end(), name) == out.end()) out.push_back(name);
        }
    }

    bool PlanetBiomeSurfaceSampler::Sample(const SurfaceQuery& query, SurfaceSample& out) const {
        out = {};
        const PlanetBiomeSample biome = SamplePlanetBiome(
            definition_, frame_, query.position, revision_);
        if (!biome.valid) return false;
        out.valid = true;
        out.position = biome.position;
        out.normal = biome.normal;
        out.up = biome.up;
        out.revision = biome.revision;
        out.layerCount = 3;
        out.layers[0] = {SurfaceLayerIdOf(SurfacePlanetLowlandLayerName), biome.lowlandWeight};
        out.layers[1] = {SurfaceLayerIdOf(SurfacePlanetRockLayerName), biome.rockWeight};
        out.layers[2] = {SurfaceLayerIdOf(SurfacePlanetHighlandLayerName), biome.highlandWeight};
        return true;
    }

    uint64_t PlanetBiomeSurfaceSampler::Revision() const {
        return revision_ != 0 ? revision_ : PlanetSurfaceRevision(definition_, frame_);
    }

    void PlanetBiomeSurfaceSampler::LayerNames(std::vector<std::string>& out) const {
        PlanetBiomeLayerNames(out);
    }

    bool PlanetBiomeSurfaceSampler::HasLayer(std::string_view name) const {
        return name == SurfacePlanetLowlandLayerName || name == SurfacePlanetRockLayerName ||
            name == SurfacePlanetHighlandLayerName;
    }

} // namespace Crescendo

#include <crescendo/PlanetBiome.hpp>
#include <crescendo/PlanetDensity.hpp>
#include <crescendo/PlanetSurface.hpp>

#include <algorithm>
#include <cmath>
#include <string>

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

        out.valid = true;
        out.position = worldSurface;
        out.normal = glm::vec3(worldNormal);
        out.up = glm::vec3(worldUp);
        out.revision = revision != 0 ? revision : PlanetSurfaceRevision(definition, frame);
        out.altitude = altitude;
        out.slope = slope;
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

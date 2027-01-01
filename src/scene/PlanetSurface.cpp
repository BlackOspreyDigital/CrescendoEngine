#include <crescendo/PlanetSurface.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace Crescendo {
    namespace {
        void HashU64(uint64_t& hash, uint64_t value) {
            for (int byte = 0; byte < 8; ++byte) {
                hash ^= (value >> (byte * 8)) & 0xffull;
                hash *= 1099511628211ull;
            }
        }

        void HashDouble(uint64_t& hash, double value) {
            if (!std::isfinite(value)) value = 0.0;
            if (value == 0.0) value = 0.0;
            uint64_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            HashU64(hash, bits);
        }

        void HashFloat(uint64_t& hash, float value) {
            if (!std::isfinite(value)) value = 0.0f;
            if (value == 0.0f) value = 0.0f;
            uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            HashU64(hash, bits);
        }

        bool FiniteVec3(glm::dvec3 value) {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        bool ValidFrame(const PlanetReferenceFrame& frame) {
            const double orientationLength = glm::length(frame.orientation);
            if (!std::isfinite(orientationLength) || orientationLength <= 1e-12) return false;
            if (!FiniteVec3(frame.origin) || !FiniteVec3(frame.scale)) return false;
            if (std::abs(frame.scale.x) <= 1e-12 || std::abs(frame.scale.y) <= 1e-12 ||
                std::abs(frame.scale.z) <= 1e-12) return false;
            return true;
        }
    }

    uint64_t PlanetSurfaceRevision(const PlanetDefinition& definition,
                                   const PlanetReferenceFrame& frame) {
        uint64_t hash = 14695981039346656037ull;
        HashU64(hash, definition.id);
        HashU64(hash, definition.seed);
        HashU64(hash, definition.revision);
        HashFloat(hash, definition.radius);
        HashFloat(hash, definition.amplitude);
        HashFloat(hash, definition.frequency);
        HashU64(hash, static_cast<uint64_t>(definition.octaves));
        HashU64(hash, static_cast<uint64_t>(definition.maxLOD));
        HashFloat(hash, definition.splitThreshold);
        HashFloat(hash, definition.caveAmplitude);
        HashFloat(hash, definition.caveFrequency);
        HashU64(hash, static_cast<uint64_t>(definition.caveOctaves));
        HashFloat(hash, definition.biome.rockSlopeStart);
        HashFloat(hash, definition.biome.rockSlopeEnd);
        HashFloat(hash, definition.biome.rockNoiseInfluence);
        HashFloat(hash, definition.biome.rockHighlandReduction);
        HashFloat(hash, definition.biome.highlandAltitudeStart);
        HashFloat(hash, definition.biome.highlandAltitudeEnd);
        HashFloat(hash, definition.biome.highlandNoiseInfluence);
        HashDouble(hash, frame.origin.x);
        HashDouble(hash, frame.origin.y);
        HashDouble(hash, frame.origin.z);
        HashDouble(hash, frame.orientation.w);
        HashDouble(hash, frame.orientation.x);
        HashDouble(hash, frame.orientation.y);
        HashDouble(hash, frame.orientation.z);
        HashDouble(hash, frame.scale.x);
        HashDouble(hash, frame.scale.y);
        HashDouble(hash, frame.scale.z);
        return hash;
    }

    bool SamplePlanetSurface(const PlanetDefinition& definition,
                             const PlanetReferenceFrame& frame,
                             const SurfaceQuery& query,
                             SurfaceSample& out,
                             uint64_t revision) {
        out = {};
        if (!std::isfinite(query.position.x) || !std::isfinite(query.position.y) ||
            !std::isfinite(query.position.z)) return false;
        if (!ValidFrame(frame)) return false;
        std::string validationError;
        if (!definition.Validate(&validationError)) return false;

        const glm::dvec3 local = frame.ToLocal(query.position);
        if (!FiniteVec3(local)) return false;
        const double localLength = glm::length(local);
        glm::dvec3 localDirection;
        if (std::isfinite(localLength) && localLength > 1e-9) {
            localDirection = local / localLength;
        } else {
            // At the exact center, fall back to the caller-provided up vector as
            // the requested radial direction.
            const glm::dvec3 up = glm::dvec3(query.up);
            if (!FiniteVec3(up) || !std::isfinite(glm::length(up)) ||
                glm::length(up) <= 1e-9) return false;
            const glm::dquat inverse = glm::normalize(glm::inverse(frame.orientation));
            localDirection = inverse * glm::normalize(up);
            const double directionLength = glm::length(localDirection);
            if (!std::isfinite(directionLength) || directionLength <= 1e-9) return false;
            localDirection /= directionLength;
        }

        PlanetDensityField field(definition);
        const double surfaceRadius = field.SurfaceRadiusAt(localDirection);
        if (!std::isfinite(surfaceRadius) || surfaceRadius <= 0.0) return false;
        const glm::dvec3 localSurface = localDirection * surfaceRadius;
        glm::dvec3 localNormal = field.EvaluateGradient(localSurface);
        const double normalLength = glm::length(localNormal);
        if (!std::isfinite(normalLength) || normalLength <= 1e-9) {
            localNormal = localDirection;
        } else {
            localNormal /= normalLength;
        }

        const glm::dvec3 worldPosition = frame.ToWorld(localSurface);
        if (!FiniteVec3(worldPosition)) return false;
        const glm::dvec3 worldNormal = frame.ToWorldNormal(localNormal);
        const glm::dvec3 radialUp = frame.WorldUpAt(worldPosition);
        if (!std::isfinite(glm::length(worldNormal)) || !std::isfinite(glm::length(radialUp)))
            return false;

        out.valid = true;
        out.position = worldPosition;
        out.normal = glm::vec3(worldNormal);
        out.up = glm::vec3(radialUp);
        out.revision = revision != 0 ? revision : PlanetSurfaceRevision(definition, frame);
        out.layerCount = 1;
        out.layers[0] = {SurfaceLayerIdOf(SurfacePlanetLayerName), 1.0f};
        return true;
    }

    void PlanetSurfaceSampler::LayerNames(std::vector<std::string>& out) const {
        if (std::find(out.begin(), out.end(), std::string(SurfacePlanetLayerName)) == out.end())
            out.emplace_back(SurfacePlanetLayerName);
    }

    glm::dvec3 PlanetGravityAt(const PlanetDefinition& definition,
                               const PlanetReferenceFrame& frame,
                               glm::dvec3 worldPosition,
                               float surfaceGravity) {
        if (!ValidFrame(frame) || !FiniteVec3(worldPosition)) return glm::dvec3(0.0);
        if (!std::isfinite(definition.radius) || definition.radius <= 0.0f ||
            !std::isfinite(surfaceGravity) || surfaceGravity <= 0.0f) return glm::dvec3(0.0);
        const glm::dvec3 offset = worldPosition - frame.origin;
        const double distance = glm::length(offset);
        if (!std::isfinite(distance) || distance <= 1e-9) return glm::dvec3(0.0);
        const double scaleMagnitude = (std::abs(frame.scale.x) + std::abs(frame.scale.y) +
            std::abs(frame.scale.z)) / 3.0;
        if (!std::isfinite(scaleMagnitude) || scaleMagnitude <= 1e-12) return glm::dvec3(0.0);
        const double worldRadius = static_cast<double>(definition.radius) * scaleMagnitude;
        const double ratio = distance / worldRadius;
        const double magnitude = static_cast<double>(surfaceGravity) *
            (ratio >= 1.0 ? (1.0 / (ratio * ratio)) : ratio);
        return -(offset / distance) * magnitude;
    }

} // namespace Crescendo

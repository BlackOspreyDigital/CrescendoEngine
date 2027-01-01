#include <crescendo/Planet.hpp>
#include <crescendo/BaseEntity.hpp>
#include <atomic>
#include <cmath>

namespace Crescendo {
    namespace {
        bool Fail(std::string* error, const std::string& message) {
            if (error) *error = message;
            return false;
        }

        bool Finite(double value) {
            return std::isfinite(value);
        }

        glm::dvec3 SafeScale(glm::dvec3 scale) {
            return {
                std::abs(scale.x) > 1e-12 ? scale.x : (scale.x < 0.0 ? -1e-12 : 1e-12),
                std::abs(scale.y) > 1e-12 ? scale.y : (scale.y < 0.0 ? -1e-12 : 1e-12),
                std::abs(scale.z) > 1e-12 ? scale.z : (scale.z < 0.0 ? -1e-12 : 1e-12)
            };
        }
    }

    bool PlanetDefinition::Validate(std::string* error) const {
        if (id == InvalidPlanetId)
            return Fail(error, "Planet id must be nonzero");
        if (!Finite(radius) || radius <= 0.0f)
            return Fail(error, "Radius must be finite and greater than zero");
        if (!Finite(amplitude) || amplitude < 0.0f)
            return Fail(error, "Amplitude must be finite and non-negative");
        if (!Finite(frequency) || frequency <= 0.0f)
            return Fail(error, "Frequency must be finite and greater than zero");
        if (octaves < 1 || octaves > 16)
            return Fail(error, "Octaves must be in [1, 16]");
        if (maxLOD < 0 || maxLOD > 16)
            return Fail(error, "MaxLOD must be in [0, 16]");
        if (!Finite(splitThreshold) || splitThreshold <= 0.0f)
            return Fail(error, "SplitThreshold must be finite and greater than zero");
        if (!Finite(caveAmplitude) || caveAmplitude < 0.0f)
            return Fail(error, "CaveAmplitude must be finite and non-negative");
        if (!Finite(caveFrequency) || caveFrequency <= 0.0f)
            return Fail(error, "CaveFrequency must be finite and greater than zero");
        if (caveOctaves < 1 || caveOctaves > 16)
            return Fail(error, "CaveOctaves must be in [1, 16]");
        if (!biome.Validate(error)) return false;
        if (error) error->clear();
        return true;
    }

    bool PlanetBiomeSettings::Validate(std::string* error) const {
        if (!Finite(rockSlopeStart) || !Finite(rockSlopeEnd) ||
            rockSlopeStart < 0.0f || rockSlopeEnd > 1.0f || rockSlopeEnd <= rockSlopeStart)
            return Fail(error, "Biome rock slope range must be finite, in [0, 1] and increasing");
        if (!Finite(rockNoiseInfluence) || rockNoiseInfluence < 0.0f || rockNoiseInfluence > 1.0f)
            return Fail(error, "Biome rock noise influence must be in [0, 1]");
        if (!Finite(rockHighlandReduction) || rockHighlandReduction < 0.0f ||
            rockHighlandReduction > 1.0f)
            return Fail(error, "Biome rock highland reduction must be in [0, 1]");
        if (!Finite(highlandAltitudeStart) || !Finite(highlandAltitudeEnd) ||
            highlandAltitudeStart < -1.0f || highlandAltitudeEnd > 2.0f ||
            highlandAltitudeEnd <= highlandAltitudeStart)
            return Fail(error, "Biome highland altitude range must be finite, in [-1, 2] and increasing");
        if (!Finite(highlandNoiseInfluence) || highlandNoiseInfluence < 0.0f ||
            highlandNoiseInfluence > 1.0f)
            return Fail(error, "Biome highland noise influence must be in [0, 1]");
        if (error) error->clear();
        return true;
    }

    bool PlanetSurfaceAppearance::Validate(std::string* error) const {
        if (!Finite(lowlandColor.x) || !Finite(lowlandColor.y) || !Finite(lowlandColor.z) ||
            !Finite(rockColor.x) || !Finite(rockColor.y) || !Finite(rockColor.z) ||
            !Finite(highlandColor.x) || !Finite(highlandColor.y) || !Finite(highlandColor.z))
            return Fail(error, "Surface colors must be finite");
        if (lowlandColor.x < 0.0f || lowlandColor.y < 0.0f || lowlandColor.z < 0.0f ||
            rockColor.x < 0.0f || rockColor.y < 0.0f || rockColor.z < 0.0f ||
            highlandColor.x < 0.0f || highlandColor.y < 0.0f || highlandColor.z < 0.0f)
            return Fail(error, "Surface colors must be non-negative");
        if (!Finite(detailStrength) || detailStrength < 0.0f || detailStrength > 2.0f)
            return Fail(error, "Surface detail strength must be in [0, 2]");
        if (!Finite(atmosphereRimStrength) || atmosphereRimStrength < 0.0f || atmosphereRimStrength > 4.0f)
            return Fail(error, "Atmosphere rim strength must be in [0, 4]");
        if (!Finite(roughness) || roughness < 0.04f || roughness > 1.0f)
            return Fail(error, "Surface roughness must be in [0.04, 1]");
        return true;
    }

    PlanetId PlanetAllocateId() {
        static std::atomic<PlanetId> next{1};
        return next.fetch_add(1, std::memory_order_relaxed);
    }

    PlanetReferenceFrame PlanetReferenceFrame::FromEntity(glm::dvec3 origin, glm::vec3 anglesDegrees,
                                                           glm::vec3 scale) {
        PlanetReferenceFrame frame;
        frame.origin = origin;
        frame.orientation = glm::normalize(glm::dquat(glm::radians(anglesDegrees)));
        frame.scale = glm::dvec3(scale);
        return frame;
    }

    PlanetReferenceFrame PlanetReferenceFrame::FromEntity(const CBaseEntity& entity) {
        return FromEntity(entity.origin, entity.angles, entity.scale);
    }

    glm::dvec3 PlanetReferenceFrame::ToWorld(glm::dvec3 planetLocal) const {
        return origin + orientation * (scale * planetLocal);
    }

    glm::dvec3 PlanetReferenceFrame::ToLocal(glm::dvec3 world) const {
        const glm::dquat inverseRotation = glm::normalize(glm::inverse(orientation));
        const glm::dvec3 rotated = inverseRotation * (world - origin);
        const glm::dvec3 safeScale = SafeScale(scale);
        return {rotated.x / safeScale.x, rotated.y / safeScale.y, rotated.z / safeScale.z};
    }

    glm::dvec3 PlanetReferenceFrame::ToWorldNormal(glm::dvec3 localNormal) const {
        const glm::dvec3 scaledNormal(
            std::abs(scale.x) > 1e-12 ? localNormal.x / scale.x : 0.0,
            std::abs(scale.y) > 1e-12 ? localNormal.y / scale.y : 0.0,
            std::abs(scale.z) > 1e-12 ? localNormal.z / scale.z : 0.0);
        const glm::dvec3 worldNormal = orientation * scaledNormal;
        const double length = glm::length(worldNormal);
        if (!Finite(length) || length <= 1e-12) {
            const glm::dvec3 fallback = orientation * glm::dvec3(0.0, 1.0, 0.0);
            const double fallbackLength = glm::length(fallback);
            return Finite(fallbackLength) && fallbackLength > 1e-12
                ? fallback / fallbackLength : glm::dvec3(0.0, 1.0, 0.0);
        }
        return worldNormal / length;
    }

    glm::dvec3 PlanetReferenceFrame::LocalUpAt(glm::dvec3 world) const {
        const glm::dvec3 local = ToLocal(world);
        const double length = glm::length(local);
        if (Finite(length) && length > 1e-12) return local / length;
        const glm::dvec3 fallback = glm::normalize(glm::inverse(orientation) * glm::dvec3(0.0, 1.0, 0.0));
        return glm::length(fallback) > 1e-12 ? fallback : glm::dvec3(0.0, 1.0, 0.0);
    }

    glm::dvec3 PlanetReferenceFrame::WorldUpAt(glm::dvec3 world) const {
        const glm::dvec3 local = ToLocal(world);
        const double length = glm::length(local);
        if (!Finite(length) || length <= 1e-12) {
            return glm::normalize(orientation * glm::dvec3(0.0, 1.0, 0.0));
        }
        const glm::dvec3 localUnit = local / length;
        const glm::dvec3 localNormal = glm::normalize(localUnit / SafeScale(scale));
        const glm::dvec3 worldNormal = orientation * localNormal;
        const double normalLength = glm::length(worldNormal);
        return Finite(normalLength) && normalLength > 1e-12
            ? worldNormal / normalLength
            : glm::normalize(orientation * glm::dvec3(0.0, 1.0, 0.0));
    }

    bool PlanetReferenceFrame::BuildTangentFrame(glm::dvec3 world, glm::dvec3& up, glm::dvec3& tangent,
                                                 glm::dvec3& bitangent, glm::dvec3 localReferenceAxis) const {
        const glm::dvec3 local = ToLocal(world);
        if (!Finite(glm::length(local)) || glm::length(local) <= 1e-12) return false;
        up = WorldUpAt(world);
        if (!Finite(glm::length(up)) || glm::length(up) <= 1e-12) return false;

        const glm::dvec3 candidates[4] = {
            localReferenceAxis,
            glm::dvec3(1.0, 0.0, 0.0),
            glm::dvec3(0.0, 1.0, 0.0),
            glm::dvec3(0.0, 0.0, 1.0)
        };
        for (const glm::dvec3& candidate : candidates) {
            if (glm::length(candidate) <= 1e-12) continue;
            const glm::dvec3 referenceWorld = orientation * candidate;
            const glm::dvec3 cross = glm::cross(referenceWorld, up);
            const double length = glm::length(cross);
            if (!Finite(length) || length <= 1e-9) continue;
            tangent = cross / length;
            const glm::dvec3 second = glm::cross(up, tangent);
            const double secondLength = glm::length(second);
            if (!Finite(secondLength) || secondLength <= 1e-9) continue;
            bitangent = second / secondLength;
            return true;
        }
        return false;
    }

    bool PlanetReferenceFrame::SampleSurfaceFrame(glm::dvec3 world, PlanetSurfaceFrame& out) const {
        out = {};
        const glm::dvec3 local = ToLocal(world);
        if (!Finite(glm::length(local)) || glm::length(local) <= 1e-12) return false;
        glm::dvec3 up;
        glm::dvec3 tangent;
        glm::dvec3 bitangent;
        if (!BuildTangentFrame(world, up, tangent, bitangent)) return false;
        out.valid = true;
        out.position = world;
        out.normal = up;
        out.tangent = tangent;
        out.bitangent = bitangent;
        return true;
    }
}

#include <crescendo/PlanetDensity.hpp>
#include <glm/gtc/noise.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace Crescendo {
    namespace {
        uint64_t MixSeed(uint64_t value) {
            value += 0x9E3779B97F4A7C15ull;
            value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
            value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
            return value ^ (value >> 31);
        }

        glm::vec3 SeedOffset(uint64_t seed) {
            if (seed == 0) return glm::vec3(0.0f);
            const auto component = [&](uint64_t channel) {
                const uint64_t value = MixSeed(seed ^ (channel * 0x9E3779B97F4A7C15ull));
                const float unit = static_cast<float>(value & 0xFFFFFFu) / static_cast<float>(0x1000000u);
                return (unit - 0.5f) * 64.0f;
            };
            return glm::vec3(component(1), component(2), component(3));
        }

        float NoiseFbm(const glm::vec3& point, int octaves, uint64_t seed) {
            const glm::vec3 offset = SeedOffset(seed);
            float value = 0.0f;
            float amplitude = 1.0f;
            float frequency = 1.0f;
            float weight = 0.0f;
            const int count = std::max(1, octaves);
            for (int i = 0; i < count; i++) {
                value += glm::simplex(point * frequency + offset) * amplitude;
                weight += amplitude;
                amplitude *= 0.5f;
                frequency *= 2.0f;
            }
            return weight > 1e-6f ? value / weight : 0.0f;
        }

        float TerrainNoise(const PlanetDefinition& definition, const glm::vec3& direction) {
            const float angularFrequency = std::max(0.05f,
                definition.frequency * std::max(definition.radius, 1.0f));
            const glm::vec3 offset = SeedOffset(definition.seed);
            float fbm = 0.0f;
            float ridge = 0.0f;
            float weight = 0.0f;
            float amplitude = 1.0f;
            float frequency = angularFrequency;
            const int count = std::max(1, definition.octaves);
            for (int i = 0; i < count; i++) {
                const float n = glm::simplex(direction * frequency + offset);
                // Blend ordinary fBm with a ridged octave so peaks and valleys
                // are more readable than the original single-layer blobs.
                const float r = 1.0f - std::abs(n);
                const float ridged = r * r * 2.0f - 1.0f;
                fbm += n * amplitude;
                ridge += ridged * amplitude;
                weight += amplitude;
                amplitude *= 0.5f;
                frequency *= 2.0f;
            }
            const float blended = weight > 1e-6f ? (0.55f * fbm + 0.45f * ridge) / weight : 0.0f;
            return std::clamp(blended, -1.0f, 1.0f);
        }
    }

    PlanetDensityField::PlanetDensityField(const PlanetDefinition& definition) : definition_(definition) {}

    glm::dvec3 PlanetDensityField::EvaluateGradient(glm::dvec3 localPosition, double step) const {
        if (!std::isfinite(localPosition.x) || !std::isfinite(localPosition.y) ||
            !std::isfinite(localPosition.z)) return glm::dvec3(0.0);
        if (!std::isfinite(step) || step <= 0.0)
            step = std::max(1.0, std::max(definition_.radius, 1.0f) * 1e-4);
        const double dx = static_cast<double>(Evaluate(localPosition + glm::dvec3(step, 0.0, 0.0))) -
            static_cast<double>(Evaluate(localPosition - glm::dvec3(step, 0.0, 0.0)));
        const double dy = static_cast<double>(Evaluate(localPosition + glm::dvec3(0.0, step, 0.0))) -
            static_cast<double>(Evaluate(localPosition - glm::dvec3(0.0, step, 0.0)));
        const double dz = static_cast<double>(Evaluate(localPosition + glm::dvec3(0.0, 0.0, step))) -
            static_cast<double>(Evaluate(localPosition - glm::dvec3(0.0, 0.0, step)));
        const glm::dvec3 gradient(dx, dy, dz);
        if (!std::isfinite(gradient.x) || !std::isfinite(gradient.y) || !std::isfinite(gradient.z))
            return glm::dvec3(0.0);
        return gradient / (2.0 * step);
    }

    float PlanetDensityField::TerrainDisplacement(glm::dvec3 localDirection) const {
        const double length = glm::length(localDirection);
        if (!std::isfinite(length) || length <= 1e-12) return 0.0f;
        const glm::vec3 direction = glm::vec3(localDirection / length);
        return definition_.amplitude * TerrainNoise(definition_, direction);
    }

    float PlanetDensityField::SurfaceRadiusAt(glm::dvec3 localDirection) const {
        return definition_.radius + TerrainDisplacement(localDirection);
    }

    float PlanetDensityField::Evaluate(glm::dvec3 localPosition) const {
        const double radialDistance = glm::length(localPosition);
        if (!std::isfinite(radialDistance)) return std::numeric_limits<float>::quiet_NaN();
        if (radialDistance <= 1e-9) {
            return -definition_.radius - definition_.amplitude - definition_.caveAmplitude;
        }
        const glm::dvec3 direction = localPosition / radialDistance;
        const double surfaceRadius = definition_.radius +
            definition_.amplitude * TerrainNoise(definition_, glm::vec3(direction));
        double density = radialDistance - surfaceRadius;

        if (definition_.caveAmplitude > 0.0f && radialDistance < surfaceRadius) {
            const glm::vec3 cavePoint = glm::vec3(localPosition) * definition_.caveFrequency;
            const float caveNoise = NoiseFbm(cavePoint, definition_.caveOctaves,
                definition_.seed ^ 0xC4A7E123ull);
            const double carve = std::clamp((static_cast<double>(caveNoise) - 0.20) / 0.65, 0.0, 1.0);
            const double depth = std::max(0.0, surfaceRadius - radialDistance);
            const double shell = std::clamp(depth / std::max(definition_.caveAmplitude, 1.0f), 0.0, 1.0);
            density += static_cast<double>(definition_.caveAmplitude) * carve * shell;
        }
        return static_cast<float>(density);
    }
}

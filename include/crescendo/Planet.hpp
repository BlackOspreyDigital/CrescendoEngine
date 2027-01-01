#pragma once
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cstdint>
#include <string>

namespace Crescendo {

    inline constexpr uint32_t PlanetSchemaVersion = 7;
    using PlanetId = uint64_t;
    inline constexpr PlanetId InvalidPlanetId = 0;

    class CBaseEntity;

    // Authored biome classification controls. Defaults reproduce the original
    // procedural lowland/rock/highland balance; changing them changes the
    // normalized biome weights consumed by surface materials and scatter
    // filters without changing terrain geometry.
    struct PlanetBiomeSettings {
        float rockSlopeStart = 0.24f;
        float rockSlopeEnd = 0.60f;
        float rockNoiseInfluence = 0.30f;
        float rockHighlandReduction = 0.55f;
        float highlandAltitudeStart = 0.56f;
        float highlandAltitudeEnd = 0.86f;
        float highlandNoiseInfluence = 0.16f;

        bool Validate(std::string* error = nullptr) const;
    };

    // Persistent planet identity and procedural definition. The preview
    // generator and future chunked terrain both consume this same contract.
    struct PlanetDefinition {
        PlanetId id = InvalidPlanetId;
        uint64_t seed = 0;
        uint64_t revision = 0;
        float radius = 50000.0f;
        float amplitude = 2000.0f;
        float frequency = 0.00005f;
        int octaves = 4;
        int maxLOD = 5;
        float splitThreshold = 1.25f;
        // Volumetric cave carving is opt-in; zero keeps the preview as a
        // surface-only planet while the density field remains fully 3D.
        float caveAmplitude = 0.0f;
        float caveFrequency = 0.0005f;
        int caveOctaves = 2;
        PlanetBiomeSettings biome;

        bool Validate(std::string* error = nullptr) const;
    };

    // Renderer-facing planetary surface palette and procedural detail controls.
    // The native renderer derives macro variation (regolith/rock/highland
    // blending) and local relief from these values plus a deterministic seed.
    struct PlanetSurfaceAppearance {
        glm::vec3 lowlandColor{0.36f, 0.38f, 0.34f};
        glm::vec3 rockColor{0.20f, 0.19f, 0.17f};
        glm::vec3 highlandColor{0.78f, 0.82f, 0.86f};
        float detailStrength = 0.55f;
        float atmosphereRimStrength = 1.0f;
        float roughness = 0.92f;

        bool Validate(std::string* error = nullptr) const;
    };

    // Public surface frame for future planetary queries and vegetation. All
    // vectors are world-space; local-up is the radial direction in the planet's
    // local frame, rotated by the frame orientation.
    struct PlanetSurfaceFrame {
        bool valid = false;
        glm::dvec3 position{0.0};
        glm::dvec3 normal{0.0};
        glm::dvec3 tangent{0.0};
        glm::dvec3 bitangent{0.0};
    };

    // Rigid-plus-scale planet transform. Planet-local coordinates are stored
    // in double precision; generated chunk/render meshes will consume local
    // float coordinates in later phases. The current preview uses local +Y as
    // the planet axis, matching VoxelGenerator.
    struct PlanetReferenceFrame {
        glm::dvec3 origin{0.0};
        glm::dquat orientation{1.0, 0.0, 0.0, 0.0};
        glm::dvec3 scale{1.0, 1.0, 1.0};

        static PlanetReferenceFrame FromEntity(glm::dvec3 origin, glm::vec3 anglesDegrees,
                                               glm::vec3 scale = glm::vec3(1.0f));
        static PlanetReferenceFrame FromEntity(const CBaseEntity& entity);

        glm::dvec3 ToWorld(glm::dvec3 planetLocal) const;
        glm::dvec3 ToLocal(glm::dvec3 world) const;
        glm::dvec3 ToWorldNormal(glm::dvec3 localNormal) const;
        glm::dvec3 LocalUpAt(glm::dvec3 world) const;
        glm::dvec3 WorldUpAt(glm::dvec3 world) const;

        // Builds a deterministic orthonormal tangent frame at a world point.
        // Reference direction is expressed in planet-local coordinates and
        // falls back through other axes when parallel to the radial normal.
        bool BuildTangentFrame(glm::dvec3 world, glm::dvec3& up, glm::dvec3& tangent,
                               glm::dvec3& bitangent,
                               glm::dvec3 localReferenceAxis = glm::dvec3(0.0, 0.0, 1.0)) const;
        bool SampleSurfaceFrame(glm::dvec3 world, PlanetSurfaceFrame& out) const;
    };

    PlanetId PlanetAllocateId();

} // namespace Crescendo

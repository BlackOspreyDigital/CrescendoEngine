#pragma once
#include "scene/Component.hpp"
#include "VoxelSettings.hpp"
#include <crescendo/Planet.hpp>
#include <crescendo/PlanetStreaming.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <string>

namespace Crescendo::Voxel {
    inline constexpr uint32_t PlanetComponentSchemaVersion = PlanetSchemaVersion;

    struct PlanetMeshDiagnostics {
        int generatorVersion = 0;
        int rings = 0;
        int sectors = 0;
        int gridResolution = 0;
        uint64_t seed = 0;
        uint32_t evaluatedCells = 0;
        uint32_t chunkCount = 0;
        uint32_t vertexCount = 0;
        uint32_t indexCount = 0;
        uint32_t triangleCount = 0;
        uint32_t skippedDegenerateTriangles = 0;
        uint32_t normalFallbacks = 0;
        uint32_t nonFiniteNormals = 0;
    };

    class VoxelPlanetComponent : public Component {
    public:
        VoxelPlanetComponent() {
            settings.id = PlanetAllocateId();
        }

        VoxelSettings settings;

        // Preview-only generation controls. Phase 12C replaces this static
        // preview with the volumetric chunk generator.
        int previewResolution = 64;
        PlanetMeshDiagnostics diagnostics;

        // Atmosphere scattering parameters
        float atmosphereCeiling = 1.02f;
        float atmosphereFloor = 0.0f;
        float atmosphereIntensity = 15.0f;
        glm::vec3 rayleigh = glm::vec3(0.015f, 0.035f, 0.075f);
        float mie = 0.003f;

        PlanetSurfaceAppearance appearance;

        // Planet-owned surface chunk streaming settings and runtime selection state.
        // cameraLocalPosition is filled by the renderer each frame and is not serialized.
        PlanetChunkHierarchySettings streamingHierarchy;
        PlanetChunkSelectionSettings streamingSelection;
        PlanetStreamingSettings streaming;

        PlanetReferenceFrame ReferenceFrame() const;
        bool Validate(std::string* error = nullptr) const;

        std::string GetName() const override { return "Voxel Planet"; }
        void DrawInspectorUI() override {}
    };
}

#pragma once
#include "scene/Component.hpp"
#include "VoxelSettings.hpp"
#include <crescendo/Planet.hpp>
#include <crescendo/PlanetGrove.hpp>
#include <crescendo/PlanetStreaming.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <vector>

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

    struct PlanetGroveScatterLayer {
        bool enabled = true;
        std::string recipe;
        PlanetGroveScatterStreamingSettings streaming;
        // Runtime-only per-layer Engine diagnostics. Not serialized.
        bool active = false;
        std::string providerId;
        uint32_t providerPlacements = 0;
        PlanetGroveScatterStreamingStats stats;
        std::string error;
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
        // Optional project-VFS biome asset bound to this planet. Loading applies
        // the asset's biome settings and surface palette; the content hash is
        // runtime cache state used by RefreshBiomeAsset for hot reload.
        std::string biomeAssetPath;
        uint64_t biomeAssetHash = 0;
        // Asset identifier parsed from or created for the bound asset (runtime-only).
        std::string biomeAssetId;
        // Runtime-only direction sampled by the inspector biome preview.
        glm::vec3 biomePreviewDirection{0.3f, -0.5f, 0.8f};

        // Planet-owned surface chunk streaming settings and runtime selection state.
        // cameraLocalPosition is filled by the renderer each frame and is not serialized.
        PlanetChunkHierarchySettings streamingHierarchy;
        PlanetChunkSelectionSettings streamingSelection;
        PlanetStreamingSettings streaming;

        // Optional planet-owned Grove scatter orchestration layers. Each recipe
        // id is resolved against Scene::vegetation.scatterRecipes() at runtime.
        std::vector<PlanetGroveScatterLayer> planetScatterLayers;

        // Runtime-only Engine scatter diagnostics aggregated across layers.
        bool planetScatterActive = false;
        std::string planetScatterProviderId;
        uint32_t planetScatterProviderPlacements = 0;
        PlanetGroveScatterStreamingStats planetScatterStats;
        std::string planetScatterError;

        PlanetReferenceFrame ReferenceFrame() const;
        bool Validate(std::string* error = nullptr) const;
        bool LoadBiomeAsset(const std::string& uri, std::string* error = nullptr);
        bool SaveBiomeAsset(std::string* error = nullptr);
        // Creates or overwrites a biome asset at `uri` from current settings
        // and binds it to this component. `assetId` must be non-empty.
        bool CreateBiomeAsset(const std::string& uri, const std::string& assetId,
                              std::string* error = nullptr);
        bool RefreshBiomeAsset(bool force = false, std::string* error = nullptr);

        std::string GetName() const override { return "Voxel Planet"; }
        void DrawInspectorUI() override {}
    };
}

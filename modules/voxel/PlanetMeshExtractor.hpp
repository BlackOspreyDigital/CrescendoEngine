#pragma once
#include "VoxelGenerator.hpp"
#include <crescendo/PlanetDensity.hpp>
#include <crescendo/PlanetChunk.hpp>

namespace Crescendo::Voxel {
    class PlanetMeshExtractor {
    public:
        static ChunkMesh GeneratePlanetPreview(const VoxelSettings& settings, int resolution);
        static ChunkMesh ExtractVolume(const PlanetDensityField& field, glm::dvec3 minCorner,
                                       glm::dvec3 maxCorner, int resolution);
        static ChunkMesh ExtractChunk(const PlanetDensityField& field,
                                      const PlanetChunkHierarchy& hierarchy,
                                      const PlanetChunkKey& key, int cellsPerChunk,
                                      uint8_t transitionMask = 0);

        // Deterministic selected-region LOD preview used by tests/diagnostics.
        // `debugLodColors` writes per-LOD vertex colors for open debug captures;
        // normal previews use neutral vertex color.
        static ChunkMesh GenerateHierarchyPreview(
            const VoxelSettings& settings,
            const PlanetChunkSelectionSettings& selection,
            const PlanetChunkHierarchySettings& hierarchySettings = {},
            int cellsPerChunk = 6,
            bool debugLodColors = false,
            bool addBoundarySkirts = true);
    };
}

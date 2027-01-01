#pragma once
#include <glm/glm.hpp>
#include <vector>
#include <cstdint>
#include "VoxelSettings.hpp"
#include "servers/rendering/Vertex.hpp"

namespace Crescendo::Voxel {
    inline constexpr int PlanetGeneratorVersion = 2;

    struct ChunkMesh {
        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices;
        bool hasGeometry = false;

        // Preview-generation diagnostics. These are intentionally kept on the
        // mesh so editor/debug overlays and tests do not have to recompute them.
        int generatorVersion = 0;
        int rings = 0;
        int sectors = 0;
        int gridResolution = 0;
        uint64_t seed = 0;
        uint32_t evaluatedCells = 0;
        uint32_t chunkCount = 0;
        uint32_t triangleCount = 0;
        uint32_t skippedDegenerateTriangles = 0;
        uint32_t normalFallbacks = 0;
        uint32_t nonFiniteNormals = 0;
    };

    class VoxelGenerator {
    public:
        static float EvaluateDensity(const glm::vec3& worldPos, const VoxelSettings& settings);
        static ChunkMesh GeneratePlanetMesh(const VoxelSettings& settings, int resolution = 32);
        static ChunkMesh GenerateSphereMesh(float radius, int resolution = 32);
    };
}

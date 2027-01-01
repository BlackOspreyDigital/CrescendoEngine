#include "VoxelGenerator.hpp"
#include "PlanetMeshExtractor.hpp"
#include <crescendo/PlanetDensity.hpp>

namespace Crescendo::Voxel {
    float VoxelGenerator::EvaluateDensity(const glm::vec3& worldPos, const VoxelSettings& settings) {
        return PlanetDensityField(settings).Evaluate(glm::dvec3(worldPos));
    }

    ChunkMesh VoxelGenerator::GeneratePlanetMesh(const VoxelSettings& settings, int resolution) {
        return PlanetMeshExtractor::GeneratePlanetPreview(settings, resolution);
    }

    ChunkMesh VoxelGenerator::GenerateSphereMesh(float radius, int resolution) {
        VoxelSettings settings;
        settings.radius = radius;
        settings.amplitude = 0.0f;
        settings.octaves = 1;
        settings.caveAmplitude = 0.0f;
        settings.seed = 0;
        return PlanetMeshExtractor::GeneratePlanetPreview(settings, resolution);
    }
}

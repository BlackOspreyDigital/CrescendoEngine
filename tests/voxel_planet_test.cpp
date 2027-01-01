#include "modules/voxel/VoxelGenerator.hpp"
#include "modules/voxel/PlanetMeshExtractor.hpp"
#include "modules/voxel/VoxelSettings.hpp"
#include <crescendo/PlanetDensity.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace Crescendo::Voxel;

namespace {
void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

uint64_t MixHash(uint64_t hash, uint64_t value) {
    hash ^= value;
    hash *= 1099511628211ull;
    return hash;
}

uint64_t HashFloat(uint64_t hash, float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return MixHash(hash, bits);
}

uint64_t HashMesh(const ChunkMesh& mesh) {
    uint64_t hash = 1469598103934665603ull;
    hash = MixHash(hash, mesh.vertices.size());
    for (const Vertex& vertex : mesh.vertices) {
        hash = HashFloat(hash, vertex.pos.x);
        hash = HashFloat(hash, vertex.pos.y);
        hash = HashFloat(hash, vertex.pos.z);
        hash = HashFloat(hash, vertex.normal.x);
        hash = HashFloat(hash, vertex.normal.y);
        hash = HashFloat(hash, vertex.normal.z);
        hash = HashFloat(hash, vertex.color.x);
        hash = HashFloat(hash, vertex.texCoord.x);
        hash = HashFloat(hash, vertex.texCoord.y);
    }
    hash = MixHash(hash, mesh.indices.size());
    for (uint32_t index : mesh.indices) hash = MixHash(hash, index);
    return hash;
}

VoxelSettings TestSettings(uint64_t seed) {
    VoxelSettings settings;
    settings.radius = 1000.0f;
    settings.amplitude = 120.0f;
    settings.frequency = 0.01f;
    settings.octaves = 3;
    settings.seed = seed;
    return settings;
}

void CheckDeterministicSeed() {
    const ChunkMesh first = VoxelGenerator::GeneratePlanetMesh(TestSettings(0), 32);
    const ChunkMesh second = VoxelGenerator::GeneratePlanetMesh(TestSettings(0), 32);
    Require(first.hasGeometry && second.hasGeometry, "generated planet has no geometry");
    Require(first.generatorVersion == PlanetGeneratorVersion && second.generatorVersion == PlanetGeneratorVersion,
            "generator version was not recorded");
    Require(first.seed == 0 && second.seed == 0, "seed was not recorded on the mesh");
    Require(HashMesh(first) == HashMesh(second), "same seed produced different preview meshes");

    const ChunkMesh different = VoxelGenerator::GeneratePlanetMesh(TestSettings(42), 32);
    Require(different.seed == 42, "nonzero seed was not recorded on the mesh");
    Require(HashMesh(different) != HashMesh(first), "different seeds produced identical preview meshes");

    const float densityA = VoxelGenerator::EvaluateDensity({1000.0f, 0.0f, 0.0f}, TestSettings(0));
    const float densityA2 = VoxelGenerator::EvaluateDensity({1000.0f, 0.0f, 0.0f}, TestSettings(0));
    const float densityB = VoxelGenerator::EvaluateDensity({1000.0f, 0.0f, 0.0f}, TestSettings(42));
    Require(std::isfinite(densityA) && densityA == densityA2, "density evaluation is not deterministic");
    Require(densityA != densityB, "different seeds produced identical density evaluation");
}

void CheckMeshValidity(int resolution) {
    const ChunkMesh mesh = VoxelGenerator::GeneratePlanetMesh(TestSettings(123), resolution);
    Require(mesh.hasGeometry, "resolution " + std::to_string(resolution) + " produced no geometry");
    Require(mesh.vertices.size() == mesh.indices.size(), "preview vertices/indices are not one-to-one");
    Require(mesh.indices.size() % 3 == 0 && mesh.indices.size() > 0, "index count is not a triangle multiple");
    Require(mesh.triangleCount == static_cast<uint32_t>(mesh.indices.size() / 3),
            "triangle diagnostic does not match index count");
    Require(mesh.gridResolution > 0 && mesh.evaluatedCells ==
            static_cast<uint32_t>(mesh.gridResolution) * static_cast<uint32_t>(mesh.gridResolution) *
            static_cast<uint32_t>(mesh.gridResolution), "grid diagnostics are inconsistent");
    Require(mesh.nonFiniteNormals == 0, "generator reported non-finite normals");
    for (uint32_t index : mesh.indices) {
        Require(index < mesh.vertices.size(), "mesh index out of bounds");
    }
    for (size_t i = 0; i < mesh.vertices.size(); i += 3) {
        const Vertex& a = mesh.vertices[i];
        const Vertex& b = mesh.vertices[i + 1];
        const Vertex& c = mesh.vertices[i + 2];
        for (const Vertex* vertex : {&a, &b, &c}) {
            Require(std::isfinite(vertex->pos.x) && std::isfinite(vertex->pos.y) && std::isfinite(vertex->pos.z),
                    "non-finite vertex position");
            Require(std::isfinite(vertex->normal.x) && std::isfinite(vertex->normal.y) &&
                    std::isfinite(vertex->normal.z), "non-finite vertex normal");
            const float normalLength = glm::length(vertex->normal);
            Require(std::isfinite(normalLength) && normalLength > 0.99f && normalLength < 1.01f,
                    "vertex normal is not normalized");
            Require(vertex->texCoord.x >= 0.0f && vertex->texCoord.x <= 1.0f &&
                    vertex->texCoord.y >= 0.0f && vertex->texCoord.y <= 1.0f,
                    "preview UV is outside [0, 1]");
        }
        const glm::vec3 cross = glm::cross(b.pos - a.pos, c.pos - a.pos);
        Require(std::isfinite(glm::length(cross)) && glm::length(cross) > 1e-6f,
                "emitted degenerate triangle");
    }

    const float radius = TestSettings(123).radius;
    bool sawNorth = false;
    bool sawSouth = false;
    for (const Vertex& vertex : mesh.vertices) {
        if (vertex.pos.y > radius * 0.5f) sawNorth = true;
        if (vertex.pos.y < -radius * 0.5f) sawSouth = true;
    }
    Require(sawNorth && sawSouth, "volumetric extraction did not cover both planet hemispheres");
}

void CheckDensityFieldAndCaves() {
    const VoxelSettings settings = TestSettings(99);
    const Crescendo::PlanetDensityField field(settings);
    Require(!field.HasCaves(), "default density field unexpectedly enabled caves");
    const glm::dvec3 surfaceDirection(1.0, 0.0, 0.0);
    const double surfaceRadius = field.SurfaceRadiusAt(surfaceDirection);
    Require(std::isfinite(surfaceRadius), "surface radius is not finite");
    Require(field.Evaluate(glm::dvec3(surfaceDirection) * (surfaceRadius + 20.0)) > 0.0f,
            "outside density is not positive");
    Require(field.Evaluate(glm::dvec3(surfaceDirection) * (surfaceRadius - 20.0)) < 0.0f,
            "inside density is not negative");

    VoxelSettings caveSettings = settings;
    caveSettings.radius = 100.0f;
    caveSettings.amplitude = 10.0f;
    caveSettings.frequency = 0.02f;
    caveSettings.caveAmplitude = 20.0f;
    caveSettings.caveFrequency = 0.08f;
    caveSettings.caveOctaves = 2;
    const Crescendo::PlanetDensityField caves(caveSettings);
    Require(caves.HasCaves(), "cave amplitude did not enable volumetric caves");
    bool foundDifference = false;
    bool foundCarvedAir = false;
    VoxelSettings solidSettings = caveSettings;
    solidSettings.caveAmplitude = 0.0f;
    const Crescendo::PlanetDensityField solid(solidSettings);
    for (int z = -5; z <= 5 && !foundCarvedAir; ++z) {
        for (int y = -5; y <= 5 && !foundCarvedAir; ++y) {
            for (int x = -5; x <= 5 && !foundCarvedAir; ++x) {
                const glm::dvec3 point(x * 9.0, y * 9.0, z * 9.0);
                const float withCaves = caves.Evaluate(point);
                const float withoutCaves = solid.Evaluate(point);
                if (withCaves != withoutCaves) foundDifference = true;
                if (withCaves > 0.0f && withoutCaves < 0.0f) foundCarvedAir = true;
            }
        }
    }
    Require(foundDifference, "cave settings did not affect a volumetric sample");
    (void)foundCarvedAir;

    const ChunkMesh caveMesh = PlanetMeshExtractor::ExtractVolume(
        caves, {-130.0, -130.0, -130.0}, {130.0, 130.0, 130.0}, 24);
    Require(caveMesh.hasGeometry && caveMesh.nonFiniteNormals == 0,
            "volumetric cave extraction produced no valid geometry");
}

void CheckSphereMesh() {
    const ChunkMesh mesh = VoxelGenerator::GenerateSphereMesh(100.0f, 16);
    Require(mesh.hasGeometry, "sphere mesh has no geometry");
    Require(mesh.nonFiniteNormals == 0, "sphere mesh has non-finite normals");
    Require(mesh.generatorVersion == PlanetGeneratorVersion, "sphere generator version was not recorded");
    for (const Vertex& vertex : mesh.vertices) {
        Require(std::isfinite(vertex.pos.x) && std::isfinite(vertex.pos.y) && std::isfinite(vertex.pos.z),
                "sphere vertex is not finite");
        Require(std::isfinite(glm::length(vertex.normal)) && glm::length(vertex.normal) > 0.99f,
                "sphere normal is invalid");
    }
    const ChunkMesh tiny = VoxelGenerator::GeneratePlanetMesh(TestSettings(7), 0);
    Require(tiny.hasGeometry && tiny.nonFiniteNormals == 0, "resolution clamp did not produce finite geometry");
}

} // namespace

int main() {
    try {
        CheckDeterministicSeed();
        for (int resolution : {8, 16, 32, 64}) CheckMeshValidity(resolution);
        CheckDensityFieldAndCaves();
        CheckSphereMesh();
        std::cout << "voxel planet generator tests passed\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "voxel planet generator test failed: " << exception.what() << "\n";
        return 1;
    }
}

#include <crescendo/PlanetCollision.hpp>
#include <crescendo/PlanetDensity.hpp>
#include <crescendo/PlanetSurface.hpp>
#include <crescendo/PlanetStreaming.hpp>
#include <crescendo/Scene.hpp>

#include "modules/voxel/PlanetMeshExtractor.hpp"
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include "servers/physics/PhysicsServer.hpp"

#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

using namespace Crescendo;

namespace {
void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

PlanetDefinition TestPlanet() {
    PlanetDefinition definition;
    definition.id = PlanetAllocateId();
    definition.seed = 42;
    definition.radius = 1000.0f;
    definition.amplitude = 100.0f;
    definition.frequency = 0.0015f;
    definition.octaves = 3;
    definition.maxLOD = 4;
    definition.splitThreshold = 1.25f;
    return definition;
}

class TrackingRenderSink final : public PlanetChunkSink {
public:
    uint64_t AcquireChunk(const PlanetChunkKey&, uint64_t,
                          std::vector<Vertex>&&, std::vector<uint32_t>&&) override {
        const uint64_t handle = next_++;
        active_.insert(handle);
        return handle;
    }
    void ReleaseChunk(uint64_t handle) override {
        if (handle == 0) return;
        Require(active_.erase(handle) == 1, "render sink released an unknown/stale chunk handle");
    }
    std::size_t Active() const { return active_.size(); }
    std::size_t Acquires() const { return next_ - 1; }

private:
    uint64_t next_ = 1;
    std::unordered_set<uint64_t> active_;
};

bool CastPlanetRay(PhysicsServer& physics, glm::dvec3 start, glm::dvec3 displacement) {
    const JPH::RRayCast ray(JPH::RVec3(start.x, start.y, start.z),
        JPH::Vec3(displacement.x, displacement.y, displacement.z));
    JPH::RayCastResult hit;
    return physics.physicsSystem->GetNarrowPhaseQuery().CastRay(ray, hit);
}

void CheckSurfaceSamplingAndGravity() {
    const PlanetDefinition definition = TestPlanet();
    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {5000.0, -2000.0, 3000.0}, {15.0f, -25.0f, 35.0f}, {1.25f, 1.25f, 1.25f});
    const PlanetDensityField field(definition);
    const glm::dvec3 localDirection = glm::normalize(glm::dvec3(1.0, 2.0, -0.5));
    const double localSurfaceRadius = field.SurfaceRadiusAt(localDirection);
    const glm::dvec3 expectedWorld = frame.ToWorld(localDirection * localSurfaceRadius);
    const glm::dvec3 radialWorld = glm::normalize(
        frame.orientation * (frame.scale * localDirection));

    SurfaceQuery query;
    query.position = expectedWorld + radialWorld * 75.0;
    query.up = glm::vec3(radialWorld);
    SurfaceSample sample;
    Require(SamplePlanetSurface(definition, frame, query, sample),
            "planet surface sample failed");
    Require(sample.valid, "planet surface sample is not valid");
    Require(glm::length(sample.position - expectedWorld) < 1e-4,
            "planet surface sample returned the wrong radial position");
    Require(std::abs(glm::length(sample.normal) - 1.0f) < 1e-4f,
            "planet surface normal is not unit length");
    Require(std::abs(glm::length(sample.up) - 1.0f) < 1e-4f,
            "planet surface up is not unit length");
    Require(glm::dot(sample.up, glm::vec3(radialWorld)) > 0.999f,
            "planet surface up does not follow the radial frame direction");
    Require(glm::dot(sample.normal, sample.up) > 0.0f,
            "planet terrain normal points inward");
    Require(sample.layerCount == 1 &&
            sample.Weight(SurfaceLayerIdOf(SurfacePlanetLayerName)) == 1.0f,
            "planet surface layer weight is wrong");
    Require(sample.revision == PlanetSurfaceRevision(definition, frame) &&
            sample.revision != 0, "planet surface revision is wrong");

    PlanetDefinition revised = definition;
    ++revised.revision;
    Require(PlanetSurfaceRevision(revised, frame) != sample.revision,
            "planet revision did not change the surface revision");

    PlanetSurfaceSampler sampler(definition, frame, 1234);
    SurfaceSample samplerSample;
    Require(sampler.Sample(query, samplerSample) && samplerSample.revision == 1234,
            "PlanetSurfaceSampler did not sample with its explicit revision");
    std::vector<std::string> names;
    sampler.LayerNames(names);
    Require(std::find(names.begin(), names.end(), "planet") != names.end(),
            "PlanetSurfaceSampler did not expose the planet layer");
    Require(sampler.HasLayer("planet"), "PlanetSurfaceSampler missing planet layer query");

    SurfaceQuery centerQuery;
    centerQuery.position = frame.origin;
    centerQuery.up = glm::vec3(frame.orientation * glm::dvec3(0.0, 1.0, 0.0));
    SurfaceSample centerSample;
    Require(SamplePlanetSurface(definition, frame, centerQuery, centerSample),
            "center query with a fallback up did not sample");
    const glm::dvec3 centerDirection = glm::normalize(glm::dvec3(0.0, 1.0, 0.0));
    const glm::dvec3 expectedCenter = frame.ToWorld(
        centerDirection * static_cast<double>(field.SurfaceRadiusAt(centerDirection)));
    Require(glm::length(centerSample.position - expectedCenter) < 1e-4,
            "center query fallback direction was ignored");

    SurfaceQuery invalidCenter;
    invalidCenter.position = frame.origin;
    invalidCenter.up = {0.0f, 0.0f, 0.0f};
    SurfaceSample invalidSample;
    Require(!SamplePlanetSurface(definition, frame, invalidCenter, invalidSample),
            "center query without a direction unexpectedly succeeded");
    PlanetDefinition invalidDefinition = definition;
    invalidDefinition.radius = 0.0f;
    Require(!SamplePlanetSurface(invalidDefinition, frame, query, invalidSample),
            "invalid planet definition unexpectedly sampled");

    // Scene-level surface provider integration.
    Scene scene;
    CBaseEntity* entity = scene.CreateEntity("prop_dynamic");
    auto* planet = entity->AddComponent<Voxel::VoxelPlanetComponent>();
    planet->settings = definition;
    entity->origin = frame.origin;
    entity->angles = {15.0f, -25.0f, 35.0f};
    entity->scale = {1.25f, 1.25f, 1.25f};
    scene.RefreshCaches();
    SurfaceSample sceneSample;
    Require(scene.SampleSurface(query, sceneSample) && sceneSample.valid,
            "Scene::SampleSurface did not sample the planet");
    Require(sceneSample.Weight(SurfaceLayerIdOf(SurfacePlanetLayerName)) == 1.0f,
            "Scene planet sample missing planet layer");
    Require(scene.HasSurfaceLayer("planet"), "Scene does not report the planet layer");
    const uint64_t initialRevision = scene.SurfaceRevision();
    planet->settings.revision = 7;
    Require(scene.SurfaceRevision() != initialRevision,
            "Scene surface revision did not notice a planet revision change");

    // Inverse-square gravity and inside-surface clamping.
    const PlanetDefinition gravityDefinition = TestPlanet();
    const PlanetReferenceFrame identity;
    const glm::dvec3 surfacePoint(gravityDefinition.radius, 0.0, 0.0);
    const glm::dvec3 surfaceGravity = PlanetGravityAt(gravityDefinition, identity, surfacePoint, 10.0f);
    Require(std::abs(glm::length(surfaceGravity) - 10.0f) < 1e-4f,
            "surface gravity magnitude is wrong");
    Require(glm::dot(glm::normalize(surfaceGravity), glm::dvec3(-1.0, 0.0, 0.0)) > 0.999,
            "surface gravity does not point toward the planet center");
    const glm::dvec3 highGravity = PlanetGravityAt(
        gravityDefinition, identity, {gravityDefinition.radius * 2.0, 0.0, 0.0}, 10.0f);
    Require(std::abs(glm::length(highGravity) - 2.5f) < 1e-4f,
            "inverse-square gravity is wrong at two radii");
    const glm::dvec3 innerGravity = PlanetGravityAt(
        gravityDefinition, identity, {gravityDefinition.radius * 0.5, 0.0, 0.0}, 10.0f);
    Require(std::abs(glm::length(innerGravity) - 5.0f) < 1e-4f,
            "inside-planet gravity clamping is wrong");
    Require(glm::length(PlanetGravityAt(gravityDefinition, identity, {0.0, 0.0, 0.0}, 10.0f)) == 0.0,
            "center gravity should be zero");
    Require(glm::length(PlanetGravityAt(invalidDefinition, identity, surfacePoint, 10.0f)) == 0.0,
            "invalid planet gravity should be zero");
}

void CheckCollisionGeneration() {
    PlanetDefinition definition = TestPlanet();
    definition.radius = 250.0f;
    definition.amplitude = 25.0f;
    definition.frequency = 0.004f;
    definition.octaves = 2;
    definition.maxLOD = 1;
    PlanetChunkHierarchySettings hierarchySettings;
    hierarchySettings.cellsPerChunk = 4;
    hierarchySettings.maxLevel = 1;
    hierarchySettings.radialBandCount = 1;
    const PlanetChunkHierarchy hierarchy(definition, hierarchySettings);
    const PlanetChunkKey key = hierarchy.RootKey(PlanetCubeFace::PositiveX);
    const PlanetDensityField field(definition);
    const Voxel::ChunkMesh mesh = Voxel::PlanetMeshExtractor::ExtractChunk(
        field, hierarchy, key, 4);
    Require(mesh.hasGeometry && !mesh.vertices.empty() && mesh.indices.size() >= 3,
            "collision test chunk extraction produced no mesh");

    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {5000.0, -3000.0, 2000.0}, {0.0f, 0.0f, 30.0f}, {1.0f, 1.0f, 1.0f});
    const uint32_t a = mesh.indices[0];
    const uint32_t b = mesh.indices[1];
    const uint32_t c = mesh.indices[2];
    const glm::dvec3 localSurface = (glm::dvec3(mesh.vertices[a].pos) +
        glm::dvec3(mesh.vertices[b].pos) + glm::dvec3(mesh.vertices[c].pos)) / 3.0;
    const glm::dvec3 worldSurface = frame.ToWorld(localSurface);
    const glm::dvec3 radialWorld = glm::normalize(
        frame.orientation * (frame.scale * glm::normalize(localSurface)));

    PhysicsServer physics;
    physics.Initialize();
    {
        PhysicsPlanetChunkCollisionSink sink(physics, frame);
        const uint64_t handle = sink.AcquireChunk(key, 1, mesh.vertices, mesh.indices);
        Require(handle != 0 && sink.ColliderCount() == 1,
                "PhysicsPlanetChunkCollisionSink did not create a collider");

        const glm::dvec3 start = worldSurface + radialWorld * 60.0;
        const glm::dvec3 displacement = -radialWorld * 160.0;
        Require(CastPlanetRay(physics, start, displacement),
                "Jolt ray did not hit the generated planet chunk collider");

        PlanetReferenceFrame movedFrame = frame;
        movedFrame.origin += glm::dvec3(400.0, 0.0, 0.0);
        sink.SetReferenceFrame(movedFrame);
        Require(!CastPlanetRay(physics, start, displacement),
                "moved planet collider still blocks rays at its old transform");
        const glm::dvec3 movedStart = frame.ToWorld(localSurface) +
            glm::dvec3(400.0, 0.0, 0.0) + radialWorld * 60.0;
        Require(CastPlanetRay(physics, movedStart, displacement),
                "moved planet collider does not block rays at its new transform");

        sink.ReleaseChunk(handle);
        Require(sink.ColliderCount() == 0, "planet collider was not released");
        sink.ReleaseChunk(handle);
        Require(!CastPlanetRay(physics, start, displacement),
                "released planet collider still blocks rays");
    }
    {
        TrackingRenderSink renderSink;
        PhysicsPlanetChunkCollisionSink collisionSink(physics, frame);
        PlanetChunkSelectionSettings selection;
        selection.cameraLocalPosition = {500.0, 0.0, 0.0};
        selection.maxLevel = 1;
        selection.maxChunks = 8;
        selection.splitThreshold = 0.2f;
        selection.hysteresis = 0.1f;
        PlanetStreamingSettings streaming;
        streaming.workerThreads = 2;
        streaming.maxPendingJobs = 8;
        streaming.cellsPerChunk = 4;
        streaming.maxResidentChunks = 8;
        streaming.maxUploadsPerUpdate = 8;
        streaming.maxUploadBytesPerUpdate = 16ULL * 1024ULL * 1024ULL;
        PlanetChunkStreamer streamer(definition, hierarchySettings, selection, streaming,
            &renderSink, &collisionSink);
        PlanetStreamingStats stats;
        for (int attempt = 0; attempt < 3000; ++attempt) {
            streamer.Update(selection.cameraLocalPosition);
            stats = streamer.Stats();
            if (stats.residentChunks > 0 && stats.pendingJobs == 0 &&
                collisionSink.ColliderCount() == stats.residentChunks) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        Require(stats.residentChunks > 0, "streamer produced no resident chunks");
        Require(renderSink.Active() == stats.residentChunks,
                "render sink residency does not match streamer residency");
        Require(collisionSink.ColliderCount() == stats.residentChunks,
                "collision sink residency does not match streamer residency");
        streamer.Shutdown();
        Require(renderSink.Active() == 0 && collisionSink.ColliderCount() == 0,
                "streamer shutdown leaked render or collision chunk handles");
        streamer.SetCollisionSink(nullptr);
        Require(collisionSink.ColliderCount() == 0,
                "clearing the collision sink left colliders behind");
    }
    physics.Cleanup();
}

} // namespace

int main() {
    try {
        CheckSurfaceSamplingAndGravity();
        CheckCollisionGeneration();
        std::cout << "planet collision and surface tests passed\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "planet collision and surface tests failed: " << exception.what() << "\n";
        return 1;
    }
}

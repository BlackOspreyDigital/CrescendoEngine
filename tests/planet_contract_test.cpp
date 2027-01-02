#include <crescendo/Camera.hpp>
#include <crescendo/IRenderer.hpp>
#include <crescendo/Planet.hpp>
#include <crescendo/PlanetBiome.hpp>
#include <crescendo/Scene.hpp>
#include <crescendo/VirtualFileSystem.hpp>
#include "IO/PlanetSceneSerializer.hpp"
#include "IO/SceneSerializer.hpp"
#include "modules/atmosphere/AtmosphericClouds.hpp"
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include "modules/voxel/VoxelGenerator.hpp"
#include "scene/components/MeshRendererComponent.hpp"
#include "scene/components/TransformComponent.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

using namespace Crescendo;
namespace fs = std::filesystem;

namespace {
void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

class FakeRenderer final : public IRenderer {
public:
    bool initialize(DisplayServer*) override { return true; }
    bool isInitialized() const override { return true; }
    void shutdown() override {}
    void render(Scene*, SceneManager*, EngineState&, const ProjectFrame&) override {}
    Camera* GetMainCamera() override { return nullptr; }
    int acquireMesh(const std::string&, const std::string&, const std::vector<Vertex>&,
                    const std::vector<uint32_t>&) override {
        return ++nextMesh;
    }
    int setProceduralMesh(int meshID, const std::vector<Vertex>& vertices,
                          const std::vector<uint32_t>& indices) override {
        if (vertices.empty() || indices.empty()) return 0;
        return meshID >= 0 ? meshID : ++nextMesh;
    }
    bool updateMesh(int, const std::vector<Vertex>&) override { return true; }
    int acquireTexture(const std::string&) override { return 0; }

private:
    int nextMesh = 0;
};

struct TempProject {
    fs::path root;
    TempProject() {
        static std::atomic<uint64_t> sequence{1};
        root = fs::temp_directory_path() /
            ("crescendo-planet-contract-" +
             std::to_string(static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count())) +
             "-" + std::to_string(sequence.fetch_add(1)));
        fs::create_directories(root);
        VirtualFileSystem::Get().SetProjectRoot(root.string());
    }
    ~TempProject() {
        VirtualFileSystem::Get().ClearProjectRoot();
        std::error_code error;
        fs::remove_all(root, error);
    }
};

void CheckDefinitionValidation() {
    PlanetDefinition definition;
    definition.id = PlanetAllocateId();
    std::string error;
    Require(definition.Validate(&error), "default planet definition should be valid: " + error);

    PlanetDefinition invalid = definition;
    invalid.id = InvalidPlanetId;
    Require(!invalid.Validate(&error), "zero planet id was accepted");

    invalid = definition;
    invalid.radius = 0.0f;
    Require(!invalid.Validate(&error), "zero radius was accepted");

    invalid = definition;
    invalid.frequency = -1.0f;
    Require(!invalid.Validate(&error), "negative frequency was accepted");

    invalid = definition;
    invalid.octaves = 99;
    Require(!invalid.Validate(&error), "invalid octave count was accepted");

    invalid = definition;
    invalid.splitThreshold = 0.0f;
    Require(!invalid.Validate(&error), "zero split threshold was accepted");
}

void CheckReferenceFramePrecision() {
    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {6371000.0, -1234567.25, 987654.5}, {20.0f, -35.0f, 12.5f}, {1.0f, 1.0f, 1.0f});
    const double distances[] = {1000.0, 10000.0, 100000.0, 1000000.0, 6371000.0, 10000000.0};
    for (double distance : distances) {
        const glm::dvec3 local(distance * 0.31, distance * 0.73, -distance * 0.61);
        const glm::dvec3 world = frame.ToWorld(local);
        const glm::dvec3 roundTrip = frame.ToLocal(world);
        const double error = glm::length(roundTrip - local);
        Require(std::isfinite(error) && error < 1e-6,
                "reference-frame round trip lost precision at distance " + std::to_string(distance));
    }

    const glm::dvec3 worldSurface = frame.ToWorld({25000.0, 0.0, 0.0});
    glm::dvec3 up;
    glm::dvec3 tangent;
    glm::dvec3 bitangent;
    Require(frame.BuildTangentFrame(worldSurface, up, tangent, bitangent),
            "tangent frame could not be built at the planet surface");
    const auto closeToOne = [](double value) { return std::abs(value - 1.0) < 1e-9; };
    const auto closeToZero = [](double value) { return std::abs(value) < 1e-9; };
    Require(closeToOne(glm::length(up)) && closeToOne(glm::length(tangent)) &&
            closeToOne(glm::length(bitangent)), "surface frame basis is not normalized");
    Require(closeToZero(glm::dot(up, tangent)) && closeToZero(glm::dot(up, bitangent)) &&
            closeToZero(glm::dot(tangent, bitangent)), "surface frame basis is not orthogonal");

    PlanetSurfaceFrame surface;
    Require(frame.SampleSurfaceFrame(worldSurface, surface) && surface.valid,
            "surface frame sampling failed");
    Require(glm::length(surface.position - worldSurface) < 1e-9,
            "surface frame position was not preserved");
    Require(closeToOne(glm::length(surface.normal)) && closeToOne(glm::length(surface.tangent)) &&
            closeToOne(glm::length(surface.bitangent)), "sample surface frame is not normalized");
    Require(closeToZero(glm::dot(surface.normal, surface.tangent)),
            "sample surface normal and tangent are not orthogonal");

    PlanetSurfaceFrame center;
    Require(!frame.SampleSurfaceFrame(frame.origin, center) && !center.valid,
            "planet center should not have a valid surface frame");
}

void CheckCloudFrame() {
    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {18000.0, 18000.0, 0.0}, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f});
    const glm::dvec3 localSurface = glm::normalize(glm::dvec3(-1.0, -1.0, 0.0)) * 25000.0;
    const glm::dvec3 camera = frame.ToWorld(localSurface);
    AtmosphericCloudFrame cloud;
    Require(MakePlanetCloudFrame(frame, camera, 25000.0, cloud),
            "planet cloud frame was not created");
    Require(cloud.planet && glm::length(cloud.up - frame.WorldUpAt(camera)) < 1e-6,
            "planet cloud up did not follow the surface normal");
    Require(std::abs(glm::dot(cloud.up, cloud.tangent)) < 1e-6 &&
            std::abs(glm::dot(cloud.up, cloud.bitangent)) < 1e-6 &&
            std::abs(glm::dot(cloud.tangent, cloud.bitangent)) < 1e-6,
            "planet cloud frame axes are not orthonormal");
    Require(std::abs(cloud.cameraChart.z -
                    (glm::length(camera - frame.origin) - 25000.0)) < 1e-3,
            "planet cloud altitude was not measured above the base sphere");
    Require(cloud.cameraWorld == camera && std::abs(cloud.baseRadiusWorld - 25000.0) < 1e-6 &&
            cloud.planetFrame.origin == frame.origin,
            "planet cloud frame did not retain planet anchoring metadata");

    const PlanetReferenceFrame rotated = PlanetReferenceFrame::FromEntity(
        {18000.0, 18000.0, 0.0}, {25.0f, 40.0f, 70.0f}, {1.0f, 1.0f, 1.0f});
    const glm::dvec3 rotatedCamera = rotated.ToWorld(localSurface);
    Require(MakePlanetCloudFrame(rotated, rotatedCamera, 25000.0, cloud) &&
            glm::dot(cloud.up, glm::dvec3(0.0, 0.0, 1.0)) < 0.95,
            "planet cloud frame did not follow the rotated planet");

    const AtmosphericCloudFrame planar = MakePlanarCloudFrame({1.0, 2.0, 3.0});
    Require(!planar.planet && planar.cameraChart == glm::dvec3(1.0, 2.0, 3.0) &&
            planar.up == glm::dvec3(0.0, 0.0, 1.0) &&
            planar.tangent == glm::dvec3(1.0, 0.0, 0.0) &&
            planar.bitangent == glm::dvec3(0.0, 1.0, 0.0),
            "planar cloud frame changed the default world axes");

    SkyCloudControls controls;
    AtmosphericCloudFrame floorFrame = planar;
    floorFrame.floorAltitude = -120.0;
    controls.height = 300.0f;
    controls.heightOffset = 30.0f;
    Require(std::abs(CloudAltitudeShift(floorFrame, controls) - (-35.0)) < 1e-6,
            "cloud altitude shift did not place the base layer above the voxel floor");
}

void CheckSphericalCloudField() {
    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {18000.0, 18000.0, 0.0}, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f});
    const glm::dvec3 localSurface = glm::normalize(glm::dvec3(-1.0, -1.0, 0.0)) * 25000.0;
    const glm::dvec3 camera = frame.ToWorld(localSurface);
    AtmosphericCloudFrame cloud;
    Require(MakePlanetCloudFrame(frame, camera, 25000.0, cloud),
            "planet cloud frame was not created for field validation");
    cloud.floorAltitude = -120.0;
    SkyCloudControls controls;
    controls.height = 245.0f;
    AtmosphericCloudField field;
    const std::array<glm::vec4, 6> planes{};
    const std::uint32_t count = field.Update(true, SkyCloudType::Cumulus, 0.0f, controls,
        0.0, cloud, glm::vec3(0.0, 0.0, 1.0), planes);
    Require(count > 0 && field.LightingCount() > 0 &&
            field.LightingCount() <= AtmosphericCloudField::maxSprites,
            "planet cloud field did not produce spherical cloud sprites");
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& sprite = field.Data()[i];
        const glm::dvec3 centerRelative(sprite.centerAndRoll.x, sprite.centerAndRoll.y, sprite.centerAndRoll.z);
        Require(std::isfinite(centerRelative.x) && std::isfinite(centerRelative.y) &&
                std::isfinite(centerRelative.z),
                "spherical cloud sprite position was not finite");
        const double radius = glm::length((camera + centerRelative) - frame.origin);
        Require(radius > 25000.0, "spherical cloud sprite was placed below the planet base sphere");
    }
}

void CheckCameraDoublePosition() {
    Camera camera;
    const glm::dvec3 large(6371000.125, -1234567.75, 987654.5);
    camera.SetPositionDouble(large);
    Require(camera.GetPositionDouble() == large,
            "camera double position accessor truncated a large-world coordinate");
}

void CheckSceneCacheLifecycle() {
    Scene scene;
    auto* entity = scene.CreateEntity("prop_dynamic");
    entity->AddComponent<Voxel::VoxelPlanetComponent>();
    scene.RefreshCaches();
    Require(scene.planets.size() == 1 && scene.planets[0] == entity,
            "Scene did not populate the planet cache");
    scene.DeleteEntity(entity->index);
    Require(scene.planets.empty(), "Scene planet cache retained a deleted planet");

    auto* second = scene.CreateEntity("prop_dynamic");
    second->AddComponent<Voxel::VoxelPlanetComponent>();
    scene.RefreshCaches();
    Require(scene.planets.size() == 1, "Scene planet cache did not refresh after re-creation");
    scene.Clear();
    Require(scene.planets.empty(), "Scene planet cache retained cleared planets");
}

void CheckSerializationRoundTrip() {
    TempProject project;
    Scene scene;
    FakeRenderer renderer;
    CBaseEntity* entity = scene.CreateEntity("prop_dynamic");
    entity->targetName = "Contract Planet";
    entity->origin = {6371000.25, -1234567.5, 987654.75};
    entity->angles = {12.5f, -33.0f, 7.25f};
    entity->scale = {1.0f, 1.0f, 1.0f};
    auto* planet = entity->AddComponent<Voxel::VoxelPlanetComponent>();
    const PlanetId expectedId = planet->settings.id;
    planet->settings.seed = 424242;
    planet->settings.revision = 7;
    planet->settings.radius = 25000.0f;
    planet->settings.amplitude = 1500.0f;
    planet->settings.frequency = 0.00007f;
    planet->settings.octaves = 5;
    planet->settings.biome.rockSlopeStart = 0.18f;
    planet->settings.biome.rockSlopeEnd = 0.52f;
    planet->settings.biome.rockNoiseInfluence = 0.22f;
    planet->settings.biome.rockHighlandReduction = 0.41f;
    planet->settings.biome.highlandAltitudeStart = 0.48f;
    planet->settings.biome.highlandAltitudeEnd = 0.91f;
    planet->settings.biome.highlandNoiseInfluence = 0.12f;
    planet->streaming.enabled = true;
    planet->streaming.generateCollision = true;
    planet->streaming.workerThreads = 3;
    planet->streaming.maxPendingJobs = 12;
    planet->streaming.cellsPerChunk = 5;
    planet->streaming.maxResidentChunks = 48;
    planet->streaming.maxResidentBytes = 24ULL * 1024ULL * 1024ULL;
    planet->streaming.maxReadyBytes = 12ULL * 1024ULL * 1024ULL;
    planet->streaming.maxUploadsPerUpdate = 6;
    planet->streaming.parentRetention = false;
    planet->streaming.teleportDistance = 0.3f;
    planet->streamingHierarchy.cellsPerChunk = 5;
    planet->streamingHierarchy.maxLevel = 4;
    planet->streamingHierarchy.radialBandCount = 2;
    planet->streamingSelection.minLevel = 1;
    planet->streamingSelection.maxLevel = 4;
    planet->streamingSelection.maxChunks = 18;
    planet->streamingSelection.splitThreshold = 0.2f;
    planet->streamingSelection.hysteresis = 0.15f;
    planet->streamingSelection.lodBias = 0.75f;
    planet->streamingSelection.targetPixelSize = 96.0f;
    planet->streamingSelection.viewportHeight = 1080.0f;
    planet->streamingSelection.verticalFovDegrees = 72.0f;
    planet->streamingSelection.maxViewDistance = 250000.0;
    Voxel::PlanetGroveScatterLayer oakLayer;
    oakLayer.enabled = true;
    oakLayer.recipe = "planet_oak_scatter";
    oakLayer.streaming.loadRadius = 900.0;
    oakLayer.streaming.unloadRadius = 1200.0;
    oakLayer.streaming.maxResidentCells = 9;
    oakLayer.streaming.maxResidentInstances = 777;
    oakLayer.streaming.async = true;
    oakLayer.streaming.workerThreads = 2;
    oakLayer.streaming.maxPendingJobs = 5;
    oakLayer.streaming.requireResidentTerrain = true;
    oakLayer.streaming.placement.presets = {{"project://assets/oak.tree", 3.0},
        {"project://assets/pine.tree", 1.0}};
    oakLayer.streaming.placement.normalAlignment = 0.35;
    oakLayer.streaming.placement.randomYaw = false;
    planet->planetScatterLayers.push_back(oakLayer);
    Voxel::PlanetGroveScatterLayer pineLayer;
    pineLayer.enabled = false;
    pineLayer.recipe = "planet_pine_scatter";
    pineLayer.streaming.loadRadius = 640.0;
    pineLayer.streaming.unloadRadius = 768.0;
    pineLayer.streaming.maxResidentCells = 4;
    pineLayer.streaming.maxResidentInstances = 128;
    planet->planetScatterLayers.push_back(pineLayer);
    planet->settings.maxLOD = 4;
    planet->settings.splitThreshold = 1.5f;
    planet->settings.caveAmplitude = 900.0f;
    planet->settings.caveFrequency = 0.0008f;
    planet->settings.caveOctaves = 3;
    planet->previewResolution = 32;
    planet->atmosphereCeiling = 1.04f;
    planet->atmosphereFloor = -120.0f;
    planet->atmosphereIntensity = 8.5f;
    planet->rayleigh = {0.02f, 0.04f, 0.08f};
    planet->mie = 0.004f;
    planet->appearance.lowlandColor = {0.31f, 0.35f, 0.30f};
    planet->appearance.rockColor = {0.17f, 0.16f, 0.15f};
    planet->appearance.highlandColor = {0.82f, 0.85f, 0.88f};
    planet->appearance.detailStrength = 0.7f;
    planet->appearance.atmosphereRimStrength = 1.35f;
    planet->appearance.roughness = 0.88f;
    scene.environment.enableStarMap = true;
    scene.environment.starMapIntensity = 2.25f;
    scene.environment.primaryPlanetId = expectedId;
    scene.environment.skyCloudControls.height = 520.0f;
    scene.environment.skyCloudControls.heightOffset = 40.0f;
    scene.RefreshCaches();
    Require(scene.planets.size() == 1, "planet cache was not populated before serialization");

    const fs::path scenePath = project.root / "scene.json";
    SceneSerializer writer(&scene, &renderer);
    Require(writer.Serialize(scenePath.string()), "planet scene serialization failed");
    std::string validationError;
    Require(SceneSerializer::ValidateProjectFile(scenePath.string(), project.root.string(), &validationError),
            "serialized planet scene failed validation: " + validationError);

    // Malformed schema, bounds, identity and frame records are rejected by preflight validation.
    nlohmann::json saved;
    {
        std::ifstream input(scenePath);
        input >> saved;
    }
    Require(saved.at("Entities").at(0).contains("Planet"), "planet record was not written");
    nlohmann::json invalidId = saved;
    invalidId["Entities"][0]["Planet"]["Id"] = 0;
    Require(!PlanetSceneSerializer::Validate(invalidId["Entities"][0]["Planet"], &validationError),
            "zero planet id passed validation");
    nlohmann::json invalidRadius = saved;
    invalidRadius["Entities"][0]["Planet"]["Radius"] = -1.0;
    Require(!PlanetSceneSerializer::Validate(invalidRadius["Entities"][0]["Planet"], &validationError),
            "negative planet radius passed validation");
    nlohmann::json invalidSchema = saved;
    invalidSchema["Entities"][0]["Planet"]["SchemaVersion"] = 999;
    Require(!PlanetSceneSerializer::Validate(invalidSchema["Entities"][0]["Planet"], &validationError),
            "unsupported planet schema version passed validation");
    nlohmann::json invalidFrame = saved;
    invalidFrame["Entities"][0]["Planet"]["ReferenceFrame"].erase("Origin");
    Require(!PlanetSceneSerializer::Validate(invalidFrame["Entities"][0]["Planet"], &validationError),
            "incomplete planet reference frame passed validation");
    nlohmann::json invalidRoughness = saved;
    invalidRoughness["Entities"][0]["Planet"]["SurfaceRoughness"] = 2.0;
    Require(!PlanetSceneSerializer::Validate(invalidRoughness["Entities"][0]["Planet"], &validationError),
            "out-of-range planet surface roughness passed validation");
    nlohmann::json invalidBiome = saved;
    invalidBiome["Entities"][0]["Planet"]["Biome"]["RockSlopeEnd"] = 0.1;
    Require(!PlanetSceneSerializer::Validate(invalidBiome["Entities"][0]["Planet"], &validationError),
            "invalid authored biome range passed validation");
    nlohmann::json invalidBiomeShape = saved;
    invalidBiomeShape["Entities"][0]["Planet"]["Biome"] = "invalid";
    Require(!PlanetSceneSerializer::Validate(invalidBiomeShape["Entities"][0]["Planet"], &validationError),
            "non-object authored biome record passed validation");
    nlohmann::json legacy = saved;
    legacy["Entities"][0]["Planet"]["SchemaVersion"] = 1;
    legacy["Entities"][0]["Planet"].erase("CaveAmplitude");
    legacy["Entities"][0]["Planet"].erase("CaveFrequency");
    legacy["Entities"][0]["Planet"].erase("CaveOctaves");
    legacy["Entities"][0]["Planet"].erase("Biome");
    legacy["Entities"][0]["Planet"].erase("Streaming");
    legacy["Entities"][0]["Planet"].erase("Scatter");
    legacy["Entities"][0]["Planet"].erase("SurfaceLowlandColor");
    legacy["Entities"][0]["Planet"].erase("SurfaceRockColor");
    legacy["Entities"][0]["Planet"].erase("SurfaceHighlandColor");
    legacy["Entities"][0]["Planet"].erase("SurfaceDetailStrength");
    legacy["Entities"][0]["Planet"].erase("AtmosphereRimStrength");
    legacy["Entities"][0]["Planet"].erase("SurfaceRoughness");
    Require(PlanetSceneSerializer::Validate(legacy["Entities"][0]["Planet"], &validationError),
            "schema v1 planet record became invalid after adding cave fields: " + validationError);
    nlohmann::json legacySingleScatter = saved;
    legacySingleScatter["Entities"][0]["Planet"]["SchemaVersion"] = 8;
    legacySingleScatter["Entities"][0]["Planet"]["Scatter"] = {
        {"Enabled", true},
        {"Recipe", "legacy_oak"},
        {"LoadRadius", 321.0},
        {"UnloadRadius", 432.0},
        {"MaxResidentCells", 3},
        {"MaxResidentInstances", 64},
        {"Async", false},
        {"WorkerThreads", 1},
        {"MaxPendingJobs", 4},
        {"RequireResidentTerrain", false}
    };
    const fs::path legacyScatterPath = project.root / "legacy_scatter_scene.json";
    {
        std::ofstream output(legacyScatterPath);
        output << legacySingleScatter.dump(2);
    }
    Scene legacyScatterScene;
    FakeRenderer legacyScatterRenderer;
    SceneSerializer legacyScatterReader(&legacyScatterScene, &legacyScatterRenderer);
    Require(legacyScatterReader.Deserialize(legacyScatterPath.string()) &&
            legacyScatterScene.planets.size() == 1,
            "legacy single-scatter planet scene failed deserialization");
    auto* legacyScatterPlanet =
        legacyScatterScene.planets[0]->GetComponent<Voxel::VoxelPlanetComponent>();
    Require(legacyScatterPlanet && legacyScatterPlanet->planetScatterLayers.size() == 1 &&
            legacyScatterPlanet->planetScatterLayers[0].enabled &&
            legacyScatterPlanet->planetScatterLayers[0].recipe == "legacy_oak" &&
            std::abs(legacyScatterPlanet->planetScatterLayers[0].streaming.loadRadius - 321.0) < 1e-6 &&
            std::abs(legacyScatterPlanet->planetScatterLayers[0].streaming.unloadRadius - 432.0) < 1e-6 &&
            legacyScatterPlanet->planetScatterLayers[0].streaming.maxResidentCells == 3 &&
            legacyScatterPlanet->planetScatterLayers[0].streaming.maxResidentInstances == 64,
            "legacy single-scatter settings did not migrate to a scatter layer");

    Scene reloaded;
    FakeRenderer reloadRenderer;
    SceneSerializer reader(&reloaded, &reloadRenderer);
    Require(reader.Deserialize(scenePath.string()), "planet scene deserialization failed");
    Require(reloaded.planets.size() == 1, "deserialized planet was not added to Scene cache");
    Require(reloaded.environment.enableStarMap &&
            std::abs(reloaded.environment.starMapIntensity - 2.25f) < 1e-6f,
            "procedural star map settings did not round-trip");
    Require(reloaded.environment.primaryPlanetId == expectedId,
            "primary planet selection did not round-trip");
    Require(std::abs(reloaded.environment.skyCloudControls.height - 520.0f) < 1e-6f &&
            std::abs(reloaded.environment.skyCloudControls.heightOffset - 40.0f) < 1e-6f,
            "cloud height settings did not round-trip");
    CBaseEntity* loaded = reloaded.planets.front();
    auto* loadedPlanet = loaded->GetComponent<Voxel::VoxelPlanetComponent>();
    Require(loadedPlanet != nullptr, "deserialized entity has no planet component");
    Require(loadedPlanet->settings.id == expectedId, "planet id did not round-trip");
    Require(loadedPlanet->settings.seed == 424242 && loadedPlanet->settings.revision == 7,
            "planet seed/revision did not round-trip");
    Require(loadedPlanet->streaming.enabled && loadedPlanet->streaming.generateCollision &&
            loadedPlanet->streaming.workerThreads == 3 &&
            loadedPlanet->streaming.maxPendingJobs == 12 && loadedPlanet->streaming.cellsPerChunk == 5 &&
            loadedPlanet->streaming.maxResidentChunks == 48 &&
            loadedPlanet->streaming.maxResidentBytes == 24ULL * 1024ULL * 1024ULL &&
            loadedPlanet->streaming.maxReadyBytes == 12ULL * 1024ULL * 1024ULL &&
            loadedPlanet->streaming.maxUploadsPerUpdate == 6 &&
            !loadedPlanet->streaming.parentRetention &&
            std::abs(loadedPlanet->streaming.teleportDistance - 0.3f) < 1e-5f &&
            loadedPlanet->streamingHierarchy.cellsPerChunk == 5 &&
            loadedPlanet->streamingHierarchy.maxLevel == 4 &&
            loadedPlanet->streamingHierarchy.radialBandCount == 2 &&
            loadedPlanet->streamingSelection.minLevel == 1 &&
            loadedPlanet->streamingSelection.maxLevel == 4 &&
            loadedPlanet->streamingSelection.maxChunks == 18 &&
            std::abs(loadedPlanet->streamingSelection.splitThreshold - 0.2f) < 1e-5f &&
            std::abs(loadedPlanet->streamingSelection.hysteresis - 0.15f) < 1e-5f &&
            std::abs(loadedPlanet->streamingSelection.lodBias - 0.75f) < 1e-5f &&
            std::abs(loadedPlanet->streamingSelection.targetPixelSize - 96.0f) < 1e-5f &&
            std::abs(loadedPlanet->streamingSelection.viewportHeight - 1080.0f) < 1e-5f &&
            std::abs(loadedPlanet->streamingSelection.verticalFovDegrees - 72.0f) < 1e-5f &&
            std::abs(loadedPlanet->streamingSelection.maxViewDistance - 250000.0) < 1e-6,
            "planet streaming settings did not round-trip");
    Require(loadedPlanet->planetScatterLayers.size() == 2,
            "planet scatter layers did not round-trip");
    const auto& loadedOak = loadedPlanet->planetScatterLayers[0];
    const auto& loadedPine = loadedPlanet->planetScatterLayers[1];
    Require(loadedOak.enabled && loadedOak.recipe == "planet_oak_scatter" &&
            std::abs(loadedOak.streaming.loadRadius - 900.0) < 1e-6 &&
            std::abs(loadedOak.streaming.unloadRadius - 1200.0) < 1e-6 &&
            loadedOak.streaming.maxResidentCells == 9 &&
            loadedOak.streaming.maxResidentInstances == 777 &&
            loadedOak.streaming.async &&
            loadedOak.streaming.workerThreads == 2 &&
            loadedOak.streaming.maxPendingJobs == 5 &&
            loadedOak.streaming.requireResidentTerrain &&
            loadedOak.streaming.placement == oakLayer.streaming.placement &&
            loadedPine.streaming.placement == PlanetGrovePlacementSettings{} &&
            !loadedPine.enabled && loadedPine.recipe == "planet_pine_scatter" &&
            loadedPine.streaming.maxResidentCells == 4 &&
            loadedPine.streaming.maxResidentInstances == 128,
            "planet scatter settings did not round-trip");
    Require(loadedPlanet->settings.biome.rockSlopeStart == 0.18f &&
            loadedPlanet->settings.biome.rockSlopeEnd == 0.52f &&
            loadedPlanet->settings.biome.rockNoiseInfluence == 0.22f &&
            loadedPlanet->settings.biome.rockHighlandReduction == 0.41f &&
            loadedPlanet->settings.biome.highlandAltitudeStart == 0.48f &&
            loadedPlanet->settings.biome.highlandAltitudeEnd == 0.91f &&
            loadedPlanet->settings.biome.highlandNoiseInfluence == 0.12f,
            "authored planet biome settings did not round-trip");
    Require(loadedPlanet->settings.radius == 25000.0f &&
            loadedPlanet->settings.amplitude == 1500.0f &&
            loadedPlanet->settings.frequency == 0.00007f &&
            loadedPlanet->settings.octaves == 5 &&
            loadedPlanet->settings.maxLOD == 4 &&
            loadedPlanet->settings.splitThreshold == 1.5f &&
            loadedPlanet->settings.caveAmplitude == 900.0f &&
            loadedPlanet->settings.caveFrequency == 0.0008f &&
            loadedPlanet->settings.caveOctaves == 3,
            "planet definition settings did not round-trip");
    Require(loadedPlanet->previewResolution == 32 &&
            loadedPlanet->atmosphereCeiling == 1.04f &&
            loadedPlanet->atmosphereFloor == -120.0f &&
            loadedPlanet->atmosphereIntensity == 8.5f &&
            loadedPlanet->mie == 0.004f &&
            loadedPlanet->rayleigh == glm::vec3(0.02f, 0.04f, 0.08f),
            "planet preview/atmosphere settings did not round-trip");
    Require(loadedPlanet->appearance.lowlandColor == glm::vec3(0.31f, 0.35f, 0.30f) &&
            loadedPlanet->appearance.rockColor == glm::vec3(0.17f, 0.16f, 0.15f) &&
            loadedPlanet->appearance.highlandColor == glm::vec3(0.82f, 0.85f, 0.88f) &&
            loadedPlanet->appearance.detailStrength == 0.7f &&
            loadedPlanet->appearance.atmosphereRimStrength == 1.35f &&
            loadedPlanet->appearance.roughness == 0.88f,
            "planet surface appearance settings did not round-trip");
    Require(glm::length(loaded->origin - entity->origin) < 1e-9,
            "planet double reference-frame origin did not round-trip");
    Require(glm::length(loaded->angles - entity->angles) < 1e-4,
            "planet reference-frame rotation did not round-trip");
    Require(loadedPlanet->diagnostics.vertexCount == Voxel::VoxelGenerator::GeneratePlanetMesh(
            loadedPlanet->settings, loadedPlanet->previewResolution).vertices.size(),
            "deserialized planet preview mesh diagnostics were not populated");
    Require(loadedPlanet->diagnostics.nonFiniteNormals == 0,
            "deserialized planet preview has non-finite normals");
    Require(glm::length(loadedPlanet->ReferenceFrame().ToLocal(loaded->origin)) < 1e-9,
            "deserialized planet frame is not centered on the entity");
}

void CheckBiomeAssetBinding() {
    TempProject project;
    Scene scene;
    CBaseEntity* entity = scene.CreateEntity("prop_dynamic");
    auto* planet = entity->AddComponent<Voxel::VoxelPlanetComponent>();
    const std::string path = "project://assets/biomes/binding.json";
    std::string error;

    PlanetBiomeAsset assetA;
    assetA.id = "binding";
    assetA.biome.rockSlopeStart = 0.24f;
    assetA.biome.highlandAltitudeStart = 0.61f;
    assetA.appearance.lowlandColor = {0.11f, 0.42f, 0.13f};
    assetA.appearance.roughness = 0.71f;
    Require(SavePlanetBiomeAsset(path, assetA, &error),
            "biome asset binding could not create asset: " + error);
    planet->biomeAssetPath = path;
    Require(planet->RefreshBiomeAsset(true, &error),
            "biome asset binding could not load asset: " + error);
    Require(planet->settings.biome.rockSlopeStart == assetA.biome.rockSlopeStart &&
            planet->settings.biome.highlandAltitudeStart == assetA.biome.highlandAltitudeStart &&
            planet->appearance.lowlandColor == assetA.appearance.lowlandColor &&
            planet->appearance.roughness == assetA.appearance.roughness &&
            planet->biomeAssetHash != 0,
            "biome asset binding did not apply authored values");

    PlanetBiomeAsset assetB = assetA;
    assetB.biome.rockSlopeStart = 0.33f;
    assetB.appearance.lowlandColor = {0.55f, 0.21f, 0.09f};
    Require(SavePlanetBiomeAsset(path, assetB, &error),
            "biome asset binding could not rewrite asset: " + error);
    Require(planet->RefreshBiomeAsset(false, &error) &&
            planet->settings.biome.rockSlopeStart == assetB.biome.rockSlopeStart &&
            planet->appearance.lowlandColor == assetB.appearance.lowlandColor,
            "biome asset binding hot reload did not apply changed asset");
    const uint64_t reloadedHash = planet->biomeAssetHash;
    Require(planet->RefreshBiomeAsset(false, &error) && planet->biomeAssetHash == reloadedHash,
            "biome asset binding hot reload cache did not skip unchanged content");

    planet->settings.biome.rockSlopeStart = 0.29f;
    const bool savedBiomeAsset = planet->SaveBiomeAsset(&error);
    Require(savedBiomeAsset, "biome asset binding save failed: " + error);
    PlanetBiomeAsset saved;
    const bool loadedSavedAsset = LoadPlanetBiomeAsset(path, saved, &error);
    Require(loadedSavedAsset && saved.biome.rockSlopeStart == 0.29f,
            "biome asset binding save did not persist authored component state: " + error);

    Scene serialized;
    FakeRenderer serializedRenderer;
    CBaseEntity* serializedEntity = serialized.CreateEntity("prop_dynamic");
    auto* serializedPlanet = serializedEntity->AddComponent<Voxel::VoxelPlanetComponent>();
    serializedPlanet->biomeAssetPath = path;
    Require(serializedPlanet->RefreshBiomeAsset(true, &error),
            "biome asset binding could not refresh before scene serialize: " + error);
    serialized.RefreshCaches();
    const fs::path scenePath = project.root / "binding_scene.json";
    SceneSerializer writer(&serialized, &serializedRenderer);
    Require(writer.Serialize(scenePath.string()),
            "biome asset binding scene serialize failed");
    PlanetBiomeAsset assetC = assetB;
    assetC.biome.rockSlopeStart = 0.47f;
    assetC.appearance.highlandColor = {0.19f, 0.29f, 0.39f};
    Require(SavePlanetBiomeAsset(path, assetC, &error),
            "biome asset binding could not rewrite asset before deserialize: " + error);
    Scene loaded;
    FakeRenderer loadedRenderer;
    SceneSerializer reader(&loaded, &loadedRenderer);
    Require(reader.Deserialize(scenePath.string()),
            "biome asset binding scene deserialize failed");
    Require(loaded.planets.size() == 1 && loaded.planets[0]->GetComponent<Voxel::VoxelPlanetComponent>(),
            "biome asset binding did not restore planet entity");
    auto* loadedPlanet = loaded.planets[0]->GetComponent<Voxel::VoxelPlanetComponent>();
    Require(loadedPlanet->biomeAssetPath == path && loadedPlanet->biomeAssetHash != 0 &&
            loadedPlanet->settings.biome.rockSlopeStart == assetC.biome.rockSlopeStart &&
            loadedPlanet->appearance.highlandColor == assetC.appearance.highlandColor,
            "deserialized planet did not bind and apply the current biome asset");

    const std::string oldPath = planet->biomeAssetPath;
    Require(!planet->LoadBiomeAsset("project://assets/biomes/missing.json", &error) &&
            !error.empty() && planet->biomeAssetPath == oldPath,
            "failed biome asset load mutated the existing binding");
    Require(!planet->LoadBiomeAsset("", &error), "empty biome asset path was accepted");

    const std::string createdPath = "project://assets/biomes/nested/created_world.json";
    const std::string oldId = planet->biomeAssetId;
    Require(!planet->CreateBiomeAsset("project://assets/biomes/empty_id.json", "", &error) &&
            planet->biomeAssetId == oldId,
            "empty biome asset id was accepted");
    Require(planet->CreateBiomeAsset(createdPath, "custom_biome_id", &error),
            "biome asset create failed: " + error);
    Require(planet->biomeAssetPath == createdPath &&
            planet->biomeAssetId == "custom_biome_id" && planet->biomeAssetHash != 0 &&
            fs::is_regular_file(project.root / "assets/biomes/nested/created_world.json"),
            "biome asset create did not bind or create nested file");
    Voxel::VoxelPlanetComponent createdPlanet;
    Require(createdPlanet.LoadBiomeAsset(createdPath, &error) &&
            createdPlanet.biomeAssetId == "custom_biome_id" &&
            createdPlanet.settings.biome.rockSlopeStart == planet->settings.biome.rockSlopeStart &&
            createdPlanet.appearance.highlandColor == planet->appearance.highlandColor,
            "created biome asset did not load into another component");
    planet->settings.biome.rockSlopeStart = 0.33f;
    Require(planet->SaveBiomeAsset(&error), "saving created biome asset failed: " + error);
    PlanetBiomeAsset savedCreated;
    Require(LoadPlanetBiomeAsset(createdPath, savedCreated, &error) &&
            savedCreated.id == "custom_biome_id" &&
            savedCreated.biome.rockSlopeStart == 0.33f,
            "save did not preserve the authored biome asset id");

    Voxel::VoxelPlanetComponent invalidScatter;
    invalidScatter.planetScatterLayers.push_back(Voxel::PlanetGroveScatterLayer{});
    Require(!invalidScatter.Validate(&error),
            "enabled scatter layer with an empty recipe passed validation");
    invalidScatter.planetScatterLayers[0].recipe = "recipe";
    invalidScatter.planetScatterLayers[0].streaming.unloadRadius =
        invalidScatter.planetScatterLayers[0].streaming.loadRadius * 0.5;
    Require(!invalidScatter.Validate(&error),
            "scatter unload radius below load radius passed validation");
    invalidScatter.planetScatterLayers[0].streaming.unloadRadius =
        invalidScatter.planetScatterLayers[0].streaming.loadRadius + 1.0;
    Require(invalidScatter.Validate(&error),
            "valid scatter settings failed validation: " + error);
    Voxel::PlanetGroveScatterLayer duplicate = invalidScatter.planetScatterLayers[0];
    invalidScatter.planetScatterLayers.push_back(duplicate);
    Require(!invalidScatter.Validate(&error),
            "duplicate enabled scatter recipe passed validation");
}

} // namespace

int main() {
    try {
        CheckDefinitionValidation();
        CheckReferenceFramePrecision();
        CheckCloudFrame();
        CheckSphericalCloudField();
        CheckCameraDoublePosition();
        CheckSceneCacheLifecycle();
        CheckSerializationRoundTrip();
        CheckBiomeAssetBinding();
        std::cout << "planet contract tests passed\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "planet contract test failed: " << exception.what() << "\n";
        return 1;
    }
}

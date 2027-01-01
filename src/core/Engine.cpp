#include "Engine.hpp"
#include "core/SceneVfxPlayback.hpp"
#include "core/ScriptSystem.hpp"
#include <iostream>
#include <algorithm>
    #include <filesystem>
    #include <exception>
    #include <map>
    #include <set>
    #include <utility>

#include <Jolt/Core/IssueReporting.h>
#include "core/Input.hpp"
#include "servers/camera/Camera.hpp"
#include "scene/BaseEntity.hpp"
#include "servers/networking/NetworkingServer.hpp"
#include "IO/PlanetSceneSerializer.hpp"
#include "IO/GroveSceneSerializer.hpp"
#include "IO/SceneSerializer.hpp"
#include "IO/VirtualFileSystem.hpp"
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include <crescendo/PlanetCollision.hpp>

// --- THE RHI SWITCH ---
#ifdef __EMSCRIPTEN__
    #include "servers/rendering/Webgpu/WebGPURenderer.hpp" 
    #include <emscripten.h>
#endif

namespace Crescendo {

    struct PlanetScatterRuntime {
        PlanetGroveScatterCoordinator coordinator;
        std::map<PlanetId, std::string> baseSignatures;
        std::map<PlanetId, std::map<std::string, std::string>> layerSignatures;
        std::map<PlanetId, std::map<std::string, std::string>> errors;
    };

    namespace {
        void ClearLayerScatterDiagnostics(Voxel::PlanetGroveScatterLayer& layer) {
            layer.active = false;
            layer.providerId.clear();
            layer.providerPlacements = 0;
            layer.stats = {};
            layer.error.clear();
        }

        void ClearPlanetScatterDiagnostics(Voxel::VoxelPlanetComponent& planet) {
            for (auto& layer : planet.planetScatterLayers)
                ClearLayerScatterDiagnostics(layer);
            planet.planetScatterActive = false;
            planet.planetScatterProviderId.clear();
            planet.planetScatterProviderPlacements = 0;
            planet.planetScatterStats = {};
            planet.planetScatterError.clear();
        }

        void AccumulateScatterStats(PlanetGroveScatterStreamingStats& total,
                                    const PlanetGroveScatterStreamingStats& layer) {
            total.async = total.async || layer.async;
            total.residentCells += layer.residentCells;
            total.loadedCells += layer.loadedCells;
            total.unloadedCells += layer.unloadedCells;
            total.generatedCells += layer.generatedCells;
            total.skippedCells += layer.skippedCells;
            total.placements += layer.placements;
            total.pendingJobs += layer.pendingJobs;
            total.discardedStaleResults += layer.discardedStaleResults;
            total.cancelledJobs += layer.cancelledJobs;
            total.serial = std::max(total.serial, layer.serial);
            total.terrainGating = total.terrainGating || layer.terrainGating;
            total.terrainResidentChunks += layer.terrainResidentChunks;
            total.terrainEvictedCells += layer.terrainEvictedCells;
            total.terrainIgnoredEvents += layer.terrainIgnoredEvents;
        }

        void RefreshPlanetScatterDiagnostics(Scene& scene, PlanetScatterRuntime* state) {
            for (CBaseEntity* entity : scene.entities) {
                if (!entity) continue;
                auto* planet = entity->GetComponent<Voxel::VoxelPlanetComponent>();
                if (!planet) continue;
                ClearPlanetScatterDiagnostics(*planet);
                if (!state) continue;
                const PlanetId planetId = planet->settings.id;
                bool firstProvider = true;
                const auto planetErrors = state->errors.find(planetId);
                for (auto& layer : planet->planetScatterLayers) {
                    if (!layer.enabled) continue;
                    const auto errorIt = planetErrors == state->errors.end() ?
                        std::map<std::string, std::string>::const_iterator{} :
                        planetErrors->second.find(layer.recipe);
                    if (planetErrors != state->errors.end() && errorIt != planetErrors->second.end()) {
                        layer.error = errorIt->second;
                        if (planet->planetScatterError.empty())
                            planet->planetScatterError = layer.error;
                    }
                    const PlanetGroveScatterStreamer* streamer =
                        state->coordinator.FindPlanetLayer(planetId, layer.recipe);
                    if (!streamer) continue;
                    layer.active = true;
                    layer.providerId = streamer->ProviderId();
                    layer.providerPlacements = static_cast<uint32_t>(
                        scene.vegetation.ProviderPlacementCount(layer.providerId));
                    layer.stats = streamer->Stats();
                    layer.error.clear();
                    planet->planetScatterActive = true;
                    if (firstProvider) {
                        planet->planetScatterProviderId = layer.providerId;
                        firstProvider = false;
                    }
                    planet->planetScatterProviderPlacements += layer.providerPlacements;
                    AccumulateScatterStats(planet->planetScatterStats, layer.stats);
                }
            }
        }

        std::string PlanetScatterBaseSignature(const Voxel::VoxelPlanetComponent& planet,
                                               CBaseEntity& entity) {
            Voxel::VoxelPlanetComponent base;
            base.settings = planet.settings;
            return PlanetSceneSerializer::Serialize(
                base, entity.origin, entity.angles, entity.scale).dump();
        }

        std::string PlanetScatterLayerSignature(const Voxel::VoxelPlanetComponent& planet,
                                                const Voxel::PlanetGroveScatterLayer& layer,
                                                CBaseEntity& entity) {
            Voxel::VoxelPlanetComponent single;
            single.settings = planet.settings;
            single.planetScatterLayers.push_back(layer);
            return PlanetSceneSerializer::Serialize(
                single, entity.origin, entity.angles, entity.scale).dump();
        }

        void UpdatePlanetScatterRuntime(Scene& scene, const glm::dvec3& cameraPosition,
                                        std::unique_ptr<PlanetScatterRuntime>& runtime,
                                        IRenderer* renderer) {
            if (!scene.vegetation.settings.enabled) {
                if (runtime) {
                    for (const auto& entry : runtime->baseSignatures) {
                        std::string error;
                        runtime->coordinator.RemovePlanet(entry.first, &scene.vegetation, &error);
                    }
                    runtime->baseSignatures.clear();
                    runtime->layerSignatures.clear();
                    runtime->errors.clear();
                }
                RefreshPlanetScatterDiagnostics(scene, runtime.get());
                return;
            }
            if (!runtime) runtime = std::make_unique<PlanetScatterRuntime>();
            auto& state = *runtime;
            const auto& recipes = scene.vegetation.ScatterRecipes();
            std::set<PlanetId> active;
            for (CBaseEntity* entity : scene.entities) {
                if (!entity) continue;
                auto* planet = entity->GetComponent<Voxel::VoxelPlanetComponent>();
                if (!planet) continue;
                const bool hasEnabledLayer = std::any_of(planet->planetScatterLayers.begin(),
                    planet->planetScatterLayers.end(),
                    [](const Voxel::PlanetGroveScatterLayer& layer) { return layer.enabled; });
                if (!hasEnabledLayer) continue;
                const PlanetId planetId = planet->settings.id;
                active.insert(planetId);
                const std::string baseSignature =
                    PlanetScatterBaseSignature(*planet, *entity);
                bool baseChanged = false;
                const auto baseCached = state.baseSignatures.find(planetId);
                if (baseCached == state.baseSignatures.end() ||
                    baseCached->second != baseSignature) {
                    baseChanged = true;
                    std::string removeError;
                    if (state.coordinator.HasPlanet(planetId))
                        state.coordinator.RemovePlanet(planetId, &scene.vegetation, &removeError);
                    state.baseSignatures[planetId] = baseSignature;
                    state.layerSignatures[planetId].clear();
                    state.errors.erase(planetId);
                }
                auto& trackedLayers = state.layerSignatures[planetId];
                auto& planetErrors = state.errors[planetId];
                planetErrors.clear();
                const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(*entity);
                std::set<std::string> desiredRecipes;
                for (const auto& layer : planet->planetScatterLayers) {
                    if (layer.enabled && !layer.recipe.empty())
                        desiredRecipes.insert(layer.recipe);
                }
                for (auto it = trackedLayers.begin(); it != trackedLayers.end();) {
                    if (desiredRecipes.find(it->first) == desiredRecipes.end()) {
                        if (state.coordinator.HasPlanetLayer(planetId, it->first))
                            state.coordinator.RemovePlanetLayer(
                                planetId, it->first, &scene.vegetation);
                        it = trackedLayers.erase(it);
                    } else {
                        ++it;
                    }
                }
                bool layersChanged = baseChanged;
                bool terrainGated = false;
                for (const auto& layer : planet->planetScatterLayers) {
                    if (!layer.enabled) continue;
                    if (layer.recipe.empty()) {
                        planetErrors[""] = "scatter recipe must not be empty";
                        continue;
                    }
                    const auto recipeIt = std::find_if(recipes.begin(), recipes.end(),
                        [&](const Grove::ScatterRecipe& recipe) {
                            return recipe.id == layer.recipe;
                        });
                    if (recipeIt == recipes.end()) {
                        planetErrors[layer.recipe] = "scatter recipe not found: " + layer.recipe;
                        const auto trackedIt = trackedLayers.find(layer.recipe);
                        if (trackedIt != trackedLayers.end()) {
                            if (state.coordinator.HasPlanetLayer(planetId, layer.recipe))
                                state.coordinator.RemovePlanetLayer(
                                    planetId, layer.recipe, &scene.vegetation);
                            trackedLayers.erase(trackedIt);
                        }
                        continue;
                    }
                    const std::string layerSignature = PlanetScatterLayerSignature(*planet, layer, *entity) +
                        GroveSceneSerializer::SerializeScatterRecipe(*recipeIt).dump();
                    const auto trackedIt = trackedLayers.find(layer.recipe);
                    const bool layerChanged = trackedIt == trackedLayers.end() ||
                        trackedIt->second != layerSignature;
                    if (layerChanged) {
                        std::string error;
                        auto settings = layer.streaming;
                        auto recipe = *recipeIt;
                        const auto resolve = [&](std::string& path) -> std::size_t {
                            const auto* species = scene.vegetation.FindSpecies(path);
                            if (!species) species = scene.vegetation.FindSpecies(
                                VirtualFileSystem::Get().CanonicalProjectReference(path, nullptr));
                            if (!species) return 0;
                            path = species->path;
                            return species->prepared.variants.size();
                        };
                        std::size_t variants = 1;
                        if (settings.placement.presets.empty()) {
                            variants = resolve(recipe.species);
                            if (variants == 0) error = "Grove species not loaded: " + recipe.species;
                        } else {
                            for (auto& preset : settings.placement.presets) {
                                preset.variants = resolve(preset.species);
                                if (!preset.variants) {
                                    error = "Grove preset not loaded: " + preset.species;
                                    break;
                                }
                            }
                        }
                        if (!error.empty() || !state.coordinator.AddPlanetLayer(
                                planet->settings, frame, recipe, variants, settings, &error)) {
                            if (state.coordinator.HasPlanetLayer(planetId, layer.recipe))
                                state.coordinator.RemovePlanetLayer(planetId, layer.recipe, &scene.vegetation);
                            trackedLayers.erase(layer.recipe);
                            if (!error.empty())
                                std::cerr << "[PlanetGrove] Planet " << planetId << " recipe '"
                                          << layer.recipe << "' scatter setup failed: " << error << '\n';
                            planetErrors[layer.recipe] = error;
                            continue;
                        }
                        trackedLayers[layer.recipe] = layerSignature;
                        layersChanged = true;
                    }
                    terrainGated = terrainGated || layer.streaming.requireResidentTerrain;
                }
                if (planetErrors.empty()) state.errors.erase(planetId);
                if (renderer && layersChanged && terrainGated &&
                    state.coordinator.HasPlanet(planetId)) {
                    std::vector<PlanetChunkKey> terrainKeys;
                    uint64_t terrainRevision = 0;
                    if (renderer->GetPlanetChunkResidencySnapshot(planetId, terrainKeys, terrainRevision))
                        state.coordinator.ReplaceTerrainResidency(planetId, terrainKeys, terrainRevision);
                }
            }
            for (auto it = state.baseSignatures.begin(); it != state.baseSignatures.end();) {
                if (active.find(it->first) == active.end()) {
                    std::string error;
                    state.coordinator.RemovePlanet(it->first, &scene.vegetation, &error);
                    state.layerSignatures.erase(it->first);
                    state.errors.erase(it->first);
                    it = state.baseSignatures.erase(it);
                } else {
                    ++it;
                }
            }
            if (state.coordinator.PlanetLayerCount() != 0) {
                std::string error;
                if (!state.coordinator.Update(cameraPosition, &error)) {
                    if (!error.empty())
                        std::cerr << "[PlanetGrove] Multi-planet scatter update failed: "
                                  << error << '\n';
                } else if (!state.coordinator.SyncToVegetation(scene.vegetation, &error)) {
                    if (!error.empty())
                        std::cerr << "[PlanetGrove] Multi-planet scatter sync failed: "
                                  << error << '\n';
                }
            }
            RefreshPlanetScatterDiagnostics(scene, &state);
        }
    }

    Engine::Engine(ProjectSessionFactory projectFactory, DisplayServer::EventSink eventSink)
        : projectFactory(projectFactory), eventSink(eventSink), sceneVfx(std::make_unique<SceneVfxPlayback>()) {}
    Engine::~Engine() {
        Shutdown();
    }

    bool Engine::Initialize(const char* title, int width, int height, const std::string& projectPath,
                            std::unique_ptr<IRenderer> nativeRenderer, bool isTagEditor) {
#ifndef __EMSCRIPTEN__
        if (!nativeRenderer) return false;
#endif
        this->isTagEditorMode = isTagEditor;
        this->isRunning = true; 

        VirtualFileSystem::Get().SetProjectRoot(projectPath); 
        this->currentProjectRoot = VirtualFileSystem::Get().GetProjectRoot();

        // [CRITICAL] Jolt Physics allocators MUST be registered before anything else!
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();

        scriptSystem = std::make_unique<ScriptSystem>();
        scriptSystem->Initialize();
        
        if (!displayServer.initialize(title, width, height)) return false;

        #ifdef __EMSCRIPTEN__
            renderer = std::make_unique<WebGPURenderer>();
        #else
            renderer = std::move(nativeRenderer);
        #endif

        renderer->SetTagEditorConfig(this->isTagEditorMode, currentProjectRoot);
        if (!renderer->initialize(&displayServer)) return false;
        if (sceneVfx) sceneVfx->SetRenderer(renderer.get());
        renderer->SetPlanetChunkResidencyCallback([this](const PlanetChunkResidencyEvent& event) {
            if (planetScatterRuntime)
                planetScatterRuntime->coordinator.ApplyTerrainResidencyEvent(event);
        });

        physicsServer.Initialize();
        scene.physics = &physicsServer;
        renderer->SetPlanetChunkCollisionSinkFactory(
            [this](const PlanetDefinition&, const PlanetReferenceFrame& frame)
                -> std::unique_ptr<PlanetChunkCollisionSink> {
                return std::make_unique<PhysicsPlanetChunkCollisionSink>(physicsServer, frame);
            });
        audioServer.Initialize();

        if (!isTagEditorMode) {
            CreateEditorEnvironment();
        } else {
            std::cout << "[Engine] Tag Editor Mode Active. Scene bypassed." << std::endl;
        }

        return true;
    }

    void Engine::CreateEditorEnvironment() {
        if (auto* camera = renderer->GetMainCamera()) {
            *camera = Camera(glm::dvec3(0.0, -10.0, 5.0), glm::vec3(0, 0, 1), 90.0f);
        }
        scene.environment.sunColor = glm::vec3(1.0f);
        auto* sky = scene.CreateEntity("env_sky");
        sky->targetName = "Procedural Sky";
        sky->albedoColor = scene.environment.skyColor;
        sky->attenuationColor = scene.environment.groundColor;
        scene.RefreshCaches();
    }

    void Engine::ResetProject(const std::string& projectRoot) {
        if (playActive) StopPlay();
        currentState = previousState = EngineState::Editor;
        project.reset();
        playPolicy = {};
        if (planetScatterRuntime) {
            planetScatterRuntime->coordinator.Shutdown();
            planetScatterRuntime.reset();
        }

        // Stop all outgoing audio before tearing down assets that may own emitters.
        audioServer.StopVehicleEngine();
        audioServer.StopTireScrub();
        audioServer.StopAmbientSound();
        audioServer.StopSpatialEmitters();
        audioServer.ClearAmbientSound();
        audioServer.ClearSpatialEmitters();

        // Invalidate editor selections and pending operations before entities disappear.
        if (renderer) renderer->PrepareProjectChange();
        // Synchronize all outstanding GPU work before any component/renderer resource is destroyed.
        if (renderer) renderer->WaitForGpuIdle();
        // Release scene VFX instances and their renderer billboard materials
        // while both the scene and renderer are still alive.
        if (sceneVfx) sceneVfx->Reset();

        // Component destructors may destroy colliders and procedural meshes, so
        // destroy scene entities while physics and renderer still own those systems.
        scene.Clear();
        physicsServer.ClearEntityBodies();

        // All GPU references to the outgoing scene are gone; synchronize and release
        // project renderer resources before changing the active filesystem context.
        if (renderer) renderer->ReleaseProjectResources();
        VirtualFileSystem::Get().Unmount();
        VirtualFileSystem::Get().SetProjectRoot(projectRoot);
        currentProjectRoot = VirtualFileSystem::Get().GetProjectRoot();

        scene.name = "Untitled Scene";
        scene.environment = {};
        if (renderer) {
            renderer->SetProjectConfig(currentProjectRoot);
        }
    }

    bool Engine::OpenProject(const std::string& scenePath, const std::string& projectRoot) {
        const std::filesystem::path canonicalScenePath(VirtualFileSystem::CanonicalizePath(scenePath));
        std::string candidateRoot = projectRoot;
        if (candidateRoot.empty() && !currentProjectRoot.empty() &&
            VirtualFileSystem::IsPathContained(currentProjectRoot, canonicalScenePath.generic_string())) {
            candidateRoot = currentProjectRoot;
        }
        if (candidateRoot.empty()) candidateRoot = VirtualFileSystem::DiscoverProjectRootForScene(scenePath);
        const std::filesystem::path canonicalProjectRoot(VirtualFileSystem::CanonicalizeProjectRoot(candidateRoot));
        std::error_code error;
        std::string validationError;
        if (canonicalScenePath.empty() || !std::filesystem::is_regular_file(canonicalScenePath, error)) {
            validationError = "Scene file does not exist or is not readable: " + std::string(canonicalScenePath);
        } else if (canonicalProjectRoot.empty() ||
                   !std::filesystem::is_directory(canonicalProjectRoot, error)) {
            validationError = "Project root does not exist or is not a directory: " + candidateRoot;
        } else if (!VirtualFileSystem::IsPathContained(canonicalProjectRoot.generic_string(),
                                                       canonicalScenePath.generic_string())) {
            validationError = "Scene is outside the selected project root: " + canonicalScenePath.string();
        } else if (!SceneSerializer::ValidateProjectFile(
                       canonicalScenePath.string(), canonicalProjectRoot.string(), &validationError)) {
            // ValidateProjectFile populated validationError.
        }
        if (!validationError.empty()) {
            std::cerr << "[Engine] Project open preflight failed: " << validationError << '\n';
            return false;
        }

        ResetProject(canonicalProjectRoot.generic_string());
        SceneSerializer serializer(&scene, renderer.get());
        bool loaded = false;
        try {
            loaded = serializer.Deserialize(canonicalScenePath.string());
        } catch (const std::exception& exception) {
            std::cerr << "[Engine] Scene restore failed after project teardown: " << exception.what() << '\n';
        }
        if (!loaded) {
            std::cerr << "[Engine] Could not open project scene; returning to the empty editor.\n";
            CloseProject();
            return false;
        }
        scene.SyncGroveCollision(&physicsServer);
        if (projectFactory) project = projectFactory(scene);
        return true;
    }

    void Engine::CloseProject() {
        ResetProject({});
        CreateEditorEnvironment();
    }

    #ifdef __EMSCRIPTEN__
    void WebMainLoopStep(void* arg) {
        Engine* engine = static_cast<Engine*>(arg);
        engine->ProcessEvents();
        engine->Update();
        engine->Render();
    }
    #endif

#ifndef __EMSCRIPTEN__
    bool Engine::StartGame(const std::string& scenePath) {
        if (!OpenProject(scenePath, currentProjectRoot)) return false;
        currentState = EngineState::Playing;
        return true;
    }
#endif

    void Engine::Run() {
        #ifdef __EMSCRIPTEN__
            emscripten_set_main_loop_arg(WebMainLoopStep, this, 0, true);
        #else
            while (isRunning) {
                ProcessEvents();
                Update();
                Render();
            }
        #endif
    }

    void Engine::ProcessEvents() {
        displayServer.poll_events(isRunning, eventSink);
    }

    void Engine::RestorePlayScene() {
        while (scene.entities.size() > playModeStartEntityCount) {
            scene.DeleteEntity(static_cast<int>(scene.entities.size() - 1));
        }
        for (auto* ent : scene.entities) {
            if (!ent) continue;
            ent->origin = ent->savedOrigin;
            ent->angles = ent->savedAngles;
            ent->scale = ent->savedScale;
            physicsServer.ResetBody(ent->index, ent->origin, ent->angles);
        }
    }

    void Engine::StopPlay() {
        const bool ownsSimulation = playPolicy.ownsSimulation;
        if (project) project->Shutdown();
        flux.Clear();
        playActive = false;
        playPolicy = {};
        currentState = previousState = EngineState::Editor;
        if (ownsSimulation) return;

        RestorePlayScene();
        Input::UnlockMouse();
        audioServer.StopAmbientSound();
        audioServer.StopSpatialEmitters();
    }

    void Engine::Update() {
        constexpr float dt = 1.0f / 60.0f;
        const auto now = std::chrono::steady_clock::now();
        const float wallDelta = std::chrono::duration<float>(now - m_lastUpdate).count();
        const float frameDelta = std::clamp(wallDelta, 0.0f, 0.1f);
        m_lastUpdate = now;
        Input::Update();

        if (isTagEditorMode) return;
        const auto request = std::exchange(projectRequest, {});
        switch (request.action) {
            case ProjectRequest::Action::Open: OpenProject(request.scenePath, request.projectRoot); break;
            case ProjectRequest::Action::Close: CloseProject(); break;
            case ProjectRequest::Action::None: break;
        }
        Camera* cam = renderer ? renderer->GetMainCamera() : nullptr;
        if (!cam) return;
        const glm::dvec3 cameraPosition = cam->GetPositionDouble();
        glm::dvec3 groveVelocity(0.0);
        if (hasLastGroveCameraPosition && frameDelta > 1e-4f) {
            groveVelocity = (cameraPosition - lastGroveCameraPosition) / static_cast<double>(frameDelta);
        }
        lastGroveCameraPosition = cameraPosition;
        hasLastGroveCameraPosition = true;
        if (scene.vegetation.settings.enabled && scene.vegetation.settings.streaming.enabled) {
            std::string streamingError;
            if (!scene.vegetation.UpdateStreaming(scene, cameraPosition, groveVelocity, nullptr, &streamingError) &&
                !streamingError.empty()) {
                std::cerr << "[Grove] Streaming update failed: " << streamingError << '\n';
            }
        }
        for (CBaseEntity* entity : scene.entities) {
            if (!entity) continue;
            if (auto* planet = entity->GetComponent<Voxel::VoxelPlanetComponent>()) {
                if (!planet->biomeAssetPath.empty()) {
                    std::string assetError;
                    (void)planet->RefreshBiomeAsset(false, &assetError);
                }
            }
        }
        UpdatePlanetScatterRuntime(scene, cameraPosition, planetScatterRuntime, renderer.get());
        scene.SyncGroveCollision(&physicsServer);

        if (currentState == EngineState::Editor && playActive) {
            const bool ownsSimulation = playPolicy.ownsSimulation;
            StopPlay();
            if (ownsSimulation) return;
        }
        if (!playActive && currentState == EngineState::Paused) currentState = EngineState::Editor;

        const bool enteringPlay = currentState == EngineState::Playing && !playActive;
        const bool fluxAlreadyPlaying = playActive && previousState == EngineState::Playing;
        const ProjectSessionContext context{scene, *cam, physicsServer, *renderer, audioServer, flux};
        if (currentState == EngineState::Playing && !playActive) {
            playPolicy = project ? project->PolicyFor(scene) : ProjectSessionPolicy{};
            glm::vec3 spawn = cam->GetPosition();
            if (!playPolicy.ownsSimulation) {
                playModeStartEntityCount = scene.entities.size();
                audioServer.ClearSpatialEmitters();
                for (auto* ent : scene.entities) {
                    if (!ent) continue;
                    ent->savedOrigin = ent->origin;
                    ent->savedAngles = ent->angles;
                    ent->savedScale = ent->scale;
                    if (ent->className == "env_sound" && !ent->assetPath.empty()) {
                        audioServer.LoadSpatialEmitter(ent->assetPath, ent->origin, ent->emission);
                    }
                    if (ent->targetName == "SpawnPoint") {
                        spawn = ent->origin + glm::dvec3(0.0, 0.0, 1.0);
                        ent->scale = glm::vec3(0.0f);
                    }
                }
            }
            if (project && !project->Initialize(context, spawn)) {
                flux.Clear();
                if (!playPolicy.ownsSimulation) RestorePlayScene();
                playPolicy = {};
                currentState = previousState = EngineState::Editor;
                return;
            }
            playActive = true;
            if (enteringPlay && sceneVfx) {
                sceneVfx->SetScene(&scene);
                sceneVfx->Sync();
                sceneVfx->Restart();
            }
            if (playPolicy.ownsSimulation) {
                if (sceneVfx) sceneVfx->Advance(wallDelta);
                previousState = currentState;
                return;
            }
        }

        if (currentState != previousState && !playPolicy.ownsSimulation) {
            if (currentState == EngineState::Playing) {
                if (playPolicy.captureMouse) Input::LockMouse();
                else Input::UnlockMouse();
                audioServer.PlayAmbientSound();
                audioServer.PlaySpatialEmitters();
            } else {
                Input::UnlockMouse();
                audioServer.StopAmbientSound();
                audioServer.StopSpatialEmitters();
            }
        }
        previousState = currentState;

        if (currentState == EngineState::Playing) {
            if (project) {
                project->HandleInput(context);
                if (fluxAlreadyPlaying) flux.AdvanceFrame(wallDelta);
                project->Update(context, dt, frameDelta);
            }
            if (playPolicy.ownsSimulation) {
                if (sceneVfx) sceneVfx->Advance(wallDelta);
                return;
            }

            scene.SyncGroveCollision(&physicsServer);
            physicsServer.Update(dt, scene.entities);

            NetworkingServer* activeServer = nullptr;
            for (auto* ent : scene.entities) {
                if (ent && ent->className == "node_network" && ent->netServer && ent->netServer->IsConnected()) {
                    activeServer = ent->netServer;
                    activeServer->Poll(scene.entities); 
                    break;
                }
            }

            if (activeServer) {
                for (auto* ent : scene.entities) {
                    if (ent && ent->syncTransform && activeServer->IsServer()) {
                        activeServer->BroadcastTransform(ent->networkID, ent->origin, glm::radians(ent->angles));
                    }
                }
            }
            if (sceneVfx) sceneVfx->Advance(wallDelta);
        } else if (currentState == EngineState::Paused) {
            if (sceneVfx) {
                sceneVfx->SetScene(&scene);
                sceneVfx->Sync();
            }
        } else if (currentState == EngineState::Editor) {
            if (sceneVfx) {
                sceneVfx->SetScene(&scene);
                sceneVfx->Advance(frameDelta);
            }
        }

        if (!playPolicy.ownsSimulation) audioServer.UpdateListener(glm::vec3(cam->Position), cam->Front, cam->Up);
    }

    void Engine::Render() {
        const ProjectFrame frame{project.get(), playActive ? &playPolicy : nullptr, projectRequest,
                                 sceneVfx.get()};
        renderer->render(&scene, nullptr, currentState, frame);
    }

    void Engine::Shutdown() {
        if (hasShutdown) return;
        hasShutdown = true;
        isRunning = false;

        std::cout << "[Engine] Commencing Shutdown..." << std::endl;
        Input::UnlockMouse();

        if (playActive && project) project->Shutdown();
        flux.Clear();
        playActive = false;
        project.reset();
        if (planetScatterRuntime) {
            planetScatterRuntime->coordinator.Shutdown();
            planetScatterRuntime.reset();
        }
        audioServer.Shutdown();
        if (renderer) renderer->WaitForGpuIdle();
        if (sceneVfx) {
            sceneVfx->Reset();
            sceneVfx->SetRenderer(nullptr);
        }
        scene.Clear();

        if (renderer) renderer->SetPlanetChunkCollisionSinkFactory({});
        physicsServer.Cleanup(); 

        if (renderer) { 
            renderer->shutdown(); 
            renderer.reset();
        }
        VirtualFileSystem::Get().Unmount();
        VirtualFileSystem::Get().SetProjectRoot({});
        currentProjectRoot.clear();

        displayServer.shutdown();
    }
}

#include "Engine.hpp"
#include "core/ScriptSystem.hpp"
#include <iostream>
#include <algorithm>
#include <filesystem>
#include <utility>

#include <Jolt/Core/IssueReporting.h>
#include "core/Input.hpp"
#include "servers/camera/Camera.hpp"
#include "scene/BaseEntity.hpp"
#include "servers/networking/NetworkingServer.hpp"
#include "IO/SceneManager.hpp"
#include "IO/SceneSerializer.hpp"
#include "IO/VirtualFileSystem.hpp"

// --- THE RHI SWITCH ---
#ifdef __EMSCRIPTEN__
    #include "servers/rendering/Webgpu/WebGPURenderer.hpp" 
    #include <emscripten.h>
#else
    #include "servers/rendering/RenderingServer.hpp"
#endif

namespace Crescendo {

    Engine::Engine(ProjectSessionFactory projectFactory) : projectFactory(projectFactory) {}
    Engine::~Engine() {
        Shutdown();
    }

    bool Engine::Initialize(const char* title, int width, int height, const std::string& projectPath, bool isTagEditor) {
        this->currentProjectRoot = projectPath;
        this->isTagEditorMode = isTagEditor;
        this->isRunning = true; 

        VirtualFileSystem::Get().SetProjectRoot(projectPath); 

        // [CRITICAL] Jolt Physics allocators MUST be registered before anything else!
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();

        scriptSystem = std::make_unique<ScriptSystem>();
        scriptSystem->Initialize();
        
        if (!displayServer.initialize(title, width, height)) return false;

        #ifdef __EMSCRIPTEN__
            renderer = std::make_unique<WebGPURenderer>(); 
        #else
            renderer = std::make_unique<RenderingServer>();
        #endif

        renderer->SetTagEditorConfig(this->isTagEditorMode, projectPath);
        if (!renderer->initialize(&displayServer)) return false;

        sceneManager = std::make_unique<SceneManager>(renderer.get());

        physicsServer.Initialize();
        scene.physics = &physicsServer;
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
        audioServer.ClearAmbientSound();
        audioServer.ClearSpatialEmitters();

        // The editor invalidates its selections and undo history before entity destruction.
        renderer->SetProjectConfig(projectRoot);
        sceneManager->Clear();
        physicsServer.ClearEntityBodies();
        scene.Clear();
        scene.name = "Untitled Scene";
        scene.environment = {};
        currentProjectRoot = projectRoot;
        VirtualFileSystem::Get().SetProjectRoot(projectRoot);

#ifndef __EMSCRIPTEN__
        static_cast<RenderingServer&>(*renderer).SetRuntimeOnly(false);
#endif
    }

    bool Engine::OpenProject(const std::string& scenePath, const std::string& projectRoot) {
        const auto absoluteScene = std::filesystem::absolute(scenePath);
        ResetProject(projectRoot.empty() ? absoluteScene.parent_path().string() : projectRoot);
        SceneSerializer serializer(&scene, renderer.get());
        if (!serializer.Deserialize(absoluteScene.string())) {
            std::cerr << "[Engine] Could not open project scene; returning to the empty editor.\n";
            CloseProject();
            return false;
        }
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
        static_cast<RenderingServer&>(*renderer).SetRuntimeOnly(true);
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
        displayServer.poll_events(isRunning);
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
        const float frameDelta = std::clamp(std::chrono::duration<float>(now - m_lastUpdate).count(), 0.0f, 0.1f);
        m_lastUpdate = now;
        Input::Update();

        if (isTagEditorMode) return;
        const auto request = std::exchange(projectRequest, {});
        switch (request.action) {
            case ProjectRequest::Action::Open: OpenProject(request.scenePath); break;
            case ProjectRequest::Action::Close: CloseProject(); break;
            case ProjectRequest::Action::None: break;
        }
        Camera* cam = renderer ? renderer->GetMainCamera() : nullptr;
        if (!cam) return;

        if (currentState == EngineState::Editor && playActive) {
            const bool ownsSimulation = playPolicy.ownsSimulation;
            StopPlay();
            if (ownsSimulation) return;
        }
        if (!playActive && currentState == EngineState::Paused) currentState = EngineState::Editor;

        const ProjectSessionContext context{scene, *cam, physicsServer, *renderer, audioServer};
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
                if (!playPolicy.ownsSimulation) RestorePlayScene();
                playPolicy = {};
                currentState = previousState = EngineState::Editor;
                return;
            }
            playActive = true;
            if (playPolicy.ownsSimulation) {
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
                project->Update(context, dt, frameDelta);
            }
            if (playPolicy.ownsSimulation) return;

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
        }

        if (!playPolicy.ownsSimulation) audioServer.UpdateListener(glm::vec3(cam->Position), cam->Front, cam->Up);
    }

    void Engine::Render() {
        const ProjectFrame frame{project.get(), playActive ? &playPolicy : nullptr, projectRequest};
        renderer->render(&scene, sceneManager.get(), currentState, frame);
    }

    void Engine::Shutdown() {
        if (hasShutdown) return;
        hasShutdown = true;
        isRunning = false;

        std::cout << "[Engine] Commencing Shutdown..." << std::endl;
        Input::UnlockMouse();

        if (playActive && project) project->Shutdown();
        playActive = false;
        project.reset();
        if (sceneManager) { sceneManager.reset(); }
        scene.Clear();

        physicsServer.Cleanup(); 

        if (renderer) { 
            renderer->shutdown(); 
            renderer.reset();
        }

        displayServer.shutdown();
    }
}

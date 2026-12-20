#pragma once
#include <string>
#include <memory>
#include <chrono>
#include "core/ProjectSession.hpp"
#include "servers/display/DisplayServer.hpp"
#include "servers/audio/AudioServer.hpp"
#include "servers/physics/PhysicsServer.hpp" 

#include "servers/rendering/IRenderer.hpp" 
#include "scene/Scene.hpp"
#include "core/EngineState.hpp"

namespace Crescendo {
    class ScriptSystem;

    class Engine {
    public:
        explicit Engine(ProjectSessionFactory projectFactory = nullptr);
        ~Engine();

        bool Initialize(const char* title, int width, int height, const std::string& projectPath, bool isTagEditor = false);
        bool OpenProject(const std::string& scenePath, const std::string& projectRoot = {});
        void CloseProject();
#ifndef __EMSCRIPTEN__
        bool StartGame(const std::string& scenePath);
#endif

        bool isTagEditorMode = false;

        std::string currentProjectRoot;
        void Run();
        void Shutdown();

        // --- MOVED TO PUBLIC FOR EMSCRIPTEN MAIN LOOP ---
        void ProcessEvents();
        void Update();
        void Render();


        EngineState currentState = EngineState::Editor;
        EngineState previousState = EngineState::Editor;

        DisplayServer displayServer;
        
        std::unique_ptr<IRenderer> renderer;
        
        PhysicsServer physicsServer;
        AudioServer audioServer;

        // DEV SYSTEMS
        std::unique_ptr<ScriptSystem> scriptSystem;

        Scene scene;
        
    private:
        void CreateEditorEnvironment();
        void ResetProject(const std::string& projectRoot);
        void RestorePlayScene();
        void StopPlay();

        bool isRunning = false;
        bool hasShutdown = false;
        bool playActive = false;
        size_t playModeStartEntityCount = 0;
        std::chrono::steady_clock::time_point m_lastUpdate = std::chrono::steady_clock::now();
        std::unique_ptr<SceneManager> sceneManager;
        ProjectSessionFactory projectFactory;
        std::unique_ptr<ProjectSession> project;
        ProjectSessionPolicy playPolicy;
        ProjectRequest projectRequest;
    };
}

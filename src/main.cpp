#include <exception>
#include <iostream>
#include <string>
#include <filesystem>
#include <memory>
#include <utility>
#include <crescendo/SpectraHost.hpp>
#include <crescendo/VirtualFileSystem.hpp>
#include "core/Engine.hpp"
#include "IO/ConfigManager.hpp"
#include "imgui_impl_sdl2.h"
#ifndef __EMSCRIPTEN__
#include "servers/interface/EditorUI.hpp"
#include "servers/rendering/RenderingServer.hpp"
#endif

namespace fs = std::filesystem;

// Lightweight argument parser
std::string GetCommandLineArg(int argc, char* argv[], const std::string& flag) {
    for (int i = 0; i < argc - 1; ++i) {
        if (std::string(argv[i]) == flag) {
            return std::string(argv[i + 1]);
        }
    }
    return "";
}

int RunSpectra(int argc, char* argv[], Crescendo::ProjectSessionFactory projectFactory) {
    return RunSpectra(argc, argv, projectFactory, Crescendo::SpectraHostOptions{});
}

int RunSpectra(int argc, char* argv[], Crescendo::ProjectSessionFactory projectFactory,
               const Crescendo::SpectraHostOptions& options) try {
    // --- BOOT SEQUENCE ---
    std::cout << "========================================================\n";
    std::cout << " CRESCENDO SDK - SPECTRA EDITOR (v1.0)\n";
    std::cout << "========================================================\n";

    std::string projectPath = GetCommandLineArg(argc, argv, "-project");
#ifndef __EMSCRIPTEN__
    const std::string gameScene = GetCommandLineArg(argc, argv, "-game");
    if (projectPath.empty() && !gameScene.empty()) projectPath = fs::absolute(gameScene).parent_path().string();
    std::string resolvedGameScene = gameScene;
#endif
    
    if (projectPath.empty()) {
        std::cout << "[Boot] Starting without a project.\n";
    } else {
        projectPath = fs::absolute(projectPath).lexically_normal().string();
        std::cout << "[Boot] Target Project Directory: " << projectPath << '\n';
    }

    // The explicit command-line project root is authoritative before Engine starts.
    if (!projectPath.empty()) VirtualFileSystem::Get().SetProjectRoot(projectPath);
    const auto project = Crescendo::ConfigManager::loadProjectLaunch(projectPath);
    Crescendo::Engine engine(projectFactory, [](const SDL_Event& event) {
        if (ImGui::GetCurrentContext() != nullptr) ImGui_ImplSDL2_ProcessEvent(&event);
    });
    std::string title = options.windowTitle;
    if (title.empty()) {
        title = "Spectra - Crescendo Engine";
#ifndef __EMSCRIPTEN__
        if (!gameScene.empty()) title = project.name.empty() ? "Crescendo Game" : project.name;
#endif
    }
    const int windowWidth = options.windowWidth > 0 ? options.windowWidth : 1920;
    const int windowHeight = options.windowHeight > 0 ? options.windowHeight : 1080;

    std::unique_ptr<Crescendo::IRenderer> nativeRenderer;
#ifndef __EMSCRIPTEN__
    nativeRenderer = std::make_unique<Crescendo::RenderingServer>(
        std::make_unique<Crescendo::EditorUI>(!gameScene.empty()));
#endif
    if (!engine.Initialize(title.c_str(), windowWidth, windowHeight, projectPath, std::move(nativeRenderer))) {
        std::cerr << "Failed to initialize Crescendo Engine!" << std::endl;
        return -1;
    }

#ifndef __EMSCRIPTEN__
    if (!gameScene.empty()) {
        if (!resolvedGameScene.empty() && !fs::path(resolvedGameScene).is_absolute() && !projectPath.empty()) {
            std::string resolveError;
            if (const auto resolved = VirtualFileSystem::ResolveProjectReferenceForRoot(
                    projectPath, resolvedGameScene, &resolveError)) {
                resolvedGameScene = resolved.physicalPath;
            } else {
                resolvedGameScene = (fs::path(projectPath) / resolvedGameScene).lexically_normal().string();
            }
        }
        if (!engine.StartGame(resolvedGameScene)) return -1;
        } else
#endif
        if (options.loadProjectStartupScene && !project.startupScene.empty()) {
            if (!engine.OpenProject((fs::path(projectPath) / project.startupScene).string(), projectPath))
                engine.CloseProject();
        }
    engine.Run();
    engine.Shutdown();

    return 0;
} catch (const std::exception& error) {
    std::cerr << "[Spectra] " << error.what() << '\n';
    return -1;
}
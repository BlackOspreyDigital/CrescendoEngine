#include <iostream>
#include <string>
#include <filesystem>
#include "core/Engine.hpp"
#include "IO/ConfigManager.hpp"
#include "SpectraMain.hpp"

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
    // --- BOOT SEQUENCE ---
    std::cout << "========================================================\n";
    std::cout << " CRESCENDO SDK - SPECTRA EDITOR (v1.0)\n";
    std::cout << "========================================================\n";

    std::string projectPath = GetCommandLineArg(argc, argv, "-project");
#ifndef __EMSCRIPTEN__
    const std::string gameScene = GetCommandLineArg(argc, argv, "-game");
    if (projectPath.empty() && !gameScene.empty()) projectPath = fs::absolute(gameScene).parent_path().string();
#endif
    
    if (projectPath.empty()) {
        std::cout << "[Boot] Starting without a project.\n";
    } else {
        projectPath = fs::absolute(projectPath).lexically_normal().string();
        std::cout << "[Boot] Target Project Directory: " << projectPath << '\n';
    }

    const auto project = Crescendo::ConfigManager::loadProjectLaunch(projectPath);
    Crescendo::Engine engine(projectFactory);
    std::string title = "Spectra - Crescendo Engine";
#ifndef __EMSCRIPTEN__
    if (!gameScene.empty()) title = project.name.empty() ? "Crescendo Game" : project.name;
#endif

    // Boot up the engine and core servers, passing the project path
    if (!engine.Initialize(title.c_str(), 1920, 1080, projectPath)) {
        std::cerr << "Failed to initialize Crescendo Engine!" << std::endl;
        return -1;
    }

#ifndef __EMSCRIPTEN__
    if (!gameScene.empty()) {
        if (!engine.StartGame(gameScene)) return -1;
    } else
#endif
    if (!project.startupScene.empty()) {
        engine.OpenProject((fs::path(projectPath) / project.startupScene).string(), projectPath);
    }
    engine.Run();
    engine.Shutdown();

    return 0;
}
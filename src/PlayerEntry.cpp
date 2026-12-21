#include <SDL2/SDL.h>
#include <crescendo/VirtualFileSystem.hpp>

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>

#include "IO/ConfigManager.hpp"
#include "core/Engine.hpp"
#include "servers/rendering/RenderingServer.hpp"

namespace {
int Usage() {
    std::cerr << "Usage: CrescendoPlayer -project <root> [-game <scene>]\n";
    return EXIT_FAILURE;
}

void PlayerEvent(const SDL_Event& event) {
    if (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE && !event.key.repeat) {
        SDL_Event quit{};
        quit.type = SDL_QUIT;
        SDL_PushEvent(&quit);
    }
}
} // namespace

int main(int argc, char* argv[]) try {
    std::string_view rootArg;
    std::string_view sceneArg;
    for (int i = 1; i < argc; ++i) {
        const std::string_view flag = argv[i];
        if (flag != "-project" && flag != "-game") return Usage();
        auto& value = flag == "-project" ? rootArg : sceneArg;
        if (!value.empty() || ++i == argc) return Usage();
        value = argv[i];
        if (value.empty() || value == "-project" || value == "-game") return Usage();
    }
    if (rootArg.empty()) return Usage();

    const auto projectRoot = VirtualFileSystem::CanonicalizeProjectRoot(rootArg);
    std::error_code error;
    if (projectRoot.empty() || !std::filesystem::is_directory(projectRoot, error)) {
        std::cerr << "[Player] Project root is not a directory: " << rootArg << '\n';
        return EXIT_FAILURE;
    }

    VirtualFileSystem::Get().SetProjectRoot(projectRoot);
    const auto project = Crescendo::ConfigManager::loadProjectLaunch(projectRoot);
    const std::string_view scene = sceneArg.empty() ? std::string_view(project.startupScene) : sceneArg;
    if (scene.empty()) {
        std::cerr << "[Player] No startup_scene in project.crescendo; specify -game <scene>.\n";
        return EXIT_FAILURE;
    }
    std::string sceneError;
    const auto resolved = VirtualFileSystem::ResolveProjectReferenceForRoot(projectRoot, scene, &sceneError);
    if (!resolved) {
        std::cerr << "[Player] Could not resolve scene '" << scene << "': " << sceneError << '\n';
        return EXIT_FAILURE;
    }
    if (!std::filesystem::is_regular_file(resolved.physicalPath, error)) {
        std::cerr << "[Player] Scene file does not exist or is not readable: " << resolved.physicalPath << '\n';
        return EXIT_FAILURE;
    }

    Crescendo::Engine engine(nullptr, PlayerEvent);
    const char* title = project.name.empty() ? "Crescendo Player" : project.name.c_str();
    if (!engine.Initialize(title, 1920, 1080, projectRoot, std::make_unique<Crescendo::RenderingServer>())) {
        std::cerr << "[Player] Failed to initialize Crescendo Engine.\n";
        return EXIT_FAILURE;
    }
    if (!engine.StartGame(resolved.physicalPath.string())) return EXIT_FAILURE;
    engine.Run();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << "[Player] " << error.what() << '\n';
    return EXIT_FAILURE;
}

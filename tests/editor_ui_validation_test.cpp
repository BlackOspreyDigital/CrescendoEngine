// Phase 3 ImGui remediation validation: editor startup, theme/docking setup,
// project loading, viewport resizing, MSAA switching,
// and shutdown. Requires a display and Vulkan; visual appearance is not asserted.

#include "core/Engine.hpp"
#include "servers/interface/EditorTheme.hpp"
#include "servers/interface/EditorUI.hpp"
#include "servers/rendering/RenderingServer.hpp"

#include <crescendo/BaseEntity.hpp>
#include <crescendo/VirtualFileSystem.hpp>

#include <SDL2/SDL.h>
#include <imgui.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>

namespace fs = std::filesystem;
using namespace Crescendo;

namespace {

int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << "\n";
    } else {
        std::cout << "PASS: " << message << "\n";
    }
}

void write_text(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

struct TemporaryTree {
    fs::path root;

    TemporaryTree() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root = fs::temp_directory_path() / ("crescendo-editor-ui-test-" + std::to_string(stamp));
        std::error_code error;
        fs::remove_all(root, error);
        fs::create_directories(root);
    }

    ~TemporaryTree() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

bool close_enough(const ImVec4& a, const ImVec4& b) {
    return std::fabs(a.x - b.x) < 1e-5f && std::fabs(a.y - b.y) < 1e-5f &&
           std::fabs(a.z - b.z) < 1e-5f && std::fabs(a.w - b.w) < 1e-5f;
}

void test_editor_lifecycle() {
    TemporaryTree fixture;
    const fs::path root = fs::canonical(fixture.root);
    const fs::path configHome = root / "config";
    if (SDL_setenv("XDG_CONFIG_HOME", configHome.string().c_str(), 1) != 0 ||
        SDL_setenv("XDG_CACHE_HOME", (root / "cache").string().c_str(), 1) != 0) {
        expect(false, "isolate editor settings and cache before initialization");
        return;
    }
    const fs::path project = fixture.root / "EditorProject";
    write_text(project / "project.crescendo",
               "[Project]\nname = 'EditorFixture'\nstartup_scene = 'scenes/main.json'\n");
    write_text(project / "scenes/main.json",
               "{\"SceneName\":\"EditorFixture\",\"Entities\":[]}\n");

    Engine engine;
    auto editor_ui = std::make_unique<EditorUI>();
    EditorUI* editor = editor_ui.get();
    const bool initialized = engine.Initialize(
        "Phase3EditorValidation", 960, 600, "",
        std::make_unique<RenderingServer>(std::move(editor_ui)));
    expect(initialized, "editor startup initializes engine and ImGui host");
    if (!initialized) return;

    auto* renderer = dynamic_cast<RenderingServer*>(engine.renderer.get());
    expect(renderer != nullptr, "native Vulkan renderer active");
    if (!renderer) return;

    // Editor startup: ImGui context, docking, backends, custom theme.
    expect(ImGui::GetCurrentContext() != nullptr, "ImGui context created on editor startup");
    ImGuiIO& io = ImGui::GetIO();
    const fs::path iniPath = configHome / "crescendo/spectra/imgui.ini";
    expect(io.IniFilename && fs::path(io.IniFilename) == iniPath,
           "editor settings resolve inside the temporary fixture");
    expect((io.ConfigFlags & ImGuiConfigFlags_DockingEnable) != 0,
           "docking enabled during editor startup");
    expect(io.BackendPlatformUserData != nullptr && io.BackendRendererUserData != nullptr,
           "SDL2 and Vulkan ImGui backends initialized");
    const ImGuiStyle& style = ImGui::GetStyle();
    expect(style.FrameRounding == 3.0f && style.WindowPadding.x == 10.0f && style.WindowPadding.y == 8.0f,
           "custom editor theme style applied");
    const auto& palette = EditorThemeSystem::GetPalette();
    expect(close_enough(style.Colors[ImGuiCol_WindowBg], palette.panelBackground) &&
               close_enough(style.Colors[ImGuiCol_CheckMark], palette.selected),
           "custom editor palette preserved");

    engine.ProcessEvents();
    engine.Update();
    engine.Render();

    // Project loading through the editor path.
    expect(engine.OpenProject((project / "scenes/main.json").string(), project.string()),
           "project loads through editor path");
    expect(engine.scene.name == "EditorFixture", "loaded project scene name");
    expect(fs::path(engine.currentProjectRoot) == fs::canonical(project),
           "loaded project root canonicalized");
    engine.ProcessEvents();
    engine.Update();
    engine.Render();

    // Viewport resizing through the real SDL window and swapchain path.
    SDL_Window* window = engine.displayServer.get_window();
    expect(window != nullptr, "editor SDL window available");
    if (window) {
        int initial_w = 0, initial_h = 0;
        SDL_GetWindowSize(window, &initial_w, &initial_h);
        const glm::vec2 initial_viewport = editor->GetViewportSize();
        expect(initial_viewport.x > 0.0f && initial_viewport.y > 0.0f,
               "initial editor viewport size is positive");

        const int resized_w = initial_w + 160;
        const int resized_h = initial_h + 120;
        SDL_SetWindowSize(window, resized_w, resized_h);
        glm::vec2 resized_viewport = initial_viewport;
        int actual_w = 0, actual_h = 0;
        for (int attempt = 0; attempt < 60; ++attempt) {
            engine.ProcessEvents();
            engine.Update();
            engine.Render();
            SDL_GetWindowSize(window, &actual_w, &actual_h);
            resized_viewport = editor->GetViewportSize();
            if (actual_w == resized_w && actual_h == resized_h &&
                resized_viewport != initial_viewport) {
                break;
            }
            SDL_Delay(10);
        }
        expect(actual_w == resized_w && actual_h == resized_h,
               "SDL window resized to requested dimensions");
        expect(resized_viewport.x > 0.0f && resized_viewport.y > 0.0f &&
                   resized_viewport != initial_viewport,
               "editor viewport resized after window resize");
        engine.Render();
        engine.Render();

        SDL_SetWindowSize(window, initial_w, initial_h);
        glm::vec2 restored_viewport = resized_viewport;
        for (int attempt = 0; attempt < 60; ++attempt) {
            engine.ProcessEvents();
            engine.Update();
            engine.Render();
            SDL_GetWindowSize(window, &actual_w, &actual_h);
            restored_viewport = editor->GetViewportSize();
            if (actual_w == initial_w && actual_h == initial_h &&
                restored_viewport != resized_viewport) {
                break;
            }
            SDL_Delay(10);
        }
        expect(actual_w == initial_w && actual_h == initial_h,
               "SDL window restored to initial dimensions");
        expect(restored_viewport.x > 0.0f && restored_viewport.y > 0.0f &&
                   restored_viewport != resized_viewport,
               "editor viewport resized back after restore");
        engine.Render();
    }

    // MSAA switching with frame rendering after each pipeline rebuild.
    renderer->SetMSAASamples(VK_SAMPLE_COUNT_1_BIT);
    expect(renderer->msaaSamples == VK_SAMPLE_COUNT_1_BIT, "MSAA set to 1x");
    engine.Render();
    renderer->SetMSAASamples(VK_SAMPLE_COUNT_4_BIT);
    expect(renderer->msaaSamples == VK_SAMPLE_COUNT_4_BIT, "MSAA switched 1x -> 4x");
    engine.Render();
    engine.Render();
    renderer->SetMSAASamples(VK_SAMPLE_COUNT_1_BIT);
    expect(renderer->msaaSamples == VK_SAMPLE_COUNT_1_BIT, "MSAA switched 4x -> 1x");
    engine.Render();

    // Custom styling/docking survives frame rendering and resizes.
    expect((ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable) != 0 &&
               ImGui::GetStyle().FrameRounding == 3.0f,
           "docking and custom styling remain active after resize/MSAA frames");

    engine.CloseProject();
    engine.Shutdown();
    expect(ImGui::GetCurrentContext() == nullptr, "ImGui context destroyed on editor shutdown");
    expect(!VirtualFileSystem::Get().HasProject() && !VirtualFileSystem::Get().IsMounted(),
           "editor shutdown clears VFS project");
    expect(engine.renderer == nullptr, "editor shutdown releases renderer");
    expect(fs::is_regular_file(iniPath), "editor shutdown saves its fixture INI");
}

} // namespace

int main() {
#ifndef _WIN32
    if (!std::getenv("DISPLAY") && !std::getenv("WAYLAND_DISPLAY")) {
        std::cerr << "SKIP: Editor UI validation requires a display server (DISPLAY or WAYLAND_DISPLAY).\n";
        return 77;
    }
#endif

    test_editor_lifecycle();

    if (failures != 0) {
        std::cerr << failures << " editor UI validation check(s) failed.\n";
        return 1;
    }
    std::cout << "All editor UI validation tests passed.\n";
    return 0;
}

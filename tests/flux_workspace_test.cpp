#include "servers/interface/FluxWorkspace.hpp"
#include <crescendo/VirtualFileSystem.hpp>

#include <imgui.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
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

struct TempProject {
    fs::path root;
    TempProject() {
        root = fs::temp_directory_path() /
            ("crescendo-flux-workspace-test-" + std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
        std::error_code error;
        fs::remove_all(root, error);
        fs::create_directories(root / "assets/vfx");
        std::ofstream(root / "project.crescendo") << "[Project]\nname = 'Flux Workspace Test'\nstartup_scene = 'scene.json'\n";
        VirtualFileSystem::Get().SetProjectRoot(root.string());
    }
    ~TempProject() {
        VirtualFileSystem::Get().ClearProjectRoot();
        std::error_code error;
        fs::remove_all(root, error);
    }
};

void test_workspace_logic() {
    TempProject project;
    FluxWorkspace workspace;
    workspace.SetProjectRoot(project.root.string());
    expect(!workspace.HasAsset(), "workspace starts without an active asset");
    expect(workspace.Assets().empty(), "workspace starts with an empty asset list");

    std::string error;
    const auto expectCall = [&](bool result, const char* label) {
        expect(result, std::string(label) + (result ? "" : ": " + error));
    };
    expectCall(workspace.CreateNewEffect(&error), "CreateNewEffect succeeds");
    expect(workspace.HasAsset(), "CreateNewEffect opens the new asset");
    expect(workspace.CurrentPath() == "project://assets/vfx/NewEffect.vfx", "new asset path is canonical");
    expect(!workspace.IsDirty(), "new saved asset is clean");
    expect(workspace.Compiled() != nullptr, "new starter asset compiles");
    expect(workspace.Diagnostics().empty(), "new starter asset has no diagnostics");
    expect(fs::exists(project.root / "assets/vfx/NewEffect.vfx"), "new asset is written through VFS");
    expect(workspace.Assets().size() == 1 && workspace.Assets()[0] == workspace.CurrentPath(),
           "new asset appears in the workspace asset list");

    const std::size_t initialEmitters = workspace.CurrentAsset()->emitters.size();
    expectCall(workspace.AddEmitter(&error), "AddEmitter succeeds");
    expect(workspace.CurrentAsset()->emitters.size() == initialEmitters + 1, "AddEmitter appends an emitter");
    expect(workspace.IsDirty() && workspace.CanUndo(), "AddEmitter marks the asset dirty and undoable");
    expect(workspace.Undo(), "Undo succeeds after AddEmitter");
    expect(workspace.CurrentAsset()->emitters.size() == initialEmitters, "Undo restores emitter count");
    expect(workspace.CanRedo(), "Undo enables redo");
    expect(workspace.Redo(), "Redo succeeds");
    expect(workspace.CurrentAsset()->emitters.size() == initialEmitters + 1, "Redo reapplies emitter addition");

    expectCall(workspace.AddMaterial(&error), "AddMaterial succeeds");
    const std::size_t materialCount = workspace.CurrentAsset()->materials.size();
    expect(materialCount == 1, "AddMaterial adds one material");
    expectCall(workspace.AddModule(0, Flux::ModuleType::Burst, &error), "AddModule Burst succeeds");
    expect(!workspace.AddModule(0, Flux::ModuleType::Gravity, &error), "AddModule rejects duplicate singleton type");
    expectCall(workspace.AddModule(0, Flux::ModuleType::Burst, &error), "multiple Burst modules are allowed");
    const std::size_t moduleCount = workspace.CurrentAsset()->emitters[0].modules.size();
    expectCall(workspace.RemoveModule(0, moduleCount - 1, &error), "RemoveModule succeeds");
    expect(workspace.CurrentAsset()->emitters[0].modules.size() == moduleCount - 1, "RemoveModule removes one module");

    expectCall(workspace.AddExposedParameter(&error), "Add first exposed parameter");
    expectCall(workspace.AddExposedParameter(&error), "Add second exposed parameter");
    expectCall(workspace.AddExposedParameter(&error), "Add third exposed parameter");
    expect(!workspace.AddExposedParameter(&error), "fourth exposed parameter is rejected when all targets are used");
    expectCall(workspace.RemoveExposedParameter(0, &error), "RemoveExposedParameter succeeds");

    expectCall(workspace.SaveAsset(&error), "SaveAsset succeeds");
    expect(!workspace.IsDirty(), "SaveAsset clears dirty state");
    expect(workspace.TakePendingSceneReload() == workspace.CurrentPath(),
           "SaveAsset queues the saved asset for scene playback reload");
    expect(workspace.TakePendingSceneReload().empty(), "queued scene playback reload is consumed once");
    const std::size_t savedEmitters = workspace.CurrentAsset()->emitters.size();
    expectCall(workspace.AddEmitter(&error), "dirtying an asset before reload");
    expectCall(workspace.ReloadAsset(&error), "ReloadAsset succeeds");
    expect(!workspace.IsDirty() && workspace.CurrentAsset()->emitters.size() == savedEmitters,
           "ReloadAsset restores saved contents and clears dirty state");
    expect(!workspace.CanUndo() && !workspace.CanRedo(), "ReloadAsset clears history");
    expect(workspace.TakePendingSceneReload() == workspace.CurrentPath(),
           "ReloadAsset queues the reloaded asset for scene playback reload");
    expectCall(workspace.AddEmitter(&error), "dirtying a saved asset");
    expect(workspace.IsDirty(), "edit after reload is dirty");
    expect(workspace.Undo() && !workspace.IsDirty(), "Undo back to saved contents clears dirty state");
    expect(workspace.Redo() && workspace.IsDirty(), "Redo past saved contents is dirty again");
    expect(workspace.Undo() && !workspace.IsDirty(), "Undo restores the saved dirty state");

    const std::string savedPath = workspace.CurrentPath();
    const std::size_t savedCount = workspace.CurrentAsset()->emitters.size();
    {
        std::ofstream(project.root / "assets/vfx/Bad.vfx") << "{ this is not json";
    }
    workspace.RefreshAssets();
    expect(workspace.Assets().size() == 2, "RefreshAssets lists malformed .vfx files for diagnostics");
    expect(!workspace.OpenAsset("assets/vfx/Bad.vfx", &error) && !error.empty(),
           "OpenAsset rejects malformed JSON");
    expect(workspace.CurrentPath() == savedPath && workspace.CurrentAsset() &&
               workspace.CurrentAsset()->emitters.size() == savedCount && !workspace.IsDirty(),
           "failed open preserves the previous working asset");
    error.clear();
    expect(!workspace.OpenAsset("assets/vfx/Missing.vfx", &error) && !error.empty(),
           "OpenAsset reports a missing asset");
    expect(workspace.CurrentPath() == savedPath && workspace.HasAsset(),
           "missing asset also preserves the active asset");

    // The second generated asset must not overwrite the first.
    expectCall(workspace.CreateNewEffect(&error), "CreateNewEffect creates another effect");
    expect(workspace.CurrentPath() == "project://assets/vfx/NewEffect2.vfx",
           "repeated creation chooses a unique filename");
    expect(workspace.Assets().size() == 3, "asset list refreshes after creating another effect");

    workspace.Reset();
    expect(!workspace.HasAsset() && workspace.Assets().empty(), "Reset clears asset and catalog");
    workspace.SetProjectRoot(project.root.string());
    expect(workspace.Assets().size() == 3, "SetProjectRoot restores the catalog");
}

void test_workspace_draw_smoke() {
    TempProject project;
    FluxWorkspace workspace;
    workspace.SetProjectRoot(project.root.string());
    std::string error;
    expect(workspace.CreateNewEffect(&error), "workspace asset created for draw smoke");

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1400.0f, 900.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.Fonts->AddFontDefault();
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    (void)pixels; (void)width; (void)height;
    io.Fonts->SetTexID(static_cast<ImTextureID>(1));

    bool open = true;
    ImGui::NewFrame();
    workspace.Draw(&open);
    ImGui::Render();
    const ImDrawData* drawData = ImGui::GetDrawData();
    expect(open && drawData != nullptr && drawData->TotalVtxCount > 0,
           "workspace draws its project list and editor without a graphics device");
    ImGui::DestroyContext();
}

} // namespace

int main() {
    test_workspace_logic();
    test_workspace_draw_smoke();
    if (failures != 0) {
        std::cerr << failures << " check(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "All Flux workspace tests passed\n";
    return EXIT_SUCCESS;
}

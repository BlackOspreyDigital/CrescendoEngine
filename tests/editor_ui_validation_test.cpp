// Phase 3 ImGui remediation validation: editor startup, theme/docking setup,
// project loading, inspector interaction, viewport resizing, MSAA switching,
// and shutdown. Requires a display and Vulkan; visual appearance is not asserted.

#include "core/Engine.hpp"
#include "servers/interface/EditorInspectors.hpp"
#include "servers/interface/EditorTheme.hpp"
#include "servers/interface/EditorUI.hpp"
#include "servers/interface/FluxWorkspace.hpp"
#include "servers/rendering/RenderingServer.hpp"
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include "IO/SceneSerializer.hpp"
#include "core/SceneVfxPlayback.hpp"
#include "scene/Scene.hpp"

#include <crescendo/BaseEntity.hpp>
#include <crescendo/VirtualFileSystem.hpp>

#include <SDL2/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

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

struct PreviewSink final : BillboardSink {
    std::vector<Billboard> sprites;
    void Submit(const Billboard* submitted, std::size_t count) override {
        if (submitted && count) sprites.insert(sprites.end(), submitted, submitted + count);
    }
};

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

// Headless ImGui validation of the custom inspector draw functions.
void test_inspector_interaction() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1200.0f, 1400.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.Fonts->AddFontDefault();
    unsigned char* atlas_pixels = nullptr;
    int atlas_width = 0;
    int atlas_height = 0;
    io.Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_width, &atlas_height);
    (void)atlas_pixels;
    (void)atlas_width;
    (void)atlas_height;
    io.Fonts->SetTexID(static_cast<ImTextureID>(1));

    auto render_inspector = [&](CBaseEntity& entity, bool material, ImVec2 mouse, bool mouse_down,
                                ImVec2* out_min, ImVec2* out_max) {
        io.MousePos = mouse;
        io.MouseDown[0] = mouse_down;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(420.0f, 1100.0f), ImGuiCond_Always);
        ImGui::Begin("InspectorValidation", nullptr,
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse);
        if (material)
            DrawMaterialInspector(entity);
        else
            DrawEntityTransformInspector(entity, nullptr, true);
        const ImVec2 mn = ImGui::GetItemRectMin();
        const ImVec2 mx = ImGui::GetItemRectMax();
        if (out_min) *out_min = mn;
        if (out_max) *out_max = mx;
        ImGui::End();
        ImGui::Render();
        const ImDrawData* draw_data = ImGui::GetDrawData();
        return draw_data != nullptr && draw_data->TotalVtxCount > 0;
    };

    CBaseEntity transform;
    transform.origin = glm::dvec3(1.0, 2.0, 3.0);
    transform.scale = glm::vec3(1.0f, 1.0f, 1.0f);
    ImVec2 scale_min, scale_max;
    const bool transform_drew = render_inspector(transform, false, ImVec2(-1000.0f, -1000.0f), false,
                                                 &scale_min, &scale_max);
    expect(transform_drew, "transform inspector renders widgets");

    // Drag the first component of the final DragFloat3 (Scale).
    const ImVec2 scale_target(scale_min.x + (scale_max.x - scale_min.x) / 6.0f,
                              (scale_min.y + scale_max.y) * 0.5f);
    render_inspector(transform, false, scale_target, false, nullptr, nullptr);
    render_inspector(transform, false, scale_target, true, nullptr, nullptr);
    render_inspector(transform, false, ImVec2(scale_target.x + 140.0f, scale_target.y), true,
                     nullptr, nullptr);
    render_inspector(transform, false, ImVec2(scale_target.x + 140.0f, scale_target.y), false,
                     nullptr, nullptr);
    expect(transform.scale != glm::vec3(1.0f, 1.0f, 1.0f),
           "dragging transform inspector updates entity scale");
    expect(transform.origin == glm::dvec3(1.0, 2.0, 3.0),
           "transform inspector scale edit does not move the entity");

    CBaseEntity material;
    material.alphaMode = CBaseEntity::AlphaMode::Legacy;
    material.fastGlass = false;
    material.transmission = 0.0f;
    ImVec2 transmission_min, transmission_max;
    const bool material_drew = render_inspector(material, true, ImVec2(-1000.0f, -1000.0f), false,
                                                &transmission_min, &transmission_max);
    expect(material_drew, "material inspector renders widgets");

    // The final row is the Transmission slider followed by its label: click inside
    // the slider frame (left quarter of the reported row rect).
    const ImVec2 slider_target(transmission_min.x + (transmission_max.x - transmission_min.x) * 0.25f,
                               (transmission_min.y + transmission_max.y) * 0.5f);
    render_inspector(material, true, slider_target, false, nullptr, nullptr);
    render_inspector(material, true, slider_target, true, nullptr, nullptr);
    render_inspector(material, true, slider_target, false, nullptr, nullptr);
    expect(material.transmission > 0.0f, "clicking material inspector slider updates material transmission");

    Voxel::VoxelPlanetComponent planet;
    planet.biomeAssetPath = "project://assets/biomes/test.json";
    planet.biomeAssetId = "test_biome";
    planet.biomeAssetHash = 123;
    Grove::ScatterRecipe planetScatterRecipe;
    planetScatterRecipe.id = "planet_oak_scatter";
    planetScatterRecipe.species = "oak";
    Grove::ScatterRecipe pineScatterRecipe;
    pineScatterRecipe.id = "planet_pine_scatter";
    pineScatterRecipe.species = "pine";
    const std::vector<Grove::ScatterRecipe> planetScatterRecipes{
        planetScatterRecipe, pineScatterRecipe};
    Voxel::PlanetGroveScatterLayer oakLayer;
    oakLayer.enabled = true;
    oakLayer.recipe = "planet_oak_scatter";
    oakLayer.streaming.async = true;
    oakLayer.streaming.requireResidentTerrain = true;
    oakLayer.active = true;
    oakLayer.providerId = "pg_test";
    oakLayer.providerPlacements = 128;
    oakLayer.stats.async = true;
    oakLayer.stats.residentCells = 4;
    oakLayer.stats.loadedCells = 4;
    oakLayer.stats.placements = 128;
    oakLayer.stats.terrainGating = true;
    oakLayer.stats.terrainResidentChunks = 6;
    Voxel::PlanetGroveScatterLayer pineLayer;
    pineLayer.enabled = false;
    pineLayer.recipe = "planet_pine_scatter";
    planet.planetScatterLayers = {oakLayer, pineLayer};
    planet.planetScatterActive = true;
    planet.planetScatterProviderId = "pg_test";
    planet.planetScatterProviderPlacements = 128;
    planet.planetScatterStats = oakLayer.stats;
    Camera planetCamera;
    PlanetOrbitController planetOrbitController;
    const float originalBiomeNoise = planet.settings.biome.highlandNoiseInfluence;
    auto render_planet_inspector = [&](ImVec2 mouse, bool mouse_down,
                                       ImVec2* out_min, ImVec2* out_max) {
        io.MousePos = mouse;
        io.MouseDown[0] = mouse_down;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(420.0f, 2200.0f), ImGuiCond_Always);
        ImGui::Begin("PlanetInspectorValidation", nullptr,
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse);
        DrawPlanetBiomeAssetInspector(planet);
        DrawPlanetScatterInspector(planet, planetScatterRecipes);
        DrawPlanetCameraInspector(planet, planetOrbitController, planetCamera);
        DrawPlanetSurfaceAndBiomeInspector(planet);
        const ImVec2 mn = ImGui::GetItemRectMin();
        const ImVec2 mx = ImGui::GetItemRectMax();
        if (out_min) *out_min = mn;
        if (out_max) *out_max = mx;
        ImGui::End();
        ImGui::Render();
        const ImDrawData* draw_data = ImGui::GetDrawData();
        return draw_data != nullptr && draw_data->TotalVtxCount > 0;
    };
    ImVec2 planet_min, planet_max;
    expect(render_planet_inspector(ImVec2(-1000.0f, -1000.0f), false, &planet_min, &planet_max),
           "planet surface and biome inspector renders widgets");
    const ImVec2 planet_target(planet_min.x + (planet_max.x - planet_min.x) * 0.25f,
                               (planet_min.y + planet_max.y) * 0.5f);
    render_planet_inspector(planet_target, false, nullptr, nullptr);
    render_planet_inspector(planet_target, true, nullptr, nullptr);
    render_planet_inspector(ImVec2(planet_target.x + 60.0f, planet_target.y), true,
                            nullptr, nullptr);
    render_planet_inspector(ImVec2(planet_target.x + 60.0f, planet_target.y), false,
                            nullptr, nullptr);
    expect(planet.settings.biome.highlandNoiseInfluence != originalBiomeNoise,
           "dragging planet inspector biome slider updates highland influence");
    std::string planetValidationError;
    expect(planet.Validate(&planetValidationError),
           "planet inspector produced invalid settings: " + planetValidationError);

    ImGui::DestroyContext();
    expect(ImGui::GetCurrentContext() == nullptr, "headless inspector ImGui context destroyed");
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
    write_text(project / "assets/vfx/Preview.vfx", R"({
  "schema_version": 1,
  "name": "Editor Preview",
  "duration": 2.0,
  "looping": true,
  "seed": 7,
  "emitters": [{
    "id": "e",
    "name": "Preview Emitter",
    "enabled": true,
    "material": "procedural",
    "start_delay": 0.0,
    "duration": 2.0,
    "capacity": 16,
    "atlas_frame": 0,
    "modules": [
      {"id": "b", "type": "burst", "time": 0.0, "count": 4},
      {"id": "life", "type": "lifetime", "min": 1.0, "max": 1.5},
      {"id": "size", "type": "size_over_life", "start": 0.3, "end": 0.1, "aspect": 1.0},
      {"id": "color", "type": "color_over_life", "colors": [[1.0, 0.6, 0.2, 0.9]]}
    ]
  }]
})");
    write_text(project / "assets/vfx/SceneMulti.vfx", R"({
  "schema_version": 1,
  "name": "Scene Multi",
  "duration": 2.0,
  "looping": true,
  "seed": 11,
  "emitters": [{
    "id": "e",
    "name": "Scene Emitter",
    "enabled": true,
    "material": "procedural",
    "start_delay": 0.0,
    "duration": 2.0,
    "capacity": 16,
    "atlas_frame": 0,
    "modules": [
      {"id": "b", "type": "burst", "time": 0.0, "count": 2},
      {"id": "life", "type": "lifetime", "min": 1.0, "max": 1.5},
      {"id": "size", "type": "size_over_life", "start": 0.3, "end": 0.1, "aspect": 1.0},
      {"id": "color", "type": "color_over_life", "colors": [[0.3, 0.7, 1.0, 0.9]]}
    ]
  }]
})");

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

    {
        const std::string sceneVfxPath =
            VirtualFileSystem::Get().CanonicalProjectReference("assets/vfx/SceneMulti.vfx");
        auto* sceneVfxA = engine.scene.CreateEntity("env_vfx");
        sceneVfxA->targetName = "Engine VFX A";
        sceneVfxA->origin = {10.0, 0.0, 2.0};
        sceneVfxA->vfxPath = sceneVfxPath;
        auto* sceneVfxB = engine.scene.CreateEntity("env_vfx");
        sceneVfxB->targetName = "Engine VFX B";
        sceneVfxB->origin = {-5.0, 4.0, 1.0};
        sceneVfxB->vfxPath = sceneVfxPath;

        engine.ProcessEvents();
        engine.Update();
        engine.Render();
        auto multiStats = renderer->GetBillboardStats();
        expect(multiStats.submitted == 4 && multiStats.accepted == 4 && multiStats.drawCalls >= 1,
               "engine renders all attached scene VFX entities without the workspace open");

        engine.currentState = EngineState::Playing;
        engine.Update();
        engine.Render();
        multiStats = renderer->GetBillboardStats();
        expect(multiStats.accepted == 4, "multi-entity scene VFX plays in Playing state");
        engine.currentState = EngineState::Paused;
        engine.Update();
        engine.Render();
        multiStats = renderer->GetBillboardStats();
        expect(multiStats.accepted == 4, "multi-entity scene VFX renders while paused");
        engine.currentState = EngineState::Editor;
        engine.Update();
        engine.Render();

        engine.scene.DeleteEntity(sceneVfxB->index);
        engine.Update();
        engine.Render();
        multiStats = renderer->GetBillboardStats();
        expect(multiStats.accepted == 2, "engine scene VFX updates when one attached entity is deleted");
        engine.scene.DeleteEntity(sceneVfxA->index);
        engine.Update();
        engine.Render();
        multiStats = renderer->GetBillboardStats();
        expect(multiStats.accepted == 0, "engine scene VFX clears when all attached entities are removed");
    }

    editor->OpenFluxWorkspaceAsset("assets/vfx/Preview.vfx");
    engine.ProcessEvents();
    engine.Update();
    engine.Render();
    const auto previewStats = renderer->GetBillboardStats();
    expect(previewStats.submitted >= 4 && previewStats.accepted >= 4 && previewStats.drawCalls >= 1,
           "Flux workspace renders its live editor preview billboards");

    {
        std::string error;
        FluxWorkspace preview;
        preview.SetRenderer(renderer);
        preview.SetProjectRoot(project.string());
        expect(preview.OpenAsset("assets/vfx/Preview.vfx", &error), "standalone preview workspace opens fixture effect");
        auto status = preview.PreviewStatus();
        expect(status && status->playback == Flux::Playback::Playing && status->particles >= 4,
               "workspace preview starts playing with burst particles");
        expect(preview.PausePreview() && preview.PreviewStatus()->playback == Flux::Playback::Paused,
               "workspace preview pauses");
        const double pausedAt = preview.PreviewStatus()->time;
        preview.PreparePreview(*renderer, 0.2f, true, true);
        expect(preview.PreviewStatus()->time == pausedAt, "paused preview does not advance during frame preparation");
        expect(preview.PlayPreview() && preview.PreviewStatus()->playback == Flux::Playback::Playing,
               "workspace preview resumes");
        preview.PreparePreview(*renderer, 0.1f, true, true);
        expect(preview.PreviewStatus()->time > pausedAt, "playing preview advances with frame preparation");
        expect(preview.RestartPreview() && preview.PreviewStatus()->time == 0.0 &&
                   preview.PreviewStatus()->particles >= 4,
               "workspace preview restarts its timeline and burst");

        PreviewSink sink;
        preview.PreparePreview(*renderer, 0.0f, true, true);
        preview.GatherPreviewBillboards(sink);
        expect(!sink.sprites.empty(), "workspace preview gathers billboards for the editor");
        const glm::dvec3 baseCenter = sink.sprites.empty() ? glm::dvec3(0.0) : sink.sprites.front().center;
        expect(preview.SetPreviewTransform({{10.0, -20.0, 30.0}}), "workspace preview accepts origin translation");
        sink.sprites.clear();
        preview.PreparePreview(*renderer, 0.0f, true, true);
        preview.GatherPreviewBillboards(sink);
        expect(!sink.sprites.empty() && glm::length(sink.sprites.front().center - (baseCenter + glm::dvec3(10.0, -20.0, 30.0))) < 0.01,
               "preview origin translates local-space preview billboards");
        expect(preview.SetPreviewEnabled(false), "workspace preview disable succeeds");
        sink.sprites.clear();
        preview.GatherPreviewBillboards(sink);
        expect(sink.sprites.empty(), "disabled preview submits no billboards");
        expect(preview.SetPreviewEnabled(true), "workspace preview re-enable succeeds");
        expect(preview.AddEmitter(&error) && preview.PreviewStatus().has_value() && preview.PreviewError().empty(),
               "live asset edit updates the workspace preview");

        std::error_code copyError;
        fs::create_directories(project / "assets/textures");
        fs::copy_file(fs::path(CRESCENDO_FLUX_ASSET_FIXTURE_DIR) / "assets/textures/glow.png",
                      project / "assets/textures/glow.png", fs::copy_options::overwrite_existing, copyError);
        expect(!copyError && fs::exists(project / "assets/textures/glow.png"), "textured preview fixture copied");
        write_text(project / "assets/vfx/TexturedPreview.vfx", R"({
  "schema_version": 1,
  "name": "Textured Editor Preview",
  "duration": 2.0,
  "looping": true,
  "seed": 9,
  "materials": [{
    "id": "glow",
    "name": "Glow",
    "kind": "texture",
    "texture": "assets/textures/glow.png",
    "role": "color",
    "emissive_intensity": 1.5
  }],
  "emitters": [{
    "id": "e",
    "name": "Textured Emitter",
    "enabled": true,
    "material": "glow",
    "start_delay": 0.0,
    "duration": 2.0,
    "capacity": 8,
    "atlas_frame": 0,
    "modules": [
      {"id": "b", "type": "burst", "time": 0.0, "count": 2},
      {"id": "life", "type": "lifetime", "min": 1.0, "max": 1.0},
      {"id": "size", "type": "size_over_life", "start": 0.5, "end": 0.5, "aspect": 1.0},
      {"id": "color", "type": "color_over_life", "colors": [[1.0, 0.8, 0.4, 0.9]]}
    ]
  }]
})");
        expect(preview.OpenAsset("assets/vfx/TexturedPreview.vfx", &error) &&
                   preview.PreviewError().empty(),
               "textured preview effect compiles and binds its material");
        sink.sprites.clear();
        preview.PreparePreview(*renderer, 0.0f, true, true);
        preview.GatherPreviewBillboards(sink);
        expect(!sink.sprites.empty() &&
                   std::any_of(sink.sprites.begin(), sink.sprites.end(),
                               [](const Billboard& sprite) { return sprite.material != 0; }),
               "textured preview gathers sprites with a registered material handle");

        Scene attachmentScene;
        auto* leading = attachmentScene.CreateEntity("prop_dynamic");
        leading->targetName = "Leading Entity";
        auto* attached = attachmentScene.CreateEntity("env_vfx");
        attached->targetName = "VFX Target";
        attached->origin = {25.0, -10.0, 4.0};
        preview.SetScene(&attachmentScene, attached->index);

        FluxWorkspace unopened;
        unopened.SetRenderer(renderer);
        unopened.SetProjectRoot(project.string());
        unopened.SetScene(&attachmentScene, attached->index);
        expect(!unopened.AttachPreviewToEntity(attached->index, &error) && attached->vfxPath.empty(),
               "attachment requires an open compiled effect");

        preview.SetRenderer(nullptr);
        expect(!preview.AttachPreviewToEntity(attached->index, &error) && attached->vfxPath.empty(),
               "attachment rejects an effect with no active preview");
        preview.SetRenderer(renderer);
        error.clear();

        expect(preview.AttachPreviewToEntity(attached->index, &error),
               "workspace preview attaches to a scene entity: " + error);
        expect(attached->vfxPath == preview.CurrentPath() && preview.PreviewAttached() &&
                   preview.AttachedEntityIndex() == attached->index &&
                   preview.AttachedEntityName() == "VFX Target",
               "scene attachment stores the canonical VFX path and entity identity");

        attached->targetName = "VFX Target Renamed";
        preview.SetScene(&attachmentScene, attached->index);
        expect(preview.PreviewAttached() && preview.AttachedEntityIndex() == attached->index &&
                   preview.AttachedEntityName() == "VFX Target Renamed",
               "renaming an attached entity preserves attachment and reports its live name");

        preview.PreparePreview(*renderer, 0.0f, true, true);
        expect(preview.PreviewAttachedVisible(),
               "visible attached workspace preview owns its scene entity rendering");
        expect(preview.SetPreviewEnabled(false), "workspace preview disables while attached");
        preview.PreparePreview(*renderer, 0.0f, true, true);
        expect(!preview.PreviewAttachedVisible(),
               "disabled workspace preview yields the attached entity to scene playback");
        expect(preview.SetPreviewEnabled(true), "workspace preview re-enables while attached");
        preview.PreparePreview(*renderer, 0.0f, true, true);
        expect(preview.PreviewAttachedVisible(),
               "re-enabled workspace preview resumes ownership of its attached entity");
        preview.PreparePreview(*renderer, 0.0f, false, true);
        expect(!preview.PreviewAttachedVisible(),
               "attached workspace preview does not own scene entity rendering outside Editor state");
        preview.PreparePreview(*renderer, 0.0f, true, true);

        sink.sprites.clear();
        preview.PreparePreview(*renderer, 0.0f, true, true);
        preview.GatherPreviewBillboards(sink);
        expect(!sink.sprites.empty() &&
                   glm::length(sink.sprites.front().center - attached->origin) < 0.01,
               "attached preview follows the entity origin");

        attachmentScene.DeleteEntity(leading->index);
        preview.SetScene(&attachmentScene, attached->index);
        expect(preview.PreviewAttached() && preview.AttachedEntityIndex() == attached->index,
               "deleting an entity before the attached entity preserves attachment after reindexing");

        attached->origin = {31.0, -7.0, 6.0};
        sink.sprites.clear();
        preview.PreparePreview(*renderer, 0.0f, true, false);
        preview.GatherPreviewBillboards(sink);
        expect(!sink.sprites.empty() &&
                   glm::length(sink.sprites.front().center - attached->origin) < 0.01,
               "attached preview follows entity movement and stays active with the workspace closed");

        preview.DetachPreview();
        expect(!preview.PreviewAttached() && attached->vfxPath.empty(),
               "detaching clears the entity VFX path and preview attachment");
        attached->vfxPath = preview.CurrentPath();
        expect(preview.OpenAsset("assets/vfx/TexturedPreview.vfx", &error) && preview.PreviewAttached() &&
                   preview.AttachedEntityIndex() == attached->index,
               "opening an attached effect reattaches its preview to the scene entity");

        const fs::path attachedScenePath = project / "scenes/attached.json";
        SceneSerializer serializer(&attachmentScene, renderer);
        expect(serializer.Serialize(attachedScenePath.string()), "scene with VfxPath serializes");
        Scene reloadedScene;
        SceneSerializer reloader(&reloadedScene, renderer);
        expect(reloader.Deserialize(attachedScenePath.string()), "scene with VfxPath deserializes");
        std::string validationError;
        expect(SceneSerializer::ValidateProjectFile(attachedScenePath.string(), project.string(), &validationError),
               "scene with existing VfxPath passes preflight");
        write_text(project / "scenes/missing-vfx.json",
                   "{\"Entities\":[{\"TargetName\":\"Missing VFX\",\"ClassName\":\"env_vfx\","
                   "\"VfxPath\":\"assets/vfx/Missing.vfx\"}]}\n");
        expect(!SceneSerializer::ValidateProjectFile((project / "scenes/missing-vfx.json").string(),
                                                     project.string(), &validationError) && !validationError.empty(),
               "scene preflight rejects a missing VfxPath reference");
        write_text(project / "scenes/malformed-vfx.json",
                   "{\"Entities\":[{\"TargetName\":\"Malformed VFX\",\"VfxPath\":42}]}\n");
        expect(!SceneSerializer::ValidateProjectFile((project / "scenes/malformed-vfx.json").string(),
                                                     project.string(), &validationError) && !validationError.empty(),
               "scene preflight rejects a non-string VfxPath");
        write_text(project / "assets/vfx/Broken.vfx",
                   "{\"schema_version\":1,\"name\":\"Broken\",\"duration\":1.0,"
                   "\"emitters\":[{\"id\":\"e\",\"capacity\":1,\"material\":\"missing\"}]}\n");
        write_text(project / "scenes/broken-vfx.json",
                   "{\"Entities\":[{\"TargetName\":\"Broken VFX\",\"ClassName\":\"env_vfx\","
                   "\"VfxPath\":\"assets/vfx/Broken.vfx\"}]}\n");
        expect(!SceneSerializer::ValidateProjectFile((project / "scenes/broken-vfx.json").string(),
                                                     project.string(), &validationError) && !validationError.empty(),
               "scene preflight rejects a malformed VfxPath asset");
        write_text(project / "assets/vfx/MissingTexture.vfx", R"({
  "schema_version": 1,
  "name": "Missing Texture",
  "duration": 1.0,
  "materials": [{"id": "glow", "kind": "texture", "texture": "assets/textures/missing.png"}],
  "emitters": [{"id": "e", "capacity": 4, "material": "glow", "modules": [
    {"id": "b", "type": "burst", "time": 0.0, "count": 1}
  ]}]
})");
        write_text(project / "scenes/missing-vfx-texture.json",
                   "{\"Entities\":[{\"TargetName\":\"Missing Texture VFX\",\"ClassName\":\"env_vfx\","
                   "\"VfxPath\":\"assets/vfx/MissingTexture.vfx\"}]}\n");
        expect(!SceneSerializer::ValidateProjectFile((project / "scenes/missing-vfx-texture.json").string(),
                                                     project.string(), &validationError) && !validationError.empty(),
               "scene preflight rejects a VfxPath asset with missing textures");
        const auto reloaded = std::find_if(reloadedScene.entities.begin(), reloadedScene.entities.end(),
            [](const CBaseEntity* entity) { return entity && entity->targetName == "VFX Target Renamed"; });
        expect(reloaded != reloadedScene.entities.end() && (*reloaded)->vfxPath == preview.CurrentPath(),
               "scene round-trip preserves the canonical attached VFX path");
        attachmentScene.DeleteEntity(attached->index);
        preview.SetScene(&attachmentScene, -1);
        expect(!preview.PreviewAttached(), "deleting an attached entity safely detaches the workspace preview");
    }

    {
        const std::string sceneVfxPath =
            VirtualFileSystem::Get().CanonicalProjectReference("assets/vfx/SceneMulti.vfx");
        Scene playbackScene;
        auto* playbackA = playbackScene.CreateEntity("env_vfx");
        playbackA->targetName = "Playback A";
        playbackA->origin = {8.0, 0.0, 0.0};
        playbackA->vfxPath = sceneVfxPath;
        auto* playbackB = playbackScene.CreateEntity("env_vfx");
        playbackB->targetName = "Playback B";
        playbackB->origin = {-6.0, 4.0, 0.0};
        playbackB->vfxPath = sceneVfxPath;

        SceneVfxPlayback playback;
        playback.SetRenderer(renderer);
        playback.SetScene(&playbackScene);
        playback.Advance(0.0f);
        expect(playback.ActiveInstanceCount() == 2,
               "scene playback creates one Flux instance per attached entity");

        PreviewSink playbackSink;
        const auto countNear = [&](const glm::dvec3& origin) {
            return static_cast<std::size_t>(std::count_if(playbackSink.sprites.begin(), playbackSink.sprites.end(),
                [&](const Billboard& sprite) { return glm::length(sprite.center - origin) < 0.01; }));
        };
        playback.GatherBillboards(playbackSink);
        expect(playbackSink.sprites.size() == 4 && countNear(playbackA->origin) == 2 &&
                   countNear(playbackB->origin) == 2,
               "scene playback gathers billboards for every attached entity at its origin");

        SceneBillboardSource* publicSource = &playback;
        playbackSink.sprites.clear();
        publicSource->GatherSceneBillboards(playbackSink);
        expect(playbackSink.sprites.size() == 4 && countNear(playbackA->origin) == 2 &&
                   countNear(playbackB->origin) == 2,
               "public SceneBillboardSource gathers multi-entity scene billboards");

        playbackA->origin = {12.0, -2.0, 3.0};
        playbackSink.sprites.clear();
        playback.GatherBillboards(playbackSink);
        expect(countNear(playbackA->origin) == 2 && countNear(playbackB->origin) == 2,
               "scene playback follows entity movement without resyncing");

        playback.SetWorkspacePreviewEntity(playbackA);
        playbackSink.sprites.clear();
        playback.GatherBillboards(playbackSink);
        expect(playbackSink.sprites.size() == 2 && countNear(playbackB->origin) == 2,
               "workspace preview exclusion prevents duplicate entity effects");
        playback.SetWorkspacePreviewEntity(nullptr);

        playbackScene.DeleteEntity(playbackB->index);
        playbackSink.sprites.clear();
        playback.GatherBillboards(playbackSink);
        expect(playbackSink.sprites.size() == 2 && countNear(playbackA->origin) == 2,
               "scene playback safely skips a deleted entity before resync");
        playback.Advance(0.0f);
        expect(playback.ActiveInstanceCount() == 1,
               "scene playback prunes deleted entities on sync");

        write_text(project / "assets/vfx/SceneMulti.vfx", R"({
  "schema_version": 1,
  "name": "Scene Multi Reloaded",
  "duration": 2.0,
  "looping": true,
  "seed": 11,
  "emitters": [{
    "id": "e",
    "name": "Scene Emitter",
    "enabled": true,
    "material": "procedural",
    "start_delay": 0.0,
    "duration": 2.0,
    "capacity": 16,
    "atlas_frame": 0,
    "modules": [
      {"id": "b", "type": "burst", "time": 0.0, "count": 3},
      {"id": "life", "type": "lifetime", "min": 1.0, "max": 1.5},
      {"id": "size", "type": "size_over_life", "start": 0.3, "end": 0.1, "aspect": 1.0},
      {"id": "color", "type": "color_over_life", "colors": [[0.3, 0.7, 1.0, 0.9]]}
    ]
  }]
})");
        std::string reloadError;
        expect(playback.ReloadAsset("assets/vfx/SceneMulti.vfx", &reloadError),
               "scene playback reloads a changed effect: " + reloadError);
        playback.Advance(0.0f);
        playbackSink.sprites.clear();
        playback.GatherBillboards(playbackSink);
        expect(playback.ActiveInstanceCount() == 1 && countNear(playbackA->origin) == 3,
               "scene playback applies reloaded effect counts to existing entities");

        playback.Reset();
        playbackSink.sprites.clear();
        playback.GatherBillboards(playbackSink);
        expect(playback.ActiveInstanceCount() == 0 && playbackSink.sprites.empty(),
               "scene playback reset releases instances and billboards");

        const std::string texturedPath =
            VirtualFileSystem::Get().CanonicalProjectReference("assets/vfx/TexturedPreview.vfx");
        Scene texturedScene;
        auto* texturedA = texturedScene.CreateEntity("env_vfx");
        texturedA->targetName = "Textured A";
        texturedA->origin = {4.0, 0.0, 1.0};
        texturedA->vfxPath = texturedPath;
        auto* texturedB = texturedScene.CreateEntity("env_vfx");
        texturedB->targetName = "Textured B";
        texturedB->origin = {-4.0, 2.0, 1.0};
        texturedB->vfxPath = texturedPath;
        SceneVfxPlayback texturedPlayback;
        texturedPlayback.SetRenderer(renderer);
        texturedPlayback.SetScene(&texturedScene);
        texturedPlayback.Advance(0.0f);
        PreviewSink texturedSink;
        texturedPlayback.GatherBillboards(texturedSink);
        expect(texturedPlayback.ActiveInstanceCount() == 2 && texturedSink.sprites.size() == 4 &&
                   std::all_of(texturedSink.sprites.begin(), texturedSink.sprites.end(),
                               [](const Billboard& sprite) { return sprite.material != 0; }),
               "scene playback binds textured materials for every attached entity");
        texturedPlayback.Reset();

        write_text(project / "assets/vfx/SceneTexturedMulti.vfx", R"({
  "schema_version": 1,
  "name": "Scene Textured Multi",
  "duration": 2.0,
  "looping": true,
  "seed": 17,
  "materials": [{
    "id": "glow",
    "name": "Glow",
    "kind": "texture",
    "texture": "assets/textures/glow.png",
    "role": "color",
    "emissive_intensity": 2.25
  }],
  "emitters": [{
    "id": "e",
    "name": "Stress Emitter",
    "enabled": true,
    "material": "glow",
    "start_delay": 0.0,
    "duration": 2.0,
    "capacity": 4,
    "atlas_frame": 0,
    "modules": [
      {"id": "b", "type": "burst", "time": 0.0, "count": 1},
      {"id": "life", "type": "lifetime", "min": 1.0, "max": 1.0},
      {"id": "size", "type": "size_over_life", "start": 0.5, "end": 0.5, "aspect": 1.0},
      {"id": "color", "type": "color_over_life", "colors": [[1.0, 0.8, 0.4, 0.9]]}
    ]
  }]
})");
        const std::string stressPath =
            VirtualFileSystem::Get().CanonicalProjectReference("assets/vfx/SceneTexturedMulti.vfx");
        Scene stressScene;
        for (int i = 0; i < 70; ++i) {
            auto* entity = stressScene.CreateEntity("env_vfx");
            entity->targetName = "Stress VFX " + std::to_string(i);
            entity->origin = {static_cast<double>(i) * 0.25, 0.0, 0.0};
            entity->vfxPath = stressPath;
        }
        SceneVfxPlayback stressPlayback;
        stressPlayback.SetRenderer(renderer);
        stressPlayback.SetScene(&stressScene);
        stressPlayback.Advance(0.0f);
        PreviewSink stressSink;
        stressPlayback.GatherSceneBillboards(stressSink);
        const BillboardMaterialId sharedMaterial = stressSink.sprites.empty() ? 0 : stressSink.sprites.front().material;
        expect(stressPlayback.ActiveInstanceCount() == 70 && stressPlayback.LastError().empty(),
               "scene playback supports more textured entities than billboard material slots");
        expect(stressSink.sprites.size() == 70 && sharedMaterial != 0 &&
                   std::all_of(stressSink.sprites.begin(), stressSink.sprites.end(),
                               [&](const Billboard& sprite) { return sprite.material == sharedMaterial; }),
               "scene playback shares one textured billboard material binding across equivalent entities");
        stressPlayback.Reset();

        BillboardMaterialDesc residualDesc;
        residualDesc.texture.path =
            VirtualFileSystem::Get().CanonicalProjectReference("assets/textures/glow.png");
        residualDesc.texture.role = MaterialTextureRole::Color;
        residualDesc.emissiveIntensity = 2.25f;
        const auto residual = renderer->RegisterBillboardMaterial(residualDesc);
        expect(static_cast<bool>(residual), "re-register stress texture material after playback reset");
        expect(renderer->ReleaseBillboardMaterial(residual.id), "release stress texture material handle");
        expect(!renderer->ReleaseBillboardMaterial(residual.id),
               "scene playback reset releases every shared billboard material reference");

        BillboardMaterialDesc sharedA;
        sharedA.texture.path = residualDesc.texture.path;
        sharedA.emissiveIntensity = 3.0f;
        const auto sharedFirst = renderer->RegisterBillboardMaterial(sharedA);
        const auto sharedSecond = renderer->RegisterBillboardMaterial(sharedA);
        expect(sharedFirst && sharedSecond && sharedFirst.id == sharedSecond.id,
               "equivalent billboard material descriptions share an active handle");
        BillboardMaterialDesc sharedUpdate = sharedA;
        sharedUpdate.emissiveIntensity = 3.25f;
        const auto split = renderer->UpdateBillboardMaterial(sharedFirst.id, sharedUpdate);
        expect(split && split.id != sharedFirst.id,
               "updating one shared billboard material reference splits its handle");
        expect(renderer->ReleaseBillboardMaterial(split.id), "release split billboard material handle");
        expect(renderer->ReleaseBillboardMaterial(sharedSecond.id), "release remaining shared billboard handle");
        expect(!renderer->ReleaseBillboardMaterial(sharedSecond.id) && !renderer->ReleaseBillboardMaterial(split.id),
               "split shared billboard handles release independently");

        BillboardMaterialDesc existingTarget;
        existingTarget.texture.path = residualDesc.texture.path;
        existingTarget.emissiveIntensity = 4.5f;
        const auto targetMaterial = renderer->RegisterBillboardMaterial(existingTarget);
        BillboardMaterialDesc sharedOriginal;
        sharedOriginal.texture.path = residualDesc.texture.path;
        sharedOriginal.emissiveIntensity = 4.0f;
        const auto sharedOriginalA = renderer->RegisterBillboardMaterial(sharedOriginal);
        const auto sharedOriginalB = renderer->RegisterBillboardMaterial(sharedOriginal);
        expect(targetMaterial && sharedOriginalA && sharedOriginalB &&
                   sharedOriginalA.id == sharedOriginalB.id,
               "prepare shared material update to an existing description");
        const auto moved = renderer->UpdateBillboardMaterial(sharedOriginalA.id, existingTarget);
        expect(moved && moved.id == targetMaterial.id,
               "updating a shared material to an existing description reuses its handle");
        expect(renderer->ReleaseBillboardMaterial(targetMaterial.id), "release original target material reference");
        expect(renderer->ReleaseBillboardMaterial(targetMaterial.id), "release moved shared material reference");
        expect(renderer->ReleaseBillboardMaterial(sharedOriginalB.id), "release remaining original shared reference");
        expect(!renderer->ReleaseBillboardMaterial(targetMaterial.id) &&
                   !renderer->ReleaseBillboardMaterial(sharedOriginalB.id),
               "reused shared material handles release independently");

        write_text(project / "assets/vfx/SceneRetry.vfx", R"({
  "schema_version": 1,
  "name": "Scene Retry",
  "duration": 2.0,
  "looping": true,
  "seed": 23,
  "materials": [{
    "id": "glow",
    "name": "Glow",
    "kind": "texture",
    "texture": "assets/textures/glow.png",
    "role": "color",
    "emissive_intensity": 99.0
  }],
  "emitters": [{
    "id": "e",
    "name": "Retry Emitter",
    "enabled": true,
    "material": "glow",
    "start_delay": 0.0,
    "duration": 2.0,
    "capacity": 4,
    "atlas_frame": 0,
    "modules": [
      {"id": "b", "type": "burst", "time": 0.0, "count": 1},
      {"id": "life", "type": "lifetime", "min": 1.0, "max": 1.0},
      {"id": "size", "type": "size_over_life", "start": 0.5, "end": 0.5, "aspect": 1.0},
      {"id": "color", "type": "color_over_life", "colors": [[1.0, 0.8, 0.4, 0.9]]}
    ]
  }]
})");
        std::vector<BillboardMaterialId> fillHandles;
        for (int i = 0; i < 128; ++i) {
            BillboardMaterialDesc fillDesc;
            fillDesc.texture.path = residualDesc.texture.path;
            fillDesc.texture.role = MaterialTextureRole::Color;
            fillDesc.emissiveIntensity = 10.0f + static_cast<float>(i) * 0.01f;
            const auto fill = renderer->RegisterBillboardMaterial(fillDesc);
            if (!fill) break;
            fillHandles.push_back(fill.id);
        }
        expect(!fillHandles.empty(), "fill remaining billboard material slots for retry coverage");

        Scene retryScene;
        auto* retryEntity = retryScene.CreateEntity("env_vfx");
        retryEntity->targetName = "Retry VFX";
        retryEntity->vfxPath =
            VirtualFileSystem::Get().CanonicalProjectReference("assets/vfx/SceneRetry.vfx");
        SceneVfxPlayback retryPlayback;
        retryPlayback.SetRenderer(renderer);
        retryPlayback.SetScene(&retryScene);
        retryPlayback.Advance(0.0f);
        expect(retryPlayback.ActiveInstanceCount() == 0 && !retryPlayback.LastError().empty(),
               "material-slot exhaustion leaves a scene entity invalid with an error");

        expect(renderer->ReleaseBillboardMaterial(fillHandles.back()), "free one billboard material slot");
        fillHandles.pop_back();
        retryPlayback.Advance(0.0f);
        PreviewSink retrySink;
        retryPlayback.GatherSceneBillboards(retrySink);
        expect(retryPlayback.ActiveInstanceCount() == 1 && retrySink.sprites.size() == 1 &&
                   retrySink.sprites.front().material != 0,
               "scene playback retries failed instances when a material slot becomes available");
        retryPlayback.Reset();

        bool fillReleased = true;
        for (const auto handle : fillHandles) fillReleased &= renderer->ReleaseBillboardMaterial(handle);
        expect(fillReleased, "release filled billboard material slots after retry coverage");
    }

    {
        const std::string previewPath =
            VirtualFileSystem::Get().CanonicalProjectReference("assets/vfx/Preview.vfx");
        auto* uiVfxA = engine.scene.CreateEntity("env_vfx");
        uiVfxA->targetName = "Editor VFX A";
        uiVfxA->origin = {6.0, 0.0, 0.0};
        uiVfxA->vfxPath = previewPath;
        auto* uiVfxB = engine.scene.CreateEntity("env_vfx");
        uiVfxB->targetName = "Editor VFX B";
        uiVfxB->origin = {-6.0, 2.0, 0.0};
        uiVfxB->vfxPath = previewPath;

        editor->OpenFluxWorkspaceAsset("assets/vfx/Preview.vfx");
        engine.ProcessEvents();
        engine.Update();
        engine.Render();
        auto uiStats = renderer->GetBillboardStats();
        expect(uiStats.accepted == 8,
               "workspace attached preview deduplicates its entity from multi-entity scene playback");

        engine.currentState = EngineState::Playing;
        engine.Update();
        engine.Render();
        uiStats = renderer->GetBillboardStats();
        expect(uiStats.accepted == 8, "Playing state gathers every attached scene entity without workspace preview");
        engine.currentState = EngineState::Paused;
        engine.Update();
        engine.Render();
        uiStats = renderer->GetBillboardStats();
        expect(uiStats.accepted == 8, "Paused state renders every attached scene entity");
        engine.currentState = EngineState::Editor;
        engine.Update();
        engine.Render();

        engine.scene.DeleteEntity(uiVfxB->index);
        engine.scene.DeleteEntity(uiVfxA->index);
        engine.Update();
        engine.Render();
    }

    {
        const std::string previewPath =
            VirtualFileSystem::Get().CanonicalProjectReference("assets/vfx/Preview.vfx");
        auto* uiVfx = engine.scene.CreateEntity("env_vfx");
        uiVfx->targetName = "Editor Preview Yield";
        uiVfx->origin = {4.0, 0.0, 0.0};
        uiVfx->vfxPath = previewPath;

        expect(editor->SetFluxWorkspacePreviewEnabled(true), "editor enables workspace preview before yield test");
        editor->OpenFluxWorkspaceAsset("assets/vfx/Preview.vfx");
        engine.Update();
        engine.Render();
        auto yieldStats = renderer->GetBillboardStats();
        expect(yieldStats.accepted == 4,
               "attached workspace preview owns the single attached entity in Editor");

        expect(editor->SetFluxWorkspacePreviewEnabled(false), "editor disables workspace preview while attached");
        engine.Update();
        engine.Render();
        yieldStats = renderer->GetBillboardStats();
        expect(yieldStats.accepted == 4,
               "disabled workspace preview yields its attached entity to scene playback");

        expect(editor->SetFluxWorkspacePreviewEnabled(true), "editor re-enables workspace preview while attached");
        engine.Update();
        engine.Render();
        yieldStats = renderer->GetBillboardStats();
        expect(yieldStats.accepted == 4,
               "re-enabled workspace preview resumes ownership of its attached entity");

        engine.scene.DeleteEntity(uiVfx->index);
        engine.Update();
        engine.Render();
    }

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

    test_inspector_interaction();
    test_editor_lifecycle();

    if (failures != 0) {
        std::cerr << failures << " editor UI validation check(s) failed.\n";
        return 1;
    }
    std::cout << "All editor UI validation tests passed.\n";
    return 0;
}

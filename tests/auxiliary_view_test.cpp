#include "core/Engine.hpp"
#include "servers/interface/EditorUI.hpp"
#include "servers/rendering/RenderingServer.hpp"

#include <imgui.h>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Crescendo;
namespace fs = std::filesystem;

namespace {
    void expect(bool ok, const char* message) {
        if (!ok) throw std::runtime_error(message);
    }

    struct Fixture {
        fs::path root = fs::temp_directory_path() / ("crescendo-auxiliary-view-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
        Fixture() {
            fs::create_directories(root);
            std::ofstream(root / "project.crescendo") << "[Project]\nname = 'Auxiliary View Test'\n";
            std::ofstream(root / "scene.json") << R"({"SceneName":"Auxiliary View Test","Entities":[]})";
        }
        ~Fixture() { std::error_code ec; fs::remove_all(root, ec); }
    };

    class ViewProbe final : public ProjectSession {
    public:
        static inline uint32_t width = 320, height = 72;
        static inline bool refresh = false, exclude = false;
        static inline AuxiliaryViewImage image;
        static inline glm::vec3 forward{0, 1, 0};

        ProjectSessionPolicy PolicyFor(const Scene&) const override { return {true, false, true}; }
        bool Initialize(const ProjectSessionContext& context, glm::vec3) override {
            scene = &context.scene;
            renderer = &context.renderer;
            std::vector<Vertex> vertices(3);
            vertices[0].pos = {-1, 0, 0};
            vertices[1].pos = {1, 0, 0};
            vertices[2].pos = {0, 0, 2};
            for (auto& vertex : vertices) {
                vertex.normal = {0, -1, 0};
                vertex.color = glm::vec3(1);
            }
            mesh = renderer->setProceduralMesh(-1, vertices, {0, 1, 2});
            expect(mesh >= 0, "test scene mesh uploaded");
            for (const auto origin : {glm::dvec3(0, 10, 0), glm::dvec3(3, 12, 0), glm::dvec3(30, 10, 0),
                                      glm::dvec3(0, -10, 0)}) {
                auto* entity = scene->CreateEntity("prop_static");
                entity->origin = origin;
                entity->modelIndex = mesh;
                entity->doubleSided = true;
                entities.push_back(entity);
            }
            excluded = entities.front();
            return true;
        }
        void Update(const ProjectSessionContext&, float, float) override {}
        AuxiliaryViewRequest RequestAuxiliaryView() override {
            AuxiliaryViewRequest request;
            request.position = {0, 0, 1};
            request.forward = forward;
            request.width = width;
            request.height = height;
            request.refresh = refresh;
            if (exclude) {
                request.excluded = &excluded;
                request.excludedCount = 1;
            }
            return request;
        }
        void DrawViewportOverlay(glm::vec2 origin, glm::vec2, ImDrawList& draw) override {
            image = renderer->GetAuxiliaryViewImage();
            if (image) {
                draw.AddImage(ImTextureID(image.texture), {origin.x + 8, origin.y + 8},
                    {origin.x + 8 + image.width, origin.y + 8 + image.height});
            }
        }
        void Shutdown() override {
            for (auto it = entities.rbegin(); it != entities.rend(); ++it) scene->DeleteEntity((*it)->index);
            entities.clear();
            renderer->setProceduralMesh(mesh, {}, {});
        }
    private:
        IRenderer* renderer = nullptr;
        Scene* scene = nullptr;
        std::vector<CBaseEntity*> entities;
        const CBaseEntity* excluded = nullptr;
        int mesh = -1;
    };
}

int main() try {
#ifndef _WIN32
    if (!std::getenv("DISPLAY") && !std::getenv("WAYLAND_DISPLAY")) return 77;
#endif
    Fixture fixture;
    SDL_setenv("XDG_CONFIG_HOME", (fixture.root / "config").string().c_str(), 1);
    SDL_setenv("XDG_CACHE_HOME", (fixture.root / "cache").string().c_str(), 1);
    Engine engine(+[](const Scene&) -> std::unique_ptr<ProjectSession> { return std::make_unique<ViewProbe>(); });
    expect(engine.Initialize("Auxiliary View Test", 800, 500, "",
        std::make_unique<RenderingServer>(std::make_unique<EditorUI>())), "engine initialization");
    auto& renderer = static_cast<RenderingServer&>(*engine.renderer);
    const auto open = [&] {
        expect(engine.OpenProject((fixture.root / "scene.json").string(), fixture.root.string()), "open fixture project");
        engine.currentState = EngineState::Playing;
        engine.Update();
    };
    const auto frame = [&] {
        engine.ProcessEvents();
        engine.Render();
        return renderer.GetAuxiliaryViewStats();
    };
    open();
    auto* main = renderer.GetMainCamera();
    const auto mainPosition = main->Position;
    const auto mainForward = main->Front;
    const auto first = frame();
    expect(ViewProbe::image && ViewProbe::image.width == 320 && ViewProbe::image.height == 72 && first.drawCount == 3,
           "initial HUD image draws only the meshes in the auxiliary frustum");
    expect(frame().updates == first.updates, "non-refresh frame keeps the last image");
    expect(main->Position == mainPosition && main->Front == mainForward, "auxiliary view does not mutate main camera");

    ViewProbe::refresh = true;
    ViewProbe::exclude = true;
    expect(frame().drawCount == 2, "exclude one entity only from the auxiliary draw");
    ViewProbe::forward = {0, -1, 0};
    expect(frame().drawCount == 2, "rotated auxiliary view culls different scene geometry");
    ViewProbe::forward = {0, 1, 0};
    ViewProbe::refresh = false;
    for (uint32_t size : {512u, 768u, 1024u, 512u}) {
        ViewProbe::width = size;
        ViewProbe::height = size / 4;
        frame();
        expect(ViewProbe::image && ViewProbe::image.width == size && ViewProbe::image.height == size / 4,
               "new extent is rendered before HUD sampling, even between scheduled refreshes");
    }
    auto* window = engine.displayServer.get_window();
    SDL_SetWindowSize(window, 906, 560);
    for (int i = 0; i < 3; ++i) frame();
    expect(ViewProbe::image && ViewProbe::image.width == 512, "window resize preserves independent auxiliary extent");
    expect(SDL_SetWindowFullscreen(window, SDL_WINDOW_FULLSCREEN_DESKTOP) == 0, "enter borderless fullscreen");
    for (int i = 0; i < 3; ++i) frame();
    expect(bool(ViewProbe::image), "fullscreen keeps the auxiliary output");
    expect(SDL_SetWindowFullscreen(window, 0) == 0, "leave fullscreen");
    for (int i = 0; i < 3; ++i) frame();
    expect(bool(ViewProbe::image), "return to windowed mode keeps the auxiliary output");
    renderer.SetMSAASamples(VK_SAMPLE_COUNT_1_BIT);
    frame();
    expect(bool(ViewProbe::image), "auxiliary image remains available at 1x main MSAA");
    renderer.SetMSAASamples(VK_SAMPLE_COUNT_4_BIT);
    frame();
    expect(bool(ViewProbe::image), "auxiliary image remains available at 4x main MSAA");

    RetroRenderingSettings retro;
    retro.enabled = true;
    retro.renderHeight = 240;
    retro.nearestUpscaling = true;
    retro.orderedDither = true;
    retro.quantize5Bit = true;
    renderer.SetRetroRendering(retro);
    frame();
    expect(ViewProbe::image && ViewProbe::image.width == 512, "PSX profile keeps the auxiliary image valid");
    expect(renderer.GetRetroRenderHeight() > 0, "active PSX profile reports the main-view internal height");
    retro.nearestUpscaling = false;
    renderer.SetRetroRendering(retro);
    frame();
    expect(bool(ViewProbe::image), "changing PSX nearest filtering replaces the HUD sampling target safely");
    retro.enabled = false;
    renderer.SetRetroRendering(retro);
    frame();
    expect(bool(ViewProbe::image), "disabling PSX returns to linear auxiliary sampling");
    expect(renderer.GetRetroRenderHeight() == 0, "disabled PSX profile reports no retro height");

    ViewProbe::width = 0;
    frame();
    expect(!ViewProbe::image, "disabled view is absent from HUD");
    ViewProbe::width = 512;
    frame();
    expect(bool(ViewProbe::image), "re-enable publishes an image");
    engine.currentState = EngineState::Editor;
    engine.Update();
    frame();
    expect(!renderer.GetAuxiliaryViewImage(), "Stop hides the auxiliary image");
    engine.currentState = EngineState::Playing;
    engine.Update();
    frame();
    expect(bool(ViewProbe::image), "Play restarts the auxiliary image");
    engine.CloseProject();
    expect(!renderer.GetAuxiliaryViewImage(), "project close releases the auxiliary image");
    open();
    frame();
    expect(bool(ViewProbe::image), "new project session can render after teardown");
    engine.Shutdown();
    std::cout << "Auxiliary view Vulkan lifecycle regression passed.\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "Auxiliary view regression: " << e.what() << '\n';
    return 1;
}

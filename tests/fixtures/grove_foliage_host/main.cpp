#include <crescendo/Camera.hpp>
#include <crescendo/ProjectSession.hpp>
#include <crescendo/Scene.hpp>
#include <crescendo/SpectraHost.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace {
struct View {
    std::string_view name;
    glm::dvec3 eye;
    glm::dvec3 target;
    float fov;
};

constexpr std::array<View, 4> views{{
    {"front", {0.0, -10.6, 5.15}, {0.0, 0.85, 2.05}, 38.0f},
    {"back",  {-0.9, 11.6, 4.9}, {0.0, 0.35, 2.05}, 40.0f},
    {"mid",   {1.8, -23.5, 8.6}, {0.0, 0.65, 2.15}, 37.0f},
    {"far",   {3.5, -59.0, 14.2}, {0.0, 0.65, 2.15}, 37.0f},
}};

struct Options {
    const View* view = &views.front();
    unsigned frames = 0;
};

Options options;

using AlphaMode = Crescendo::CBaseEntity::AlphaMode;

void DescribeDraws(const Crescendo::Scene& scene) {
    // A repeat of a scene record should restore the same renderer handle, not upload another mesh.
    std::array<int, 4> handles{-1, -1, -1, -1};
    std::array<int, 4> draws{};
    for (const auto* entity : scene.entities) {
        if (entity->modelPath.empty()) continue;
        if (entity->modelMesh < 0 || entity->modelMesh > 1 || entity->modelPrimitive < 0 ||
            entity->modelPrimitive > 1 || entity->modelIndex < 0 || !entity->visible) {
            throw std::runtime_error("missing or unexpected glTF drawable: " + entity->targetName);
        }
        const int slot = entity->modelMesh * 2 + entity->modelPrimitive;
        const bool masked = slot == 1;
        if ((masked && (entity->alphaMode != AlphaMode::Mask || !entity->doubleSided ||
                       entity->alphaCutoff != 0.55f || entity->textureID <= 0)) ||
            (!masked && entity->alphaMode != AlphaMode::Opaque)) {
            throw std::runtime_error("unexpected imported glTF material: " + entity->targetName);
        }
        if (++draws[slot] == 1) handles[slot] = entity->modelIndex;
        else if (handles[slot] != entity->modelIndex) {
            throw std::runtime_error("tree placements did not share the glTF mesh handle");
        }
    }
    std::sort(handles.begin(), handles.end());
    if (draws != std::array<int, 4>{3, 3, 1, 1} ||
        std::adjacent_find(handles.begin(), handles.end()) != handles.end() || !scene.foliageBatches.empty()) {
        throw std::runtime_error("expected three shared glTF trees and the opaque ground and witness");
    }
    std::cout << "[GroveFoliageHost] trees=" << draws[0] << " unique_primitives=" << handles.size()
              << " masked_drawables=" << draws[1] << " opaque_drawables=" << draws[0] + draws[2] + draws[3]
              << " legacy_batches=0\n";
}

class Session final : public Crescendo::ProjectSession {
public:
    explicit Session(Options settings) : settings_(settings) {}

    Crescendo::ProjectSessionPolicy PolicyFor(const Crescendo::Scene&) const override {
        Crescendo::ProjectSessionPolicy policy;
        policy.ownsSimulation = true; // Nothing in the validation scene moves.
        return policy;
    }

    bool Initialize(const Crescendo::ProjectSessionContext& context, glm::vec3) override {
        auto& env = context.scene.environment;
        env.skyType = Crescendo::SkyType::SolidColor;
        env.skyColor = {0.38f, 0.49f, 0.60f};
        env.groundColor = {0.31f, 0.30f, 0.28f};
        if (auto* sky = context.scene.activeSky) {
            sky->albedoColor = env.skyColor;
            sky->attenuationColor = env.groundColor;
        }
        env.sunDirection = glm::normalize(glm::vec3(0.56f, 0.34f, -0.76f));
        env.sunColor = {1.0f, 0.97f, 0.89f};
        env.sunIntensity = 2.0f;
        env.ambientIntensity = 2.4f;
        env.bloomIntensity = 0.0f;

        const auto& preset = *settings_.view;
        context.camera.Position = preset.eye;
        context.camera.LookAt(preset.target);
        context.camera.fov = preset.fov;
        context.camera.farClip = 300.0f;
        frames_ = 0;
        return true;
    }

    void Update(const Crescendo::ProjectSessionContext&, float, float) override {}

    bool DrawInterface(const Crescendo::Scene&, const std::string&, glm::vec2, glm::vec2 size, bool) override {
        ++frames_;
        if (frames_ == 4) {
            std::cout << "[GroveFoliageHost] ready view=" << settings_.view->name
                      << " extent=" << size.x << 'x' << size.y << std::endl;
        }
        if (settings_.frames == 0 || frames_ != settings_.frames) return false;
        std::cout << "[GroveFoliageHost] reached frame limit=" << frames_ << std::endl;
        return true; // Public runtime-only exit path; RunSpectra owns SDL/Vulkan teardown.
    }

    void Shutdown() override {
        std::cout << "[GroveFoliageHost] session shutdown view=" << settings_.view->name << std::endl;
    }

private:
    Options settings_;
    std::uint64_t frames_ = 0;
};

std::unique_ptr<Crescendo::ProjectSession> CreateSession(const Crescendo::Scene& scene) {
    DescribeDraws(scene);
    return std::make_unique<Session>(options);
}
} // namespace

int main(int argc, char* argv[]) try {
    std::filesystem::path project;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const auto value = [&] {
            if (++i == argc) throw std::runtime_error("missing value for " + std::string(arg));
            return std::string_view(argv[i]);
        };
        if (arg == "-project") {
            project = value();
        } else if (arg == "--view") {
            const auto name = value();
            const auto preset = std::find_if(views.begin(), views.end(), [name](const View& view) {
                return name == view.name;
            });
            if (preset == views.end()) throw std::runtime_error("unknown view: " + std::string(name));
            options.view = &*preset;
        } else if (arg == "--frames") {
            const auto text = value();
            const auto result = std::from_chars(text.data(), text.data() + text.size(), options.frames);
            if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || options.frames == 0) {
                throw std::runtime_error("--frames expects a positive integer");
            }
        } else if (arg == "--help") {
            std::cout << "Usage: " << argv[0] << " -project <generated project directory>"
                      << " [--view front|back|mid|far] [--frames N]\n";
            return 0;
        } else {
            throw std::runtime_error("unknown option: " + std::string(arg));
        }
    }
    if (project.empty()) throw std::runtime_error("-project is required (see --help)");
    project = std::filesystem::absolute(project).lexically_normal();
    auto root = project.string();
    auto scene = (project / "scene.json").string();
    char projectFlag[] = "-project";
    char gameFlag[] = "-game";
    char* hostArgs[] = {argv[0], projectFlag, root.data(), gameFlag, scene.data(), nullptr};
    Crescendo::SpectraHostOptions host;
    host.windowTitle = "Grove Foliage Validation";
    host.windowWidth = 1280;
    host.windowHeight = 720;
    return RunSpectra(5, hostArgs, &CreateSession, host);
} catch (const std::exception& error) {
    std::cerr << "[GroveFoliageHost] " << error.what() << '\n';
    return 1;
}

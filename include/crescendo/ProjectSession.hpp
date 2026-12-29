#pragma once

#include <crescendo/AuxiliaryView.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <memory>
#include <string>

struct ImDrawList;

namespace Crescendo {
    class AudioServer;
    class BillboardSink;
    class Camera;
    class CBaseEntity;
    class IRenderer;
    class PhysicsServer;
    class Scene;
    class SceneBillboardSource;
    namespace Flux { class Runtime; }

    struct ProjectSessionContext {
        Scene& scene;
        Camera& camera;
        PhysicsServer& physics;
        IRenderer& renderer;
        AudioServer& audio;
        Flux::Runtime& flux;
    };

    struct ProjectSessionPolicy {
        // The project is responsible for scene restoration and the physics, audio,
        // and networking work it needs. Otherwise Engine provides those services.
        bool ownsSimulation = false;
        bool captureMouse = false;
        bool fullscreen = false;
    };

    class ProjectSession {
    public:
        virtual ~ProjectSession() = default;

        // Called at Play entry, before Engine applies its default scene setup.
        virtual ProjectSessionPolicy PolicyFor(const Scene& scene) const = 0;
        // Engine calls Shutdown on a successful session before replacing its scene
        // or tearing down services. A failed Initialize must leave no live session.
        virtual bool Initialize(const ProjectSessionContext& context, glm::vec3 spawn) = 0;
        virtual void HandleInput(const ProjectSessionContext& context) {}
        virtual void Update(const ProjectSessionContext& context, float fixedDelta, float frameDelta) = 0;
        virtual void Shutdown() = 0;

        // Native render gathering while playing or paused; do not retain the sink.
        virtual void GatherBillboards(BillboardSink&) const {}

        // Called by the native renderer before HUD preparation while playing.
        // Return a zero extent to suppress the auxiliary view for this frame.
        virtual AuxiliaryViewRequest RequestAuxiliaryView() { return {}; }

        // Native UI passes run inside an active ImGui frame, including while paused.
        virtual void DrawViewportOverlay(glm::vec2 position, glm::vec2 size, ImDrawList& drawList) {}
        // Return true to leave Play (or exit the application in runtime-only mode).
        // A fullscreen project handles its own exit controls.
        virtual bool DrawInterface(const Scene& scene, const std::string& projectRoot,
                                   glm::vec2 position, glm::vec2 size, bool runtimeOnly) { return false; }
        // Editor extensions are available before Play. A created entity can be selected.
        virtual CBaseEntity* DrawAddEntityMenu(Scene& scene, IRenderer& renderer) { return nullptr; }
    };

    // The application may register a session after an explicitly selected scene loads.
    using ProjectSessionFactory = std::unique_ptr<ProjectSession> (*)(const Scene&);

    struct ProjectRequest {
        enum class Action { None, Open, Close };
        Action action = Action::None;
        std::string scenePath;
        std::string projectRoot;
    };

    // Borrowed for one render call. Project changes are applied before the next update.
    struct ProjectFrame {
        ProjectSession* project;
        const ProjectSessionPolicy* policy;
        ProjectRequest& request;
        // Engine-owned scene effect source; renderers gather it before project
        // and editor-presentation billboards. Optional for direct IRenderer users.
        SceneBillboardSource* sceneVfx = nullptr;
    };
}

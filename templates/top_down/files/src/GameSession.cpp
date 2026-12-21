#include "GameSession.hpp"
#include "SceneSupport.hpp"

#include <crescendo/Input.hpp>
#include <imgui.h>

namespace GameTemplate {

Crescendo::ProjectSessionPolicy GameSession::PolicyFor(const Crescendo::Scene& scene) const {
    (void)scene;
    return {false, false, false};
}

bool GameSession::Initialize(const Crescendo::ProjectSessionContext& context, glm::vec3 spawn) {
    camera_ = &context.camera;
    savedCamera_ = context.camera;
    renderer_ = &context.renderer;
    cubeMesh_ = CreateCubeMesh(context.renderer);
    if (cubeMesh_ < 0) {
        Shutdown();
        return false;
    }
    if (!controller_.Initialize(context.scene, context.physics, context.renderer,
                                context.camera, spawn, cubeMesh_)) {
        Shutdown();
        return false;
    }
    return true;
}

void GameSession::Update(const Crescendo::ProjectSessionContext& context, float fixedDelta, float frameDelta) {
    (void)fixedDelta;
    controller_.Update(context.physics, context.camera, frameDelta);
}

void GameSession::Shutdown() {
    controller_.Shutdown();
    ReleaseMesh(renderer_, cubeMesh_);
    cubeMesh_ = -1;
    if (camera_) {
        *camera_ = savedCamera_;
        camera_ = nullptr;
    }
    renderer_ = nullptr;
    Crescendo::Input::UnlockMouse();
}

void GameSession::DrawViewportOverlay(glm::vec2 position, glm::vec2 size, ImDrawList& drawList) {
    if (size.x <= 0.0f || size.y <= 0.0f) return;
    const ImU32 color = IM_COL32(230, 240, 245, 220);
    drawList.AddText(ImVec2(position.x + 16.0f, position.y + 16.0f), color,
                     "WASD move | Elevated follow camera | Pause/Stop from toolbar");
}

} // namespace GameTemplate

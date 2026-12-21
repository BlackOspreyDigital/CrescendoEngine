#pragma once

#include <crescendo/IRenderer.hpp>
#include <crescendo/ProjectSession.hpp>
#include "PlayerController.hpp"

namespace GameTemplate {

class GameSession final : public Crescendo::ProjectSession {
public:
    Crescendo::ProjectSessionPolicy PolicyFor(const Crescendo::Scene& scene) const override;
    bool Initialize(const Crescendo::ProjectSessionContext& context, glm::vec3 spawn) override;
    void Update(const Crescendo::ProjectSessionContext& context, float fixedDelta, float frameDelta) override;
    void Shutdown() override;
    void DrawViewportOverlay(glm::vec2 position, glm::vec2 size, ImDrawList& drawList) override;

private:
    PlayerController controller_;
    Crescendo::Camera* camera_ = nullptr;
    Crescendo::Camera savedCamera_;
    Crescendo::IRenderer* renderer_ = nullptr;
    int cubeMesh_ = -1;
};

} // namespace GameTemplate

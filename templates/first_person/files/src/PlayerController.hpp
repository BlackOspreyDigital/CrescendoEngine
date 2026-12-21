#pragma once

#include <crescendo/Camera.hpp>
namespace Crescendo { class IRenderer; }
#include <crescendo/PhysicsServer.hpp>
#include <crescendo/Scene.hpp>
#include <glm/glm.hpp>

namespace GameTemplate {

class PlayerController {
public:
    struct Settings {
        float moveSpeed = 6.0f;
        float mouseSensitivity = 0.12f;
        float jumpSpeed = 5.8f;
    };

    Settings settings;

    bool Initialize(Crescendo::Scene& scene,
                    Crescendo::PhysicsServer& physics,
                    Crescendo::IRenderer& renderer,
                    Crescendo::Camera& camera,
                    glm::vec3 spawn,
                    int cubeMesh);
    void Update(Crescendo::PhysicsServer& physics, Crescendo::Camera& camera, float delta);
    void Shutdown();

private:
    Crescendo::CBaseEntity* player_ = nullptr;
    JPH::BodyID body_;
    float yaw_ = 0.0f;
    float pitch_ = 0.0f;
};

} // namespace GameTemplate

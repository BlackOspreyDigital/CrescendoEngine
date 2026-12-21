#pragma once

#include <crescendo/Camera.hpp>
#include <crescendo/PhysicsServer.hpp>
#include <crescendo/Scene.hpp>
#include <glm/glm.hpp>

namespace Crescendo { class IRenderer; }

namespace GameTemplate {

class PlayerController {
public:
    struct Settings {
        float moveSpeed = 5.6f;
        float mouseSensitivity = 0.14f;
        float jumpSpeed = 5.8f;
        float cameraDistance = 7.0f;
        float targetHeight = 0.9f;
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
    void UpdateCamera(const glm::vec3& target, Crescendo::Camera& camera) const;

    Crescendo::CBaseEntity* player_ = nullptr;
    JPH::BodyID body_;
    float orbitYaw_ = 0.0f;
    float orbitPitch_ = -18.0f;
};

} // namespace GameTemplate

#include "PlayerController.hpp"
#include "SceneSupport.hpp"

#include <crescendo/Input.hpp>
#include <algorithm>
#include <cmath>

namespace GameTemplate {

bool PlayerController::Initialize(Crescendo::Scene& scene,
                                  Crescendo::PhysicsServer& physics,
                                  Crescendo::IRenderer& renderer,
                                  Crescendo::Camera& camera,
                                  glm::vec3 spawn,
                                  int cubeMesh) {
    if (!physics.physicsSystem || !physics.bodyInterface) return false;

    AddArena(scene, renderer, physics, cubeMesh, 20.0f);
    AddBox(scene, renderer, &physics, cubeMesh, "Obstacle_A", {7.0f, 4.0f, 1.5f},
           {3.0f, 3.0f, 3.0f}, {0.58f, 0.34f, 0.24f}, false);
    AddBox(scene, renderer, &physics, cubeMesh, "Obstacle_B", {-7.0f, 4.0f, 1.5f},
           {3.0f, 3.0f, 3.0f}, {0.26f, 0.48f, 0.62f}, false);
    AddBox(scene, renderer, &physics, cubeMesh, "Obstacle_C", {0.0f, -7.0f, 1.0f},
           {5.0f, 2.0f, 2.0f}, {0.38f, 0.54f, 0.30f}, false);
    AddBox(scene, renderer, &physics, cubeMesh, "Obstacle_D", {4.0f, -3.0f, 0.75f},
           {2.0f, 2.0f, 1.5f}, {0.62f, 0.52f, 0.26f}, false);

    const glm::vec3 center(spawn.x, spawn.y, std::max(0.2f, spawn.z - 0.1f));
    player_ = AddBox(scene, renderer, &physics, cubeMesh, "Player", center,
                     {0.9f, 0.9f, 1.8f}, {0.20f, 0.75f, 0.85f}, true);
    body_ = FindBody(physics, player_->index);
    if (body_.IsInvalid()) return false;

    UpdateCamera(center, camera);
    return true;
}

void PlayerController::UpdateCamera(const glm::vec3& target, Crescendo::Camera& camera) const {
    const float angleRadians = glm::radians(std::clamp(settings.cameraAngleDegrees, 10.0f, 85.0f));
    const float height = std::max(2.0f, settings.cameraHeight);
    const float horizontalDistance = height / std::tan(angleRadians);
    const glm::vec3 focus = target + glm::vec3(0.0f, 0.0f, settings.targetHeight);
    camera.Position = glm::dvec3(focus) + glm::dvec3(0.0, -horizontalDistance, height);
    camera.LookAt(focus);
}

void PlayerController::Update(Crescendo::PhysicsServer& physics, Crescendo::Camera& camera, float delta) {
    if (!player_ || body_.IsInvalid() || !physics.bodyInterface) return;
    (void)delta;

    const float forwardInput = (Crescendo::Input::IsKeyDown(SDL_SCANCODE_W) ? 1.0f : 0.0f) -
                               (Crescendo::Input::IsKeyDown(SDL_SCANCODE_S) ? 1.0f : 0.0f);
    const float rightInput = (Crescendo::Input::IsKeyDown(SDL_SCANCODE_D) ? 1.0f : 0.0f) -
                             (Crescendo::Input::IsKeyDown(SDL_SCANCODE_A) ? 1.0f : 0.0f);
    glm::vec3 movement(rightInput, forwardInput, 0.0f);
    if (glm::length(movement) > 1.0f) movement = glm::normalize(movement);

    const bool grounded = IsGrounded(physics, body_, 1.15f);
    float verticalVelocity = physics.bodyInterface->GetLinearVelocity(body_).GetZ();
    if (grounded && verticalVelocity < 0.0f) verticalVelocity = 0.0f;
    DriveBody(physics, body_, movement * settings.moveSpeed, verticalVelocity, false, true);

    const glm::vec3 position = BodyPosition(physics, body_);
    UpdateCamera(position, camera);
}

void PlayerController::Shutdown() {
    player_ = nullptr;
    body_ = JPH::BodyID();
}

} // namespace GameTemplate

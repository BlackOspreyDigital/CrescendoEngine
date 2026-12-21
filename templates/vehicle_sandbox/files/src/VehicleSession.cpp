#include "VehicleSession.hpp"
#include "SceneSupport.hpp"

#include <crescendo/Input.hpp>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <algorithm>
#include <cmath>

namespace VehicleSandbox {
using namespace GameTemplate;

VehicleSession::~VehicleSession() {
    Shutdown();
}

Crescendo::ProjectSessionPolicy VehicleSession::PolicyFor(const Crescendo::Scene& scene) const {
    (void)scene;
    return {false, false, false};
}

bool VehicleSession::Initialize(const Crescendo::ProjectSessionContext& context, glm::vec3 spawn) {
    if (!context.physics.physicsSystem || !context.physics.bodyInterface) return false;
    const std::string configError = config_.Validate();
    if (!configError.empty()) return false;

    physics_ = &context.physics;
    camera_ = &context.camera;
    savedCamera_ = context.camera;
    renderer_ = &context.renderer;
    cubeMesh_ = CreateCubeMesh(context.renderer);
    if (cubeMesh_ < 0) {
        Shutdown();
        return false;
    }

    AddArena(context.scene, context.renderer, context.physics, cubeMesh_, 38.0f, 2.5f);
    AddBox(context.scene, context.renderer, &context.physics, cubeMesh_, "TestBlock_A",
           {12.0f, 12.0f, 0.75f}, {4.0f, 4.0f, 1.5f}, {0.50f, 0.34f, 0.24f}, false);
    AddBox(context.scene, context.renderer, &context.physics, cubeMesh_, "TestBlock_B",
           {-14.0f, -8.0f, 0.75f}, {4.0f, 4.0f, 1.5f}, {0.26f, 0.46f, 0.58f}, false);
    AddBox(context.scene, context.renderer, &context.physics, cubeMesh_, "TestRamp",
           {0.0f, 20.0f, 0.5f}, {8.0f, 4.0f, 1.0f}, {0.38f, 0.52f, 0.30f}, false);

    const glm::dvec3 spawnPosition(spawn.x, spawn.y, std::max(0.2f, spawn.z - 0.1f));
    chassisBody_ = context.physics.CreateChassisBody(
        spawnPosition,
        JPH::Vec3(config_.chassisHalfExtents.x, config_.chassisHalfExtents.y, config_.chassisHalfExtents.z),
        config_.massKg,
        JPH::Vec3(0.0f, 0.0f, -config_.centerOfMassDrop));
    if (!chassisBody_) {
        Shutdown();
        return false;
    }
    chassisId_ = chassisBody_->GetID();

    auto createVisual = [&](const char* name, const glm::vec3& center, const glm::vec3& size,
                            const glm::vec3& color) -> Crescendo::CBaseEntity* {
        Crescendo::CBaseEntity* entity = context.scene.CreateEntity("prop_dynamic");
        entity->targetName = name;
        entity->origin = glm::dvec3(center);
        entity->angles = glm::vec3(0.0f);
        entity->scale = size;
        entity->modelIndex = cubeMesh_;
        entity->albedoColor = color;
        entity->roughness = 0.55f;
        entity->metallic = 0.0f;
        entity->emission = 0.0f;
        entity->alpha = 1.0f;
        entity->alphaMode = Crescendo::CBaseEntity::AlphaMode::Opaque;
        entity->doubleSided = true;
        entity->visible = true;
        return entity;
    };

    chassisEntity_ = createVisual("VehicleChassis", glm::vec3(spawnPosition),
                                  {config_.chassisHalfExtents.x * 2.0f, config_.chassisHalfExtents.y * 2.0f,
                                   config_.chassisHalfExtents.z * 2.0f},
                                  {0.72f, 0.24f, 0.20f});
    for (int i = 0; i < 4; ++i) {
        wheelEntities_[i] = createVisual("VehicleWheel", glm::vec3(spawnPosition),
                                         {config_.wheelWidth, config_.wheelRadius * 2.0f,
                                          config_.wheelRadius * 2.0f},
                                         {0.12f, 0.12f, 0.14f});
    }

    if (!vehicle_.Initialize(context.physics.physicsSystem, chassisBody_, config_)) {
        Shutdown();
        return false;
    }

    initialized_ = true;
    UpdateVisuals();

    const JPH::RVec3 bodyPosition = context.physics.bodyInterface->GetPosition(chassisId_);
    const JPH::Quat bodyRotation = context.physics.bodyInterface->GetRotation(chassisId_);
    const glm::quat orientation(bodyRotation.GetW(), bodyRotation.GetX(), bodyRotation.GetY(), bodyRotation.GetZ());
    const glm::vec3 position(bodyPosition.GetX(), bodyPosition.GetY(), bodyPosition.GetZ());
    const glm::vec3 forward = orientation * glm::vec3(0.0f, -1.0f, 0.0f);
    const glm::vec3 target = position + glm::vec3(0.0f, 0.0f, 0.35f);
    context.camera.Position = glm::dvec3(target - forward * config_.chaseDistance +
                                         glm::vec3(0.0f, 0.0f, config_.chaseHeight));
    context.camera.LookAt(target);
    return true;
}

void VehicleSession::UpdateVisuals() {
    if (!physics_ || !physics_->bodyInterface || chassisId_.IsInvalid() || !chassisEntity_) return;
    const JPH::RVec3 bodyPosition = physics_->bodyInterface->GetPosition(chassisId_);
    const JPH::Quat bodyRotation = physics_->bodyInterface->GetRotation(chassisId_);
    const glm::dvec3 center(bodyPosition.GetX(), bodyPosition.GetY(), bodyPosition.GetZ());
    const glm::quat orientation(bodyRotation.GetW(), bodyRotation.GetX(),
                                bodyRotation.GetY(), bodyRotation.GetZ());
    chassisEntity_->origin = center;
    chassisEntity_->angles = glm::degrees(glm::eulerAngles(orientation));

    for (unsigned int i = 0; i < 4; ++i) {
        Crescendo::CBaseEntity* wheel = wheelEntities_[i];
        if (!wheel) continue;
        const VehicleController::WheelPose pose = vehicle_.GetWheelPose(i);
        const glm::vec3 worldPosition = glm::vec3(center) + orientation * pose.hub;
        const glm::quat steerRotation = glm::angleAxis(-pose.steer, glm::vec3(0.0f, 0.0f, 1.0f));
        const glm::quat rollRotation = glm::angleAxis(pose.roll, glm::vec3(1.0f, 0.0f, 0.0f));
        const glm::quat wheelOrientation = orientation * steerRotation * rollRotation;
        wheel->origin = glm::dvec3(worldPosition);
        wheel->angles = glm::degrees(glm::eulerAngles(wheelOrientation));
    }
}

void VehicleSession::Update(const Crescendo::ProjectSessionContext& context, float fixedDelta, float frameDelta) {
    (void)fixedDelta;
    if (!initialized_ || !physics_ || !vehicle_.IsInitialized() || chassisId_.IsInvalid()) return;

    const float forward = (Crescendo::Input::IsKeyDown(SDL_SCANCODE_W) ? 1.0f : 0.0f) -
                          (Crescendo::Input::IsKeyDown(SDL_SCANCODE_S) ? 1.0f : 0.0f);
    const float right = (Crescendo::Input::IsKeyDown(SDL_SCANCODE_D) ? 1.0f : 0.0f) -
                        (Crescendo::Input::IsKeyDown(SDL_SCANCODE_A) ? 1.0f : 0.0f);
    const float brake = Crescendo::Input::IsKeyDown(SDL_SCANCODE_SPACE) ? 1.0f : 0.0f;
    const float handbrake = (Crescendo::Input::IsKeyDown(SDL_SCANCODE_LSHIFT) ||
                             Crescendo::Input::IsKeyDown(SDL_SCANCODE_RSHIFT)) ? 1.0f : 0.0f;

    vehicle_.SetInputs(forward, right, brake, handbrake, frameDelta);
    UpdateVisuals();

    const JPH::RVec3 bodyPosition = physics_->bodyInterface->GetPosition(chassisId_);
    const JPH::Quat bodyRotation = physics_->bodyInterface->GetRotation(chassisId_);
    const glm::quat orientation(bodyRotation.GetW(), bodyRotation.GetX(), bodyRotation.GetY(), bodyRotation.GetZ());
    const glm::vec3 position(bodyPosition.GetX(), bodyPosition.GetY(), bodyPosition.GetZ());
    const glm::vec3 forwardDirection = orientation * glm::vec3(0.0f, -1.0f, 0.0f);
    const glm::vec3 target = position + glm::vec3(0.0f, 0.0f, 0.35f);
    context.camera.Position = glm::dvec3(target - forwardDirection * config_.chaseDistance +
                                         glm::vec3(0.0f, 0.0f, config_.chaseHeight));
    context.camera.LookAt(target);
}

void VehicleSession::Shutdown() {
    vehicle_.Cleanup(physics_ ? physics_->physicsSystem : nullptr);
    if (physics_ && physics_->bodyInterface && !chassisId_.IsInvalid()) {
        physics_->bodyInterface->RemoveBody(chassisId_);
        physics_->bodyInterface->DestroyBody(chassisId_);
    }
    chassisId_ = JPH::BodyID();
    chassisBody_ = nullptr;
    chassisEntity_ = nullptr;
    wheelEntities_.fill(nullptr);
    initialized_ = false;

    ReleaseMesh(renderer_, cubeMesh_);
    cubeMesh_ = -1;
    if (camera_) {
        *camera_ = savedCamera_;
        camera_ = nullptr;
    }
    physics_ = nullptr;
    renderer_ = nullptr;
}

bool VehicleSession::DrawInterface(const Crescendo::Scene& scene, const std::string& projectRoot,
                                   glm::vec2 position, glm::vec2 size, bool runtimeOnly) {
    (void)scene;
    (void)projectRoot;
    (void)size;
    (void)runtimeOnly;
    if (!initialized_) return false;

    ImGui::SetNextWindowPos(ImVec2(position.x + 24.0f, position.y + 24.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.78f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_AlwaysAutoResize;
    if (ImGui::Begin("VehicleSandboxHud", nullptr, flags)) {
        ImGui::TextUnformatted("Vehicle Sandbox");
        ImGui::Separator();
        ImGui::Text("Speed: %.0f km/h", vehicle_.GetSpeedKph());
        ImGui::Text("Gear: %d", vehicle_.GetGear());
        ImGui::Text("RPM: %.0f", vehicle_.GetEngineRpm());
        ImGui::Separator();
        ImGui::TextUnformatted("W/S throttle/reverse | A/D steer | Space brake | Shift handbrake");
    }
    ImGui::End();
    return false;
}

} // namespace VehicleSandbox

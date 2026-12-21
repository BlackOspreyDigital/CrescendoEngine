#pragma once

#include <array>
#include <crescendo/Camera.hpp>
#include <crescendo/IRenderer.hpp>
#include <crescendo/ProjectSession.hpp>
#include "VehicleConfig.hpp"
#include "VehicleController.hpp"

namespace VehicleSandbox {

class VehicleSession final : public Crescendo::ProjectSession {
public:
    VehicleSession() = default;
    ~VehicleSession() override;

    Crescendo::ProjectSessionPolicy PolicyFor(const Crescendo::Scene& scene) const override;
    bool Initialize(const Crescendo::ProjectSessionContext& context, glm::vec3 spawn) override;
    void Update(const Crescendo::ProjectSessionContext& context, float fixedDelta, float frameDelta) override;
    void Shutdown() override;
    bool DrawInterface(const Crescendo::Scene& scene, const std::string& projectRoot,
                       glm::vec2 position, glm::vec2 size, bool runtimeOnly) override;

private:
    void UpdateVisuals();

    VehicleConfig config_;
    VehicleController vehicle_;
    Crescendo::PhysicsServer* physics_ = nullptr;
    JPH::Body* chassisBody_ = nullptr;
    JPH::BodyID chassisId_;
    Crescendo::CBaseEntity* chassisEntity_ = nullptr;
    std::array<Crescendo::CBaseEntity*, 4> wheelEntities_{};
    Crescendo::Camera* camera_ = nullptr;
    Crescendo::Camera savedCamera_;
    Crescendo::IRenderer* renderer_ = nullptr;
    int cubeMesh_ = -1;
    bool initialized_ = false;
};

} // namespace VehicleSandbox

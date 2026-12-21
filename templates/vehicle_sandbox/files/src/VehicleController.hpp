#pragma once

#include "VehicleConfig.hpp"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>
#include <glm/glm.hpp>

namespace VehicleSandbox {

class VehicleController {
public:
    struct WheelPose {
        glm::vec3 hub{0.0f};
        float steer = 0.0f;
        float roll = 0.0f;
    };

    VehicleController() = default;
    ~VehicleController();

    bool Initialize(JPH::PhysicsSystem* physicsSystem, JPH::Body* chassisBody, const VehicleConfig& config);
    void SetInputs(float forward, float right, float brake, float handbrake, float deltaTime);
    int GetGear() const;
    float GetEngineRpm() const;
    float GetSpeedKph() const;
    WheelPose GetWheelPose(unsigned int index) const;
    void Cleanup(JPH::PhysicsSystem* physicsSystem);
    bool IsInitialized() const { return vehicleController_ != nullptr && vehicleConstraint_; }

private:
    JPH::Ref<JPH::VehicleConstraint> vehicleConstraint_;
    JPH::WheeledVehicleController* vehicleController_ = nullptr;
    JPH::PhysicsSystem* physicsSystem_ = nullptr;
    JPH::BodyID chassisId_;
    VehicleConfig config_;
    float currentSteering_ = 0.0f;
};

} // namespace VehicleSandbox

#include "VehicleController.hpp"

#include <crescendo/PhysicsServer.hpp>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <algorithm>
#include <cmath>

namespace VehicleSandbox {

VehicleController::~VehicleController() {
    vehicleController_ = nullptr;
}

bool VehicleController::Initialize(JPH::PhysicsSystem* physicsSystem,
                                   JPH::Body* chassisBody,
                                   const VehicleConfig& config) {
    if (!physicsSystem || !chassisBody) return false;
    Cleanup(physicsSystem_);
    config_ = config;
    physicsSystem_ = physicsSystem;
    chassisId_ = chassisBody->GetID();
    currentSteering_ = 0.0f;

    JPH::VehicleConstraintSettings settings;
    settings.mUp = JPH::Vec3(0.0f, 0.0f, 1.0f);
    settings.mForward = JPH::Vec3(0.0f, -1.0f, 0.0f);
    settings.mMaxPitchRollAngle = JPH::DegreesToRadians(55.0f);

    const float hubLocalZ = -0.15f;
    const float mountZ = hubLocalZ + config_.suspensionRestLength;
    const JPH::Vec3 wheelMounts[4] = {
        JPH::Vec3(-config_.halfTrack, -config_.wheelBase, mountZ),
        JPH::Vec3( config_.halfTrack, -config_.wheelBase, mountZ),
        JPH::Vec3(-config_.halfTrack,  config_.wheelBase, mountZ),
        JPH::Vec3( config_.halfTrack,  config_.wheelBase, mountZ)
    };

    for (int i = 0; i < 4; ++i) {
        JPH::WheelSettingsWV* wheel = new JPH::WheelSettingsWV();
        wheel->mRadius = config_.wheelRadius;
        wheel->mWidth = config_.wheelWidth;
        wheel->mSuspensionMinLength = std::max(0.05f, config_.suspensionRestLength * 0.45f);
        wheel->mSuspensionMaxLength = config_.suspensionRestLength * 1.45f;
        wheel->mSuspensionSpring.mFrequency = config_.suspensionFrequency;
        wheel->mSuspensionSpring.mDamping = config_.suspensionDamping;
        wheel->mPosition = wheelMounts[i];
        wheel->mSteeringAxis = settings.mUp;
        wheel->mWheelUp = settings.mUp;
        wheel->mWheelForward = settings.mForward;
        wheel->mSuspensionDirection = JPH::Vec3(0.0f, 0.0f, -1.0f);
        wheel->mSuspensionForcePoint = wheel->mPosition;
        if (i < 2) {
            wheel->mMaxSteerAngle = JPH::DegreesToRadians(config_.maxSteerDegrees);
            wheel->mMaxHandBrakeTorque = 0.0f;
        } else {
            wheel->mMaxSteerAngle = 0.0f;
            wheel->mMaxHandBrakeTorque = config_.handbrakeTorqueNm;
        }
        settings.mWheels.push_back(wheel);
    }

    settings.mAntiRollBars = {
        {0, 1, config_.frontAntiRoll},
        {2, 3, config_.rearAntiRoll}
    };

    JPH::WheeledVehicleControllerSettings* controllerSettings = new JPH::WheeledVehicleControllerSettings();
    controllerSettings->mEngine.mMaxTorque = config_.maxTorqueNm;
    controllerSettings->mEngine.mMinRPM = static_cast<float>(config_.minEngineRpm);
    controllerSettings->mEngine.mMaxRPM = static_cast<float>(config_.maxEngineRpm);
    controllerSettings->mTransmission.mMode = JPH::ETransmissionMode::Auto;
    controllerSettings->mTransmission.mSwitchTime = config_.shiftTime;
    controllerSettings->mTransmission.mClutchReleaseTime = config_.clutchRelease;
    controllerSettings->mTransmission.mSwitchLatency = config_.shiftLatency;
    controllerSettings->mTransmission.mShiftUpRPM = config_.shiftUpRpm;
    controllerSettings->mTransmission.mShiftDownRPM = config_.shiftDownRpm;
    controllerSettings->mTransmission.mGearRatios.assign(config_.gearRatios.begin(), config_.gearRatios.end());

    controllerSettings->mDifferentials.clear();
    JPH::VehicleDifferentialSettings differential;
    differential.mLeftWheel = 2;
    differential.mRightWheel = 3;
    differential.mDifferentialRatio = config_.finalDrive;
    controllerSettings->mDifferentials.push_back(differential);
    settings.mController = controllerSettings;

    vehicleConstraint_ = new JPH::VehicleConstraint(*chassisBody, settings);
    vehicleController_ = static_cast<JPH::WheeledVehicleController*>(vehicleConstraint_->GetController());
    if (!vehicleController_) {
        vehicleConstraint_ = nullptr;
        return false;
    }

    JPH::Ref<JPH::VehicleCollisionTester> tester =
        new JPH::VehicleCollisionTesterRay(Crescendo::Layers::MOVING, JPH::Vec3(0.0f, 0.0f, 1.0f));
    vehicleConstraint_->SetVehicleCollisionTester(tester);
    vehicleConstraint_->SetCombineFriction([this](JPH::uint wheelIndex,
                                                 float& longitudinal,
                                                 float& lateral,
                                                 const JPH::Body& surface,
                                                 const JPH::SubShapeID&) {
        const float grip = std::sqrt(std::max(surface.GetFriction(), 0.65f));
        longitudinal *= grip;
        lateral *= grip;
        if (wheelIndex >= 2) {
            lateral *= 1.0f - config_.handbrakeGripLoss * 0.5f;
        }
    });

    physicsSystem_->AddConstraint(vehicleConstraint_);
    physicsSystem_->AddStepListener(vehicleConstraint_);
    return true;
}

void VehicleController::SetInputs(float forward, float right, float brake, float handbrake, float deltaTime) {
    if (!vehicleController_ || !vehicleConstraint_) return;
    const float speed = vehicleConstraint_->GetVehicleBody()->GetLinearVelocity().Length();
    const float speedBlend = std::clamp(speed / 25.0f, 0.0f, 1.0f);
    const float steerLimit = config_.maxSteerDegrees +
                             (config_.highSpeedSteerDegrees - config_.maxSteerDegrees) * speedBlend;
    const float steerScale = config_.maxSteerDegrees > 0.0f ? steerLimit / config_.maxSteerDegrees : 1.0f;
    const float targetSteering = std::clamp(right, -1.0f, 1.0f) * std::clamp(steerScale, 0.0f, 1.0f);
    currentSteering_ += (targetSteering - currentSteering_) *
                        -std::expm1(-config_.steerResponse * std::max(0.0f, deltaTime));

    const float clampedForward = std::clamp(forward, -1.0f, 1.0f);
    const float clampedBrake = std::clamp(brake, 0.0f, 1.0f);
    const float clampedHandbrake = std::clamp(handbrake, 0.0f, 1.0f);
    vehicleController_->SetDriverInput(clampedForward, currentSteering_, clampedBrake, clampedHandbrake);

    if ((clampedForward != 0.0f || clampedBrake != 0.0f || clampedHandbrake != 0.0f ||
         std::abs(currentSteering_) > 0.001f) && physicsSystem_) {
        physicsSystem_->GetBodyInterface().ActivateBody(chassisId_);
    }
}

int VehicleController::GetGear() const {
    return vehicleController_ ? vehicleController_->GetTransmission().GetCurrentGear() : 0;
}

float VehicleController::GetEngineRpm() const {
    return vehicleController_ ? vehicleController_->GetEngine().GetCurrentRPM() : 0.0f;
}

float VehicleController::GetSpeedKph() const {
    if (!vehicleConstraint_) return 0.0f;
    const JPH::Vec3 velocity = vehicleConstraint_->GetVehicleBody()->GetLinearVelocity();
    return std::sqrt(velocity.GetX() * velocity.GetX() + velocity.GetY() * velocity.GetY() +
                     velocity.GetZ() * velocity.GetZ()) * 3.6f;
}

VehicleController::WheelPose VehicleController::GetWheelPose(unsigned int index) const {
    WheelPose pose;
    if (!vehicleConstraint_ || index >= vehicleConstraint_->GetWheels().size()) return pose;
    const JPH::Wheel* wheel = vehicleConstraint_->GetWheels()[index];
    const JPH::WheelSettings* settings = wheel->GetSettings();
    const JPH::Vec3 hub = settings->mPosition + settings->mSuspensionDirection * wheel->GetSuspensionLength();
    pose.hub = glm::vec3(hub.GetX(), hub.GetY(), hub.GetZ());
    pose.steer = wheel->GetSteerAngle();
    pose.roll = -wheel->GetRotationAngle();
    return pose;
}

void VehicleController::Cleanup(JPH::PhysicsSystem* physicsSystem) {
    if (vehicleConstraint_ && physicsSystem) {
        physicsSystem->RemoveStepListener(vehicleConstraint_);
        physicsSystem->RemoveConstraint(vehicleConstraint_);
    }
    vehicleConstraint_ = nullptr;
    vehicleController_ = nullptr;
    physicsSystem_ = nullptr;
    chassisId_ = JPH::BodyID();
    currentSteering_ = 0.0f;
}

} // namespace VehicleSandbox

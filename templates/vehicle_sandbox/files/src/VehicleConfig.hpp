#pragma once

#include <array>
#include <string>
#include <glm/glm.hpp>

namespace VehicleSandbox {

struct VehicleConfig {
    float massKg = 900.0f;
    glm::vec3 chassisHalfExtents{0.78f, 1.55f, 0.32f};
    float centerOfMassDrop = 0.12f;

    float maxTorqueNm = 320.0f;
    int minEngineRpm = 900;
    int maxEngineRpm = 6400;
    std::array<float, 5> gearRatios{3.10f, 2.00f, 1.45f, 1.05f, 0.82f};
    float finalDrive = 3.70f;
    float shiftUpRpm = 5200.0f;
    float shiftDownRpm = 2400.0f;
    float shiftTime = 0.08f;
    float clutchRelease = 0.14f;
    float shiftLatency = 0.24f;

    float maxSteerDegrees = 32.0f;
    float highSpeedSteerDegrees = 13.0f;
    float steerResponse = 9.0f;
    float suspensionFrequency = 1.6f;
    float suspensionDamping = 0.65f;
    float frontAntiRoll = 3200.0f;
    float rearAntiRoll = 2300.0f;
    float handbrakeTorqueNm = 1600.0f;
    float handbrakeGripLoss = 0.55f;

    float wheelRadius = 0.38f;
    float wheelWidth = 0.25f;
    float halfTrack = 0.84f;
    float wheelBase = 1.35f;
    float suspensionRestLength = 0.25f;

    float chaseDistance = 6.2f;
    float chaseHeight = 2.3f;

    std::string Validate() const;
};

} // namespace VehicleSandbox

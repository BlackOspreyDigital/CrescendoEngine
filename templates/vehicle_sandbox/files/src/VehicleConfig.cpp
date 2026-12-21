#include "VehicleConfig.hpp"

#include <cmath>

namespace VehicleSandbox {

std::string VehicleConfig::Validate() const {
    auto checkFinite = [](float value, const char* label) -> std::string {
        if (!std::isfinite(value)) return std::string(label) + " must be finite.";
        return {};
    };
    if (massKg < 100.0f || massKg > 4000.0f) return "Vehicle mass must be between 100 and 4000 kg.";
    if (chassisHalfExtents.x <= 0.1f || chassisHalfExtents.y <= 0.1f || chassisHalfExtents.z <= 0.05f)
        return "Chassis half extents must be positive.";
    if (maxTorqueNm <= 0.0f || maxTorqueNm > 2000.0f) return "Engine torque must be positive and reasonable.";
    if (minEngineRpm < 300 || maxEngineRpm <= minEngineRpm || maxEngineRpm > 12000)
        return "Engine RPM range is invalid.";
    if (gearRatios.size() != 5) return "Exactly five gear ratios are required.";
    for (float ratio : gearRatios) {
        if (!std::isfinite(ratio) || ratio <= 0.1f || ratio > 8.0f) return "Gear ratios must be positive.";
    }
    if (finalDrive <= 0.5f || finalDrive > 8.0f) return "Final drive ratio is out of range.";
    if (shiftUpRpm <= shiftDownRpm || shiftDownRpm < static_cast<float>(minEngineRpm) ||
        shiftUpRpm > static_cast<float>(maxEngineRpm)) return "Shift RPM thresholds are invalid.";
    if (shiftTime < 0.0f || clutchRelease < 0.0f || shiftLatency < 0.0f) return "Shift timings cannot be negative.";
    if (maxSteerDegrees <= 1.0f || maxSteerDegrees > 60.0f || highSpeedSteerDegrees <= 0.0f ||
        highSpeedSteerDegrees > maxSteerDegrees) return "Steering angle limits are invalid.";
    if (steerResponse <= 0.0f) return "Steering response must be positive.";
    if (suspensionFrequency <= 0.1f || suspensionDamping <= 0.0f) return "Suspension settings are invalid.";
    if (frontAntiRoll < 0.0f || rearAntiRoll < 0.0f) return "Anti-roll stiffness cannot be negative.";
    if (handbrakeTorqueNm < 0.0f || handbrakeGripLoss < 0.0f || handbrakeGripLoss > 1.0f)
        return "Handbrake settings are invalid.";
    if (wheelRadius <= 0.05f || wheelWidth <= 0.02f || halfTrack <= 0.1f || wheelBase <= 0.1f ||
        suspensionRestLength < 0.05f) return "Wheel and suspension dimensions are invalid.";
    if (chaseDistance <= 0.5f || chaseHeight < 0.0f) return "Follow camera settings are invalid.";
    for (float value : {centerOfMassDrop, shiftUpRpm, shiftDownRpm, suspensionFrequency,
                        suspensionDamping, frontAntiRoll, rearAntiRoll, handbrakeTorqueNm,
                        handbrakeGripLoss, wheelRadius, wheelWidth, halfTrack, wheelBase,
                        suspensionRestLength, chaseDistance, chaseHeight}) {
        const std::string error = checkFinite(value, "Vehicle parameter");
        if (!error.empty()) return error;
    }
    return {};
}

} // namespace VehicleSandbox

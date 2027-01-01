#include <crescendo/PlanetCamera.hpp>
#include <crescendo/Camera.hpp>
#include <crescendo/PlanetDensity.hpp>

#include <algorithm>
#include <cmath>
#include <string>

namespace Crescendo {
    namespace {
        bool FiniteVec3(glm::dvec3 value) {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        bool ValidFrame(const PlanetReferenceFrame& frame) {
            const double orientationLength = glm::length(frame.orientation);
            if (!std::isfinite(orientationLength) || orientationLength <= 1e-12) return false;
            if (!FiniteVec3(frame.origin) || !FiniteVec3(frame.scale)) return false;
            return std::abs(frame.scale.x) > 1e-12 && std::abs(frame.scale.y) > 1e-12 &&
                std::abs(frame.scale.z) > 1e-12;
        }

        void ResolveClipPlanes(const PlanetCameraClipSettings& clip, double worldRadius,
                               double worldAltitude, float& nearClip, float& farClip) {
            const double nearScale = std::isfinite(clip.nearAltitudeScale)
                ? std::max(0.0, static_cast<double>(clip.nearAltitudeScale)) : 0.0;
            const double minNear = std::isfinite(clip.minNearClip) && clip.minNearClip > 0.0f
                ? clip.minNearClip : 0.3;
            const double maxNear = std::isfinite(clip.maxNearClip) && clip.maxNearClip >= minNear
                ? clip.maxNearClip : std::max(minNear, 250.0);
            const double minFar = std::isfinite(clip.minFarClip) && clip.minFarClip > 0.0f
                ? clip.minFarClip : 100000.0;
            const double maxFar = std::isfinite(clip.maxFarClip) && clip.maxFarClip >= minFar
                ? clip.maxFarClip : std::max(minFar, 50000000.0);
            const double radiusScale = std::isfinite(clip.farRadiusScale)
                ? std::max(0.0, static_cast<double>(clip.farRadiusScale)) : 4.0;
            const double altitudeScale = std::isfinite(clip.farAltitudeScale)
                ? std::max(0.0, static_cast<double>(clip.farAltitudeScale)) : 8.0;
            const double altitude = std::max(0.0, worldAltitude);
            const double radius = std::max(0.0, worldRadius);
            const double nearValue = std::clamp(minNear + altitude * nearScale, minNear, maxNear);
            const double farValue = std::clamp(
                std::max(minFar, radius * radiusScale + altitude * altitudeScale), minFar, maxFar);
            nearClip = static_cast<float>(nearValue);
            farClip = static_cast<float>(std::max(farValue, nearValue * 100.0));
        }

        bool ComputeTangent(const PlanetReferenceFrame& frame, glm::dvec3 worldPosition,
                            glm::dvec3& up, glm::dvec3& tangent, glm::dvec3& bitangent) {
            if (frame.BuildTangentFrame(worldPosition, up, tangent, bitangent, glm::dvec3(0.0, 0.0, 1.0)))
                return true;
            up = frame.WorldUpAt(worldPosition);
            if (!FiniteVec3(up) || glm::length(up) <= 1e-12) return false;
            up = glm::normalize(up);
            const glm::dvec3 fallback = std::abs(up.z) < 0.9 ? glm::dvec3(0.0, 0.0, 1.0)
                : glm::dvec3(1.0, 0.0, 0.0);
            tangent = glm::cross(fallback, up);
            if (!FiniteVec3(tangent) || glm::length(tangent) <= 1e-12) return false;
            tangent = glm::normalize(tangent);
            const glm::dvec3 second = glm::cross(up, tangent);
            if (!FiniteVec3(second) || glm::length(second) <= 1e-12) return false;
            bitangent = glm::normalize(second);
            return true;
        }

        glm::vec3 CameraUpFromForward(const glm::vec3& planetUp, const glm::vec3& forward,
                                      const glm::dvec3& tangent) {
            glm::vec3 projected = planetUp - forward * glm::dot(planetUp, forward);
            const float length = glm::length(projected);
            if (std::isfinite(length) && length > 1e-4f) return projected / length;
            projected = glm::vec3(tangent) - forward * glm::dot(glm::vec3(tangent), forward);
            const float tangentLength = glm::length(projected);
            if (std::isfinite(tangentLength) && tangentLength > 1e-4f) return projected / tangentLength;
            projected = glm::cross(forward, planetUp);
            const float crossLength = glm::length(projected);
            if (std::isfinite(crossLength) && crossLength > 1e-4f) return projected / crossLength;
            return glm::vec3(0.0f, 0.0f, 1.0f);
        }

        glm::dvec3 SlerpDirection(glm::dvec3 from, glm::dvec3 to, double t) {
            from = glm::normalize(from);
            to = glm::normalize(to);
            const double dot = std::clamp(glm::dot(from, to), -1.0, 1.0);
            if (dot > 0.9995) {
                const glm::dvec3 blended = from + (to - from) * t;
                const double length = glm::length(blended);
                return length > 1e-12 ? blended / length : from;
            }
            const double theta = std::acos(dot);
            const double sinTheta = std::sin(theta);
            if (std::abs(sinTheta) <= 1e-12) {
                const glm::dvec3 blended = from * (1.0 - t) + to * t;
                const double length = glm::length(blended);
                return length > 1e-12 ? blended / length : from;
            }
            return (from * std::sin((1.0 - t) * theta) + to * std::sin(t * theta)) / sinTheta;
        }

        double ShortestHeadingDelta(double from, double to) {
            double delta = std::fmod(to - from + 540.0, 360.0) - 180.0;
            if (delta < -180.0) delta += 360.0;
            return delta;
        }
    }

    bool ResolvePlanetCameraPose(const PlanetDefinition& definition,
                                 const PlanetReferenceFrame& frame,
                                 const PlanetViewCoordinates& view,
                                 PlanetCameraPose& out,
                                 const PlanetCameraClipSettings& clip) {
        out = {};
        if (!ValidFrame(frame)) return false;
        std::string validationError;
        if (!definition.Validate(&validationError)) return false;
        if (!FiniteVec3(view.localDirection) || glm::length(view.localDirection) <= 1e-12) return false;
        if (!std::isfinite(view.altitude) || view.altitude < 0.0) return false;
        if (!std::isfinite(view.headingDegrees) || !std::isfinite(view.pitchDegrees)) return false;

        const glm::dvec3 localDirection = glm::normalize(view.localDirection);
        PlanetDensityField field(definition);
        const double surfaceRadius = field.SurfaceRadiusAt(localDirection);
        if (!std::isfinite(surfaceRadius) || surfaceRadius <= 0.0) return false;
        const glm::dvec3 localPosition = localDirection * (surfaceRadius + view.altitude);
        const glm::dvec3 worldPosition = frame.ToWorld(localPosition);
        if (!FiniteVec3(worldPosition)) return false;

        glm::dvec3 planetUp;
        glm::dvec3 tangent;
        glm::dvec3 bitangent;
        if (!ComputeTangent(frame, worldPosition, planetUp, tangent, bitangent)) return false;

        const double heading = glm::radians(static_cast<double>(view.headingDegrees));
        const double pitch = glm::radians(static_cast<double>(view.pitchDegrees));
        const glm::dvec3 horizontal = glm::normalize(tangent * std::cos(heading) + bitangent * std::sin(heading));
        const glm::dvec3 forwardD = glm::normalize(horizontal * std::cos(pitch) + planetUp * std::sin(pitch));
        if (!FiniteVec3(forwardD)) return false;
        const glm::vec3 forward(forwardD);
        const glm::vec3 planetUpF(planetUp);

        const glm::dvec3 worldSurfacePoint = frame.ToWorld(localDirection * surfaceRadius);
        const double worldSurfaceRadius = glm::length(worldSurfacePoint - frame.origin);
        const double worldCenterDistance = glm::length(worldPosition - frame.origin);
        const double worldAltitude = worldCenterDistance - worldSurfaceRadius;

        out.valid = true;
        out.worldPosition = worldPosition;
        out.localPosition = localPosition;
        out.localDirection = localDirection;
        out.forward = forward;
        out.planetUp = planetUpF;
        out.up = CameraUpFromForward(planetUpF, forward, tangent);
        out.surfaceRadius = surfaceRadius;
        out.localAltitude = view.altitude;
        out.worldAltitude = worldAltitude;
        ResolveClipPlanes(clip, worldSurfaceRadius, worldAltitude, out.nearClip, out.farClip);
        return true;
    }

    bool RefreshPlanetCameraPose(const PlanetDefinition& definition,
                                 const PlanetReferenceFrame& frame,
                                 glm::dvec3 worldPosition,
                                 glm::vec3 forward,
                                 PlanetCameraPose& out,
                                 const PlanetCameraClipSettings& clip) {
        out = {};
        if (!ValidFrame(frame) || !FiniteVec3(worldPosition)) return false;
        if (!std::isfinite(forward.x) || !std::isfinite(forward.y) || !std::isfinite(forward.z) ||
            glm::length(forward) <= 1e-6f) return false;
        std::string validationError;
        if (!definition.Validate(&validationError)) return false;

        const glm::dvec3 localPosition = frame.ToLocal(worldPosition);
        if (!FiniteVec3(localPosition)) return false;
        const double localLength = glm::length(localPosition);
        if (!std::isfinite(localLength) || localLength <= 1e-9) return false;
        const glm::dvec3 localDirection = localPosition / localLength;
        PlanetDensityField field(definition);
        const double surfaceRadius = field.SurfaceRadiusAt(localDirection);
        if (!std::isfinite(surfaceRadius) || surfaceRadius <= 0.0) return false;
        const double localAltitude = localLength - surfaceRadius;

        glm::dvec3 planetUp;
        glm::dvec3 tangent;
        glm::dvec3 bitangent;
        if (!ComputeTangent(frame, worldPosition, planetUp, tangent, bitangent)) return false;
        const glm::vec3 normalizedForward = glm::normalize(forward);
        const glm::vec3 planetUpF(planetUp);
        const glm::dvec3 worldSurfacePoint = frame.ToWorld(localDirection * surfaceRadius);
        const double worldSurfaceRadius = glm::length(worldSurfacePoint - frame.origin);
        const double worldCenterDistance = glm::length(worldPosition - frame.origin);
        const double worldAltitude = worldCenterDistance - worldSurfaceRadius;

        out.valid = true;
        out.worldPosition = worldPosition;
        out.localPosition = localPosition;
        out.localDirection = localDirection;
        out.forward = normalizedForward;
        out.planetUp = planetUpF;
        out.up = CameraUpFromForward(planetUpF, normalizedForward, tangent);
        out.surfaceRadius = surfaceRadius;
        out.localAltitude = localAltitude;
        out.worldAltitude = worldAltitude;
        ResolveClipPlanes(clip, worldSurfaceRadius, worldAltitude, out.nearClip, out.farClip);
        return true;
    }

    bool BlendPlanetCameraPose(const PlanetDefinition& definition,
                               const PlanetReferenceFrame& frame,
                               const PlanetViewCoordinates& from,
                               const PlanetViewCoordinates& to,
                               float t,
                               PlanetCameraPose& out,
                               const PlanetCameraClipSettings& clip) {
        if (!std::isfinite(t)) {
            out = {};
            return false;
        }
        if (t <= 0.0f) return ResolvePlanetCameraPose(definition, frame, from, out, clip);
        if (t >= 1.0f) return ResolvePlanetCameraPose(definition, frame, to, out, clip);
        if (!FiniteVec3(from.localDirection) || !FiniteVec3(to.localDirection) ||
            !std::isfinite(from.altitude) || !std::isfinite(to.altitude) ||
            !std::isfinite(from.headingDegrees) || !std::isfinite(to.headingDegrees) ||
            !std::isfinite(from.pitchDegrees) || !std::isfinite(to.pitchDegrees)) {
            out = {};
            return false;
        }
        PlanetViewCoordinates blended;
        blended.localDirection = SlerpDirection(from.localDirection, to.localDirection, t);
        blended.altitude = from.altitude + (to.altitude - from.altitude) * static_cast<double>(t);
        blended.headingDegrees = static_cast<float>(from.headingDegrees +
            ShortestHeadingDelta(from.headingDegrees, to.headingDegrees) * t);
        blended.pitchDegrees = from.pitchDegrees + (to.pitchDegrees - from.pitchDegrees) * t;
        return ResolvePlanetCameraPose(definition, frame, blended, out, clip);
    }

    void ApplyPlanetCameraPose(const PlanetCameraPose& pose, Camera& camera) {
        if (!pose.valid) return;
        camera.Position = pose.worldPosition;
        camera.WorldUp = pose.up;
        camera.LookAt(pose.worldPosition + glm::dvec3(pose.forward));
        camera.nearClip = pose.nearClip;
        camera.farClip = pose.farClip;
    }

    double PlanetOrbitController::MinAltitude() const {
        return std::max(0.05, static_cast<double>(definition_.radius) * 0.00000001);
    }

    double PlanetOrbitController::MaxAltitude() const {
        const double radius = std::max(1.0, static_cast<double>(definition_.radius));
        const double amplitude = std::max(0.0, static_cast<double>(definition_.amplitude));
        return std::max(radius * 16.0, radius + amplitude * 8.0);
    }

    void PlanetOrbitController::SetTarget(const PlanetDefinition& definition,
                                          const PlanetReferenceFrame& frame) {
        std::string validationError;
        if (!definition.Validate(&validationError) || !ValidFrame(frame)) {
            Clear();
            return;
        }
        const bool samePlanet = hasTarget_ && definition_.id == definition.id;
        definition_ = definition;
        frame_ = frame;
        hasTarget_ = true;
        if (!samePlanet) {
            coordinates_ = {};
            coordinates_.localDirection = glm::dvec3(0.0, 1.0, 0.0);
            coordinates_.altitude = std::clamp(2.0, MinAltitude(), MaxAltitude());
            coordinates_.headingDegrees = 0.0f;
            coordinates_.pitchDegrees = 0.0f;
        } else {
            coordinates_.altitude = std::clamp(coordinates_.altitude, MinAltitude(), MaxAltitude());
        }
    }

    void PlanetOrbitController::Clear() {
        definition_ = {};
        frame_ = {};
        coordinates_ = {};
        hasTarget_ = false;
    }

    bool PlanetOrbitController::SetCoordinates(const PlanetViewCoordinates& coordinates) {
        if (!hasTarget_) return false;
        if (!FiniteVec3(coordinates.localDirection) || glm::length(coordinates.localDirection) <= 1e-12)
            return false;
        if (!std::isfinite(coordinates.altitude) || coordinates.altitude < 0.0 ||
            !std::isfinite(coordinates.headingDegrees) || !std::isfinite(coordinates.pitchDegrees))
            return false;
        coordinates_ = coordinates;
        coordinates_.localDirection = glm::normalize(coordinates_.localDirection);
        coordinates_.altitude = std::clamp(coordinates_.altitude, MinAltitude(), MaxAltitude());
        double heading = std::fmod(static_cast<double>(coordinates_.headingDegrees) + 180.0, 360.0);
        if (heading < 0.0) heading += 360.0;
        coordinates_.headingDegrees = static_cast<float>(heading - 180.0);
        coordinates_.pitchDegrees = std::clamp(coordinates_.pitchDegrees, -89.0f, 89.0f);
        return true;
    }

    void PlanetOrbitController::Orbit(float deltaHeadingDegrees, float deltaPitchDegrees) {
        if (!hasTarget_) return;
        if (std::isfinite(deltaHeadingDegrees)) {
            double heading = std::fmod(
                static_cast<double>(coordinates_.headingDegrees) +
                static_cast<double>(deltaHeadingDegrees) + 180.0, 360.0);
            if (heading < 0.0) heading += 360.0;
            coordinates_.headingDegrees = static_cast<float>(heading - 180.0);
        }
        if (std::isfinite(deltaPitchDegrees)) {
            coordinates_.pitchDegrees = std::clamp(
                coordinates_.pitchDegrees + deltaPitchDegrees, -89.0f, 89.0f);
        }
    }

    bool PlanetOrbitController::Zoom(double steps) {
        if (!hasTarget_ || !std::isfinite(steps)) return false;
        const double factor = std::exp2(-std::clamp(steps, -32.0, 32.0));
        coordinates_.altitude = std::clamp(
            coordinates_.altitude * factor, MinAltitude(), MaxAltitude());
        return true;
    }

    bool PlanetOrbitController::Resolve(PlanetCameraPose& out,
                                        const PlanetCameraClipSettings& clip) const {
        if (!hasTarget_) {
            out = {};
            return false;
        }
        return ResolvePlanetCameraPose(definition_, frame_, coordinates_, out, clip);
    }

    bool PlanetOrbitController::Apply(Camera& camera, PlanetCameraPose* out,
                                      const PlanetCameraClipSettings& clip) const {
        PlanetCameraPose pose;
        if (!Resolve(pose, clip)) {
            if (out) *out = {};
            return false;
        }
        ApplyPlanetCameraPose(pose, camera);
        if (out) *out = pose;
        return true;
    }

} // namespace Crescendo

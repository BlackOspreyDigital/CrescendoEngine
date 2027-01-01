#pragma once
#include <crescendo/Planet.hpp>

#include <glm/glm.hpp>

namespace Crescendo {

class Camera;

// Clip plane policy spanning surface detail through orbital views. Near grows
// slowly with altitude; far covers the planet radius and a multiple of the
// orbital altitude while staying within the renderer's precision budget.
struct PlanetCameraClipSettings {
    float minNearClip = 0.3f;
    float maxNearClip = 250.0f;
    float nearAltitudeScale = 0.002f;
    float minFarClip = 100000.0f;
    float maxFarClip = 50000000.0f;
    float farRadiusScale = 4.0f;
    float farAltitudeScale = 8.0f;
};

// Planet-local orbit/surface view coordinates. Altitude is measured in
// planet-local units above the procedural terrain surface.
struct PlanetViewCoordinates {
    glm::dvec3 localDirection{0.0, 1.0, 0.0};
    double altitude = 2.0;
    float headingDegrees = 0.0f;
    float pitchDegrees = 0.0f;
};

struct PlanetCameraPose {
    bool valid = false;
    glm::dvec3 worldPosition{0.0};
    glm::dvec3 localPosition{0.0};
    glm::dvec3 localDirection{0.0, 1.0, 0.0};
    glm::vec3 forward{0.0f, 0.0f, 1.0f};
    glm::vec3 up{0.0f, 0.0f, 1.0f}; // camera up reference, orthogonal to forward
    glm::vec3 planetUp{0.0f, 0.0f, 1.0f}; // radial outward direction
    double surfaceRadius = 0.0;
    double localAltitude = 0.0;
    double worldAltitude = 0.0;
    float nearClip = 0.3f;
    float farClip = 50000000.0f;
};

// Resolves surface/orbit coordinates into a double-precision world pose with
// continuous clip planes. The same coordinates work from ground level to orbit.
bool ResolvePlanetCameraPose(const PlanetDefinition& definition,
                             const PlanetReferenceFrame& frame,
                             const PlanetViewCoordinates& view,
                             PlanetCameraPose& out,
                             const PlanetCameraClipSettings& clip = {});

// Continuously blends two view coordinates (direction slerp, linear altitude,
// shortest-angle heading and linear pitch) and resolves the resulting pose.
// Endpoints exactly resolve `from` and `to` at t=0 and t=1.
bool BlendPlanetCameraPose(const PlanetDefinition& definition,
                           const PlanetReferenceFrame& frame,
                           const PlanetViewCoordinates& from,
                           const PlanetViewCoordinates& to,
                           float t,
                           PlanetCameraPose& out,
                           const PlanetCameraClipSettings& clip = {});

// Refreshes a pose from an arbitrary world camera position/forward direction,
// recomputing planet-local coordinates, radial up and clip planes.
bool RefreshPlanetCameraPose(const PlanetDefinition& definition,
                             const PlanetReferenceFrame& frame,
                             glm::dvec3 worldPosition,
                             glm::vec3 forward,
                             PlanetCameraPose& out,
                             const PlanetCameraClipSettings& clip = {});

// Applies a valid pose to a Camera, preserving double world position and
// setting camera up/near/far for the current altitude.
void ApplyPlanetCameraPose(const PlanetCameraPose& pose, Camera& camera);

// Stateful surface-to-orbit controller for inspector/editor camera workflows.
// Tracks a planet target, clamps orbit angles and altitude, and resolves/applies
// PlanetCameraPose through the continuous clip-plane policy.
class PlanetOrbitController {
public:
    void SetTarget(const PlanetDefinition& definition, const PlanetReferenceFrame& frame);
    void Clear();
    bool HasTarget() const { return hasTarget_; }

    bool SetCoordinates(const PlanetViewCoordinates& coordinates);
    const PlanetViewCoordinates& Coordinates() const { return coordinates_; }
    void Orbit(float deltaHeadingDegrees, float deltaPitchDegrees);
    bool Zoom(double steps);
    bool Resolve(PlanetCameraPose& out,
                 const PlanetCameraClipSettings& clip = {}) const;
    bool Apply(Camera& camera, PlanetCameraPose* out = nullptr,
               const PlanetCameraClipSettings& clip = {}) const;

private:
    double MinAltitude() const;
    double MaxAltitude() const;
    PlanetDefinition definition_;
    PlanetReferenceFrame frame_;
    PlanetViewCoordinates coordinates_;
    bool hasTarget_ = false;
};

} // namespace Crescendo

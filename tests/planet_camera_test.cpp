#include <crescendo/Camera.hpp>
#include <crescendo/PlanetCamera.hpp>
#include <crescendo/PlanetDensity.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

using namespace Crescendo;

namespace {
void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

PlanetDefinition TestPlanet() {
    PlanetDefinition definition;
    definition.id = PlanetAllocateId();
    definition.seed = 17;
    definition.radius = 6371000.0f;
    definition.amplitude = 12000.0f;
    definition.frequency = 0.00001f;
    definition.octaves = 3;
    return definition;
}

void CheckResolveAndClipContinuity() {
    const PlanetDefinition definition = TestPlanet();
    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {1000000000.25, -2000000000.5, 3000000000.75}, {12.0f, -34.0f, 56.0f},
        {1.0f, 1.0f, 1.0f});
    const glm::dvec3 direction = glm::normalize(glm::dvec3(0.3, -0.5, 0.8));
    const PlanetDensityField field(definition);
    const double surfaceRadius = field.SurfaceRadiusAt(direction);

    PlanetViewCoordinates surfaceView;
    surfaceView.localDirection = direction;
    surfaceView.altitude = 2.0;
    surfaceView.headingDegrees = 25.0f;
    surfaceView.pitchDegrees = -10.0f;
    PlanetCameraPose surface;
    Require(ResolvePlanetCameraPose(definition, frame, surfaceView, surface) && surface.valid,
            "surface planet camera pose resolution failed");
    const glm::dvec3 expectedLocal = direction * (surfaceRadius + surfaceView.altitude);
    const glm::dvec3 expectedWorld = frame.ToWorld(expectedLocal);
    Require(glm::length(surface.localPosition - expectedLocal) < 1e-6,
            "surface camera local position is wrong");
    Require(glm::length(surface.worldPosition - expectedWorld) < 1e-6,
            "surface camera lost double precision at planetary coordinates");
    Require(std::abs(surface.localAltitude - surfaceView.altitude) < 1e-9,
            "surface camera altitude is wrong");
    Require(glm::length(surface.up) > 0.99f && glm::length(surface.up) < 1.01f,
            "surface camera up is not normalized");
    Require(glm::length(surface.forward) > 0.99f && glm::length(surface.forward) < 1.01f,
            "surface camera forward is not normalized");
    Require(std::abs(glm::dot(surface.up, surface.forward)) < 1e-4f,
            "surface camera up is not orthogonal to forward");
    Require(glm::dot(surface.planetUp, glm::vec3(glm::normalize(
            frame.orientation * (frame.scale * direction)))) > 0.999f,
            "surface camera planet-up is not radial");
    Require(std::abs(glm::dot(surface.forward, surface.planetUp) -
            std::sin(glm::radians(surfaceView.pitchDegrees))) < 1e-4f,
            "surface camera pitch is wrong");
    Require(surface.nearClip >= 0.3f && surface.farClip >= 100000.0f &&
            surface.farClip <= 50000000.0f, "surface camera clip range is invalid");

    PlanetViewCoordinates orbitView = surfaceView;
    orbitView.altitude = static_cast<double>(definition.radius) * 2.0;
    orbitView.headingDegrees = 140.0f;
    orbitView.pitchDegrees = -35.0f;
    PlanetCameraPose orbit;
    Require(ResolvePlanetCameraPose(definition, frame, orbitView, orbit) && orbit.valid,
            "orbit planet camera pose resolution failed");
    Require(glm::length(orbit.localPosition - direction * (surfaceRadius + orbitView.altitude)) < 1e-5,
            "orbit camera local position is wrong");
    Require(orbit.farClip > surface.farClip,
            "orbit camera far clip did not grow with altitude");
    Require(orbit.nearClip > surface.nearClip,
            "orbit camera near clip did not grow with altitude");
    Require(orbit.farClip >= glm::length(orbit.worldPosition - frame.origin),
            "orbit camera far clip does not cover the planet");
    Require(std::abs(glm::length(orbit.worldPosition - frame.origin) -
            (orbitView.altitude + surfaceRadius)) < 1e-4,
            "orbit camera world distance from planet center is wrong");

    Camera camera;
    camera.Position = {123.0, 456.0, 789.0};
    ApplyPlanetCameraPose(orbit, camera);
    Require(camera.Position == orbit.worldPosition,
            "ApplyPlanetCameraPose did not preserve double camera position");
    Require(camera.nearClip == orbit.nearClip && camera.farClip == orbit.farClip,
            "ApplyPlanetCameraPose did not apply clip planes");
    Require(glm::dot(camera.Front, orbit.forward) > 0.999f,
            "ApplyPlanetCameraPose did not align camera forward");
    Require(glm::dot(camera.WorldUp, orbit.up) > 0.999f,
            "ApplyPlanetCameraPose did not apply camera up");

    // World-position refresh preserves local coordinates and clips over large origins.
    const glm::vec3 refreshedForward = glm::normalize(glm::vec3(1.0f, -0.25f, 0.5f));
    const glm::dvec3 refreshedWorld = frame.ToWorld(direction * (surfaceRadius + 750.0));
    PlanetCameraPose refreshed;
    Require(RefreshPlanetCameraPose(definition, frame, refreshedWorld, refreshedForward,
            refreshed), "planet camera pose refresh failed");
    Require(glm::length(refreshed.localPosition -
            direction * (surfaceRadius + 750.0)) < 1e-5,
            "refreshed camera local position is wrong");
    Require(std::abs(refreshed.localAltitude - 750.0) < 1e-4,
            "refreshed camera altitude is wrong");
    Require(glm::dot(refreshed.forward, refreshedForward) > 0.999f,
            "refreshed camera forward changed");
    Require(glm::length(refreshed.up) > 0.99f && glm::length(refreshed.up) < 1.01f,
            "refreshed camera up is invalid");
    Require(!RefreshPlanetCameraPose(definition, frame, frame.origin,
            refreshedForward, refreshed), "center camera refresh unexpectedly succeeded");
    Require(!RefreshPlanetCameraPose(definition, frame, refreshedWorld,
            {0.0f, 0.0f, 0.0f}, refreshed), "zero forward camera refresh unexpectedly succeeded");
}

void CheckSurfaceToOrbitBlendContinuity() {
    const PlanetDefinition definition = TestPlanet();
    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {-4000000.5, 2500000.25, 900000.75}, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f});
    PlanetViewCoordinates surface;
    surface.localDirection = glm::normalize(glm::dvec3(1.0, 0.2, -0.4));
    surface.altitude = 2.0;
    surface.headingDegrees = 350.0f;
    surface.pitchDegrees = -5.0f;
    PlanetViewCoordinates orbit = surface;
    orbit.localDirection = glm::normalize(glm::dvec3(0.7, 0.9, 0.1));
    orbit.altitude = static_cast<double>(definition.radius) * 1.4;
    orbit.headingDegrees = 10.0f;
    orbit.pitchDegrees = -55.0f;

    PlanetCameraPose fromPose;
    PlanetCameraPose toPose;
    Require(ResolvePlanetCameraPose(definition, frame, surface, fromPose),
            "blend start pose failed");
    Require(ResolvePlanetCameraPose(definition, frame, orbit, toPose),
            "blend end pose failed");

    PlanetCameraPose previous;
    for (int step = 0; step <= 32; ++step) {
        const float t = static_cast<float>(step) / 32.0f;
        PlanetCameraPose current;
        Require(BlendPlanetCameraPose(definition, frame, surface, orbit, t, current),
                "surface-to-orbit blend failed");
        Require(current.valid && std::isfinite(current.worldPosition.x) &&
                std::isfinite(current.worldPosition.y) && std::isfinite(current.worldPosition.z),
                "surface-to-orbit blend produced a non-finite pose");
        Require(current.localAltitude + 1e-6 >= surface.altitude &&
                current.localAltitude <= orbit.altitude + 1e-6,
                "blended altitude left the transition range");
        Require(std::isfinite(current.nearClip) && std::isfinite(current.farClip) &&
                current.nearClip > 0.0f && current.farClip > current.nearClip,
                "blended clip planes are invalid");
        if (step == 0) {
            Require(glm::length(current.worldPosition - fromPose.worldPosition) < 1e-6,
                    "blend start does not match the surface pose");
        } else {
            const double stepDistance = glm::length(current.worldPosition - previous.worldPosition);
            Require(std::isfinite(stepDistance) && stepDistance < definition.radius * 0.5,
                    "surface-to-orbit blend has a discontinuity");
        }
        if (step == 32) {
            Require(glm::length(current.worldPosition - toPose.worldPosition) < 1e-6,
                    "blend end does not match the orbit pose");
        }
        previous = current;
    }

    // Shortest heading path: 350 -> 10 degrees crosses 0 rather than rotating backwards.
    PlanetCameraPose midpoint;
    Require(BlendPlanetCameraPose(definition, frame, surface, orbit, 0.5f, midpoint),
            "blend midpoint failed");
    const glm::dvec3 expectedDirection = glm::normalize(surface.localDirection + orbit.localDirection);
    Require(glm::dot(expectedDirection, midpoint.localDirection) > 0.99,
            "blend direction interpolation is wrong");
    Require(std::abs(midpoint.localAltitude - (surface.altitude + orbit.altitude) * 0.5) < 1e-4,
            "blend altitude interpolation is not linear");
    Require(!BlendPlanetCameraPose(definition, frame, surface, orbit,
            std::numeric_limits<float>::quiet_NaN(), midpoint),
            "blend accepted a non-finite t");
    PlanetViewCoordinates invalid = surface;
    invalid.altitude = -1.0;
    PlanetCameraPose invalidPose;
    Require(!ResolvePlanetCameraPose(definition, frame, invalid, invalidPose),
            "negative camera altitude unexpectedly resolved");
}

void CheckPlanetOrbitController() {
    const PlanetDefinition definition = TestPlanet();
    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {500000.0, -300000.0, 200000.0}, {15.0f, -25.0f, 35.0f}, {1.0f, 1.0f, 1.0f});
    PlanetOrbitController controller;
    PlanetCameraPose pose;
    Require(!controller.HasTarget() && !controller.Resolve(pose) && !controller.Zoom(1.0),
            "empty orbit controller unexpectedly resolved or zoomed");
    PlanetDefinition invalid = definition;
    invalid.id = InvalidPlanetId;
    controller.SetTarget(invalid, frame);
    Require(!controller.HasTarget(), "invalid planet orbit target was accepted");

    controller.SetTarget(definition, frame);
    Require(controller.HasTarget(), "orbit controller did not accept valid target");
    PlanetViewCoordinates view;
    view.localDirection = glm::normalize(glm::dvec3(0.25, -0.5, 0.75));
    view.altitude = 2.0;
    view.headingDegrees = 170.0f;
    view.pitchDegrees = -10.0f;
    Require(controller.SetCoordinates(view), "orbit controller rejected valid coordinates");
    PlanetViewCoordinates invalidView = view;
    invalidView.localDirection = {0.0, 0.0, 0.0};
    Require(!controller.SetCoordinates(invalidView),
            "orbit controller accepted a zero direction");
    controller.Orbit(30.0f, 140.0f);
    Require(std::abs(controller.Coordinates().headingDegrees + 160.0f) < 1e-4f &&
            controller.Coordinates().pitchDegrees == 89.0f,
            "orbit controller did not wrap heading or clamp pitch");
    const double priorAltitude = controller.Coordinates().altitude;
    Require(controller.Zoom(1.0) && controller.Coordinates().altitude < priorAltitude &&
            controller.Coordinates().altitude > 0.0,
            "orbit controller zoom-in did not reduce altitude");
    Require(controller.Zoom(-1.0) &&
            std::abs(controller.Coordinates().altitude - priorAltitude) < 1e-5,
            "orbit controller zoom-out did not restore altitude");
    Require(controller.Zoom(-1000.0) && std::isfinite(controller.Coordinates().altitude) &&
            controller.Zoom(1000.0) && controller.Coordinates().altitude > 0.0,
            "orbit controller extreme zoom produced invalid altitude");

    Camera camera;
    Require(controller.Apply(camera, &pose) && pose.valid &&
            camera.Position == pose.worldPosition && camera.farClip == pose.farClip,
            "orbit controller did not apply resolved camera pose");
    const PlanetViewCoordinates preserved = controller.Coordinates();
    PlanetReferenceFrame movedFrame = frame;
    movedFrame.origin += glm::dvec3(100.0, 0.0, 0.0);
    controller.SetTarget(definition, movedFrame);
    Require(controller.Coordinates().localDirection == preserved.localDirection &&
            std::abs(controller.Coordinates().altitude - preserved.altitude) < 1e-9,
            "orbit target refresh reset the authored view coordinates");
    controller.Clear();
    Require(!controller.HasTarget() && !controller.Resolve(pose),
            "orbit controller clear did not drop target");
}

} // namespace

int main() {
    try {
        CheckResolveAndClipContinuity();
        CheckSurfaceToOrbitBlendContinuity();
        CheckPlanetOrbitController();
        std::cout << "planet camera continuity tests passed\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "planet camera continuity tests failed: " << exception.what() << "\n";
        return 1;
    }
}

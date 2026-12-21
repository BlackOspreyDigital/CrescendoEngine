#pragma once

#include <crescendo/Camera.hpp>
#include <crescendo/PhysicsServer.hpp>
#include <crescendo/Scene.hpp>
#include <glm/glm.hpp>
#include <vector>

struct ImDrawList;

namespace Crescendo { class IRenderer; }

namespace GameTemplate {

class RtsController {
public:
    struct Settings {
        float cameraMoveSpeed = 18.0f;
        float zoomSpeed = 2.5f;
        float minZoom = 10.0f;
        float maxZoom = 42.0f;
        float cameraPitchDegrees = 55.0f;
        float unitMoveSpeed = 5.5f;
        float selectionDragThreshold = 5.0f;
    };

    Settings settings;

    bool Initialize(Crescendo::Scene& scene,
                    Crescendo::PhysicsServer& physics,
                    Crescendo::IRenderer& renderer,
                    Crescendo::Camera& camera,
                    glm::vec3 spawn,
                    int cubeMesh);
    void Update(Crescendo::PhysicsServer& physics, Crescendo::Camera& camera, float delta);
    void Shutdown();
    void DrawViewportOverlay(glm::vec2 position, glm::vec2 size, ImDrawList& drawList);

private:
    struct Unit {
        Crescendo::CBaseEntity* entity = nullptr;
        JPH::BodyID body;
        glm::vec3 baseColor{1.0f};
        bool selected = false;
        bool moving = false;
        glm::dvec3 target{};
    };

    void UpdateCamera(Crescendo::Camera& camera) const;
    bool ProjectToScreen(const Crescendo::Camera& camera, const glm::vec3& world, glm::vec2& screen) const;
    bool ScreenToGround(const Crescendo::Camera& camera, const glm::vec2& screen, glm::dvec3& point) const;

    std::vector<Unit> units_;
    glm::dvec3 focus_{0.0, 0.0, 0.0};
    float zoom_ = 24.0f;
    glm::vec2 viewportPosition_{0.0f, 0.0f};
    glm::vec2 viewportSize_{0.0f, 0.0f};
    bool leftWasDown_ = false;
    bool rightWasDown_ = false;
    bool dragging_ = false;
    glm::vec2 dragStart_{0.0f, 0.0f};
    glm::vec2 dragCurrent_{0.0f, 0.0f};
};

} // namespace GameTemplate

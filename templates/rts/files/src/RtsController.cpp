#include "RtsController.hpp"
#include "SceneSupport.hpp"

#include <crescendo/Input.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <limits>

namespace GameTemplate {
namespace {
glm::vec2 ViewportMouse() {
    return {static_cast<float>(Crescendo::Input::mouseX), static_cast<float>(Crescendo::Input::mouseY)};
}
}

bool RtsController::Initialize(Crescendo::Scene& scene,
                               Crescendo::PhysicsServer& physics,
                               Crescendo::IRenderer& renderer,
                               Crescendo::Camera& camera,
                               glm::vec3 spawn,
                               int cubeMesh) {
    if (!physics.physicsSystem || !physics.bodyInterface) return false;

    AddArena(scene, renderer, physics, cubeMesh, 30.0f);
    AddBox(scene, renderer, &physics, cubeMesh, "Obstacle_A", {8.0f, 5.0f, 1.0f},
           {3.0f, 4.0f, 2.0f}, {0.50f, 0.35f, 0.24f}, false);
    AddBox(scene, renderer, &physics, cubeMesh, "Obstacle_B", {-9.0f, 6.0f, 1.0f},
           {4.0f, 3.0f, 2.0f}, {0.25f, 0.45f, 0.58f}, false);
    AddBox(scene, renderer, &physics, cubeMesh, "Obstacle_C", {1.0f, -9.0f, 1.0f},
           {5.0f, 2.0f, 2.0f}, {0.35f, 0.52f, 0.30f}, false);

    const glm::vec3 base(spawn.x, spawn.y, 0.55f);
    const glm::vec3 offsets[] = {
        {0.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f}, {-2.0f, 0.0f, 0.0f},
        {0.0f, 2.0f, 0.0f}, {0.0f, -2.0f, 0.0f}
    };
    const glm::vec3 colors[] = {
        {0.22f, 0.62f, 0.82f}, {0.30f, 0.74f, 0.58f}, {0.74f, 0.56f, 0.26f},
        {0.64f, 0.34f, 0.66f}, {0.72f, 0.38f, 0.38f}
    };
    units_.clear();
    for (int i = 0; i < 5; ++i) {
        const glm::vec3 position = base + offsets[i];
        Crescendo::CBaseEntity* entity = AddBox(scene, renderer, &physics, cubeMesh,
                                                "RTS_Unit", position, {1.0f, 1.0f, 1.0f},
                                                colors[i], true);
        Unit unit;
        unit.entity = entity;
        unit.body = FindBody(physics, entity->index);
        unit.baseColor = colors[i];
        if (unit.body.IsInvalid()) return false;
        units_.push_back(unit);
    }

    focus_ = glm::dvec3(spawn.x, spawn.y, 0.0);
    zoom_ = 24.0f;
    dragging_ = false;
    leftWasDown_ = false;
    rightWasDown_ = false;
    UpdateCamera(camera);
    return true;
}

void RtsController::UpdateCamera(Crescendo::Camera& camera) const {
    const float pitchRadians = glm::radians(std::clamp(settings.cameraPitchDegrees, 20.0f, 80.0f));
    const glm::dvec3 offset(0.0, -std::cos(pitchRadians) * zoom_, std::sin(pitchRadians) * zoom_);
    camera.Position = focus_ + offset;
    camera.LookAt(focus_);
}

bool RtsController::ProjectToScreen(const Crescendo::Camera& camera, const glm::vec3& world,
                                    glm::vec2& screen) const {
    if (viewportSize_.x <= 0.0f || viewportSize_.y <= 0.0f) return false;
    const float aspect = viewportSize_.x / viewportSize_.y;
    const glm::mat4 projection = glm::perspective(glm::radians(camera.fov), aspect, 0.1f, 1000.0f);
    const glm::vec4 clip = projection * camera.GetViewMatrix() *
                          glm::vec4(world - glm::vec3(camera.Position), 1.0f);
    if (clip.w <= 0.0001f) return false;
    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
    screen.x = viewportPosition_.x + (ndc.x * 0.5f + 0.5f) * viewportSize_.x;
    screen.y = viewportPosition_.y + (1.0f - (ndc.y * 0.5f + 0.5f)) * viewportSize_.y;
    return true;
}

bool RtsController::ScreenToGround(const Crescendo::Camera& camera, const glm::vec2& screen,
                                   glm::dvec3& point) const {
    if (viewportSize_.x <= 0.0f || viewportSize_.y <= 0.0f) return false;
    const glm::vec2 local = screen - viewportPosition_;
    if (local.x < 0.0f || local.y < 0.0f || local.x > viewportSize_.x || local.y > viewportSize_.y) return false;
    const float ndcX = (local.x / viewportSize_.x) * 2.0f - 1.0f;
    const float ndcY = 1.0f - (local.y / viewportSize_.y) * 2.0f;
    const float aspect = viewportSize_.x / viewportSize_.y;
    const float tanHalfFov = std::tan(glm::radians(camera.fov) * 0.5f);
    const glm::vec3 direction = glm::normalize(camera.Front +
                                               camera.Right * (ndcX * tanHalfFov * aspect) +
                                               camera.Up * (ndcY * tanHalfFov));
    if (std::abs(direction.z) < 0.0001f) return false;
    const double t = -camera.Position.z / static_cast<double>(direction.z);
    if (t <= 0.0) return false;
    point = camera.Position + glm::dvec3(direction) * t;
    return true;
}

void RtsController::Update(Crescendo::PhysicsServer& physics, Crescendo::Camera& camera, float delta) {
    if (!physics.physicsSystem || !physics.bodyInterface || units_.empty()) return;
    const float step = std::max(0.0f, delta);

    const float forwardInput = (Crescendo::Input::IsKeyDown(SDL_SCANCODE_W) ? 1.0f : 0.0f) -
                               (Crescendo::Input::IsKeyDown(SDL_SCANCODE_S) ? 1.0f : 0.0f);
    const float rightInput = (Crescendo::Input::IsKeyDown(SDL_SCANCODE_D) ? 1.0f : 0.0f) -
                             (Crescendo::Input::IsKeyDown(SDL_SCANCODE_A) ? 1.0f : 0.0f);
    focus_.x = std::clamp(focus_.x + static_cast<double>(rightInput * settings.cameraMoveSpeed * step), -28.0, 28.0);
    focus_.y = std::clamp(focus_.y + static_cast<double>(forwardInput * settings.cameraMoveSpeed * step), -28.0, 28.0);
    zoom_ = std::clamp(zoom_ - static_cast<float>(Crescendo::Input::scrollY) * settings.zoomSpeed,
                       settings.minZoom, settings.maxZoom);
    UpdateCamera(camera);

    const glm::vec2 mouse = ViewportMouse();
    const bool inside = viewportSize_.x > 0.0f && viewportSize_.y > 0.0f &&
                        mouse.x >= viewportPosition_.x && mouse.y >= viewportPosition_.y &&
                        mouse.x <= viewportPosition_.x + viewportSize_.x &&
                        mouse.y <= viewportPosition_.y + viewportSize_.y;
    const bool leftDown = Crescendo::Input::IsMouseButtonDown(SDL_BUTTON_LEFT);
    const bool rightDown = Crescendo::Input::IsMouseButtonDown(SDL_BUTTON_RIGHT);

    if (leftDown && !leftWasDown_ && inside) {
        dragging_ = true;
        dragStart_ = mouse;
        dragCurrent_ = mouse;
    }
    if (leftDown && dragging_) {
        dragCurrent_ = mouse;
    }
    if (!leftDown && leftWasDown_ && dragging_) {
        dragging_ = false;
        const glm::vec2 dragSize = glm::abs(dragCurrent_ - dragStart_);
        if (std::max(dragSize.x, dragSize.y) > settings.selectionDragThreshold) {
            const float minX = std::min(dragStart_.x, dragCurrent_.x);
            const float maxX = std::max(dragStart_.x, dragCurrent_.x);
            const float minY = std::min(dragStart_.y, dragCurrent_.y);
            const float maxY = std::max(dragStart_.y, dragCurrent_.y);
            for (Unit& unit : units_) {
                glm::vec2 projected;
                const glm::vec3 world = BodyPosition(physics, unit.body);
                unit.selected = ProjectToScreen(camera, world, projected) &&
                                projected.x >= minX && projected.x <= maxX &&
                                projected.y >= minY && projected.y <= maxY;
            }
        } else {
            Unit* closest = nullptr;
            float closestDistance = 22.0f;
            for (Unit& unit : units_) {
                glm::vec2 projected;
                const glm::vec3 world = BodyPosition(physics, unit.body);
                if (!ProjectToScreen(camera, world, projected)) continue;
                const float distance = glm::length(projected - dragStart_);
                if (distance < closestDistance) {
                    closestDistance = distance;
                    closest = &unit;
                }
            }
            for (Unit& unit : units_) unit.selected = (&unit == closest);
        }
    }

    if (rightDown && !rightWasDown_ && inside) {
        glm::dvec3 groundPoint;
        if (ScreenToGround(camera, mouse, groundPoint)) {
            int selectedIndex = 0;
            const int columns = std::max(1, static_cast<int>(std::ceil(std::sqrt(
                static_cast<double>(std::count_if(units_.begin(), units_.end(),
                                                  [](const Unit& unit) { return unit.selected; }))))));
            for (Unit& unit : units_) {
                if (!unit.selected) continue;
                const int row = selectedIndex / columns;
                const int column = selectedIndex % columns;
                unit.target = groundPoint + glm::dvec3((column - (columns - 1) * 0.5) * 1.5,
                                                       (row - 0.0) * 1.5, 0.0);
                unit.moving = true;
                ++selectedIndex;
            }
        }
    }

    for (Unit& unit : units_) {
        if (unit.entity) {
            unit.entity->albedoColor = unit.selected ? glm::vec3(1.0f, 0.82f, 0.24f) : unit.baseColor;
        }
        if (unit.body.IsInvalid()) continue;
        const glm::vec3 position = BodyPosition(physics, unit.body);
        glm::vec3 horizontal(0.0f);
        if (unit.moving) {
            const glm::dvec2 delta(unit.target.x - position.x, unit.target.y - position.y);
            const double distance = glm::length(delta);
            if (distance > 0.12) {
                horizontal = glm::vec3(static_cast<float>(delta.x / distance),
                                       static_cast<float>(delta.y / distance), 0.0f) * settings.unitMoveSpeed;
            } else {
                unit.moving = false;
            }
        }
        DriveBody(physics, unit.body, horizontal, 0.0f, true, true);
    }

    leftWasDown_ = leftDown;
    rightWasDown_ = rightDown;
}

void RtsController::Shutdown() {
    units_.clear();
    dragging_ = false;
    viewportSize_ = glm::vec2(0.0f);
}

void RtsController::DrawViewportOverlay(glm::vec2 position, glm::vec2 size, ImDrawList& drawList) {
    viewportPosition_ = position;
    viewportSize_ = size;
    if (size.x <= 0.0f || size.y <= 0.0f) return;
    if (dragging_) {
        const ImVec2 a(dragStart_.x, dragStart_.y);
        const ImVec2 b(dragCurrent_.x, dragCurrent_.y);
        drawList.AddRectFilled(a, b, IM_COL32(80, 190, 220, 40));
        drawList.AddRect(a, b, IM_COL32(120, 220, 240, 220));
    }
    const ImU32 color = IM_COL32(230, 240, 245, 220);
    drawList.AddText(ImVec2(position.x + 16.0f, position.y + 16.0f), color,
                     "LMB click/drag select | RMB move selected | WASD pan | Wheel zoom");
}

} // namespace GameTemplate

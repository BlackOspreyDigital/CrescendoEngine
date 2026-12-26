#include "servers/interface/EditorUI.hpp"
#include "scene/Scene.hpp"
#include "scene/TerrainRoadGrade.hpp"
#include "scene/components/RoadSplineComponent.hpp"
#include "scene/components/TerrainComponent.hpp"
#include "include/portable-file-dialogs.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace Crescendo {
namespace {
    bool roadNumber(const char* label, double& value, const char*& error) {
        char text[48];
        std::snprintf(text, sizeof(text), "%.3f", value);
        if (!ImGui::InputText(label, text, sizeof(text), ImGuiInputTextFlags_EnterReturnsTrue |
                                                        ImGuiInputTextFlags_CharsScientific)) return false;
        char* end = nullptr;
        const double parsed = std::strtod(text, &end);
        if (end == text || *end || !std::isfinite(parsed)) {
            error = "Enter a valid number.";
            return false;
        }
        value = parsed;
        return true;
    }

    void roadField(const char* label) {
        ImGui::TextDisabled("%s", label);
        ImGui::SetNextItemWidth(-1.0f);
    }

    void sameLineIfRoom(const char* label) {
        const float nextWidth = ImGui::CalcTextSize(label).x + 2 * ImGui::GetStyle().FramePadding.x;
        if (ImGui::GetContentRegionAvail().x >= ImGui::GetItemRectMax().x - ImGui::GetCursorScreenPos().x +
            ImGui::GetStyle().ItemSpacing.x + nextWidth) ImGui::SameLine();
    }

    bool sameRoadSettings(const RoadSplineSettings& a, const RoadSplineSettings& b) {
        return a.width == b.width && a.metersPerTile == b.metersPerTile && a.asphalt == b.asphalt &&
            a.edgeLines == b.edgeLines && a.cornerCurbs == b.cornerCurbs && a.closedLoop == b.closedLoop &&
            a.startFinish == b.startFinish && a.turnBarriers == b.turnBarriers &&
            a.turnBarrierOffset == b.turnBarrierOffset && a.lights == b.lights &&
            a.points.size() == b.points.size() &&
            std::equal(a.points.begin(), a.points.end(), b.points.begin(), [](const auto& x, const auto& y) {
                return x.position == y.position && x.bankDegrees == y.bankDegrees;
            });
    }

    int clampedRoadPoint(int index, const RoadSplineSettings& settings) {
        return std::min(index, static_cast<int>(settings.points.size()) - 1);
    }

    float pixelDistance2(ImVec2 a, ImVec2 b) {
        const float x = a.x - b.x, y = a.y - b.y;
        return x * x + y * y;
    }
}

void EditorUI::SelectRoad(RoadSplineComponent* road) {
    if (selectedRoad == road) return;
    selectedRoad = road;
    selectedRoadPoint = -1;
    roadTool = RoadTool::Select;
    roadDragging = false;
    roadError = nullptr;
    gradeError = nullptr;
}

RoadSplineComponent* EditorUI::FindHistoryRoad(const CBaseEntity* target) const {
    if (!historyScene) return nullptr;
    const auto& entities = historyScene->entities;
    const auto found = std::find(entities.begin(), entities.end(), target);
    return found == entities.end() ? nullptr : (*found)->GetComponent<RoadSplineComponent>();
}

void EditorUI::CommitRoad(RoadSplineComponent& road, RoadSplineSettings next, int nextPoint) {
    if (sameRoadSettings(road.Settings(), next)) {
        roadError = nullptr;
        return;
    }
    auto before = road.Settings();
    roadError = road.Commit(std::move(next));
    if (!roadError) RecordRoadChange(road, std::move(before), nextPoint);
}

void EditorUI::RecordRoadChange(RoadSplineComponent& road, RoadSplineSettings before, int nextPoint) {
    auto* target = road.owner;
    const int beforePoint = selectedRoadPoint;
    selectedRoadPoint = clampedRoadPoint(nextPoint, road.Settings());
    roadDragging = false;

    editHistory.RecordApplied(target,
        [this, target, before = std::move(before), after = road.Settings(),
         beforePoint, afterPoint = selectedRoadPoint](EditorCommandHistory::Direction direction) {
            auto* road = FindHistoryRoad(target);
            if (!road) return false;
            const bool undo = direction == EditorCommandHistory::Direction::Undo;
            const char* error = road->Commit(undo ? before : after);
            if (selectedRoad == road) {
                roadError = error;
                if (!error) selectedRoadPoint = clampedRoadPoint(undo ? beforePoint : afterPoint, road->Settings());
            }
            if (!error) roadDragging = false;
            return error == nullptr;
        });
}

void EditorUI::DeleteRoadPoint(RoadSplineComponent& road) {
    if (selectedRoadPoint < 0) return;
    auto next = road.Settings();
    next.points.erase(next.points.begin() + selectedRoadPoint);
    if (next.points.size() < 3) next.closedLoop = false;
    CommitRoad(road, std::move(next), selectedRoadPoint);
}

void EditorUI::DrawRoadViewport(RoadSplineComponent& road, const Scene& scene, const Camera& camera,
                                ImVec2 pos, ImVec2 size) {
    const ViewportProjection view(camera, pos, size);
    auto* draw = ImGui::GetWindowDrawList();
    const auto& io = ImGui::GetIO();
    const auto mouse = io.MousePos;
    const auto end = ImVec2(pos.x + size.x, pos.y + size.y);
    const bool hovered = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(pos, end) &&
        !ImGui::IsMouseDown(ImGuiMouseButton_Right);
    const auto mode = io.KeyShift ? RoadTool::Place : io.KeyCtrl ? RoadTool::Insert : roadTool;
    int hoveredPoint = -1;
    float nearestPoint = 11.0f * 11.0f;
    draw->PushClipRect(pos, end, true);
    const auto& samples = road.Samples();
    size_t insertAfter = 0;
    RoadSplinePoint insertion{};
    float nearestSegment = 22.0f * 22.0f;
    bool canInsert = false;
    if (!samples.empty()) {
        auto previous = view.project(samples.front().center);
        for (size_t i = 1; i < samples.size(); ++i) {
            const auto current = view.project(samples[i].center);
            if (previous && current) {
                const auto a = previous->pixel, b = current->pixel;
                draw->AddLine(a, b, IM_COL32(105, 214, 201, 211), 1.5f);
                if (hovered && mode == RoadTool::Insert) {
                    const float x = b.x - a.x, y = b.y - a.y;
                    const float len2 = x * x + y * y;
                    if (len2 > 1e-6f) {
                        const float u = std::clamp(((mouse.x - a.x) * x + (mouse.y - a.y) * y) / len2, 0.0f, 1.0f);
                        const float d = pixelDistance2(mouse, ImVec2(a.x + u * x, a.y + u * y));
                        if (d < nearestSegment) {
                            nearestSegment = d;
                            const double t = u * previous->depth / ((1.0f - u) * current->depth + u * previous->depth);
                            insertion.position = glm::mix(samples[i - 1].center, samples[i].center, t);
                            insertion.bankDegrees = glm::degrees(std::asin(glm::mix(samples[i - 1].right.z, samples[i].right.z, t)));
                            insertAfter = samples[i].segment;
                            canInsert = true;
                        }
                    }
                }
            }
            previous = current;
        }
    }
    const auto& points = road.Settings().points;
    if (!samples.empty() && selectedRoadPoint >= 0 && !roadDragging) {
        const auto& section = selectedRoadPoint == 0 ? samples.front() : *std::prev(std::upper_bound(
            samples.begin(), samples.end(), static_cast<size_t>(selectedRoadPoint - 1),
            [](size_t interval, const RoadSample& sample) { return interval < sample.segment; }));
        const auto offset = section.right * (0.5 * road.Settings().width);
        const auto left = view.project(section.center - offset);
        const auto right = view.project(section.center + offset);
        if (left && right) {
            const auto tint = IM_COL32(255, 190, 84, 220);
            draw->AddLine(left->pixel, right->pixel, tint, 2.0f);
            if (offset.z != 0.0) {
                const auto high = offset.z > 0.0 ? right->pixel : left->pixel;
                draw->AddCircleFilled(high, 4.0f, tint);
            }
        }
    }
    for (size_t i = 0; i < points.size(); ++i) {
        const bool selected = static_cast<int>(i) == selectedRoadPoint;
        if (const auto p = view.project(roadDragging && selected ? roadDragPoint : points[i].position)) {
            if (hovered && mode == RoadTool::Select) {
                const float dist2 = pixelDistance2(mouse, p->pixel);
                if (dist2 < nearestPoint) { nearestPoint = dist2; hoveredPoint = static_cast<int>(i); }
            }
            draw->AddCircleFilled(p->pixel, selected ? 6.5f : 5.0f,
                                  selected ? IM_COL32(255, 190, 84, 255) : IM_COL32(105, 214, 201, 255));
            draw->AddCircle(p->pixel, selected ? 7.0f : 5.5f, IM_COL32(20, 28, 29, 255));
            char label[24];
            std::snprintf(label, sizeof(label), "%zu", i + 1);
            draw->AddText(ImVec2(p->pixel.x + 9.0f, p->pixel.y - 8.0f), IM_COL32_WHITE, label);
            if (roadDragging && selected) {
                const int count = static_cast<int>(points.size());
                for (int offset : {-1, 1}) {
                    int adjacent = selectedRoadPoint + offset;
                    if (road.Settings().closedLoop) adjacent = (adjacent + count) % count;
                    if (adjacent >= 0 && adjacent < count) {
                        if (const auto neighbor = view.project(points[adjacent].position))
                            draw->AddLine(p->pixel, neighbor->pixel, IM_COL32(255, 190, 84, 220));
                    }
                }
            }
        }
    }
    if (canInsert) {
        if (const auto marker = view.project(insertion.position)) draw->AddCircle(marker->pixel, 8.0f, IM_COL32(255, 190, 84, 255), 0, 2.0f);
    }
    draw->PopClipRect();

    if (roadDragging) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
            roadDragging = false;
        } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            roadDragging = false;
            if (hovered && glm::distance(roadDragPoint, points[selectedRoadPoint].position) > 1e-4) {
                auto next = road.Settings();
                next.points[selectedRoadPoint].position = roadDragPoint;
                CommitRoad(road, std::move(next), selectedRoadPoint);
            }
        } else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            if (const auto hit = view.onPlane(view.ray(mouse), points[selectedRoadPoint].position.z)) roadDragPoint = *hit + roadDragOffset;
        }
        return;
    }
    if (hovered && !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
        DeleteRoadPoint(road);
        return;
    }
    if (!hovered || !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return;
    if (mode == RoadTool::Select) {
        selectedRoadPoint = hoveredPoint;
        if (selectedRoadPoint >= 0) {
            roadDragPoint = points[selectedRoadPoint].position;
            if (const auto hit = view.onPlane(view.ray(mouse), roadDragPoint.z)) {
                roadDragOffset = roadDragPoint - *hit;
                roadDragging = true;
            }
        }
    } else if (mode == RoadTool::Insert) {
        if (!canInsert) return;
        auto next = road.Settings();
        next.points.insert(next.points.begin() + insertAfter + 1, insertion);
        CommitRoad(road, std::move(next), static_cast<int>(insertAfter + 1));
    } else {
        const auto ray = view.ray(mouse);
        auto hit = RoadSplineComponent::TerrainHit(scene, camera.Position, ray * 10000.0);
        if (hit) hit->z += RoadSplineSettings::terrainClearance;
        else hit = view.onPlane(ray, points.empty() ? 0.0 : points.back().position.z);
        if (!hit) { roadError = "Click a surface or look down to place a point on the current grade."; return; }
        auto next = road.Settings();
        const int newPoint = static_cast<int>(next.points.size());
        next.points.push_back({*hit});
        CommitRoad(road, std::move(next), newPoint);
    }
}

void EditorUI::DrawRoadGrade(RoadSplineComponent& road, const Scene& scene) {
    if (!ImGui::CollapsingHeader("Terrain & Shoulders")) return;
    TerrainComponent* first = nullptr;
    TerrainComponent* target = nullptr;
    int count = 0;
    for (auto* entity : scene.entities) {
        if (!entity) continue;
        auto* terrain = entity->GetComponent<TerrainComponent>();
        if (!terrain || terrain->Data().heights.empty()) continue;
        if (!first) first = terrain;
        if (entity == gradeTarget) target = terrain;
        ++count;
    }

    if (!first) {
        ImGui::TextDisabled("A landscape terrain is required.");
        return;
    }
    if (!target) target = first;
    const auto name = [](const CBaseEntity& entity) {
        return entity.targetName.empty() ? "Landscape Terrain" : entity.targetName.c_str();
    };
    if (count > 1) {
        const auto label = [&](const CBaseEntity& entity) {
            return std::string(name(entity)) + " (#" + std::to_string(entity.index) + ")";
        };
        roadField("Landscape");
        if (ImGui::BeginCombo("##Landscape", label(*target->owner).c_str())) {
            for (auto* entity : scene.entities) {
                auto* terrain = entity ? entity->GetComponent<TerrainComponent>() : nullptr;
                if (!terrain || terrain->Data().heights.empty()) continue;
                ImGui::PushID(entity);
                if (ImGui::Selectable(label(*entity).c_str(), terrain == target)) {
                    target = terrain;
                    gradeTarget = entity;
                    gradeError = nullptr;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    } else {
        ImGui::TextWrapped("Landscape: %s", name(*target->owner));
    }
    roadField("Falloff (m)");
    ImGui::DragFloat("##Falloff", &gradeFalloff, 0.1f, 0.1f, 1000.0f, "%.2f",
                     ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::Button("Grade Terrain to Road")) {
        auto before = target->Data();
        gradeError = GradeTerrainToRoad(*target, road, gradeFalloff);
        if (!gradeError && before.heights != target->Data().heights)
            RecordTerrainChange(*target, std::move(before));
    }
    ImGui::SetItemTooltip("Shape the landscape under the road and blend into the shoulders. Does not refit the road.");
    if (ImGui::Button("Paint Road Shoulders")) {
        auto before = target->Data();
        gradeError = PaintTerrainRoadShoulder(*target, road, gradeFalloff);
        if (!gradeError && before.surfaceWeights != target->Data().surfaceWeights)
            RecordTerrainChange(*target, std::move(before));
    }
    ImGui::SetItemTooltip("Paint Dirt beside the road and blend into Grass over the chosen falloff. Does not change heights.");
    if (gradeError) ImGui::TextWrapped("%s", gradeError);
}

void EditorUI::DrawRoadInspector(RoadSplineComponent& road, const Scene& scene, Camera& camera) {
    ImGui::PushID(&road);
    ImGui::TextColored(ImGui::GetStyleColorVec4(ImGuiCol_CheckMark), "ROAD SPLINE");
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%zu points  /  %s", road.Settings().points.size(),
                       road.Settings().closedLoop ? "Closed circuit" : "Open road");
    ImGui::PopStyleColor();
    char name[256];
    std::snprintf(name, sizeof(name), "%s", road.owner->targetName.c_str());
    ImGui::SetNextItemWidth(-1.0f);
    const bool rename = ImGui::InputTextWithHint("##RoadName", "Road name", name, sizeof(name),
                                                 ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SetItemTooltip("Press Enter to apply the name.");
    if (rename && road.owner->targetName != name) {
        auto* target = road.owner;
        auto before = std::exchange(target->targetName, name);
        editHistory.RecordApplied(target,
            [this, target, before = std::move(before), after = target->targetName](EditorCommandHistory::Direction direction) {
                auto* road = FindHistoryRoad(target);
                if (!road) return false;
                road->owner->targetName = direction == EditorCommandHistory::Direction::Undo ? before : after;
                return true;
            });
    }
    ImGui::Spacing();
    const char* modes[] = {"Select / Move", "Place", "Insert"};
    const char* help[] = {"Click to select a point; drag to move it. Shift-click to extend, Ctrl-click to insert.",
                          "Click to add a point at the end of the spline.",
                          "Click a segment to insert a control point."};
    const auto& style = ImGui::GetStyle();
    const float available = ImGui::GetContentRegionAvail().x;
    float modeWidths[IM_ARRAYSIZE(modes)];
    float rowWidth = style.ItemSpacing.x * (IM_ARRAYSIZE(modes) - 1);
    for (int i = 0; i < IM_ARRAYSIZE(modes); ++i) {
        modeWidths[i] = ImGui::CalcTextSize(modes[i]).x + 2 * style.FramePadding.x;
        rowWidth += modeWidths[i];
    }
    if (available >= rowWidth) {
        for (int i = 0; i < IM_ARRAYSIZE(modes); ++i) {
            if (i) ImGui::SameLine();
            const auto mode = static_cast<RoadTool>(i);
            const bool active = roadTool == mode;
            if (active) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_Header));
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
            }
            if (ImGui::Button(modes[i], ImVec2(modeWidths[i] + (available - rowWidth) / IM_ARRAYSIZE(modes), 0)))
                roadTool = mode;
            if (active) ImGui::PopStyleColor(2);
            ImGui::SetItemTooltip("%s", help[i]);
        }
    } else {
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##RoadMode", modes[static_cast<int>(roadTool)])) {
            for (int i = 0; i < IM_ARRAYSIZE(modes); ++i) {
                const auto mode = static_cast<RoadTool>(i);
                if (ImGui::Selectable(modes[i], roadTool == mode)) roadTool = mode;
            }
            ImGui::EndCombo();
        }
    }

    if (ImGui::Button("Fit to Terrain")) {
        auto before = road.Settings();
        roadError = road.FitToTerrain();
        if (!roadError && !sameRoadSettings(before, road.Settings()))
            RecordRoadChange(road, std::move(before), selectedRoadPoint);
    }
    ImGui::SetItemTooltip("Fit point heights to marked terrain, allowing for banked edges and 8 cm of clearance.");
    sameLineIfRoom("Top View");
    if (ImGui::Button("Top View")) {
        glm::dvec3 center = camera.Position;
        double height = 88.0;
        const auto& points = road.Settings().points;
        if (points.empty()) {
            for (const auto* ent : scene.entities) {
                if (ent && ent->roadTerrain) { center = ent->origin; break; }
            }
        } else {
            auto min = points.front().position, max = min;
            for (const auto& point : points) { min = glm::min(min, point.position); max = glm::max(max, point.position); }
            center = (min + max) * 0.5;
            const double aspect = lastViewportSize.x / std::max(1.0f, lastViewportSize.y);
            const double span = std::max((max.x - min.x) / std::max(0.1, aspect), max.y - min.y);
            height = std::max(24.0, span * 0.65 / std::tan(glm::radians(camera.fov) * 0.5)) + (max.z - min.z) * 0.5;
        }
        camera.Position = center + glm::dvec3(0, 0, height);
        camera.SetRotation({-89.99f, 90.0f, 0.0f});
    }
    ImGui::Spacing();
    if (ImGui::CollapsingHeader("Spline Geometry", ImGuiTreeNodeFlags_DefaultOpen)) {
        double width = road.Settings().width;
        roadField("Width (m)");
        if (roadNumber("##Width", width, roadError)) {
            auto next = road.Settings(); next.width = static_cast<float>(width);
            CommitRoad(road, std::move(next), selectedRoadPoint);
        }
        if (selectedRoadPoint < 0) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("Select a point in the viewport.");
            ImGui::PopStyleColor();
        } else {
            ImGui::PushID(selectedRoadPoint);
            ImGui::SeparatorText("Selected Point");
            ImGui::Text("Point %d  /  X, Y, Z (m)", selectedRoadPoint + 1);
            auto point = road.Settings().points[selectedRoadPoint];
            bool moved = false;
            const float coordinateWidth = (ImGui::GetContentRegionAvail().x - 2 * style.ItemSpacing.x) / 3.0f;
            const char* coordinates[]{"##PointX", "##PointY", "##PointZ"};
            const char* axes[]{"X (m)", "Y (m)", "Z (m)"};
            const bool stacked = coordinateWidth < ImGui::CalcTextSize("-100.000").x + 2 * style.FramePadding.x;
            for (int axis = 0; axis < 3; ++axis) {
                if (stacked) roadField(axes[axis]);
                else {
                    if (axis) ImGui::SameLine();
                    ImGui::SetNextItemWidth(coordinateWidth);
                }
                moved |= roadNumber(coordinates[axis], point.position[axis], roadError);
                ImGui::SetItemTooltip("%s", axes[axis]);
            }
            roadField("Bank Angle (deg)");
            moved |= roadNumber("##BankAngle", point.bankDegrees, roadError);
            ImGui::SetItemTooltip("Positive raises the right edge in spline order; negative raises the left edge.");
            if (moved) {
                auto next = road.Settings(); next.points[selectedRoadPoint] = point;
                CommitRoad(road, std::move(next), selectedRoadPoint);
            }
            if (ImGui::Button("Delete Point")) DeleteRoadPoint(road);
            ImGui::PopID();
        }
    }
    if (ImGui::CollapsingHeader("Surface Materials", ImGuiTreeNodeFlags_DefaultOpen)) {
        char asphalt[512];
        std::snprintf(asphalt, sizeof(asphalt), "%s", road.Settings().asphalt.c_str());
        roadField("Asphalt Texture");
        if (ImGui::InputTextWithHint("##AsphaltTexture", "Untextured", asphalt, sizeof(asphalt), ImGuiInputTextFlags_EnterReturnsTrue)) {
            auto next = road.Settings(); next.asphalt = asphalt;
            CommitRoad(road, std::move(next), selectedRoadPoint);
        }
        ImGui::SetItemTooltip("%s", road.Settings().asphalt.c_str());
        double repeat = road.Settings().metersPerTile;
        roadField("Asphalt Tile (m)");
        if (roadNumber("##AsphaltTile", repeat, roadError)) {
            auto next = road.Settings(); next.metersPerTile = static_cast<float>(repeat);
            CommitRoad(road, std::move(next), selectedRoadPoint);
        }
    }
    if (ImGui::CollapsingHeader("Track Features")) {
        const auto checkbox = [&](const char* label, bool RoadSplineSettings::*setting, const char* tooltip) {
            bool value = road.Settings().*setting;
            if (ImGui::Checkbox(label, &value)) {
                auto next = road.Settings();
                next.*setting = value;
                CommitRoad(road, std::move(next), selectedRoadPoint);
            }
            if (tooltip) ImGui::SetItemTooltip("%s", tooltip);
        };
        checkbox("Closed Circuit", &RoadSplineSettings::closedLoop, "Join the last point back to the first (at least three points).");
        checkbox("Start / Finish Line", &RoadSplineSettings::startFinish, "Open roads use separate gates; circuits use one shared gate.");
        checkbox("Painted Edge Lines", &RoadSplineSettings::edgeLines, nullptr);
        checkbox("Corner Curbs", &RoadSplineSettings::cornerCurbs, "Add low red-and-white curbs on the inside of banked turns.");
        checkbox("Turn Barriers", &RoadSplineSettings::turnBarriers, "Add barriers along the outside of turns.");
    }
    if (ImGui::CollapsingHeader("Track Lights", ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto setModel = [&](const char* path) {
            auto next = road.Settings();
            next.lights.model = path;
            CommitRoad(road, std::move(next), selectedRoadPoint);
        };
        const auto& lights = road.Settings().lights;
        char model[512];
        std::snprintf(model, sizeof(model), "%s", lights.model.c_str());
        roadField("Light Model");
        if (ImGui::InputTextWithHint("##LightModel", "Drop a glTF model here", model, sizeof(model),
                                     ImGuiInputTextFlags_EnterReturnsTrue))
            setModel(model);
        if (ImGui::BeginDragDropTarget()) {
            if (const auto* payload = ImGui::AcceptDragDropPayload("ASSET_PATH"))
                setModel(static_cast<const char*>(payload->Data));
            ImGui::EndDragDropTarget();
        }
        if (ImGui::Button(lights.model.empty() ? "Choose Model…" : "Swap Model…")) {
            const auto picked = pfd::open_file("Choose Track Light Model", projectRoot,
                {"glTF Models", "*.glb *.gltf"}).result();
            if (!picked.empty()) setModel(picked.front().c_str());
        }
        if (!lights.model.empty()) {
            sameLineIfRoom("Remove Lights");
            if (ImGui::Button("Remove Lights")) setModel("");
        }
        if (!lights.model.empty()) {
            const auto field = [&](const char* label, const char* id, float RoadLightSettings::*member) {
                double value = road.Settings().lights.*member;
                roadField(label);
                if (roadNumber(id, value, roadError)) {
                    auto next = road.Settings();
                    next.lights.*member = static_cast<float>(value);
                    CommitRoad(road, std::move(next), selectedRoadPoint);
                }
            };
            field("Spacing (m)", "##LightSpacing", &RoadLightSettings::spacing);
            field("Setback From Right Edge (m)", "##LightSetback", &RoadLightSettings::setback);
            field("Emitter Height (m)", "##LightHeight", &RoadLightSettings::height);
            field("Model Yaw Offset (°)", "##LightYaw", &RoadLightSettings::modelYaw);
            field("Light Intensity (0 = model only)", "##LightIntensity", &RoadLightSettings::intensity);
        }
    }
    DrawRoadGrade(road, scene);
    if (roadError) ImGui::TextWrapped("%s", roadError);
    ImGui::PopID();
}
}

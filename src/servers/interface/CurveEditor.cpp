#include "servers/interface/CurveEditor.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace Crescendo {
namespace {

constexpr double kMinGap = 1e-4;

bool Finite(double value) { return std::isfinite(value); }

bool Fail(std::string& error, const std::string& message) {
    error = message;
    return false;
}

} // namespace

const char* CurvePresetName(CurvePreset preset) {
    switch (preset) {
        case CurvePreset::Constant: return "Constant";
        case CurvePreset::Linear: return "Linear";
        case CurvePreset::EaseIn: return "Ease In";
        case CurvePreset::EaseOut: return "Ease Out";
        case CurvePreset::Bell: return "Bell";
    }
    return "Linear";
}

bool ValidateCurve(const std::vector<glm::dvec2>& points, std::string* error) {
    std::string local;
    if (points.size() < 2 || points.size() > 32) {
        local = "curve requires 2 to 32 points";
        if (error) *error = local;
        return false;
    }
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (!Finite(points[i].x) || !Finite(points[i].y) || points[i].x < 0.0 || points[i].x > 1.0 ||
            points[i].y < 0.0 || points[i].y > 1.0) {
            local = "curve point " + std::to_string(i) + " must be finite within [0, 1]";
            if (error) *error = local;
            return false;
        }
        if (i > 0 && !(points[i].x > points[i - 1].x)) {
            local = "curve x values must be strictly increasing";
            if (error) *error = local;
            return false;
        }
    }
    if (points.front().x != 0.0 || points.back().x != 1.0) {
        local = "curve must start at x=0 and end at x=1";
        if (error) *error = local;
        return false;
    }
    if (error) error->clear();
    return true;
}

double EvaluateCurve(const std::vector<glm::dvec2>& points, double t) {
    if (points.empty()) return 0.0;
    t = std::clamp(t, 0.0, 1.0);
    if (t <= points.front().x) return points.front().y;
    if (t >= points.back().x) return points.back().y;
    for (std::size_t i = 1; i < points.size(); ++i) {
        if (t <= points[i].x) {
            const auto& a = points[i - 1];
            const auto& b = points[i];
            const double span = b.x - a.x;
            if (span <= 0.0) return b.y;
            return a.y + (b.y - a.y) * ((t - a.x) / span);
        }
    }
    return points.back().y;
}

bool AddCurvePoint(std::vector<glm::dvec2>& points, double x, double y, std::size_t maxPoints) {
    if (points.size() >= maxPoints || points.size() < 2) return false;
    if (!Finite(x) || !Finite(y)) return false;
    x = std::clamp(x, kMinGap, 1.0 - kMinGap);
    y = std::clamp(y, 0.0, 1.0);
    std::size_t insert = 1;
    while (insert < points.size() && points[insert].x < x) ++insert;
    if (insert == 0 || insert >= points.size()) return false;
    if (x <= points[insert - 1].x + kMinGap || x >= points[insert].x - kMinGap) return false;
    points.insert(points.begin() + static_cast<std::ptrdiff_t>(insert), {x, y});
    return true;
}

bool RemoveCurvePoint(std::vector<glm::dvec2>& points, int index) {
    if (index <= 0 || index + 1 >= static_cast<int>(points.size())) return false;
    if (points.size() <= 2) return false;
    points.erase(points.begin() + index);
    return true;
}

bool MoveCurvePoint(std::vector<glm::dvec2>& points, int index, double x, double y) {
    if (index < 0 || index >= static_cast<int>(points.size())) return false;
    if (!Finite(x) || !Finite(y)) return false;
    y = std::clamp(y, 0.0, 1.0);
    const bool first = index == 0;
    const bool last = index + 1 == static_cast<int>(points.size());
    if (first) x = 0.0;
    else if (last) x = 1.0;
    else {
        const double low = points[static_cast<std::size_t>(index - 1)].x + kMinGap;
        const double high = points[static_cast<std::size_t>(index + 1)].x - kMinGap;
        if (!(high > low)) return false;
        x = std::clamp(x, low, high);
    }
    auto& point = points[static_cast<std::size_t>(index)];
    if (point.x == x && point.y == y) return false;
    point = {x, y};
    return true;
}

void ApplyCurvePreset(std::vector<glm::dvec2>& points, CurvePreset preset, double constantValue, double endValue) {
    constantValue = std::clamp(constantValue, 0.0, 1.0);
    endValue = std::clamp(endValue, 0.0, 1.0);
    switch (preset) {
        case CurvePreset::Constant:
            points = {{0.0, constantValue}, {1.0, constantValue}};
            break;
        case CurvePreset::Linear:
            points = {{0.0, 0.0}, {1.0, endValue}};
            break;
        case CurvePreset::EaseIn:
            points = {{0.0, 0.0}, {0.25, 0.0625}, {0.5, 0.25}, {0.75, 0.5625}, {1.0, endValue}};
            break;
        case CurvePreset::EaseOut:
            points = {{0.0, 0.0}, {0.25, 0.4375}, {0.5, 0.75}, {0.75, 0.9375}, {1.0, endValue}};
            break;
        case CurvePreset::Bell:
            points = {{0.0, 0.0}, {0.25, 0.8}, {0.5, 1.0}, {0.75, 0.8}, {1.0, 0.0}};
            break;
    }
}

bool DrawCurveEditor(const char* id, std::vector<glm::dvec2>& points, CurveEditorState& state,
                     const CurveEditorOptions& options) {
    if (points.size() < 2) points = {{0.0, 0.0}, {1.0, 1.0}};
    bool changed = false;
    ImGui::PushID(id);
    ImGui::BeginGroup();
    const ImVec2 size(std::max(80.0f, options.size.x), std::max(60.0f, options.size.y));
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##CurveCanvas", size,
        ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + size.x, origin.y + size.y);
    draw->AddRectFilled(origin, end, IM_COL32(26, 31, 38, 255));
    draw->AddRect(origin, end, IM_COL32(80, 94, 112, 255));
    for (int i = 1; i < 4; ++i) {
        const float fx = origin.x + size.x * static_cast<float>(i) / 4.0f;
        const float fy = origin.y + size.y * static_cast<float>(i) / 4.0f;
        draw->AddLine(ImVec2(fx, origin.y), ImVec2(fx, end.y), IM_COL32(48, 57, 68, 255));
        draw->AddLine(ImVec2(origin.x, fy), ImVec2(end.x, fy), IM_COL32(48, 57, 68, 255));
    }
    draw->AddLine(ImVec2(origin.x, end.y), ImVec2(end.x, end.y), IM_COL32(110, 125, 145, 220), 1.5f);
    draw->AddLine(ImVec2(origin.x, origin.y), ImVec2(origin.x, end.y), IM_COL32(110, 125, 145, 220), 1.5f);
    draw->AddText(ImVec2(origin.x + 4.0f, origin.y + 2.0f), IM_COL32(150, 162, 176, 220), "1");
    draw->AddText(ImVec2(origin.x + 4.0f, end.y - 16.0f), IM_COL32(150, 162, 176, 220), "0");
    draw->AddText(ImVec2(end.x - 16.0f, end.y - 16.0f), IM_COL32(150, 162, 176, 220), "1");
    if (state.selectedPoint < 0 || state.selectedPoint >= static_cast<int>(points.size())) {
        state.selectedPoint = std::clamp(state.selectedPoint, 0, static_cast<int>(points.size()) - 1);
    }
    const auto toScreen = [&](const glm::dvec2& point) {
        return ImVec2(origin.x + static_cast<float>(point.x) * size.x,
                      origin.y + (1.0f - static_cast<float>(point.y)) * size.y);
    };
    for (std::size_t i = 1; i < points.size(); ++i) {
        draw->AddLine(toScreen(points[i - 1]), toScreen(points[i]), IM_COL32(98, 201, 172, 255), 2.0f);
    }
    for (std::size_t i = 0; i < points.size(); ++i) {
        const bool selected = static_cast<int>(i) == state.selectedPoint;
        const bool dragging = state.dragPoint == static_cast<int>(i);
        draw->AddCircleFilled(toScreen(points[i]), dragging ? 5.5f : (selected ? 5.0f : 4.0f),
                              dragging ? IM_COL32(255, 190, 110, 255)
                                       : (selected ? IM_COL32(247, 197, 110, 255) : IM_COL32(180, 231, 215, 255)));
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const auto findHit = [&]() -> int {
        int best = -1;
        float bestDistance = 11.0f;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const ImVec2 point = toScreen(points[i]);
            const float dx = point.x - mouse.x;
            const float dy = point.y - mouse.y;
            const float distance = dx * dx + dy * dy;
            if (distance < bestDistance) {
                bestDistance = distance;
                best = static_cast<int>(i);
            }
        }
        return best;
    };
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        const int hit = findHit();
        if (hit > 0 && hit + 1 < static_cast<int>(points.size()) && RemoveCurvePoint(points, hit)) {
            state.selectedPoint = std::clamp(hit - 1, 0, static_cast<int>(points.size()) - 1);
            state.dragPoint = -1;
            changed = true;
        }
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const int hit = findHit();
        if (hit >= 0) {
            state.dragPoint = hit;
            state.selectedPoint = hit;
        } else {
            const double x = static_cast<double>(mouse.x - origin.x) / size.x;
            const double y = 1.0 - static_cast<double>(mouse.y - origin.y) / size.y;
            if (AddCurvePoint(points, x, y, options.maxPoints)) {
                int inserted = 1;
                while (inserted < static_cast<int>(points.size()) && points[static_cast<std::size_t>(inserted)].x < x) ++inserted;
                state.selectedPoint = inserted;
                state.dragPoint = inserted;
                changed = true;
            }
        }
    }
    if (state.dragPoint >= 0 && state.dragPoint < static_cast<int>(points.size()) && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const double x = static_cast<double>(mouse.x - origin.x) / size.x;
        const double y = 1.0 - static_cast<double>(mouse.y - origin.y) / size.y;
        if (MoveCurvePoint(points, state.dragPoint, x, y)) changed = true;
    } else {
        state.dragPoint = -1;
    }
    if (active) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::Dummy(ImVec2(0.0f, 2.0f));
    if (options.showPresets) {
        ImGui::SetNextItemWidth(116.0f);
        if (ImGui::BeginCombo("Preset", "Apply...")) {
            for (int i = 0; i < 5; ++i) {
                const auto preset = static_cast<CurvePreset>(i);
                if (ImGui::Selectable(CurvePresetName(preset))) {
                    ApplyCurvePreset(points, preset, points.empty() ? 1.0 : points.back().y,
                                     points.empty() ? 1.0 : points.back().y);
                    state.selectedPoint = static_cast<int>(points.size()) / 2;
                    state.dragPoint = -1;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Add")) {
            const int index = state.selectedPoint >= 0 && state.selectedPoint + 1 < static_cast<int>(points.size())
                ? state.selectedPoint : 0;
            const double x = index >= 0 && index + 1 < static_cast<int>(points.size())
                ? (points[static_cast<std::size_t>(index)].x + points[static_cast<std::size_t>(index + 1)].x) * 0.5 : 0.5;
            const double y = EvaluateCurve(points, x);
            if (AddCurvePoint(points, x, y, options.maxPoints)) {
                int inserted = 1;
                while (inserted < static_cast<int>(points.size()) && points[static_cast<std::size_t>(inserted)].x < x) ++inserted;
                state.selectedPoint = inserted;
                changed = true;
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove")) {
            if (RemoveCurvePoint(points, state.selectedPoint)) {
                state.selectedPoint = std::clamp(state.selectedPoint - 1, 0, static_cast<int>(points.size()) - 1);
                changed = true;
            }
        }
    }
    if (options.showNumeric && state.selectedPoint >= 0 && state.selectedPoint < static_cast<int>(points.size())) {
        auto& point = points[static_cast<std::size_t>(state.selectedPoint)];
        ImGui::Text("Pt %d", state.selectedPoint);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(68.0f);
        double x = point.x;
        ImGui::BeginDisabled(state.selectedPoint == 0 || state.selectedPoint + 1 == static_cast<int>(points.size()));
        if (ImGui::DragScalar("X", ImGuiDataType_Double, &x, 0.01, nullptr, nullptr, "%.3f")) {
            if (MoveCurvePoint(points, state.selectedPoint, x, point.y)) changed = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::SetNextItemWidth(68.0f);
        double y = point.y;
        if (ImGui::DragScalar("Y", ImGuiDataType_Double, &y, 0.01, nullptr, nullptr, "%.3f")) {
            if (MoveCurvePoint(points, state.selectedPoint, point.x, y)) changed = true;
        }
    }
    if (options.showHint && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Click to add, drag points, right-click interior point to remove");
    }
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}

} // namespace Crescendo

#include "servers/interface/GraphCanvas.hpp"

#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <cmath>
#include <cfloat>
#include <cstring>
#include <functional>

namespace Crescendo {
namespace {

constexpr float kNodeWidth = 190.0f;
constexpr float kNodeHeight = 76.0f;
constexpr float kColumnGap = 30.0f;
constexpr float kRowGap = 18.0f;
constexpr float kPortRadius = 5.0f;
constexpr float kLinkGrabRadius = 10.0f;
constexpr float kGridSpacing = 32.0f;
constexpr float kMinZoom = 0.35f;
constexpr float kMaxZoom = 2.4f;

int FindNodeIndex(const GraphCanvasModel& model, std::string_view id) {
    for (std::size_t i = 0; i < model.nodes.size(); ++i) {
        if (model.nodes[i].id == id) return static_cast<int>(i);
    }
    return -1;
}

bool PointInRect(const ImVec2& point, const ImVec2& min, const ImVec2& max) {
    return point.x >= min.x && point.y >= min.y && point.x <= max.x && point.y <= max.y;
}

ImVec2 CanvasToScreen(const ImVec2& canvasOrigin, const GraphCanvasState& state, const ImVec2& position) {
    return ImVec2(canvasOrigin.x + state.pan.x + position.x * state.zoom,
                  canvasOrigin.y + state.pan.y + position.y * state.zoom);
}

ImVec2 NodeScreenPos(const GraphCanvasModel& model, const GraphCanvasState& state,
                     const ImVec2& canvasOrigin, const std::string& id) {
    const auto it = state.positions.find(id);
    if (it == state.positions.end()) return canvasOrigin;
    (void)model;
    return CanvasToScreen(canvasOrigin, state, it->second);
}

ImVec2 NodeScreenSize(const GraphCanvasState& state) {
    return ImVec2(kNodeWidth * state.zoom, kNodeHeight * state.zoom);
}

ImVec2 InputPortCenter(const ImVec2& nodeMin, const ImVec2& nodeSize) {
    return ImVec2(nodeMin.x, nodeMin.y + nodeSize.y * 0.5f);
}

ImVec2 OutputPortCenter(const ImVec2& nodeMin, const ImVec2& nodeSize) {
    return ImVec2(nodeMin.x + nodeSize.x, nodeMin.y + nodeSize.y * 0.5f);
}

void DrawClippedText(ImDrawList* draw, const ImVec2& position, ImU32 color, const char* text,
                     const ImVec2& clipMin, const ImVec2& clipMax, float fontSize) {
    if (!text || !*text) return;
    ImFont* font = ImGui::GetFont();
    const float maxWidth = std::max(0.0f, clipMax.x - clipMin.x);
    const int length = static_cast<int>(std::strlen(text));
    ImVec2 size = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);
    if (size.x > maxWidth) {
        const ImVec2 ellipsisSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, "...");
        int visible = length;
        while (visible > 0) {
            const ImVec2 partial = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text, text + visible);
            if (partial.x + ellipsisSize.x <= maxWidth) break;
            --visible;
        }
        if (visible > 0) {
            const ImVec2 partial = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text, text + visible);
            draw->AddText(font, fontSize, position, color, text, text + visible);
            draw->AddText(font, fontSize, ImVec2(position.x + partial.x, position.y), color, "...");
        }
        return;
    }
    const ImVec4 clip(clipMin.x, clipMin.y, clipMax.x, clipMax.y);
    draw->AddText(font, fontSize, position, color, text, nullptr, 0.0f, &clip);
}

void DrawIcon(ImDrawList* draw, GraphIconKind icon, const ImVec2& center, float size, ImU32 color) {
    const float half = size * 0.5f;
    const ImU32 soft = (color & 0x00ffffffu) | (0x66000000u);
    switch (icon) {
        case GraphIconKind::Tree: {
            draw->AddRectFilled(ImVec2(center.x - size * 0.10f, center.y + size * 0.05f),
                                ImVec2(center.x + size * 0.10f, center.y + half), color);
            draw->AddCircleFilled(ImVec2(center.x, center.y - size * 0.12f), half * 0.72f, color);
            draw->AddCircleFilled(ImVec2(center.x - half * 0.35f, center.y + size * 0.02f), half * 0.42f, color);
            draw->AddCircleFilled(ImVec2(center.x + half * 0.35f, center.y + size * 0.02f), half * 0.42f, color);
            break;
        }
        case GraphIconKind::Trunk: {
            const ImVec2 points[4] = {
                {center.x - size * 0.20f, center.y - half},
                {center.x + size * 0.20f, center.y - half},
                {center.x + size * 0.11f, center.y + half},
                {center.x - size * 0.11f, center.y + half},
            };
            draw->AddConvexPolyFilled(points, 4, color);
            break;
        }
        case GraphIconKind::Root: {
            draw->AddLine(ImVec2(center.x, center.y - half), ImVec2(center.x, center.y + size * 0.05f), color, std::max(1.5f, size * 0.12f));
            draw->AddLine(ImVec2(center.x, center.y + size * 0.02f), ImVec2(center.x - half * 0.75f, center.y + half), color, std::max(1.2f, size * 0.08f));
            draw->AddLine(ImVec2(center.x, center.y + size * 0.02f), ImVec2(center.x + half * 0.75f, center.y + half), color, std::max(1.2f, size * 0.08f));
            draw->AddLine(ImVec2(center.x, center.y + size * 0.18f), ImVec2(center.x - half * 0.35f, center.y + half), color, std::max(1.0f, size * 0.06f));
            break;
        }
        case GraphIconKind::Branch: {
            draw->AddLine(ImVec2(center.x - half * 0.75f, center.y + half * 0.65f),
                          ImVec2(center.x + half * 0.35f, center.y - half * 0.55f), color, std::max(1.8f, size * 0.13f));
            draw->AddLine(ImVec2(center.x - half * 0.12f, center.y + half * 0.05f),
                          ImVec2(center.x + half * 0.75f, center.y + half * 0.25f), color, std::max(1.4f, size * 0.09f));
            draw->AddLine(ImVec2(center.x + half * 0.12f, center.y - half * 0.25f),
                          ImVec2(center.x + half * 0.75f, center.y - half * 0.65f), color, std::max(1.2f, size * 0.08f));
            break;
        }
        case GraphIconKind::Twig: {
            draw->AddLine(ImVec2(center.x - half * 0.65f, center.y + half * 0.70f),
                          ImVec2(center.x + half * 0.25f, center.y - half * 0.45f), color, std::max(1.3f, size * 0.08f));
            draw->AddLine(ImVec2(center.x - half * 0.10f, center.y + half * 0.12f),
                          ImVec2(center.x + half * 0.70f, center.y + half * 0.10f), color, std::max(1.0f, size * 0.06f));
            draw->AddLine(ImVec2(center.x + half * 0.10f, center.y - half * 0.28f),
                          ImVec2(center.x + half * 0.72f, center.y - half * 0.70f), color, std::max(1.0f, size * 0.06f));
            break;
        }
        case GraphIconKind::Foliage: {
            const ImVec2 points[4] = {
                {center.x - half * 0.80f, center.y + half * 0.15f},
                {center.x, center.y - half * 0.85f},
                {center.x + half * 0.80f, center.y - half * 0.15f},
                {center.x, center.y + half * 0.85f},
            };
            draw->AddConvexPolyFilled(points, 4, color);
            draw->AddLine(ImVec2(center.x, center.y - half * 0.60f), ImVec2(center.x, center.y + half * 0.65f), soft, 1.2f);
            break;
        }
        case GraphIconKind::Mesh: {
            draw->AddRect(ImVec2(center.x - half * 0.70f, center.y - half * 0.55f),
                          ImVec2(center.x + half * 0.55f, center.y + half * 0.70f), color, 2.0f, 0, std::max(1.2f, size * 0.07f));
            draw->AddLine(ImVec2(center.x - half * 0.70f, center.y - half * 0.55f),
                          ImVec2(center.x - half * 0.30f, center.y - half * 0.85f), color, std::max(1.2f, size * 0.07f));
            draw->AddLine(ImVec2(center.x + half * 0.55f, center.y - half * 0.55f),
                          ImVec2(center.x + half * 0.85f, center.y - half * 0.85f), color, std::max(1.2f, size * 0.07f));
            draw->AddLine(ImVec2(center.x - half * 0.30f, center.y - half * 0.85f),
                          ImVec2(center.x + half * 0.85f, center.y - half * 0.85f), color, std::max(1.2f, size * 0.07f));
            draw->AddLine(ImVec2(center.x + half * 0.85f, center.y - half * 0.85f),
                          ImVec2(center.x + half * 0.85f, center.y + half * 0.35f), color, std::max(1.2f, size * 0.07f));
            break;
        }
        case GraphIconKind::GroundClump: {
            const float stroke = std::max(1.2f, size * 0.10f);
            for (int i = -2; i <= 2; ++i) {
                const float baseX = center.x + static_cast<float>(i) * size * 0.16f;
                const float bend = static_cast<float>(i) * size * 0.07f;
                draw->AddLine(ImVec2(baseX, center.y + half * 0.80f),
                              ImVec2(baseX + bend, center.y - half * 0.45f), color, stroke);
            }
            draw->AddLine(ImVec2(center.x - half * 0.85f, center.y + half * 0.80f),
                          ImVec2(center.x + half * 0.85f, center.y + half * 0.80f), soft, std::max(1.0f, stroke * 0.8f));
            break;
        }
        case GraphIconKind::MultiStem: {
            const float stroke = std::max(1.4f, size * 0.11f);
            draw->AddLine(ImVec2(center.x, center.y + half * 0.80f),
                          ImVec2(center.x - half * 0.58f, center.y - half * 0.45f), color, stroke);
            draw->AddLine(ImVec2(center.x, center.y + half * 0.80f),
                          ImVec2(center.x, center.y - half * 0.75f), color, stroke);
            draw->AddLine(ImVec2(center.x, center.y + half * 0.80f),
                          ImVec2(center.x + half * 0.62f, center.y - half * 0.38f), color, stroke);
            draw->AddCircleFilled(ImVec2(center.x - half * 0.30f, center.y - half * 0.42f), size * 0.12f, soft);
            draw->AddCircleFilled(ImVec2(center.x + half * 0.34f, center.y - half * 0.35f), size * 0.12f, soft);
            draw->AddCircleFilled(ImVec2(center.x, center.y - half * 0.70f), size * 0.11f, soft);
            break;
        }
        case GraphIconKind::Generic:
        default:
            draw->AddCircleFilled(center, half * 0.65f, color);
            break;
    }
}

void FrameNodeSet(const GraphCanvasModel& model, GraphCanvasState& state, const ImVec2& canvasSize,
                  const std::set<std::string>* subset) {
    bool any = false;
    ImVec2 min(FLT_MAX, FLT_MAX);
    ImVec2 max(-FLT_MAX, -FLT_MAX);
    for (const auto& node : model.nodes) {
        if (subset && !subset->count(node.id)) continue;
        const auto it = state.positions.find(node.id);
        if (it == state.positions.end()) continue;
        any = true;
        min.x = std::min(min.x, it->second.x);
        min.y = std::min(min.y, it->second.y);
        max.x = std::max(max.x, it->second.x + kNodeWidth);
        max.y = std::max(max.y, it->second.y + kNodeHeight);
    }
    if (!any) return;
    const float width = std::max(1.0f, max.x - min.x);
    const float height = std::max(1.0f, max.y - min.y);
    const float padding = 30.0f;
    const float availW = std::max(64.0f, canvasSize.x - padding * 2.0f);
    const float availH = std::max(64.0f, canvasSize.y - padding * 2.0f);
    const float zoom = std::clamp(std::min(availW / width, availH / height), kMinZoom, 1.5f);
    state.zoomTarget = zoom;
    state.panTarget.x = canvasSize.x * 0.5f - (min.x + max.x) * 0.5f * zoom;
    state.panTarget.y = canvasSize.y * 0.5f - (min.y + max.y) * 0.5f * zoom;
    state.smoothingInitialized = true;
}

} // namespace

ImVec2 GraphCanvas::NodeSize() { return ImVec2(kNodeWidth, kNodeHeight); }

void GraphCanvas::ResetRuntime() {
    linkDragMode_ = LinkDragMode::None;
    linkDragNode_.clear();
    draggingNodes_ = false;
    panning_ = false;
    marqueeActive_ = false;
    marqueeAdditive_ = false;
    marqueeBase_.clear();
    contextNode_.clear();
    contextMenuRequested_ = false;
    renamingId_.clear();
    renameBuffer_.clear();
    renamePopupRequested_ = false;
    renameFocus_ = false;
}

void GraphCanvas::FeedBack(GraphCanvasState& state, std::string message) {
    state.feedback = std::move(message);
    state.feedbackError = true;
    state.feedbackUntil = ImGui::GetTime() + 3.0;
}

void GraphCanvas::AutoLayout(const GraphCanvasModel& model, GraphCanvasState& state) {
    if (model.nodes.empty()) {
        state.positions.clear();
        return;
    }
    std::map<std::string, std::vector<std::string>> children;
    std::set<std::string> hasParent;
    for (const auto& link : model.links) {
        if (FindNodeIndex(model, link.from) < 0 || FindNodeIndex(model, link.to) < 0) continue;
        children[link.from].push_back(link.to);
        hasParent.insert(link.to);
    }
    std::map<std::string, ImVec2> positions;
    std::set<std::string> visiting;
    int nextRow = 0;
    std::function<float(const std::string&, int)> place = [&](const std::string& id, int depth) -> float {
        if (positions.count(id)) return positions[id].y;
        if (!visiting.insert(id).second) return static_cast<float>(nextRow) * (kNodeHeight + kRowGap);
        float firstY = 0.0f;
        float lastY = 0.0f;
        int childCount = 0;
        const auto childIt = children.find(id);
        if (childIt != children.end()) {
            for (const auto& child : childIt->second) {
                if (child == id) continue;
                const float childY = place(child, depth + 1);
                if (childCount == 0) firstY = childY;
                lastY = childY;
                ++childCount;
            }
        }
        float y = 0.0f;
        if (childCount > 0) {
            y = (firstY + lastY) * 0.5f;
        } else {
            y = static_cast<float>(nextRow) * (kNodeHeight + kRowGap);
            ++nextRow;
        }
        positions[id] = ImVec2(depth * (kNodeWidth + kColumnGap), y);
        visiting.erase(id);
        return y;
    };
    for (const auto& node : model.nodes) {
        if (!hasParent.count(node.id)) place(node.id, 0);
    }
    for (const auto& node : model.nodes) {
        if (!positions.count(node.id)) {
            const float y = static_cast<float>(nextRow) * (kNodeHeight + kRowGap);
            ++nextRow;
            positions[node.id] = ImVec2(0.0f, y);
        }
    }
    state.positions = std::move(positions);
    state.panTarget = state.pan;
    state.zoomTarget = state.zoom;
}

void GraphCanvas::EnsurePositions(const GraphCanvasModel& model, GraphCanvasState& state) {
    if (model.nodes.empty()) return;
    bool missing = false;
    for (const auto& node : model.nodes) {
        if (!state.positions.count(node.id)) {
            missing = true;
            break;
        }
    }
    if (!missing) {
        // Drop stale layout entries for deleted groups.
        for (auto it = state.positions.begin(); it != state.positions.end();) {
            if (FindNodeIndex(model, it->first) < 0) it = state.positions.erase(it);
            else ++it;
        }
        return;
    }
    if (state.positions.empty()) {
        AutoLayout(model, state);
        return;
    }
    std::map<std::string, int> siblingRows;
    for (const auto& link : model.links) {
        const int childIndex = FindNodeIndex(model, link.to);
        if (childIndex < 0) continue;
        const auto parentPos = state.positions.find(link.from);
        if (parentPos == state.positions.end()) continue;
        const int row = siblingRows[link.from]++;
        if (!state.positions.count(link.to)) {
            state.positions[link.to] = ImVec2(parentPos->second.x + kNodeWidth + kColumnGap,
                                             parentPos->second.y + static_cast<float>(row) * (kNodeHeight + kRowGap));
        }
    }
    float maxY = 0.0f;
    for (const auto& [id, position] : state.positions) {
        (void)id;
        maxY = std::max(maxY, position.y + kNodeHeight + kRowGap);
    }
    for (const auto& node : model.nodes) {
        if (!state.positions.count(node.id)) {
            state.positions[node.id] = ImVec2(0.0f, maxY);
            maxY += kNodeHeight + kRowGap;
        }
    }
}

void GraphCanvas::FrameAll(const GraphCanvasModel& model, GraphCanvasState& state, const ImVec2& canvasSize) {
    EnsurePositions(model, state);
    FrameNodeSet(model, state, canvasSize, nullptr);
}

void GraphCanvas::FrameSelected(const GraphCanvasModel& model, GraphCanvasState& state, const ImVec2& canvasSize) {
    EnsurePositions(model, state);
    if (state.selection.empty()) {
        FrameNodeSet(model, state, canvasSize, nullptr);
        return;
    }
    FrameNodeSet(model, state, canvasSize, &state.selection);
}

void GraphCanvas::Draw(const GraphCanvasModel& model, GraphCanvasState& state, const GraphCanvasCallbacks& callbacks) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x < 16.0f || avail.y < 16.0f) return;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 end(origin.x + avail.x, origin.y + avail.y);
    state.lastCanvasSize = avail;
    EnsurePositions(model, state);
    if (!state.smoothingInitialized) {
        state.panTarget = state.pan;
        state.zoomTarget = state.zoom;
        state.smoothingInitialized = true;
    }

    ImGui::InvisibleButton("##GraphCanvas", avail,
        ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) || ImGui::IsItemActive();
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    if (state.frameAllRequested) {
        FrameAll(model, state, avail);
        state.frameAllRequested = false;
    }
    if (state.frameSelectedRequested) {
        FrameSelected(model, state, avail);
        state.frameSelectedRequested = false;
    }
    const float dt = std::min(io.DeltaTime, 0.05f);
    const float blend = 1.0f - std::exp(-dt * 18.0f);
    state.pan.x += (state.panTarget.x - state.pan.x) * blend;
    state.pan.y += (state.panTarget.y - state.pan.y) * blend;
    state.zoom += (state.zoomTarget - state.zoom) * blend;
    if (std::fabs(state.panTarget.x - state.pan.x) < 0.05f) state.pan.x = state.panTarget.x;
    if (std::fabs(state.panTarget.y - state.pan.y) < 0.05f) state.pan.y = state.panTarget.y;
    if (std::fabs(state.zoomTarget - state.zoom) < 0.001f) state.zoom = state.zoomTarget;
    state.zoom = std::clamp(state.zoom, kMinZoom, kMaxZoom);

    const auto nodeMin = [&](const std::string& id) {
        return NodeScreenPos(model, state, origin, id);
    };
    const auto nodeSize = NodeScreenSize(state);
    const auto nodeAt = [&](const ImVec2& point, int skipIndex = -1) -> int {
        for (int i = static_cast<int>(model.nodes.size()) - 1; i >= 0; --i) {
            if (i == skipIndex) continue;
            const GraphCanvasNode& node = model.nodes[static_cast<std::size_t>(i)];
            const auto it = state.positions.find(node.id);
            if (it == state.positions.end()) continue;
            const ImVec2 min = nodeMin(node.id);
            const ImVec2 max(min.x + nodeSize.x, min.y + nodeSize.y);
            if (PointInRect(point, min, max)) return i;
            const auto nearPort = [&](const ImVec2& port) {
                const float dx = point.x - port.x;
                const float dy = point.y - port.y;
                return dx * dx + dy * dy <= kLinkGrabRadius * kLinkGrabRadius;
            };
            if ((node.hasInput && nearPort(InputPortCenter(min, nodeSize))) ||
                (node.hasOutput && nearPort(OutputPortCenter(min, nodeSize)))) return i;
        }
        return -1;
    };

    const bool popupOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    const bool overCanvas = hovered || PointInRect(mouse, origin, end);
    const int hoverNodeIndex = overCanvas && !popupOpen ? nodeAt(mouse) : -1;
    const int contextIndex = contextNode_.empty() ? -1 : FindNodeIndex(model, contextNode_);
    const bool linkDragging = linkDragMode_ != LinkDragMode::None;

    if (overCanvas && !popupOpen) {
        if (io.MouseWheel != 0.0f) {
            const float oldZoom = state.zoomTarget;
            const ImVec2 cursorCanvas((mouse.x - origin.x - state.panTarget.x) / oldZoom,
                                      (mouse.y - origin.y - state.panTarget.y) / oldZoom);
            const float newZoom = std::clamp(oldZoom * std::exp(io.MouseWheel * 0.12f), kMinZoom, kMaxZoom);
            state.zoomTarget = newZoom;
            state.panTarget.x = (mouse.x - origin.x) - cursorCanvas.x * newZoom;
            state.panTarget.y = (mouse.y - origin.y) - cursorCanvas.y * newZoom;
            state.smoothingInitialized = true;
        }
        const bool panModifier = ImGui::IsKeyDown(ImGuiKey_Space) || io.KeyAlt;
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ||
            (panModifier && ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
            panning_ = true;
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (hoverNodeIndex >= 0) {
                const GraphCanvasNode& node = model.nodes[static_cast<std::size_t>(hoverNodeIndex)];
                const ImVec2 min = nodeMin(node.id);
                const ImVec2 max(min.x + nodeSize.x, min.y + nodeSize.y);
                const ImVec2 inputPort = InputPortCenter(min, nodeSize);
                const ImVec2 outputPort = OutputPortCenter(min, nodeSize);
                const float grab = kLinkGrabRadius;
                const auto distanceSq = [&](const ImVec2& a, const ImVec2& b) {
                    const float dx = a.x - b.x;
                    const float dy = a.y - b.y;
                    return dx * dx + dy * dy;
                };
                const float outputDistance = distanceSq(mouse, outputPort);
                const float inputDistance = distanceSq(mouse, inputPort);
                const ImVec2 toggleMin(max.x - 25.0f * state.zoom, min.y + 4.0f * state.zoom);
                const ImVec2 toggleMax(max.x - 4.0f * state.zoom, min.y + 24.0f * state.zoom);
                if (node.hasOutput && outputDistance <= grab * grab && outputDistance <= inputDistance + 1.0f) {
                    linkDragMode_ = LinkDragMode::FromOutput;
                    linkDragNode_ = node.id;
                } else if (node.hasInput && inputDistance <= grab * grab) {
                    linkDragMode_ = LinkDragMode::FromInput;
                    linkDragNode_ = node.id;
                } else if (PointInRect(mouse, toggleMin, toggleMax)) {
                    if (callbacks.onToggleEnabled) callbacks.onToggleEnabled(node.id, !node.enabled);
                } else {
                    const bool additive = io.KeyCtrl || io.KeyShift;
                    const bool titleHit = mouse.y <= min.y + 28.0f * state.zoom && mouse.x <= max.x - 24.0f * state.zoom;
                    if (titleHit && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        renamingId_ = node.id;
                        renameBuffer_ = node.title;
                        renamePopupRequested_ = true;
                        renameFocus_ = true;
                    } else {
                        if (additive) {
                            if (state.selection.count(node.id)) state.selection.erase(node.id);
                            else state.selection.insert(node.id);
                        } else if (!state.selection.count(node.id)) {
                            state.selection.clear();
                            state.selection.insert(node.id);
                        }
                        if (callbacks.onSelectionChanged) callbacks.onSelectionChanged(state.selection);
                        if (!additive) {
                            draggingNodes_ = true;
                        }
                    }
                }
            } else {
                if (panModifier) {
                    panning_ = true;
                } else {
                    marqueeActive_ = true;
                    marqueeAdditive_ = io.KeyCtrl || io.KeyShift;
                    marqueeStart_ = mouse;
                    marqueeBase_ = marqueeAdditive_ ? state.selection : std::set<std::string>{};
                    if (!marqueeAdditive_) {
                        state.selection.clear();
                        if (callbacks.onSelectionChanged) callbacks.onSelectionChanged(state.selection);
                    }
                }
            }
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            if (hoverNodeIndex >= 0) {
                const GraphCanvasNode& node = model.nodes[static_cast<std::size_t>(hoverNodeIndex)];
                if (!state.selection.count(node.id)) {
                    state.selection.clear();
                    state.selection.insert(node.id);
                    if (callbacks.onSelectionChanged) callbacks.onSelectionChanged(state.selection);
                }
                contextNode_ = node.id;
            } else {
                contextNode_.clear();
            }
            contextMenuRequested_ = true;
        }
    }

    if (panning_) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
            state.pan.x += io.MouseDelta.x;
            state.pan.y += io.MouseDelta.y;
            state.panTarget = state.pan;
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        } else {
            panning_ = false;
        }
    }
    if (draggingNodes_) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const ImVec2 delta(io.MouseDelta.x / std::max(0.001f, state.zoom),
                               io.MouseDelta.y / std::max(0.001f, state.zoom));
            if (delta.x != 0.0f || delta.y != 0.0f) {
                for (const auto& id : state.selection) {
                    const auto it = state.positions.find(id);
                    if (it == state.positions.end()) continue;
                    it->second.x += delta.x;
                    it->second.y += delta.y;
                }
                if (callbacks.onNodesMoved) callbacks.onNodesMoved();
            }
        } else {
            draggingNodes_ = false;
        }
    }
    if (marqueeActive_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const ImVec2 rectMin(std::min(marqueeStart_.x, mouse.x), std::min(marqueeStart_.y, mouse.y));
        const ImVec2 rectMax(std::max(marqueeStart_.x, mouse.x), std::max(marqueeStart_.y, mouse.y));
        std::set<std::string> selection = marqueeBase_;
        for (const auto& node : model.nodes) {
            const auto it = state.positions.find(node.id);
            if (it == state.positions.end()) continue;
            const ImVec2 min = nodeMin(node.id);
            const ImVec2 max(min.x + nodeSize.x, min.y + nodeSize.y);
            if (max.x >= rectMin.x && min.x <= rectMax.x && max.y >= rectMin.y && min.y <= rectMax.y) {
                selection.insert(node.id);
            }
        }
        state.selection = std::move(selection);
        if (callbacks.onSelectionChanged) callbacks.onSelectionChanged(state.selection);
        marqueeActive_ = false;
    }
    if (linkDragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const int targetIndex = nodeAt(mouse);
        if (targetIndex >= 0) {
            const std::string targetId = model.nodes[static_cast<std::size_t>(targetIndex)].id;
            std::string child = linkDragMode_ == LinkDragMode::FromOutput ? targetId : linkDragNode_;
            std::string parent = linkDragMode_ == LinkDragMode::FromOutput ? linkDragNode_ : targetId;
            std::string error;
            bool valid = child != parent && !child.empty() && !parent.empty();
            if (valid && callbacks.canReparent) valid = callbacks.canReparent(child, parent, &error);
            if (!valid && error.empty()) error = "Invalid group connection.";
            if (valid) {
                if (!callbacks.onReparent || !callbacks.onReparent(child, parent, &error)) {
                    if (error.empty()) error = "Could not reparent group.";
                    FeedBack(state, error);
                }
            } else {
                FeedBack(state, error);
            }
        }
        linkDragMode_ = LinkDragMode::None;
        linkDragNode_.clear();
    } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        linkDragMode_ = LinkDragMode::None;
        linkDragNode_.clear();
    }

    if (hovered && !popupOpen && renamingId_.empty() && !io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) {
            if (!state.selection.empty() && callbacks.onDelete) callbacks.onDelete(state.selection);
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false)) {
            if (!state.selection.empty() && callbacks.onDuplicate) callbacks.onDuplicate(state.selection);
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false)) {
            state.selection.clear();
            for (const auto& node : model.nodes) state.selection.insert(node.id);
            if (callbacks.onSelectionChanged) callbacks.onSelectionChanged(state.selection);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F, false)) {
            if (!state.selection.empty()) state.frameSelectedRequested = true;
            else state.frameAllRequested = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) state.frameAllRequested = true;
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(origin, end, true);
    draw->AddRectFilled(origin, end, IM_COL32(23, 27, 33, 255));
    const float spacing = kGridSpacing * state.zoom;
    if (spacing >= 8.0f) {
        const ImU32 minorColor = IM_COL32(35, 41, 49, 255);
        const ImU32 majorColor = IM_COL32(46, 54, 64, 255);
        const int firstColumn = static_cast<int>(std::floor((-state.pan.x) / spacing));
        const int lastColumn = static_cast<int>(std::ceil((avail.x - state.pan.x) / spacing));
        for (int column = firstColumn; column <= lastColumn; ++column) {
            const float x = origin.x + state.pan.x + static_cast<float>(column) * spacing;
            if (x < origin.x || x > end.x) continue;
            draw->AddLine(ImVec2(x, origin.y), ImVec2(x, end.y), column % 5 == 0 ? majorColor : minorColor, 1.0f);
        }
        const int firstRow = static_cast<int>(std::floor((-state.pan.y) / spacing));
        const int lastRow = static_cast<int>(std::ceil((avail.y - state.pan.y) / spacing));
        for (int row = firstRow; row <= lastRow; ++row) {
            const float y = origin.y + state.pan.y + static_cast<float>(row) * spacing;
            if (y < origin.y || y > end.y) continue;
            draw->AddLine(ImVec2(origin.x, y), ImVec2(end.x, y), row % 5 == 0 ? majorColor : minorColor, 1.0f);
        }
    }

    const ImU32 linkColor = IM_COL32(111, 134, 158, 220);
    const ImU32 linkSelected = IM_COL32(111, 224, 238, 240);
    const ImU32 linkDim = IM_COL32(78, 88, 99, 170);
    for (const auto& link : model.links) {
        const int fromIndex = FindNodeIndex(model, link.from);
        const int toIndex = FindNodeIndex(model, link.to);
        if (fromIndex < 0 || toIndex < 0) continue;
        const auto fromIt = state.positions.find(link.from);
        const auto toIt = state.positions.find(link.to);
        if (fromIt == state.positions.end() || toIt == state.positions.end()) continue;
        const ImVec2 fromPos = nodeMin(link.from);
        const ImVec2 toPos = nodeMin(link.to);
        const ImVec2 p0 = OutputPortCenter(fromPos, nodeSize);
        const ImVec2 p3 = InputPortCenter(toPos, nodeSize);
        const float control = std::max(36.0f, std::fabs(p3.x - p0.x) * 0.5f);
        const ImVec2 p1(p0.x + control, p0.y);
        const ImVec2 p2(p3.x - control, p3.y);
        const bool selected = state.selection.count(link.from) || state.selection.count(link.to);
        const bool enabled = model.nodes[static_cast<std::size_t>(fromIndex)].enabled &&
                             model.nodes[static_cast<std::size_t>(toIndex)].enabled;
        draw->AddBezierCubic(p0, p1, p2, p3, selected ? linkSelected : (enabled ? linkColor : linkDim),
                             selected ? 2.4f : 1.8f);
    }

    const bool drawingLink = linkDragging;
    const int dragNodeIndex = drawingLink ? FindNodeIndex(model, linkDragNode_) : -1;
    int linkTargetIndex = -1;
    bool linkTargetValid = false;
    std::string linkHint;
    if (drawingLink && dragNodeIndex >= 0) {
        linkTargetIndex = nodeAt(mouse);
        const std::string child = linkDragMode_ == LinkDragMode::FromOutput
            ? (linkTargetIndex >= 0 ? model.nodes[static_cast<std::size_t>(linkTargetIndex)].id : std::string{})
            : linkDragNode_;
        const std::string parent = linkDragMode_ == LinkDragMode::FromOutput
            ? linkDragNode_
            : (linkTargetIndex >= 0 ? model.nodes[static_cast<std::size_t>(linkTargetIndex)].id : std::string{});
        if (linkTargetIndex >= 0 && child != parent) {
            linkTargetValid = callbacks.canReparent ? callbacks.canReparent(child, parent, &linkHint) : true;
        }
        const ImVec2 dragPos = nodeMin(linkDragNode_);
        ImVec2 p0 = linkDragMode_ == LinkDragMode::FromOutput ? OutputPortCenter(dragPos, nodeSize)
                                                              : InputPortCenter(dragPos, nodeSize);
        ImVec2 p3 = mouse;
        if (linkTargetIndex >= 0) {
            const ImVec2 targetPos = nodeMin(model.nodes[static_cast<std::size_t>(linkTargetIndex)].id);
            p3 = linkDragMode_ == LinkDragMode::FromOutput ? InputPortCenter(targetPos, nodeSize)
                                                           : OutputPortCenter(targetPos, nodeSize);
        }
        const float control = std::max(36.0f, std::fabs(p3.x - p0.x) * 0.5f);
        const float dir = linkDragMode_ == LinkDragMode::FromOutput ? 1.0f : -1.0f;
        const ImVec2 p1(p0.x + control * dir, p0.y);
        const ImVec2 p2(p3.x - control * dir, p3.y);
        const ImU32 color = linkTargetIndex < 0 ? linkColor : (linkTargetValid ? IM_COL32(127, 216, 158, 240)
                                                                              : IM_COL32(238, 96, 84, 240));
        draw->AddBezierCubic(p0, p1, p2, p3, color, 2.6f);
    }

    const float zoom = state.zoom;
    const float titleFont = std::max(10.5f, 15.0f * zoom);
    const float smallFont = std::max(8.0f, 10.5f * zoom);
    const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 disabledText = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 borderColor = ImGui::GetColorU32(ImGuiCol_Border);
    const ImU32 selectedColor = ImGui::GetColorU32(ImGuiCol_CheckMark);
    const ImU32 panelColor = ImGui::GetColorU32(ImGuiCol_FrameBg);
    const ImU32 headerColor = ImGui::GetColorU32(ImGuiCol_TitleBgActive);

    for (std::size_t index = 0; index < model.nodes.size(); ++index) {
        const GraphCanvasNode& node = model.nodes[index];
        const auto positionIt = state.positions.find(node.id);
        if (positionIt == state.positions.end()) continue;
        const ImVec2 min = nodeMin(node.id);
        const ImVec2 max(min.x + nodeSize.x, min.y + nodeSize.y);
        if (max.x < origin.x || min.x > end.x || max.y < origin.y || min.y > end.y) continue;
        const bool selected = state.selection.count(node.id) > 0;
        const bool hoveredNode = static_cast<int>(index) == hoverNodeIndex;
        const bool linkTarget = static_cast<int>(index) == linkTargetIndex;
        const ImU32 accent = node.accent != 0 ? node.accent : selectedColor;
        const float rounding = 6.0f * std::max(0.6f, zoom);
        draw->AddRectFilled(ImVec2(min.x + 3.0f, min.y + 4.0f), ImVec2(max.x + 3.0f, max.y + 4.0f),
                            IM_COL32(0, 0, 0, 80), rounding);
        draw->AddRectFilled(min, max, panelColor, rounding);
        const ImVec2 headerMax(max.x, min.y + 28.0f * zoom);
        draw->AddRectFilled(min, headerMax, headerColor, rounding, ImDrawFlags_RoundCornersTop);
        draw->AddRectFilled(min, ImVec2(min.x + 3.5f * zoom, max.y), accent, rounding, ImDrawFlags_RoundCornersLeft);
        ImU32 outline = borderColor;
        float outlineThickness = 1.0f;
        if (node.error) { outline = IM_COL32(236, 96, 84, 255); outlineThickness = 2.0f; }
        else if (node.warning) { outline = IM_COL32(238, 171, 107, 255); outlineThickness = 2.0f; }
        if (selected) { outline = accent; outlineThickness = 2.2f; }
        if (hoveredNode) outlineThickness = std::max(outlineThickness, 1.8f);
        if (linkTarget) outline = linkTargetValid ? IM_COL32(127, 216, 158, 255) : IM_COL32(238, 96, 84, 255);
        draw->AddRect(min, max, outline, rounding, 0, outlineThickness);

        const ImVec2 iconCenter(min.x + 17.0f * zoom, min.y + 14.0f * zoom);
        DrawIcon(draw, node.icon, iconCenter, 18.0f * zoom,
                 node.enabled ? accent : ((accent & 0x00ffffffu) | (0x70000000u)));
        const float alpha = node.enabled ? 1.0f : 0.5f;
        const ImVec2 titleMin(min.x + 29.0f * zoom, min.y + 4.0f * zoom);
        const ImVec2 titleMax(max.x - 24.0f * zoom, min.y + 24.0f * zoom);
        DrawClippedText(draw, titleMin, (textColor & 0x00ffffffu) | (static_cast<ImU32>(alpha * 255.0f) << 24),
                        node.title.c_str(), titleMin, titleMax, titleFont);
        const ImVec2 toggleCenter(max.x - 14.0f * zoom, min.y + 14.0f * zoom);
        const float toggleRadius = 4.5f * std::max(0.7f, zoom);
        if (node.enabled) {
            draw->AddCircleFilled(toggleCenter, toggleRadius, IM_COL32(127, 216, 158, 255));
        } else {
            draw->AddCircle(toggleCenter, toggleRadius, IM_COL32(150, 108, 100, 255), 12, 1.5f);
        }
        if (zoom >= 0.42f) {
            const ImVec2 summaryMin(min.x + 9.0f * zoom, min.y + 31.0f * zoom);
            const ImVec2 summaryMax(max.x - 7.0f * zoom, min.y + 50.0f * zoom);
            DrawClippedText(draw, summaryMin, (textColor & 0x00ffffffu) | (static_cast<ImU32>(alpha * 255.0f) << 24),
                            node.summary.c_str(), summaryMin, summaryMax, smallFont);
            if (!node.status.empty()) {
                ImU32 statusColor = disabledText;
                if (node.error) statusColor = IM_COL32(236, 96, 84, 255);
                else if (node.warning) statusColor = IM_COL32(238, 171, 107, 255);
                else if (!node.enabled) statusColor = IM_COL32(170, 132, 126, 255);
                const ImVec2 statusMin(min.x + 9.0f * zoom, min.y + 52.0f * zoom);
                DrawClippedText(draw, statusMin, statusColor, node.status.c_str(),
                                statusMin, ImVec2(max.x - 7.0f * zoom, max.y - 2.0f * zoom), smallFont * 0.88f);
            }
        }
        const ImVec2 inputPort = InputPortCenter(min, nodeSize);
        const ImVec2 outputPort = OutputPortCenter(min, nodeSize);
        const float portRadius = std::max(3.0f, kPortRadius * zoom);
        if (node.hasInput) {
            draw->AddCircleFilled(inputPort, portRadius, IM_COL32(111, 134, 158, 255));
            draw->AddCircle(inputPort, portRadius, IM_COL32(210, 222, 234, 220), 12, 1.2f);
        }
        if (node.hasOutput) {
            draw->AddCircleFilled(outputPort, portRadius, accent);
            draw->AddCircle(outputPort, portRadius, IM_COL32(210, 222, 234, 220), 12, 1.2f);
        }
    }

    if (marqueeActive_) {
        const ImVec2 rectMin(std::min(marqueeStart_.x, mouse.x), std::min(marqueeStart_.y, mouse.y));
        const ImVec2 rectMax(std::max(marqueeStart_.x, mouse.x), std::max(marqueeStart_.y, mouse.y));
        draw->AddRectFilled(rectMin, rectMax, IM_COL32(111, 224, 238, 34));
        draw->AddRect(rectMin, rectMax, IM_COL32(111, 224, 238, 180));
    }

    if (state.feedbackUntil > ImGui::GetTime() && !state.feedback.empty()) {
        const float width = std::min(avail.x - 20.0f, 520.0f);
        const ImVec2 boxMin(origin.x + 10.0f, end.y - 34.0f);
        const ImVec2 boxMax(boxMin.x + width, boxMin.y + 24.0f);
        draw->AddRectFilled(boxMin, boxMax, IM_COL32(74, 32, 30, 235), 4.0f);
        draw->AddRect(boxMin, boxMax, IM_COL32(236, 110, 96, 220), 4.0f);
        DrawClippedText(draw, ImVec2(boxMin.x + 8.0f, boxMin.y + 4.0f), IM_COL32(255, 214, 208, 255),
                        state.feedback.c_str(), ImVec2(boxMin.x + 6.0f, boxMin.y),
                        ImVec2(boxMax.x - 6.0f, boxMax.y), ImGui::GetFontSize());
    }
    draw->PopClipRect();

    if (contextMenuRequested_) {
        ImGui::OpenPopup("##GraphContextMenu");
        contextMenuRequested_ = false;
    }
    if (ImGui::BeginPopup("##GraphContextMenu")) {
        if (!contextNode_.empty() && callbacks.drawNodeContextMenu) callbacks.drawNodeContextMenu(contextNode_);
        else if (callbacks.drawEmptyContextMenu) callbacks.drawEmptyContextMenu();
        ImGui::EndPopup();
    }
    if (renamePopupRequested_) {
        ImGui::OpenPopup("##GraphRenamePopup");
        renamePopupRequested_ = false;
    }
    if (ImGui::BeginPopup("##GraphRenamePopup")) {
        if (renameFocus_) {
            ImGui::SetKeyboardFocusHere();
            renameFocus_ = false;
        }
        ImGui::TextUnformatted("Display Name");
        ImGui::SetNextItemWidth(250.0f);
        const bool entered = ImGui::InputText("##GraphRenameText", &renameBuffer_, ImGuiInputTextFlags_EnterReturnsTrue);
        if (entered || ImGui::Button("Apply")) {
            if (callbacks.onRename && !renamingId_.empty()) callbacks.onRename(renamingId_, renameBuffer_);
            renamingId_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            renamingId_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    (void)contextIndex;
}

} // namespace Crescendo

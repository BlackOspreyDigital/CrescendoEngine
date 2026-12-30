#pragma once

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace Crescendo {

// Generic editor graph canvas deliberately independent of Grove so other
// Spectra authoring systems (for example Flux) can reuse the same interaction
// model. The caller owns the model and persistent layout state.
enum class GraphIconKind {
    Generic,
    Tree,
    Trunk,
    Root,
    Branch,
    Twig,
    Foliage,
    Mesh,
    GroundClump,
    MultiStem,
};

struct GraphCanvasNode {
    std::string id;
    std::string title;
    std::string typeName;
    std::string summary;
    std::string status;
    GraphIconKind icon = GraphIconKind::Generic;
    ImU32 accent = 0;
    bool hasInput = true;
    bool hasOutput = true;
    bool enabled = true;
    bool root = false;
    bool warning = false;
    bool error = false;
};

struct GraphCanvasLink {
    std::string from;
    std::string to;
};

struct GraphCanvasModel {
    std::vector<GraphCanvasNode> nodes;
    std::vector<GraphCanvasLink> links;
};

struct GraphCanvasState {
    std::map<std::string, ImVec2> positions;
    std::set<std::string> selection;
    ImVec2 pan{0.0f, 0.0f};
    ImVec2 panTarget{0.0f, 0.0f};
    float zoom = 1.0f;
    float zoomTarget = 1.0f;
    ImVec2 lastCanvasSize{800.0f, 600.0f};
    bool smoothingInitialized = false;
    bool frameAllRequested = false;
    bool frameSelectedRequested = false;
    double feedbackUntil = 0.0;
    std::string feedback;
    bool feedbackError = true;
};

struct GraphCanvasCallbacks {
    std::function<void(const std::set<std::string>&)> onSelectionChanged;
    std::function<bool(const std::string& child, const std::string& parent, std::string* error)> canReparent;
    std::function<bool(const std::string& child, const std::string& parent, std::string* error)> onReparent;
    std::function<void(const std::set<std::string>&)> onDelete;
    std::function<void(const std::set<std::string>&)> onDuplicate;
    std::function<void(const std::string& id, bool enabled)> onToggleEnabled;
    std::function<void(const std::string& id, const std::string& name)> onRename;
    std::function<void()> onNodesMoved;
    std::function<void(const std::string& id)> drawNodeContextMenu;
    std::function<void()> drawEmptyContextMenu;
};

class GraphCanvas {
public:
    void Draw(const GraphCanvasModel& model, GraphCanvasState& state, const GraphCanvasCallbacks& callbacks);
    void ResetRuntime();

    static void EnsurePositions(const GraphCanvasModel& model, GraphCanvasState& state);
    static void AutoLayout(const GraphCanvasModel& model, GraphCanvasState& state);
    static void FrameAll(const GraphCanvasModel& model, GraphCanvasState& state, const ImVec2& canvasSize);
    static void FrameSelected(const GraphCanvasModel& model, GraphCanvasState& state, const ImVec2& canvasSize);
    static ImVec2 NodeSize();

private:
    enum class LinkDragMode { None, FromOutput, FromInput };

    LinkDragMode linkDragMode_ = LinkDragMode::None;
    std::string linkDragNode_;
    bool draggingNodes_ = false;
    bool panning_ = false;
    bool marqueeActive_ = false;
    bool marqueeAdditive_ = false;
    ImVec2 marqueeStart_{};
    std::set<std::string> marqueeBase_;
    std::string contextNode_;
    bool contextMenuRequested_ = false;
    std::string renamingId_;
    std::string renameBuffer_;
    bool renamePopupRequested_ = false;
    bool renameFocus_ = false;

    void FeedBack(GraphCanvasState& state, std::string message);
};

} // namespace Crescendo

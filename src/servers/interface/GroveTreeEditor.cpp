#include "servers/interface/GroveTreeEditor.hpp"

#include "servers/interface/CurveEditor.hpp"
#include "servers/interface/GraphCanvas.hpp"
#include "servers/interface/GroveFoliageAtlasEditor.hpp"
#include "servers/rendering/RenderingServer.hpp"
#include <crescendo/VirtualFileSystem.hpp>

#include "deps/json/json.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <glm/gtc/constants.hpp>

namespace Crescendo {
namespace {

using Json = nlohmann::json;

constexpr std::array<const char*, 4> PivotNames{"origin", "base", "center", "tip"};
constexpr double zeroDouble = 0.0;
constexpr double oneDouble = 1.0;
constexpr const char* WorkspaceSettingsPath = "grove-studio.json";
constexpr std::size_t MaxEditorSidecarBytes = 256 * 1024;

uint64_t Mix64(uint64_t key) {
    key = (key ^ (key >> 30)) * 0xbf58476d1ce4e5b9ULL;
    key = (key ^ (key >> 27)) * 0x94d049bb133111ebULL;
    return key ^ (key >> 31);
}

uint64_t HashString64(std::string_view text) {
    uint64_t hash = 14695981039346656037ULL;
    for (const unsigned char c : text) hash = (hash ^ c) * 1099511628211ULL;
    return Mix64(hash);
}

bool FiniteFloat(float value) { return std::isfinite(value); }

bool SameLineIfFits(float nextWidth) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + nextWidth <= right) {
        ImGui::SameLine();
        return true;
    }
    return false;
}

float ButtonWidth(const char* label) {
    return ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
}

float CheckboxWidth(const char* label) {
    return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label).x;
}

std::string FormatString(const char* format, ...) {
    char buffer[256];
    va_list args;
    va_start(args, format);
    const int written = std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    if (written <= 0) return {};
    return std::string(buffer, static_cast<std::size_t>(std::min<int>(written, static_cast<int>(sizeof(buffer)) - 1)));
}

const char* CardModeTitle(Grove::FoliageCardMode mode) {
    switch (mode) {
        case Grove::FoliageCardMode::SingleQuad: return "Single Quad";
        case Grove::FoliageCardMode::BentCard: return "Bent Card";
        case Grove::FoliageCardMode::CrossedCards: return "Crossed Cards";
        case Grove::FoliageCardMode::TripleCrossedCards: return "Triple Crossed Cards";
        case Grove::FoliageCardMode::FoldedCard: return "Folded Card";
    }
    return "Single Quad";
}

const char* ArrangementTitle(Grove::FoliageArrangement arrangement) {
    switch (arrangement) {
        case Grove::FoliageArrangement::Random: return "Random";
        case Grove::FoliageArrangement::Alternating: return "Alternating";
        case Grove::FoliageArrangement::Spiral: return "Spiral";
        case Grove::FoliageArrangement::TipClusters: return "Tip Clusters";
    }
    return "Random";
}

const char* BranchDistributionTitle(Grove::BranchDistribution distribution) {
    switch (distribution) {
        case Grove::BranchDistribution::Random: return "Random";
        case Grove::BranchDistribution::Alternating: return "Alternating";
        case Grove::BranchDistribution::Opposite: return "Opposite";
        case Grove::BranchDistribution::Spiral: return "Spiral";
        case Grove::BranchDistribution::Whorled: return "Whorled";
        case Grove::BranchDistribution::Forked: return "Forked";
    }
    return "Random";
}

const char* ClumpShapeTitle(Grove::GroundClumpShape shape) {
    switch (shape) {
        case Grove::GroundClumpShape::Cluster: return "Cluster";
        case Grove::GroundClumpShape::Tuft: return "Tuft";
        case Grove::GroundClumpShape::Tall: return "Tall Reeds";
        case Grove::GroundClumpShape::Spreading: return "Spreading";
        case Grove::GroundClumpShape::Fan: return "Fan";
    }
    return "Cluster";
}

const char* CanopyShapeTitle(Grove::CanopyEnvelopeShape shape) {
    switch (shape) {
        case Grove::CanopyEnvelopeShape::None: return "None";
        case Grove::CanopyEnvelopeShape::Conical: return "Conical";
        case Grove::CanopyEnvelopeShape::Rounded: return "Rounded";
        case Grove::CanopyEnvelopeShape::Ellipsoidal: return "Ellipsoidal";
        case Grove::CanopyEnvelopeShape::Columnar: return "Columnar";
        case Grove::CanopyEnvelopeShape::Spreading: return "Spreading";
        case Grove::CanopyEnvelopeShape::InvertedCone: return "Inverted Cone";
        case Grove::CanopyEnvelopeShape::Custom: return "Custom Curve";
    }
    return "None";
}

std::string GroupKindTitle(Grove::ProceduralGroupKind kind) {
    switch (kind) {
        case Grove::ProceduralGroupKind::Tree: return "Tree";
        case Grove::ProceduralGroupKind::Trunk: return "Trunk";
        case Grove::ProceduralGroupKind::Branch: return "Branch";
        case Grove::ProceduralGroupKind::Twig: return "Twig";
        case Grove::ProceduralGroupKind::Foliage: return "Foliage";
        case Grove::ProceduralGroupKind::Mesh: return "Mesh Attachment";
        case Grove::ProceduralGroupKind::Root: return "Root";
        case Grove::ProceduralGroupKind::GroundClump: return "Ground Clump";
        case Grove::ProceduralGroupKind::MultiStem: return "Multi-Stem Shrub";
    }
    return "Group";
}

ImU32 GroupKindAccent(Grove::ProceduralGroupKind kind) {
    switch (kind) {
        case Grove::ProceduralGroupKind::Tree: return IM_COL32(247, 197, 110, 255);
        case Grove::ProceduralGroupKind::Trunk: return IM_COL32(201, 144, 96, 255);
        case Grove::ProceduralGroupKind::Root: return IM_COL32(166, 124, 92, 255);
        case Grove::ProceduralGroupKind::Branch: return IM_COL32(98, 201, 172, 255);
        case Grove::ProceduralGroupKind::Twig: return IM_COL32(126, 184, 150, 255);
        case Grove::ProceduralGroupKind::Foliage: return IM_COL32(127, 216, 158, 255);
        case Grove::ProceduralGroupKind::Mesh: return IM_COL32(139, 167, 235, 255);
        case Grove::ProceduralGroupKind::GroundClump: return IM_COL32(173, 214, 104, 255);
        case Grove::ProceduralGroupKind::MultiStem: return IM_COL32(191, 151, 109, 255);
    }
    return IM_COL32(160, 170, 180, 255);
}

GraphIconKind GroupKindIcon(Grove::ProceduralGroupKind kind) {
    switch (kind) {
        case Grove::ProceduralGroupKind::Tree: return GraphIconKind::Tree;
        case Grove::ProceduralGroupKind::Trunk: return GraphIconKind::Trunk;
        case Grove::ProceduralGroupKind::Root: return GraphIconKind::Root;
        case Grove::ProceduralGroupKind::Branch: return GraphIconKind::Branch;
        case Grove::ProceduralGroupKind::Twig: return GraphIconKind::Twig;
        case Grove::ProceduralGroupKind::Foliage: return GraphIconKind::Foliage;
        case Grove::ProceduralGroupKind::Mesh: return GraphIconKind::Mesh;
        case Grove::ProceduralGroupKind::GroundClump: return GraphIconKind::GroundClump;
        case Grove::ProceduralGroupKind::MultiStem: return GraphIconKind::MultiStem;
    }
    return GraphIconKind::Generic;
}

bool IsStemKind(Grove::ProceduralGroupKind kind) {
    return kind == Grove::ProceduralGroupKind::Trunk || kind == Grove::ProceduralGroupKind::Branch ||
           kind == Grove::ProceduralGroupKind::Twig || kind == Grove::ProceduralGroupKind::Root ||
           kind == Grove::ProceduralGroupKind::MultiStem;
}

bool IsLeafKind(Grove::ProceduralGroupKind kind) {
    return kind == Grove::ProceduralGroupKind::Foliage || kind == Grove::ProceduralGroupKind::Mesh ||
           kind == Grove::ProceduralGroupKind::GroundClump;
}

bool DragDouble(const char* label, double& value, double speed = 0.05,
                double min = -100000.0, double max = 100000.0, const char* format = "%.3f") {
    ImGui::SetNextItemWidth(-165.0f);
    return ImGui::DragScalar(label, ImGuiDataType_Double, &value, speed, &min, &max, format);
}

bool DragFloatValue(const char* label, float& value, float speed = 0.05f,
                    float min = -100000.0f, float max = 100000.0f, const char* format = "%.3f") {
    ImGui::SetNextItemWidth(-165.0f);
    return ImGui::DragFloat(label, &value, speed, min, max, format);
}

bool ResetButton(const char* id) {
    ImGui::SameLine();
    ImGui::PushID(id);
    const bool clicked = ImGui::SmallButton("R");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Reset to default");
    ImGui::PopID();
    return clicked;
}

bool DragDoubleReset(const char* label, double& value, double defaultValue, double speed,
                     double min, double max, const char* format = "%.3f", const char* tooltip = nullptr) {
    bool changed = DragDouble(label, value, speed, min, max, format);
    if (tooltip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
    if (ResetButton(label)) {
        value = defaultValue;
        changed = true;
    }
    return changed;
}

bool DragFloatReset(const char* label, float& value, float defaultValue, float speed,
                    float min, float max, const char* format = "%.3f", const char* tooltip = nullptr) {
    bool changed = DragFloatValue(label, value, speed, min, max, format);
    if (tooltip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
    if (ResetButton(label)) {
        value = defaultValue;
        changed = true;
    }
    return changed;
}

bool RangeEditor(const char* label, Grove::Range& range, double min, double max,
                 double speed = 0.05, bool integer = false) {
    bool changed = false;
    ImGui::PushID(label);
    ImGui::TextUnformatted(label);
    if (integer) {
        int lo = static_cast<int>(std::llround(range.min));
        int hi = static_cast<int>(std::llround(range.max));
        ImGui::SetNextItemWidth(110.0f);
        if (ImGui::DragInt("Min", &lo, 1.0f, static_cast<int>(min), static_cast<int>(max))) {
            range.min = std::max(min, std::min(max, static_cast<double>(lo)));
            changed = true;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.0f);
        if (ImGui::DragInt("Max", &hi, 1.0f, static_cast<int>(min), static_cast<int>(max))) {
            range.max = std::max(min, std::min(max, static_cast<double>(hi)));
            changed = true;
        }
        if (changed && range.min > range.max) std::swap(range.min, range.max);
    } else {
        ImGui::SetNextItemWidth(110.0f);
        if (ImGui::DragScalar("Min", ImGuiDataType_Double, &range.min, speed, &min, &max, "%.3f")) changed = true;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.0f);
        if (ImGui::DragScalar("Max", ImGuiDataType_Double, &range.max, speed, &min, &max, "%.3f")) changed = true;
        if (changed && range.min > range.max) std::swap(range.min, range.max);
    }
    ImGui::PopID();
    return changed;
}

bool ValidParent(Grove::ProceduralGroupKind child, Grove::ProceduralGroupKind parent) {
    if (child == Grove::ProceduralGroupKind::Tree) return false;
    if (parent == Grove::ProceduralGroupKind::Tree) {
        return child == Grove::ProceduralGroupKind::Trunk || child == Grove::ProceduralGroupKind::Root ||
               child == Grove::ProceduralGroupKind::Mesh || child == Grove::ProceduralGroupKind::GroundClump ||
               child == Grove::ProceduralGroupKind::MultiStem;
    }
    if (!IsStemKind(parent)) return false;
    return child == Grove::ProceduralGroupKind::Branch || child == Grove::ProceduralGroupKind::Twig ||
           child == Grove::ProceduralGroupKind::Foliage || child == Grove::ProceduralGroupKind::Mesh;
}

std::string MakeDefaultId(Grove::ProceduralGroupKind kind) {
    return std::string(Grove::ProceduralGroupKindName(kind));
}

Grove::ProceduralTreeDefinition BlankDefinition() {
    Grove::ProceduralTreeDefinition definition;
    definition.id = "new_tree";
    definition.name = "New Tree";
    definition.seed = 1;
    definition.variants = 3;
    definition.windStiffness = 1.0f;
    definition.castShadows = true;
    Grove::ProceduralMaterial bark;
    bark.id = "bark";
    bark.baseColor = {0.42f, 0.32f, 0.23f, 1.0f};
    bark.roughness = 0.9f;
    Grove::ProceduralMaterial foliage;
    foliage.id = "foliage";
    foliage.baseColor = {0.30f, 0.48f, 0.20f, 1.0f};
    foliage.roughness = 0.85f;
    foliage.doubleSided = true;
    foliage.alphaMasked = true;
    foliage.alphaCutoff = 0.45f;
    definition.materials = {bark, foliage};
    Grove::ProceduralGroup tree;
    tree.id = "tree";
    tree.kind = Grove::ProceduralGroupKind::Tree;
    tree.parent.clear();
    tree.material = "bark";
    definition.groups.push_back(tree);
    return definition;
}

Json Vec3Json(const glm::vec3& value) {
    return Json::array({value.x, value.y, value.z});
}

bool JsonVec3(const Json& value, glm::vec3& out) {
    if (!value.is_array() || value.size() != 3) return false;
    float components[3]{};
    for (int i = 0; i < 3; ++i) {
        if (!value[static_cast<std::size_t>(i)].is_number()) return false;
        components[i] = value[static_cast<std::size_t>(i)].get<float>();
        if (!FiniteFloat(components[i])) return false;
    }
    out = {components[0], components[1], components[2]};
    return true;
}

bool JsonNumber(const Json& object, const char* key, float& out) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number()) return false;
    out = it->get<float>();
    return FiniteFloat(out);
}

bool JsonBool(const Json& object, const char* key, bool& out) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_boolean()) return false;
    out = it->get<bool>();
    return true;
}

} // namespace

struct GroveTreeEditor::Impl {
    struct Snapshot {
        Grove::ProceduralTreeDefinition definition;
        std::string definitionJson;
        std::map<std::string, ImVec2> positions;
        std::map<std::string, std::string> displayNames;
    };

    Grove::ProceduralTreeDefinition definition = BlankDefinition();
    std::string path = "assets/grove/trees/untitled.gtree";
    std::vector<Snapshot> undoStack;
    std::vector<Snapshot> redoStack;
    std::optional<Snapshot> interactionStart;
    uint64_t undoSerial = 0;
    std::string selectedId = "tree";
    std::string status;
    bool statusError = false;

    std::map<std::string, std::string> displayNames;
    GraphCanvas graphCanvas;
    GraphCanvasState graphState;
    GraphCanvasModel graphModel;
    bool graphModelDirty = true;
    std::vector<std::string> projectDefinitions;
    std::string selectedProjectDefinition;
    bool projectDefinitionsLoaded = false;

    char pathBuffer[512]{};
    char runtimePathBuffer[512]{};
    char bakedDirBuffer[512]{};
    char impostorPathBuffer[512]{};
    bool compileImpostor = false;
    char compileStatus[512]{};
    bool compileStatusError = false;

    int previewVariant = 0;
    int previewLod = 0;
    float yaw = 0.65f;
    float pitch = 0.22f;
    float distance = 12.0f;
    glm::vec3 target{0.0f, 0.0f, 4.0f};
    bool frameSelectedRequested = false;
    bool frameTreeRequested = false;
    int presetSelection = 0;
    int shadingSelection = 0;

    bool previewDirty = true;
    bool previewValid = false;
    std::string previewError;
    Grove::ProceduralVariantData previewData;
    std::vector<std::string> previewWarnings;
    std::vector<Grove::ProceduralMaterial> previewMaterials;
    uint64_t previewDefinitionHash = 0;
    uint64_t previewGenerationCount = 0;
    double lastPreviewGenerationMs = 0.0;

    uint32_t previewCommittedWidth = 0;
    uint32_t previewCommittedHeight = 0;
    uint32_t previewPendingWidth = 0;
    uint32_t previewPendingHeight = 0;
    double previewPendingSince = 0.0;

    GroveWorkspaceLayout workspace;
    GrovePreviewSettings previewSettings;
    std::string workspaceProjectRoot;
    bool workspaceLoaded = false;
    bool workspaceDirty = false;
    double workspaceSaveAt = 0.0;

    bool compilePopupRequested = false;
    bool previewSettingsPopupRequested = false;
    bool workspaceMenuRequested = false;
    bool panelMenuRequested = false;

    std::map<std::string, CurveEditorState> curveEditorStates;
    std::string atlasPathBuffer;
    std::string atlasPathBufferGroup;
    GroveFoliageAtlasEditor atlasEditor;
    std::set<const void*> openNodes;

    Impl() { Reset(); }
    ~Impl() = default;

    bool CanUndo() const { return !undoStack.empty(); }
    bool CanRedo() const { return !redoStack.empty(); }

    void SetStatus(std::string message, bool error = false) {
        status = std::move(message);
        statusError = error;
    }

    void SyncBuffers() {
        std::snprintf(pathBuffer, sizeof(pathBuffer), "%s", path.c_str());
    }

    void SyncCompileBuffers() {
        std::string id = definition.id.empty() ? "new_tree" : definition.id;
        const std::string runtime = "assets/grove/compiled/" + id + ".tree";
        const std::string baked = "assets/grove/compiled/baked";
        const std::string impostor = "assets/grove/compiled/" + id + ".impostor.json";
        std::snprintf(runtimePathBuffer, sizeof(runtimePathBuffer), "%s", runtime.c_str());
        std::snprintf(bakedDirBuffer, sizeof(bakedDirBuffer), "%s", baked.c_str());
        std::snprintf(impostorPathBuffer, sizeof(impostorPathBuffer), "%s", impostor.c_str());
    }

    Snapshot Capture() const {
        Snapshot snapshot;
        snapshot.definition = definition;
        snapshot.definitionJson = definition.ToJson();
        snapshot.positions = graphState.positions;
        snapshot.displayNames = displayNames;
        return snapshot;
    }

    static bool SamePositions(const std::map<std::string, ImVec2>& a, const std::map<std::string, ImVec2>& b) {
        if (a.size() != b.size()) return false;
        auto itA = a.begin();
        auto itB = b.begin();
        for (; itA != a.end() && itB != b.end(); ++itA, ++itB) {
            if (itA->first != itB->first) return false;
            if (itA->second.x != itB->second.x || itA->second.y != itB->second.y) return false;
        }
        return true;
    }

    static bool SameNames(const std::map<std::string, std::string>& a, const std::map<std::string, std::string>& b) {
        return a == b;
    }

    bool SameSnapshot(const Snapshot& a, const Snapshot& b) const {
        return a.definitionJson == b.definitionJson && SamePositions(a.positions, b.positions) &&
               SameNames(a.displayNames, b.displayNames);
    }

    void PushUndo(const Snapshot& before) {
        undoStack.push_back(before);
        if (undoStack.size() > 128) undoStack.erase(undoStack.begin());
        redoStack.clear();
        ++undoSerial;
    }

    void CommitInteractionIfFinished() {
        if (!interactionStart) return;
        if (ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left)) return;
        const Snapshot current = Capture();
        if (!SameSnapshot(*interactionStart, current)) {
            undoStack.push_back(*interactionStart);
            if (undoStack.size() > 128) undoStack.erase(undoStack.begin());
            redoStack.clear();
        }
        interactionStart.reset();
    }

    int FindGroup(std::string_view id) const {
        for (std::size_t i = 0; i < definition.groups.size(); ++i) {
            if (definition.groups[i].id == id) return static_cast<int>(i);
        }
        return -1;
    }

    const Grove::ProceduralGroup* FindGroupPtr(std::string_view id) const {
        const int index = FindGroup(id);
        return index >= 0 ? &definition.groups[static_cast<std::size_t>(index)] : nullptr;
    }

    std::string UniqueId(const std::string& base) const {
        std::string candidate = base;
        int suffix = 2;
        while (FindGroup(candidate) >= 0) candidate = base + "_" + std::to_string(suffix++);
        return candidate;
    }

    void SelectFallback() {
        if (!FindGroup(selectedId)) {
            selectedId.clear();
            for (const auto& group : definition.groups) {
                if (group.kind == Grove::ProceduralGroupKind::Tree) {
                    selectedId = group.id;
                    break;
                }
            }
            if (selectedId.empty() && !definition.groups.empty()) selectedId = definition.groups.front().id;
        }
        graphState.selection.clear();
        if (!selectedId.empty() && FindGroup(selectedId) >= 0) graphState.selection.insert(selectedId);
    }

    void SyncSelectionFromGraph() {
        if (graphState.selection.empty()) {
            selectedId.clear();
            return;
        }
        if (!selectedId.empty() && graphState.selection.count(selectedId)) return;
        selectedId = *graphState.selection.begin();
    }

    void SyncGraphFromPrimarySelection() {
        graphState.selection.clear();
        if (!selectedId.empty() && FindGroup(selectedId) >= 0) graphState.selection.insert(selectedId);
    }

    void PruneMetadata() {
        for (auto it = graphState.positions.begin(); it != graphState.positions.end();) {
            if (FindGroup(it->first) < 0) it = graphState.positions.erase(it);
            else ++it;
        }
        for (auto it = displayNames.begin(); it != displayNames.end();) {
            if (FindGroup(it->first) < 0 || it->second.empty() || it->second == it->first)
                it = displayNames.erase(it);
            else ++it;
        }
        for (auto it = graphState.selection.begin(); it != graphState.selection.end();) {
            if (FindGroup(*it) < 0) it = graphState.selection.erase(it);
            else ++it;
        }
    }

    void LayoutMissingNodes() {
        RebuildGraphModel();
        GraphCanvas::EnsurePositions(graphModel, graphState);
    }

    std::string DefaultDisplayName(std::string_view id) const {
        const auto it = displayNames.find(std::string(id));
        if (it != displayNames.end() && !it->second.empty()) return it->second;
        return std::string(id);
    }

    std::string EditorSidecarPath(std::string_view definitionPath) const {
        if (definitionPath.empty()) return {};
        return std::string(definitionPath) + ".editor.json";
    }

    std::string SerializeEditorSidecar() const {
        Json document;
        document["version"] = 1;
        Json nodes = Json::object();
        for (const auto& group : definition.groups) {
            Json entry;
            auto position = graphState.positions.find(group.id);
            if (position != graphState.positions.end()) {
                entry["x"] = position->second.x;
                entry["y"] = position->second.y;
            } else {
                entry["x"] = 0.0;
                entry["y"] = 0.0;
            }
            const auto name = displayNames.find(group.id);
            if (name != displayNames.end() && !name->second.empty() && name->second != group.id)
                entry["display_name"] = name->second;
            nodes[group.id] = std::move(entry);
        }
        document["nodes"] = std::move(nodes);
        document["view"] = {
            {"pan_x", graphState.panTarget.x}, {"pan_y", graphState.panTarget.y}, {"zoom", graphState.zoomTarget}};
        document["preview"] = {
            {"wireframe", previewSettings.wireframe},
            {"shaded_wireframe", previewSettings.shadedWireframe},
            {"show_grid", previewSettings.showGrid},
            {"wind_preview", previewSettings.windPreview},
            {"highlight_selection", previewSettings.highlightSelection},
            {"foliage_only", previewSettings.foliageOnly},
            {"branches_only", previewSettings.branchesOnly},
            {"card_wireframe", previewSettings.cardWireframe},
            {"show_debug_markers", previewSettings.showDebugMarkers},
            {"isolate_selected", previewSettings.isolateSelected},
            {"show_canopy_envelope", previewSettings.showCanopyEnvelope},
            {"show_branch_skeleton", previewSettings.showBranchSkeleton},
            {"show_whorl_levels", previewSettings.showWhorlLevels},
            {"show_attachments", previewSettings.showAttachments},
            {"show_ground_plane", previewSettings.showGroundPlane},
            {"respect_backface_culling", previewSettings.respectBackfaceCulling},
            {"background", Vec3Json(previewSettings.background)},
            {"light_direction", Vec3Json(previewSettings.lightDirection)},
        };
        return document.dump(2) + '\n';
    }

    void ApplyEditorSidecar(const Json& document) {
        if (!document.is_object()) return;
        const auto nodesIt = document.find("nodes");
        if (nodesIt != document.end() && nodesIt->is_object()) {
            for (auto it = nodesIt->begin(); it != nodesIt->end(); ++it) {
                if (FindGroup(it.key()) < 0) continue;
                if (!it->is_object()) continue;
                float x = 0.0f;
                float y = 0.0f;
                if (JsonNumber(*it, "x", x) && JsonNumber(*it, "y", y)) {
                    graphState.positions[it.key()] = ImVec2(x, y);
                }
                const auto nameIt = it->find("display_name");
                if (nameIt != it->end() && nameIt->is_string()) {
                    const std::string name = nameIt->get<std::string>();
                    if (!name.empty() && name != it.key()) displayNames[it.key()] = name;
                    else displayNames.erase(it.key());
                }
            }
        }
        const auto viewIt = document.find("view");
        if (viewIt != document.end() && viewIt->is_object()) {
            float panX = graphState.pan.x;
            float panY = graphState.pan.y;
            float zoom = graphState.zoom;
            if (JsonNumber(*viewIt, "pan_x", panX)) graphState.pan.x = graphState.panTarget.x = panX;
            if (JsonNumber(*viewIt, "pan_y", panY)) graphState.pan.y = graphState.panTarget.y = panY;
            if (JsonNumber(*viewIt, "zoom", zoom)) graphState.zoom = graphState.zoomTarget = std::clamp(zoom, 0.35f, 2.4f);
            graphState.smoothingInitialized = true;
        }
        const auto previewIt = document.find("preview");
        if (previewIt != document.end() && previewIt->is_object()) {
            JsonBool(*previewIt, "wireframe", previewSettings.wireframe);
            JsonBool(*previewIt, "shaded_wireframe", previewSettings.shadedWireframe);
            JsonBool(*previewIt, "show_grid", previewSettings.showGrid);
            JsonBool(*previewIt, "wind_preview", previewSettings.windPreview);
            JsonBool(*previewIt, "highlight_selection", previewSettings.highlightSelection);
            JsonBool(*previewIt, "foliage_only", previewSettings.foliageOnly);
            JsonBool(*previewIt, "branches_only", previewSettings.branchesOnly);
            JsonBool(*previewIt, "card_wireframe", previewSettings.cardWireframe);
            JsonBool(*previewIt, "show_debug_markers", previewSettings.showDebugMarkers);
            JsonBool(*previewIt, "isolate_selected", previewSettings.isolateSelected);
            JsonBool(*previewIt, "show_canopy_envelope", previewSettings.showCanopyEnvelope);
            JsonBool(*previewIt, "show_branch_skeleton", previewSettings.showBranchSkeleton);
            JsonBool(*previewIt, "show_whorl_levels", previewSettings.showWhorlLevels);
            JsonBool(*previewIt, "show_attachments", previewSettings.showAttachments);
            JsonBool(*previewIt, "show_ground_plane", previewSettings.showGroundPlane);
            JsonBool(*previewIt, "respect_backface_culling", previewSettings.respectBackfaceCulling);
            if (previewSettings.foliageOnly && previewSettings.branchesOnly) previewSettings.branchesOnly = false;
            const auto background = previewIt->find("background");
            if (background != previewIt->end()) JsonVec3(*background, previewSettings.background);
            const auto light = previewIt->find("light_direction");
            if (light != previewIt->end()) JsonVec3(*light, previewSettings.lightDirection);
            shadingSelection = previewSettings.wireframe ? (previewSettings.shadedWireframe ? 2 : 1) : 0;
        }
    }

    bool LoadEditorSidecar(std::string_view definitionPath) {
        const std::string sidecar = EditorSidecarPath(definitionPath);
        if (sidecar.empty()) return false;
        auto& vfs = VirtualFileSystem::Get();
        if (!vfs.Exists(sidecar)) return false;
        const auto size = vfs.FileSize(sidecar);
        if (!size || *size == 0 || *size > MaxEditorSidecarBytes) return false;
        const auto bytes = vfs.ReadFile(sidecar);
        if (bytes.size() != *size) return false;
        try {
            const Json document = Json::parse(bytes.begin(), bytes.end());
            ApplyEditorSidecar(document);
            return true;
        } catch (const Json::exception&) {
            // Corrupt editor metadata must never prevent loading the source .gtree.
            return false;
        }
    }

    bool SaveEditorSidecar(std::string_view definitionPath, std::string* error) const {
        const std::string sidecar = EditorSidecarPath(definitionPath);
        if (sidecar.empty()) return true;
        std::string text;
        try {
            text = SerializeEditorSidecar();
        } catch (const Json::exception& exception) {
            if (error) *error = std::string("Could not encode editor metadata: ") + exception.what();
            return false;
        }
        if (!VirtualFileSystem::Get().WriteFile(sidecar, text.data(), text.size())) {
            if (error) *error = "Could not write editor metadata: " + sidecar;
            return false;
        }
        return true;
    }

    bool SaveWorkspaceSettingsImpl(std::string_view requestedPath, std::string* error) {
        const std::string target = requestedPath.empty() ? std::string(WorkspaceSettingsPath) : std::string(requestedPath);
        Json document;
        document["version"] = 1;
        document["show_preset_browser"] = workspace.showPresetBrowser;
        document["show_preview"] = workspace.showPreview;
        document["show_graph"] = workspace.showGraph;
        document["show_inspector"] = workspace.showInspector;
        document["show_materials"] = workspace.showMaterials;
        document["show_stats"] = workspace.showStats;
        document["show_atlas_editor"] = workspace.showAtlasEditor;
        document["hierarchy_mode"] = workspace.hierarchyMode;
        document["left_width"] = workspace.leftWidth;
        document["inspector_width"] = workspace.inspectorWidth;
        document["graph_fraction"] = workspace.graphFraction;
        document["materials_fraction"] = workspace.materialsFraction;
        std::string text;
        try {
            text = document.dump(2) + '\n';
        } catch (const Json::exception& exception) {
            if (error) *error = std::string("Could not encode workspace layout: ") + exception.what();
            return false;
        }
        if (!VirtualFileSystem::Get().WriteFile(target, text.data(), text.size())) {
            if (error) *error = "Could not write workspace layout: " + target;
            return false;
        }
        workspaceDirty = false;
        return true;
    }

    bool LoadWorkspaceSettingsImpl(std::string_view requestedPath, std::string* error) {
        const std::string target = requestedPath.empty() ? std::string(WorkspaceSettingsPath) : std::string(requestedPath);
        auto& vfs = VirtualFileSystem::Get();
        if (!vfs.Exists(target)) {
            if (error) error->clear();
            return false;
        }
        const auto size = vfs.FileSize(target);
        if (!size || *size == 0 || *size > MaxEditorSidecarBytes) {
            if (error) *error = "Workspace layout sidecar is invalid: " + target;
            return false;
        }
        const auto bytes = vfs.ReadFile(target);
        if (bytes.size() != *size) {
            if (error) *error = "Could not read workspace layout: " + target;
            return false;
        }
        try {
            const Json document = Json::parse(bytes.begin(), bytes.end());
            if (!document.is_object()) return false;
            GroveWorkspaceLayout loaded = workspace;
            JsonBool(document, "show_preset_browser", loaded.showPresetBrowser);
            JsonBool(document, "show_preview", loaded.showPreview);
            JsonBool(document, "show_graph", loaded.showGraph);
            JsonBool(document, "show_inspector", loaded.showInspector);
            JsonBool(document, "show_materials", loaded.showMaterials);
            JsonBool(document, "show_stats", loaded.showStats);
            JsonBool(document, "show_atlas_editor", loaded.showAtlasEditor);
            JsonBool(document, "hierarchy_mode", loaded.hierarchyMode);
            float value = 0.0f;
            if (JsonNumber(document, "left_width", value)) loaded.leftWidth = std::clamp(value, 160.0f, 520.0f);
            if (JsonNumber(document, "inspector_width", value)) loaded.inspectorWidth = std::clamp(value, 220.0f, 640.0f);
            if (JsonNumber(document, "graph_fraction", value)) loaded.graphFraction = std::clamp(value, 0.20f, 0.72f);
            if (JsonNumber(document, "materials_fraction", value)) loaded.materialsFraction = std::clamp(value, 0.18f, 0.60f);
            workspace = loaded;
            workspaceDirty = false;
            if (error) error->clear();
            return true;
        } catch (const Json::exception& exception) {
            if (error) *error = std::string("Malformed workspace layout: ") + exception.what();
            return false;
        }
    }

    void Reset() {
        definition = BlankDefinition();
        path = "assets/grove/trees/untitled.gtree";
        undoStack.clear();
        redoStack.clear();
        interactionStart.reset();
        selectedId = "tree";
        status.clear();
        statusError = false;
        displayNames.clear();
        graphCanvas.ResetRuntime();
        graphState = GraphCanvasState{};
        graphModel = GraphCanvasModel{};
        graphModelDirty = true;
        projectDefinitions.clear();
        selectedProjectDefinition.clear();
        projectDefinitionsLoaded = false;
        openNodes.clear();
        previewVariant = 0;
        previewLod = 0;
        previewSettings = GrovePreviewSettings{};
        shadingSelection = 0;
        yaw = 0.65f;
        pitch = 0.22f;
        distance = 12.0f;
        target = {0.0f, 0.0f, 4.0f};
        frameSelectedRequested = false;
        frameTreeRequested = false;
        previewCommittedWidth = 0;
        previewCommittedHeight = 0;
        previewPendingWidth = 0;
        previewPendingHeight = 0;
        previewPendingSince = 0.0;
        previewDirty = true;
        previewValid = false;
        previewError.clear();
        previewData = {};
        previewWarnings.clear();
        previewDefinitionHash = 0;
        previewGenerationCount = 0;
        lastPreviewGenerationMs = 0.0;
        compileStatus[0] = '\0';
        compileStatusError = false;
        compilePopupRequested = false;
        previewSettingsPopupRequested = false;
        workspaceMenuRequested = false;
        panelMenuRequested = false;
        workspace = GroveWorkspaceLayout{};
        workspaceDirty = false;
        SyncBuffers();
        SyncCompileBuffers();
        LayoutMissingNodes();
        graphState.frameAllRequested = true;
    }

    void NewTree() {
        Reset();
        SetStatus("New tree created. Add a trunk or root through the node graph or species browser.");
    }

    void LoadPreset(Grove::ProceduralPreset preset,
                    std::string_view textureDirectory = "assets/grove/procedural/textures") {
        std::string textureError;
        if (!textureDirectory.empty() &&
            !Grove::WritePresetPlaceholderTextures(preset, textureDirectory, &textureError)) {
            SetStatus(textureError, true);
        }
        definition = Grove::MakeProceduralPreset(preset, textureDirectory);
        path = "assets/grove/trees/" + definition.id + ".gtree";
        undoStack.clear();
        redoStack.clear();
        interactionStart.reset();
        selectedId = "trunk";
        if (FindGroup(selectedId) < 0) selectedId = "tree";
        openNodes.clear();
        displayNames.clear();
        graphState = GraphCanvasState{};
        graphCanvas.ResetRuntime();
        const bool sidecarLoaded = LoadEditorSidecar(path);
        graphState.selection.clear();
        if (FindGroup(selectedId) >= 0) graphState.selection.insert(selectedId);
        SyncBuffers();
        SyncCompileBuffers();
        RebuildGraphModel();
        GraphCanvas::EnsurePositions(graphModel, graphState);
        if (!sidecarLoaded) graphState.frameAllRequested = true;
        compileStatus[0] = '\0';
        compileStatusError = false;
        previewVariant = 0;
        previewLod = 0;
        previewDirty = true;
        previewValid = false;
        previewError.clear();
        previewData = {};
        previewWarnings.clear();
        SetStatus("Loaded " + std::string(Grove::ProceduralPresetName(preset)) + " preset.");
    }

    void SetDefinition(Grove::ProceduralTreeDefinition value, std::string newPath = {}) {
        definition = std::move(value);
        const bool pathChanged = !newPath.empty() && newPath != path;
        if (!newPath.empty()) path = std::move(newPath);
        undoStack.clear();
        redoStack.clear();
        interactionStart.reset();
        selectedId = "tree";
        SelectFallback();
        openNodes.clear();
        bool sidecarLoaded = false;
        if (pathChanged) {
            displayNames.clear();
            graphState.positions.clear();
            graphState.pan = graphState.panTarget = ImVec2(0.0f, 0.0f);
            graphState.zoom = graphState.zoomTarget = 1.0f;
            graphState.smoothingInitialized = false;
            sidecarLoaded = LoadEditorSidecar(path);
        }
        PruneMetadata();
        SyncBuffers();
        SyncCompileBuffers();
        graphState.selection.clear();
        if (FindGroup(selectedId) >= 0) graphState.selection.insert(selectedId);
        RebuildGraphModel();
        GraphCanvas::EnsurePositions(graphModel, graphState);
        if (pathChanged && !sidecarLoaded) graphState.frameAllRequested = true;
        previewVariant = 0;
        previewLod = 0;
        previewDirty = true;
        previewValid = false;
        previewError.clear();
        previewData = {};
        previewWarnings.clear();
    }

    bool LoadDefinition(std::string_view requestedPath, std::string* error = nullptr) {
        const auto loaded = Grove::ProceduralTreeDefinition::Load(requestedPath);
        if (!loaded) {
            if (error) *error = loaded.error;
            SetStatus(loaded.error, true);
            return false;
        }
        definition = *loaded.definition;
        path = std::string(requestedPath);
        undoStack.clear();
        redoStack.clear();
        interactionStart.reset();
        selectedId = "tree";
        openNodes.clear();
        displayNames.clear();
        graphState = GraphCanvasState{};
        graphCanvas.ResetRuntime();
        const bool sidecarLoaded = LoadEditorSidecar(path);
        PruneMetadata();
        SelectFallback();
        SyncBuffers();
        SyncCompileBuffers();
        RebuildGraphModel();
        GraphCanvas::EnsurePositions(graphModel, graphState);
        if (!sidecarLoaded) graphState.frameAllRequested = true;
        compileStatus[0] = '\0';
        compileStatusError = false;
        previewVariant = 0;
        previewLod = 0;
        previewDirty = true;
        previewValid = false;
        previewError.clear();
        previewData = {};
        previewWarnings.clear();
        SetStatus("Loaded " + path + ".");
        if (error) error->clear();
        return true;
    }

    bool SaveDefinition(std::string_view requestedPath, std::string* error = nullptr) {
        std::string localError;
        if (!definition.Save(requestedPath, &localError)) {
            if (error) *error = localError;
            SetStatus(localError, true);
            return false;
        }
        const std::string newPath(requestedPath);
        if (!SaveEditorSidecar(newPath, &localError)) {
            if (error) *error = localError;
            SetStatus(localError, true);
            return false;
        }
        path = newPath;
        SyncBuffers();
        SetStatus("Saved " + path + ".");
        if (error) error->clear();
        return true;
    }

    bool Undo() {
        if (undoStack.empty()) return false;
        const Snapshot current = Capture();
        Snapshot target = std::move(undoStack.back());
        undoStack.pop_back();
        const bool definitionChanged = target.definitionJson != current.definitionJson;
        const bool namesChanged = target.displayNames != current.displayNames;
        definition = std::move(target.definition);
        graphState.positions = std::move(target.positions);
        displayNames = std::move(target.displayNames);
        redoStack.push_back(current);
        if (definitionChanged) {
            previewDirty = true;
            previewValid = false;
        }
        if (definitionChanged || namesChanged) graphModelDirty = true;
        PruneMetadata();
        SelectFallback();
        SyncBuffers();
        SetStatus("Undo.");
        return true;
    }

    bool Redo() {
        if (redoStack.empty()) return false;
        const Snapshot current = Capture();
        Snapshot target = std::move(redoStack.back());
        redoStack.pop_back();
        const bool definitionChanged = target.definitionJson != current.definitionJson;
        const bool namesChanged = target.displayNames != current.displayNames;
        definition = std::move(target.definition);
        graphState.positions = std::move(target.positions);
        displayNames = std::move(target.displayNames);
        undoStack.push_back(current);
        if (definitionChanged) {
            previewDirty = true;
            previewValid = false;
        }
        if (definitionChanged || namesChanged) graphModelDirty = true;
        PruneMetadata();
        SelectFallback();
        SyncBuffers();
        SetStatus("Redo.");
        return true;
    }

    void RandomizeTreeSeed() {
        const Snapshot before = Capture();
        const uint64_t now = static_cast<uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        definition.seed = Mix64(now ^ definition.seed ^ 0x9e3779b97f4a7c15ULL);
        PushUndo(before);
        previewDirty = true;
        graphModelDirty = true;
        SetStatus("Randomized tree seed.");
    }

    Grove::ProceduralGroup MakeGroup(Grove::ProceduralGroupKind kind, const std::string& id,
                                     const std::string& parentId, Grove::ProceduralGroupKind parentKind) const {
        Grove::ProceduralGroup group;
        group.id = id;
        group.kind = kind;
        group.parent = parentId;
        group.material = (kind == Grove::ProceduralGroupKind::Foliage ||
                          kind == Grove::ProceduralGroupKind::GroundClump) ? "foliage" : "bark";
        group.growthCurve = Grove::DistributionCurve::Linear(1.0, 0.9);
        group.branchAngle = {40.0, 72.0};
        group.azimuth = {0.0, 360.0};
        group.scaleVariation = {0.8, 1.2};
        group.orientationVariation = 20.0;
        group.attachStart = 0.2;
        group.attachEnd = 0.9;
        group.count = {1.0, 1.0};
        switch (kind) {
            case Grove::ProceduralGroupKind::Trunk:
                group.length = {5.0, 5.0};
                group.baseRadius = 0.20;
                group.tipRadius = 0.05;
                group.taper = 0.85;
                group.radialResolution = 6;
                group.longitudinalResolution = 4;
                group.curvature = 0.12;
                group.directionalNoise = 0.15;
                group.windStart = 0.02;
                group.windEnd = 0.22;
                break;
            case Grove::ProceduralGroupKind::Root:
                group.length = {1.0, 1.8};
                group.baseRadius = 0.12;
                group.tipRadius = 0.02;
                group.taper = 0.7;
                group.radialResolution = 5;
                group.longitudinalResolution = 2;
                group.curvature = 0.25;
                group.directionalNoise = 0.2;
                group.gravity = 0.35;
                group.count = {3.0, 5.0};
                group.attachStart = 0.0;
                group.attachEnd = 1.0;
                group.scaleVariation = {0.75, 1.25};
                group.windStart = 0.02;
                group.windEnd = 0.18;
                break;
            case Grove::ProceduralGroupKind::Twig:
                group.length = {0.7, 1.3};
                group.baseRadius = 0.018;
                group.tipRadius = 0.005;
                group.taper = 0.8;
                group.radialResolution = 4;
                group.longitudinalResolution = 2;
                group.curvature = 0.15;
                group.directionalNoise = 0.12;
                group.gravity = 0.12;
                group.count = {2.0, 4.0};
                group.attachStart = 0.3;
                group.attachEnd = 1.0;
                group.branchAngle = {35.0, 65.0};
                group.windStart = 0.5;
                group.windEnd = 0.8;
                break;
            case Grove::ProceduralGroupKind::Branch:
                group.length = {1.6, 2.8};
                group.baseRadius = 0.055;
                group.tipRadius = 0.014;
                group.taper = 0.8;
                group.radialResolution = 5;
                group.longitudinalResolution = 3;
                group.curvature = 0.18;
                group.directionalNoise = 0.12;
                group.gravity = 0.22;
                group.count = {4.0, 6.0};
                group.attachStart = 0.2;
                group.attachEnd = 0.9;
                group.windStart = 0.30;
                group.windEnd = 0.60;
                break;
            case Grove::ProceduralGroupKind::Foliage:
                group.length = {1.0, 1.0};
                group.baseRadius = 0.08;
                group.tipRadius = 0.01;
                group.count = {3.0, 5.0};
                group.attachStart = 0.2;
                group.attachEnd = 1.0;
                group.growthCurve = Grove::DistributionCurve::Linear(1.0, 0.8);
                group.scaleVariation = {0.8, 1.2};
                group.orientationVariation = 30.0;
                group.foliageDensity = 1.0;
                group.cardWidth = 1.2;
                group.cardHeight = 1.0;
                group.cardMode = Grove::FoliageCardMode::SingleQuad;
                group.bendAmount = 0.25;
                group.foldAngle = 45.0;
                group.cardSegments = 2;
                group.preserveAspect = true;
                group.randomRotation = true;
                group.horizontalMirror = true;
                group.surfaceAlignment = 0.85;
                group.cardOrientation = 0.0;
                group.attachmentPivotU = 0.5;
                group.attachmentPivotV = 1.0;
                group.overrideAtlasPivot = false;
                group.arrangement = Grove::FoliageArrangement::Random;
                group.tipClustering = 0.15;
                group.radialSpread = 0.15;
                group.spacingJitter = 0.20;
                group.upwardBias = 0.25;
                group.gravity = 0.10;
                group.windStart = 0.62;
                group.windEnd = 1.0;
                group.material = "foliage";
                break;
            case Grove::ProceduralGroupKind::Mesh:
                group.count = {1.0, 1.0};
                group.attachStart = 0.2;
                group.attachEnd = 0.9;
                group.branchAngle = {45.0, 75.0};
                group.pivot = "base";
                group.windStart = 0.3;
                group.windEnd = 0.6;
                group.material = "bark";
                break;
            case Grove::ProceduralGroupKind::GroundClump:
                group.count = {7.0, 9.0};
                group.clumpShape = Grove::GroundClumpShape::Cluster;
                group.clumpRadius = 0.30;
                group.bladeWidth = {0.035, 0.06};
                group.bladeHeight = {0.35, 0.70};
                group.baseSpread = 0.35;
                group.curvature = 0.18;
                group.heightVariation = 0.3;
                group.radialArrangement = 0.6;
                group.groundEmbedding = 0.01;
                group.windStart = 0.05;
                group.windEnd = 1.0;
                group.windFlexibility = 0.9;
                group.cardMode = Grove::FoliageCardMode::FoldedCard;
                group.cardSegments = 1;
                group.material = "foliage";
                break;
            case Grove::ProceduralGroupKind::MultiStem:
                group.length = {0.7, 1.0};
                group.baseRadius = 0.025;
                group.tipRadius = 0.006;
                group.taper = 0.8;
                group.radialResolution = 4;
                group.longitudinalResolution = 2;
                group.curvature = 0.10;
                group.directionalNoise = 0.08;
                group.count = {4.0, 5.0};
                group.scaleVariation = {0.8, 1.2};
                group.clumpRadius = 0.32;
                group.baseSpread = 0.65;
                group.windStart = 0.05;
                group.windEnd = 0.35;
                group.material = "bark";
                break;
            case Grove::ProceduralGroupKind::Tree:
                group.count = {1.0, 1.0};
                break;
        }
        if (parentKind == Grove::ProceduralGroupKind::Tree &&
            (kind == Grove::ProceduralGroupKind::Root || kind == Grove::ProceduralGroupKind::Mesh)) {
            group.attachStart = 0.0;
            group.attachEnd = 1.0;
            group.scaleVariation = {1.0, 1.0};
        }
        return group;
    }

    bool AddGroup(Grove::ProceduralGroupKind kind, std::string_view parentId) {
        const Snapshot before = Capture();
        std::string parent = parentId.empty() ? selectedId : std::string(parentId);
        const int parentIndex = FindGroup(parent);
        if (parentIndex < 0) {
            SetStatus("Select a valid parent group first.", true);
            return false;
        }
        const auto& parentGroup = definition.groups[static_cast<std::size_t>(parentIndex)];
        if (!ValidParent(kind, parentGroup.kind)) {
            SetStatus("That group kind cannot be parented under " + GroupKindTitle(parentGroup.kind) + ".", true);
            return false;
        }
        if (definition.groups.size() >= Grove::MaxProceduralGroups ||
            definition.groups.size() >= definition.budget.maxGroups) {
            SetStatus("Adding this group would exceed the configured max_groups budget.", true);
            return false;
        }
        const std::string id = UniqueId(MakeDefaultId(kind));
        definition.groups.push_back(MakeGroup(kind, id, parent, parentGroup.kind));
        if (kind == Grove::ProceduralGroupKind::Mesh) definition.groups.back().meshAssets.push_back("assets/grove/imported.glb");
        PushUndo(before);
        selectedId = id;
        graphState.selection.clear();
        graphState.selection.insert(id);
        previewDirty = true;
        graphModelDirty = true;
        LayoutMissingNodes();
        graphState.frameAllRequested = true;
        SetStatus("Added " + GroupKindTitle(kind) + " '" + id + "' under " + parent + ".");
        return true;
    }

    bool RemoveGroup(std::string_view id) {
        const int index = FindGroup(id);
        if (index < 0) return false;
        if (definition.groups[static_cast<std::size_t>(index)].kind == Grove::ProceduralGroupKind::Tree) {
            SetStatus("The tree root cannot be removed.", true);
            return false;
        }
        const Snapshot before = Capture();
        std::set<std::string> removed;
        removed.insert(std::string(id));
        bool grew = true;
        while (grew) {
            grew = false;
            for (const auto& group : definition.groups) {
                if (!removed.count(group.id) && removed.count(group.parent)) {
                    removed.insert(group.id);
                    grew = true;
                }
            }
        }
        const std::string parent = definition.groups[static_cast<std::size_t>(index)].parent;
        definition.groups.erase(std::remove_if(definition.groups.begin(), definition.groups.end(),
            [&](const Grove::ProceduralGroup& group) { return removed.count(group.id) > 0; }), definition.groups.end());
        for (const auto& removedId : removed) {
            displayNames.erase(removedId);
            graphState.positions.erase(removedId);
        }
        selectedId = parent.empty() ? "tree" : parent;
        SelectFallback();
        PushUndo(before);
        previewDirty = true;
        graphModelDirty = true;
        RebuildGraphModel();
        graphState.frameAllRequested = true;
        SetStatus("Removed group subtree (" + std::to_string(removed.size()) + " group" +
                  (removed.size() == 1 ? ")" : "s)") + ".");
        return true;
    }

    bool RemoveGroups(const std::set<std::string>& ids) {
        std::set<std::string> removable;
        bool skippedRoot = false;
        for (const auto& id : ids) {
            const auto* group = FindGroupPtr(id);
            if (!group) continue;
            if (group->kind == Grove::ProceduralGroupKind::Tree) {
                skippedRoot = true;
                continue;
            }
            removable.insert(id);
        }
        if (removable.empty()) {
            SetStatus(skippedRoot ? "The tree root cannot be removed." : "No group selected.", true);
            return false;
        }
        const Snapshot before = Capture();
        std::set<std::string> allRemoved;
        std::string fallback;
        for (const auto& id : removable) {
            const int index = FindGroup(id);
            if (index < 0) continue;
            if (fallback.empty()) fallback = definition.groups[static_cast<std::size_t>(index)].parent;
            allRemoved.insert(id);
            bool grew = true;
            while (grew) {
                grew = false;
                for (const auto& group : definition.groups) {
                    if (!allRemoved.count(group.id) && allRemoved.count(group.parent)) {
                        allRemoved.insert(group.id);
                        grew = true;
                    }
                }
            }
        }
        definition.groups.erase(std::remove_if(definition.groups.begin(), definition.groups.end(),
            [&](const Grove::ProceduralGroup& group) { return allRemoved.count(group.id) > 0; }), definition.groups.end());
        for (const auto& removedId : allRemoved) {
            displayNames.erase(removedId);
            graphState.positions.erase(removedId);
        }
        selectedId = fallback.empty() ? "tree" : fallback;
        SelectFallback();
        PushUndo(before);
        previewDirty = true;
        graphModelDirty = true;
        RebuildGraphModel();
        graphState.frameAllRequested = true;
        SetStatus("Removed " + std::to_string(allRemoved.size()) + " groups." +
                  (skippedRoot ? " The tree root was preserved." : ""));
        return true;
    }

    bool RemoveSelectedGroup() {
        if (selectedId.empty()) return false;
        return RemoveGroup(selectedId);
    }

    bool DuplicateSubtrees(const std::vector<std::string>& requestedRoots) {
        const Snapshot before = Capture();
        // Drop roots that are descendants of another selected root.
        std::vector<std::string> roots;
        for (const auto& root : requestedRoots) {
            if (FindGroup(root) < 0) continue;
            if (definition.groups[static_cast<std::size_t>(FindGroup(root))].kind == Grove::ProceduralGroupKind::Tree) continue;
            bool covered = false;
            for (const auto& other : requestedRoots) {
                if (other == root) continue;
                std::string cursor = root;
                int guard = 0;
                while (!cursor.empty() && guard++ < 256) {
                    const int idx = FindGroup(cursor);
                    if (idx < 0) break;
                    cursor = definition.groups[static_cast<std::size_t>(idx)].parent;
                    if (cursor == other) { covered = true; break; }
                }
                if (covered) break;
            }
            if (!covered && std::find(roots.begin(), roots.end(), root) == roots.end()) roots.push_back(root);
        }
        if (roots.empty()) {
            SetStatus("The tree root cannot be duplicated as a child.", true);
            return false;
        }
        std::map<std::string, std::string> replacements;
        std::set<std::string> included;
        for (const auto& root : roots) {
            included.insert(root);
            bool grew = true;
            while (grew) {
                grew = false;
                for (const auto& group : definition.groups) {
                    if (!included.count(group.id) && included.count(group.parent)) {
                        included.insert(group.id);
                        grew = true;
                    }
                }
            }
        }
        if (definition.groups.size() + included.size() > std::min<std::size_t>(Grove::MaxProceduralGroups, definition.budget.maxGroups)) {
            SetStatus("Duplication would exceed the configured max_groups budget.", true);
            return false;
        }
        std::vector<Grove::ProceduralGroup> subtree;
        for (const auto& group : definition.groups) {
            if (included.count(group.id)) subtree.push_back(group);
        }
        for (const auto& group : subtree) {
            const std::string base = group.id + "_copy";
            std::string candidate = base;
            int suffix = 2;
            while (FindGroup(candidate) >= 0 || replacements.count(candidate))
                candidate = base + "_" + std::to_string(suffix++);
            replacements.emplace(group.id, candidate);
        }
        std::vector<Grove::ProceduralGroup> copies;
        copies.reserve(subtree.size());
        std::string newSelection;
        for (const auto& group : subtree) {
            Grove::ProceduralGroup copy = group;
            copy.id = replacements.at(group.id);
            if (std::find(roots.begin(), roots.end(), group.id) != roots.end()) {
                copy.parent = group.parent;
                if (newSelection.empty()) newSelection = copy.id;
            } else {
                copy.parent = replacements.at(group.parent);
            }
            copies.push_back(std::move(copy));
        }
        definition.groups.insert(definition.groups.end(), copies.begin(), copies.end());
        selectedId = newSelection;
        graphState.selection.clear();
        if (!selectedId.empty()) graphState.selection.insert(selectedId);
        PushUndo(before);
        previewDirty = true;
        graphModelDirty = true;
        LayoutMissingNodes();
        graphState.frameSelectedRequested = true;
        SetStatus("Duplicated group subtree.");
        return true;
    }

    bool DuplicateGroup(std::string_view id) {
        return DuplicateSubtrees({std::string(id)});
    }

    bool DuplicateSelectedGroup() {
        if (selectedId.empty()) return false;
        return DuplicateSubtrees({selectedId});
    }

    bool DuplicateSelection(const std::set<std::string>& ids) {
        return DuplicateSubtrees(std::vector<std::string>(ids.begin(), ids.end()));
    }

    bool MoveSelectedGroup(int delta) {
        const int index = FindGroup(selectedId);
        if (index < 0 || delta == 0) return false;
        const auto& selected = definition.groups[static_cast<std::size_t>(index)];
        if (selected.kind == Grove::ProceduralGroupKind::Tree) return false;
        std::vector<int> siblings;
        for (std::size_t i = 0; i < definition.groups.size(); ++i) {
            if (definition.groups[i].parent == selected.parent) siblings.push_back(static_cast<int>(i));
        }
        const auto position = std::find(siblings.begin(), siblings.end(), index);
        if (position == siblings.end()) return false;
        const int targetPosition = static_cast<int>(position - siblings.begin()) + delta;
        if (targetPosition < 0 || targetPosition >= static_cast<int>(siblings.size())) return false;
        const Snapshot before = Capture();
        std::swap(definition.groups[static_cast<std::size_t>(index)],
                  definition.groups[static_cast<std::size_t>(siblings[static_cast<std::size_t>(targetPosition)])]);
        PushUndo(before);
        previewDirty = true;
        graphModelDirty = true;
        return true;
    }

    bool SetGroupEnabled(std::string_view id, bool enabled) {
        const int index = FindGroup(id);
        if (index < 0) return false;
        auto& group = definition.groups[static_cast<std::size_t>(index)];
        if (group.kind == Grove::ProceduralGroupKind::Tree) {
            SetStatus("The tree root is always active.", true);
            return false;
        }
        if (group.enabled == enabled) return true;
        const Snapshot before = Capture();
        group.enabled = enabled;
        PushUndo(before);
        previewDirty = true;
        graphModelDirty = true;
        RebuildGraphModel();
        SetStatus(std::string(enabled ? "Enabled " : "Disabled ") + group.id + ".");
        return true;
    }

    bool SetGroupFoliageAtlas(std::string_view id, std::string_view atlasPath) {
        const int index = FindGroup(id);
        if (index < 0) return false;
        auto& group = definition.groups[static_cast<std::size_t>(index)];
        if (group.kind != Grove::ProceduralGroupKind::Foliage) {
            SetStatus("Only foliage groups may reference a foliage atlas.", true);
            return false;
        }
        const std::string path(atlasPath);
        if (!path.empty()) {
            auto loaded = Grove::LoadFoliageAtlas(path);
            if (!loaded) {
                SetStatus(loaded.error, true);
                return false;
            }
        }
        if (group.foliageAtlas == path) return true;
        const Snapshot before = Capture();
        group.foliageAtlas = path;
        PushUndo(before);
        previewDirty = true;
        graphModelDirty = true;
        SetStatus(path.empty() ? "Cleared foliage atlas for '" + group.id + "'."
                               : "Assigned foliage atlas '" + path + "' to '" + group.id + "'.");
        return true;
    }

    bool SetGroupGrowthCurve(std::string_view id, const Grove::DistributionCurve& curve) {
        const int index = FindGroup(id);
        if (index < 0) return false;
        std::string error;
        if (!curve.Validate(&error)) {
            SetStatus("Invalid growth curve: " + error, true);
            return false;
        }
        auto& group = definition.groups[static_cast<std::size_t>(index)];
        if (group.growthCurve.points == curve.points) return true;
        const Snapshot before = Capture();
        group.growthCurve = curve;
        PushUndo(before);
        previewDirty = true;
        SetStatus("Updated growth curve for '" + group.id + "'.");
        return true;
    }

    bool SetGroupDisplayName(std::string_view id, std::string_view name) {
        const int index = FindGroup(id);
        if (index < 0) return false;
        const std::string key(id);
        const std::string value = std::string(name);
        if (value.empty() || value == key) {
            if (!displayNames.count(key)) return true;
        } else if (displayNames[key] == value) {
            return true;
        }
        const Snapshot before = Capture();
        if (value.empty() || value == key) displayNames.erase(key);
        else displayNames[key] = value;
        PushUndo(before);
        graphModelDirty = true;
        SetStatus("Renamed '" + key + "' to '" + (value.empty() ? key : value) + "'.");
        return true;
    }

    std::string GroupDisplayName(std::string_view id) const { return DefaultDisplayName(id); }

    bool CanReparentGroup(std::string_view id, std::string_view newParentId, std::string* error = nullptr) const {
        const auto fail = [&](std::string message) {
            if (error) *error = std::move(message);
            return false;
        };
        const int index = FindGroup(id);
        if (index < 0) return fail("Unknown group '" + std::string(id) + "'.");
        const auto& child = definition.groups[static_cast<std::size_t>(index)];
        if (child.kind == Grove::ProceduralGroupKind::Tree) return fail("The tree root cannot be reparented.");
        const int parentIndex = FindGroup(newParentId);
        if (parentIndex < 0) return fail("Unknown parent group '" + std::string(newParentId) + "'.");
        const auto& parent = definition.groups[static_cast<std::size_t>(parentIndex)];
        if (parent.id == child.id) return fail("A group cannot be its own parent.");
        if (child.parent == parent.id) return fail("'" + child.id + "' is already parented to '" + parent.id + "'.");
        if (!ValidParent(child.kind, parent.kind)) {
            return fail("A " + GroupKindTitle(child.kind) + " group cannot be parented under a " + GroupKindTitle(parent.kind) + ".");
        }
        // Reject cycles: the proposed parent must not be the child or a descendant of it.
        std::string cursor = parent.id;
        int guard = 0;
        while (!cursor.empty() && guard++ < 512) {
            if (cursor == child.id) return fail("Connection would create a parent-child cycle.");
            const int cursorIndex = FindGroup(cursor);
            if (cursorIndex < 0) break;
            cursor = definition.groups[static_cast<std::size_t>(cursorIndex)].parent;
        }
        // Reject reparents that exceed the configured depth budget.
        uint32_t newParentDepth = 0;
        cursor = parent.id;
        guard = 0;
        while (!cursor.empty() && guard++ < 512) {
            const int cursorIndex = FindGroup(cursor);
            if (cursorIndex < 0) break;
            const auto& current = definition.groups[static_cast<std::size_t>(cursorIndex)];
            if (current.parent.empty()) break;
            ++newParentDepth;
            cursor = current.parent;
        }
        uint32_t subtreeHeight = 0;
        std::function<void(const std::string&, uint32_t)> walkHeight = [&](const std::string& root, uint32_t depth) {
            subtreeHeight = std::max(subtreeHeight, depth);
            for (const auto& group : definition.groups) {
                if (group.parent == root) walkHeight(group.id, depth + 1);
            }
        };
        walkHeight(child.id, 1);
        const uint32_t maxDepth = std::min(definition.budget.maxDepth, Grove::MaxProceduralDepth);
        if (newParentDepth + subtreeHeight > maxDepth) {
            return fail("Connection would exceed the configured max_depth budget.");
        }
        if (error) error->clear();
        return true;
    }

    bool ReparentGroup(std::string_view id, std::string_view newParentId, std::string* error = nullptr) {
        std::string reason;
        if (!CanReparentGroup(id, newParentId, &reason)) {
            if (error) *error = reason;
            SetStatus(reason, true);
            return false;
        }
        const Snapshot before = Capture();
        auto& child = definition.groups[static_cast<std::size_t>(FindGroup(id))];
        child.parent = std::string(newParentId);
        PushUndo(before);
        previewDirty = true;
        graphModelDirty = true;
        RebuildGraphModel();
        SetStatus("Reparented '" + child.id + "' under '" + std::string(newParentId) + "'.");
        if (error) error->clear();
        return true;
    }

    bool SetNodePosition(std::string_view id, float x, float y) {
        if (FindGroup(id) < 0) return false;
        if (!FiniteFloat(x) || !FiniteFloat(y)) return false;
        const std::string key(id);
        const auto existing = graphState.positions.find(key);
        if (existing != graphState.positions.end() && existing->second.x == x && existing->second.y == y) return true;
        const Snapshot before = Capture();
        graphState.positions[key] = ImVec2(x, y);
        PushUndo(before);
        return true;
    }

    bool NodePosition(std::string_view id, float& x, float& y) const {
        const auto it = graphState.positions.find(std::string(id));
        if (it == graphState.positions.end()) return false;
        x = it->second.x;
        y = it->second.y;
        return true;
    }

    void AutoLayoutGraph() {
        RebuildGraphModel();
        const Snapshot before = Capture();
        GraphCanvas::AutoLayout(graphModel, graphState);
        const Snapshot after = Capture();
        if (!SameSnapshot(before, after)) {
            undoStack.push_back(before);
            if (undoStack.size() > 128) undoStack.erase(undoStack.begin());
            redoStack.clear();
        }
        graphState.frameAllRequested = true;
        SetStatus("Applied automatic hierarchical layout.");
    }

    void FrameAllGraph() {
        RebuildGraphModel();
        GraphCanvas::FrameAll(graphModel, graphState, graphState.lastCanvasSize);
    }

    void FrameSelectedGraph() {
        RebuildGraphModel();
        GraphCanvas::FrameSelected(graphModel, graphState, graphState.lastCanvasSize);
    }

    void SetSelectedGroup(std::string_view id) {
        if (FindGroup(id) >= 0) {
            selectedId = std::string(id);
            SyncGraphFromPrimarySelection();
        }
    }

    void SelectGroup(std::string_view id, bool additive) {
        if (FindGroup(id) < 0) return;
        if (additive) {
            std::string key(id);
            if (graphState.selection.count(key)) graphState.selection.erase(key);
            else graphState.selection.insert(key);
            if (graphState.selection.empty()) {
                selectedId.clear();
            } else if (!graphState.selection.count(selectedId)) {
                selectedId = key;
            }
        } else {
            selectedId = std::string(id);
            graphState.selection.clear();
            graphState.selection.insert(selectedId);
        }
    }

    std::vector<std::string> SelectedGroupIds() const {
        return std::vector<std::string>(graphState.selection.begin(), graphState.selection.end());
    }

    std::vector<std::string> GraphNodeIds() const {
        RebuildGraphModelIfNeededConst();
        std::vector<std::string> ids;
        ids.reserve(graphModel.nodes.size());
        for (const auto& node : graphModel.nodes) ids.push_back(node.id);
        return ids;
    }

    std::size_t GraphLinkCount() const {
        RebuildGraphModelIfNeededConst();
        return graphModel.links.size();
    }

    void RebuildGraphModelIfNeededConst() const {
        if (graphModelDirty) const_cast<Impl*>(this)->RebuildGraphModel();
    }

    std::string EditorMetadataPath() const { return EditorSidecarPath(path); }

    const GroveWorkspaceLayout& WorkspaceLayout() const { return workspace; }

    void SetWorkspaceLayout(const GroveWorkspaceLayout& layout) {
        workspace = layout;
        workspace.leftWidth = std::clamp(workspace.leftWidth, 160.0f, 520.0f);
        workspace.inspectorWidth = std::clamp(workspace.inspectorWidth, 220.0f, 640.0f);
        workspace.graphFraction = std::clamp(workspace.graphFraction, 0.20f, 0.72f);
        workspace.materialsFraction = std::clamp(workspace.materialsFraction, 0.18f, 0.60f);
        workspaceDirty = true;
    }

    void ResetWorkspaceLayout() {
        const bool maximized = workspace.previewMaximized;
        workspace = GroveWorkspaceLayout{};
        workspace.previewMaximized = maximized;
        workspaceDirty = true;
        SetStatus("Workspace layout reset.");
    }

    const GrovePreviewSettings& PreviewSettings() const { return previewSettings; }

    void SetPreviewSettings(const GrovePreviewSettings& settings) {
        previewSettings = settings;
        shadingSelection = previewSettings.wireframe ? (previewSettings.shadedWireframe ? 2 : 1) : 0;
        workspaceDirty = true;
    }

    std::string PreviewSelectedGroup() const {
        if (selectedId.empty()) return {};
        const auto* group = FindGroupPtr(selectedId);
        if (!group || group->kind == Grove::ProceduralGroupKind::Tree) return {};
        return selectedId;
    }

    std::string PreviewHighlightGroup() const {
        if (!previewSettings.highlightSelection) return {};
        return PreviewSelectedGroup();
    }

    bool SaveWorkspaceSettings(std::string_view target, std::string* error = nullptr) {
        return SaveWorkspaceSettingsImpl(target, error);
    }

    bool LoadWorkspaceSettings(std::string_view target, std::string* error = nullptr) {
        return LoadWorkspaceSettingsImpl(target, error);
    }

    uint64_t PreviewRequestHash() const {
        return Mix64(previewDefinitionHash ^ Mix64(static_cast<uint64_t>(previewVariant) + 1) ^
                     Mix64(static_cast<uint64_t>(previewLod) + 1));
    }

    bool EnsurePreview() {
        if (previewDirty) RegeneratePreview();
        return previewValid;
    }

    void RegeneratePreview() {
        previewDirty = false;
        if (previewVariant < 0) previewVariant = 0;
        if (previewVariant >= static_cast<int>(definition.variants))
            previewVariant = std::max(0, static_cast<int>(definition.variants) - 1);
        if (previewLod < 0) previewLod = 0;
        if (previewLod >= static_cast<int>(definition.lod.count))
            previewLod = std::max(0, static_cast<int>(definition.lod.count) - 1);
        const auto start = std::chrono::steady_clock::now();
        const std::string serialized = definition.ToJson();
        uint64_t atlasHash = 0;
        {
            std::set<std::string> visitedAtlases;
            for (const auto& group : definition.groups) {
                if (group.foliageAtlas.empty() || !visitedAtlases.insert(group.foliageAtlas).second) continue;
                const auto bytes = VirtualFileSystem::Get().ReadFile(group.foliageAtlas);
                if (!bytes.empty()) {
                    atlasHash = Mix64(atlasHash ^ HashString64(std::string_view(bytes.data(), bytes.size())));
                }
            }
        }
        std::string materialError;
        if (!Grove::ResolveProceduralFoliageMaterials(definition, definition.materials, previewMaterials, &materialError)) {
            previewDefinitionHash = HashString64(serialized) ^ Mix64(atlasHash);
            previewValid = false;
            previewError = materialError;
            previewData = {};
            previewWarnings.clear();
            return;
        }
        auto generated = Grove::GenerateProceduralVariant(definition, static_cast<uint32_t>(previewVariant));
        previewDefinitionHash = HashString64(serialized) ^ Mix64(atlasHash);
        ++previewGenerationCount;
        lastPreviewGenerationMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        if (!generated) {
            previewValid = false;
            previewError = generated.error;
            previewData = {};
            previewWarnings.clear();
            return;
        }
        previewData = std::move(*generated.variant);
        previewWarnings = std::move(generated.warnings);
        previewLod = std::clamp(previewLod, 0, std::max(0, static_cast<int>(previewData.lods.size()) - 1));
        previewValid = true;
        previewError.clear();
    }

    void FrameBounds(const Grove::Bounds* bounds) {
        if (!bounds || bounds->min.x > bounds->max.x) return;
        const glm::vec3 center = (bounds->min + bounds->max) * 0.5f;
        const glm::vec3 extent = bounds->max - bounds->min;
        const float radius = std::max(0.25f, glm::length(extent) * 0.5f);
        target = center;
        distance = std::max(1.0f, radius * 2.8f);
        pitch = 0.22f;
    }

    void FrameSelected() {
        if (!previewValid || previewLod < 0 || previewLod >= static_cast<int>(previewData.lods.size())) return;
        const auto& lod = previewData.lods[static_cast<std::size_t>(previewLod)];
        const auto found = lod.groupBounds.find(selectedId);
        FrameBounds(found != lod.groupBounds.end() ? &found->second : &lod.bounds);
    }

    void FrameTree() {
        if (!previewValid || previewLod < 0 || previewLod >= static_cast<int>(previewData.lods.size())) return;
        const auto& lod = previewData.lods[static_cast<std::size_t>(previewLod)];
        FrameBounds(&lod.bounds);
    }

    std::string GroupSummary(const Grove::ProceduralGroup& group) const {
        switch (group.kind) {
            case Grove::ProceduralGroupKind::Tree: {
                std::string summary = FormatString("%u variants | %zu groups | seed %llu", definition.variants,
                                                   definition.groups.size(), static_cast<unsigned long long>(definition.seed));
                if (definition.canopy.Enabled())
                    summary += FormatString(" | %s canopy", CanopyShapeTitle(definition.canopy.shape));
                return summary;
            }
            case Grove::ProceduralGroupKind::Trunk:
                return FormatString("L %.2f-%.2f m | R %.3f -> %.3f", group.length.min, group.length.max,
                                    group.baseRadius, group.tipRadius);
            case Grove::ProceduralGroupKind::Root:
                return FormatString("x%g-%g | L %.2f-%.2f m", group.count.min, group.count.max,
                                    group.length.min, group.length.max);
            case Grove::ProceduralGroupKind::Branch:
            case Grove::ProceduralGroupKind::Twig: {
                std::string summary = FormatString("x%g-%g | L %.2f-%.2f m | %g-%g deg",
                                                   group.count.min, group.count.max, group.length.min,
                                                   group.length.max, group.branchAngle.min, group.branchAngle.max);
                if (group.branchDistribution != Grove::BranchDistribution::Random) {
                    const auto name = Grove::BranchDistributionName(group.branchDistribution);
                    summary += " | ";
                    summary.append(name.data(), name.size());
                }
                if (group.forkProbability > 0.0)
                    summary += FormatString(" | fork %.0f%%", group.forkProbability * 100.0);
                return summary;
            }
            case Grove::ProceduralGroupKind::Foliage: {
                std::string summary = FormatString("x%g-%g | %s %.2fx%.2f m", group.count.min, group.count.max,
                                                   CardModeTitle(group.cardMode), group.cardWidth, group.cardHeight);
                if (!group.foliageAtlas.empty()) summary += " | atlas";
                return summary;
            }
            case Grove::ProceduralGroupKind::Mesh:
                return group.meshAssets.empty() ? "No mesh asset"
                    : FormatString("%zu asset%s | %s", group.meshAssets.size(),
                                   group.meshAssets.size() == 1 ? "" : "s", group.meshAssets.front().c_str());
            case Grove::ProceduralGroupKind::GroundClump:
                return FormatString("%s | x%g-%g blades | R %.2f m | L %.2f-%.2f m",
                                    ClumpShapeTitle(group.clumpShape), group.count.min, group.count.max,
                                    group.clumpRadius, group.bladeHeight.min, group.bladeHeight.max);
            case Grove::ProceduralGroupKind::MultiStem:
                return FormatString("x%g-%g stems | L %.2f-%.2f m | R %.2f m",
                                    group.count.min, group.count.max, group.length.min, group.length.max,
                                    group.clumpRadius);
        }
        return {};
    }

    void RebuildGraphModel() {
        graphModel.nodes.clear();
        graphModel.links.clear();
        graphModel.nodes.reserve(definition.groups.size());
        graphModel.links.reserve(definition.groups.size());
        bool materialFound = false;
        for (const auto& group : definition.groups) {
            GraphCanvasNode node;
            node.id = group.id;
            node.title = DefaultDisplayName(group.id);
            node.typeName = GroupKindTitle(group.kind);
            node.summary = GroupSummary(group);
            node.icon = GroupKindIcon(group.kind);
            node.accent = GroupKindAccent(group.kind);
            node.enabled = group.enabled;
            node.root = group.kind == Grove::ProceduralGroupKind::Tree;
            node.hasInput = group.kind != Grove::ProceduralGroupKind::Tree;
            node.hasOutput = !IsLeafKind(group.kind);
            materialFound = false;
            for (const auto& material : definition.materials) {
                if (material.id == group.material) { materialFound = true; break; }
            }
            if (group.kind != Grove::ProceduralGroupKind::Tree) {
                if (!materialFound) {
                    node.warning = true;
                    node.status = "Material missing";
                }
                if (!group.enabled) {
                    node.status = "Disabled";
                } else if (group.kind == Grove::ProceduralGroupKind::Mesh && group.meshAssets.empty()) {
                    node.error = true;
                    node.status = "No mesh assets";
                } else if ((group.kind == Grove::ProceduralGroupKind::Branch ||
                            group.kind == Grove::ProceduralGroupKind::Twig ||
                            group.kind == Grove::ProceduralGroupKind::Foliage) &&
                           group.count.max <= 0.0) {
                    node.warning = true;
                    node.status = "Count is zero";
                } else if (group.kind == Grove::ProceduralGroupKind::Mesh || group.kind == Grove::ProceduralGroupKind::Foliage) {
                    for (const auto& child : definition.groups) {
                        if (child.parent == group.id) {
                            node.error = true;
                            node.status = "Leaf group has children";
                            break;
                        }
                    }
                }
                if (!node.error && !node.warning && group.kind != Grove::ProceduralGroupKind::Tree) {
                    const auto* parent = FindGroupPtr(group.parent);
                    if (!parent || !ValidParent(group.kind, parent->kind)) {
                        node.error = true;
                        node.status = "Invalid parent";
                    }
                }
            } else {
                std::string validationError;
                if (!definition.Validate(&validationError)) {
                    node.warning = true;
                    node.status = validationError;
                } else {
                    node.status = "Definition valid";
                }
            }
            graphModel.nodes.push_back(std::move(node));
            if (!group.parent.empty() && FindGroup(group.parent) >= 0) {
                graphModel.links.push_back({group.parent, group.id});
            }
        }
        graphModelDirty = false;
    }

    void RebuildGraphModelIfNeeded() {
        if (graphModelDirty) RebuildGraphModel();
    }

    void DrawHierarchy() {
        std::map<std::string, std::vector<const Grove::ProceduralGroup*>> children;
        const Grove::ProceduralGroup* root = nullptr;
        for (const auto& group : definition.groups) {
            if (group.kind == Grove::ProceduralGroupKind::Tree) root = &group;
            else children[group.parent].push_back(&group);
        }
        std::function<void(const Grove::ProceduralGroup*)> drawNode = [&](const Grove::ProceduralGroup* group) {
            if (!group) return;
            ImGui::PushID(group->id.c_str());
            if (group->kind != Grove::ProceduralGroupKind::Tree) {
                bool enabled = group->enabled;
                if (ImGui::Checkbox("##enabled", &enabled)) {
                    const int groupIndex = FindGroup(group->id);
                    if (groupIndex >= 0) definition.groups[static_cast<std::size_t>(groupIndex)].enabled = enabled;
                    graphModelDirty = true;
                }
                ImGui::SameLine();
            } else {
                ImGui::TextDisabled("*");
                ImGui::SameLine();
            }
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
                ImGuiTreeNodeFlags_DefaultOpen;
            if (group->id == selectedId || graphState.selection.count(group->id)) flags |= ImGuiTreeNodeFlags_Selected;
            const auto childIt = children.find(group->id);
            const bool hasChildren = childIt != children.end() && !childIt->second.empty();
            if (!hasChildren) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
            const std::string label = DefaultDisplayName(group->id);
            const bool open = ImGui::TreeNodeEx(group->id.c_str(), flags, "%s  [%s]",
                                                label.c_str(), GroupKindTitle(group->kind).c_str());
            if (ImGui::IsItemClicked()) SetSelectedGroup(group->id);
            if (open && hasChildren) {
                for (const auto* child : childIt->second) drawNode(child);
                ImGui::TreePop();
            }
            ImGui::PopID();
        };
        drawNode(root);
        ImGui::Separator();
        ImGui::Text("Selected: %s", selectedId.empty() ? "(none)" : DefaultDisplayName(selectedId).c_str());
        if (ImGui::Button("Add Child")) ImGui::OpenPopup("##AddGroupKind");
        ImGui::SameLine();
        if (ImGui::Button("Duplicate")) DuplicateSelectedGroup();
        ImGui::SameLine();
        if (ImGui::Button("Remove")) RemoveSelectedGroup();
        if (ImGui::BeginPopup("##AddGroupKind")) {
            const int selectedIndex = FindGroup(selectedId);
            const auto parentKind = selectedIndex >= 0
                ? definition.groups[static_cast<std::size_t>(selectedIndex)].kind
                : Grove::ProceduralGroupKind::Tree;
            bool any = false;
            for (const auto kind : {Grove::ProceduralGroupKind::Trunk, Grove::ProceduralGroupKind::Root,
                                    Grove::ProceduralGroupKind::Branch, Grove::ProceduralGroupKind::Twig,
                                    Grove::ProceduralGroupKind::Foliage, Grove::ProceduralGroupKind::Mesh}) {
                if (!ValidParent(kind, parentKind)) continue;
                any = true;
                if (ImGui::MenuItem(GroupKindTitle(kind).c_str())) {
                    AddGroup(kind, selectedId);
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!any) ImGui::TextDisabled("This group kind cannot have children");
            ImGui::EndPopup();
        }
        if (ImGui::Button("Move Up")) MoveSelectedGroup(-1);
        ImGui::SameLine();
        if (ImGui::Button("Move Down")) MoveSelectedGroup(1);
    }

    void DrawGraphModel() {
        RebuildGraphModelIfNeeded();
        GraphCanvasCallbacks callbacks;
        callbacks.onSelectionChanged = [&](const std::set<std::string>& selection) {
            (void)selection;
            SyncSelectionFromGraph();
        };
        callbacks.canReparent = [&](const std::string& child, const std::string& parent, std::string* error) {
            return CanReparentGroup(child, parent, error);
        };
        callbacks.onReparent = [&](const std::string& child, const std::string& parent, std::string* error) {
            return ReparentGroup(child, parent, error);
        };
        callbacks.onDelete = [&](const std::set<std::string>& selection) { RemoveGroups(selection); };
        callbacks.onDuplicate = [&](const std::set<std::string>& selection) { DuplicateSelection(selection); };
        callbacks.onToggleEnabled = [&](const std::string& id, bool enabled) { SetGroupEnabled(id, enabled); };
        callbacks.onRename = [&](const std::string& id, const std::string& name) { SetGroupDisplayName(id, name); };
        callbacks.onNodesMoved = [&]() {};
        callbacks.drawNodeContextMenu = [&](const std::string& id) {
            const auto* group = FindGroupPtr(id);
            if (!group) return;
            ImGui::TextDisabled("%s", DefaultDisplayName(id).c_str());
            ImGui::Separator();
            if (group->kind != Grove::ProceduralGroupKind::Tree && ImGui::MenuItem(group->enabled ? "Disable Group" : "Enable Group")) {
                SetGroupEnabled(id, !group->enabled);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::BeginMenu("Add Connected Child")) {
                bool any = false;
                for (const auto kind : {Grove::ProceduralGroupKind::Trunk, Grove::ProceduralGroupKind::Root,
                                        Grove::ProceduralGroupKind::Branch, Grove::ProceduralGroupKind::Twig,
                                        Grove::ProceduralGroupKind::Foliage, Grove::ProceduralGroupKind::Mesh}) {
                    if (!ValidParent(kind, group->kind)) continue;
                    any = true;
                    if (ImGui::MenuItem(GroupKindTitle(kind).c_str())) {
                        AddGroup(kind, id);
                        ImGui::CloseCurrentPopup();
                    }
                }
                if (!any) ImGui::TextDisabled("No valid child types");
                ImGui::EndMenu();
            }
            if (group->kind != Grove::ProceduralGroupKind::Tree && ImGui::MenuItem("Duplicate Subtree", "Ctrl+D")) {
                DuplicateGroup(id);
                ImGui::CloseCurrentPopup();
            }
            if (graphState.selection.size() > 1 && ImGui::MenuItem("Duplicate Selected")) {
                DuplicateSelection(graphState.selection);
                ImGui::CloseCurrentPopup();
            }
            if (group->kind != Grove::ProceduralGroupKind::Tree && ImGui::MenuItem("Delete Subtree", "Del")) {
                if (graphState.selection.size() > 1) RemoveGroups(graphState.selection);
                else RemoveGroup(id);
                ImGui::CloseCurrentPopup();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Frame Selected", "F")) {
                graphState.frameSelectedRequested = true;
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::MenuItem("Frame All", "Home")) {
                graphState.frameAllRequested = true;
                ImGui::CloseCurrentPopup();
            }
        };
        callbacks.drawEmptyContextMenu = [&]() {
            const int selectedIndex = FindGroup(selectedId);
            const auto parentKind = selectedIndex >= 0
                ? definition.groups[static_cast<std::size_t>(selectedIndex)].kind
                : Grove::ProceduralGroupKind::Tree;
            if (ImGui::BeginMenu("Add Child to Selected")) {
                bool any = false;
                for (const auto kind : {Grove::ProceduralGroupKind::Trunk, Grove::ProceduralGroupKind::Root,
                                        Grove::ProceduralGroupKind::Branch, Grove::ProceduralGroupKind::Twig,
                                        Grove::ProceduralGroupKind::Foliage, Grove::ProceduralGroupKind::Mesh}) {
                    if (!ValidParent(kind, parentKind)) continue;
                    any = true;
                    if (ImGui::MenuItem(GroupKindTitle(kind).c_str())) {
                        AddGroup(kind, selectedId);
                        ImGui::CloseCurrentPopup();
                    }
                }
                if (!any) ImGui::TextDisabled("Select a valid parent first");
                ImGui::EndMenu();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Auto Layout")) {
                AutoLayoutGraph();
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::MenuItem("Frame All", "Home")) {
                graphState.frameAllRequested = true;
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::MenuItem("Frame Selected", "F")) {
                graphState.frameSelectedRequested = true;
                ImGui::CloseCurrentPopup();
            }
        };
        graphCanvas.Draw(graphModel, graphState, callbacks);
    }

    void DrawGraphPanel() {
        RebuildGraphModelIfNeeded();
        ImGui::PushID("GroveGraphPanel");
        if (ImGui::RadioButton("Node Graph", !workspace.hierarchyMode)) workspace.hierarchyMode = false;
        ImGui::SameLine();
        if (ImGui::RadioButton("Hierarchy", workspace.hierarchyMode)) workspace.hierarchyMode = true;
        ImGui::SameLine();
        if (ImGui::Button("Auto Layout")) AutoLayoutGraph();
        ImGui::SameLine();
        if (ImGui::Button("Frame All")) graphState.frameAllRequested = true;
        ImGui::SameLine();
        if (ImGui::Button("Frame Selected")) graphState.frameSelectedRequested = true;
        ImGui::SameLine();
        if (ImGui::Button("Add Child")) ImGui::OpenPopup("##GraphAddChild");
        if (ImGui::BeginPopup("##GraphAddChild")) {
            const int selectedIndex = FindGroup(selectedId);
            const auto parentKind = selectedIndex >= 0
                ? definition.groups[static_cast<std::size_t>(selectedIndex)].kind
                : Grove::ProceduralGroupKind::Tree;
            bool any = false;
            for (const auto kind : {Grove::ProceduralGroupKind::Trunk, Grove::ProceduralGroupKind::Root,
                                    Grove::ProceduralGroupKind::Branch, Grove::ProceduralGroupKind::Twig,
                                    Grove::ProceduralGroupKind::Foliage, Grove::ProceduralGroupKind::Mesh}) {
                if (!ValidParent(kind, parentKind)) continue;
                any = true;
                if (ImGui::MenuItem(GroupKindTitle(kind).c_str())) {
                    AddGroup(kind, selectedId);
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!any) ImGui::TextDisabled("Select a valid parent first");
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%zu selected", graphState.selection.size());
        ImGui::Separator();
        if (workspace.hierarchyMode) {
            ImGui::BeginChild("##GroveHierarchyView", ImVec2(0.0f, 0.0f), false);
            DrawHierarchy();
            ImGui::EndChild();
        } else {
            DrawGraphModel();
        }
        ImGui::PopID();
    }

    void DrawMaterialInspector(bool* changedMarker = nullptr) {
        bool changed = false;
        if (ImGui::Button("Add Material")) {
            const std::string id = UniqueId("material");
            Grove::ProceduralMaterial material;
            material.id = id;
            material.baseColor = {0.5f, 0.5f, 0.5f, 1.0f};
            definition.materials.push_back(material);
            changed = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Add a new editable material to this tree definition");
        ImGui::Separator();
        int removeIndex = -1;
        for (std::size_t i = 0; i < definition.materials.size(); ++i) {
            auto& material = definition.materials[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::Text("Material: %s", material.id.c_str());
            ImGui::TextUnformatted("Base Color Texture");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputText("##BaseColorTexture", &material.baseColorTexture);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Portable project-relative PNG/JPEG path");
            if (ImGui::ColorEdit4("Base Color", &material.baseColor.x, ImGuiColorEditFlags_AlphaBar)) changed = true;
            if (DragFloatReset("Roughness", material.roughness, 0.85f, 0.02f, 0.0f, 1.0f)) changed = true;
            if (DragFloatReset("Metallic", material.metallic, 0.0f, 0.02f, 0.0f, 1.0f)) changed = true;
            if (ImGui::Checkbox("Double Sided", &material.doubleSided)) changed = true;
            if (ImGui::Checkbox("Alpha Masked", &material.alphaMasked)) changed = true;
            if (DragFloatReset("Alpha Cutoff", material.alphaCutoff, 0.5f, 0.01f, 0.01f, 1.0f)) changed = true;
            bool inUse = false;
            for (const auto& group : definition.groups) inUse = inUse || group.material == material.id;
            if (!inUse && definition.materials.size() > 1) {
                if (ImGui::SmallButton("Remove Material")) removeIndex = static_cast<int>(i);
            } else if (inUse) {
                ImGui::TextDisabled("In use by tree groups");
            }
            ImGui::Separator();
            ImGui::PopID();
        }
        if (removeIndex >= 0) {
            definition.materials.erase(definition.materials.begin() + removeIndex);
            changed = true;
        }
        if (changed && changedMarker) *changedMarker = true;
    }

    bool SectionHeader(const char* label, bool defaultOpen = true) {
        return ImGui::CollapsingHeader(label, defaultOpen ? ImGuiTreeNodeFlags_DefaultOpen : 0);
    }

    void DrawGeneralGroupSection(Grove::ProceduralGroup& group, const Grove::ProceduralGroup& defaults) {
        if (!SectionHeader("General")) return;
        const std::string id(group.id);
        std::string displayName = DefaultDisplayName(group.id);
        ImGui::SetNextItemWidth(-110.0f);
        if (ImGui::InputText("Display Name", &displayName)) {
            if (displayName.empty() || displayName == group.id) displayNames.erase(id);
            else displayNames[id] = displayName;
            graphModelDirty = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Editable node label stored in editor metadata; does not affect generation");
        ImGui::Text("Id: %s", group.id.c_str());
        ImGui::Text("Type: %s", GroupKindTitle(group.kind).c_str());
        ImGui::Text("Parent: %s", group.parent.empty() ? "(none)" : DefaultDisplayName(group.parent).c_str());
        if (group.kind != Grove::ProceduralGroupKind::Tree) {
            if (ImGui::Checkbox("Enabled", &group.enabled)) graphModelDirty = true;
            if (ResetButton("enabled")) { group.enabled = defaults.enabled; graphModelDirty = true; }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Disabled groups prune their entire subtree from generation");
        }
    }

    void DrawDistributionSection(Grove::ProceduralGroup& group, const Grove::ProceduralGroup& defaults) {
        if (!SectionHeader("Distribution")) return;
        if (group.kind == Grove::ProceduralGroupKind::Tree || group.kind == Grove::ProceduralGroupKind::Trunk) {
            ImGui::TextWrapped("Trunk placement is anchored at the tree origin.");
            return;
        }
        bool changed = false;
        if (group.kind == Grove::ProceduralGroupKind::GroundClump ||
            group.kind == Grove::ProceduralGroupKind::MultiStem) {
            RangeEditor(group.kind == Grove::ProceduralGroupKind::GroundClump ? "Blade Count" : "Stem Count",
                        group.count, 0.0, static_cast<double>(Grove::MaxProceduralCount), 1.0, true);
            if (ResetButton("count")) { group.count = defaults.count; changed = true; }
            if (group.kind == Grove::ProceduralGroupKind::GroundClump) {
                static const char* clumpItems[] = {"Cluster", "Tuft", "Tall Reeds", "Spreading", "Fan"};
                int clumpShape = static_cast<int>(group.clumpShape);
                ImGui::SetNextItemWidth(-165.0f);
                if (ImGui::Combo("Clump Shape", &clumpShape, clumpItems, 5)) {
                    group.clumpShape = static_cast<Grove::GroundClumpShape>(clumpShape);
                    changed = true;
                }
            }
            changed |= DragDoubleReset("Clump Radius (m)", group.clumpRadius, defaults.clumpRadius, 0.01, 0.005, 20.0,
                                       "%.3f", "Radius of the ground attachment region");
            changed |= DragDoubleReset("Base Spread", group.baseSpread, defaults.baseSpread, 0.01, 0.0, 1.0,
                                       "%.3f", "Outward lean/spread of stems or blades from their base");
            changed |= DragDoubleReset("Lean Direction (deg)", group.leanDirection, defaults.leanDirection, 1.0, 0.0, 360.0,
                                       "%.1f", "World azimuth of the dominant lean direction");
            if (group.kind == Grove::ProceduralGroupKind::GroundClump) {
                changed |= DragDoubleReset("Radial Arrangement", group.radialArrangement, defaults.radialArrangement, 0.01, 0.0, 1.0,
                                           "%.3f", "Blend between random and evenly spaced radial placement");
                changed |= DragDoubleReset("Ground Embedding (m)", group.groundEmbedding, defaults.groundEmbedding, 0.005, 0.0, 0.5,
                                           "%.3f", "Depth of the blade bases below the ground plane");
            }
            (void)changed;
            return;
        }
        if (group.kind != Grove::ProceduralGroupKind::Root) {
            changed |= RangeEditor("Count", group.count, 0.0, static_cast<double>(Grove::MaxProceduralCount), 1.0, true);
            if (ResetButton("count")) { group.count = defaults.count; changed = true; }
            changed |= DragDoubleReset("Attach Start", group.attachStart, defaults.attachStart, 0.01, 0.0, 1.0,
                                       "%.3f", "Normalized position along the parent stem where attachments start");
            changed |= DragDoubleReset("Attach End", group.attachEnd, defaults.attachEnd, 0.01, 0.0, 1.0,
                                       "%.3f", "Normalized position along the parent stem where attachments end");
            if (ImGui::SmallButton("Reset Growth Curve")) { group.growthCurve = defaults.growthCurve; changed = true; }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Reset growth distribution curve");
            if (DrawCurveEditor("##GrowthCurveEditor", group.growthCurve.points, curveEditorStates[group.id])) changed = true;
            const bool branchLike = group.kind == Grove::ProceduralGroupKind::Branch ||
                                    group.kind == Grove::ProceduralGroupKind::Twig;
            if (branchLike) {
                static const char* distributionItems[] = {"Random", "Alternating", "Opposite", "Spiral", "Whorled", "Forked"};
                int distribution = static_cast<int>(group.branchDistribution);
                ImGui::SetNextItemWidth(-165.0f);
                if (ImGui::Combo("Branch Distribution", &distribution, distributionItems, 6)) {
                    group.branchDistribution = static_cast<Grove::BranchDistribution>(distribution);
                    changed = true;
                }
                if (group.branchDistribution == Grove::BranchDistribution::Whorled) {
                    int perWhorl = static_cast<int>(group.branchesPerWhorl);
                    ImGui::SetNextItemWidth(-165.0f);
                    if (ImGui::DragInt("Branches / Whorl", &perWhorl, 1, 1, 64)) {
                        group.branchesPerWhorl = static_cast<uint32_t>(perWhorl);
                        changed = true;
                    }
                    int whorls = static_cast<int>(group.whorlCount);
                    ImGui::SetNextItemWidth(-165.0f);
                    if (ImGui::DragInt("Whorl Count (0=auto)", &whorls, 1, 0, 128)) {
                        group.whorlCount = static_cast<uint32_t>(whorls);
                        changed = true;
                    }
                    changed |= DragDoubleReset("Vertical Spacing", group.verticalSpacing, defaults.verticalSpacing, 0.01, 0.0, 1.0,
                                               "%.3f", "Normalized parent height between whorl levels (0 derives spacing)");
                }
                if (group.branchDistribution != Grove::BranchDistribution::Random) {
                    changed |= DragDoubleReset("Angular Offset (deg)", group.angularOffset, defaults.angularOffset, 1.0, -3600.0, 3600.0,
                                               "%.1f", "Degrees added per pattern level/step");
                }
                changed |= DragDoubleReset("Azimuth Variation (deg)", group.azimuthVariation, defaults.azimuthVariation, 0.5, 0.0, 180.0,
                                           "%.1f", "Deterministic azimuth jitter around the pattern");
                changed |= RangeEditor("Branch Elevation (deg)", group.branchAngle, 0.0, 180.0, 1.0);
                if (ResetButton("branchAngle")) { group.branchAngle = defaults.branchAngle; changed = true; }
                changed |= DragDoubleReset("Growth Direction", group.growthDirection, defaults.growthDirection, 0.01, -1.0, 1.0,
                                           "%.3f", "Vertical growth bias: negative droops, positive ascends");
                const auto drawCurve = [&](const char* label, const char* id, Grove::DistributionCurve& curve,
                                           const Grove::DistributionCurve& defaultCurve) {
                    ImGui::PushID(id);
                    ImGui::TextDisabled("%s", label);
                    if (ImGui::SmallButton("Reset")) { curve = defaultCurve; changed = true; }
                    if (DrawCurveEditor("##Curve", curve.points, curveEditorStates[group.id + "." + id])) changed = true;
                    ImGui::PopID();
                };
                drawCurve("Length Curve (along parent)", "LengthCurve", group.lengthCurve, defaults.lengthCurve);
                drawCurve("Thickness Curve (along parent)", "ThicknessCurve", group.thicknessCurve, defaults.thicknessCurve);
                drawCurve("Angle Curve (along parent)", "AngleCurve", group.angleCurve, defaults.angleCurve);
                drawCurve("Density Curve (along parent)", "DensityCurve", group.densityCurve, defaults.densityCurve);
            } else if (group.kind != Grove::ProceduralGroupKind::Foliage) {
                changed |= RangeEditor("Branch Angle (deg)", group.branchAngle, 0.0, 180.0, 1.0);
                if (ResetButton("branchAngle")) { group.branchAngle = defaults.branchAngle; changed = true; }
            }
            changed |= RangeEditor("Azimuth (deg)", group.azimuth, 0.0, 360.0, 1.0);
            if (ResetButton("azimuth")) { group.azimuth = defaults.azimuth; changed = true; }
            if (group.kind == Grove::ProceduralGroupKind::Foliage) {
                static const char* arrangementItems[] = {"Random", "Alternating", "Spiral", "Tip Clusters"};
                int arrangement = static_cast<int>(group.arrangement);
                ImGui::SetNextItemWidth(-165.0f);
                if (ImGui::Combo("Arrangement", &arrangement, arrangementItems, 4)) {
                    group.arrangement = static_cast<Grove::FoliageArrangement>(arrangement);
                    changed = true;
                }
                changed |= DragDoubleReset("Tip Clustering", group.tipClustering, defaults.tipClustering, 0.01, 0.0, 1.0,
                                           "%.3f", "Bias placement toward parent tips");
                changed |= DragDoubleReset("Branch Tip Coverage", group.branchTipCoverage, defaults.branchTipCoverage, 0.01, 0.0, 1.0,
                                           "%.3f", "Additional bias toward branch tips for silhouette coverage");
                changed |= DragDoubleReset("Outer Canopy Bias", group.outerCanopyBias, defaults.outerCanopyBias, 0.01, 0.0, 1.0,
                                           "%.3f", "Push card scale/spread toward the authored canopy shell");
                changed |= DragDoubleReset("Interior Density", group.interiorDensity, defaults.interiorDensity, 0.01, 0.0, 2.0,
                                           "%.3f", "Relative foliage density inside the canopy interior");
                changed |= DragDoubleReset("Foliage Clustering", group.foliageClustering, defaults.foliageClustering, 0.01, 0.0, 1.0,
                                           "%.3f", "Cluster cards around repeated attachment centers");
                changed |= DragDoubleReset("Cluster Radius (m)", group.clusterRadius, defaults.clusterRadius, 0.01, 0.0, 4.0,
                                           "%.3f", "Additional spread for clustered foliage");
                changed |= DragDoubleReset("Cluster Orientation", group.clusterOrientation, defaults.clusterOrientation, 0.01, 0.0, 1.0,
                                           "%.3f", "Align card roll with cluster azimuth");
                changed |= DragDoubleReset("Density Variation", group.densityVariation, defaults.densityVariation, 0.01, 0.0, 1.0,
                                           "%.3f", "Deterministic density variation along the parent");
                changed |= DragDoubleReset("Minimum Spacing", group.minimumSpacing, defaults.minimumSpacing, 0.005, 0.0, 1.0,
                                           "%.3f", "Minimum normalized spacing between foliage candidates");
                changed |= DragDoubleReset("Radial Spread", group.radialSpread, defaults.radialSpread, 0.02, 0.0, 2.0,
                                           "%.3f", "Outward offset from the parent stem surface");
                changed |= DragDoubleReset("Spacing Jitter", group.spacingJitter, defaults.spacingJitter, 0.01, 0.0, 1.0,
                                           "%.3f", "Random horizontal spacing variation");
                if (ImGui::SmallButton("Reset Card Scale Curve")) { group.cardScaleCurve = defaults.cardScaleCurve; changed = true; }
                ImGui::TextDisabled("Leaf Card Scale by Parent Position");
                if (DrawCurveEditor("##CardScaleCurve", group.cardScaleCurve.points,
                                    curveEditorStates[group.id + ".CardScale"])) changed = true;
            }
        } else {
            changed |= RangeEditor("Count", group.count, 0.0, static_cast<double>(Grove::MaxProceduralCount), 1.0, true);
            if (ResetButton("count")) { group.count = defaults.count; changed = true; }
            changed |= RangeEditor("Azimuth (deg)", group.azimuth, 0.0, 360.0, 1.0);
            if (ResetButton("azimuth")) { group.azimuth = defaults.azimuth; changed = true; }
        }
        (void)changed;
    }

    void DrawGeometrySection(Grove::ProceduralGroup& group, const Grove::ProceduralGroup& defaults) {
        if (!SectionHeader("Geometry")) return;
        bool changed = false;
        const bool stem = IsStemKind(group.kind);
        if (stem) {
            ImGui::TextDisabled("Stem mesh (units: metres)");
            if (DragDoubleReset("Base Radius (m)", group.baseRadius, defaults.baseRadius, 0.005, 0.0, 20.0,
                                "%.3f", "Radius of the stem at its base")) {}
            if (DragDoubleReset("Tip Radius (m)", group.tipRadius, defaults.tipRadius, 0.005, 0.0, 20.0,
                                "%.3f", "Radius of the stem at its tip")) {}
            if (DragDoubleReset("Taper Exponent", group.taper, defaults.taper, 0.02, 0.1, 8.0,
                                "%.2f", "Radius falloff exponent along the stem")) {}
            int radial = static_cast<int>(group.radialResolution);
            ImGui::SetNextItemWidth(-165.0f);
            if (ImGui::DragInt("Radial Sides", &radial, 1, 3, static_cast<int>(Grove::MaxProceduralResolution)))
                group.radialResolution = static_cast<uint32_t>(radial);
            if (ResetButton("radial")) group.radialResolution = defaults.radialResolution;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Number of sides around the stem circumference");
            int longitudinal = static_cast<int>(group.longitudinalResolution);
            ImGui::SetNextItemWidth(-165.0f);
            if (ImGui::DragInt("Long. Segments", &longitudinal, 1, 1,
                               static_cast<int>(Grove::MaxProceduralLongitudinalResolution)))
                group.longitudinalResolution = static_cast<uint32_t>(longitudinal);
            if (ResetButton("longitudinal")) group.longitudinalResolution = defaults.longitudinalResolution;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Number of segments along the stem length");
            if (DragDoubleReset("Curvature", group.curvature, defaults.curvature, 0.01, 0.0, 8.0,
                                "%.3f", "Lateral bow amplitude along the stem")) {}
            if (DragDoubleReset("Dir. Noise", group.directionalNoise, defaults.directionalNoise, 0.01, 0.0, 4.0,
                                "%.3f", "Smooth directional wobble amplitude")) {}
            if (DragDoubleReset("Gravity / Droop", group.gravity, defaults.gravity, 0.01, -8.0, 8.0,
                                "%.3f", "World-down droop along the stem")) {}
        }
        if (group.kind == Grove::ProceduralGroupKind::GroundClump) {
            ImGui::TextDisabled("Ground clump blades (units: metres)");
            RangeEditor("Blade Width (m)", group.bladeWidth, 0.005, 5.0, 0.005);
            if (ResetButton("bladeWidth")) group.bladeWidth = defaults.bladeWidth;
            RangeEditor("Blade Height (m)", group.bladeHeight, 0.02, 20.0, 0.01);
            if (ResetButton("bladeHeight")) group.bladeHeight = defaults.bladeHeight;
            changed |= ImGui::Checkbox("Textured Grass Cards", &group.texturedCards);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Generate atlas-mapped foliage card blades instead of procedural tapered blades");
            if (group.texturedCards) {
                static const char* modeItems[] = {"Single Quad", "Bent Card", "Crossed Cards", "Triple Crossed Cards", "Folded Card"};
                int mode = static_cast<int>(group.cardMode);
                ImGui::SetNextItemWidth(-165.0f);
                if (ImGui::Combo("Card Mode", &mode, modeItems, 5)) {
                    group.cardMode = static_cast<Grove::FoliageCardMode>(mode);
                    changed = true;
                }
                int segments = static_cast<int>(group.cardSegments);
                ImGui::SetNextItemWidth(-165.0f);
                if (ImGui::DragInt("Card Segments", &segments, 1, 1, static_cast<int>(Grove::MaxProceduralCardSegments))) {
                    group.cardSegments = static_cast<uint32_t>(segments);
                    changed = true;
                }
                changed |= DragDoubleReset("Bend Amount", group.bendAmount, defaults.bendAmount, 0.01, 0.0, 1.0);
                changed |= DragDoubleReset("Fold Angle (deg)", group.foldAngle, defaults.foldAngle, 1.0, 0.0, 180.0);
            } else {
                ImGui::TextDisabled("Procedural tapered blades (enable Textured Grass Cards for atlas cards).");
            }
        }
        if (group.kind == Grove::ProceduralGroupKind::Foliage) {
            ImGui::TextDisabled("Foliage cards (units: metres)");
            static const char* modeItems[] = {"Single Quad", "Bent Card", "Crossed Cards", "Triple Crossed Cards", "Folded Card"};
            int mode = static_cast<int>(group.cardMode);
            ImGui::SetNextItemWidth(-165.0f);
            if (ImGui::Combo("Card Mode", &mode, modeItems, 5)) {
                group.cardMode = static_cast<Grove::FoliageCardMode>(mode);
            }
            if (DragDoubleReset("Card Width (m)", group.cardWidth, defaults.cardWidth, 0.02, 0.01, 20.0,
                                "%.3f", "Width of each generated foliage card")) {}
            if (DragDoubleReset("Card Height (m)", group.cardHeight, defaults.cardHeight, 0.02, 0.01, 20.0,
                                "%.3f", "Height of each generated foliage card")) {}
            changed |= DragDoubleReset("Bend Amount", group.bendAmount, defaults.bendAmount, 0.01, 0.0, 1.0,
                                       "%.3f", "Bend toward the card normal");
            changed |= DragDoubleReset("Fold Angle (deg)", group.foldAngle, defaults.foldAngle, 1.0, 0.0, 180.0,
                                       "%.1f", "Fold angle for folded cards");
            int segments = static_cast<int>(group.cardSegments);
            ImGui::SetNextItemWidth(-165.0f);
            if (ImGui::DragInt("Card Segments", &segments, 1, 1, static_cast<int>(Grove::MaxProceduralCardSegments))) {
                group.cardSegments = static_cast<uint32_t>(segments);
                changed = true;
            }
            if (ResetButton("cardSegments")) {
                group.cardSegments = defaults.cardSegments;
                changed = true;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Effective at current preview LOD: %u segments",
                                  Grove::EffectiveFoliageCardSegments(group.cardMode, group.cardSegments,
                                                                       static_cast<uint32_t>(std::max(0, previewLod))));
            }
            changed |= ImGui::Checkbox("Preserve Aspect", &group.preserveAspect);
            changed |= ImGui::Checkbox("Horizontal Mirror", &group.horizontalMirror);
            changed |= ImGui::Checkbox("Random Rotation", &group.randomRotation);
            changed |= ImGui::Checkbox("Override Atlas Pivot", &group.overrideAtlasPivot);
            changed |= DragDoubleReset("Card Orientation (deg)", group.cardOrientation, defaults.cardOrientation, 0.5, -180.0, 180.0,
                                       "%.1f", "Roll around the card attachment axis");
            changed |= DragDoubleReset("Pivot U", group.attachmentPivotU, defaults.attachmentPivotU, 0.01, 0.0, 1.0,
                                       "%.3f", "Card attachment pivot U in [0,1]");
            changed |= DragDoubleReset("Pivot V", group.attachmentPivotV, defaults.attachmentPivotV, 0.01, 0.0, 1.0,
                                       "%.3f", "Card attachment pivot V in [0,1] (0 top, 1 bottom)");
            changed |= DragDoubleReset("Surface Alignment", group.surfaceAlignment, defaults.surfaceAlignment, 0.01, 0.0, 1.0,
                                       "%.3f", "Blend between parent tangent and radial orientation");
            changed |= DragDoubleReset("Upward Bias", group.upwardBias, defaults.upwardBias, 0.01, 0.0, 1.0,
                                       "%.3f", "Upward tilt bias for cards");
            changed |= DragDoubleReset("Gravity / Droop", group.gravity, defaults.gravity, 0.01, -8.0, 8.0,
                                       "%.3f", "World-down droop in card geometry");
            const uint32_t cardTriangles = Grove::FoliageCardTriangleCount(
                group.cardMode, group.cardSegments, static_cast<uint32_t>(std::max(0, previewLod)));
            const double cardCount = std::ceil(std::max(group.count.min, group.count.max) * std::max(0.0, group.foliageDensity));
            const double estimate = cardCount * static_cast<double>(cardTriangles);
            const bool overBudget = estimate > static_cast<double>(definition.budget.maxTriangles);
            ImGui::TextColored(overBudget ? ImVec4(1.0f, 0.45f, 0.4f, 1.0f) : ImVec4(0.72f, 0.82f, 0.74f, 1.0f),
                               "Estimated card cost: %.0f tris / parent stem (%.0f cards x %u tris/card, LOD %d)",
                               estimate, cardCount, cardTriangles, previewLod);
            if (overBudget) {
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f),
                                   "Estimated foliage cost exceeds the current triangle budget (%u).",
                                   definition.budget.maxTriangles);
            }
        }
        if (group.kind == Grove::ProceduralGroupKind::Mesh) {
            ImGui::TextUnformatted("Imported Mesh Attachments");
            int remove = -1;
            for (std::size_t i = 0; i < group.meshAssets.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::SetNextItemWidth(-72.0f);
                ImGui::InputText("##asset", &group.meshAssets[i]);
                ImGui::SameLine();
                if (ImGui::Button("Remove")) remove = static_cast<int>(i);
                ImGui::PopID();
            }
            if (remove >= 0) group.meshAssets.erase(group.meshAssets.begin() + remove);
            if (ImGui::Button("Add Mesh Asset")) group.meshAssets.push_back("assets/grove/imported.glb");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Project-relative .gltf/.glb asset path");
            int pivot = 0;
            for (std::size_t i = 0; i < PivotNames.size(); ++i) if (group.pivot == PivotNames[i]) pivot = static_cast<int>(i);
            if (ImGui::Combo("Pivot", &pivot, PivotNames.data(), static_cast<int>(PivotNames.size())))
                group.pivot = PivotNames[static_cast<std::size_t>(pivot)];
            float offset[3] = {static_cast<float>(group.attachmentOffset.x), static_cast<float>(group.attachmentOffset.y),
                               static_cast<float>(group.attachmentOffset.z)};
            if (ImGui::DragFloat3("Attachment Offset", offset, 0.02f))
                group.attachmentOffset = {offset[0], offset[1], offset[2]};
            float rotation[3] = {static_cast<float>(group.attachmentRotation.x), static_cast<float>(group.attachmentRotation.y),
                                 static_cast<float>(group.attachmentRotation.z)};
            if (ImGui::DragFloat3("Attachment Rotation", rotation, 0.5f))
                group.attachmentRotation = {rotation[0], rotation[1], rotation[2]};
        }
        if (group.kind == Grove::ProceduralGroupKind::Tree) {
            bool hasCollision = definition.collision.has_value();
            if (ImGui::Checkbox("Trunk Collision Capsule", &hasCollision)) {
                if (hasCollision) definition.collision = Grove::TrunkCapsule{0.3, 4.0};
                else definition.collision.reset();
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Optional collision capsule authored for runtime tree physics");
            if (definition.collision) {
                if (DragDoubleReset("Capsule Radius (m)", definition.collision->radius, 0.3, 0.01, 0.01, 100.0)) {}
                if (DragDoubleReset("Capsule Height (m)", definition.collision->height, 4.0, 0.05, 0.02, 1000.0)) {}
            }
        }
        (void)changed;
    }

    void DrawGrowthSection(Grove::ProceduralGroup& group, const Grove::ProceduralGroup& defaults) {
        if (!SectionHeader("Growth")) return;
        if (group.kind == Grove::ProceduralGroupKind::Tree || group.kind == Grove::ProceduralGroupKind::Root ||
            group.kind == Grove::ProceduralGroupKind::Mesh || group.kind == Grove::ProceduralGroupKind::GroundClump) {
            if (group.kind == Grove::ProceduralGroupKind::Tree) {
                ImGui::TextDisabled("Tree-level growth is controlled by seed, variants and wind stiffness.");
                return;
            }
            if (group.kind == Grove::ProceduralGroupKind::Root) {
                RangeEditor("Length / Height (m)", group.length, 0.001, 200.0, 0.05);
                if (ResetButton("length")) group.length = defaults.length;
                return;
            }
            if (group.kind == Grove::ProceduralGroupKind::GroundClump) {
                ImGui::TextDisabled("Ground clump height and lean are controlled by Blade Height, Clump Shape and Distribution.");
                return;
            }
            ImGui::TextDisabled("Imported mesh scale comes from the source asset and attachment transform.");
            return;
        }
        RangeEditor("Length / Height (m)", group.length, 0.001, 200.0, 0.05);
        if (ResetButton("length")) group.length = defaults.length;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Generated stem length or foliage card scale range in metres");
        if (group.kind == Grove::ProceduralGroupKind::Foliage) {
            if (DragDoubleReset("Foliage Density", group.foliageDensity, defaults.foliageDensity, 0.02, 0.0, 4.0,
                                "%.3f", "Multiplier on the base foliage card count")) {}
        }
        if (group.kind == Grove::ProceduralGroupKind::Branch || group.kind == Grove::ProceduralGroupKind::Twig) {
            ImGui::TextDisabled("Natural Branch Structure");
            if (DragDoubleReset("Fork Probability", group.forkProbability, defaults.forkProbability, 0.01, 0.0, 1.0,
                                "%.3f", "Probability of generating a fork child from each branch")) {}
            if (DragDoubleReset("Fork Angle (deg)", group.forkAngle, defaults.forkAngle, 0.5, 0.0, 180.0,
                                "%.1f", "Angle between parent branch and fork")) {}
            if (DragDoubleReset("Child Radius Ratio", group.childRadiusRatio, defaults.childRadiusRatio, 0.01, 0.05, 2.0,
                                "%.3f", "Fork child radius relative to parent")) {}
            if (DragDoubleReset("Child Length Ratio", group.childLengthRatio, defaults.childLengthRatio, 0.01, 0.05, 2.0,
                                "%.3f", "Fork child length relative to parent")) {}
            int maxForkDepth = static_cast<int>(group.maxForkDepth);
            ImGui::SetNextItemWidth(-165.0f);
            if (ImGui::DragInt("Max Fork Depth", &maxForkDepth, 1, 0, 8)) group.maxForkDepth = static_cast<uint32_t>(maxForkDepth);
            if (ResetButton("maxForkDepth")) group.maxForkDepth = defaults.maxForkDepth;
            if (ImGui::Checkbox("Terminal Twig Formation", &group.terminalTwigFormation)) {}
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Spawn small terminal twigs at branch tips");
            int terminalCount = static_cast<int>(group.terminalTwigCount);
            ImGui::SetNextItemWidth(-165.0f);
            if (ImGui::DragInt("Terminal Twig Count", &terminalCount, 1, 0, 8))
                group.terminalTwigCount = static_cast<uint32_t>(terminalCount);
            if (ResetButton("terminalTwigCount")) group.terminalTwigCount = defaults.terminalTwigCount;
        }
    }

    void DrawVariationSection(Grove::ProceduralGroup& group) {
        if (!SectionHeader("Variation")) return;
        if (group.kind != Grove::ProceduralGroupKind::Tree) {
            unsigned long long groupSeed = group.seed;
            if (ImGui::InputScalar("Group Seed", ImGuiDataType_U64, &groupSeed)) group.seed = static_cast<uint64_t>(groupSeed);
            if (ResetButton("seed")) group.seed = 0;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Local seed offset combined with tree seed and stable group id");
            if (ImGui::Button("Nudge Group Seed")) group.seed += 0x9e3779b97f4a7c15ULL;
            if (group.kind != Grove::ProceduralGroupKind::Trunk) {
                RangeEditor("Scale Variation", group.scaleVariation, 0.05, 5.0, 0.01);
                if (ResetButton("scale")) group.scaleVariation = {0.8, 1.2};
            }
            if (group.kind != Grove::ProceduralGroupKind::Trunk) {
                if (DragDoubleReset("Orient. Var. (deg)", group.orientationVariation, 20.0, 0.5, 0.0, 180.0,
                                    "%.1f", "Roll/orientation variation around the parent attachment")) {}
            }
            if (IsStemKind(group.kind)) {
                if (DragDoubleReset("Directional Noise", group.directionalNoise, 0.12, 0.01, 0.0, 4.0,
                                    "%.3f", "Smooth directional wobble amplitude")) {}
            }
        } else {
            ImGui::TextWrapped("Tree seed and variant count are edited in General.");
        }
    }

    void DrawMaterialsSection(Grove::ProceduralGroup& group) {
        if (!SectionHeader("Materials")) return;
        if (group.kind != Grove::ProceduralGroupKind::Tree) {
            std::string material = group.material;
            ImGui::SetNextItemWidth(-120.0f);
            if (ImGui::BeginCombo("Material", material.c_str())) {
                for (const auto& entry : definition.materials) {
                    if (ImGui::Selectable(entry.id.c_str(), entry.id == material)) group.material = entry.id;
                }
                ImGui::EndCombo();
            }
        }
        if (group.kind == Grove::ProceduralGroupKind::Foliage ||
            group.kind == Grove::ProceduralGroupKind::GroundClump) {
            ImGui::SeparatorText("Foliage Atlas");
            if (atlasPathBufferGroup != group.id) {
                atlasPathBuffer = group.foliageAtlas;
                atlasPathBufferGroup = group.id;
            } else if (!ImGui::IsAnyItemActive() && atlasPathBuffer != group.foliageAtlas) {
                atlasPathBuffer = group.foliageAtlas;
            }
            ImGui::TextUnformatted("Foliage Atlas");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputText("##FoliageAtlasPath", &atlasPathBuffer);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Project-relative .groveatlas.json sidecar overriding foliage texture, alpha, and double-sided state");
            }
            if (ImGui::Button("Assign")) {
                SetGroupFoliageAtlas(group.id, atlasPathBuffer);
            }
            ImGui::SameLine();
            if (ImGui::Button("Clear")) {
                if (SetGroupFoliageAtlas(group.id, {})) atlasPathBuffer.clear();
            }
            if (!group.foliageAtlas.empty()) {
                ImGui::SameLine();
                if (ImGui::Button("Edit Atlas")) {
                    if (atlasEditor.Dirty() && atlasEditor.AtlasPath() != group.foliageAtlas) {
                        SetStatus("Save or discard the current atlas edits before loading another atlas.", true);
                        workspace.showAtlasEditor = true;
                    } else {
                        std::string atlasError;
                        if (!atlasEditor.Load(group.foliageAtlas, &atlasError)) SetStatus(atlasError, true);
                        workspace.showAtlasEditor = true;
                    }
                }
            } else {
                ImGui::SameLine();
                if (ImGui::Button("Open Atlas")) workspace.showAtlasEditor = true;
            }
            ImGui::TextDisabled("%s", group.foliageAtlas.empty() ? "No atlas assigned (procedural quads)." : group.foliageAtlas.c_str());
        }
        if (definition.materials.empty()) {
            ImGui::TextDisabled("No materials defined.");
            return;
        }
        Grove::ProceduralMaterial* selectedMaterial = nullptr;
        for (auto& material : definition.materials) {
            if (group.kind != Grove::ProceduralGroupKind::Tree && material.id == group.material) {
                selectedMaterial = &material;
                break;
            }
        }
        if (!selectedMaterial) selectedMaterial = &definition.materials.front();
        ImGui::Text("Editing material: %s", selectedMaterial->id.c_str());
        if (ImGui::ColorEdit3("Base Color", &selectedMaterial->baseColor.x)) {}
        if (DragFloatReset("Roughness", selectedMaterial->roughness, 0.85f, 0.02f, 0.0f, 1.0f)) {}
        if (DragFloatReset("Metallic", selectedMaterial->metallic, 0.0f, 0.02f, 0.0f, 1.0f)) {}
        if (ImGui::Checkbox("Double Sided", &selectedMaterial->doubleSided)) {}
        if (ImGui::Checkbox("Alpha Masked", &selectedMaterial->alphaMasked)) {}
        if (DragFloatReset("Alpha Cutoff", selectedMaterial->alphaCutoff, 0.5f, 0.01f, 0.01f, 1.0f)) {}
    }

    void DrawWindSection(Grove::ProceduralGroup& group, const Grove::ProceduralGroup& defaults) {
        if (!SectionHeader("Wind")) return;
        if (group.kind == Grove::ProceduralGroupKind::Tree) {
            double stiffness = definition.windStiffness;
            if (DragDoubleReset("Wind Stiffness", stiffness, 1.0, 0.01, 0.25, 2.0,
                                "%.2f", "Global multiplier on runtime wind response")) {
                definition.windStiffness = static_cast<float>(stiffness);
            }
            return;
        }
        if (group.kind == Grove::ProceduralGroupKind::Trunk || IsStemKind(group.kind) ||
            group.kind == Grove::ProceduralGroupKind::Foliage ||
            group.kind == Grove::ProceduralGroupKind::GroundClump) {
            if (DragDoubleReset("Wind Start Weight", group.windStart, defaults.windStart, 0.01, 0.0, 1.0,
                                "%.3f", "Wind weight at the start of the stem or card")) {}
            if (DragDoubleReset("Wind End Weight", group.windEnd, defaults.windEnd, 0.01, 0.0, 1.0,
                                "%.3f", "Wind weight at the tip of the stem or card")) {}
            if (group.kind == Grove::ProceduralGroupKind::GroundClump) {
                if (DragDoubleReset("Wind Flexibility", group.windFlexibility, defaults.windFlexibility, 0.02, 0.0, 1.0,
                                    "%.3f", "Scales blade wind response above the ground")) {}
            }
        }
        if (group.kind == Grove::ProceduralGroupKind::Mesh) {
            if (DragDoubleReset("Wind Start Weight", group.windStart, defaults.windStart, 0.01, 0.0, 1.0)) {}
            if (DragDoubleReset("Wind End Weight", group.windEnd, defaults.windEnd, 0.01, 0.0, 1.0)) {}
        }
        ImGui::TextDisabled("Enable Wind Preview in the preview panel to inspect sway.");
    }

    void DrawLodSection(const Grove::ProceduralGroup* group) {
        if (!SectionHeader("LOD")) return;
        if (group && group->kind != Grove::ProceduralGroupKind::Tree) {
            ImGui::TextDisabled("LOD retention and minimum resolutions are tree-level settings.");
            ImGui::TextDisabled("Select the Tree node to edit LOD policy tables.");
            return;
        }
        int lodCount = static_cast<int>(definition.lod.count);
        ImGui::SetNextItemWidth(-90.0f);
        if (ImGui::SliderInt("LOD Count", &lodCount, 1, 3)) definition.lod.count = static_cast<uint32_t>(lodCount);
        if (ResetButton("lodCount")) definition.lod.count = 3;
        for (int i = 0; i < 3; ++i) {
            ImGui::PushID(i);
            ImGui::Text("LOD %d", i);
            double branch = definition.lod.branchRetain[static_cast<std::size_t>(i)];
            double twig = definition.lod.twigRetain[static_cast<std::size_t>(i)];
            double foliage = definition.lod.foliageRetain[static_cast<std::size_t>(i)];
            ImGui::SetNextItemWidth(-110.0f);
            if (ImGui::DragScalar("Branch Retain", ImGuiDataType_Double, &branch, 0.02, &zeroDouble, &oneDouble, "%.2f"))
                definition.lod.branchRetain[static_cast<std::size_t>(i)] = std::clamp(branch, 0.0, 1.0);
            ImGui::SetNextItemWidth(-110.0f);
            if (ImGui::DragScalar("Twig Retain", ImGuiDataType_Double, &twig, 0.02, &zeroDouble, &oneDouble, "%.2f"))
                definition.lod.twigRetain[static_cast<std::size_t>(i)] = std::clamp(twig, 0.0, 1.0);
            ImGui::SetNextItemWidth(-110.0f);
            if (ImGui::DragScalar("Foliage Retain", ImGuiDataType_Double, &foliage, 0.02, &zeroDouble, &oneDouble, "%.2f"))
                definition.lod.foliageRetain[static_cast<std::size_t>(i)] = std::clamp(foliage, 0.0, 1.0);
            int minRadial = static_cast<int>(definition.lod.minRadial[static_cast<std::size_t>(i)]);
            int minLong = static_cast<int>(definition.lod.minLongitudinal[static_cast<std::size_t>(i)]);
            ImGui::SetNextItemWidth(-110.0f);
            if (ImGui::DragInt("Min Radial", &minRadial, 1, 3, static_cast<int>(Grove::MaxProceduralResolution)))
                definition.lod.minRadial[static_cast<std::size_t>(i)] = static_cast<uint32_t>(minRadial);
            ImGui::SetNextItemWidth(-110.0f);
            if (ImGui::DragInt("Min Long.", &minLong, 1, 1, static_cast<int>(Grove::MaxProceduralLongitudinalResolution)))
                definition.lod.minLongitudinal[static_cast<std::size_t>(i)] = static_cast<uint32_t>(minLong);
            ImGui::PopID();
        }
        if (ImGui::SmallButton("Reset LOD Policy")) definition.lod = Grove::ProceduralLodPolicy{};
    }

    void DrawOptimizationSection(const Grove::ProceduralGroup* group) {
        if (!SectionHeader("Optimization")) return;
        ImGui::TextDisabled("Generated geometry budgets (triangles, vertices, groups, instances, depth)");
        int triangles = static_cast<int>(definition.budget.maxTriangles);
        int vertices = static_cast<int>(definition.budget.maxVertices);
        int groups = static_cast<int>(definition.budget.maxGroups);
        int instances = static_cast<int>(definition.budget.maxInstances);
        int depth = static_cast<int>(definition.budget.maxDepth);
        if (ImGui::DragInt("Max Triangles", &triangles, 250, 1, static_cast<int>(Grove::MaxProceduralBudgetTriangles)))
            definition.budget.maxTriangles = static_cast<uint32_t>(triangles);
        if (ResetButton("maxTriangles")) definition.budget.maxTriangles = 50'000;
        if (ImGui::DragInt("Max Vertices", &vertices, 250, 1, static_cast<int>(Grove::MaxProceduralBudgetVertices)))
            definition.budget.maxVertices = static_cast<uint32_t>(vertices);
        if (ResetButton("maxVertices")) definition.budget.maxVertices = 120'000;
        if (ImGui::DragInt("Max Groups", &groups, 1, 1, static_cast<int>(Grove::MaxProceduralGroups)))
            definition.budget.maxGroups = static_cast<uint32_t>(groups);
        if (ResetButton("maxGroups")) definition.budget.maxGroups = 48;
        if (ImGui::DragInt("Max Instances", &instances, 16, 1, static_cast<int>(Grove::MaxProceduralInstances)))
            definition.budget.maxInstances = static_cast<uint32_t>(instances);
        if (ResetButton("maxInstances")) definition.budget.maxInstances = 4096;
        if (ImGui::DragInt("Max Depth", &depth, 1, 1, static_cast<int>(Grove::MaxProceduralDepth)))
            definition.budget.maxDepth = static_cast<uint32_t>(depth);
        if (ResetButton("maxDepth")) definition.budget.maxDepth = 10;
        if (ImGui::SmallButton("Reset Budgets")) definition.budget = Grove::ProceduralBudget{};
        if (previewValid && !previewData.lods.empty()) {
            const auto& lod = previewData.lods[static_cast<std::size_t>(
                std::clamp(previewLod, 0, static_cast<int>(previewData.lods.size()) - 1))];
            const float triPct = definition.budget.maxTriangles > 0
                ? 100.0f * static_cast<float>(lod.stats.triangles) / static_cast<float>(definition.budget.maxTriangles) : 0.0f;
            const float vertPct = definition.budget.maxVertices > 0
                ? 100.0f * static_cast<float>(lod.stats.vertices) / static_cast<float>(definition.budget.maxVertices) : 0.0f;
            if (triPct > 80.0f) ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.25f, 1.0f), "Triangles: %.1f%% of budget", triPct);
            else ImGui::Text("Triangles: %.1f%% of budget", triPct);
            if (vertPct > 80.0f) ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.25f, 1.0f), "Vertices: %.1f%% of budget", vertPct);
            else ImGui::Text("Vertices: %.1f%% of budget", vertPct);
            if (group) {
                const auto found = lod.groupStats.find(group->id);
                if (found != lod.groupStats.end()) {
                    ImGui::Text("This group: %zu tris | %zu verts | %u instances | %u cards",
                                found->second.triangles, found->second.vertices,
                                found->second.instances, found->second.foliageCards);
                } else {
                    ImGui::TextDisabled("This group contributes no geometry at the current variant/LOD.");
                }
            }
        }
        std::string validationError;
        if (!definition.Validate(&validationError)) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "Validation: %s", validationError.c_str());
        }
    }

    void DrawTreeInspector(Grove::ProceduralGroup& treeGroup) {
        if (SectionHeader("General")) {
            ImGui::SetNextItemWidth(-90.0f);
            ImGui::InputText("Name", &definition.name);
            ImGui::Text("Id: %s", definition.id.c_str());
            ImGui::Text("Type: Tree");
            unsigned long long seed = definition.seed;
            if (ImGui::InputScalar("Seed", ImGuiDataType_U64, &seed)) definition.seed = static_cast<uint64_t>(seed);
            if (ImGui::Button("Randomize Tree Seed")) RandomizeTreeSeed();
            ImGui::SetNextItemWidth(-90.0f);
            int variants = static_cast<int>(definition.variants);
            if (ImGui::SliderInt("Variant Count", &variants, 1, static_cast<int>(Grove::MaxTreeVariants)))
                definition.variants = static_cast<uint32_t>(variants);
            if (ImGui::Checkbox("Cast Shadows", &definition.castShadows)) {}
            if (ResetButton("castShadows")) definition.castShadows = true;
        }
        if (SectionHeader("Distribution")) ImGui::TextWrapped("Tree root has no parent distribution.");
        Grove::ProceduralGroup defaults{};
        DrawGeometrySection(treeGroup, defaults);
        if (SectionHeader("Growth")) ImGui::TextWrapped("Tree-level growth uses the seed and variant settings.");
        DrawCanopySection();
        DrawVariationSection(treeGroup);
        DrawMaterialsSection(treeGroup);
        DrawWindSection(treeGroup, defaults);
        DrawLodSection(nullptr);
        DrawOptimizationSection(nullptr);
    }

    void DrawCanopySection() {
        if (!SectionHeader("Canopy Envelope")) return;
        auto& canopy = definition.canopy;
        const Grove::ProceduralCanopy defaults{};
        static const char* shapeItems[] = {"None", "Conical", "Rounded", "Ellipsoidal", "Columnar",
                                           "Spreading", "Inverted Cone", "Custom Curve"};
        int shape = static_cast<int>(canopy.shape);
        ImGui::SetNextItemWidth(-165.0f);
        if (ImGui::Combo("Shape", &shape, shapeItems, 8))
            canopy.shape = static_cast<Grove::CanopyEnvelopeShape>(shape);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Optional procedural canopy envelope influencing branch growth and foliage placement");
        if (canopy.shape == Grove::CanopyEnvelopeShape::None) {
            ImGui::TextDisabled("Enable a shape to guide branch extension, angle and foliage placement.");
            return;
        }
        DragDoubleReset("Crown Start Height (m)", canopy.startHeight, defaults.startHeight, 0.05, 0.0, 200.0,
                        "%.2f", "Height where the crown envelope begins");
        DragDoubleReset("Crown Height (m)", canopy.height, defaults.height, 0.05, 0.05, 200.0,
                        "%.2f", "Vertical extent of the crown envelope");
        DragDoubleReset("Crown Radius (m)", canopy.radius, defaults.radius, 0.05, 0.05, 200.0,
                        "%.2f", "Maximum horizontal radius of the crown envelope");
        DragDoubleReset("Horizontal Asymmetry X", canopy.asymmetry.x, defaults.asymmetry.x, 0.01, -1.0, 1.0,
                        "%.3f", "Shifts the canopy centre along world X");
        DragDoubleReset("Horizontal Asymmetry Y", canopy.asymmetry.y, defaults.asymmetry.y, 0.01, -1.0, 1.0,
                        "%.3f", "Shifts the canopy centre along world Y");
        DragDoubleReset("Lower Canopy Clearance (m)", canopy.lowerClearance, defaults.lowerClearance, 0.01, 0.0, 100.0,
                        "%.3f", "Distance above the crown start where primary branches are suppressed");
        DragDoubleReset("Canopy Density", canopy.density, defaults.density, 0.02, 0.0, 2.0,
                        "%.3f", "Fraction of branch candidates retained by the canopy envelope");
        DragDoubleReset("Canopy Irregularity", canopy.irregularity, defaults.irregularity, 0.01, 0.0, 1.0,
                        "%.3f", "Radial irregularity of the envelope profile");
        DragDoubleReset("Branch Extension", canopy.branchExtension, defaults.branchExtension, 0.02, 0.0, 1.0,
                        "%.3f", "Extend or shorten branches toward the envelope shell");
        DragDoubleReset("Outer Silhouette Variation", canopy.outerVariation, defaults.outerVariation, 0.01, 0.0, 1.0,
                        "%.3f", "Radial variation around the canopy profile");
        if (canopy.shape == Grove::CanopyEnvelopeShape::Custom) {
            if (ImGui::SmallButton("Reset Silhouette Curve")) canopy.silhouette = defaults.silhouette;
            ImGui::TextDisabled("Custom silhouette radius (0 = trunk, 1 = crown radius) by normalized height");
            if (DrawCurveEditor("##CanopySilhouetteCurve", canopy.silhouette.points,
                                curveEditorStates["canopy.silhouette"])) {}
        } else {
            ImGui::TextDisabled("Envelope profile: %s", CanopyShapeTitle(canopy.shape));
        }
    }

    void DrawGroupInspector(Grove::ProceduralGroup& group) {
        if (group.kind == Grove::ProceduralGroupKind::Tree) {
            DrawTreeInspector(group);
            return;
        }
        Grove::ProceduralGroup defaults = MakeGroup(group.kind, group.id, group.parent, Grove::ProceduralGroupKind::Tree);
        const auto* parent = FindGroupPtr(group.parent);
        if (parent) defaults = MakeGroup(group.kind, group.id, group.parent, parent->kind);
        DrawGeneralGroupSection(group, defaults);
        DrawDistributionSection(group, defaults);
        DrawGeometrySection(group, defaults);
        DrawGrowthSection(group, defaults);
        DrawVariationSection(group);
        DrawMaterialsSection(group);
        DrawWindSection(group, defaults);
        DrawLodSection(&group);
        DrawOptimizationSection(&group);
    }

    void DrawInspector() {
        ImGui::TextUnformatted("Properties");
        ImGui::Separator();
        if (graphState.selection.size() > 1) {
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.45f, 1.0f), "%zu nodes selected", graphState.selection.size());
            ImGui::TextDisabled("Editing primary selection; use context menu to duplicate/delete selection.");
        }
        const int index = FindGroup(selectedId);
        if (index < 0) {
            ImGui::TextDisabled("Select a group node");
            return;
        }
        auto& group = definition.groups[static_cast<std::size_t>(index)];
        ImGui::PushID(group.id.c_str());
        DrawGroupInspector(group);
        ImGui::PopID();
    }

    void DrawPreviewSettingsPopup() {
        if (previewSettingsPopupRequested) {
            ImGui::OpenPopup("Preview Settings##Grove");
            previewSettingsPopupRequested = false;
        }
        if (!ImGui::BeginPopup("Preview Settings##Grove")) return;
        ImGui::TextUnformatted("Preview Rendering");
        ImGui::Separator();
        ImGui::SeparatorText("Isolation & Debug");
        if (ImGui::Checkbox("Foliage Only", &previewSettings.foliageOnly)) {
            if (previewSettings.foliageOnly) previewSettings.branchesOnly = false;
            workspaceDirty = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Render only foliage cards");
        if (ImGui::Checkbox("Branches Only", &previewSettings.branchesOnly)) {
            if (previewSettings.branchesOnly) previewSettings.foliageOnly = false;
            workspaceDirty = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Render only stems (trunk, roots, branches, twigs)");
        if (ImGui::Checkbox("Isolate Selected", &previewSettings.isolateSelected)) workspaceDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Render only the selected procedural group");
        if (ImGui::Checkbox("Card Wireframe Overlay", &previewSettings.cardWireframe)) workspaceDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Overlay wireframe triangles on foliage cards");
        if (ImGui::Checkbox("Pivot / Normal Markers", &previewSettings.showDebugMarkers)) workspaceDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show attachment pivot crosses and card normal lines (select a foliage group to filter)");
        ImGui::SeparatorText("Canopy & Structure Overlays");
        if (ImGui::Checkbox("Canopy Envelope", &previewSettings.showCanopyEnvelope)) workspaceDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Draw the authored canopy envelope wireframe");
        if (ImGui::Checkbox("Branch Skeleton", &previewSettings.showBranchSkeleton)) workspaceDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Draw generated stem centerlines");
        if (ImGui::Checkbox("Whorl Levels", &previewSettings.showWhorlLevels)) workspaceDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mark whorled branch attachment levels");
        if (ImGui::Checkbox("Attachments", &previewSettings.showAttachments)) workspaceDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mark branch, foliage and ground attachment positions");
        if (ImGui::Checkbox("Ground Plane", &previewSettings.showGroundPlane)) workspaceDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Draw a neutral ground reference grid");
        if (ImGui::Checkbox("Runtime Backface Culling", &previewSettings.respectBackfaceCulling)) workspaceDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Cull single-sided materials like the Grove runtime; double-sided foliage remains visible both ways");
        ImGui::Separator();
        if (ImGui::ColorEdit3("Background", &previewSettings.background.x)) workspaceDirty = true;
        float light[3] = {previewSettings.lightDirection.x, previewSettings.lightDirection.y, previewSettings.lightDirection.z};
        if (ImGui::DragFloat3("Light Direction", light, 0.02f, -1.0f, 1.0f)) {
            previewSettings.lightDirection = {light[0], light[1], light[2]};
            workspaceDirty = true;
        }
        if (ImGui::Button("Reset Light")) previewSettings.lightDirection = {0.45f, -0.35f, 0.82f};
        ImGui::SameLine();
        if (ImGui::Button("Reset Background")) previewSettings.background = {0.10f, 0.12f, 0.15f};
        if (ImGui::Button("Reset Camera")) {
            yaw = 0.65f;
            pitch = 0.22f;
            distance = 12.0f;
            target = {0.0f, 0.0f, 4.0f};
        }
        ImGui::TextDisabled("Left drag: orbit | Shift/Right/Middle drag: pan | Wheel: zoom");
        ImGui::EndPopup();
    }

    uint32_t QuantizePreviewDimension(float dimension) const {
        const uint32_t value = static_cast<uint32_t>(std::lround(std::max(1.0f, dimension)));
        const uint32_t clamped = std::clamp(value, 64u, 2048u);
        return std::max(64u, (clamped + 31u) / 32u * 32u > 2048u ? 2048u : (clamped + 31u) / 32u * 32u);
    }

    void UpdatePreviewResolution(const ImVec2& available) {
        const uint32_t desiredW = QuantizePreviewDimension(available.x);
        const uint32_t desiredH = QuantizePreviewDimension(available.y);
        if (desiredW != previewPendingWidth || desiredH != previewPendingHeight) {
            previewPendingWidth = desiredW;
            previewPendingHeight = desiredH;
            previewPendingSince = ImGui::GetTime();
        }
        if (previewCommittedWidth == 0 || previewCommittedHeight == 0) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                previewCommittedWidth = previewPendingWidth;
                previewCommittedHeight = previewPendingHeight;
            }
        } else if ((previewCommittedWidth != previewPendingWidth || previewCommittedHeight != previewPendingHeight) &&
                   !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsAnyItemActive() &&
                   ImGui::GetTime() - previewPendingSince >= 0.12) {
            previewCommittedWidth = previewPendingWidth;
            previewCommittedHeight = previewPendingHeight;
        }
        if (previewCommittedWidth == 0) {
            previewCommittedWidth = previewPendingWidth;
            previewCommittedHeight = previewPendingHeight;
        }
    }

    void DrawPreview(RenderingServer* renderer) {
        if (previewDirty) EnsurePreview();

        // Preview control strip (compact; detailed rendering settings live in the popup).
        int shading = previewSettings.wireframe ? (previewSettings.shadedWireframe ? 2 : 1) : 0;
        ImGui::SetNextItemWidth(126.0f);
        if (ImGui::Combo("##GroveShadingMode", &shading, "Shaded\0Wireframe\0Shaded + Wire\0")) {
            previewSettings.wireframe = shading != 0;
            previewSettings.shadedWireframe = shading == 2;
            shadingSelection = shading;
            workspaceDirty = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Preview shading mode");
        SameLineIfFits(CheckboxWidth("Grid"));
        if (ImGui::Checkbox("Grid", &previewSettings.showGrid)) workspaceDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ground grid (1 m spacing)");
        SameLineIfFits(CheckboxWidth("Wind"));
        if (ImGui::Checkbox("Wind", &previewSettings.windPreview)) workspaceDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Animate procedural wind sway in the preview");
        SameLineIfFits(CheckboxWidth("Highlight"));
        if (ImGui::Checkbox("Highlight", &previewSettings.highlightSelection)) workspaceDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Highlight geometry belonging to the selected group");
        SameLineIfFits(ButtonWidth("Tree"));
        if (ImGui::Button("Tree")) frameTreeRequested = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Frame the whole tree");
        SameLineIfFits(ButtonWidth("Sel"));
        if (ImGui::Button("Sel")) frameSelectedRequested = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Frame the selected group");
        SameLineIfFits(ButtonWidth("Settings"));
        if (ImGui::Button("Settings")) previewSettingsPopupRequested = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Background, lighting, overlays and camera reset");
        DrawPreviewSettingsPopup();

        SameLineIfFits(ImGui::CalcTextSize("Variant").x);
        ImGui::TextUnformatted("Variant");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(78.0f);
        if (ImGui::DragInt("##GrovePreviewVariant", &previewVariant, 1.0f, 0, std::max(0, static_cast<int>(definition.variants) - 1))) {
            previewDirty = true;
        }
        SameLineIfFits(ImGui::CalcTextSize("LOD").x);
        ImGui::TextUnformatted("LOD");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(72.0f);
        if (ImGui::DragInt("##GrovePreviewLod", &previewLod, 1.0f, 0, std::max(0, static_cast<int>(definition.lod.count) - 1))) {
            previewLod = std::clamp(previewLod, 0, std::max(0, static_cast<int>(previewData.lods.size()) - 1));
        }
        if (previewValid && previewData.lods.size() > 1) {
            SameLineIfFits(ButtonWidth("LOD-") + 4.0f);
            if (ImGui::SmallButton("LOD-")) previewLod = std::clamp(previewLod - 1, 0, static_cast<int>(previewData.lods.size()) - 1);
            SameLineIfFits(ButtonWidth("LOD+") + 4.0f);
            if (ImGui::SmallButton("LOD+")) previewLod = std::clamp(previewLod + 1, 0, static_cast<int>(previewData.lods.size()) - 1);
        }
        if (previewValid && !previewData.lods.empty()) {
            const auto& currentLod = previewData.lods[static_cast<std::size_t>(
                std::clamp(previewLod, 0, static_cast<int>(previewData.lods.size()) - 1))];
            const std::string stats = FormatString("| %zu tris | %u inst", currentLod.stats.triangles, currentLod.stats.instances);
            SameLineIfFits(ImGui::CalcTextSize(stats.c_str()).x);
            ImGui::TextDisabled("%s", stats.c_str());
        }

        const ImVec2 available = ImGui::GetContentRegionAvail();
        const ImVec2 canvasSize(std::max(64.0f, available.x), std::max(64.0f, available.y));
        UpdatePreviewResolution(canvasSize);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##GrovePreviewCanvas", canvasSize,
            ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        const ImGuiIO& io = ImGui::GetIO();

        if (hovered && io.MouseWheel != 0.0f) {
            distance = std::clamp(distance * std::exp(-io.MouseWheel * 0.12f), 0.25f, 500.0f);
        }
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) frameSelectedRequested = true;
        if (active) {
            const ImVec2 delta = io.MouseDelta;
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Left) && !io.KeyShift) {
                yaw = std::remainder(yaw - delta.x * 0.01f, glm::two_pi<float>());
                pitch = std::clamp(pitch + delta.y * 0.01f, -1.45f, 1.45f);
            } else if (ImGui::IsMouseDragging(ImGuiMouseButton_Right) ||
                       ImGui::IsMouseDragging(ImGuiMouseButton_Middle) ||
                       (ImGui::IsMouseDragging(ImGuiMouseButton_Left) && io.KeyShift)) {
                const float cp = std::cos(pitch);
                const glm::vec3 forward = glm::normalize(
                    glm::vec3(-std::sin(yaw) * cp, std::cos(yaw) * cp, -std::sin(pitch)));
                const glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 0.0f, 1.0f)));
                const glm::vec3 up = glm::normalize(glm::cross(right, forward));
                const float scale = distance * 0.0022f;
                target -= right * delta.x * scale;
                target += up * delta.y * scale;
            }
        }
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            ImGui::IsKeyPressed(ImGuiKey_F, false)) frameSelectedRequested = true;
        if (frameTreeRequested) {
            FrameTree();
            frameTreeRequested = false;
        }
        if (frameSelectedRequested) {
            FrameSelected();
            frameSelectedRequested = false;
        }

        VkDescriptorSet image = VK_NULL_HANDLE;
        if (renderer && previewValid && !previewData.lods.empty()) {
            previewLod = std::clamp(previewLod, 0, static_cast<int>(previewData.lods.size()) - 1);
            const auto& lod = previewData.lods[static_cast<std::size_t>(previewLod)];
            GrovePreviewRenderOptions options;
            options.width = previewCommittedWidth;
            options.height = previewCommittedHeight;
            options.wireframe = previewSettings.wireframe;
            options.shadedWireframe = previewSettings.shadedWireframe;
            options.showGrid = previewSettings.showGrid;
            options.foliageOnly = previewSettings.foliageOnly;
            options.branchesOnly = previewSettings.branchesOnly;
            options.cardWireframe = previewSettings.cardWireframe;
            options.showDebugMarkers = previewSettings.showDebugMarkers;
            options.showCanopyEnvelope = previewSettings.showCanopyEnvelope;
            options.showBranchSkeleton = previewSettings.showBranchSkeleton;
            options.showWhorlLevels = previewSettings.showWhorlLevels;
            options.showAttachments = previewSettings.showAttachments;
            options.showGroundPlane = previewSettings.showGroundPlane;
            options.respectBackfaceCulling = previewSettings.respectBackfaceCulling;
            options.isolateGroup = previewSettings.isolateSelected ? PreviewSelectedGroup() : std::string{};
            options.background = previewSettings.background;
            options.lightDirection = previewSettings.lightDirection;
            options.windTime = previewSettings.windPreview ? static_cast<float>(ImGui::GetTime()) : 0.0f;
            options.windStrength = previewSettings.windPreview ? 1.0f : 0.0f;
            options.highlightGroup = PreviewHighlightGroup();
            image = renderer->requestGroveTreePreview(PreviewRequestHash(), &lod,
                                                      previewMaterials.empty() ? &definition.materials : &previewMaterials,
                                                      yaw, pitch, distance, target, options);
        }
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 previewEnd(origin.x + canvasSize.x, origin.y + canvasSize.y);
        draw->AddRectFilled(origin, previewEnd, IM_COL32(22, 27, 34, 255));
        if (image != VK_NULL_HANDLE) {
            draw->AddImage((ImTextureID)image, origin, previewEnd);
        } else {
            const char* message = previewError.empty() ? "Add geometry to preview" : previewError.c_str();
            draw->AddText(ImVec2(origin.x + 12.0f, origin.y + 12.0f), IM_COL32(220, 190, 150, 255), message);
        }
        // Reference scale and selection overlay.
        const float pixelsPerMeter = canvasSize.y * 0.5f / std::max(0.001f, std::tan(glm::radians(22.5f)) * distance);
        const float scaleBar = std::clamp(pixelsPerMeter, 14.0f, 180.0f);
        const ImVec2 barStart(origin.x + 16.0f, previewEnd.y - 18.0f);
        const ImVec2 barEnd(barStart.x + scaleBar, barStart.y);
        draw->AddLine(barStart, barEnd, IM_COL32(230, 236, 242, 220), 2.0f);
        draw->AddLine(ImVec2(barStart.x, barStart.y - 4.0f), ImVec2(barStart.x, barStart.y + 4.0f), IM_COL32(230, 236, 242, 220), 1.5f);
        draw->AddLine(ImVec2(barEnd.x, barEnd.y - 4.0f), ImVec2(barEnd.x, barEnd.y + 4.0f), IM_COL32(230, 236, 242, 220), 1.5f);
        draw->AddText(ImVec2(barStart.x, barStart.y - 18.0f), IM_COL32(230, 236, 242, 230), "1 m");
        if (previewSettings.showGrid) {
            const char* gridLabel = "Grid 1 m";
            const float gridLabelWidth = ImGui::CalcTextSize(gridLabel).x;
            draw->AddText(ImVec2(previewEnd.x - gridLabelWidth - 12.0f, origin.y + 10.0f),
                          IM_COL32(180, 190, 200, 210), gridLabel);
        }
        const std::string highlight = PreviewHighlightGroup();
        if (!highlight.empty()) {
            const std::string label = "Selected: " + DefaultDisplayName(highlight);
            draw->AddText(ImVec2(origin.x + 12.0f, origin.y + 10.0f), IM_COL32(255, 196, 120, 235), label.c_str());
        }
    }

    void DrawSpeciesBrowser() {
        ImGui::TextUnformatted("Species & Presets");
        ImGui::Separator();
        ImGui::SetNextItemWidth(-1.0f);
        const std::string presetName = std::string(Grove::ProceduralPresetName(static_cast<Grove::ProceduralPreset>(presetSelection)));
        if (ImGui::BeginCombo("##StudioPreset", presetName.c_str())) {
            for (int i = 0; i < 6; ++i) {
                const auto name = std::string(Grove::ProceduralPresetName(static_cast<Grove::ProceduralPreset>(i)));
                if (ImGui::Selectable(name.c_str(), i == presetSelection)) presetSelection = i;
            }
            ImGui::EndCombo();
        }
        if (ImGui::Button("Load Preset", ImVec2(-1.0f, 0.0f))) {
            LoadPreset(static_cast<Grove::ProceduralPreset>(presetSelection));
        }
        ImGui::Separator();
        ImGui::TextUnformatted("Project Species");
        if (ImGui::Button("Refresh")) projectDefinitionsLoaded = false;
        ImGui::SameLine();
        if (ImGui::Button("Load") && !selectedProjectDefinition.empty()) {
            LoadDefinition(selectedProjectDefinition);
        }
        if (!projectDefinitionsLoaded) {
            projectDefinitions.clear();
            projectDefinitionsLoaded = true;
            std::string error;
            const auto entries = VirtualFileSystem::Get().ListDirectory("project://assets", true, &error);
            for (const auto& entry : entries) {
                if (entry.isDirectory) continue;
                const std::string& name = entry.resourceId;
                if (name.size() >= 6 && name.compare(name.size() - 6, 6, ".gtree") == 0)
                    projectDefinitions.push_back(name);
            }
            std::sort(projectDefinitions.begin(), projectDefinitions.end());
        }
        ImGui::BeginChild("##GroveSpeciesList", ImVec2(0.0f, 120.0f), true);
        if (projectDefinitions.empty()) ImGui::TextDisabled("No .gtree files under assets");
        for (const auto& entry : projectDefinitions) {
            const auto slash = entry.find_last_of('/');
            const std::string label = slash == std::string::npos ? entry : entry.substr(slash + 1);
            if (ImGui::Selectable(label.c_str(), selectedProjectDefinition == entry)) {
                selectedProjectDefinition = entry;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) LoadDefinition(entry);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", entry.c_str());
        }
        ImGui::EndChild();
        ImGui::Separator();
        ImGui::TextUnformatted("Definition");
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputText("##DefinitionPath", pathBuffer, sizeof(pathBuffer));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", pathBuffer);
        if (ImGui::Button("Load File")) LoadDefinition(pathBuffer);
        ImGui::SameLine();
        if (ImGui::Button("Save")) SaveDefinition(path);
        ImGui::SameLine();
        if (ImGui::Button("Save As")) SaveDefinition(pathBuffer);
        ImGui::Separator();
        ImGui::TextUnformatted("Add Child");
        const int selectedIndex = FindGroup(selectedId);
        const auto parentKind = selectedIndex >= 0
            ? definition.groups[static_cast<std::size_t>(selectedIndex)].kind
            : Grove::ProceduralGroupKind::Tree;
        for (const auto kind : {Grove::ProceduralGroupKind::Trunk, Grove::ProceduralGroupKind::Root,
                                Grove::ProceduralGroupKind::Branch, Grove::ProceduralGroupKind::Twig,
                                Grove::ProceduralGroupKind::Foliage, Grove::ProceduralGroupKind::Mesh,
                                Grove::ProceduralGroupKind::GroundClump, Grove::ProceduralGroupKind::MultiStem}) {
            if (!ValidParent(kind, parentKind)) continue;
            if (ImGui::Button(GroupKindTitle(kind).c_str(), ImVec2(-1.0f, 0.0f))) AddGroup(kind, selectedId);
        }
        if (selectedIndex < 0) ImGui::TextDisabled("Select a node first");
    }

    void DrawStatsPanel() {
        if (previewValid && !previewData.lods.empty()) {
            const auto& lod = previewData.lods[static_cast<std::size_t>(
                std::clamp(previewLod, 0, static_cast<int>(previewData.lods.size()) - 1))];
            const float triPct = definition.budget.maxTriangles > 0
                ? 100.0f * static_cast<float>(lod.stats.triangles) / static_cast<float>(definition.budget.maxTriangles) : 0.0f;
            const float vertPct = definition.budget.maxVertices > 0
                ? 100.0f * static_cast<float>(lod.stats.vertices) / static_cast<float>(definition.budget.maxVertices) : 0.0f;
            const glm::vec3 dimensions = lod.bounds.max - lod.bounds.min;
            if (ImGui::BeginTable("##GroveStatsTable", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0); ImGui::Text("Triangles: %zu (%.1f%% of %u)", lod.stats.triangles, triPct, definition.budget.maxTriangles);
                ImGui::TableSetColumnIndex(1); ImGui::Text("Vertices: %zu (%.1f%%)", lod.stats.vertices, vertPct);
                ImGui::TableSetColumnIndex(2); ImGui::Text("Branch instances: %u", lod.stats.branchInstances);
                ImGui::TableSetColumnIndex(3); ImGui::Text("Foliage cards: %u", lod.stats.foliageCards);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0); ImGui::Text("Materials: %zu", definition.materials.size());
                ImGui::TableSetColumnIndex(1); ImGui::Text("Variant %d | LOD %d", previewVariant, previewLod);
                ImGui::TableSetColumnIndex(2); ImGui::Text("Dimensions: %.2f x %.2f x %.2f m", dimensions.x, dimensions.y, dimensions.z);
                ImGui::TableSetColumnIndex(3); ImGui::Text("Generation: %.2f ms (%llu)", lastPreviewGenerationMs,
                                                            static_cast<unsigned long long>(previewGenerationCount));
                ImGui::EndTable();
            }
            for (const auto& warning : previewWarnings)
                ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.25f, 1.0f), "Warning: %s", warning.c_str());
            if (lod.stats.foliageOverdraw > 0.0f)
                ImGui::TextDisabled("Estimated foliage overdraw: %.2fx canopy silhouette", lod.stats.foliageOverdraw);
            if (ImGui::CollapsingHeader("Per-group contribution")) {
                std::vector<std::pair<std::string, Grove::ProceduralGroupStats>> entries(lod.groupStats.begin(), lod.groupStats.end());
                std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
                    return a.second.triangles > b.second.triangles;
                });
                for (const auto& [id, stats] : entries) {
                    ImGui::Text("%s: %zu tris | %zu verts | %u inst | %u cards",
                                DefaultDisplayName(id).c_str(), stats.triangles, stats.vertices,
                                stats.instances, stats.foliageCards);
                }
            }
        } else if (!previewError.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "Preview error: %s", previewError.c_str());
        } else {
            ImGui::TextDisabled("No preview statistics yet.");
        }
        std::string validationError;
        if (!definition.Validate(&validationError))
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "Validation: %s", validationError.c_str());
        if (compileStatus[0] != '\0') {
            ImGui::TextColored(compileStatusError ? ImVec4(1.0f, 0.5f, 0.4f, 1.0f) : ImVec4(0.55f, 0.9f, 0.7f, 1.0f),
                               "%s", compileStatus);
        }
    }

    void DrawCompilePopup() {
        if (compilePopupRequested) {
            ImGui::OpenPopup("Compile Runtime Species##Grove");
            compilePopupRequested = false;
        }
        if (!ImGui::BeginPopupModal("Compile Runtime Species##Grove", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        ImGui::TextDisabled("Compile the current .gtree into a runtime .tree species and baked GLB LODs.");
        ImGui::SetNextItemWidth(440.0f);
        ImGui::InputText("Runtime .tree", runtimePathBuffer, sizeof(runtimePathBuffer));
        ImGui::SetNextItemWidth(440.0f);
        ImGui::InputText("Baked GLB directory", bakedDirBuffer, sizeof(bakedDirBuffer));
        ImGui::Checkbox("Bake Impostor Atlas", &compileImpostor);
        if (compileImpostor) {
            ImGui::SetNextItemWidth(440.0f);
            ImGui::InputText("Impostor .json", impostorPathBuffer, sizeof(impostorPathBuffer));
        }
        if (ImGui::Button("Compile Runtime")) {
            Grove::ProceduralCompileOptions options;
            options.runtimeTreePath = runtimePathBuffer;
            options.bakedDirectory = bakedDirBuffer;
            options.impostor.enabled = compileImpostor;
            options.impostor.metadataPath = impostorPathBuffer;
            options.impostor.variant = static_cast<uint32_t>(std::max(0, previewVariant));
            options.impostor.lod = static_cast<uint32_t>(std::max(0, previewLod));
            const auto compiled = Grove::CompileProceduralRuntime(definition, options);
            if (!compiled) {
                std::snprintf(compileStatus, sizeof(compileStatus), "%s", compiled.error.c_str());
                compileStatusError = true;
                SetStatus(compiled.error, true);
            } else {
                std::snprintf(compileStatus, sizeof(compileStatus), "Compiled %zu files -> %s",
                              compiled.files.size(), options.runtimeTreePath.c_str());
                compileStatusError = false;
                SetStatus(compileStatus, false);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Close")) ImGui::CloseCurrentPopup();
        if (compileStatus[0] != '\0') {
            ImGui::TextColored(compileStatusError ? ImVec4(1.0f, 0.5f, 0.4f, 1.0f) : ImVec4(0.55f, 0.9f, 0.7f, 1.0f),
                               "%s", compileStatus);
        }
        ImGui::EndPopup();
    }

    static bool VerticalSplitter(const char* id, float height, float& traggedWidth, bool invert, float minWidth, float maxWidth) {
        const float thickness = 5.0f;
        ImGui::InvisibleButton(id, ImVec2(thickness, std::max(8.0f, height)));
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        const float centerX = (min.x + max.x) * 0.5f;
        const ImU32 color = active ? IM_COL32(111, 224, 238, 255)
                                   : (hovered ? IM_COL32(165, 175, 184, 255) : IM_COL32(70, 79, 89, 160));
        ImGui::GetWindowDrawList()->AddLine(ImVec2(centerX, min.y + 2.0f), ImVec2(centerX, max.y - 2.0f), color, active ? 2.0f : 1.0f);
        bool changed = false;
        if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            float delta = ImGui::GetIO().MouseDelta.x;
            if (invert) delta = -delta;
            if (delta != 0.0f) {
                traggedWidth = std::clamp(traggedWidth + delta, minWidth, maxWidth);
                changed = true;
            }
        }
        return changed;
    }

    static bool HorizontalSplitter(const char* id, float width, float totalHeight, float& fraction,
                                   float minFraction, float maxFraction) {
        const float thickness = 5.0f;
        ImGui::InvisibleButton(id, ImVec2(std::max(8.0f, width), thickness));
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        const float centerY = (min.y + max.y) * 0.5f;
        const ImU32 color = active ? IM_COL32(111, 224, 238, 255)
                                   : (hovered ? IM_COL32(165, 175, 184, 255) : IM_COL32(70, 79, 89, 160));
        ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x + 2.0f, centerY), ImVec2(max.x - 2.0f, centerY), color, active ? 2.0f : 1.0f);
        bool changed = false;
        if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left) && totalHeight > 1.0f) {
            const float delta = ImGui::GetIO().MouseDelta.y;
            if (delta != 0.0f) {
                fraction = std::clamp(fraction - delta / totalHeight, minFraction, maxFraction);
                changed = true;
            }
        }
        return changed;
    }

    void DrawToolbar(bool* open) {
        (void)open;
        if (ImGui::Button("New Tree")) NewTree();
        SameLineIfFits(120.0f);
        ImGui::SetNextItemWidth(120.0f);
        const std::string presetName = std::string(Grove::ProceduralPresetName(static_cast<Grove::ProceduralPreset>(presetSelection)));
        if (ImGui::BeginCombo("##ToolbarPreset", presetName.c_str())) {
            for (int i = 0; i < 6; ++i) {
                const auto name = std::string(Grove::ProceduralPresetName(static_cast<Grove::ProceduralPreset>(i)));
                if (ImGui::Selectable(name.c_str(), i == presetSelection)) presetSelection = i;
            }
            ImGui::EndCombo();
        }
        SameLineIfFits(ButtonWidth("Load Preset"));
        if (ImGui::Button("Load Preset")) LoadPreset(static_cast<Grove::ProceduralPreset>(presetSelection));
        SameLineIfFits(ButtonWidth("Undo"));
        if (ImGui::Button("Undo") || (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                                      ImGui::IsKeyPressed(ImGuiKey_Z, false) && ImGui::GetIO().KeyCtrl)) Undo();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ctrl+Z");
        SameLineIfFits(ButtonWidth("Redo"));
        if (ImGui::Button("Redo") || (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                                      ImGui::IsKeyPressed(ImGuiKey_Y, false) && ImGui::GetIO().KeyCtrl)) Redo();
        SameLineIfFits(ButtonWidth("Randomize Seed"));
        if (ImGui::Button("Randomize Seed")) RandomizeTreeSeed();
        SameLineIfFits(ButtonWidth("Compile Runtime..."));
        if (ImGui::Button("Compile Runtime...")) compilePopupRequested = true;
        SameLineIfFits(ButtonWidth("Foliage Atlas"));
        if (ImGui::Button("Foliage Atlas")) workspace.showAtlasEditor = true;
        SameLineIfFits(ButtonWidth("Panels"));
        if (ImGui::Button("Panels")) panelMenuRequested = true;
        SameLineIfFits(ButtonWidth("Maximize Preview"));
        if (ImGui::Button(workspace.previewMaximized ? "Restore Layout" : "Maximize Preview")) {
            workspace.previewMaximized = !workspace.previewMaximized;
            workspaceDirty = true;
        }
        SameLineIfFits(ButtonWidth("Reset Layout"));
        if (ImGui::Button("Reset Layout")) ResetWorkspaceLayout();

        if (panelMenuRequested) {
            ImGui::OpenPopup("##GrovePanelsMenu");
            panelMenuRequested = false;
        }
        if (ImGui::BeginPopup("##GrovePanelsMenu")) {
            if (ImGui::MenuItem("Species & Presets", nullptr, &workspace.showPresetBrowser)) workspaceDirty = true;
            if (ImGui::MenuItem("3D Preview", nullptr, &workspace.showPreview)) workspaceDirty = true;
            if (ImGui::MenuItem("Node Graph", nullptr, &workspace.showGraph)) workspaceDirty = true;
            if (ImGui::MenuItem("Properties Inspector", nullptr, &workspace.showInspector)) workspaceDirty = true;
            if (ImGui::MenuItem("Materials", nullptr, &workspace.showMaterials)) workspaceDirty = true;
            if (ImGui::MenuItem("Statistics & Diagnostics", nullptr, &workspace.showStats)) workspaceDirty = true;
            if (ImGui::MenuItem("Foliage Atlas Window", nullptr, &workspace.showAtlasEditor)) workspaceDirty = true;
            ImGui::Separator();
            if (ImGui::MenuItem("Hierarchy View", nullptr, workspace.hierarchyMode)) {
                workspace.hierarchyMode = !workspace.hierarchyMode;
                workspaceDirty = true;
            }
            ImGui::EndPopup();
        }
        DrawCompilePopup();
    }

    void Draw(RenderingServer& renderer, const std::string& projectRoot, bool* open) {
        const ImGuiIO& displayIo = ImGui::GetIO();
        const ImVec2 defaultSize(std::min(1360.0f, std::max(720.0f, displayIo.DisplaySize.x - 16.0f)),
                                 std::min(860.0f, std::max(480.0f, displayIo.DisplaySize.y - 16.0f)));
        ImGui::SetNextWindowSize(defaultSize, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSizeConstraints(ImVec2(720.0f, 480.0f),
            ImVec2(std::max(720.0f, displayIo.DisplaySize.x - 8.0f),
                   std::max(480.0f, displayIo.DisplaySize.y - 8.0f)));
        if (!ImGui::Begin("Grove Studio", open)) {
            ImGui::End();
            return;
        }
        {
            const ImVec2 maxSize(std::max(720.0f, displayIo.DisplaySize.x - 8.0f),
                                 std::max(480.0f, displayIo.DisplaySize.y - 8.0f));
            ImVec2 position = ImGui::GetWindowPos();
            ImVec2 size = ImGui::GetWindowSize();
            bool adjust = false;
            if (size.x > maxSize.x) { size.x = maxSize.x; adjust = true; }
            if (size.y > maxSize.y) { size.y = maxSize.y; adjust = true; }
            if (position.x + size.x > displayIo.DisplaySize.x - 4.0f) {
                position.x = std::max(0.0f, displayIo.DisplaySize.x - size.x - 4.0f);
                adjust = true;
            }
            if (position.y + size.y > displayIo.DisplaySize.y - 4.0f) {
                position.y = std::max(0.0f, displayIo.DisplaySize.y - size.y - 4.0f);
                adjust = true;
            }
            if (position.x < 0.0f) { position.x = 0.0f; adjust = true; }
            if (position.y < 0.0f) { position.y = 0.0f; adjust = true; }
            if (adjust) {
                ImGui::SetWindowPos(position);
                ImGui::SetWindowSize(size);
                // Content region updates after SetWindowSize; request one layout frame.
                ImGui::SetWindowCollapsed(false);
            }
        }
        // Commit a finished interactive drag/slider before toolbar actions run.
        if (interactionStart && !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const Snapshot current = Capture();
            if (!SameSnapshot(*interactionStart, current)) {
                undoStack.push_back(*interactionStart);
                if (undoStack.size() > 128) undoStack.erase(undoStack.begin());
                redoStack.clear();
            }
            interactionStart.reset();
        }

        if (projectRoot != workspaceProjectRoot) {
            workspaceProjectRoot = projectRoot;
            workspaceLoaded = false;
            workspace = GroveWorkspaceLayout{};
            workspaceDirty = false;
        }
        if (!workspaceLoaded) {
            workspaceLoaded = true;
            std::string ignored;
            LoadWorkspaceSettingsImpl(WorkspaceSettingsPath, &ignored);
        }

        DrawToolbar(open);
        ImGui::Separator();
        if (previewDirty) EnsurePreview();

        const Snapshot before = Capture();
        const uint64_t beforeUndoSerial = undoSerial;
        const GroveWorkspaceLayout workspaceBefore = workspace;
        const GrovePreviewSettings previewBefore = previewSettings;

        if (workspace.previewMaximized) {
            ImGui::BeginChild("##GroveMaxPreview", ImVec2(0.0f, 0.0f), true);
            DrawPreview(&renderer);
            ImGui::EndChild();
        } else {
            const ImVec2 available = ImGui::GetContentRegionAvail();
            const float spacingY = ImGui::GetStyle().ItemSpacing.y;
            const float statsHeight = workspace.showStats ? std::clamp(available.y * 0.22f, 108.0f, 176.0f) : 0.0f;
            const float mainHeight = std::max(140.0f, available.y - statsHeight - (workspace.showStats ? spacingY : 0.0f));
            const float splitterThickness = 5.0f;
            float leftWidth = workspace.showPresetBrowser ? std::clamp(workspace.leftWidth, 170.0f, std::max(170.0f, available.x * 0.34f)) : 0.0f;
            float rightWidth = (workspace.showInspector || workspace.showMaterials)
                ? std::clamp(workspace.inspectorWidth, 240.0f, std::max(240.0f, available.x * 0.44f)) : 0.0f;
            const float centerWidth = std::max(120.0f, available.x - leftWidth - rightWidth -
                (workspace.showPresetBrowser ? splitterThickness : 0.0f) -
                ((workspace.showInspector || workspace.showMaterials) ? splitterThickness : 0.0f));

            if (workspace.showPresetBrowser) {
                ImGui::BeginChild("##GroveSpeciesPanel", ImVec2(leftWidth, mainHeight), true);
                DrawSpeciesBrowser();
                ImGui::EndChild();
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::PushID("LeftSplitter");
                VerticalSplitter("##GroveLeftSplitter", mainHeight, leftWidth, false, 170.0f, 520.0f);
                ImGui::PopID();
                workspace.leftWidth = leftWidth;
                ImGui::SameLine(0.0f, 0.0f);
            }

            ImGui::BeginChild("##GroveCenterColumn", ImVec2(centerWidth, mainHeight), false, ImGuiWindowFlags_NoScrollbar);
            {
                const ImVec2 centerAvail = ImGui::GetContentRegionAvail();
                float previewH = centerAvail.y;
                float graphH = 0.0f;
                if (workspace.showPreview && workspace.showGraph) {
                    const float desiredGraph = std::clamp(centerAvail.y * workspace.graphFraction, 150.0f,
                                                          std::max(150.0f, centerAvail.y - 140.0f));
                    previewH = std::max(90.0f, centerAvail.y - desiredGraph - splitterThickness - spacingY * 2.0f);
                    graphH = std::max(60.0f, centerAvail.y - previewH - splitterThickness - spacingY * 2.0f);
                } else if (workspace.showGraph) {
                    previewH = 0.0f;
                    graphH = centerAvail.y;
                }
                if (workspace.showPreview) {
                    ImGui::BeginChild("##GrovePreviewPanel", ImVec2(0.0f, previewH), true);
                    DrawPreview(&renderer);
                    ImGui::EndChild();
                    if (workspace.showGraph) {
                        ImGui::PushID("PreviewSplitter");
                        HorizontalSplitter("##GrovePreviewSplitter", centerAvail.x, centerAvail.y, workspace.graphFraction, 0.20f, 0.72f);
                        ImGui::PopID();
                    }
                }
                if (workspace.showGraph) {
                    ImGui::BeginChild("##GroveGraphPanel", ImVec2(0.0f, graphH > 0.0f ? graphH : 0.0f), true);
                    DrawGraphPanel();
                    ImGui::EndChild();
                }
                if (!workspace.showPreview && !workspace.showGraph) {
                    ImGui::TextDisabled("Enable a panel from Panels to author.");
                }
            }
            ImGui::EndChild();

            if (workspace.showInspector || workspace.showMaterials) {
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::PushID("RightSplitter");
                VerticalSplitter("##GroveRightSplitter", mainHeight, rightWidth, true, 240.0f, 640.0f);
                ImGui::PopID();
                workspace.inspectorWidth = rightWidth;
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::BeginChild("##GroveRightColumn", ImVec2(rightWidth, mainHeight), false, ImGuiWindowFlags_NoScrollbar);
                {
                    const ImVec2 rightAvail = ImGui::GetContentRegionAvail();
                    if (workspace.showInspector && workspace.showMaterials) {
                        const float desiredMaterials = std::clamp(rightAvail.y * workspace.materialsFraction, 110.0f,
                                                                  std::max(110.0f, rightAvail.y - 140.0f));
                        const float inspectorH = std::max(80.0f, rightAvail.y - desiredMaterials - splitterThickness - spacingY * 2.0f);
                        const float materialsH = std::max(70.0f, rightAvail.y - inspectorH - splitterThickness - spacingY * 2.0f);
                        ImGui::BeginChild("##GroveInspectorPanel", ImVec2(0.0f, inspectorH), true);
                        DrawInspector();
                        ImGui::EndChild();
                        ImGui::PushID("MaterialsSplitter");
                        HorizontalSplitter("##GroveMaterialsSplitter", rightAvail.x, rightAvail.y, workspace.materialsFraction, 0.18f, 0.60f);
                        ImGui::PopID();
                        ImGui::BeginChild("##GroveMaterialsPanel", ImVec2(0.0f, materialsH), true);
                        ImGui::TextUnformatted("Materials");
                        ImGui::Separator();
                        DrawMaterialInspector();
                        ImGui::EndChild();
                    } else if (workspace.showInspector) {
                        ImGui::BeginChild("##GroveInspectorPanel", ImVec2(0.0f, 0.0f), true);
                        DrawInspector();
                        ImGui::EndChild();
                    } else if (workspace.showMaterials) {
                        ImGui::BeginChild("##GroveMaterialsPanel", ImVec2(0.0f, 0.0f), true);
                        ImGui::TextUnformatted("Materials");
                        ImGui::Separator();
                        DrawMaterialInspector();
                        ImGui::EndChild();
                    }
                }
                ImGui::EndChild();
            }

            if (workspace.showStats) {
                const float bottomSpace = std::max(0.0f, ImGui::GetContentRegionAvail().y);
                (void)bottomSpace;
                ImGui::BeginChild("##GroveStatsPanel", ImVec2(0.0f, statsHeight), true);
                DrawStatsPanel();
                ImGui::EndChild();
            }
        }

        if (!status.empty()) {
            ImGui::TextColored(statusError ? ImVec4(1.0f, 0.45f, 0.35f, 1.0f) : ImVec4(0.55f, 0.9f, 0.7f, 1.0f),
                               "%s", status.c_str());
        } else {
            ImGui::TextDisabled("Grove Studio - visual procedural tree authoring");
        }

        const std::string afterJson = definition.ToJson();
        const bool definitionChanged = afterJson != before.definitionJson;
        const bool layoutChanged = !SamePositions(before.positions, graphState.positions) ||
                                   !SameNames(before.displayNames, displayNames);
        if (definitionChanged) {
            previewDirty = true;
            graphModelDirty = true;
            SelectFallback();
        }
        if ((definitionChanged || layoutChanged) && undoSerial == beforeUndoSerial) {
            if (!interactionStart) interactionStart = before;
        }
        if (workspace.leftWidth != workspaceBefore.leftWidth ||
            workspace.inspectorWidth != workspaceBefore.inspectorWidth ||
            workspace.graphFraction != workspaceBefore.graphFraction ||
            workspace.materialsFraction != workspaceBefore.materialsFraction ||
            workspace.showPresetBrowser != workspaceBefore.showPresetBrowser ||
            workspace.showPreview != workspaceBefore.showPreview ||
            workspace.showGraph != workspaceBefore.showGraph ||
            workspace.showInspector != workspaceBefore.showInspector ||
            workspace.showMaterials != workspaceBefore.showMaterials ||
            workspace.showStats != workspaceBefore.showStats ||
            workspace.showAtlasEditor != workspaceBefore.showAtlasEditor ||
            workspace.hierarchyMode != workspaceBefore.hierarchyMode ||
            workspace.previewMaximized != workspaceBefore.previewMaximized ||
            previewSettings.wireframe != previewBefore.wireframe ||
            previewSettings.shadedWireframe != previewBefore.shadedWireframe ||
            previewSettings.showGrid != previewBefore.showGrid ||
            previewSettings.windPreview != previewBefore.windPreview ||
            previewSettings.highlightSelection != previewBefore.highlightSelection ||
            previewSettings.foliageOnly != previewBefore.foliageOnly ||
            previewSettings.branchesOnly != previewBefore.branchesOnly ||
            previewSettings.cardWireframe != previewBefore.cardWireframe ||
            previewSettings.showDebugMarkers != previewBefore.showDebugMarkers ||
            previewSettings.isolateSelected != previewBefore.isolateSelected ||
            previewSettings.background != previewBefore.background ||
            previewSettings.lightDirection != previewBefore.lightDirection) {
            workspaceDirty = true;
        }
        if (workspaceDirty && workspaceLoaded && !ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
            ImGui::GetTime() >= workspaceSaveAt) {
            std::string ignored;
            if (SaveWorkspaceSettingsImpl(WorkspaceSettingsPath, &ignored)) workspaceSaveAt = ImGui::GetTime() + 0.25;
        }
        ImGui::End();

        if (workspace.showAtlasEditor) {
            std::string foliageGroupId;
            const int selectedIndex = FindGroup(selectedId);
            if (selectedIndex >= 0 && definition.groups[static_cast<std::size_t>(selectedIndex)].kind ==
                                          Grove::ProceduralGroupKind::Foliage) {
                foliageGroupId = selectedId;
            }
            const bool wasOpen = workspace.showAtlasEditor;
            atlasEditor.Draw(renderer, foliageGroupId, &workspace.showAtlasEditor,
                             [this, foliageGroupId](const std::string& atlasPath) {
                                 if (!foliageGroupId.empty()) SetGroupFoliageAtlas(foliageGroupId, atlasPath);
                             },
                             [this]() { previewDirty = true; });
            if (wasOpen != workspace.showAtlasEditor) workspaceDirty = true;
        }
    }
};

GroveTreeEditor::GroveTreeEditor() : impl(std::make_unique<Impl>()) {}
GroveTreeEditor::~GroveTreeEditor() = default;
void GroveTreeEditor::Reset() { impl->Reset(); }
void GroveTreeEditor::Draw(RenderingServer& renderer, const std::string& projectRoot, bool* open) {
    impl->Draw(renderer, projectRoot, open);
}
void GroveTreeEditor::NewTree() { impl->NewTree(); }
void GroveTreeEditor::LoadPreset(Grove::ProceduralPreset preset, std::string_view textureDirectory) {
    impl->LoadPreset(preset, textureDirectory);
}
void GroveTreeEditor::SetDefinition(Grove::ProceduralTreeDefinition definition, std::string path) {
    impl->SetDefinition(std::move(definition), std::move(path));
}
bool GroveTreeEditor::LoadDefinition(std::string_view path, std::string* error) { return impl->LoadDefinition(path, error); }
bool GroveTreeEditor::SaveDefinition(std::string_view path, std::string* error) { return impl->SaveDefinition(path, error); }
bool GroveTreeEditor::Undo() { return impl->Undo(); }
bool GroveTreeEditor::Redo() { return impl->Redo(); }
void GroveTreeEditor::RandomizeTreeSeed() { impl->RandomizeTreeSeed(); }
bool GroveTreeEditor::AddGroup(Grove::ProceduralGroupKind kind, std::string_view parentId) { return impl->AddGroup(kind, parentId); }
bool GroveTreeEditor::RemoveSelectedGroup() { return impl->RemoveSelectedGroup(); }
bool GroveTreeEditor::DuplicateSelectedGroup() { return impl->DuplicateSelectedGroup(); }
bool GroveTreeEditor::MoveSelectedGroup(int delta) { return impl->MoveSelectedGroup(delta); }
void GroveTreeEditor::SetSelectedGroup(std::string_view id) { impl->SetSelectedGroup(id); }
std::string GroveTreeEditor::SelectedGroupId() const { return impl->selectedId; }
bool GroveTreeEditor::RemoveGroup(std::string_view id) { return impl->RemoveGroup(id); }
bool GroveTreeEditor::DuplicateGroup(std::string_view id) { return impl->DuplicateGroup(id); }
bool GroveTreeEditor::SetGroupEnabled(std::string_view id, bool enabled) { return impl->SetGroupEnabled(id, enabled); }
bool GroveTreeEditor::SetGroupDisplayName(std::string_view id, std::string_view name) {
    return impl->SetGroupDisplayName(id, name);
}
bool GroveTreeEditor::SetGroupGrowthCurve(std::string_view id, const Grove::DistributionCurve& curve) {
    return impl->SetGroupGrowthCurve(id, curve);
}
bool GroveTreeEditor::SetGroupFoliageAtlas(std::string_view id, std::string_view atlasPath) {
    return impl->SetGroupFoliageAtlas(id, atlasPath);
}
std::string GroveTreeEditor::GroupDisplayName(std::string_view id) const { return impl->GroupDisplayName(id); }
bool GroveTreeEditor::CanReparentGroup(std::string_view id, std::string_view newParentId, std::string* error) const {
    return impl->CanReparentGroup(id, newParentId, error);
}
bool GroveTreeEditor::ReparentGroup(std::string_view id, std::string_view newParentId, std::string* error) {
    return impl->ReparentGroup(id, newParentId, error);
}
bool GroveTreeEditor::SetNodePosition(std::string_view id, float x, float y) { return impl->SetNodePosition(id, x, y); }
bool GroveTreeEditor::NodePosition(std::string_view id, float& x, float& y) const { return impl->NodePosition(id, x, y); }
void GroveTreeEditor::AutoLayoutGraph() { impl->AutoLayoutGraph(); }
void GroveTreeEditor::FrameAllGraph() { impl->FrameAllGraph(); }
void GroveTreeEditor::FrameSelectedGraph() { impl->FrameSelectedGraph(); }
void GroveTreeEditor::SelectGroup(std::string_view id, bool additive) { impl->SelectGroup(id, additive); }
std::vector<std::string> GroveTreeEditor::SelectedGroupIds() const { return impl->SelectedGroupIds(); }
std::vector<std::string> GroveTreeEditor::GraphNodeIds() const { return impl->GraphNodeIds(); }
std::size_t GroveTreeEditor::GraphLinkCount() const { return impl->GraphLinkCount(); }
std::string GroveTreeEditor::EditorMetadataPath() const { return impl->EditorMetadataPath(); }
const GroveWorkspaceLayout& GroveTreeEditor::WorkspaceLayout() const { return impl->WorkspaceLayout(); }
void GroveTreeEditor::SetWorkspaceLayout(const GroveWorkspaceLayout& layout) { impl->SetWorkspaceLayout(layout); }
void GroveTreeEditor::ResetWorkspaceLayout() { impl->ResetWorkspaceLayout(); }
const GrovePreviewSettings& GroveTreeEditor::PreviewSettings() const { return impl->PreviewSettings(); }
void GroveTreeEditor::SetPreviewSettings(const GrovePreviewSettings& settings) { impl->SetPreviewSettings(settings); }
std::string GroveTreeEditor::PreviewHighlightGroup() const { return impl->PreviewHighlightGroup(); }
bool GroveTreeEditor::SaveWorkspaceSettings(std::string_view path, std::string* error) {
    return impl->SaveWorkspaceSettings(path, error);
}
bool GroveTreeEditor::LoadWorkspaceSettings(std::string_view path, std::string* error) {
    return impl->LoadWorkspaceSettings(path, error);
}
const Grove::ProceduralTreeDefinition& GroveTreeEditor::Definition() const { return impl->definition; }
bool GroveTreeEditor::EnsurePreview() { return impl->EnsurePreview(); }
bool GroveTreeEditor::PreviewValid() const { return impl->previewValid; }
std::string GroveTreeEditor::PreviewError() const { return impl->previewError; }
uint64_t GroveTreeEditor::PreviewGenerationCount() const { return impl->previewGenerationCount; }
double GroveTreeEditor::LastPreviewGenerationMs() const { return impl->lastPreviewGenerationMs; }
bool GroveTreeEditor::PreviewDirty() const { return impl->previewDirty; }
bool GroveTreeEditor::CanUndo() const { return impl->CanUndo(); }
bool GroveTreeEditor::CanRedo() const { return impl->CanRedo(); }
std::string GroveTreeEditor::CurrentPath() const { return impl->path; }
const std::string& GroveTreeEditor::LastStatus() const { return impl->status; }

} // namespace Crescendo

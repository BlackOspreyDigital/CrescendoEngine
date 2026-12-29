#include "servers/interface/GroveTreeEditor.hpp"

#include "servers/rendering/RenderingServer.hpp"
#include <crescendo/VirtualFileSystem.hpp>

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <chrono>
#include <cmath>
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

constexpr std::array<const char*, 4> PivotNames{"origin", "base", "center", "tip"};
constexpr double zeroDouble = 0.0;
constexpr double oneDouble = 1.0;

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

bool DragDouble(const char* label, double& value, double speed = 0.05,
                double min = -100000.0, double max = 100000.0, const char* format = "%.3f") {
    ImGui::SetNextItemWidth(-80.0f);
    return ImGui::DragScalar(label, ImGuiDataType_Double, &value, speed, &min, &max, format);
}

bool DragFloatValue(const char* label, float& value, float speed = 0.05f,
                    float min = -100000.0f, float max = 100000.0f, const char* format = "%.3f") {
    ImGui::SetNextItemWidth(-80.0f);
    return ImGui::DragFloat(label, &value, speed, min, max, format);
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

bool CurveEditor(const char* label, Grove::DistributionCurve& curve,
                 std::string& dragGroup, int& dragPoint, const std::string& ownerId) {
    bool changed = false;
    const ImVec2 size(240.0f, 104.0f);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(label, size,
        ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(26, 31, 38, 255));
    draw->AddRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(80, 94, 112, 255));
    for (int i = 1; i < 4; ++i) {
        const float fx = origin.x + size.x * static_cast<float>(i) / 4.0f;
        const float fy = origin.y + size.y * static_cast<float>(i) / 4.0f;
        draw->AddLine(ImVec2(fx, origin.y), ImVec2(fx, origin.y + size.y), IM_COL32(48, 57, 68, 255));
        draw->AddLine(ImVec2(origin.x, fy), ImVec2(origin.x + size.x, fy), IM_COL32(48, 57, 68, 255));
    }
    const auto toScreen = [&](const glm::dvec2& p) {
        return ImVec2(origin.x + static_cast<float>(p.x) * size.x,
                      origin.y + (1.0f - static_cast<float>(p.y)) * size.y);
    };
    for (std::size_t i = 1; i < curve.points.size(); ++i) {
        draw->AddLine(toScreen(curve.points[i - 1]), toScreen(curve.points[i]), IM_COL32(98, 201, 172, 255), 2.0f);
    }
    for (std::size_t i = 0; i < curve.points.size(); ++i) {
        const bool active = dragGroup == ownerId && dragPoint == static_cast<int>(i);
        draw->AddCircleFilled(toScreen(curve.points[i]), active ? 5.5f : 4.0f,
                              active ? IM_COL32(255, 190, 110, 255) : IM_COL32(180, 231, 215, 255));
    }

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const auto findHit = [&]() -> int {
        int best = -1;
        float bestDistance = 10.0f;
        for (std::size_t i = 0; i < curve.points.size(); ++i) {
            const ImVec2 point = toScreen(curve.points[i]);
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
        if (hit > 0 && hit + 1 < static_cast<int>(curve.points.size())) {
            curve.points.erase(curve.points.begin() + hit);
            dragGroup.clear();
            dragPoint = -1;
            changed = true;
        }
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const int hit = findHit();
        if (hit >= 0) {
            dragGroup = ownerId;
            dragPoint = hit;
        } else if (curve.points.size() < Grove::MaxProceduralCurvePoints) {
            const double x = std::clamp(static_cast<double>(mouse.x - origin.x) / size.x, 0.02, 0.98);
            const double y = std::clamp(1.0 - static_cast<double>(mouse.y - origin.y) / size.y, 0.0, 1.0);
            std::size_t insert = 1;
            while (insert < curve.points.size() && curve.points[insert].x < x) ++insert;
            const double gap = 0.01;
            if (x > curve.points[insert - 1].x + gap && x < curve.points[insert].x - gap) {
                curve.points.insert(curve.points.begin() + static_cast<std::ptrdiff_t>(insert), {x, y});
                dragGroup = ownerId;
                dragPoint = static_cast<int>(insert);
                changed = true;
            }
        }
    }
    if (!dragGroup.empty() && dragGroup == ownerId && dragPoint >= 0 &&
        dragPoint < static_cast<int>(curve.points.size())) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            auto& point = curve.points[static_cast<std::size_t>(dragPoint)];
            const double previousX = dragPoint > 0 ? curve.points[static_cast<std::size_t>(dragPoint - 1)].x + 0.01 : 0.0;
            const double nextX = dragPoint + 1 < static_cast<int>(curve.points.size())
                ? curve.points[static_cast<std::size_t>(dragPoint + 1)].x - 0.01 : 1.0;
            const double nx = dragPoint == 0 ? 0.0 :
                (dragPoint + 1 == static_cast<int>(curve.points.size()) ? 1.0 :
                 std::clamp(static_cast<double>(mouse.x - origin.x) / size.x, previousX, nextX));
            const double ny = std::clamp(1.0 - static_cast<double>(mouse.y - origin.y) / size.y, 0.0, 1.0);
            if (nx != point.x || ny != point.y) {
                point.x = nx;
                point.y = ny;
                changed = true;
            }
        } else {
            dragGroup.clear();
            dragPoint = -1;
        }
    }
    ImGui::TextDisabled("Click to add, drag points, right-click interior point to remove");
    return changed;
}

bool ValidParent(Grove::ProceduralGroupKind child, Grove::ProceduralGroupKind parent) {
    const auto isStem = [](Grove::ProceduralGroupKind kind) {
        return kind == Grove::ProceduralGroupKind::Trunk || kind == Grove::ProceduralGroupKind::Branch ||
               kind == Grove::ProceduralGroupKind::Twig || kind == Grove::ProceduralGroupKind::Root;
    };
    if (child == Grove::ProceduralGroupKind::Tree) return false;
    if (parent == Grove::ProceduralGroupKind::Tree) {
        return child == Grove::ProceduralGroupKind::Trunk || child == Grove::ProceduralGroupKind::Root ||
               child == Grove::ProceduralGroupKind::Mesh;
    }
    if (!isStem(parent)) return false;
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

} // namespace

struct GroveTreeEditor::Impl {
    Grove::ProceduralTreeDefinition definition = BlankDefinition();
    std::string path = "assets/grove/trees/untitled.gtree";
    std::vector<Grove::ProceduralTreeDefinition> undoStack;
    std::vector<Grove::ProceduralTreeDefinition> redoStack;
    std::optional<Grove::ProceduralTreeDefinition> interactionStart;
    std::string selectedId = "tree";
    std::string status;
    bool statusError = false;

    char pathBuffer[512]{};
    char runtimePathBuffer[512]{};
    char bakedDirBuffer[512]{};
    char impostorPathBuffer[512]{};
    bool compileImpostor = false;
    char compileStatus[512]{};
    bool compileStatusError = false;

    int previewVariant = 0;
    int previewLod = 0;
    bool wireframe = false;
    float yaw = 0.65f;
    float pitch = 0.22f;
    float distance = 12.0f;
    glm::vec3 target{0.0f, 0.0f, 4.0f};
    bool frameRequested = false;
    int presetSelection = 0;

    bool previewDirty = true;
    bool previewValid = false;
    std::string previewError;
    Grove::ProceduralVariantData previewData;
    uint64_t previewDefinitionHash = 0;
    uint64_t previewGenerationCount = 0;
    double lastPreviewGenerationMs = 0.0;

    std::string curveDragGroup;
    int curveDragPoint = -1;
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

    void PushUndo(const Grove::ProceduralTreeDefinition& before) {
        undoStack.push_back(before);
        if (undoStack.size() > 128) undoStack.erase(undoStack.begin());
        redoStack.clear();
    }

    void SelectFallback() {
        FindGroup(selectedId);
        if (!FindGroup(selectedId)) {
            for (const auto& group : definition.groups) {
                if (group.kind == Grove::ProceduralGroupKind::Tree) {
                    selectedId = group.id;
                    break;
                }
            }
            if (selectedId.empty() && !definition.groups.empty()) selectedId = definition.groups.front().id;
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
        curveDragGroup.clear();
        curveDragPoint = -1;
        openNodes.clear();
        previewVariant = 0;
        previewLod = 0;
        wireframe = false;
        yaw = 0.65f;
        pitch = 0.22f;
        distance = 12.0f;
        target = {0.0f, 0.0f, 4.0f};
        previewDirty = true;
        previewValid = false;
        previewError.clear();
        previewData = {};
        previewDefinitionHash = 0;
        previewGenerationCount = 0;
        lastPreviewGenerationMs = 0.0;
        compileStatus[0] = '\0';
        compileStatusError = false;
        SyncBuffers();
        SyncCompileBuffers();
    }

    int FindGroup(std::string_view id) const {
        for (std::size_t i = 0; i < definition.groups.size(); ++i) {
            if (definition.groups[i].id == id) return static_cast<int>(i);
        }
        return -1;
    }

    std::string UniqueId(const std::string& base) const {
        std::string candidate = base;
        int suffix = 2;
        while (FindGroup(candidate) >= 0) {
            candidate = base + "_" + std::to_string(suffix++);
        }
        return candidate;
    }

    void ClearHistory() {
        undoStack.clear();
        redoStack.clear();
        interactionStart.reset();
    }

    void NewTree() {
        Reset();
        SetStatus("New tree created. Add a trunk or branch group to begin.");
    }

    void LoadPreset(Grove::ProceduralPreset preset,
                    std::string_view textureDirectory = "assets/grove/procedural/textures") {
        definition = Grove::MakeProceduralPreset(preset, textureDirectory);
        path = "assets/grove/trees/" + definition.id + ".gtree";
        ClearHistory();
        selectedId = "trunk";
        if (!FindGroup(selectedId)) selectedId = "tree";
        curveDragGroup.clear();
        curveDragPoint = -1;
        openNodes.clear();
        previewVariant = 0;
        previewLod = 0;
        SyncBuffers();
        SyncCompileBuffers();
        previewDirty = true;
        previewValid = false;
        previewError.clear();
        SetStatus("Loaded " + std::string(Grove::ProceduralPresetName(preset)) + " preset.");
    }

    void SetDefinition(Grove::ProceduralTreeDefinition value, std::string newPath = {}) {
        definition = std::move(value);
        if (!newPath.empty()) path = std::move(newPath);
        ClearHistory();
        selectedId = "tree";
        SelectFallback();
        curveDragGroup.clear();
        curveDragPoint = -1;
        openNodes.clear();
        previewVariant = 0;
        previewLod = 0;
        SyncBuffers();
        SyncCompileBuffers();
        previewDirty = true;
        previewValid = false;
        previewError.clear();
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
        ClearHistory();
        selectedId = "tree";
        SelectFallback();
        curveDragGroup.clear();
        curveDragPoint = -1;
        openNodes.clear();
        previewVariant = 0;
        previewLod = 0;
        SyncBuffers();
        SyncCompileBuffers();
        previewDirty = true;
        previewValid = false;
        previewError.clear();
        SetStatus("Loaded " + path + ".");
        return true;
    }

    bool SaveDefinition(std::string_view requestedPath, std::string* error = nullptr) {
        std::string localError;
        if (!definition.Save(requestedPath, &localError)) {
            if (error) *error = localError;
            SetStatus(localError, true);
            return false;
        }
        path = std::string(requestedPath);
        SyncBuffers();
        SetStatus("Saved " + path + ".");
        if (error) error->clear();
        return true;
    }

    bool Undo() {
        if (undoStack.empty()) return false;
        redoStack.push_back(definition);
        definition = std::move(undoStack.back());
        undoStack.pop_back();
        SelectFallback();
        previewDirty = true;
        SetStatus("Undo.");
        return true;
    }

    bool Redo() {
        if (redoStack.empty()) return false;
        undoStack.push_back(definition);
        definition = std::move(redoStack.back());
        redoStack.pop_back();
        SelectFallback();
        previewDirty = true;
        SetStatus("Redo.");
        return true;
    }

    void RandomizeTreeSeed() {
        const auto before = definition;
        PushUndo(before);
        const uint64_t now = static_cast<uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        definition.seed = Mix64(now ^ definition.seed ^ 0x9e3779b97f4a7c15ULL);
        previewDirty = true;
        SetStatus("Randomized tree seed.");
    }

    Grove::ProceduralGroup MakeGroup(Grove::ProceduralGroupKind kind, const std::string& id,
                                     const std::string& parentId, Grove::ProceduralGroupKind parentKind) {
        Grove::ProceduralGroup group;
        group.id = id;
        group.kind = kind;
        group.parent = parentId;
        group.material = kind == Grove::ProceduralGroupKind::Foliage ? "foliage" : "bark";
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
        const auto before = definition;
        std::string parent = parentId.empty() ? selectedId : std::string(parentId);
        const int parentIndex = FindGroup(parent);
        if (parentIndex < 0) {
            SetStatus("Select a valid parent group first.", true);
            return false;
        }
        if (!ValidParent(kind, definition.groups[static_cast<std::size_t>(parentIndex)].kind)) {
            SetStatus("That group kind cannot be parented under " +
                      std::string(Grove::ProceduralGroupKindName(definition.groups[static_cast<std::size_t>(parentIndex)].kind)) + ".",
                      true);
            return false;
        }
        const std::string id = UniqueId(MakeDefaultId(kind));
        definition.groups.push_back(MakeGroup(kind, id, parent,
            definition.groups[static_cast<std::size_t>(parentIndex)].kind));
        if (kind == Grove::ProceduralGroupKind::Mesh) definition.groups.back().meshAssets.push_back("assets/grove/imported.glb");
        PushUndo(before);
        selectedId = id;
        previewDirty = true;
        SetStatus("Added " + id + " under " + parent + ".");
        return true;
    }

    bool RemoveSelectedGroup() {
        const int index = FindGroup(selectedId);
        if (index < 0) return false;
        if (definition.groups[static_cast<std::size_t>(index)].kind == Grove::ProceduralGroupKind::Tree) {
            SetStatus("The tree root cannot be removed.", true);
            return false;
        }
        const auto before = definition;
        std::set<std::string> removed;
        removed.insert(selectedId);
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
        selectedId = parent.empty() ? "tree" : parent;
        SelectFallback();
        PushUndo(before);
        previewDirty = true;
        SetStatus("Removed group.");
        return true;
    }

    bool DuplicateSelectedGroup() {
        const int index = FindGroup(selectedId);
        if (index < 0) return false;
        if (definition.groups[static_cast<std::size_t>(index)].kind == Grove::ProceduralGroupKind::Tree) {
            SetStatus("The tree root cannot be duplicated as a child.", true);
            return false;
        }
        const auto before = definition;
        std::set<std::string> included{selectedId};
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
        std::vector<Grove::ProceduralGroup> subtree;
        for (const auto& group : definition.groups) {
            if (included.count(group.id)) subtree.push_back(group);
        }
        std::map<std::string, std::string> replacements;
        std::string newRoot;
        for (const auto& group : subtree) {
            const std::string base = group.id + "_copy";
            std::string candidate = base;
            int suffix = 2;
            while (FindGroup(candidate) >= 0 || replacements.count(candidate)) candidate = base + "_" + std::to_string(suffix++);
            replacements.emplace(group.id, candidate);
            if (group.id == selectedId) newRoot = candidate;
        }
        std::vector<Grove::ProceduralGroup> copies;
        copies.reserve(subtree.size());
        for (const auto& group : subtree) {
            Grove::ProceduralGroup copy = group;
            copy.id = replacements.at(group.id);
            if (group.id == selectedId) copy.parent = group.parent;
            else copy.parent = replacements.at(group.parent);
            copies.push_back(std::move(copy));
        }
        definition.groups.insert(definition.groups.end(), copies.begin(), copies.end());
        selectedId = newRoot;
        PushUndo(before);
        previewDirty = true;
        SetStatus("Duplicated group subtree.");
        return true;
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
        const auto before = definition;
        std::swap(definition.groups[static_cast<std::size_t>(index)],
                  definition.groups[static_cast<std::size_t>(siblings[static_cast<std::size_t>(targetPosition)])]);
        PushUndo(before);
        previewDirty = true;
        return true;
    }

    void SetSelectedGroup(std::string_view id) {
        if (FindGroup(id) >= 0) {
            selectedId = std::string(id);
            curveDragGroup.clear();
            curveDragPoint = -1;
        }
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
        if (previewVariant >= static_cast<int>(definition.variants)) previewVariant = std::max(0, static_cast<int>(definition.variants) - 1);
        if (previewLod < 0) previewLod = 0;
        if (previewLod >= static_cast<int>(definition.lod.count)) previewLod = std::max(0, static_cast<int>(definition.lod.count) - 1);
        const auto start = std::chrono::steady_clock::now();
        const std::string serialized = definition.ToJson();
        auto generated = Grove::GenerateProceduralVariant(definition, static_cast<uint32_t>(previewVariant));
        previewDefinitionHash = HashString64(serialized);
        ++previewGenerationCount;
        lastPreviewGenerationMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        if (!generated) {
            previewValid = false;
            previewError = generated.error;
            previewData = {};
            return;
        }
        previewData = std::move(*generated.variant);
        previewLod = std::clamp(previewLod, 0, std::max(0, static_cast<int>(previewData.lods.size()) - 1));
        previewValid = true;
        previewError.clear();
    }

    void FrameSelected() {
        if (!previewValid || previewLod < 0 || previewLod >= static_cast<int>(previewData.lods.size())) return;
        const auto& lod = previewData.lods[static_cast<std::size_t>(previewLod)];
        const auto found = lod.groupBounds.find(selectedId);
        const Grove::Bounds& bounds = found != lod.groupBounds.end() ? found->second : lod.bounds;
        if (bounds.min.x > bounds.max.x) return;
        const glm::vec3 center = (bounds.min + bounds.max) * 0.5f;
        const glm::vec3 extent = bounds.max - bounds.min;
        const float radius = std::max(0.25f, glm::length(extent) * 0.5f);
        target = center;
        distance = std::max(1.0f, radius * 2.8f);
        pitch = 0.22f;
    }

    void DrawHierarchy() {
        ImGui::TextUnformatted("Hierarchy");
        ImGui::Separator();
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
                }
                ImGui::SameLine();
            } else {
                ImGui::TextDisabled("*");
                ImGui::SameLine();
            }
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
                ImGuiTreeNodeFlags_DefaultOpen;
            if (group->id == selectedId) flags |= ImGuiTreeNodeFlags_Selected;
            const auto childIt = children.find(group->id);
            const bool hasChildren = childIt != children.end() && !childIt->second.empty();
            if (!hasChildren) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
            const bool open = ImGui::TreeNodeEx(group->id.c_str(), flags, "%s  [%s]",
                                                group->id.c_str(), std::string(Grove::ProceduralGroupKindName(group->kind)).c_str());
            if (ImGui::IsItemClicked()) SetSelectedGroup(group->id);
            if (open && hasChildren) {
                for (const auto* child : childIt->second) drawNode(child);
                ImGui::TreePop();
            }
            ImGui::PopID();
        };
        drawNode(root);
        ImGui::Separator();
        ImGui::Text("Selected: %s", selectedId.c_str());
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
                if (ImGui::MenuItem(Grove::ProceduralGroupKindName(kind).data())) {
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

    void DrawMaterialInspector() {
        if (!ImGui::CollapsingHeader("Materials", ImGuiTreeNodeFlags_DefaultOpen)) return;
        for (std::size_t i = 0; i < definition.materials.size(); ++i) {
            auto& material = definition.materials[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::Text("Material: %s", material.id.c_str());
            ImGui::InputText("Base Color Texture", &material.baseColorTexture);
            if (ImGui::ColorEdit4("Base Color", &material.baseColor.x, ImGuiColorEditFlags_AlphaBar)) {}
            DragFloatValue("Roughness", material.roughness, 0.02f, 0.0f, 1.0f);
            DragFloatValue("Metallic", material.metallic, 0.02f, 0.0f, 1.0f);
            ImGui::Checkbox("Double Sided", &material.doubleSided);
            ImGui::Checkbox("Alpha Masked", &material.alphaMasked);
            DragFloatValue("Alpha Cutoff", material.alphaCutoff, 0.01f, 0.01f, 1.0f);
            ImGui::Separator();
            ImGui::PopID();
        }
    }

    void DrawTreeInspector(Grove::ProceduralTreeDefinition& /*unused*/, ImGuiTreeNodeFlags flags) {
        ImGui::TextDisabled("Tree root definition");
        ImGui::InputText("Name", &definition.name);
        ImGui::Text("Id: %s", definition.id.c_str());
        unsigned long long seed = definition.seed;
        if (ImGui::InputScalar("Seed", ImGuiDataType_U64, &seed)) definition.seed = static_cast<uint64_t>(seed);
        if (ImGui::Button("Randomize Tree Seed")) RandomizeTreeSeed();
        ImGui::SetNextItemWidth(-1.0f);
        int variants = static_cast<int>(definition.variants);
        if (ImGui::SliderInt("Variant Count", &variants, 1, static_cast<int>(Grove::MaxTreeVariants))) {
            definition.variants = static_cast<uint32_t>(variants);
        }
        double stiffness = definition.windStiffness;
        if (DragDouble("Wind Stiffness", stiffness, 0.01, 0.25, 2.0)) {
            definition.windStiffness = static_cast<float>(stiffness);
        }
        ImGui::Checkbox("Cast Shadows", &definition.castShadows);
        bool hasCollision = definition.collision.has_value();
        if (ImGui::Checkbox("Trunk Collision Capsule", &hasCollision)) {
            if (hasCollision) definition.collision = Grove::TrunkCapsule{0.3, 4.0};
            else definition.collision.reset();
        }
        if (definition.collision) {
            DragDouble("Capsule Radius", definition.collision->radius, 0.01, 0.01, 100.0);
            DragDouble("Capsule Height", definition.collision->height, 0.05, 0.02, 1000.0);
        }
        if (ImGui::CollapsingHeader("LOD Generation", ImGuiTreeNodeFlags_DefaultOpen)) {
            int lodCount = static_cast<int>(definition.lod.count);
            if (ImGui::SliderInt("LOD Count", &lodCount, 1, 3)) definition.lod.count = static_cast<uint32_t>(lodCount);
            for (int i = 0; i < 3; ++i) {
                ImGui::PushID(i);
                ImGui::Text("LOD %d", i);
                double branch = definition.lod.branchRetain[static_cast<std::size_t>(i)];
                double twig = definition.lod.twigRetain[static_cast<std::size_t>(i)];
                double foliage = definition.lod.foliageRetain[static_cast<std::size_t>(i)];
                ImGui::SetNextItemWidth(105.0f);
                if (ImGui::DragScalar("Branch", ImGuiDataType_Double, &branch, 0.02, &zeroDouble, &oneDouble, "%.2f"))
                    definition.lod.branchRetain[static_cast<std::size_t>(i)] = std::clamp(branch, 0.0, 1.0);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(105.0f);
                if (ImGui::DragScalar("Twig", ImGuiDataType_Double, &twig, 0.02, &zeroDouble, &oneDouble, "%.2f"))
                    definition.lod.twigRetain[static_cast<std::size_t>(i)] = std::clamp(twig, 0.0, 1.0);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(105.0f);
                if (ImGui::DragScalar("Foliage", ImGuiDataType_Double, &foliage, 0.02, &zeroDouble, &oneDouble, "%.2f"))
                    definition.lod.foliageRetain[static_cast<std::size_t>(i)] = std::clamp(foliage, 0.0, 1.0);
                int minRadial = static_cast<int>(definition.lod.minRadial[static_cast<std::size_t>(i)]);
                int minLong = static_cast<int>(definition.lod.minLongitudinal[static_cast<std::size_t>(i)]);
                ImGui::SetNextItemWidth(105.0f);
                if (ImGui::DragInt("Radial Min", &minRadial, 1, 3, static_cast<int>(Grove::MaxProceduralResolution)))
                    definition.lod.minRadial[static_cast<std::size_t>(i)] = static_cast<uint32_t>(minRadial);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(105.0f);
                if (ImGui::DragInt("Longitudinal Min", &minLong, 1, 1, static_cast<int>(Grove::MaxProceduralLongitudinalResolution)))
                    definition.lod.minLongitudinal[static_cast<std::size_t>(i)] = static_cast<uint32_t>(minLong);
                ImGui::PopID();
            }
        }
        if (ImGui::CollapsingHeader("Geometry Budgets", ImGuiTreeNodeFlags_DefaultOpen)) {
            int triangles = static_cast<int>(definition.budget.maxTriangles);
            int vertices = static_cast<int>(definition.budget.maxVertices);
            int groups = static_cast<int>(definition.budget.maxGroups);
            int instances = static_cast<int>(definition.budget.maxInstances);
            int depth = static_cast<int>(definition.budget.maxDepth);
            if (ImGui::DragInt("Max Triangles", &triangles, 250, 1, static_cast<int>(Grove::MaxProceduralBudgetTriangles)))
                definition.budget.maxTriangles = static_cast<uint32_t>(triangles);
            if (ImGui::DragInt("Max Vertices", &vertices, 250, 1, static_cast<int>(Grove::MaxProceduralBudgetVertices)))
                definition.budget.maxVertices = static_cast<uint32_t>(vertices);
            if (ImGui::DragInt("Max Groups", &groups, 1, 1, static_cast<int>(Grove::MaxProceduralGroups)))
                definition.budget.maxGroups = static_cast<uint32_t>(groups);
            if (ImGui::DragInt("Max Instances", &instances, 16, 1, static_cast<int>(Grove::MaxProceduralInstances)))
                definition.budget.maxInstances = static_cast<uint32_t>(instances);
            if (ImGui::DragInt("Max Depth", &depth, 1, 1, static_cast<int>(Grove::MaxProceduralDepth)))
                definition.budget.maxDepth = static_cast<uint32_t>(depth);
        }
        DrawMaterialInspector();
        (void)flags;
    }

    void DrawGroupInspector(Grove::ProceduralGroup& group) {
        ImGui::Text("Id: %s", group.id.c_str());
        ImGui::Text("Kind: %s", std::string(Grove::ProceduralGroupKindName(group.kind)).c_str());
        ImGui::Text("Parent: %s", group.parent.c_str());
        if (group.kind != Grove::ProceduralGroupKind::Tree) {
            ImGui::Checkbox("Enabled", &group.enabled);
        }
        unsigned long long groupSeed = group.seed;
        if (ImGui::InputScalar("Group Seed", ImGuiDataType_U64, &groupSeed)) group.seed = static_cast<uint64_t>(groupSeed);
        if (ImGui::Button("Nudge Group Seed")) group.seed += 0x9e3779b97f4a7c15ULL;

        const bool stem = group.kind == Grove::ProceduralGroupKind::Trunk || group.kind == Grove::ProceduralGroupKind::Branch ||
                          group.kind == Grove::ProceduralGroupKind::Twig || group.kind == Grove::ProceduralGroupKind::Root;
        const bool attached = group.kind != Grove::ProceduralGroupKind::Tree && group.kind != Grove::ProceduralGroupKind::Trunk;
        if (!group.meshAssets.empty() || group.kind == Grove::ProceduralGroupKind::Mesh) {
            ImGui::Separator();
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
            int pivot = 0;
            for (std::size_t i = 0; i < PivotNames.size(); ++i) if (group.pivot == PivotNames[i]) pivot = static_cast<int>(i);
            if (ImGui::Combo("Pivot", &pivot, PivotNames.data(), static_cast<int>(PivotNames.size()))) group.pivot = PivotNames[static_cast<std::size_t>(pivot)];
            float offset[3] = {static_cast<float>(group.attachmentOffset.x), static_cast<float>(group.attachmentOffset.y),
                               static_cast<float>(group.attachmentOffset.z)};
            if (ImGui::DragFloat3("Attachment Offset", offset, 0.02f)) group.attachmentOffset = {offset[0], offset[1], offset[2]};
            float rotation[3] = {static_cast<float>(group.attachmentRotation.x), static_cast<float>(group.attachmentRotation.y),
                                 static_cast<float>(group.attachmentRotation.z)};
            if (ImGui::DragFloat3("Attachment Rotation", rotation, 0.5f)) group.attachmentRotation = {rotation[0], rotation[1], rotation[2]};
        }

        if (stem) {
            ImGui::Separator();
            ImGui::TextUnformatted("Stem Geometry");
            RangeEditor("Length / Height (m)", group.length, 0.001, 200.0, 0.05);
            DragDouble("Base Radius (m)", group.baseRadius, 0.005, 0.0, 20.0);
            DragDouble("Tip Radius (m)", group.tipRadius, 0.005, 0.0, 20.0);
            DragDouble("Taper Exponent", group.taper, 0.02, 0.1, 8.0);
            int radial = static_cast<int>(group.radialResolution);
            int longitudinal = static_cast<int>(group.longitudinalResolution);
            if (ImGui::DragInt("Radial Resolution", &radial, 1, 3, static_cast<int>(Grove::MaxProceduralResolution)))
                group.radialResolution = static_cast<uint32_t>(radial);
            if (ImGui::DragInt("Longitudinal Resolution", &longitudinal, 1, 1, static_cast<int>(Grove::MaxProceduralLongitudinalResolution)))
                group.longitudinalResolution = static_cast<uint32_t>(longitudinal);
            DragDouble("Curvature", group.curvature, 0.01, 0.0, 8.0);
            DragDouble("Directional Noise", group.directionalNoise, 0.01, 0.0, 4.0);
            DragDouble("Gravity / Droop", group.gravity, 0.01, -8.0, 8.0);
            DragDouble("Wind Start", group.windStart, 0.01, 0.0, 1.0);
            DragDouble("Wind End", group.windEnd, 0.01, 0.0, 1.0);
        }
        if (attached && group.kind != Grove::ProceduralGroupKind::Mesh) {
            ImGui::Separator();
            ImGui::TextUnformatted("Attachment Distribution");
            RangeEditor("Count", group.count, 0.0, static_cast<double>(Grove::MaxProceduralCount), 1.0, true);
            DragDouble("Attach Start", group.attachStart, 0.01, 0.0, 1.0);
            DragDouble("Attach End", group.attachEnd, 0.01, 0.0, 1.0);
            CurveEditor("Growth Curve", group.growthCurve, curveDragGroup, curveDragPoint, selectedId);
            RangeEditor("Scale Variation", group.scaleVariation, 0.05, 5.0, 0.01);
            DragDouble("Orientation Variation (deg)", group.orientationVariation, 0.5, 0.0, 180.0);
        }
        if (group.kind == Grove::ProceduralGroupKind::Branch || group.kind == Grove::ProceduralGroupKind::Twig ||
            group.kind == Grove::ProceduralGroupKind::Root || group.kind == Grove::ProceduralGroupKind::Mesh) {
            RangeEditor("Branch Angle (deg)", group.branchAngle, 0.0, 180.0, 1.0);
            RangeEditor("Azimuth (deg)", group.azimuth, 0.0, 360.0, 1.0);
        }
        if (group.kind == Grove::ProceduralGroupKind::Foliage) {
            ImGui::Separator();
            ImGui::TextUnformatted("Foliage Cards");
            DragDouble("Foliage Density", group.foliageDensity, 0.02, 0.0, 4.0);
            DragDouble("Card Width (m)", group.cardWidth, 0.02, 0.01, 20.0);
            DragDouble("Card Height (m)", group.cardHeight, 0.02, 0.01, 20.0);
            DragDouble("Wind Start", group.windStart, 0.01, 0.0, 1.0);
            DragDouble("Wind End", group.windEnd, 0.01, 0.0, 1.0);
        }

        ImGui::Separator();
        std::string material = group.material;
        if (ImGui::BeginCombo("Material", material.c_str())) {
            for (const auto& entry : definition.materials) {
                if (ImGui::Selectable(entry.id.c_str(), entry.id == material)) group.material = entry.id;
            }
            ImGui::EndCombo();
        }
    }

    void DrawInspector() {
        ImGui::TextUnformatted("Properties");
        ImGui::Separator();
        const int index = FindGroup(selectedId);
        if (index < 0) {
            ImGui::TextDisabled("Select a group");
            return;
        }
        auto& group = definition.groups[static_cast<std::size_t>(index)];
        ImGui::PushID(group.id.c_str());
        if (group.kind == Grove::ProceduralGroupKind::Tree) DrawTreeInspector(definition, 0);
        else DrawGroupInspector(group);
        ImGui::PopID();
    }

    void DrawPreview(RenderingServer* renderer) {
        ImGui::TextUnformatted("3D Preview");
        ImGui::TextDisabled("Drag: orbit  Shift/Right/Middle-drag: pan  Wheel: zoom  Double-click/F: frame");
        const ImVec2 available = ImGui::GetContentRegionAvail();
        const float side = std::max(64.0f, std::min(available.x, available.y));
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##GrovePreviewCanvas", ImVec2(side, side),
            ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        const ImGuiIO& io = ImGui::GetIO();

        if (hovered && io.MouseWheel != 0.0f) {
            distance = std::clamp(distance * std::exp(-io.MouseWheel * 0.12f), 0.25f, 500.0f);
        }
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) frameRequested = true;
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
            ImGui::IsKeyPressed(ImGuiKey_F, false)) frameRequested = true;
        if (frameRequested) {
            FrameSelected();
            frameRequested = false;
        }

        VkDescriptorSet image = VK_NULL_HANDLE;
        if (renderer && previewValid && !previewData.lods.empty()) {
            previewLod = std::clamp(previewLod, 0, static_cast<int>(previewData.lods.size()) - 1);
            const auto& lod = previewData.lods[static_cast<std::size_t>(previewLod)];
            image = renderer->requestGroveTreePreview(PreviewRequestHash(), &lod, &definition.materials,
                                                       yaw, pitch, distance, target, wireframe);
        }
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(origin, ImVec2(origin.x + side, origin.y + side), IM_COL32(22, 27, 34, 255));
        if (image != VK_NULL_HANDLE) {
            draw->AddImage((ImTextureID)image, origin, ImVec2(origin.x + side, origin.y + side));
        } else {
            const char* message = previewError.empty() ? "Add geometry to preview" : previewError.c_str();
            draw->AddText(ImVec2(origin.x + 12.0f, origin.y + 12.0f), IM_COL32(220, 190, 150, 255), message);
        }
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        ImGui::TextDisabled("Shaded / wireframe preview uses project material textures and alpha masks.");
    }

    void DrawBottom() {
        if (previewValid && !previewData.lods.empty()) {
            const auto& lod = previewData.lods[static_cast<std::size_t>(std::clamp(previewLod, 0, static_cast<int>(previewData.lods.size()) - 1))];
            ImGui::Text("Variant %d LOD %d: %zu triangles | %zu vertices | %u instances | %u active groups | depth %u | max wind %.2f",
                        previewVariant, previewLod, lod.stats.triangles, lod.stats.vertices, lod.stats.instances,
                        lod.stats.groups, lod.stats.maxDepth, lod.maxWindWeight);
            ImGui::TextDisabled("Bounds min (%.2f, %.2f, %.2f) max (%.2f, %.2f, %.2f) | regen %.2f ms (%llu)",
                                lod.bounds.min.x, lod.bounds.min.y, lod.bounds.min.z,
                                lod.bounds.max.x, lod.bounds.max.y, lod.bounds.max.z,
                                lastPreviewGenerationMs, static_cast<unsigned long long>(previewGenerationCount));
            if (lod.stats.triangles > static_cast<std::size_t>(definition.budget.maxTriangles) * 8 / 10) {
                ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.25f, 1.0f), "Warning: triangle count is above 80%% of the configured budget");
            }
            if (lod.stats.vertices > static_cast<std::size_t>(definition.budget.maxVertices) * 8 / 10) {
                ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.25f, 1.0f), "Warning: vertex count is above 80%% of the configured budget");
            }
        } else if (!previewError.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "Preview error: %s", previewError.c_str());
        }
        ImGui::Separator();
        if (ImGui::CollapsingHeader("Compile Runtime Species", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::InputText("Runtime .tree", runtimePathBuffer, sizeof(runtimePathBuffer));
            ImGui::InputText("Baked GLB directory", bakedDirBuffer, sizeof(bakedDirBuffer));
            ImGui::Checkbox("Bake Impostor Atlas", &compileImpostor);
            if (compileImpostor) ImGui::InputText("Impostor .json", impostorPathBuffer, sizeof(impostorPathBuffer));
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
            if (compileStatus[0] != '\0') {
                ImGui::SameLine();
                ImGui::TextColored(compileStatusError ? ImVec4(1.0f, 0.5f, 0.4f, 1.0f) : ImVec4(0.55f, 0.9f, 0.7f, 1.0f),
                                   "%s", compileStatus);
            }
        }
    }

    void Draw(RenderingServer& renderer, bool* open) {
        ImGui::SetNextWindowSize(ImVec2(1260.0f, 820.0f), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin("Grove Tree Editor", open)) {
            ImGui::End();
            return;
        }

        // Coalesce slider drags into one undo entry, and commit a finished drag before toolbar actions.
        if (interactionStart && !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const std::string current = definition.ToJson();
            const std::string start = interactionStart->ToJson();
            if (current != start) {
                undoStack.push_back(*interactionStart);
                if (undoStack.size() > 128) undoStack.erase(undoStack.begin());
                redoStack.clear();
            }
            interactionStart.reset();
        }

        // Toolbar actions run before the per-frame mutation baseline.
        if (ImGui::Button("New Tree")) NewTree();
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.0f);
        if (ImGui::BeginCombo("##Preset", std::string(Grove::ProceduralPresetName(static_cast<Grove::ProceduralPreset>(presetSelection))).c_str())) {
            for (int i = 0; i < 6; ++i) {
                const auto name = std::string(Grove::ProceduralPresetName(static_cast<Grove::ProceduralPreset>(i)));
                if (ImGui::Selectable(name.c_str(), i == presetSelection)) presetSelection = i;
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("New from Preset")) {
            LoadPreset(static_cast<Grove::ProceduralPreset>(presetSelection));
        }
        ImGui::SameLine();
        if (ImGui::Button("Undo") || (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                                      ImGui::IsKeyPressed(ImGuiKey_Z, false) && ImGui::GetIO().KeyCtrl)) Undo();
        ImGui::SameLine();
        if (ImGui::Button("Redo") || (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                                      ImGui::IsKeyPressed(ImGuiKey_Y, false) && ImGui::GetIO().KeyCtrl)) Redo();
        ImGui::SameLine();
        if (ImGui::Button("Randomize Seed")) RandomizeTreeSeed();
        ImGui::SameLine();
        ImGui::Checkbox("Wireframe", &wireframe);
        ImGui::SameLine();
        if (ImGui::Button("Frame Selected")) frameRequested = true;

        ImGui::Separator();
        ImGui::SetNextItemWidth(300.0f);
        ImGui::InputText("Definition Path", pathBuffer, sizeof(pathBuffer));
        ImGui::SameLine();
        if (ImGui::Button("Load")) LoadDefinition(pathBuffer);
        ImGui::SameLine();
        if (ImGui::Button("Save")) SaveDefinition(path);
        ImGui::SameLine();
        if (ImGui::Button("Save As")) SaveDefinition(pathBuffer);
        ImGui::Separator();

        if (ImGui::DragInt("Preview Variant", &previewVariant, 1.0f, 0, std::max(0, static_cast<int>(definition.variants) - 1))) {
            previewDirty = true;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        if (ImGui::DragInt("Preview LOD", &previewLod, 1.0f, 0, std::max(0, static_cast<int>(definition.lod.count) - 1))) {
            previewDirty = true;
        }

        EnsurePreview();

        const std::string beforeJson = definition.ToJson();
        const Grove::ProceduralTreeDefinition beforeDefinition = definition;

        const ImVec2 available = ImGui::GetContentRegionAvail();
        const float footerHeight = std::clamp(available.y * 0.28f, 124.0f, 190.0f);
        const float mainHeight = std::max(180.0f, available.y - footerHeight - ImGui::GetStyle().ItemSpacing.y);
        const float leftWidth = std::clamp(available.x * 0.22f, 190.0f, 290.0f);
        const float rightWidth = std::clamp(available.x * 0.30f, 250.0f, 380.0f);
        const float centerWidth = std::max(150.0f, available.x - leftWidth - rightWidth - ImGui::GetStyle().ItemSpacing.x * 2.0f);

        ImGui::BeginChild("##GroveHierarchy", ImVec2(leftWidth, mainHeight), true);
        DrawHierarchy();
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("##GrovePreviewPanel", ImVec2(centerWidth, mainHeight), true);
        DrawPreview(&renderer);
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("##GroveInspector", ImVec2(rightWidth, mainHeight), true);
        DrawInspector();
        ImGui::EndChild();
        ImGui::BeginChild("##GroveBottom", ImVec2(0.0f, footerHeight), true);
        DrawBottom();
        ImGui::EndChild();

        if (!status.empty()) {
            ImGui::TextColored(statusError ? ImVec4(1.0f, 0.45f, 0.35f, 1.0f) : ImVec4(0.55f, 0.9f, 0.7f, 1.0f),
                               "%s", status.c_str());
        }

        const std::string afterJson = definition.ToJson();
        if (afterJson != beforeJson) {
            if (!interactionStart) interactionStart = beforeDefinition;
            previewDirty = true;
            SelectFallback();
        }
        ImGui::End();
    }
};

GroveTreeEditor::GroveTreeEditor() : impl(std::make_unique<Impl>()) {}
GroveTreeEditor::~GroveTreeEditor() = default;
void GroveTreeEditor::Reset() { impl->Reset(); }
void GroveTreeEditor::Draw(RenderingServer& renderer, const std::string& projectRoot, bool* open) {
    (void)projectRoot;
    impl->Draw(renderer, open);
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

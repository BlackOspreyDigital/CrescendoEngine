#pragma once

#include <crescendo/GroveProcedural.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Crescendo {
class RenderingServer;

// Persistent, editor-only workspace and preview presentation state. None of
// these values participate in procedural generation or runtime compilation.
struct GroveWorkspaceLayout {
    bool showPresetBrowser = true;
    bool showPreview = true;
    bool showGraph = true;
    bool showInspector = true;
    bool showMaterials = true;
    bool showStats = true;
    bool showAtlasEditor = false;
    bool hierarchyMode = false;
    bool previewMaximized = false;
    float leftWidth = 232.0f;
    float inspectorWidth = 340.0f;
    float graphFraction = 0.44f;
    float materialsFraction = 0.32f;
};

struct GrovePreviewSettings {
    bool wireframe = false;
    bool shadedWireframe = false;
    bool showGrid = true;
    bool windPreview = false;
    bool highlightSelection = true;
    bool foliageOnly = false;
    bool branchesOnly = false;
    bool cardWireframe = false;
    bool showDebugMarkers = false;
    bool isolateSelected = false;
    bool showCanopyEnvelope = false;
    bool showBranchSkeleton = false;
    bool showWhorlLevels = false;
    bool showAttachments = false;
    bool showGroundPlane = false;
    bool respectBackfaceCulling = false;
    glm::vec3 background{0.10f, 0.12f, 0.15f};
    glm::vec3 lightDirection{0.45f, -0.35f, 0.82f};
};

// Spectra-native procedural tree authoring workspace state and UI. The class keeps
// source definitions, undo/redo and preview generation separate from the compiled
// runtime .tree/GLB species assets. Graph layout/display metadata lives in an
// editor sidecar beside each .gtree and never alters generation order or geometry.
class GroveTreeEditor final {
public:
    GroveTreeEditor();
    ~GroveTreeEditor();
    GroveTreeEditor(const GroveTreeEditor&) = delete;
    GroveTreeEditor& operator=(const GroveTreeEditor&) = delete;

    void Reset();
    void Draw(RenderingServer& renderer, const std::string& projectRoot, bool* open);

    void NewTree();
    void LoadPreset(Grove::ProceduralPreset preset,
                    std::string_view textureDirectory = "assets/grove/procedural/textures");
    void SetDefinition(Grove::ProceduralTreeDefinition definition, std::string path = {});
    bool LoadDefinition(std::string_view path, std::string* error = nullptr);
    bool SaveDefinition(std::string_view path, std::string* error = nullptr);
    bool Undo();
    bool Redo();
    void RandomizeTreeSeed();

    bool AddGroup(Grove::ProceduralGroupKind kind, std::string_view parentId = {});
    bool RemoveSelectedGroup();
    bool DuplicateSelectedGroup();
    bool MoveSelectedGroup(int delta);
    void SetSelectedGroup(std::string_view id);
    std::string SelectedGroupId() const;

    // Phase 11A/11B authoring API (headless-testable, independent of ImGui/Vulkan).
    bool RemoveGroup(std::string_view id);
    bool DuplicateGroup(std::string_view id);
    bool SetGroupEnabled(std::string_view id, bool enabled);
    bool SetGroupDisplayName(std::string_view id, std::string_view name);
    bool SetGroupGrowthCurve(std::string_view id, const Grove::DistributionCurve& curve);
    bool SetGroupFoliageAtlas(std::string_view id, std::string_view atlasPath);
    std::string GroupDisplayName(std::string_view id) const;
    bool CanReparentGroup(std::string_view id, std::string_view newParentId, std::string* error = nullptr) const;
    bool ReparentGroup(std::string_view id, std::string_view newParentId, std::string* error = nullptr);
    bool SetNodePosition(std::string_view id, float x, float y);
    bool NodePosition(std::string_view id, float& x, float& y) const;
    void AutoLayoutGraph();
    void FrameAllGraph();
    void FrameSelectedGraph();
    void SelectGroup(std::string_view id, bool additive = false);
    std::vector<std::string> SelectedGroupIds() const;
    std::vector<std::string> GraphNodeIds() const;
    std::size_t GraphLinkCount() const;
    std::string EditorMetadataPath() const;

    const GroveWorkspaceLayout& WorkspaceLayout() const;
    void SetWorkspaceLayout(const GroveWorkspaceLayout& layout);
    void ResetWorkspaceLayout();
    const GrovePreviewSettings& PreviewSettings() const;
    void SetPreviewSettings(const GrovePreviewSettings& settings);
    std::string PreviewHighlightGroup() const;
    bool SaveWorkspaceSettings(std::string_view path, std::string* error = nullptr);
    bool LoadWorkspaceSettings(std::string_view path, std::string* error = nullptr);

    const Grove::ProceduralTreeDefinition& Definition() const;
    bool EnsurePreview();
    bool PreviewValid() const;
    std::string PreviewError() const;
    uint64_t PreviewGenerationCount() const;
    double LastPreviewGenerationMs() const;
    bool PreviewDirty() const;
    bool CanUndo() const;
    bool CanRedo() const;
    std::string CurrentPath() const;
    const std::string& LastStatus() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace Crescendo

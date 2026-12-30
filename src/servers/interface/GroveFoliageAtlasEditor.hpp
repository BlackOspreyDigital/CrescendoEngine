#pragma once

#include <crescendo/GroveFoliageAtlas.hpp>

#include <imgui.h>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Crescendo {

class RenderingServer;

// Editor-only authoring state and UI for reusable .groveatlas.json assets.
// Operations are available headlessly for automated coverage; Draw() renders
// the dockable Grove Foliage Atlas window with texture/region/pivot editing.
class GroveFoliageAtlasEditor final {
public:
    GroveFoliageAtlasEditor();
    ~GroveFoliageAtlasEditor();

    void Reset();

    bool Load(std::string_view atlasPath, std::string* error = nullptr);
    bool NewFromTexture(std::string_view texturePath, std::string* error = nullptr);
    bool SetTexturePath(std::string_view texturePath, std::string* error = nullptr);
    bool Save(std::string* error = nullptr);
    bool SaveAs(std::string_view atlasPath, std::string* error = nullptr);

    bool HasAtlas() const { return atlas_.has_value(); }
    bool Dirty() const { return dirty_; }
    const Grove::FoliageAtlas* Atlas() const { return atlas_ ? &*atlas_ : nullptr; }
    const std::string& AtlasPath() const { return path_; }
    uint32_t TextureWidth() const { return textureWidth_; }
    uint32_t TextureHeight() const { return textureHeight_; }
    const std::string& TextureError() const { return textureError_; }
    const std::string& Message() const { return message_; }
    int SelectedRegionIndex() const { return selected_; }
    const Grove::FoliageAtlasRegion* SelectedRegion() const;
    bool SelectRegion(int index);
    bool SelectRegionById(std::string_view id);

    bool SetAtlasProperties(std::string id, std::string name, float alphaCutoff, bool doubleSided,
                            uint32_t paddingPixels, double uvInset, std::string* error = nullptr);

    bool CreateRegion(double u0, double v0, double u1, double v1, std::string* error = nullptr);
    bool CreateRegionFromPixels(double x0, double y0, double x1, double y1, std::string* error = nullptr);
    bool SetRegionBounds(int index, double u0, double v0, double u1, double v1, std::string* error = nullptr);
    bool MoveRegion(int index, double du, double dv, std::string* error = nullptr);
    bool ResizeRegion(int index, int corner, double u, double v, std::string* error = nullptr);
    bool SetRegionPivot(int index, double pivotU, double pivotV, std::string* error = nullptr);
    bool SetRegionProperties(int index, double width, double height, double weight, bool enabled,
                             bool allowRotation, bool allowMirror, std::string* error = nullptr);
    bool RenameRegion(int index, std::string id, std::string* error = nullptr);
    bool DuplicateRegion(int index, std::string* error = nullptr);
    bool DeleteRegion(int index, std::string* error = nullptr);
    bool SliceGrid(int columns, int rows, uint32_t paddingPixels, bool replaceExisting,
                   std::string* error = nullptr);

    bool Undo();
    bool Redo();
    bool CanUndo() const { return !undo_.empty(); }
    bool CanRedo() const { return !redo_.empty(); }

    // Returns lines prefixed with "ERROR:", "WARNING:" or "INFO:".
    std::vector<std::string> Diagnostics() const;

    // Dockable/collapsible editor window. onAssign receives the saved atlas
    // path when the user assigns this atlas to the selected foliage group.
    void Draw(RenderingServer& renderer, const std::string& selectedFoliageGroupId, bool* open,
              const std::function<void(const std::string&)>& onAssign,
              const std::function<void()>& onSaved);

    void BeginInteraction();
    void EndInteraction();

private:
    struct Snapshot {
        Grove::FoliageAtlas atlas;
        int selected = -1;
    };

    Snapshot Capture() const;
    bool FinishMutation(const Grove::FoliageAtlas& before, int beforeSelected);
    void PushUndoSnapshot(const Snapshot& before);
    void TrimUndo();
    void RefreshTextureInfo();
    void EnsureIdleInputSync();
    std::string MakeUniqueRegionId(const std::string& base) const;
    double MinRegionU() const;
    double MinRegionV() const;

    void DrawCanvas(RenderingServer& renderer, const ImVec2& size, const std::string& selectedGroupId,
                    const std::function<void(const std::string&)>& onAssign,
                    const std::function<void()>& onSaved);
    void DrawRegionDetails();
    void DrawRegionPreview(RenderingServer& renderer, const ImVec2& size);
    void DrawDiagnostics();
    void DrawTextureBrowser();

    std::optional<Grove::FoliageAtlas> atlas_;
    std::string path_;
    uint32_t textureWidth_ = 0;
    uint32_t textureHeight_ = 0;
    std::string textureError_;
    int selected_ = -1;
    bool dirty_ = false;
    std::vector<Snapshot> undo_;
    std::vector<Snapshot> redo_;
    std::optional<Snapshot> interactionBefore_;
    bool interactionActive_ = false;
    std::string message_;

    // UI-only buffers and interaction state.
    std::string atlasPathInput_;
    std::string atlasIdBuffer_;
    std::string atlasNameBuffer_;
    std::string texturePathInput_;
    std::string regionIdBuffer_;
    int regionIdBufferIndex_ = -1;
    std::vector<std::string> textureChoices_;
    float zoom_ = 1.0f;
    ImVec2 pan_{0.0f, 0.0f};
    bool panning_ = false;
    int dragMode_ = 0; // 0 none, 1 create, 2 move, 3 resize, 4 pivot
    int dragRegion_ = -1;
    int dragHandle_ = -1;
    ImVec2 dragStartMouse_{0.0f, 0.0f};
    glm::dvec2 dragStartUv_{0.0, 0.0};
    ImVec2 dragStartRegionPx_{0.0f, 0.0f};
};

} // namespace Crescendo

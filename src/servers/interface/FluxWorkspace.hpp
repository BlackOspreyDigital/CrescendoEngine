#pragma once

#include <crescendo/FluxAsset.hpp>

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Crescendo {
class Scene;


// Editor-only authoring state for .vfx assets. UI is dockable in Spectra; all
// mutations go through Flux::Asset and remain independent of renderer/Vulkan state.
class FluxWorkspace {
public:
    FluxWorkspace();
    ~FluxWorkspace();
    FluxWorkspace(const FluxWorkspace&) = delete;
    FluxWorkspace& operator=(const FluxWorkspace&) = delete;

    void SetProjectRoot(const std::string& root);
    void Reset();
    void RefreshAssets();
    // Preview uses its own Flux runtime and borrows the renderer for material bindings.
    void SetRenderer(IRenderer* renderer);
    void PreparePreview(IRenderer& renderer, float frameDelta, bool editorState, bool workspaceVisible);
    void GatherPreviewBillboards(BillboardSink& sink) const;
    void SetScene(Scene* scene, int selectedEntityIndex = -1);
    bool AttachPreviewToEntity(int entityIndex, std::string* error = nullptr);
    void DetachPreview();
    bool PreviewAttached() const;
    // True when the workspace preview is actually submitting billboards for
    // its attached entity and therefore owns that entity's Editor rendering.
    bool PreviewAttachedVisible() const;
    int AttachedEntityIndex() const;
    std::string AttachedEntityName() const;
    bool PlayPreview();
    bool PausePreview();
    bool RestartPreview();
    bool SetPreviewEnabled(bool enabled);
    bool SetPreviewTransform(const Flux::InstanceTransform& transform);
    std::optional<Flux::EffectStatus> PreviewStatus() const;
    const std::string& PreviewError() const;

    bool OpenAsset(std::string_view path, std::string* error = nullptr);
    void RequestOpenAsset(std::string path);
    bool CreateNewEffect(std::string* error = nullptr);
    void RequestCreateNewEffect();
    bool SaveAsset(std::string* error = nullptr);
    bool ReloadAsset(std::string* error = nullptr);
    void RequestReloadAsset();
    // Returns and clears an asset path whose saved content changed and should
    // refresh scene playback instances.
    std::string TakePendingSceneReload();

    bool AddEmitter(std::string* error = nullptr);
    bool RemoveEmitter(std::size_t index, std::string* error = nullptr);
    bool AddMaterial(std::string* error = nullptr);
    bool RemoveMaterial(std::size_t index, std::string* error = nullptr);
    bool AddModule(std::size_t emitterIndex, Flux::ModuleType type, std::string* error = nullptr);
    bool RemoveModule(std::size_t emitterIndex, std::size_t moduleIndex, std::string* error = nullptr);
    bool AddExposedParameter(std::string* error = nullptr);
    bool RemoveExposedParameter(std::size_t index, std::string* error = nullptr);

    bool Undo();
    bool Redo();
    bool CanUndo() const;
    bool CanRedo() const;
    bool IsDirty() const;
    bool HasAsset() const;

    const Flux::Asset* CurrentAsset() const;
    const std::string& CurrentPath() const;
    const std::string& Status() const;
    const std::string& Diagnostics() const;
    const std::vector<std::string>& Assets() const;
    const std::shared_ptr<const Flux::CompiledEffect>& Compiled() const;

    // Draw the dockable workspace. The caller owns the open/visibility flag.
    void Draw(bool* open);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace Crescendo

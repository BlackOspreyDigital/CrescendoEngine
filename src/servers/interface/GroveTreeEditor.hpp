#pragma once

#include <crescendo/GroveProcedural.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace Crescendo {
class RenderingServer;

// Spectra-native procedural tree authoring workspace state and UI. The class keeps
// source definitions, undo/redo and preview generation separate from the compiled
// runtime .tree/GLB species assets.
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

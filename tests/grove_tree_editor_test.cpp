#include "servers/interface/GroveTreeEditor.hpp"
#include <crescendo/VirtualFileSystem.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
using namespace Crescendo;
using namespace Crescendo::Grove;

namespace {

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

const ProceduralGroup* Find(const ProceduralTreeDefinition& definition, std::string_view id) {
    for (const auto& group : definition.groups) if (group.id == id) return &group;
    return nullptr;
}

} // namespace

int main() {
    try {
        const auto root = fs::temp_directory_path() / ("crescendo-grove-tree-editor-" + std::to_string(
            static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count())));
        fs::create_directories(root / "assets");
        auto& vfs = VirtualFileSystem::Get();
        vfs.SetProjectRoot(root.string());

        GroveTreeEditor editor;
        editor.NewTree();
        Require(editor.Definition().groups.size() == 1 && editor.Definition().groups[0].kind == ProceduralGroupKind::Tree,
                "New Tree did not create a tree root only");
        Require(!editor.EnsurePreview() && !editor.PreviewError().empty(),
                "root-only tree unexpectedly generated a preview");

        Require(editor.AddGroup(ProceduralGroupKind::Branch, "tree") == false,
                "branch directly under tree root was accepted");
        Require(editor.AddGroup(ProceduralGroupKind::Trunk, "tree"), "could not add trunk under tree root");
        Require(editor.SelectedGroupId() == "trunk", "new trunk was not selected");
        Require(editor.AddGroup(ProceduralGroupKind::Branch), "could not add branch under selected trunk");
        const std::string branchId = editor.SelectedGroupId();
        Require(branchId == "branch", "expected default branch id");
        Require(editor.AddGroup(ProceduralGroupKind::Foliage), "could not add foliage under selected branch");
        const std::string foliageId = editor.SelectedGroupId();
        Require(foliageId == "foliage", "expected default foliage id");
        Require(editor.AddGroup(ProceduralGroupKind::Root, editor.Definition().groups[0].id),
                "could not add root group under tree");
        Require(editor.Definition().groups.size() == 5, "unexpected group count after hierarchy authoring");
        Require(Find(editor.Definition(), branchId)->parent == "trunk" &&
                Find(editor.Definition(), foliageId)->parent == branchId,
                "parent-child relationships were not stored");

        Require(editor.EnsurePreview() && editor.PreviewValid() && editor.PreviewError().empty(),
                "valid authored tree did not generate preview");
        const uint64_t generations = editor.PreviewGenerationCount();
        Require(editor.EnsurePreview() && editor.PreviewGenerationCount() == generations,
                "unchanged preview regenerated on repeated requests");

        // Undo/redo on hierarchy edits.
        Require(editor.AddGroup(ProceduralGroupKind::Twig, branchId), "could not add twig");
        const std::string twigId = editor.SelectedGroupId();
        Require(editor.Definition().groups.size() == 6, "twig group was not added");
        Require(editor.Undo(), "undo failed");
        Require(Find(editor.Definition(), twigId) == nullptr && editor.Definition().groups.size() == 5,
                "undo did not remove the added group");
        Require(editor.Redo(), "redo failed");
        Require(Find(editor.Definition(), twigId) != nullptr, "redo did not restore the added group");
        Require(editor.CanUndo() && !editor.CanRedo(), "undo/redo stack state is wrong after redo");

        // Duplicate, reorder, remove subtree.
        editor.SetSelectedGroup(branchId);
        Require(editor.DuplicateSelectedGroup(), "duplicate group failed");
        const std::string copiedBranch = editor.SelectedGroupId();
        Require(copiedBranch != branchId && Find(editor.Definition(), copiedBranch) != nullptr,
                "duplicated group was not selected");
        Require(Find(editor.Definition(), copiedBranch + "_copy") == nullptr, "duplicate id unexpectedly collided");
        Require(Find(editor.Definition(), "foliage_copy") != nullptr &&
                Find(editor.Definition(), "foliage_copy")->parent == copiedBranch,
                "duplicate did not copy descendant hierarchy");
        Require(editor.MoveSelectedGroup(-1), "move group up failed");
        Require(editor.MoveSelectedGroup(1), "move group down failed");
        const auto beforeSeed = editor.Definition().seed;
        editor.RandomizeTreeSeed();
        Require(editor.Definition().seed != beforeSeed, "seed randomization did not change the seed");
        Require(editor.Undo() && editor.Definition().seed == beforeSeed, "undo did not restore the previous seed");
        editor.SetSelectedGroup(branchId);
        Require(editor.RemoveSelectedGroup(), "remove subtree failed");
        Require(Find(editor.Definition(), branchId) == nullptr && Find(editor.Definition(), foliageId) == nullptr,
                "removing a branch did not remove its descendants");
        Require(editor.Undo(), "undo remove failed");
        Require(Find(editor.Definition(), branchId) != nullptr && Find(editor.Definition(), foliageId) != nullptr,
                "undo did not restore the removed subtree");

        // Save/reload reproduces the definition and preview deterministically.
        const std::string treePath = "assets/grove/trees/editor_test.gtree";
        Require(editor.SaveDefinition(treePath), editor.LastStatus());
        Require(fs::is_regular_file(root / treePath), "editor Save did not write the source definition");
        GroveTreeEditor reloaded;
        Require(reloaded.LoadDefinition(treePath), reloaded.LastStatus());
        Require(reloaded.Definition().ToJson() == editor.Definition().ToJson(),
                "reloaded definition differs from the saved definition");
        Require(reloaded.EnsurePreview() && reloaded.PreviewValid(), reloaded.PreviewError());
        Require(reloaded.Definition().groups.size() == editor.Definition().groups.size(),
                "reloaded hierarchy size changed");

        // Changing parameters through SetDefinition invalidates preview once and is bounded per edit.
        auto parameterChanged = editor.Definition();
        auto& branch = const_cast<ProceduralGroup&>(*Find(parameterChanged, branchId));
        branch.length = {2.2, 3.4};
        branch.curvature = 0.37;
        branch.count = {5.0, 6.0};
        auto& foliage = const_cast<ProceduralGroup&>(*Find(parameterChanged, foliageId));
        foliage.cardWidth = 1.65;
        foliage.foliageDensity = 1.4;
        editor.SetDefinition(parameterChanged, treePath);
        Require(editor.PreviewDirty(), "changing parameters did not dirty the preview");
        const uint64_t changedGenerations = editor.PreviewGenerationCount();
        Require(editor.EnsurePreview() && editor.PreviewValid(), editor.PreviewError());
        Require(editor.PreviewGenerationCount() == changedGenerations + 1,
                "parameter change did not regenerate exactly once");
        Require(editor.SaveDefinition(treePath), editor.LastStatus());
        GroveTreeEditor reloadedChanged;
        Require(reloadedChanged.LoadDefinition(treePath), reloadedChanged.LastStatus());
        Require(reloadedChanged.Definition().ToJson() == editor.Definition().ToJson(),
                "edited parameters did not survive Save/Load");

        // Starter preset loads through the same editor API.
        GroveTreeEditor presetEditor;
        presetEditor.LoadPreset(ProceduralPreset::Broadleaf, {});
        Require(presetEditor.EnsurePreview() && presetEditor.PreviewValid(), presetEditor.PreviewError());
        Require(presetEditor.Definition().id == "procedural_broadleaf" &&
                presetEditor.Definition().groups.size() >= 6,
                "preset did not populate editable hierarchy");

        vfs.SetProjectRoot({});
        std::error_code ignored;
        fs::remove_all(root, ignored);
        std::cout << "Grove tree editor hierarchy, undo/redo, preview cache and save/load passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Grove tree editor test failed: " << error.what() << '\n';
        return 1;
    }
}

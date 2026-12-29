#include "servers/interface/GroveTreeEditor.hpp"
#include <crescendo/VirtualFileSystem.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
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

bool SameLodGeometry(const ProceduralLodData& a, const ProceduralLodData& b) {
    if (a.stats.triangles != b.stats.triangles || a.stats.vertices != b.stats.vertices ||
        a.stats.indices != b.stats.indices || a.stats.instances != b.stats.instances ||
        a.stats.branchInstances != b.stats.branchInstances || a.stats.foliageCards != b.stats.foliageCards ||
        a.stats.groups != b.stats.groups || a.meshes.size() != b.meshes.size()) return false;
    if (a.groupBounds.size() != b.groupBounds.size() || a.groupStats.size() != b.groupStats.size()) return false;
    for (std::size_t i = 0; i < a.meshes.size(); ++i) {
        const auto& ma = a.meshes[i];
        const auto& mb = b.meshes[i];
        if (ma.material != mb.material || ma.vertices.size() != mb.vertices.size() ||
            ma.indices != mb.indices || ma.groupRanges.size() != mb.groupRanges.size()) return false;
        for (std::size_t v = 0; v < ma.vertices.size(); ++v) {
            if (ma.vertices[v].position != mb.vertices[v].position ||
                ma.vertices[v].normal != mb.vertices[v].normal ||
                ma.vertices[v].uv0 != mb.vertices[v].uv0 ||
                ma.vertices[v].windWeight != mb.vertices[v].windWeight) return false;
        }
        for (std::size_t r = 0; r < ma.groupRanges.size(); ++r) {
            const auto& ra = ma.groupRanges[r];
            const auto& rb = mb.groupRanges[r];
            if (ra.group != rb.group || ra.firstIndex != rb.firstIndex || ra.indexCount != rb.indexCount ||
                ra.baseVertex != rb.baseVertex || ra.vertexCount != rb.vertexCount) return false;
        }
    }
    return true;
}

std::string ReadTextFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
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

        // Phase 11A: graph nodes, hierarchy synchronization, node operations and validation.
        GroveTreeEditor studio;
        studio.NewTree();
        Require(studio.AddGroup(ProceduralGroupKind::Trunk, "tree"), studio.LastStatus());
        const std::string studioTrunk = studio.SelectedGroupId();
        Require(studio.AddGroup(ProceduralGroupKind::Root, "tree"), studio.LastStatus());
        const std::string studioRoot = studio.SelectedGroupId();
        Require(studio.AddGroup(ProceduralGroupKind::Branch, studioTrunk), studio.LastStatus());
        const std::string studioBranch = studio.SelectedGroupId();
        Require(studio.AddGroup(ProceduralGroupKind::Twig, studioBranch), studio.LastStatus());
        const std::string studioTwig = studio.SelectedGroupId();
        Require(studio.AddGroup(ProceduralGroupKind::Foliage, studioBranch), studio.LastStatus());
        const std::string studioFoliage = studio.SelectedGroupId();
        Require(studio.AddGroup(ProceduralGroupKind::Mesh, studioTrunk), studio.LastStatus());
        const std::string studioMesh = studio.SelectedGroupId();
        Require(studio.Definition().groups.size() == 7, "studio did not create all node kinds");
        const auto nodeIds = studio.GraphNodeIds();
        Require(nodeIds.size() == studio.Definition().groups.size(),
                "graph node count does not match ProceduralGroup count");
        for (const auto& group : studio.Definition().groups) {
            Require(std::find(nodeIds.begin(), nodeIds.end(), group.id) != nodeIds.end(),
                    "generation group is missing a graph node");
            float nodeX = 0.0f, nodeY = 0.0f;
            Require(studio.NodePosition(group.id, nodeX, nodeY), "graph node has no layout position");
        }
        Require(studio.GraphLinkCount() == studio.Definition().groups.size() - 1,
                "graph links do not mirror the group parent hierarchy");
        studio.SetSelectedGroup(studioBranch);
        Require(studio.SelectedGroupId() == studioBranch && studio.SelectedGroupIds().size() == 1 &&
                studio.SelectedGroupIds().front() == studioBranch, "hierarchy selection did not sync to graph");
        studio.SelectGroup(studioFoliage, true);
        Require(studio.SelectedGroupIds().size() == 2 &&
                std::find(studio.SelectedGroupIds().begin(), studio.SelectedGroupIds().end(), studioFoliage) !=
                studio.SelectedGroupIds().end(), "multi-selection did not sync");
        studio.SetSelectedGroup(studioBranch);
        Require(studio.SelectedGroupIds().size() == 1 && studio.SelectedGroupIds().front() == studioBranch,
                "single selection did not replace multi-selection");

        // Duplication and subtree handling.
        Require(studio.DuplicateGroup(studioBranch), studio.LastStatus());
        const std::string studioCopiedBranch = studio.SelectedGroupId();
        Require(studioCopiedBranch != studioBranch && Find(studio.Definition(), studioCopiedBranch) != nullptr,
                "duplicate group was not created/selected");
        Require(studio.Definition().groups.size() == 10, "duplicating a branch did not copy its subtree");
        int copiedChildren = 0;
        for (const auto& group : studio.Definition().groups) {
            if (group.parent == studioCopiedBranch) ++copiedChildren;
        }
        Require(copiedChildren == 2, "duplicated subtree did not retain twig and foliage children");
        Require(studio.Undo() && studio.Definition().groups.size() == 7, "undo duplicate failed");
        Require(studio.Redo() && studio.Definition().groups.size() == 10, "redo duplicate failed");
        Require(studio.Undo(), "undo duplicate before removal failed");
        Require(studio.RemoveGroup(studioBranch), studio.LastStatus());
        Require(Find(studio.Definition(), studioBranch) == nullptr &&
                Find(studio.Definition(), studioTwig) == nullptr &&
                Find(studio.Definition(), studioFoliage) == nullptr &&
                Find(studio.Definition(), studioTrunk) != nullptr,
                "removing a group did not remove exactly its subtree");
        Require(studio.Undo(), "undo subtree removal failed");
        Require(Find(studio.Definition(), studioBranch) != nullptr &&
                Find(studio.Definition(), studioTwig) != nullptr &&
                Find(studio.Definition(), studioFoliage) != nullptr,
                "undo did not restore removed subtree");
        const std::string beforeRootRemoval = studio.Definition().ToJson();
        Require(!studio.RemoveGroup("tree"), "tree root removal was accepted");
        Require(!studio.SetGroupEnabled("tree", false), "tree root disable was accepted");
        Require(studio.Definition().ToJson() == beforeRootRemoval,
                "rejected root mutation corrupted the definition");

        // Enable/disable and display name metadata.
        Require(studio.SetGroupEnabled(studioBranch, false), "disable group failed");
        Require(!Find(studio.Definition(), studioBranch)->enabled, "disabled state was not stored");
        Require(studio.PreviewDirty(), "disabling a group did not dirty the preview");
        Require(studio.Undo() && Find(studio.Definition(), studioBranch)->enabled,
                "undo did not restore enabled state");
        Require(studio.SetGroupDisplayName(studioTrunk, "Leader"), "display name rename failed");
        Require(studio.GroupDisplayName(studioTrunk) == "Leader", "display name was not stored");
        Require(studio.Undo() && studio.GroupDisplayName(studioTrunk) == studioTrunk,
                "undo did not restore display name");

        // Invalid reparenting and cycle prevention.
        const std::string beforeInvalid = studio.Definition().ToJson();
        std::string reparentError;
        Require(!studio.CanReparentGroup(studioBranch, "tree", &reparentError) && !reparentError.empty(),
                "branch-under-tree connection was not rejected");
        Require(!studio.CanReparentGroup(studioBranch, studioTwig, &reparentError),
                "cycle connection was not rejected");
        Require(!studio.CanReparentGroup(studioFoliage, "tree", &reparentError),
                "foliage-under-tree connection was not rejected");
        Require(!studio.CanReparentGroup(studioBranch, studioFoliage, &reparentError),
                "leaf-parent connection was not rejected");
        Require(!studio.CanReparentGroup(studioBranch, studioBranch, &reparentError),
                "self-parent connection was not rejected");
        Require(!studio.CanReparentGroup("tree", studioTrunk, &reparentError),
                "tree root reparent was not rejected");
        Require(!studio.CanReparentGroup(studioBranch, "missing_group", &reparentError),
                "unknown parent connection was not rejected");
        Require(!studio.ReparentGroup(studioBranch, "tree", &reparentError),
                "invalid reparent mutated the definition");
        Require(!studio.ReparentGroup(studioBranch, studioTwig, &reparentError),
                "cycle reparent mutated the definition");
        Require(studio.Definition().ToJson() == beforeInvalid,
                "rejected reparenting corrupted the definition");
        // Valid reparenting moves the single parent reference and supports undo/redo.
        Require(studio.ReparentGroup(studioBranch, studioRoot, &reparentError),
                "valid branch reparent under root failed: " + reparentError);
        Require(Find(studio.Definition(), studioBranch)->parent == studioRoot,
                "valid reparent did not update parent");
        Require(studio.Undo() && Find(studio.Definition(), studioBranch)->parent == studioTrunk,
                "undo did not restore reparenting");
        Require(studio.Redo() && Find(studio.Definition(), studioBranch)->parent == studioRoot,
                "redo did not reapply reparenting");
        Require(studio.Undo() && Find(studio.Definition(), studioBranch)->parent == studioTrunk,
                "cleanup undo failed");

        // Preview provenance, group selection and branch/foliage stats.
        Require(studio.RemoveGroup(studioMesh), "could not remove placeholder mesh group before preview");
        studio.SetSelectedGroup(studioBranch);
        Require(studio.PreviewHighlightGroup() == studioBranch,
                "selected branch did not map to preview highlight group");
        studio.SetSelectedGroup("tree");
        Require(studio.PreviewHighlightGroup().empty(), "tree root unexpectedly produced a geometry highlight");
        GrovePreviewSettings previewSettings = studio.PreviewSettings();
        studio.SetSelectedGroup(studioBranch);
        previewSettings.highlightSelection = false;
        studio.SetPreviewSettings(previewSettings);
        Require(studio.PreviewHighlightGroup().empty(), "highlight toggle did not disable preview highlight");
        previewSettings.highlightSelection = true;
        studio.SetPreviewSettings(previewSettings);
        Require(studio.EnsurePreview() && studio.PreviewValid(), studio.PreviewError());
        const auto studioGenerated = GenerateProceduralVariant(studio.Definition(), 0);
        Require(studioGenerated && !studioGenerated.variant->lods.empty(), "studio variant generation failed");
        const auto& studioLod = studioGenerated.variant->lods.front();
        Require(studioLod.stats.branchInstances >= 1 && studioLod.stats.foliageCards >= 1,
                "generated stats did not report branch/foliage counts");
        Require(studioLod.groupStats.count(studioBranch) == 1 &&
                studioLod.groupStats.count(studioFoliage) == 1,
                "generated stats have no per-group contribution");
        bool foundBranchRange = false;
        for (const auto& mesh : studioLod.meshes) {
            std::size_t totalIndices = 0;
            for (const auto& range : mesh.groupRanges) {
                totalIndices += range.indexCount;
                if (range.group == studioBranch) foundBranchRange = true;
                Require(Find(studio.Definition(), range.group) != nullptr,
                        "provenance range references unknown group");
            }
            Require(totalIndices == mesh.indices.size(),
                    "group provenance ranges do not cover all generated indices");
        }
        Require(foundBranchRange, "branch geometry has no provenance range");

        // Layout edits do not affect generation, seeds, or preview regeneration.
        GroveTreeEditor layoutEditor;
        layoutEditor.LoadPreset(ProceduralPreset::Pine, {});
        Require(layoutEditor.EnsurePreview() && layoutEditor.PreviewValid(), layoutEditor.PreviewError());
        const uint64_t layoutGenerationCount = layoutEditor.PreviewGenerationCount();
        const std::string layoutDefinitionBefore = layoutEditor.Definition().ToJson();
        const auto layoutBeforeVariant = GenerateProceduralVariant(layoutEditor.Definition(), 0);
        Require(layoutBeforeVariant && !layoutBeforeVariant.variant->lods.empty(), "layout baseline generation failed");
        const auto layoutBeforeLod = layoutBeforeVariant.variant->lods.front();
        Require(layoutEditor.SetNodePosition("trunk", 123.5f, 45.25f), "node move failed");
        layoutEditor.AutoLayoutGraph();
        Require(layoutEditor.SetNodePosition("trunk", 123.5f, 45.25f), "second node move failed");
        layoutEditor.SetGroupDisplayName("trunk", "Leader");
        Require(!layoutEditor.PreviewDirty(), "layout/name edits dirtied the preview");
        Require(layoutEditor.EnsurePreview() && layoutEditor.PreviewGenerationCount() == layoutGenerationCount,
                "layout edits regenerated preview geometry");
        Require(layoutEditor.Definition().ToJson() == layoutDefinitionBefore,
                "layout edits modified durable generation data");
        const auto layoutAfterVariant = GenerateProceduralVariant(layoutEditor.Definition(), 0);
        Require(layoutAfterVariant && !layoutAfterVariant.variant->lods.empty() &&
                SameLodGeometry(layoutBeforeLod, layoutAfterVariant.variant->lods.front()),
                "layout edits changed generated geometry, order or seeds");
        std::string branchHighlight;
        for (const auto& group : layoutEditor.Definition().groups) {
            if (group.kind == ProceduralGroupKind::Branch) { branchHighlight = group.id; break; }
        }
        Require(!branchHighlight.empty(), "pine preset has no branch group to select");
        layoutEditor.SetSelectedGroup(branchHighlight);
        Require(layoutEditor.PreviewHighlightGroup() == branchHighlight,
                "graph selection did not select preview group provenance");

        // Sidecar persistence: .gtree remains byte-identical while layout/names persist.
        const std::string layoutPath = "assets/grove/trees/studio_layout.gtree";
        Require(layoutEditor.SaveDefinition(layoutPath), layoutEditor.LastStatus());
        const std::string treeBytesBefore = ReadTextFile(root / layoutPath);
        const std::string sidecarPath = layoutEditor.EditorMetadataPath();
        Require(!sidecarPath.empty() && fs::is_regular_file(root / sidecarPath),
                "editor metadata sidecar was not written");
        float savedX = 0.0f, savedY = 0.0f;
        Require(layoutEditor.NodePosition("trunk", savedX, savedY), "position lookup failed");
        Require(layoutEditor.SetNodePosition("trunk", 222.0f, 77.0f), "sidecar node move failed");
        Require(layoutEditor.SetNodePosition("tree", 11.0f, 22.0f), "sidecar root node move failed");
        Require(layoutEditor.SaveDefinition(layoutPath), layoutEditor.LastStatus());
        Require(ReadTextFile(root / layoutPath) == treeBytesBefore,
                "graph layout persistence altered the .gtree source bytes");
        GroveTreeEditor layoutReloaded;
        Require(layoutReloaded.LoadDefinition(layoutPath), layoutReloaded.LastStatus());
        float reloadedX = 0.0f, reloadedY = 0.0f;
        Require(layoutReloaded.NodePosition("trunk", reloadedX, reloadedY) &&
                std::fabs(reloadedX - 222.0f) < 0.01f && std::fabs(reloadedY - 77.0f) < 0.01f,
                "graph layout did not round-trip through the sidecar");
        Require(layoutReloaded.NodePosition("tree", reloadedX, reloadedY) &&
                std::fabs(reloadedX - 11.0f) < 0.01f && std::fabs(reloadedY - 22.0f) < 0.01f,
                "tree root node layout did not round-trip through the sidecar");
        Require(layoutReloaded.GroupDisplayName("trunk") == "Leader",
                "display name did not round-trip through the sidecar");

        // Workspace layout persistence/reset.
        GroveWorkspaceLayout workspace = layoutReloaded.WorkspaceLayout();
        workspace.leftWidth = 321.0f;
        workspace.inspectorWidth = 411.0f;
        workspace.graphFraction = 0.55f;
        workspace.materialsFraction = 0.25f;
        workspace.hierarchyMode = true;
        layoutReloaded.SetWorkspaceLayout(workspace);
        const std::string workspacePath = "assets/grove/trees/studio_workspace.json";
        Require(layoutReloaded.SaveWorkspaceSettings(workspacePath), "workspace layout save failed");
        GroveTreeEditor workspaceReloaded;
        Require(workspaceReloaded.LoadWorkspaceSettings(workspacePath), "workspace layout load failed");
        Require(std::fabs(workspaceReloaded.WorkspaceLayout().leftWidth - 321.0f) < 0.01f &&
                std::fabs(workspaceReloaded.WorkspaceLayout().inspectorWidth - 411.0f) < 0.01f &&
                std::fabs(workspaceReloaded.WorkspaceLayout().graphFraction - 0.55f) < 0.001f &&
                workspaceReloaded.WorkspaceLayout().hierarchyMode,
                "workspace layout did not round-trip");
        workspaceReloaded.ResetWorkspaceLayout();
        Require(workspaceReloaded.WorkspaceLayout().showGraph &&
                std::fabs(workspaceReloaded.WorkspaceLayout().leftWidth - 232.0f) < 0.01f &&
                !workspaceReloaded.WorkspaceLayout().hierarchyMode,
                "reset workspace layout did not restore defaults");

        // Phase 10 .gtree compatibility: raw definition without sidecar loads and auto-lays out.
        const auto legacyDefinition = MakeProceduralPreset(ProceduralPreset::Broadleaf, {});
        const std::string legacyPath = "assets/grove/trees/phase10_legacy.gtree";
        Require(legacyDefinition.Save(legacyPath), "raw Phase 10 definition save failed");
        Require(!fs::exists(root / (legacyPath + ".editor.json")),
                "raw definition unexpectedly created a sidecar");
        GroveTreeEditor legacyEditor;
        Require(legacyEditor.LoadDefinition(legacyPath), legacyEditor.LastStatus());
        Require(legacyEditor.Definition().ToJson() == legacyDefinition.ToJson(),
                "Phase 10 definition did not load unchanged");
        Require(legacyEditor.GraphNodeIds().size() == legacyDefinition.groups.size(),
                "Phase 10 definition did not generate graph nodes");
        for (const auto& group : legacyEditor.Definition().groups) {
            float x = 0.0f, y = 0.0f;
            Require(legacyEditor.NodePosition(group.id, x, y),
                    "auto layout did not place Phase 10 group node");
        }
        Require(legacyEditor.EnsurePreview() && legacyEditor.PreviewValid(), legacyEditor.PreviewError());

        // Repeated editor opening/closing and preview regeneration.
        for (int iteration = 0; iteration < 3; ++iteration) {
            GroveTreeEditor temporary;
            Require(temporary.LoadDefinition(layoutPath), temporary.LastStatus());
            Require(temporary.EnsurePreview() && temporary.PreviewValid(), temporary.PreviewError());
        }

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

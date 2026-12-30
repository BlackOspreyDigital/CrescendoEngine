#include "servers/interface/CurveEditor.hpp"
#include "servers/interface/GroveFoliageAtlasEditor.hpp"
#include "servers/interface/GroveTreeEditor.hpp"
#include <crescendo/VirtualFileSystem.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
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
        GrovePreviewSettings layoutPreview = layoutEditor.PreviewSettings();
        layoutPreview.foliageOnly = true;
        layoutPreview.branchesOnly = false;
        layoutPreview.cardWireframe = true;
        layoutPreview.showDebugMarkers = true;
        layoutPreview.isolateSelected = true;
        layoutPreview.showCanopyEnvelope = true;
        layoutPreview.showBranchSkeleton = true;
        layoutPreview.showWhorlLevels = true;
        layoutPreview.showAttachments = true;
        layoutPreview.showGroundPlane = true;
        layoutPreview.respectBackfaceCulling = true;
        layoutEditor.SetPreviewSettings(layoutPreview);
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
        const GrovePreviewSettings reloadedPreviewSettings = layoutReloaded.PreviewSettings();
        Require(reloadedPreviewSettings.foliageOnly && !reloadedPreviewSettings.branchesOnly &&
                reloadedPreviewSettings.cardWireframe && reloadedPreviewSettings.showDebugMarkers &&
                reloadedPreviewSettings.isolateSelected &&
                reloadedPreviewSettings.showCanopyEnvelope && reloadedPreviewSettings.showBranchSkeleton &&
                reloadedPreviewSettings.showWhorlLevels && reloadedPreviewSettings.showAttachments &&
                reloadedPreviewSettings.showGroundPlane && reloadedPreviewSettings.respectBackfaceCulling,
                "preview isolation/debug settings did not round-trip through the sidecar");

        // Reusable curve editor helpers and Grove editor API integration.
        {
            std::vector<glm::dvec2> points;
            std::string curveError;
            ApplyCurvePreset(points, CurvePreset::Linear);
            Require(ValidateCurve(points, &curveError) && points.size() == 2 &&
                    std::fabs(EvaluateCurve(points, 0.5) - 0.5) < 1e-9,
                    "linear curve preset failed validation/evaluation");
            ApplyCurvePreset(points, CurvePreset::Constant, 0.35);
            Require(ValidateCurve(points) && std::fabs(EvaluateCurve(points, 0.75) - 0.35) < 1e-9,
                    "constant curve preset failed");
            for (const auto preset : {CurvePreset::EaseIn, CurvePreset::EaseOut, CurvePreset::Bell}) {
                ApplyCurvePreset(points, preset);
                Require(ValidateCurve(points) && points.size() >= 5, "curve preset did not validate");
            }
            ApplyCurvePreset(points, CurvePreset::Linear);
            Require(AddCurvePoint(points, 0.5, 0.8) && points.size() == 3 && points[1].y == 0.8,
                    "curve point insertion failed");
            Require(!AddCurvePoint(points, 0.50001, 0.2) && !AddCurvePoint(points, 0.0, 0.5),
                    "curve accepted a duplicate/out-of-range point");
            Require(!RemoveCurvePoint(points, 0) && !RemoveCurvePoint(points, 2) && RemoveCurvePoint(points, 1) &&
                    points.size() == 2, "curve endpoint removal or interior removal is wrong");
            Require(!MoveCurvePoint(points, 0, 0.4, 0.0) && points[0].x == 0.0 &&
                    MoveCurvePoint(points, 0, 0.4, 2.0) && points[0].y == 1.0,
                    "curve point move did not lock endpoint X or clamp Y");
            points = {{0.0, 0.0}, {0.5, 0.2}, {0.5, 0.4}, {1.0, 1.0}};
            Require(!ValidateCurve(points, &curveError), "non-increasing curve passed validation");
            points.clear();
            for (int i = 0; i <= 40; ++i) points.push_back({static_cast<double>(i) / 40.0, 0.5});
            Require(!ValidateCurve(points, &curveError), "oversized curve passed validation");
        }
        {
            GroveTreeEditor apiEditor;
            apiEditor.LoadPreset(ProceduralPreset::Pine, "assets/grove/procedural/textures");
            Require(apiEditor.EnsurePreview() && apiEditor.PreviewValid(), apiEditor.PreviewError());
            const std::string atlasPath = "assets/grove/procedural/textures/pine.groveatlas.json";
            const auto* needles = Find(apiEditor.Definition(), "needles");
            Require(needles && needles->kind == ProceduralGroupKind::Foliage && !needles->foliageAtlas.empty(),
                    "Pine preset did not load with a foliage atlas reference");
            DistributionCurve invalidCurve;
            invalidCurve.points = {{0.5, 0.0}, {1.0, 1.0}};
            Require(!apiEditor.SetGroupGrowthCurve("needles", invalidCurve),
                    "invalid growth curve was accepted by the editor");
            DistributionCurve bellCurve;
            ApplyCurvePreset(bellCurve.points, CurvePreset::Bell);
            const std::string beforeCurve = apiEditor.Definition().ToJson();
            Require(apiEditor.SetGroupGrowthCurve("needles", bellCurve) &&
                    Find(apiEditor.Definition(), "needles")->growthCurve.points == bellCurve.points,
                    "valid growth curve was not applied");
            Require(apiEditor.PreviewDirty(), "growth curve edit did not dirty the preview");
            Require(apiEditor.Undo() && apiEditor.Definition().ToJson() == beforeCurve,
                    "growth curve undo did not restore the definition");
            Require(apiEditor.Redo() && Find(apiEditor.Definition(), "needles")->growthCurve.points == bellCurve.points,
                    "growth curve redo did not restore the curve");
            Require(!apiEditor.SetGroupFoliageAtlas("trunk", atlasPath),
                    "non-foliage group accepted an atlas reference");
            Require(!apiEditor.SetGroupFoliageAtlas("needles", "assets/missing.groveatlas.json"),
                    "missing atlas was accepted by the editor");
            Require(apiEditor.SetGroupFoliageAtlas("needles", "") &&
                    Find(apiEditor.Definition(), "needles")->foliageAtlas.empty(),
                    "clearing foliage atlas failed");
            Require(apiEditor.EnsurePreview() && apiEditor.PreviewValid(), apiEditor.PreviewError());
            Require(apiEditor.Undo() && Find(apiEditor.Definition(), "needles")->foliageAtlas == atlasPath,
                    "undo did not restore foliage atlas assignment");
            Require(apiEditor.Redo() && Find(apiEditor.Definition(), "needles")->foliageAtlas.empty(),
                    "redo did not clear foliage atlas assignment again");
            Require(apiEditor.Undo() && apiEditor.EnsurePreview() && apiEditor.PreviewValid(),
                    "atlas-assigned preview failed to regenerate");
        }
        // Grove foliage atlas authoring operations, validation, undo/redo and save/load.
        {
            Require(WritePresetPlaceholderTextures(ProceduralPreset::Pine, "assets/grove/procedural/textures"),
                    "could not write Pine atlas/placeholder assets for editor test");
            const std::string sourceTexture = "assets/grove/procedural/textures/pine_foliage.png";
            const std::string sourceTextureBytes = ReadTextFile(root / sourceTexture);
            GroveFoliageAtlasEditor atlasEditor;
            std::string atlasError;
            Require(!atlasEditor.NewFromTexture("assets/missing.png", &atlasError) &&
                    !atlasEditor.NewFromTexture("assets/not_an_image.txt", &atlasError),
                    "invalid texture paths were accepted by the atlas editor");
            Require(atlasEditor.NewFromTexture(sourceTexture, &atlasError),
                    "atlas editor could not create an atlas from the Pine texture: " + atlasError);
            Require(atlasEditor.HasAtlas() && atlasEditor.Dirty() && atlasEditor.Atlas()->regions.size() == 1 &&
                    atlasEditor.TextureWidth() == 256 && atlasEditor.TextureHeight() == 256 &&
                    atlasEditor.TextureError().empty(),
                    "new atlas state is incorrect");
            Require(atlasEditor.SetTexturePath("assets/grove/procedural/textures/pine_bark.png", &atlasError) &&
                    atlasEditor.TextureWidth() == 64 && atlasEditor.TextureHeight() == 64,
                    "atlas texture swap did not refresh dimensions");
            Require(atlasEditor.SetTexturePath(sourceTexture, &atlasError), "atlas texture restore failed");
            Require(!atlasEditor.SetAtlasProperties("bad id", "Name", 0.4f, true, 4, 0.01, &atlasError) &&
                    !atlasEditor.SetAtlasProperties("ok_id", "Name", 0.0f, true, 4, 0.01, &atlasError) &&
                    !atlasEditor.SetAtlasProperties("ok_id", "Name", 0.4f, true, 65, 0.01, &atlasError),
                    "invalid atlas metadata was accepted");
            Require(atlasEditor.SetAtlasProperties("studio_pine", "Studio Pine Atlas", 0.42f, true, 4, 0.01, &atlasError) &&
                    atlasEditor.Atlas()->id == "studio_pine" &&
                    std::fabs(atlasEditor.Atlas()->alphaCutoff - 0.42f) < 1e-6f,
                    "valid atlas metadata update failed");
            Require(atlasEditor.CreateRegionFromPixels(0, 0, 128, 128, &atlasError) &&
                    atlasEditor.Atlas()->regions.size() == 2 && atlasEditor.SelectedRegionIndex() == 1,
                    "pixel region creation failed");
            const int newRegion = atlasEditor.SelectedRegionIndex();
            Require(atlasEditor.MoveRegion(newRegion, -100.0, -100.0, &atlasError),
                    "region move clamp failed");
            Require(atlasEditor.SelectedRegion()->u0 == 0.0 && atlasEditor.SelectedRegion()->v0 == 0.0,
                    "region move did not clamp to the top-left texture edge");
            Require(atlasEditor.MoveRegion(newRegion, 100.0, 100.0, &atlasError) &&
                    atlasEditor.SelectedRegion()->u1 <= 1.0 && atlasEditor.SelectedRegion()->v1 <= 1.0,
                    "region move did not clamp to the bottom-right texture edge");
            Require(!atlasEditor.SetRegionBounds(newRegion, 0.5, 0.5, 0.5, 0.5, &atlasError) &&
                    !atlasEditor.SetRegionBounds(newRegion, 0.1, 0.1, 0.1 + 0.001, 0.5, &atlasError),
                    "zero/sub-minimum region bounds were accepted");
            Require(atlasEditor.SetRegionBounds(newRegion, -1.0, -1.0, 0.4, 0.4, &atlasError) &&
                    atlasEditor.SelectedRegion()->u0 == 0.0 && atlasEditor.SelectedRegion()->v0 == 0.0 &&
                    std::fabs(atlasEditor.SelectedRegion()->u1 - 0.4) < 1e-9,
                    "out-of-bounds region bounds were not clamped");
            Require(atlasEditor.ResizeRegion(newRegion, 2, 5.0, 5.0, &atlasError) &&
                    atlasEditor.SelectedRegion()->u1 == 1.0 && atlasEditor.SelectedRegion()->v1 == 1.0,
                    "resize did not clamp to texture bounds");
            Require(atlasEditor.SetRegionPivot(newRegion, -1.0, 2.0, &atlasError) &&
                    atlasEditor.SelectedRegion()->pivotU == 0.0 && atlasEditor.SelectedRegion()->pivotV == 1.0,
                    "pivot coordinates were not clamped to the region");
            Require(!atlasEditor.RenameRegion(newRegion, "default", &atlasError) &&
                    !atlasEditor.RenameRegion(newRegion, "bad name", &atlasError) &&
                    atlasEditor.RenameRegion(newRegion, "upper_left", &atlasError) &&
                    atlasEditor.SelectedRegion()->id == "upper_left",
                    "region rename validation failed");
            Require(!atlasEditor.SetRegionProperties(newRegion, 0.0, 1.0, 1.0, true, true, true, &atlasError) &&
                    atlasEditor.SetRegionProperties(newRegion, 0.75, 0.5, 2.5, true, true, true, &atlasError) &&
                    atlasEditor.SelectedRegion()->weight == 2.5,
                    "region property validation failed");
            const std::size_t beforeDuplicate = atlasEditor.Atlas()->regions.size();
            Require(atlasEditor.DuplicateRegion(newRegion, &atlasError) &&
                    atlasEditor.Atlas()->regions.size() == beforeDuplicate + 1 &&
                    atlasEditor.SelectedRegion()->id != atlasEditor.Atlas()->regions[static_cast<std::size_t>(newRegion)].id,
                    "region duplication failed");
            Require(atlasEditor.DeleteRegion(atlasEditor.SelectedRegionIndex(), &atlasError) &&
                    atlasEditor.Atlas()->regions.size() == beforeDuplicate,
                    "region deletion failed");
            Require(atlasEditor.SliceGrid(2, 2, 4, true, &atlasError) &&
                    atlasEditor.Atlas()->regions.size() == 4,
                    "2x2 grid slicing failed: " + atlasError);
            const auto& grid = atlasEditor.Atlas()->regions;
            const double expectedGapU = 4.0 / 256.0;
            Require(grid[1].u0 - grid[0].u1 >= expectedGapU - 1e-9 &&
                    grid[2].v0 - grid[0].v1 >= expectedGapU - 1e-9 &&
                    grid[0].id != grid[1].id && grid[1].id != grid[2].id && grid[3].pivotV == 1.0,
                    "grid slicing layout/padding/ids are incorrect");
            Require(!atlasEditor.SliceGrid(9, 2, 0, false, &atlasError) &&
                    !atlasEditor.SliceGrid(0, 2, 0, false, &atlasError),
                    "invalid grid slicing dimensions were accepted");
            const std::size_t beforeGridUndo = atlasEditor.Atlas()->regions.size();
            Require(atlasEditor.Undo() && atlasEditor.Atlas()->regions.size() == beforeDuplicate &&
                    atlasEditor.Redo() && atlasEditor.Atlas()->regions.size() == beforeGridUndo,
                    "atlas undo/redo around grid slicing failed");
            const int selected = atlasEditor.SelectedRegionIndex();
            const auto beforeInteraction = *atlasEditor.SelectedRegion();
            atlasEditor.BeginInteraction();
            Require(atlasEditor.MoveRegion(selected, 0.02, 0.03, &atlasError) &&
                    atlasEditor.MoveRegion(selected, 0.02, 0.0, &atlasError),
                    "interactive region move failed");
            atlasEditor.EndInteraction();
            Require(atlasEditor.Undo() && std::fabs(atlasEditor.SelectedRegion()->u0 - beforeInteraction.u0) < 1e-9 &&
                    std::fabs(atlasEditor.SelectedRegion()->v0 - beforeInteraction.v0) < 1e-9,
                    "interaction coalescing did not create a single undo step");
            Require(atlasEditor.Redo(), "interaction redo failed");
            Require(atlasEditor.CreateRegion(0.0, 0.0, 0.3, 0.3, &atlasError),
                    "overlapping region creation failed");
            const auto diagnostics = atlasEditor.Diagnostics();
            bool overlapWarning = false;
            for (const auto& line : diagnostics) overlapWarning |= line.find("overlap") != std::string::npos;
            Require(overlapWarning, "overlapping regions did not produce a validation warning");
            Require(!atlasEditor.SaveAs("assets/atlas/studio.txt", &atlasError),
                    "atlas SaveAs accepted a non-.groveatlas.json path");
            const std::string savedAtlasPath = "assets/atlas/studio.groveatlas.json";
            Require(atlasEditor.SaveAs(savedAtlasPath, &atlasError) && !atlasEditor.Dirty() &&
                    atlasEditor.AtlasPath() == savedAtlasPath && fs::is_regular_file(root / savedAtlasPath),
                    "atlas SaveAs failed: " + atlasError);
            const auto reloadedAtlas = LoadFoliageAtlas(savedAtlasPath);
            Require(bool(reloadedAtlas) && reloadedAtlas.atlas->ToJson() == atlasEditor.Atlas()->ToJson(),
                    "saved atlas did not round-trip through LoadFoliageAtlas");
            Require(ReadTextFile(root / sourceTexture) == sourceTextureBytes,
                    "atlas editing modified the original texture file");
            GroveFoliageAtlasEditor reloadedEditor;
            Require(reloadedEditor.Load(savedAtlasPath, &atlasError) && !reloadedEditor.Dirty() &&
                    reloadedEditor.Atlas()->regions.size() == atlasEditor.Atlas()->regions.size() &&
                    reloadedEditor.Diagnostics().front().find("ERROR") == std::string::npos,
                    "reloaded atlas editor state is invalid");
            Require(!reloadedEditor.Load("assets/atlas/missing.groveatlas.json", &atlasError),
                    "missing atlas file was accepted by the editor");
            GroveFoliageAtlasEditor singleRegion;
            Require(singleRegion.NewFromTexture(sourceTexture, &atlasError) &&
                    !singleRegion.DeleteRegion(0, &atlasError),
                    "atlas editor allowed deleting the final region");
        }

        // Workspace layout persistence/reset.
        GroveWorkspaceLayout workspace = layoutReloaded.WorkspaceLayout();
        workspace.leftWidth = 321.0f;
        workspace.inspectorWidth = 411.0f;
        workspace.graphFraction = 0.55f;
        workspace.materialsFraction = 0.25f;
        workspace.showAtlasEditor = true;
        workspace.hierarchyMode = true;
        layoutReloaded.SetWorkspaceLayout(workspace);
        const std::string workspacePath = "assets/grove/trees/studio_workspace.json";
        Require(layoutReloaded.SaveWorkspaceSettings(workspacePath), "workspace layout save failed");
        GroveTreeEditor workspaceReloaded;
        Require(workspaceReloaded.LoadWorkspaceSettings(workspacePath), "workspace layout load failed");
        Require(std::fabs(workspaceReloaded.WorkspaceLayout().leftWidth - 321.0f) < 0.01f &&
                std::fabs(workspaceReloaded.WorkspaceLayout().inspectorWidth - 411.0f) < 0.01f &&
                std::fabs(workspaceReloaded.WorkspaceLayout().graphFraction - 0.55f) < 0.001f &&
                workspaceReloaded.WorkspaceLayout().showAtlasEditor &&
                workspaceReloaded.WorkspaceLayout().hierarchyMode,
                "workspace layout did not round-trip");
        workspaceReloaded.ResetWorkspaceLayout();
        Require(workspaceReloaded.WorkspaceLayout().showGraph &&
                !workspaceReloaded.WorkspaceLayout().showAtlasEditor &&
                std::fabs(workspaceReloaded.WorkspaceLayout().leftWidth - 232.0f) < 0.01f &&
                !workspaceReloaded.WorkspaceLayout().hierarchyMode,
                "reset workspace layout did not restore defaults");

        // Phase 11D ground vegetation and multi-stem authoring through the editor API.
        {
            GroveTreeEditor groundEditor;
            groundEditor.NewTree();
            Require(groundEditor.AddGroup(ProceduralGroupKind::GroundClump, "tree"),
                    "could not add a ground clump group under the tree root");
            const std::string clumpId = groundEditor.SelectedGroupId();
            Require(Find(groundEditor.Definition(), clumpId) != nullptr &&
                    Find(groundEditor.Definition(), clumpId)->kind == ProceduralGroupKind::GroundClump,
                    "ground clump group kind was not stored");
            Require(groundEditor.AddGroup(ProceduralGroupKind::MultiStem, "tree"),
                    "could not add a multi-stem group under the tree root");
            const std::string stemsId = groundEditor.SelectedGroupId();
            Require(Find(groundEditor.Definition(), stemsId) != nullptr &&
                    Find(groundEditor.Definition(), stemsId)->kind == ProceduralGroupKind::MultiStem,
                    "multi-stem group kind was not stored");
            Require(!groundEditor.AddGroup(ProceduralGroupKind::Branch, "tree"),
                    "branch directly under tree root was accepted in a ground editor");
            Require(groundEditor.EnsurePreview() && groundEditor.PreviewValid(), groundEditor.PreviewError());
            const auto generated = GenerateProceduralVariant(groundEditor.Definition(), 0);
            Require(generated && !generated.variant->lods.empty(),
                    "editor ground clump and multi-stem preview did not generate");
            Require(generated.variant->lods.front().groupStats.count(clumpId) == 1 &&
                    generated.variant->lods.front().groupStats.count(stemsId) == 1,
                    "ground clump and multi-stem stats are missing from generated preview");
            Require(groundEditor.Undo() && Find(groundEditor.Definition(), stemsId) == nullptr,
                    "undo did not remove the multi-stem group");
            Require(groundEditor.Redo() && Find(groundEditor.Definition(), stemsId) != nullptr,
                    "redo did not restore the multi-stem group");
        }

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

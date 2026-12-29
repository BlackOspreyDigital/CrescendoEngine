# Grove Phase 11 validation: visual node authoring and Grove Studio

Date: 2026-12-29. Repository: Crescendo. Validation used a disposable project under
`/tmp/grove-studio-work` (copied from the Grover render fixture); no Turismo production assets
were modified. Native UI captures were taken from Spectra on X11.

## Architecture

### Authoritative data model

`ProceduralTreeDefinition` / `ProceduralGroup` remain the only procedural generation model.
The visual node graph, hierarchy tree, inspector and preview selection are projections of the
same `groups` array. No parallel graph data model exists and no graph operation changes
deterministic streams, group order, seeds or generated geometry unless it edits generation
fields (`parent`, `enabled`, parameters, seed, etc.).

### Reusable graph canvas

`src/servers/interface/GraphCanvas.{hpp,cpp}` is an ImGui-only graph canvas independent of
Grove. It owns:

- generic node/link/model descriptors with icon kind, accent, enabled, root, warning/error and
  validation status;
- pan/zoom smoothing, cursor-centered zoom, grid background, cubic Bezier links and node/port
  hit testing that includes port grab radii;
- node dragging, Ctrl/Shift multi-selection, marquee selection, port-to-port reparent dragging
  with live valid/invalid coloring, context menu dispatch and inline display-name editing;
- keyboard shortcuts (`Delete`, `Ctrl+D`, `Ctrl+A`, `F`, `Home`) and hierarchical automatic
  layout in `Canvas` coordinates.

Grove supplies the callbacks and validation rules; another Spectra system (for example Flux)
can reuse the canvas without including Grove headers.

### Editor-only metadata and Phase 10 compatibility

Generation data stays in `.gtree`. Purely visual state lives in an editor sidecar beside the
definition and never modifies runtime generation data:

- `<definition>.gtree.editor.json` (`version: 1`) stores node canvas positions, display names,
  graph pan/zoom and preview presentation settings (shading, grid, wind, highlight, background,
  light direction).
- `grove-studio.json` at the project root stores workspace splitters, panel visibility,
  hierarchy/graph mode and preview default sizing.

Both loaders ignore unknown fields and tolerate corrupt or missing sidecars. Existing Phase 10
`.gtree` files load unchanged; missing sidecars trigger deterministic hierarchical auto-layout.
Moving nodes, panning/zooming, renaming nodes, changing display names or resizing workspace
panels does not dirty or regenerate geometry. Layout changes are themselves undoable, and
undo/redo restores both definition and editor metadata without regenerating the preview when
only visual state changed.

### Preview improvements

`GrovePreviewState` (`src/servers/rendering/GrovePreview.{hpp,cpp}`) supports dynamic panel sizes
clamped to `[64, 2048]` (preserving aspect when over limit). Editor resize requests are
quantized to 32 px and committed after a 120 ms stable period without mouse drag, so splitter
drags do not recreate render targets continuously and no per-edit device-idle wait is used.
Replaced per-frame targets are moved into a retired list and unregistered/destroyed only when
that frame index's fence has completed (`CollectRetiredTargets`), preserving frame-in-flight
safety and clean project-close/shutdown release.

Preview options are renderer-side only:

- shaded, wireframe, and shaded+wireframe passes;
- ground grid on the XY plane at 1 m spacing with major lines and a 1 m reference scale bar;
- adjustable background and directional light;
- preview wind sway driven by vertex wind weight and time;
- selected-group highlight using CPU-side generation provenance (`ProceduralGroupRange`) without
  changing compiled `.tree`, GLB or impostor formats;
- variant/LOD selection and frame-tree/frame-selected camera commands.

Preview CPU provenance lives in `ProceduralLodData` (`ProceduralMeshData::groupRanges`,
`ProceduralGroupStats`, `ProceduralStats::{branchInstances,foliageCards}`). Runtime compilation
continues to consume only material vertex/index data.

### Grove Studio workspace

`GroveTreeEditor` now renders **Grove Studio** with:

- top authoring toolbar (new tree, preset, save/load, undo/redo, seed, compile runtime, panel
  menu, maximize/restore preview, reset layout);
- left Species & Presets browser (starter presets, project `.gtree` scan, definition path and
  quick Add Child actions);
- center 3D preview with compact shading/grid/wind/highlight/frame/variant/LOD controls and a
  preview settings popup for background/light/camera reset;
- resizable center splitter between preview and the graph panel;
- graph panel with synchronized **Node Graph** / **Hierarchy** tabs, auto layout, frame all,
  frame selected and add-child menu;
- right column with resizable Properties Inspector and Materials panels;
- bottom live statistics/diagnostics bar with per-group contribution expansion and validation
  messages;
- persistent panel visibility/splitter layout and window clamping for compact desktop sizes.

### Property inspector and live statistics

Selected group properties are grouped into collapsible sections: General, Distribution,
Geometry, Growth, Variation, Materials, Wind, LOD and Optimization. Fields include units,
tooltips, reset-to-default buttons for scalar/range/LOD/budget controls, curve reset, material
controls, and budget warnings. Interactive edits use existing coalesced undo semantics.

Live statistics show total triangles with budget percentage, vertices, branch/stem instances,
foliage cards, materials, variant/LOD, tree dimensions, generation time and count, validation
warnings, and per-group geometry contribution. Per-group statistics include triangles,
vertices, instances and foliage cards.

## Controls

### Node graph

| Action | Control |
| --- | --- |
| Pan | Middle-drag, Space+left-drag, or Alt+left-drag |
| Zoom | Mouse wheel (cursor-centered, smoothed) |
| Select / multi-select | Left-click; Ctrl/Shift+click; left-drag marquee on empty canvas |
| Move nodes | Drag node body/header (moves current multi-selection) |
| Reparent | Drag from a node's input port to a parent's output port, or output to child input |
| Add child | Right-click node/empty canvas context menu, graph header Add Child, or species browser |
| Duplicate subtree | Context menu, Ctrl+D, or hierarchy Duplicate |
| Delete subtree | Context menu, Delete/Backspace, or hierarchy Remove (tree root is protected) |
| Enable/disable | Node status dot, context menu, or inspector Enabled checkbox |
| Rename display label | Double-click node title; edit in inspector General section |
| Auto layout / framing | Graph header buttons; `Home` frame all; `F` frame selected |
| Undo / redo | Ctrl+Z / Ctrl+Y or toolbar buttons |

Invalid connections (wrong parent kind, self-parent, cycles, unknown parent, depth overflow,
or duplicate parent) show red link feedback and a canvas error banner without changing the
definition. Cycles and root deletion are rejected in both UI and public editor APIs.

### Preview

Left-drag orbits, Shift/Right/Middle-drag pan, wheel zooms, double-click or `F` frames the
selected group, and the preview strip exposes Shading, Grid, Wind, Highlight, Tree/Sel framing,
Settings (background, light direction, camera reset), Variant and LOD. **Maximize Preview /
Restore Layout** toggles full-window preview; **Panels** toggles each workspace panel and the
hierarchy alternate view; **Reset Layout** restores default splitters/visibility.

## Real Spectra authoring workflow

Performed in Spectra on the disposable project:

1. Opened **Window -> Grove Studio**.
2. Created an empty tree with **New Tree**.
3. Added a Trunk through the node graph context menu (right-click -> Add Child to Selected ->
   Trunk).
4. Connected a primary Branch and secondary branch (`branch_2`) through Add Child actions.
5. Added Foliage under `branch_2`.
6. Edited trunk Base Radius and branch Count interactively; undo/redo restored/coalesced edits.
7. Reparented `branch_2` under `trunk` by dragging its input port to trunk's output port; the
   inspector Parent field and preview statistics updated.
8. Undid and redid the reparent operation.
9. Moved the tree node and resized the workspace splitter; ran Reset Layout and Auto Layout.
10. Saved `assets/grove/trees/untitled.gtree` plus its sidecar; inspected the editor sidecar;
    created a new tree and reloaded the saved definition (graph, properties, preview and
    statistics restored). The `.gtree` bytes were unchanged by node layout edits.
11. Opened **Compile Runtime...**, compiled 10 files: `assets/grove/compiled/new_tree.tree` and
    nine baked GLB variant/LOD files.
12. Verified the compiled runtime asset with:
    `CrescendoGrove -project <temp> assets/grove/compiled/new_tree.tree` -> exit 0 and matching
    variant/LOD mesh/bounds statistics (e.g. variant 0 LOD 0: 440 triangles, 2 meshes).
13. Loaded the Pine preset, selected its `branches` group, switched to Wireframe, hid the
    inspector to inspect material controls, resized to a compact 1280x780 window, and maximized
    the preview to verify panel/splitter/preview behavior.

## Screenshots

- `docs/images/grove/phase11/grove-studio-workspace.png` — complete Grove Studio workspace with
  authored tree, selected branch, preview, inspector, materials and live statistics.
- `docs/images/grove/phase11/grove-studio-pine-graph.png` — Pine preset node graph with seven
  group nodes.
- `docs/images/grove/phase11/grove-studio-selected-branch.png` — selected Pine `branches` node
  with highlighted preview geometry.
- `docs/images/grove/phase11/grove-studio-wireframe.png` — wireframe preview mode.
- `docs/images/grove/phase11/grove-studio-material-inspector.png` — material controls with the
  properties panel hidden.
- `docs/images/grove/phase11/grove-studio-compact.png` — compact 1280x780 workspace.
- `docs/images/grove/phase11/grove-studio-maximized-preview.png` — maximized large preview.

Inspection notes: the compact capture exposed an initial right-panel clipping issue when the
ImGui window exceeded the resized app surface; window size/position clamping to the active
display was added and the compact capture re-taken without clipping. Labels use ASCII glyphs so
the default ImGui font renders consistently.

## Automated coverage

Implemented in existing test binaries:

- `crescendo_grove_procedural_test`: Phase 10 `.gtree` parsing/serialization/validation,
  deterministic generation, presets, compile and runtime checks remain passing; CPU provenance
  and group statistics are additional fields only.
- `crescendo_grove_tree_editor_test`: Phase 10 editor regression plus Phase 11 coverage:
  - all seven node kinds map to graph nodes/links;
  - hierarchy/graph selection synchronization and multi-selection;
  - add/remove groups, root deletion rejection, duplicate subtree and undo/redo;
  - enable/disable and display-name metadata undo/redo;
  - valid reparenting, invalid parent-kind rejection, self/cycle rejection, depth/root rules,
    no definition corruption on rejected connections;
  - preview provenance/group selection and branch/foliage/per-group stats;
  - layout edits leave `.gtree` bytes, seeds, group order and generated geometry identical and
    do not increment preview generation count;
  - editor sidecar persistence (including root node position), workspace layout persistence and
    reset, Phase 10 raw `.gtree` loading without sidecar, and repeated editor load/destroy.
- `crescendo_grove_render_test`: existing instanced Grove coverage plus dynamic preview resize,
  bounded oversize clamping, shaded/wireframe/shaded+wire, grid, background/light, wind preview,
  group-highlight provenance, repeated size/content cycling and project-close/reopen lifecycle
  assertions.
- `crescendo_editor_ui_validation_test`, `crescendo_grove_preview_test` pass unchanged.

### Results

| Check | Result |
| --- | --- |
| Debug CTest Grove suite (8 tests: procedural, grove, vegetation, scatter, collision, preview, render, tree editor) | 8/8 passed, 6.36 s |
| Debug `crescendo_grove_tree_editor_test` extended Phase 11 assertions | Passed |
| Debug `crescendo_grove_render_test` with Vulkan validation and `VK_LAYER_VALIDATE_SYNC=1` | Passed, 0 `Validation Error` / `VUID` / `SYNC` hits |
| Debug `crescendo_editor_ui_validation_test` | Passed |
| Debug `crescendo_installed_sdk_test` | Passed, 37.87 s |
| Release `build/phase11-release` Grove regressions (`procedural`, `tree_editor`, `render`) | 3/3 passed, 4.26 s |
| Release `crescendo_installed_sdk_test` | Passed, 28.88 s |
| Real Spectra workflow + CrescendoGrove runtime load check | Passed; 10 compiled files loaded, stats matched preview |

## Remaining limitations

- Automatic graph layout is a left-to-right tree; very deep trees force lower zoom (pan/zoom and
  frame-selected remain available). Group collapse/expand and orthogonal edge routing are not
  implemented.
- Per-field reset buttons cover scalar, range, LOD and budget controls; complex curve/material
  fields use section-level or curve reset buttons rather than individual point resets.
- Preview wind is an approximate vertex-weight sway preview, not the runtime Grove wind solver.
- Preview has no exported screenshot/thumbnail command; captures used the host screenshot tool.
- The editor UI and `GraphCanvas` remain in the native SpectraHost (not Emscripten); runtime
  Emscripten Grove support and the renderer-independent procedural SDK are unchanged.
- Branch-level cylinder/segment manipulation and foliage atlas editing are intentionally not
  part of Phase 11A/11B.

## Recommended Phase 11C work

1. Foliage atlas and leaf-card authoring (texture regions, card shape/curvature, alpha review).
2. Individual branch/segment editing with preview handles and provenance-based picking.
3. Graph layout improvements: group collapse, per-kind compact nodes, orthogonal routing and
   optional branch direction; multi-node reparent drop zones.
4. Preview capture/export (turntable/impostor preview) and material texture drag-and-drop.
5. Continue extracting reusable GraphCanvas themes/behaviors for Flux and other Spectra editors.

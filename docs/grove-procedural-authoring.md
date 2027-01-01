# Grove procedural tree authoring (Phase 10)

Phase 10 adds a renderer-independent procedural source format (`.gtree`), a deterministic CPU
generator, a runtime compiler and a native **Spectra → Window → Grove Tree Editor** vertical slice.
`GroveProcedural.hpp` has no Vulkan, Spectra or project-specific dependencies. The existing
runtime `.tree` / baked GLB ecosystem is unchanged; procedural output compiles into it.

## Two formats

| Format | Purpose | Edited by | Loaded at runtime |
| --- | --- | --- | --- |
| `.gtree` | Editable procedural source (groups, curves, materials, LOD rules, budgets) | Spectra Grove Tree Editor, text editor, `CrescendoGrove --preset` | No |
| `.tree` + baked GLBs + `.impostor.json/.png` | Compiled runtime species asset | `CrescendoGrove --compile`, editor **Compile Runtime** button | Yes, through existing Grove species loader |

`ProceduralTreeDefinition` (`include/crescendo/GroveProcedural.hpp`) is the public C++ API.
`Validate()` is strict; optional unknown JSON fields are rejected to surface typos at authoring
time. Schema version is currently `1`, generator version is `1`, and `.gtree` files are limited
to 512 KiB. Limits include 128 groups, 16 materials, 32 curve points per curve, depth 12 and
8192 instances; budgets are configurable per definition and enforced during generation.

## Authoring in Spectra

1. Launch Spectra with a project and open **Window → Grove Tree Editor**.
2. Choose a starter preset (`pine`, `birch`, `maple`, `broadleaf`, `bush`, `grass`) and click
   **New from Preset**, or click **New Tree** and use **Add Child** to build a hierarchy:
   `tree` → `trunk` → `branch` → `foliage` (and optional `twig`, `root`, `mesh`).
3. Select a group in the hierarchy. The Properties panel edits:
   - group enable state, local seed and material;
   - stem length/height range, radii, taper, resolutions, curvature, noise, gravity;
   - branch count range, attach range, growth curve, branch angle/azimuth, scale variation;
   - foliage density and card width/height;
   - wind start/end weights;
   - loaded-mesh attachment assets, pivot and attachment offset/rotation for `mesh` groups;
   - tree-level name, id, seed, variants, wind stiffness, shadows, collision capsule;
   - LOD retention/resolution tables and geometry/instance/depth budgets.
4. The live 512×512 native Vulkan preview updates after each edit. Drag to orbit;
   Shift/Right/Middle-drag to pan; wheel to zoom; double-click or `F` to frame selection.
   **Wireframe** toggles line/fill preview; **Settings** provides Foliage Only, Branches Only,
   Isolate Selected, Card Wireframe Overlay and Pivot/Normal Markers; Preview Variant/LOD selects
   the displayed tier.
   The footer reports triangles, vertices, instances, groups, depth, wind weight, bounds,
   generation time and budget warnings.
5. **Randomize Seed** changes the tree seed without changing the source hierarchy.
   Undo/Redo covers hierarchy operations, seed changes, and coalesced interactive drags.
6. **Save** / **Save As** writes the `.gtree` source through the project VFS. **Load** reloads it.
   The same definition and seed reproduce the same generated geometry.
7. In **Compile Runtime Species**, set the project-relative runtime `.tree`, baked GLB directory
   and optional impostor atlas path, then click **Compile Runtime**.

The editor is state-tested headlessly (`crescendo_grove_tree_editor_test`) and preview GPU
resources are exercised under Vulkan validation (`crescendo_grove_render_test`).

## Group semantics and determinism

Group kinds are `tree`, `trunk`, `branch`, `twig`, `foliage`, `mesh`, `root`. A `tree` root is
required. Except for the tree root, each group names a parent; parent/child cycles, unknown
parents and unreachable groups are rejected. Disabled groups prune that subtree. Foliage is
generated as textured/alpha-masked cards attached along its parent stem. Root groups flare from
the tree base and are clamped at/above ground.

Each group derives an independent deterministic stream from the tree seed, its stable parent
stream and its own ID/local seed. Editing a branch or foliage seed therefore does not perturb
unrelated trunk geometry. `growthCurve` is a normalized piecewise-linear distribution curve
(`x=0` start, `x=1` end, increasing `x`, `y` in `[0, 1]`).

Materials have a base colour, optional project-relative PNG/JPEG base-colour texture,
roughness, metallic, double-sided and alpha-mask/cutoff flags. The compiled glTF materials
reference the shared project texture files by relative URI rather than embedding a duplicate
copy in every variant/LOD GLB, so the runtime texture cache shares one slot per material.
Existing artist textures are never overwritten by preset generation.

## CLI workflow

Build the Grove tool with the engine (`CrescendoGrove`), then run from a project root:

```sh
# Author a starter definition and generate missing placeholder textures.
CrescendoGrove -project . --preset broadleaf \
  --output assets/grove/procedural/species/broadleaf.gtree \
  --texture-dir assets/grove/procedural/textures

# Compile runtime .tree + baked GLB LODs + optional impostor sidecar.
CrescendoGrove -project . --compile assets/grove/procedural/species/broadleaf.gtree \
  --runtime assets/grove/procedural/species/broadleaf.tree \
  --baked-dir assets/grove/procedural/baked/broadleaf \
  --impostor assets/grove/procedural/species/broadleaf.impostor.json \
  --impostor-azimuths 8 --impostor-resolution 128 --impostor-padding 2
```

`--preset` refuses to overwrite an existing `.gtree`. Existing textures at the preset paths
are preserved, so artist replacements survive re-running preset generation. `--compile`
writes per-variant LOD GLBs and emits `variant_lods` in the runtime `.tree`; older `.tree`
files without `variant_lods` continue to load unchanged. Impostor metadata is emitted next to
the runtime `.tree` as `<species>.impostor.json` with a matching atlas so the existing Grove
vegetation sidecar convention discovers it automatically.

Use the installed `CrescendoGrove` help for the full flag list. The tool can also preview and
generate impostors for ordinary `.tree` species as before.

## Imported mesh attachments

A `mesh` group can reference one or more portable `.gltf`/`.glb` project paths. At generation
time the asset is loaded through the existing engine model loader and attached at the selected
stem pivot (`origin`, `base`, `center` or `tip`) with the configured Euler offset/rotation.
Keep imported meshes project-relative and within Grove's existing material restrictions
(Opaque/MASK) for native instancing.

## Limitations and compatibility notes

- The generator is CPU-only and deterministic; it is not invoked per frame. Gameplay uses
  compiled runtime assets.
- Native Spectra preview requires Vulkan; Emscripten builds retain runtime Grove support but do
  not build the native preview panel implementation.
- Placeholder bark/foliage textures are original procedural patterns intended for authoring and
  validation; they store neutral luminance detail so the material base color remains the glTF
  base-color factor. Replace them with project art at the same paths for production art direction.
- Turismo-specific showcase files live in the Turismo project (`SteelMile_Turismo_Procedural.json`
  and `assets/grove/procedural/`), including the `species_gallery.json` and `distant_forest.json`
  showcase scenes; none live in the reusable engine core.

## Phase 11: Grove Studio and visual node authoring

Phase 11 extends the editor into **Spectra -> Window -> Grove Studio**, a dedicated visual
authoring workspace built on the same `ProceduralTreeDefinition` / `ProceduralGroup` model.

- Every generation group is a node in a reusable graph canvas
  (`src/servers/interface/GraphCanvas.{hpp,cpp}`): draggable nodes, multi-selection, pan/zoom,
  grid, curved links, hierarchical auto layout, context menus, enable/disable, inline display
  names, port-to-port reparenting with validation feedback, keyboard shortcuts and undo/redo.
- The hierarchy view remains available as a synchronized **Hierarchy** tab.
- Graph positions, display names, graph view and preview presentation are persisted in
  `<definition>.gtree.editor.json`; workspace splitters/panel visibility live in
  `grove-studio.json` at the project root. Phase 10 `.gtree` files load unchanged.
- The preview supports dynamic panel sizing (bounded and debounced during splitter drags),
  orbit/pan/zoom, frame tree/selected, shaded/wireframe/shaded+wire modes, ground grid and 1 m
  reference scale, adjustable background/lighting, variant/LOD selection, wind preview and
  selected-group highlighting using CPU-only generation provenance.
- The right side exposes grouped collapsible property sections (General, Distribution, Geometry,
  Growth, Variation, Materials, Wind, LOD, Optimization) with units/tooltips/reset controls,
  material editing and live budget/statistics diagnostics.
- **Maximize Preview**, **Panels** visibility, **Reset Layout** and resizable splitters are
  provided for authoring at compact desktop resolutions.

See [Grove tree assets](grove-tree-assets.md) for the runtime `.tree` format,
[Phase 10 validation](grove-phase10-validation.md) for the original authoring baseline,
[Phase 11 validation](grove-phase11-validation.md) for the workspace architecture, controls,
workflow, screenshots and test evidence, and
[Phase 11C validation](grove-phase11c-validation.md) for foliage atlas assets (`.groveatlas.json`),
card modes/distribution controls, reusable curve editing, preview overlays, starter species
budgets, workflow screenshots and limits.

## Phase 11C: foliage atlases and card authoring

- Reusable `.groveatlas.json` sidecars (schema version `1`, normalized top-left UV, up to 64
  regions, physical width/height, pivot, weight, rotation/mirror/enabled flags, alpha cutoff,
  double-sided state, padding and UV inset) override foliage material texture/alpha state at
  preview and compile resolution without changing runtime `.tree`/GLB formats. Shared relative
  texture URIs are preserved across variants/LODs.
- Foliage groups add `single_quad`, `bent_card`, `crossed_cards`, `triple_crossed_cards` and
  `folded_card` modes, bend/fold/segments and LOD reduction, plus `random`, `alternating`,
  `spiral` and `tip_clusters` arrangements with tip clustering, radial spread, spacing jitter,
  surface alignment, orientation, pivot override, upward bias, mirroring and droop.
- Starter species targets: Pine 2000, Birch 1500, Maple 2000, Bush 400 and Grass 32 LOD0
  triangles; `WritePresetPlaceholderTextures` writes 2×2 256×256 foliage sheets and starter
  atlas metadata while preserving existing assets.
- Grove Studio adds a **Foliage Atlas** window (texture browser, checkerboard canvas with
  pan/zoom, draw/move/resize handles, visual pivot dragging, grid slicing, region preview,
  metadata/diagnostics, atlas-local undo/redo, save/load/assign), inspector fields/estimated
  card cost, reusable `CurveEditor` integration, and preview isolation/wireframe/marker
  overlays. Atlas contents are hashed into preview generation keys.
- Preview mesh assembly remaps each material-batch index once to the combined vertex buffer
  (`BuildGrovePreviewGeometry`) and validates group ranges/materials before drawing; root
  centerlines keep their cross-sections above the ground. The [visual audit](grove-phase11c-validation.md#visual-correctness-audit-and-stabilization)
  records the corrected index-offset and root-collapse defects, matched before/after captures,
  diagnostic material routing, compiled/runtime comparison and structural regression checks.
 - See [Phase 11C validation](grove-phase11c-validation.md) for the atlas schema table, card
  geometry LOD table, real Spectra workflow, screenshots, automated coverage, bounds and
  explicit limits.

## Phase 11D: botanical generation, canopy architecture and ground vegetation

Phase 11D adds artist-controllable botanical rules while preserving Phase 10/11C `.gtree`
compatibility and runtime `.tree`/GLB formats. Full APIs, schema ranges, preset measurements,
before/after evidence and limits are in [Phase 11D validation](grove-phase11d-validation.md).

- **Branch distributions and curves.** `ProceduralGroup` adds `branchDistribution`
  (`random`, `alternating`, `opposite`, `spiral`, `whorled`, `forked`), whorl controls
  (`branchesPerWhorl`, `whorlCount`, `verticalSpacing`, `angularOffset`), `azimuthVariation`
  and `growthDirection`. Branch length/thickness/angle/density vary along the parent through
  `DistributionCurve` fields edited with the shared `CurveEditor` in Grove Studio.
- **Canopy envelopes.** `ProceduralTreeDefinition::canopy` (`ProceduralCanopy`) supports
  `conical`, `rounded`, `ellipsoidal`, `columnar`, `spreading`, `inverted_cone` and `custom`
  silhouette curves with crown start/height/radius, asymmetry, lower clearance, density,
  irregularity, branch extension and outer variation. Envelopes bias candidate density,
  branch extension/angle and foliage placement rather than clipping finished geometry.
- **Natural structure.** Branch/twig groups expose fork probability/angle, child radius/length
  ratios, maximum fork depth and terminal twig formation. Fork children retain parent lineage
  and are bounded by depth and geometry budgets.
- **Foliage coverage.** New controls add branch-tip coverage, outer canopy bias, interior
  density, foliage clustering/radius/orientation, card scale curve, density variation and
  minimum spacing alongside Phase 11C atlas/card controls. `ProceduralStats::foliageOverdraw`
  reports an estimated card-area/silhouette ratio in Studio diagnostics and CLI preset stats.
- **Ground vegetation.** `ProceduralGroupKind::GroundClump` generates ground-anchored tapered
  blades or atlas card blades (`textured_cards`) with no bark batch or trunk, using clump
  shape/radius, spread/lean, curvature, height variation, radial arrangement, ground embedding
  and wind flexibility. `MultiStem` generates shrub stems from independent ground positions
  and supports normal child branches/foliage. Both must be parented to the tree root.
- **Grove Studio.** New graph icons/Add Child buttons cover Ground Clump and Multi-Stem; the
  Tree inspector adds **Canopy Envelope**, branch Group inspectors add distribution, fork and
  curve controls, and Ground Clump inspectors add blade/card controls. Preview **Settings**
  adds Canopy Envelope, Branch Skeleton, Whorl Levels, Attachments, Ground Plane and Runtime
  Backface Culling overlays. Species lists display file names with full-path tooltips, budget
  warnings are deduplicated, toolbar/control strips wrap, and node summaries include
  distribution/canopy/clump details.
- **Branch identity for future sculpting.** `ProceduralLodData::branchIdentities` exposes
  deterministic branch IDs, parent IDs, group, depth, fork level and attachment `t`. IDs remain
  stable across unrelated foliage/material/layout edits and retained LOD subsets; they change
  when seed/variant/group structure or branch-generating parameters change. See the Phase 11D
  validation document for the full invalidation table and future override keying guidance.
- **Revised starter species.** Pine (layered whorls, conical crown, visible leader), Birch
  (slender ascending/irregular), Maple (spreading forked crown), Broadleaf (mature hierarchy,
  now with placeholder atlas support), Bush (multi-stem shrub) and Grass (dedicated ground
  clump without trunk/bark) target 1500–2000 / 1200–1800 / 1500–2000 / 2000–3500 / 150–400 /
  8–32 LOD0 triangles, with stronger LOD silhouette retention.
- `CrescendoGrove --preset` now prints per-variant triangles, vertices, instances, branch and
  foliage counts, overdraw estimate and generation time for each LOD.
- See [Phase 11D validation](grove-phase11d-validation.md) for schema tables, measured preset
  stats, matched before/after captures, angles/isolation/canopy/wireframe/variant/LOD
  screenshots, mixed woodland runtime render, automated coverage and explicit limitations.

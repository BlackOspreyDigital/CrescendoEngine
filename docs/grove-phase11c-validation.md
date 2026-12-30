# Grove Phase 11C validation: foliage atlases, card geometry and authoring workflows

Date: 2026-12-29; visual stabilization audit 2026-12-30. Repository: Crescendo. Validation used the disposable project
`/tmp/grove-phase11c-work` for the initial authoring workflow and `/tmp/grove-audit` plus
`/tmp/grove-runtime-birch` for the visual audit/runtime comparison (copied from the Grover render
fixture); no Turismo production assets were modified. Native UI captures were taken from Spectra
on X11.

Phase 11C extends the Phase 11 procedural tree editor with reusable `.groveatlas.json`
foliage atlas assets, configurable procedural card geometry and distribution, a reusable
normalized curve editor, expanded Grove Studio editing and preview diagnostics, and starter
species tuned against explicit triangle budgets. Runtime `.tree`, GLB, impostor and Emscripten
paths remain format-compatible.

## Foliage atlas assets

Public types and helpers live in `include/crescendo/GroveFoliageAtlas.hpp` and
`src/core/GroveFoliageAtlas.cpp`. A foliage atlas is a UTF-8 JSON sidecar with the
`.groveatlas.json` extension, schema version `1`, at most 128 KiB and at most 64 regions.
It references a project-relative PNG or JPEG texture and overrides the assigned foliage
material's texture path, alpha-mask flag, alpha cutoff and double-sided flag when preview or
runtime compilation resolves materials. The texture itself is not copied into atlas files or
into each compiled GLB variant/LOD; generated GLBs keep shared relative texture URIs.

### Atlas schema

| Field | Type | Rules |
| --- | --- | --- |
| `schema_version` | integer | Must be `1`. |
| `id` | string | 1–64 ASCII letters, digits, `_` or `-`; required. |
| `name` | string | Optional, at most 128 UTF-8 characters. |
| `texture` | string | Required project-relative `.png`, `.jpg` or `.jpeg` path. |
| `texture_width`, `texture_height` | integer | Optional cached pixel dimensions; both set or both `0`; bounded to 32768. |
| `alpha_cutoff` | number | `(0, 1]`; default `0.45`. |
| `double_sided` | boolean | Default `true`. |
| `padding_pixels` | integer | `[0, 64]`; reserved gap guidance for slicing and mip bleeding. |
| `uv_inset` | number | `[0, 0.25]`; normalized safe inset applied when sampling each region. |
| `regions` | array | Required, 1–64 regions. At least one enabled region must have positive weight. |

Each region has:

| Field | Type | Rules |
| --- | --- | --- |
| `id` | string | Unique 1–64 ASCII letters, digits, `_` or `-`. |
| `uv` | number[4] | `[u0, v0, u1, v1]` in normalized top-left texture space, `0..1`, positive area, larger than `2 × uv_inset`, and at least one texture pixel when dimensions are known. |
| `pivot` | number[2] | `[u, v]` normalized inside the region; default `[0.5, 1.0]` (bottom-center attachment). |
| `width`, `height` | number | Reference physical card size in metres, `[0.001, 100]`; used for aspect-preserving cards when pixel aspect is unavailable. |
| `weight` | number | Selection weight `[0, 1,000,000]`; zero disables weighted selection for that region. |
| `allow_rotation` | boolean | Default `true`; respected by random card rotation. |
| `allow_mirror` | boolean | Default `true`; respected by horizontal card mirroring. |
| `enabled` | boolean | Default `true`; disabled regions are never selected. |

Helpers:

- `ParseFoliageAtlas` / `LoadFoliageAtlas` reject unknown fields, malformed JSON, duplicate ids,
  out-of-bounds/zero/inset-invalid regions and missing enabled selection weight.
- `ResolveFoliageAtlasUv` returns the sampling rect after `uv_inset`; invalid regions return
  `nullopt`.
- `SelectFoliageAtlasRegion(atlas, seed)` uses deterministic `Mix64` weighted selection over
  enabled regions with positive weight; unrelated geometry streams are not perturbed.
- `FoliageAtlasRegionAspect` prefers actual normalized pixel aspect when texture dimensions are
  known, then physical `width / height`.
- `ReadFoliageAtlasTextureInfo` reads PNG/JPEG dimensions through the VFS and `stbi_info`
  without uploading a GPU texture.

## Procedural card geometry and distribution

`ProceduralGroup` in `include/crescendo/GroveProcedural.hpp` adds:

- `foliage_atlas`: optional `.groveatlas.json` reference (foliage groups only).
- `card_mode`: `single_quad`, `bent_card`, `crossed_cards`, `triple_crossed_cards` or
  `folded_card`; default `single_quad` for Phase 10/11 compatibility.
- `bend_amount` (`[0, 1]`), `fold_angle` (`[0, 180]` degrees), `card_segments` (`[1, 8]`).
- `preserve_aspect`, `random_rotation`, `horizontal_mirror`, `surface_alignment`,
  `card_orientation` (`[-180, 180]` degrees), `attachment_pivot` (`[0, 1]` U/V),
  `override_atlas_pivot`.
- `arrangement` (`random`, `alternating`, `spiral`, `tip_clusters`), `tip_clustering`,
  `radial_spread`, `spacing_jitter`, `upward_bias` and card `gravity`.

Card mode cost per card (segments `S`, LOD `L`) and LOD reduction:

| Mode | Triangles | Vertices | LOD behaviour |
| --- | --- | --- | --- |
| Single Quad | 2 | 4 | Unchanged. |
| Bent Card | `2 × effectiveSegments` | `2 × (effectiveSegments + 1)` | `effectiveSegments = max(1, S - L)`. |
| Crossed Cards | 4 | 8 | Two planes at LOD 0/1; single quad at LOD 2. |
| Triple Crossed Cards | 6 | 12 | Three planes at LOD 0, two at LOD 1, single quad at LOD 2. |
| Folded Card | `4 × effectiveSegments` | `3 × (effectiveSegments + 1)` | `effectiveSegments = max(1, S - L)`; two cells across three columns. |

`ResolveProceduralFoliageMaterials` loads/caches atlases, overrides foliage material texture,
alpha-mask, cutoff and double-sided state, rejects missing atlases and missing materials, and
leaves bark/non-foliage materials untouched. `ProceduralLodData` gains CPU-only provenance:
`groupStats[*].foliage/stem`, `foliageRegionCards` and capped `debugMarkers` (0 = attachment
pivot cross, 1 = card normal line, maximum 1024 markers). Compiled runtime formats are unchanged.

## Starter species

`WritePresetPlaceholderTextures` writes 256×256 2×2 atlas-style foliage placeholders (and
`.groveatlas.json` metadata) for starter species, preserving existing project files. Each
atlas has four weighted regions, normalized UV inset `0.012`, alpha cutoff `0.45`, padding `4`
pixels and bottom-center pivots.

| Species | LOD0 target | Observed variant LOD0 triangles | Feature demonstration |
| --- | --- | --- | --- |
| Pine | 2000 | 1480 / 1686 / 1745 | Tiered lower/upper branches for a conical layered silhouette; crossed needle cards + bent crown cards. |
| Birch | 1500 | 1394 / 1442 / 1259 | Slender tapered trunk, ascending branches, fine twigs; bent leaf/crown clusters. |
| Maple | 2000 | 1525 / 1604 / 1639 | Broad spreading branch tiers; crossed broadleaf clusters with spiral/random distribution. |
| Broadleaf | 14000 | 2087 / 1819 / 1767 | Existing broadleaf tree with single-quad cards (no required atlas). |
| Bush | 400 | 297 / 348 | Compact scaled roots, denser rounded crown; crossed leaf cards + bent crown cards. |
| Grass | 32 | 25 / 25 | Folded blade cards with tip-cluster distribution. |

Observed counts come from the current deterministic test seed and have margin below the
configured targets. Broadleaf keeps its existing Phase 11 budgets and single-quad cards.

## Visual correctness audit and stabilization

The initial Phase 11C Birch preview showed large bark-textured bridge triangles across the
canopy and fragmented/missing foliage despite passing triangle-count tests. The failure was
reproduced in Spectra on the unmodified Phase 11C build with the fresh Birch preset
(`1256` LOD0 triangles, `101` instances, `63` foliage cards; see
`visual-audit/repro-original-birch-shaded.png` and
`visual-audit/repro-original-birch-wireframe.png`). The same parameter set rendered coherently
in the compiled GLB and runtime renderer, so the defect was isolated to preview mesh assembly,
not atlas textures, material binding, or generation topology.

### Root causes

1. **Preview index base applied twice.** `AppendGeometry` stores material-batch-global vertex
   indices in `ProceduralMeshData::indices` and records each group's `baseVertex` inside that
   batch. The preview upload concatenated all material-batch vertices and kept those batch
   indices, then drew each range with `vertexOffset = combinedMeshBase + range.baseVertex`.
   For every range after the first in a material batch, `range.baseVertex` was therefore added
   twice. Birch's bark batch has many ranges (trunk range at base 0 worked; branches, twigs and
   roots sampled unrelated vertices and produced long bridging triangles), while the second
   foliage range (`crown`, base > 0) resolved beyond/mismatched the foliage vertices and
   disappeared or fragmented.
2. **Root ring collapse at ground plane.** `BuildStemSamples` clamped the root centerline to
   `z = 0` after gravity, then `EmitStemMesh` clamped every ring vertex to `z = 0`. Lower halves
   of root cross-sections collapsed into coplanar strips, producing degenerate triangles and
   reversed winding (diagnostics found 10 reversed triangles in Birch roots and reversed/degenerate
   triangles in Pine, Maple, Broadleaf and Bush roots).

### Corrections

- Added `BuildGrovePreviewGeometry` in `src/servers/rendering/GrovePreview.cpp` (declared in
  `GrovePreview.hpp`) as the single preview assembly path. It remaps every per-batch index to
  the combined vertex buffer, validates index/range/material bounds and emits draw ranges with
  `vertexOffset = 0`. The runtime preview render path and regression tests use this helper.
- Root stems now start at half their radius and keep their centerline at least half the local
  radius above the ground, preserving ring topology and winding without allowing vertices below
  `z = 0`. Per-preset root dimensions are scaled to the species (for example, Bush roots are
  0.18–0.38 m long instead of the shared 0.9–1.8 m default).
- Tuned starter presets after fixing correctness: Birch uses a slender trunk with reduced lean,
  ascending branches, fine twigs and more leaf/crown cards; Pine uses separate lower/upper branch
  tiers with shorter upper limbs for a conical silhouette; Maple spreads a wider crown; Bush
  uses compact roots and a fuller crown. Broadleaf and Grass retain their prior budgets/geometry.
- Added preview **Settings -> Isolate Selected** (`GrovePreviewRenderOptions::isolateGroup`,
  persisted as `isolate_selected` in the editor sidecar) so individual procedural groups can be
  inspected without altering the definition. Removed an unused foliage normal variable.

### Verification and evidence

Automated invariants cover every starter preset, variant and LOD level, plus two additional
seeds per preset:

- material ranges partition each batch's indices and vertices contiguously;
- every index stays inside its own range vertex slice and material-batch ownership matches the
  authored group kind;
- positions, normals and tangents are finite; normals are normalized; triangle areas are
  positive; winding agrees with vertex normals; and triangle edges stay within group-relative
  limits;
- group stats match material-range accounting; foliage pivot/normal marker counts, finite
  directions and parent-bound attachment proximity are checked;
- root geometry stays above ground and has no reversed/degenerate triangles.

CPU generation was compared with compiled output: for Pine, prepared runtime LOD0/LOD1/LOD2
primitive vertex counts and index counts equal `ProceduralLodData`, compiled bounds match CPU
bounds, and the Birch v0 LOD0 GLB was independently parsed to confirm `bark`/`foliage`
primitives `(1014 / 380)` triangles, valid indices, zero degenerate triangles, shared relative
texture URIs (`../procedural/textures/birch_bark.png` and `birch_foliage.png`), and expected
bounds. The compiled Birch was then loaded into a disposable runtime project and rendered in
Spectra's native runtime viewport (`visual-audit/birch-runtime-compiled.png`), matching the
preview silhouette and materials.

Diagnostic solid-color materials (trunk brown, roots purple, branches orange, twigs yellow,
crown cyan, leaves green) were loaded as a separate `.gtree` with the identical seed and parameter
set. Each material batch in that fixture has one range (`baseVertex = 0`), so the pre-fix and
post-fix color captures are identical; they confirm that material routing and group ownership
were correct and that the defect came from shared-batch range indexing rather than bark/foliage
binding (`visual-audit/compare-birch-colors.png`).

All matched before/after pairs use variant 0, LOD 0, the same seed and camera framing:

| Evidence | Files |
| --- | --- |
| Original failure reproduction | `visual-audit/repro-original-birch-shaded.png`, `repro-original-birch-wireframe.png` |
| Birch shaded | `visual-audit/compare-birch-shaded.png` (full: `matched-before-birch-shaded.png`, `matched-after-birch-shaded.png`) |
| Birch wireframe | `visual-audit/compare-birch-wireframe.png` |
| Branches only | `visual-audit/compare-birch-branches.png` |
| Foliage only | `visual-audit/compare-birch-foliage.png` |
| Diagnostic material colors | `visual-audit/compare-birch-colors.png`, `birch-colors-wireframe.png` |
| Per-group isolation (shaded/wireframe) | `visual-audit/birch-isolated-groups-shaded.png`, `birch-isolated-groups-wireframe.png` and `isolated-<trunk|roots|branches|twigs|leaves|crown>-{shaded,wire}.png` |
| Compiled runtime render | `visual-audit/birch-runtime-compiled.png` |
| Corrected starter species | `visual-audit/starter-species-after.png` and `starter-<species>-after.png` |

### Remaining visual limitations

- The preview uses a neutral editor light and no ground plane (optional grid); the runtime
  screenshot uses the scene sky, directional light, ground and shadow pass, so shading and
  camera projection differ even though geometry, topology, materials and bounds match.
- Surface roots are a tapered ground-contact approximation (half-embedded along the ground
  plane); there is no terrain deformation or soil blending.
- Broadleaf remains single-quad without a `.groveatlas.json` to preserve its Phase 11 behavior.
- The preview still renders all materials without backface culling for debugging, while
  runtime honors material double-sidedness.

## Reusable curve editor

`src/servers/interface/CurveEditor.{hpp,cpp}` provides an ImGui-only, Grove-independent
normalized `[0,1] × [0,1]` curve editor and helpers:

- `ValidateCurve`, `EvaluateCurve`, `AddCurvePoint`, `RemoveCurvePoint`, `MoveCurvePoint`.
- Presets: `Constant`, `Linear`, `EaseIn`, `EaseOut`, `Bell` via `ApplyCurvePreset`.
- Graph with grid/axes, endpoint X locking, click-to-add, drag points, right-click interior
  point removal, preset combo, Add/Remove buttons, and numeric selected-point X/Y editing.
- `CurveEditorState` remains per caller so the component can be embedded in Flux, animation or
  other editors; undo/redo ownership stays with the embedding editor.

Grove Studio replaces its former local curve widget with `DrawCurveEditor`, and exposes
`GroveTreeEditor::SetGroupGrowthCurve` for validated, undoable curve edits.

## Grove Studio foliage authoring

### Foliage Atlas window

Open **Foliage Atlas** from the Grove Studio toolbar or **Panels → Foliage Atlas Window**.
The dockable/collapsible window is controlled by `show_atlas_editor` in workspace settings.

- **Texture loading/browsing:** enter a project PNG/JPEG path or choose **Browse...** to select
  from a sorted list of image assets under `project://assets`. **New Atlas From Texture**
  creates a validated atlas with one default region; **Apply Texture** updates an existing
  atlas while preserving regions.
- **Atlas files:** enter a `.groveatlas.json` path, then **Load Atlas**, **Save Atlas** or
  **Save & Assign**. **Save & Assign** saves the sidecar and assigns it to the selected foliage
  group.
- **Canvas:** checkerboard transparent view, pan (right/middle drag), wheel zoom, **Fit View**,
  region rectangles/labels, 8 resize handles, amber pivot/attachment marker, click-drag empty
  space to draw a new region, drag regions to move, drag handles to resize, drag pivot to edit
  attachment visually.
- **Regions:** list with weights/enabled state; editable id (rename), enabled, allow rotation,
  allow mirror, physical width/height, weight, pivot U/V, normalized UV bounds; duplicate and
  delete (last region protected); region preview showing cropped texture, border, pivot, UV,
  pixel bounds, pixel size, physical size and pivot.
- **Grid slicing:** 1–8 columns/rows, padding pixels, optional replace-existing; produces
  padded cells with unique ids and physical aspect-derived sizes.
- **Metadata:** id, name, alpha cutoff, padding pixels, UV inset and double-sided with explicit
  **Apply Metadata** validation.
- **Diagnostics:** errors for validation failures, missing texture, sub-pixel regions and no
  selectable weight; warnings for overlapping regions, unknown dimensions, zero-weight enabled
  regions and stale cached dimensions; valid state notice.
- **History:** atlas-local undo/redo (up to 64 snapshots); canvas drags/gestures coalesce to one
  undo step. The original texture file is never modified.

### Inspector and preview

Group inspector sections expose all new foliage fields with tooltips and reset buttons:
arrangement, tip clustering, radial spread, spacing jitter (Distribution); card mode, width,
height, bend, fold angle, segments (with effective LOD segments tooltip), preserve aspect,
horizontal mirror, random rotation, override atlas pivot, orientation, pivot U/V, surface
alignment, upward bias, gravity and estimated card cost per parent stem (Geometry);
foliage density (Growth); and atlas path/Assign/Clear/Edit Atlas/Open Atlas (Materials). Live
budget warnings retain the existing 80% threshold and add estimated foliage card cost checks.

Preview **Settings** adds:

- **Foliage Only** / **Branches Only** isolation (mutually exclusive in the UI; stems include
  trunk, roots, branches and twigs).
- **Card Wireframe Overlay** for foliage draws.
- **Pivot / Normal Markers** drawn as always-visible line overlays; when **Highlight** is active
  markers filter to the selected group. All options persist in the `.gtree.editor.json`
  sidecar.

Preview generation keys include a hash of referenced atlas file contents, so saving atlas edits
regenerates and re-uploads preview geometry even when the `.gtree` text is unchanged. Preview
uploads remain bounded by 2048 px and retain frame-indexed target retirement.

## Real Spectra authoring workflow

Performed in Release Spectra on `/tmp/grove-phase11c-work`:

1. Imported a PNG texture into the project at
   `assets/grove/atlas/imported_needle_atlas.png` (2×2 needle cluster sheet).
2. Opened **Window → Grove Studio**, loaded a Pine `.gtree` with six groups and a foliage
   `needles` group, and selected `needles` in the graph.
3. Opened **Foliage Atlas**, browsed project textures, selected the imported texture and used
   **New Atlas From Texture** (256×256 px, single default region, valid diagnostics).
4. Enabled **Replace Existing** and sliced a 2×2 grid with 4 px padding into `cell_0_0` …
   `cell_1_1`; selected `cell_0_0`, renamed it `needle_upper_left`, changed its weight to
   `2.50`, adjusted the pivot both numerically (`0.750`) and by dragging the canvas pivot handle
   to `[0.51, 0.67]`; the selected-region preview and pixel/UV readouts updated live.
5. Saved the atlas to `assets/grove/atlas/pine_needle_atlas.groveatlas.json` and used
   **Save & Assign** for `needles`; the preview regenerated with the atlas geometry (1548
   triangles, 81 foliage cards, 9.61 × 7.97 × 12.75 m) and the inspector showed the new atlas
   reference, Assign/Clear/Edit Atlas controls and material editing.
6. Applied the **Ease Out** curve preset in the Distribution curve editor; the preview
   regenerated (1548 triangles, 12.75 m height).
7. Verified preview overlays: Foliage Only + Card Wireframe + Pivot/Normal Markers showed only
   foliage cards with amber pivot crosses and cyan normal lines; Branches Only showed only
   trunks/roots/branches/twigs.
8. Saved `assets/grove/trees/procedural_pine.gtree`; inspected the JSON (needles references
   `pine_needle_atlas.groveatlas.json`), reloaded the saved tree in Grove Studio, and verified
   the preview validated with the atlas assigned.
9. Opened **Compile Runtime...** and compiled 10 files: `assets/grove/compiled/procedural_pine.tree`
   and nine baked `v{0..2}_lod{0..2}.glb` files. GLB material URIs reference the shared
   relative `pine_foliage.png` texture, not duplicated embedded images.
10. Loaded the compiled runtime with:
    `CrescendoGrove -project /tmp/grove-phase11c-work assets/grove/compiled/procedural_pine.tree`
    → exit 0; variant 0 LOD0 reported `parts=1 meshes=2 triangles=1548`, matching preview.
    Variant 1 LOD0 was 1601 and variant 2 LOD0 was 1537, all within the 2000 target.

### Screenshots

- `docs/images/grove/phase11c/phase11c-01-imported-texture.png` — new atlas created from an
  imported project texture, region preview and valid diagnostics.
- `docs/images/grove/phase11c/phase11c-02-atlas-editor-regions.png` — saved 2×2 atlas loaded
  in the final editor with renamed/weighted region, edited pivot, normalized UV/pixel bounds,
  region preview and diagnostics.
- `docs/images/grove/phase11c/phase11c-03-foliage-assignment.png` — Grove Studio inspector
  showing the assigned atlas path, Assign/Clear/Edit Atlas controls, material editing and
  regenerated preview.
- `docs/images/grove/phase11c/phase11c-04-card-controls.png` — foliage arrangement, card mode,
  bend/fold/segments and aspect controls with budget statistics.
- `docs/images/grove/phase11c/phase11c-05-curve-editor.png` — reusable curve editor with Ease
  Out preset, selected-point numeric editing and arrangement controls.
- `docs/images/grove/phase11c/phase11c-06-preview-foliage-overlay.png` — foliage-only preview
  with card wireframe overlay and pivot/normal debug markers.
- `docs/images/grove/phase11c/phase11c-07-preview-branch-isolation.png` — branches-only
  preview isolation.
- `docs/images/grove/phase11c/phase11c-08-save-reload.png` — saved `.gtree` reloaded in Grove
  Studio with the assigned atlas and validated preview.
- `docs/images/grove/phase11c/phase11c-09-compiled-runtime.png` — compiled runtime result
  (10 files) and runtime statistics.

## Automated coverage

Added or extended coverage:

- `tests/grove_procedural_test.cpp`: atlas schema validation/round-trip/limits, UV inset,
  weighted deterministic selection, aspect, dimensions, material resolution overrides and
  errors, starter species budgets/atlases/card modes, all card mode LOD triangle/vertex tables,
  UV bounds inside resolved atlas regions, foliage/stem provenance, region card counts, debug
  marker cap, arrangement/distribution controls, mirroring, invalid foliage ranges, structural
  material-range partition/topology/winding/long-edge checks across all preset variants, seeds
  and LODs, root ground/winding checks, foliage attachment marker checks, and compiled
  GLB-vs-CPU primitive counts/topology/bounds comparison.
- `tests/grove_tree_editor_test.cpp`: reusable curve helper presets/validation/mutations,
  `SetGroupGrowthCurve` / `SetGroupFoliageAtlas` validation and undo/redo, atlas editor
  create/move/resize/pivot/rename/duplicate/delete/grid-slice/metadata/diagnostics/save-load,
  interaction-coalesced undo, original texture preservation, and workspace/preview sidecar
  persistence.
- `tests/grove_render_test.cpp`: `BuildGrovePreviewGeometry` index remapping/range/material
  validation (including rejection of out-of-range indices and unknown materials),
  foliage-only, branches-only, isolate-selected, card wireframe and debug marker preview
  requests alongside resize/reallocation/retirement and project close/reopen coverage.
- `tests/installed_sdk_test.cmake`: requires installed `GroveFoliageAtlas.hpp` and compiles a
  consumer probe using the installed public header.

Validation commands and results after the final edits:

| Check | Result |
| --- | --- |
| Debug `crescendo_grove_*` CTest suite (8 tests) | Passed (8/8), 6.85 s total |
| Debug render test with `VK_LAYER_VALIDATE_SYNC=1` and validation layer | Passed; no VUID / validation error / SYNC output |
| Debug `crescendo_installed_sdk_test` | Passed, 34.66 s |
| Release `build/phase11-release` Grove suite (8 tests) | Passed (8/8), 5.86 s total |
| Release render test with `VK_LAYER_VALIDATE_SYNC=1` and validation layer | Passed; no VUID / validation error / SYNC output |
| Release `crescendo_installed_sdk_test` | Passed, 26.60 s |
| Real Spectra audit workflow + `CrescendoGrove` compile + runtime render | Passed; Birch v0 LOD0 1394 triangles (1014 bark / 380 foliage) matches CPU/GLB/preview/runtime; GLB and CPU topology/bounds match |

## Performance and bounds

- Observed preview generation in the workflow was 0.86 ms at baseline, 1.81–1.92 ms after
  atlas/save/assignment regeneration, and 1.86–2.89 ms after curve/atlas changes on this
  machine; regeneration occurs only when the definition or referenced atlas bytes change.
- Atlas loading/texture dimension lookup is cached in generator material resolution; no
  per-frame atlas parsing or graph reconstruction is performed.
- Bounded resources: atlas JSON ≤ 128 KiB, regions ≤ 64, grid slices ≤ 8×8, card segments ≤ 8,
  debug markers ≤ 1024 (append reserved from generator counts), preview dimensions 64–2048
  px, atlas editor undo depth 64, texture browser list capped at 256 entries.
- No new per-edit `vkDeviceWaitIdle` calls; preview target reallocation continues to retire
  old display sets/resources through the frame-indexed retirement path.
- Compiled GLBs share relative texture URIs across all variants/LODs; atlas JSON textures are
  not copied per variant/LOD.

## Limits and explicit unverified areas

- Atlas editor texture "import" means placing/supplying a PNG/JPEG asset inside the project
  and selecting it in the editor texture browser; there is no file-copy importer dialog.
- Overlapping regions are permitted by the schema and flagged as warnings rather than
  automatically merged or rejected.
- Card geometry uses the existing preview/runtime material pipeline; there is no per-region
  normal map or ORM texture override in this phase.
- Atlas packing from loose textures, mip-safe gutter generation, and texture resize/color
  processing are not implemented.
- Emscripten runtime compatibility is preserved by keeping editor atlas/curve code under
  `src/servers/interface` and atlas/card generation in shared core code; the web build was not
  launched in this validation.
- Runtime/GPU benchmark measurements beyond workflow preview-generation timings and unit test
  durations were not performed.
- Impostor atlas baking from the Studio compile popup was left unchecked in the final workflow;
  the underlying compile path remains covered by existing Phase 11 tests.
- Visual audit screenshots were captured through the Spectra UI on X11; the pre-fix matched
  comparison binary was built by temporarily restoring the range-offset defect in
  `GrovePreview.cpp` and was then replaced by the fixed build (`cmp` verified the restored
  source matches the fixed file).

## Recommended next steps

1. Add an optional project texture importer (copy/normalize PNG/JPEG into project assets) and
   atlas auto-packing from a multi-selection of texture assets.
2. Preview mip/gutter bleeding at multiple zoom levels in the atlas editor and provide a
   one-click region inset/padding fix suggestion.
3. Extend `CurveEditor` adoption to Flux and animation authoring, sharing theme and undo
   conventions with `GraphCanvas`.
4. Add screen-size LOD tuning and optional per-region LOD bias or wind amplitude metadata once
   runtime draw-call/material bounds permit it without breaking `.tree` compatibility.
5. Add an editor screenshot/thumbnail export command for documentation and asset review, and
   an optional fixed-pose CPU/runtime comparison capture mode for automated visual regression
   artifacts.

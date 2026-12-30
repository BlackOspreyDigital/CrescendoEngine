# Grove Phase 11D validation: botanical generation, canopy architecture and ground vegetation

Date: 2026-12-30. Repository: Crescendo. Validation used build-local disposable projects
`build/phase11d-work` (Grove Studio captures), `build/phase11d-before-work` (Phase 11C baseline
comparison using the existing Release binary) and `build/phase11d-woodland` (compiled runtime
species and mixed woodland scene). No Turismo production assets were modified, and no Phase 11D
commit or push was made before review.

Phase 11D extends the reusable procedural Grove generator and Grove Studio with configurable
branch distributions, canopy envelopes, natural forks/terminal twigs, improved foliage
coverage, dedicated ground clumps and multi-stem shrubs, revised starter species, stable
branch identities and expanded preview/validation tooling. Existing `.gtree` schema version `1`
and compiled `.tree`/GLB runtime formats remain compatible.

## Public API and schema changes

Primary definitions are in `include/crescendo/GroveProcedural.hpp`; JSON parsing/serialization
and validation are in `src/core/GroveProcedural.cpp`. All new `.gtree` fields are optional when
loading legacy documents and default to disabled/identity values.

### New enums and helpers

| Type | Values / behavior |
| --- | --- |
| `ProceduralGroupKind` | Adds `GroundClump` (`ground_clump`) and `MultiStem` (`multi_stem`) to the existing tree/trunk/branch/twig/foliage/mesh/root kinds. `ParseProceduralGroupKind` and `ProceduralGroupKindName` cover all nine. |
| `BranchDistribution` | `Random` (`random`), `Alternating` (`alternating`), `Opposite` (`opposite`), `Spiral` (`spiral`), `Whorled` (`whorled`), `Forked` (`forked`); helpers `BranchDistributionName` / `ParseBranchDistribution`. |
| `GroundClumpShape` | `Cluster` (`cluster`), `Tuft` (`tuft`), `Tall` (`tall`), `Spreading` (`spreading`), `Fan` (`fan`); helpers `GroundClumpShapeName` / `ParseGroundClumpShape`. |
| `CanopyEnvelopeShape` | `None` (`none`), `Conical` (`conical`), `Rounded` (`rounded`), `Ellipsoidal` (`ellipsoidal`), `Columnar` (`columnar`), `Spreading` (`spreading`), `InvertedCone` (`inverted_cone`), `Custom` (`custom`); helpers `CanopyEnvelopeShapeName` / `ParseCanopyEnvelopeShape`. |

### `ProceduralCanopy` (definition field `canopy`)

`ProceduralCanopy` stores `shape`, `startHeight` (2.0 m default), `height` (6.0), `radius`
(2.5), `lowerClearance` (0.0), `density` (1.0), `irregularity` (0.12), `branchExtension` (0.0),
`outerVariation` (0.15), `asymmetry` `{x,y}` and a `DistributionCurve silhouette`
(`Linear(1.0, 0.05)` default). Public methods:

- `Enabled()` — true for any shape other than `None`.
- `Profile(normalizedHeight)` — normalized radius in `[0,1]` for the built-in profile or the
  custom silhouette curve.
- `RadiusAtHeight(heightMeters)` — world radius including irregularity/outer variation; zero
  outside `[startHeight, startHeight + height]`.
- `CenterAtHeight(heightMeters)` — returns the horizontal center shifted by horizontal
  asymmetry.

The envelope is applied during generation, **not** by clipping finished triangles: branch
candidates are rejected by `density` and `lowerClearance`; branch lengths are extended or
shortened toward the shell by `branchExtension`; elevation angles are biased per shape; foliage
scale/spread respond to `outerCanopyBias`, and interior candidates can be thinned by
`interiorDensity`.

### Procedural group fields (`.gtree` JSON keys)

| Area | JSON keys | Range / default | Notes |
| --- | --- | --- | --- |
| Branch distribution | `branch_distribution`, `branches_per_whorl`, `whorl_count`, `vertical_spacing`, `angular_offset`, `azimuth_variation`, `growth_direction` | distribution default `random`; whorl count per level `[1,64]` default 3; whorl count `[0,128]` default 0 (auto); spacing `[0,1]`; offset `[-3600,3600]` deg; azimuth variation `[0,180]` deg; growth direction `[-1,1]` | Branch distributions only apply to `Branch`/`Twig`. Whorled groups derive levels and branch counts from `branches_per_whorl`/`whorl_count` when `count` is replaced by levels × per-whorl. |
| Parent-position curves | `length_curve`, `thickness_curve`, `angle_curve`, `density_curve` | Each a `[0,1]` distribution curve, default `Linear(1,1)` | Evaluated at normalized attachment position along the parent for length, radius, elevation and candidate density. Reuse `CurveEditor` in Studio. |
| Natural structure | `fork_probability`, `fork_angle`, `child_radius_ratio`, `child_length_ratio`, `max_fork_depth`, `terminal_twig_formation`, `terminal_twig_count` | probability `[0,1]`; angle `[0,180]` deg default 35; ratios `[0.05,2]` default 0.65; max depth `[0,8]` default 2; terminal count `[0,8]` default 2 | Fork children inherit a stable parent identity, reduce radius/length deterministically and stop at `max_fork_depth`, runtime depth budget and triangle budget. |
| Foliage coverage | `outer_canopy_bias`, `branch_tip_coverage`, `interior_density`, `foliage_clustering`, `cluster_radius`, `cluster_orientation`, `card_scale_curve`, `density_variation`, `minimum_spacing` | biases/clustering/orientation/variation/spacing `[0,1]`; interior density `[0,2]`; cluster radius `[0,4]` m; curve `[0,1]` | Complements Phase 11C `foliage_density`, `arrangement`, `tip_clustering`, `radial_spread`, `spacing_jitter`; preserves atlas pivots, UV inset, weights, mirroring/rotation and card modes. |
| Ground clump / shrub | `clump_shape`, `clump_radius`, `ground_embedding`, `base_spread`, `lean_direction`, `height_variation`, `radial_arrangement`, `blade_width`, `blade_height`, `textured_cards`, `wind_flexibility` | radius `[0.005,20]` default 0.35; embedding `[0,0.5]`; spread/variation/flexibility `[0,1]`; lean `[0,360]` deg; blade width `[0.005,5]` m; height `[0.02,20]` m | `GroundClump` must be a tree child and is a leaf attachment; `MultiStem` is a tree child stem parent (intended for shrubs with branches/foliage). |

New JSON keys are emitted by `ProceduralTreeDefinition::ToJson` and accepted by `Parse`.
`canopy` is emitted as an optional object when enabled and validated when present. Group
validation also rejects non-branch distributions, invalid ranges, invalid canopy dimensions,
ground clumps with children, and ground clumps/multi-stems not parented to the tree root.

### Data and diagnostics API

- `ProceduralOverlayLine` (`start`, `end`, `kind`, `group`) is exposed on
  `ProceduralLodData::overlayLines`, capped at 8192 lines: `0` canopy envelope, `1` branch
  skeleton, `2` whorl rings, `3` attachment positions, `4` ground grid. Overlay data is CPU
  preview data only and does not alter `.tree`/GLB formats.
- `ProceduralBranchIdentity` (`id`, `parentId`, `group`, `depth`, `forkLevel`, `attachT`) is
  exposed on `ProceduralLodData::branchIdentities`, capped at the configured instance budget.
- `ProceduralStats::foliageOverdraw` reports estimated card area / canopy silhouette area.
- `ProceduralGroupStats::foliage`/`stem` now classify `GroundClump` as foliage-owned (no stem
  flag) and `MultiStem` as stem-owned. Grass generation emits only the foliage material batch.
- `ResolveProceduralFoliageMaterials` resolves an atlas only for `GroundClump` groups when
  `textured_cards` is true; procedural blade clumps remain untextured/solid-colored. `Foliage`
  groups retain Phase 11C atlas resolution behavior.

### Branch identity stability and invalidation

Branch IDs are deterministic 64-bit values derived from the tree ID, variant seed, group seed,
instance seed, group ID and fork level. Parent lineage records the parent branch identity and
attachment `t`.

- **Stable:** unrelated foliage group edits, foliage density/card/atlas edits, material edits or
  replacement, display names, graph layout/metadata, regeneration with the same seed/variant,
  and retained branches at lower LODs (LOD retention selects a subset; retained IDs are
  unchanged).
- **Invalidated or changed:** changing tree ID/seed/variant, group ID/seed, parent lineage or
  group order/structure that changes branch candidate seeds, distribution/count/curve/canopy
  settings that alter which candidate index produces a branch, or a budget rejection that
  prevents generation. A future per-branch override should key on `(species id, variant, group
  id, branch id)` and fall back to procedural generation when no matching identity remains.
  Individual sculpt overrides are intentionally not implemented in Phase 11D.

## Generation behavior

### Branch distribution, curves and forks

`BuildCandidates` implements `Random`, alternating side toggles, opposite pairs, golden-angle
spiral, whorled levels (with derived normalized vertical spacing and angular offset), and forked
azimuth paired candidates. Length/thickness/angle/density curves are sampled at the normalized
attachment position. Candidate density curves and `density_variation` reject candidates
deterministically without reordering surviving candidates.

Natural forks spawn from the parent stem at `forkLevel < max_fork_depth`, inherit a stable
parent identity and compose scale/radius ratios. Terminal twig formation adds small tip branches
when enabled. Depth is bounded by `max_fork_depth`, the definition's hierarchy budget and the
runtime `max_depth` check; triangle/vertex/instance/depth overflow returns an explicit
generation error rather than truncating half of a tree.

Stem circumference resolution is reduced for thin branch/twig radii before emission (radii below
0.006 / 0.015 / 0.03 m cap radial resolution at 3 / 4 / 5) so canopy quality receives more of
the triangle budget.

### Foliage coverage and overdraw

`branch_tip_coverage` and `tip_clustering` bias attachment positions toward parent tips;
`foliage_clustering`, `cluster_radius` and `cluster_orientation` gather azimuth/height and roll
clusters; `minimum_spacing` rejects normalized parent-space candidates that are too close;
`density_variation` adds deterministic thinning; `card_scale_curve` scales cards by parent
position; canopy `interior_density` thins low-radius interior candidates and `outer_canopy_bias`
scales/spreads cards toward the shell. The overdraw estimate is computed as total card area
(width × height × planes) divided by the authored canopy disk area, or by the tree bounding
rectangle when no canopy is enabled.

### Ground clumps and multi-stem shrubs

`GenerateGroundClump` emits either procedural tapered blades (two segments at LOD0, one at lower
LODs; 4 triangles per blade at LOD0) or atlas-mapped card blades when `textured_cards` is true,
using `clumpShape`, `clumpRadius`, `radialArrangement`, `baseSpread`, `leanDirection`,
`heightVariation`, `curvature`, `groundEmbedding` and `windFlexibility`. Every blade base is
placed on/near the ground (negative only by `groundEmbedding`), pivot/attachment markers and
overlay attachment lines are emitted, and no bark group or material is created.

`GenerateMultiStemGroup` emits several tapered woody stems from independent deterministic
positions inside `clumpRadius`, with `baseSpread`, `leanDirection` and scale variation; child
branches/twigs/foliage attach through the normal stem path. Bush presets use this instead of a
single trunk.

### Starter species targets (LOD0, Variant 0, Release)

Measured with `CrescendoGrove --preset <species> --texture-dir assets/grove/textures`; all
species compile and generate across three variants and reseeded checks under their configured
budgets. `branches` below is `stats.branchInstances` (all generated stem instances); `foliage`
is `stats.foliageCards` (cards/blades). Generation time is the Release CLI variant generation
time for all LODs.

| Species | Target LOD0 tris | Budget | Triangles | Vertices | Branches | Foliage | Overdraw | Gen ms | Groups | Depth | Bounds (m) |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| Pine | 1,500–2,000 | 2,000 | 1,809 | 2,120 | 82 | 167 | 12.90 | 1.70 | 9 | 4 | 8.48 × 8.09 × 12.33 |
| Birch | 1,200–1,800 | 1,800 | 1,265 | 1,344 | 54 | 142 | 3.59 | 1.31 | 6 | 6 | 4.29 × 3.94 × 10.67 |
| Maple | 1,500–2,000 | 2,000 | 1,698 | 2,206 | 70 | 195 | 11.58 | 1.75 | 6 | 5 | 9.32 × 9.50 × 9.70 |
| Broadleaf | 2,000–3,500 | 3,500 | 2,112 | 2,723 | 84 | 240 | 15.68 | 1.99 | 6 | 5 | 10.86 × 10.57 × 14.23 |
| Bush | 150–400 | 400 | 331 | 386 | 16 | 33 | 9.42 | 0.77 | 4 | 3 | 2.22 × 2.22 × 1.24 |
| Grass | 8–32 | 32 | 32 | 48 | 0 | 8 | 0.38 | 0.04 | 1 | 1 | 0.40 × 0.45 × 0.65 |

Starter LOD retention was strengthened to preserve silhouettes: branch retain `{1.0, 0.72,
0.50}`, twig retain `{1.0, 0.62, 0.38}`, foliage retain `{1.0, 0.68, 0.45}`, minimum radial
`{4, 3, 3}`, minimum longitudinal `{2, 1, 1}`. Grass keeps ground embedding of 0.01 m; tree
bounds remain on/above the ground plane.

### Starter preset revisions

- **Pine:** conical canopy envelope, layered whorled lower/upper branches with longer, drooping
  lower whorls and shorter upper whorls, crossed needle clusters on spiral twigs, a bent-card
  crown truncated below the trunk tip so the terminal leader remains visible.
- **Birch:** slender tapered pale trunk, alternating ascending main branches with asymmetric
  azimuth variation, opposite fine twigs with terminal twigs, a light ellipsoidal upper crown
  and natural lower-trunk clearance.
- **Maple:** spreading canopy with `Forked` primary branch distribution, explicit fork
  probability/ratios, spiral twigs and distributed crossed-card terminal foliage in a broad
  rounded crown.
- **Broadleaf:** mature spreading hierarchy with rounded canopy, denser crossed-card foliage
  and full `.groveatlas.json` placeholder support (previously single-quad/no atlas).
- **Bush:** `MultiStem` ground-origin woody stems plus spiral branches and crossed/bent foliage;
  no central `Trunk` node.
- **Grass:** dedicated `GroundClump` with procedural tapered blades, wider fan/lean variation,
  no bark material/batch and no visible trunk; optional FoldedCard atlas texture support remains
  available through `textured_cards`.

## Grove Studio integration

- Inspector sections expose the new controls: branch distribution pattern plus
  whorled/opposite/spiral/fork controls, the four reusable curve editors for branch
  length/thickness/angle/density, fork/terminal controls in **Growth**, the **Canopy Envelope**
  section on the Tree node (shape, crown start/height/radius, asymmetry, clearance, density,
  irregularity, branch extension, silhouette variation and custom silhouette curve), the new
  foliage coverage controls and card scale curve, GroundClump blade/card controls, and
  MultiStem/clump distribution controls. New group kinds have graph icons and Add Child
  buttons.
- Preview **Settings → Canopy & Structure Overlays** adds Canopy Envelope, Branch Skeleton,
  Whorl Levels, Attachments and Ground Plane overlays plus **Runtime Backface Culling** (uses
  the backed-culled fill pipeline for non-double-sided materials while double-sided foliage
  stays visible from both sides). All flags persist in the `.gtree.editor.json` sidecar.
- Usability fixes: Project Species lists show file names with full-path tooltips; duplicate
  budget warnings are removed/deduplicated; toolbar and preview control strips wrap to available
  width instead of clipping; node summaries include canopy shape, branch distribution/fork
  percentage, card mode/atlas and ground-clump/multi-stem stats.
- New `CrescendoGrove --preset` diagnostics print triangles, vertices, instances, branch and
  foliage counts, overdraw estimate and variant generation time alongside bounds.

## Visual acceptance evidence

All after captures were taken in Spectra on X11 at 1920×1080 with the Grove Studio preview
maximized, a neutral gray background, selection highlighting off and the same camera
reset/frame/zoom procedure. Before captures used the existing Phase 11C Release binary on the
same disposable project layout with the same preset/framing/lighting procedure.

| Evidence | Files |
| --- | --- |
| Matched before/after — every species | `images/grove/phase11d/comparisons/phase11d-compare-<species>.png`, `images/grove/phase11d/comparisons/phase11d-comparisons-all.png` |
| All corrected starter species (3/4) | `images/grove/phase11d/species/phase11d-starter-species.png` |
| Front / side / three-quarter views | `images/grove/phase11d/species/phase11d-species-angles.png` and individual `phase11d-<species>-{front,side,threequarter}.png` |
| Wireframes | `images/grove/phase11d/species/phase11d-wireframe-sheet.png` and per-species files |
| Branches only | `images/grove/phase11d/species/phase11d-branches-sheet.png` and per-species files (Grass has no woody branches) |
| Foliage only | `images/grove/phase11d/species/phase11d-foliage-sheet.png` and per-species files |
| Canopy envelope overlays | `images/grove/phase11d/species/phase11d-canopy-sheet.png` and per-species files (Grass has no canopy envelope) |
| Combined overlays (canopy, skeleton, whorls, attachments, ground) | `images/grove/phase11d/overlays/phase11d-overlays-sheet.png` and `phase11d-overlays-{pine,maple,bush,grass}.png` |
| Variant seed variations | `images/grove/phase11d/variations/phase11d-variants.png` (variants 0–2 for every species) |
| Randomize Seed variation | `images/grove/phase11d/variations/phase11d-random-seeds-pine.png` |
| LOD0/LOD1/LOD2 comparison | `images/grove/phase11d/lod/phase11d-lod-comparison.png` |
| Studio inspector and preview settings UI | `images/grove/phase11d/studio/phase11d-inspector-branch.png`, `phase11d-inspector-canopy.png`, `phase11d-preview-settings.png` |
| Mixed woodland runtime scene | `images/grove/phase11d/runtime/phase11d-mixed-woodland.png` and `phase11d-mixed-woodland-viewport.png` |

Observed results after inspection:

- Pine wireframe/branches-only views show three distinct whorled lower levels and four upper
  levels with progressively shorter branches and a visible terminal leader with the crown
  stopping below the trunk tip. The shaded view has a recognizable layered conical silhouette.
- Birch has a slender pale trunk, asymmetric alternating limbs, fine twigs and a light,
  irregular upper crown with clear lower trunk space. Maple reads as a broader rounded crown
  with forked primaries, and Broadleaf has the densest mature hierarchy and atlas-textured
  foliage. Bush renders as multiple independent ground-origin stems with a rounded spreading
  crown; Grass renders as eight ground-anchored tapered blades with no exposed trunk or bark
  batch.
- The variant sheets show deterministic, visibly distinct seed/variant variations per species;
  the LOD sheet confirms the stronger retention keeps recognizable silhouettes at LOD1/LOD2
  while triangle counts decrease monotonically.
- The overlays clearly show the authored conical/ellipsoidal/spreading/rounded envelopes
  around the generated trees, branch skeletons, whorl rings, attachment positions and the
  neutral ground reference. Canopy envelopes guide growth without clipping cards/silhouettes.
- The mixed woodland scene contains 36 placements of all six compiled runtime species (14
  trees, 7 shrubs, 15 grass clumps) on a neutral ground plane with shadows and no selection
  highlight. A 1280×720 runtime inspection helper printed:
  `enabled=1 species=6 materials=90 visibleInstances=36 visibleDraws=30 shadowInstances=14
  shadowDraws=96 placements=36 cells=4 candidates=36 selectionMs=0.0208 gpuCulling=1
  gpuCullFallback=0` (Debug engine, 5 frames). Draw counts are per material batch and include
  GPU culling indirect draws; the high shadow draw count reflects cascade shadow passes.

## Automated coverage

- `tests/grove_procedural_test.cpp`:
  - Whorled branch distribution produces `branches_per_whorl × whorl_count` branches, equal
    whorl multiplicities, parent trunk lineage and whorl-ring overlay counts; attachment
    heights stay inside the authored range; fixed 60° elevation produces the expected initial
    branch direction; negative growth direction droops; Random/Alternating/Opposite/Spiral/
    Forked are deterministic with opposing pairs/forked height pairs.
  - Fork probability generates lineage-linked forks with bounded fork depth; terminal twig
    formation generates tip twigs; reducing `child_length_ratio` changes fork bounds; lowering
    `max_depth` bounds generated depth; length/density/thickness/angle curves affect branch
    geometry/counts.
  - Canopy profiles/radii/centers/custom silhouette, envelope overlay presence, density zero
    suppression, lower-clearance trimming, branch-extension shortening, branch-tip coverage
    bias, card-scale curve, minimum spacing, density variation, clustering, interior canopy
    thinning and outer-canopy bias overdraw.
  - Ground clump provenance/material/ground anchoring/pivot and attachment counts, triangle
    budget, LOD reduction, all five clump shapes determinism and Tall-vs-Spreading height,
    clump-radius spread, multi-stem provenance and independent ground origins, textured grass
    atlas region selection and material resolution.
  - All-preset Phase 11D schema round-trip, legacy Phase 11C JSON without Phase 11D fields
    parsing/generating with defaults, invalid distribution/canopy/fork/child validations, and
    compiled Bush/Grass runtime topology/bounds parity against CPU generation.
  - Existing invariant helpers now accept configured GroundClump ground embedding, classify
    GroundClump as foliage-owned, validate ground-clump marker counts/attachments and stem
    radius/budget invariants, and check preset LOD0 target ranges and silhouette height/center
    stability across variants and reseeded definitions.
- `tests/grove_tree_editor_test.cpp`: GroundClump and MultiStem child authoring through the
  public editor API, generation stats/undo/redo, and sidecar round-trip of all six new preview
  overlay/backface flags.
- `tests/grove_render_test.cpp`: preview rendering with canopy/skeleton/whorl/attachment/ground
  overlays and backface-culling fill pipeline, including a Pine whorl fixture, while preserving
  frame-safe target retirement and resize behavior. Also fixed the preview `FillCulled`
  pipeline to write depth like the ordinary fill pipeline.
- `tests/installed_sdk_test.cmake`: installed consumer now compiles against the new public
  `GroveProcedural.hpp` APIs (`MakeProceduralPreset`, canopy enum, branch distribution/group
  kind/ground clump shape parsing).

## Validation results

- Full Debug CTest suite: **25/25 passed** (including all 8 `crescendo_grove_*` suites:
  procedural, editor 0.26 s, render 4.02 s, scatter, collision, preview and vegetation).
- Full Release CTest suite: **25/25 passed** (including all 8 Grove suites: editor 0.04 s,
  render 4.11 s).
- Vulkan render tests run directly with `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` and
  `VK_LAYER_VALIDATE_SYNC=1`: Debug and Release both exited 0 with **0** matches for
  `VUID|Validation Error|SYNC-HAZARD|VALIDATION`.
- Installed SDK regression: Debug passed (35.30 s), Release passed (28.08 s).
- Final tooltip-only Studio change was followed by full Debug/Release suites: **25/25 passed**
  in both configurations.
- All six starter species generated from the CLI in both configurations; all six were compiled
  with the Debug CLI for the woodland scene, and procedural tests compile representative
  species (Pine, Bush, Grass) in Debug and Release. Preset stats above are from the Release
  CLI. The temporary runtime inspection helper used for the woodland draw counts was deleted
  after recording results.
- No production Turismo assets were modified; all scratch projects and helper artifacts stayed
  under `build/`.

## Remaining limitations

- Starter textures are procedural placeholders; species are recognizable botanical
  approximations at low-poly budgets, not production-ready art. Placeholder regeneration
  preserves existing artist-authored files.
- Canopy shaping is a heuristic influenced by rejection, branch extension/angle factors and
  foliage scale/spread; it does not solve branch/foliage intersections or guarantee the final
  silhouette stays inside the wireframe envelope under droop, fork growth and irregularity.
- Fork/spiral/whorl branch distributions can overlap adjacent branches; there is no collision
  avoidance or branch pruning beyond depth/budget bounds.
- Branch identities are exposed and documented, but per-branch sculpt overrides, override
  serialization and migration UI are intentionally deferred to a future phase.
- `foliageOverdraw` is a card-area-to-silhouette ratio estimate; it does not account for alpha
  coverage, overlapping depth or actual pixels.
- Procedural grass blades use a solid untextured material batch; `textured_cards` replaces
  them with atlas card geometry using the existing FoldedCard mode. There is no separate
  per-clump material batch or procedural grass blade texture projection.
- Preview overlay lines use the marker pipeline (depth testing disabled) so they remain visible
  through geometry for debugging; they are not a final runtime effect. Preview `Runtime
  Backface Culling` matches material double-sidedness but not every runtime lighting/shadow
  difference; preview and runtime use different ground/sky lighting.
- The Emscripten runtime build was not reconfigured in this validation; all Phase 11D core
  generation and data changes are platform-independent C++17, and no Emscripten-only code path
  was modified.
- The mixed woodland scene used the editor viewport camera/lighting and neutral ground plane;
  runtime draw counts were measured at 1280×720 in Debug and no GPU-time/frame-time profiling
  was performed.
- Phase 11C validation notes Broadleaf as single-quad without an atlas; Phase 11D enables
  Broadleaf placeholder atlas metadata when a texture directory is supplied.

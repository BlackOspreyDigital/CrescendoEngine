# Grove Phase 11E.1 validation — landscape material-aware vegetation scattering

Date: 2026-12-30. Repository: Crescendo. This slice builds on
[Phase 11E](grove-phase11e-validation.md) and the existing
[Grove scatter authoring](grove-scatter.md). It adds a reusable surface sampling
interface, landscape material filters for scatter recipes, incremental paint
invalidation and Spectra authoring. Phase 11E.1 is left uncommitted for review.

## Landscape authoring audit

Turismo's landscape tiles are `landscape_terrain` entities backed by
`TerrainComponent` and `Heightfield`. The authoritative material data is:

- `Heightfield::surfaceWeights`: one `(grass, dirt)` weight pair per heightfield
  sample. `base` is the remainder, matching `material_surface.glsl`.
- The entity's base `Material` (albedo/BSDF) supplies the base layer appearance.
  In Steel Mile: Turismo the base material is dark asphalt; painted grass and
  dirt are the two authored overlays (`terrain_grass.ktx2` and
  `terrain_dirt.ktx2`).
- Turismo has 12 terrain tiles, each 200 × 200 m at 256 × 256 cells. The Garage
  Apron tile is entirely base/asphalt; the surrounding tiles contain painted
  grass, dirt and base blends.

The rendered blend semantics are `base = max(0, 1 - grass - dirt)`, then grass
and dirt, evaluated with the same triangle diagonal as the terrain mesh
(`a-b-c` / `b-d-c`). No texture colours, filenames or material slot indices are
inspected to decide whether vegetation is allowed.

## Surface sampling interface

[`include/crescendo/Surface.hpp`](../include/crescendo/Surface.hpp) exposes the
renderer-neutral API and `src/scene/Surface.cpp` implements heightfields and
scene queries:

- `SurfaceLayerIdOf(name)` hashes a canonical layer name with FNV-1a 64-bit.
  Built-in heightfield layers are the stable identifiers `base`, `grass` and
  `dirt`; arbitrary future layers use the same identifier mechanism.
- `SurfaceSample` carries validity, world position, world normal, local up
  vector, surface revision, layer count and up to eight `(id, weight)` pairs,
  with `Weight`, `HasLayer`, `BaseWeight` and `TotalWeight` helpers.
- `SurfaceQuery` carries a world-space sample point and an up hint. Heightfields
  project through their transform; future voxel/planetary providers can use the
  up vector for arbitrary local frames.
- `SurfaceSampler` is the abstract provider; `HeightfieldSurfaceSampler` wraps a
  heightfield and `SurfaceTransform` (translation, rotation, scale);
  `CompositeSurfaceSampler` composes providers and unions their layer names, so
  mixed heightfield/voxel/planet landscapes can be added without changing
  scatter or UI code.
- `Scene::SampleSurface`, `Scene::SurfaceLayerNames`,
  `Scene::HasSurfaceLayer` and `Scene::SurfaceRevision` expose scene queries to
  Grove and Spectra. `TerrainComponent::SurfaceRevision()` increments on every
  committed terrain change.

Heightfield samples interpolate weights with the render diagonal and emit the
three stable layers even when their weight is zero. That lets a missing allowed
layer be distinguished from a present layer with zero contribution.

## Scatter surface filters

`ScatterRecipe` gains an optional `ScatterSurfaceFilter surface`:

```json
"Surface": {
  "Enabled": true,
  "AllowedLayers": ["grass"],
  "ExcludedLayers": ["base"],
  "MinAllowedWeight": 0.5,
  "ExcludedThreshold": 0.05,
  "DensityFromWeight": 0.25,
  "EdgeClearance": 0.75
}
```

- `Enabled` — when false (the default) the recipe preserves its Phase 11D
  output and does not sample surface weights.
- `AllowedLayers` / `ExcludedLayers` — stable layer names. A layer cannot be
  both allowed and excluded. Empty allowed list means all non-excluded weight
  counts as allowed; empty excluded list imposes no exclusion.
- `MinAllowedWeight` — minimum allowed total weight in `[0, 1]`. Default `0.5`.
- `ExcludedThreshold` — maximum excluded total weight in `[0, 1]`. Default
  `0.05`.
- `DensityFromWeight` — `0` leaves density unchanged; `1` scales deterministic
  candidate acceptance linearly by allowed weight using an additional stable
  hash keyed by cell/index, preserving candidate identities.
- `EdgeClearance` — metres. A candidate is rejected if any of eight samples on
  the clearance ring is invalid, disallowed or below the allowed threshold.

Filtered recipes reject missing/invalid surface data safely: an invalid sample
increments `rejectedSurfaceMissing`; a listed allowed layer absent from the
sampled surface also counts as missing; both increment `rejectedSurface`.
Other counters are `rejectedSurfaceEdge` and `rejectedSurfaceDensity`.
`ValidateScatterRecipe` rejects duplicate/overlapping/empty layer names and
out-of-range thresholds. Filters are serialized only when non-default, so
existing recipes and scenes remain compatible.

The shared evaluator is also exposed as
`Grove::EvaluateScatterSurfaceFilter` for Spectra's eligibility overlay.

## Live painting and incremental updates

- `TerrainComponent::Commit` now compares old and new grids, computes the
  smallest changed sample rectangle, expands it by one grid cell for
  interpolating triangles, and marks only the covering scatter cells dirty.
  Layout changes and terrain tile origin moves still mark the old/new tile
  bounds. Successful commits increment `surfaceRevision`.
- `Vegetation::MarkScatterDirtyBounds` expands dirty bounds by each recipe's
  surface edge clearance so candidates outside the edited rectangle that depend
  on its boundary are refreshed. Existing spacing-neighbour expansion still
  runs.
- `RebuildScatter(scene, false, ...)` regenerates only dirty cells and spacing
  neighbours, preserves unaffected placements and all manual placements, and
  produces deterministic IDs/positions.
- Terrain commits bump the vegetation revision; pending async streaming results
  whose `baseRevision` no longer matches are discarded and recomputed from the
  new surface snapshot. `BuildScatterSnapshot` copies heightfields, surface
  weights, transforms and revisions for worker safety.
- `Scene::SyncGroveCollision` now matches placements by stable ID. Unchanged
  capsule bodies are retained; moved/removed/species-changed placements destroy
  and recreate only their own bodies.
- GPU-resident rendering keeps its existing stable-ID/signature dirty staging:
  unchanged placements reuse slots, changed placements upload one record, and
  removed placements retire safely after GPU completion.
- `EditorUI::ApplyTerrainChanges` invokes incremental `RebuildScatter(false)`
  and `SyncGroveCollision()` after terrain commits, so paint stroke release and
  terrain undo/redo update Grove without a full forest rebuild. While a brush is
  held, the terrain preview remains the existing draft preview; the incremental
  rebuild happens on the committed stroke release.

## Spectra integration

Scatter recipes now show a **Surface Filtering** section in
`Window → Grove Vegetation`:

- Actual scene landscape layer names (`base`, `grass`, `dirt`) with mutually
  exclusive **Allowed** / **Excluded** checkboxes.
- **Min Allowed Weight**, **Excluded Weight Threshold**,
  **Density From Layer Weight** and **Surface Edge Clearance (m)** controls.
- **Missing allowed layer** and unused excluded-layer diagnostics with wrapped
  warning text.
- **Surface Eligibility Overlay** toggle, drawing green allowed, red disallowed
  and amber edge/missing sample points in the viewport for the selected recipe.
- Scatter statistics show total surface rejects broken down by missing, edge
  and density.

## Turismo validation variant

The production project was not modified. A disposable copy with its own startup
scene was created at `build/phase11e1-turismo` with
`SteelMile_Turismo_Surface.json` during validation and removed afterwards. The
variant adds the same surface filter to all 15 existing Turismo tree, bush and
grass recipes:

```json
"Surface": {
  "Enabled": true,
  "AllowedLayers": ["grass"],
  "ExcludedLayers": ["base"],
  "MinAllowedWeight": 0.5,
  "ExcludedThreshold": 0.05,
  "DensityFromWeight": 0.25,
  "EdgeClearance": 0.75
}
```

It uses the project's actual six species (`pine`, `birch`, `maple`, `broadleaf`,
`bush`, `grass`) and the existing road-edge, sightline and infrastructure
exclusions. The production `SteelMileTurismo` directory was only read.

### Release validation results

Environment: Release tree `build/phase11-release`, RTX 3060, 800×450 native
window, 1600×900 evidence captures. All generated placements were checked by
re-sampling `Scene::SampleSurface` and re-evaluating the recipe filter and edge
ring.

| Scenario | Placements | Eligible | Cells rebuilt | Surface rejects | Time |
| --- | ---: | ---: | ---: | ---: | ---: |
| Initial filtered Turismo blend (15 recipes) | 2,494 | 2,494 | 2,340 / 2,340 | 47,301 (edge 2,042, density 26) | 1,751 ms |
| Entirely asphalt (all tiles) | 0 | 0 | 2,340 / 2,340 | 197,442 | 52 ms |
| Entirely grass (all tiles) | 5,036 | 5,036 | 2,340 / 2,340 | 878 (edge 878) | 2,218 ms |
| Restored blended Turismo | 2,494 | 2,494 | 2,340 / 2,340 | 47,301 | 1,759 ms |
| South tile asphalt only (11 other tiles unchanged) | 2,233 | 2,233 | 594 / 2,340 | 22,038 | 223 ms |
| South tile grass islands (3 painted islands) | 2,266 | 2,266 | 594 / 2,340 | 21,460 | 229 ms |
| Asphalt clears one island | 2,262 | 2,262 | 249 / 2,340 | 7,273 | 58 ms |
| Repaint grass restores island deterministically | 2,266 | 2,266 | 249 / 2,340 | 7,079 | 60 ms |
| Redo asphalt clear deterministically | 2,262 | 2,262 | 249 / 2,340 | 7,273 | 58 ms |
| Asphalt path through South-tile forest | 2,478 | 2,478 | 276 / 2,340 | 2,713 | 130 ms |
| Undo path restores original placements | 2,494 | 2,494 | 276 / 2,340 | 2,107 | 128 ms |

Notes:

- Restored blended, repainted islands, redo clearing and path undo matched the
  earlier placement vectors byte-for-byte (`id`, species, variant, position,
  yaw, scale, owner, wind phase).
- The full-scene rebuilds show the cost of the existing CPU spacing pass; live
  paint edits touched only the affected 249–594 cells rather than all 2,340.
- Grove vegetation serialization round-trip produced the same 15 filtered
  recipes and 2,494 placements.

### High-speed streaming

At 300 km/h with async streaming (`LoadRadius 110`, `UnloadRadius 135`,
`MaxResidentCells 64`), 80 simulated frames over a grass-covered West tile
reported update-call p50 `0.0006 ms` / p95 `2.51 ms`, 16 loaded frames, 30
unloaded frames, 64 resident cells and 138 resident instances; all 138
instances were surface eligible. A material change while a job was pending
discarded the stale result and published the new surface state.

### Legacy and GPU-resident rendering

With the filtered Turismo variant restored:

- Legacy path: 487 visible instances, 15 color draw calls, 46,752 visible upload
  bytes (487 × 96 B), shadow 0 in this camera pose.
- GPU-resident path: active without fallback, 487 resident records in a 60,000
  capacity pool, 54,544 bytes uploaded on the first resident frame
  (487 × 112 B), **0** resident bytes on steady frames, 3,896 selection bytes
  on steady frames, same 487 visible instances and 15 draw calls, GPU timing
  available (`gpuTotalMs 0.368` in the final sample).

## Evidence screenshots

| Asphalt with no vegetation | Painted grass islands |
| --- | --- |
| ![Asphalt with no vegetation](images/grove/phase11e1/01-asphalt-no-vegetation.png) | ![Painted grass islands](images/grove/phase11e1/02-painted-grass-islands.png) |

| Asphalt clears an island | Repainted grass restores it |
| --- | --- |
| ![Asphalt clears island](images/grove/phase11e1/03-asphalt-cleared-island.png) | ![Repainted grass restored](images/grove/phase11e1/04-repainted-grass-restored.png) |

| Asphalt path through forest | Turismo integration |
| --- | --- |
| ![Asphalt path through forest](images/grove/phase11e1/05-asphalt-path-through-forest.png) | ![Turismo integration](images/grove/phase11e1/09-turismo-landscape-integration.png) |

| Surface Filtering inspector | Eligibility overlay |
| --- | --- |
| ![Surface Filtering inspector](images/grove/phase11e1/06-surface-filtering-inspector.png) | ![Eligibility overlay](images/grove/phase11e1/07-surface-eligibility-overlay.png) |

| Missing-layer diagnostics |
| --- |
| ![Missing-layer diagnostics](images/grove/phase11e1/08-missing-layer-diagnostics.png) |

## Automated tests and validation

New tests in `tests/grove_surface_scatter_test.cpp`:

- heightfield sampling against the render diagonal, normalized weights, base
  contribution, revision propagation and stable layer names;
- rotated/scaled `HeightfieldSurfaceSampler` and `CompositeSurfaceSampler`;
- grass-only/asphalt rejection, asphalt-only zero placement, all-grass parity
  with unfiltered output, missing allowed layer and no-landscape rejection;
- deterministic layer-weight density modulation (candidate IDs preserved) and
  edge clearance distance;
- incremental paint dirty bounds, asphalt clearing, deterministic repaint,
  undo/redo snapshots, manual placement preservation, terrain tile origin
  moves and stale async streaming invalidation;
- filter validation rejects overlapping/duplicate layers and out-of-range
  thresholds.

`tests/grove_render_test.cpp` adds a surface-filter scene serialization
round-trip. `tests/installed_sdk_test.cmake` installs `Surface.hpp` and compiles
consumer probes for `ScatterSurfaceFilter`, `SurfaceSample`,
`SurfaceLayerIdOf`, `EvaluateScatterSurfaceFilter` and `SurfaceTransform`.

Results after the final edits:

- Debug full suite: **26/26 passed**.
- Release full suite: **26/26 passed**.
- Installed SDK regression: passed in both Debug and Release.
- Debug Vulkan validation with synchronization validation enabled: grove render
  test and Turismo Phase 11E.1 render harness produced **0** VUID / Validation
  Error / SYNC-HAZARD messages.
- Debug and Release `crescendo_grove_surface_scatter_test`,
  `crescendo_grove_scatter_test`, `crescendo_grove_collision_test`,
  `crescendo_grove_render_test` passed.

## Limitations and next steps

- Only heightfield terrain is implemented as a surface provider; the
  `SurfaceSampler`/`CompositeSurfaceSampler` contract carries an arbitrary up
  vector for future voxel and planetary surfaces. `TerrainComponent::Commit`
  still constrains terrain entities to zero rotation and unit scale; the
  sampler itself supports rigid/scale transforms.
- Landscape layer names remain the existing `base`/`grass`/`dirt` authoring
  layers. Arbitrary named landscape layers would require extending
  `Heightfield` serialization and painting UI.
- Edge clearance uses an eight-direction ring at the configured radius rather
  than a distance field; very large clearance values on thin islands can reject
  all candidates.
- Brush strokes update Grove on the committed stroke release (and on
  undo/redo) rather than per dab during the drag; the terrain preview remains
  the existing live draft preview.
- The disposable Turismo variant was staged under `build/phase11e1-turismo` and
  cleaned up after validation; it is not committed, and the recipe configuration
  above documents how to recreate it. Production Turismo assets are unchanged.
- Branch sculpting, voxel modernization, Hi-Z occlusion and Phase 11F are out of
  scope and not started.

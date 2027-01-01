# Grove Phase 13C validation — planetary scatter streaming and Grove provider integration

Date: 2027-01-01. Repository: Crescendo. Phase 13C connects the deterministic
planet scatter cell generator to a camera-driven streaming provider and adds
an external provider placement contract to `Grove::Vegetation`, allowing
streamed planetary vegetation cells to coexist with manual placements and
terrain scatter recipes.

## 1. Implemented pieces

### Grove provider placement ingestion

`include/crescendo/GroveVegetation.hpp` and `src/core/GroveVegetation.cpp`
add:

- `ReplaceProviderPlacements(providerId, placements, error)`: atomically
  replaces one provider's generated placements after validating placement
  fields, species/variant existence, unique IDs, non-empty owner and the
  global `MaxGrovePlacements` limit;
- `RemoveProviderPlacements(providerId, error)`;
- `ProviderPlacementCount(providerId)`.

Behavior:

- provider placements are kept separately in `providerPlacements_` and merged
  into `placements_` as manual + provider + recipe-generated order;
- `RebuildScatter` preserves provider-owned placements across terrain recipe
  rebuilds and dirty-cell invalidation;
- provider placements are not mistaken for manual placements, use non-empty
  owners, and are skipped by manual placement serialization;
- `Vegetation::Clear` clears provider registrations;
- `ReplaceProviderPlacements` removes old provider IDs before inserting the
  new set, so teleport/eviction updates leave no stale cells.

### Planet Grove scatter streamer

New API in `include/crescendo/PlanetGrove.hpp` / `src/scene/PlanetGrove.cpp`:

- `PlanetGroveCellOrder`: deterministic key ordering for planet scatter cells.
- `PlanetGroveScatterStreamingSettings`:
  `loadRadius`, `unloadRadius`, `maxResidentCells`, `maxResidentInstances`.
- `PlanetGroveScatterStreamingStats`:
  `residentCells`, `loadedCells`, `unloadedCells`, `generatedCells`,
  `skippedCells`, `placements` and `serial`.
- `PlanetGroveScatterStreamer`:
  - derives the scatter cell level from recipe `cellSize` and streams
    cube-sphere cells around a camera world position using a bounded
    cube-face BFS over `PlanetChunkHierarchy::Neighbors`;
  - applies load/unload hysteresis, resident cell and resident instance
    budgets, and deterministic nearest-first cell ordering;
  - generates each cell via `GeneratePlanetGroveCell` (biome surface layers,
    surface filter, slope/height, spacing) and caches placements per cell;
  - flattens placements in stable cell-key order;
  - exposes `SetReferenceFrame`, `SetRecipe`, `SetStreamingSettings`,
    `Update`, `Invalidate`, `Clear` and `SyncToVegetation`;
  - `SyncToVegetation` calls `ReplaceProviderPlacements(recipe.id, ...)`,
    making Grove selection/renderer/collision consume the streamed planet
    placements without touching terrain scatter recipes.

## 2. Automated validation

`tests/planet_grove_test.cpp` adds streaming/provider coverage:

- initial camera update loads cells and placements and exact load/generation
  statistics;
- every streamed placement carries the planet ID and a resident cell region
  hash;
- `SyncToVegetation` exposes the placements through the Grove provider API;
- a repeat camera update reuses cached cells without regenerating/resident
  churn;
- `Vegetation::RebuildScatter` preserves provider-owned planet placements;
- moving to the opposite side of the planet replaces old cells, reports
  unloads and removes stale placement IDs after sync;
- `Clear` plus sync removes all provider placements from Grove.

Existing Grove surface scatter, collision, resident, renderer, Hi-Z parity
and all prior planet tests continue to pass.

## 3. Full validation

- Full Debug suite: **37/37 passed**, including installed SDK.
- Full Release suite (`CRESCENDO_BUILD_GPU_TESTS=OFF`): **30/30 passed**,
  including installed SDK.
- `crescendo_planet_grove_test`, `crescendo_grove_render_test`,
  `crescendo_grove_hiz_parity_test`, `crescendo_grove_collision_test` and all
  prior planet/Grove/engine tests: passed.
- `crescendo_planet_preview_test` visual fixture: passed.
- `git diff --check`: clean.

## 4. Limitations and deferred work

- Planet scatter cell generation in `PlanetGroveScatterStreamer::Update` is
  synchronous on the caller/render thread; asynchronous generation and
  cancellation tied to `PlanetChunkStreamer` residency notifications remain
  future work.
- BFS cell lookup uses cell-center distance plus cube-face neighbors, not
  exact mesh/region bounds; budget selection admits whole cells only.
- Planetary tangent wind transform, planetary impostor billboard orientation,
  dynamic shared GPU output-slot compaction across region ranges and EditorUI
  planetary scatter authoring remain deferred Phase 13 work.
- Provider placements are runtime-generated state and are intentionally not
  serialized; the owning streamer/provider configuration must be rebuilt on
  load.

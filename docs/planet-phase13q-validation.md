# Planet Phase 13Q validation — runtime multi-planet Grove scatter orchestration

Date: 2027-01-01. Repository: Crescendo. Phase 13Q wires the Phase 13N
multi-planet Grove scatter coordinator into Engine/EditorUI and persists
per-planet scatter configuration in scene schema v7.

## 1. Implemented pieces

### Per-planet scatter configuration

`modules/voxel/VoxelPlanetComponent` adds:

- `planetScatterEnabled`;
- `planetScatterRecipe` (id resolved against
  `Scene::vegetation.ScatterRecipes()`);
- `planetScatterStreaming` (`PlanetGroveScatterStreamingSettings`).

`PlanetSceneSerializer` persists these as `Planet.Scatter` with load/unload
radii, resident cell/instance budgets, async worker/pending-job limits and
optional terrain-residency gating. `PlanetSchemaVersion` is **7** with
backward-compatible defaults for older scenes.

### Engine orchestration

`src/core/Engine.cpp` owns a private `PlanetScatterRuntime` containing a
`PlanetGroveScatterCoordinator` and per-planet configuration signatures:

- reconciles planet entities each update against scene vegetation recipes;
- rebuilds a planet's coordinator entry only when its serialized component /
  frame configuration changes;
- removes stale/disabled/missing-recipe planets and strips their provider
  placements from `Scene::vegetation`;
- updates all planet streamers at the camera position and syncs providers to
  vegetation;
- coordinator provider sync now hashes placement content and skips unchanged
  provider replacement, avoiding per-frame Grove vegetation revision churn;
- clears planet providers when vegetation is disabled.

### EditorUI

`DrawPlanetScatterInspector` adds planet scatter enable, recipe selection,
load/unload radii, resident cell/instance budgets, async worker/pending controls
and terrain-gating toggle; `EditorUI` calls it with the scene's current Grove
scatter recipes.

## 2. Automated validation

- `tests/planet_grove_test.cpp`: coordinator sync skip leaves
  `Grove::Vegetation::Revision()` unchanged when placements are unchanged.
- `tests/planet_contract_test.cpp`: all `Planet.Scatter` fields round-trip
  through schema v7; legacy schema without `Scatter` remains valid.
- `tests/editor_ui_validation_test.cpp`: planet scatter inspector renders in
  the headless planet inspector test with an enabled async recipe.
- `tests/engine_lifecycle_test.cpp`: real Engine update creates a planet
  scatter provider through the scene recipe, remains revision-stable across an
  unchanged frame, and removes the provider when the planet entity is deleted.

## 3. Full validation

### Debug

Command: `cmake --build build -j$(nproc) && ctest --test-dir build --output-on-failure`

Result: **37/37 tests passed**, including all GPU/integration tests and the
installed SDK test.

### Release

Command:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DCRESCENDO_BUILD_GPU_TESTS=OFF
cmake --build build-release -j$(nproc)
ctest --test-dir build-release --output-on-failure
```

Result: **30/30 tests passed**, including the installed SDK test.

### Notes

- Phase 13Q changes are intentionally left uncommitted for review.

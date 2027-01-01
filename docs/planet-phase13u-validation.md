# Planet Phase 13U validation — multi-recipe planet Grove scatter layers

Date: 2027-01-01. Repository: Crescendo. Phase 13U lets one planet host multiple
Grove scatter recipe layers (for example canopy, understory and rocks), each
with independent streaming settings, deterministic provider ownership,
terrain-residency gating and diagnostics.

## 1. Implemented pieces

### Coordinator layer API

`PlanetGroveScatterCoordinator` now stores a recipe-keyed layer map per planet:

- `AddPlanet` keeps its single-planet duplicate-rejection contract;
- `AddPlanetLayer` adds or replaces one recipe layer while keeping sibling
  layers intact;
- `RemovePlanetLayer` removes one provider/layer without disturbing siblings;
- `PlanetLayerCount`, `HasPlanetLayer`, `FindPlanetLayer` inspect layers;
- `RemovePlanet`, `Update`, `ApplyTerrainResidencyEvent`,
  `ReplaceTerrainResidency`, `SyncToVegetation`, `Invalidate`, `Clear`,
  `Shutdown` and `Pending` operate across every layer;
- terrain residency events and priming snapshots reach every gated layer on
  the planet.

### Engine orchestration and diagnostics

- `VoxelPlanetComponent` stores `std::vector<PlanetGroveScatterLayer>` instead
  of one recipe/streaming pair.
- Each layer carries its own runtime provider id, placement count, stats and
  error; planet-level diagnostics aggregate active providers, placements and
  counters.
- Engine reconciles the full layer set whenever the serialized planet changes,
  adds valid layers, records per-layer missing-recipe/setup errors, primes
  terrain-gated layers from renderer residency snapshots and removes stale
  providers.
- EditorUI renders add/remove layer controls, per-layer recipe selection,
  streaming settings and per-layer diagnostics.

### Persistence and validation

- `PlanetSchemaVersion` is bumped to **9**.
- `Planet.Scatter` writes a `Layers` array with each layer's enabled flag,
  recipe and streaming settings.
- Schema v7/v8 single-scatter records are migrated on read into one layer; empty
  disabled legacy records do not add a blank layer.
- Component validation checks every enabled layer: non-empty recipe, no
  duplicate enabled recipe ids, valid radii/budgets/worker/pending ranges.

## 2. Automated validation

- `tests/planet_grove_test.cpp`:
  - adding two recipe layers to one planet with distinct deterministic providers;
  - syncing both providers into one vegetation without collisions;
  - unchanged layer sync preserving vegetation revision;
  - removing one layer preserving the sibling provider and removing the planet
    clearing all providers.
- `tests/engine_lifecycle_test.cpp`:
  - Engine creates two per-recipe providers for one planet;
  - per-layer diagnostics become active with independent placements;
  - removing a layer removes its stale provider while preserving the remaining
    recipe provider.
- `tests/planet_contract_test.cpp`:
  - schema v9 round-trip for multiple layers with independent settings;
  - schema v8 single-scatter migration into one layer;
  - validation rejects empty, inverted-radius and duplicate enabled recipes.
- `tests/editor_ui_validation_test.cpp`: headless scatter layer inspector
  renders multiple layer sections and diagnostics.
- `tests/installed_sdk_test.cmake`: compiles/uses new coordinator layer queries.

## 3. Full validation

### Debug

Command: `cmake --build build -j$(nproc) && ctest --test-dir build --output-on-failure`

Result: **37/37 tests passed**, including GPU/integration tests and installed
SDK test.

### Release

Command:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DCRESCENDO_BUILD_GPU_TESTS=OFF
cmake --build build-release -j$(nproc)
ctest --test-dir build-release --output-on-failure
```

Result: **30/30 tests passed**, including the installed SDK test.

### Notes

- Phase 13U changes are intentionally left uncommitted for review.

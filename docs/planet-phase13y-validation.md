# Planet Phase 13Y validation — incremental scatter layer reconciliation

Date: 2027-01-01. Repository: Crescendo. Phase 13Y improves manual authoring
responsiveness by reconciling Engine-owned planet scatter layers individually
instead of tearing down and recreating every layer whenever any planet field
changes.

## 1. Implemented pieces

`Engine::UpdatePlanetScatterRuntime` now tracks:

- a planet base signature covering the planet definition (density/biome inputs)
  and entity reference frame;
- per-recipe layer signatures covering enabled state, recipe id and per-layer
  streaming settings;
- per-planet errors for missing recipes or setup failures.

Reconciliation behavior:

- changing planet definition or reference frame removes and rebuilds that
  planet's scatter layers;
- changing one layer only calls `AddPlanetLayer` for that recipe, preserving
  sibling streamers and their provider placements;
- removing/disabling a layer removes only its provider via
  `RemovePlanetLayer`;
- missing recipes remove stale layer providers and publish per-layer errors;
- unchanged layers no longer trigger provider removal/recreation while
  adjusting another layer;
- terrain-gated planets are re-primed from the renderer residency snapshot when
  layers are added/rebuilt;
- inactive planets are fully removed from the coordinator and tracked state.

Coordinator layer replacement itself preserves sibling layer streamers, covered
by the new replacement assertion in `planet_grove_test`.

## 2. Automated validation

- `tests/planet_grove_test.cpp`: replacing one recipe layer leaves the sibling
  layer's streamer pointer and provider ownership intact.
- `tests/engine_lifecycle_test.cpp`: editing one scatter layer's resident-cell
  budget updates the planet while preserving both active recipe layers and
  their providers; existing add/remove missing-recipe coverage continues to
  pass.
- Full Debug/Release suites and installed SDK test pass.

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

- Phase 13Y changes are intentionally left uncommitted for review.
- This is the planned stopping point for the Phase 13 engine work; manual
  planet/Grove authoring and testing can proceed from the refreshed project SDK.

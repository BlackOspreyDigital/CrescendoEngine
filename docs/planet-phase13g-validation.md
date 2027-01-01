# Planet Phase 13G validation — authored biome settings and schema v3 persistence

Date: 2027-01-01. Repository: Crescendo. Phase 13G makes the lowland/rock/
highland biome classification controls authorable and persistent while keeping
existing planet scenes backward compatible and preserving default weights.

## 1. Implemented pieces

### Authored biome contract

`include/crescendo/Planet.hpp` adds `PlanetBiomeSettings` to
`PlanetDefinition` with validated controls:

- `rockSlopeStart`, `rockSlopeEnd`, `rockNoiseInfluence`,
  `rockHighlandReduction`;
- `highlandAltitudeStart`, `highlandAltitudeEnd`,
  `highlandNoiseInfluence`.

Defaults reproduce the previous procedural constants exactly:
`0.24/0.60/0.30/0.55` for rock and `0.56/0.86/0.16` for highland.

`src/scene/Planet.cpp` validates finite ranges and increasing thresholds.
`src/scene/PlanetBiome.cpp` consumes the authored settings when computing
normalized biome weights, leaving terrain geometry, samples and layer names
unchanged.

`src/scene/PlanetSurface.cpp` includes all biome settings in
`PlanetSurfaceRevision`, so authored biome changes invalidate biome/Grove
surface-filter caches.

### Schema v3 persistence

`PlanetSchemaVersion` is now `3`.

`src/IO/PlanetSceneSerializer.cpp`:

- writes a `Biome` object with all seven authored controls;
- deserializes optional `Biome` fields, defaulting missing values to the
  legacy behavior;
- rejects non-object biome records and invalid authored ranges through
  `PlanetDefinition::Validate`;
- continues accepting schema versions 1 and 2 without biome records.

## 2. Automated validation

- `tests/planet_biome_test.cpp` adds coverage that forced authored highland
  thresholds promote highland weights without changing surface position,
  update the surface revision, and that invalid biome ranges fail definition
  validation and sampling.
- `tests/planet_contract_test.cpp` round-trips non-default biome settings
  through scene serialization, rejects invalid biome values/shapes, and keeps
  legacy schema records without `Biome` valid.
- `tests/installed_sdk_test.cmake` validates `PlanetBiomeSettings` through the
  installed public `Planet.hpp` header.

## 3. Full validation

### Debug

Command: `cmake --build build -j$(nproc) && ctest --test-dir build --output-on-failure`

Result: **37/37 tests passed**, including `crescendo_planet_biome_test`,
`crescendo_planet_contract_test`, all GPU tests and the installed SDK test.

### Release

Command:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DCRESCENDO_BUILD_GPU_TESTS=OFF
cmake --build build-release -j$(nproc)
ctest --test-dir build-release --output-on-failure
```

Result: **30/30 tests passed**, including the installed SDK test.

### Notes

- No renderer/Vulkan paths changed in Phase 13G; GPU tests were exercised in
  the Debug configuration.
- `git diff --check` was run after final documentation edits.
- Phase 13G changes are intentionally left uncommitted for review.

# Planet Phase 13P validation — richer streaming LOD policy

Date: 2027-01-01. Repository: Crescendo. Phase 13P extends the deterministic
planet chunk LOD selector with bias, screen-space pixel budgeting and a
distance cutoff, and persists the new selection policy in scene schema v6.

## 1. Implemented pieces

### Selection policy

`include/crescendo/PlanetChunk.hpp` and `src/scene/PlanetChunk.cpp` extend
`PlanetChunkSelectionSettings`:

- `lodBias` — exponent in `[-4, 4]`; positive values lower the split threshold
  and refine, negative values raise it and coarsen;
- `targetPixelSize`, `viewportHeight`, `verticalFovDegrees` — when pixel target,
  viewport height and valid FOV are positive, the angular split threshold is
  replaced by the score threshold corresponding to `targetPixelSize` pixels:
  `targetPixelSize * tan(verticalFov / 2) / viewportHeight`;
- `maxViewDistance` — optional planet-local nearest-distance cutoff; roots and
  carried detail beyond the cutoff are omitted; 0 disables the cutoff;
- existing hysteresis is clamped to `[0, 1]` and applied to the resolved base
  threshold.

`PlanetChunkStreamer`'s selection clamp normalizes the new fields and rejects
non-finite values.

### Persistence and editor

- `PlanetSchemaVersion` is bumped to **6**;
- `PlanetSceneSerializer` persists `SelectionLodBias`, `TargetPixelSize`,
  `ViewportHeight`, `VerticalFovDegrees` and `MaxViewDistance` inside
  `Planet.Streaming`, with backward-compatible defaults for older scenes;
- `EditorUI` planet streaming section exposes sliders/input for the new policy
  fields and documents the 0-disables cutoff behavior.

## 2. Automated validation

`tests/planet_chunk_test.cpp` adds `CheckLodPolicy`:

- positive bias selects strictly more detail than neutral and negative bias
  selects strictly less;
- pixel target refinement refines despite a huge angular threshold, and a
  smaller target pixel size selects strictly more detail;
- max view distance culls far-side roots while retaining the near-side root
  and 0 selects all roots.

`tests/planet_contract_test.cpp` asserts all new selection fields round-trip
through scene schema v6. `tests/installed_sdk_test.cmake` compiles/uses the new
public fields in the installed SDK probe.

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

- Phase 13P changes are intentionally left uncommitted for review.

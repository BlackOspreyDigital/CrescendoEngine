# Planet Phase 13R validation — runtime scatter bridge, diagnostics and live LOD

Date: 2027-01-01. Repository: Crescendo. Phase 13R completes the runtime bridge
between renderer planet terrain streaming, the multi-planet Grove scatter
coordinator, live renderer viewport/FOV LOD policy and EditorUI diagnostics.

## 1. Implemented pieces

### Terrain residency bridge

- `IRenderer` adds `SetPlanetChunkResidencyCallback` and
  `GetPlanetChunkResidencySnapshot`.
- `RenderingServer` installs one callback on every created planet
  `PlanetChunkStreamer`, forwards residency events to the registered consumer,
  and returns the current resident surface chunk set plus stream revision for
  initial priming.
- `Engine::Initialize` registers a callback that forwards events into the
  Engine-owned `PlanetGroveScatterCoordinator`.
- When a terrain-gated planet is added to the coordinator, Engine primes it
  from `GetPlanetChunkResidencySnapshot`; subsequent renderer Loaded/Evicted
  events update coordinator terrain residency through
  `ApplyTerrainResidencyEvent`.
- The coordinator forwards terrain events only to planets with terrain gating
  enabled, avoiding scatter churn for ungated planets.
- Engine resets the coordinator in project reset and shutdown, while the
  renderer callback uses an Engine-lifetime capture that safely ignores events
  when no runtime exists.

### Live renderer LOD policy

- `ResolvePlanetChunkSelectionPolicy(selection, viewportHeight, fov)` applies
  live renderer viewport height and camera vertical FOV when screen-space pixel
  budgeting (`targetPixelSize > 0`) is active. Invalid live values preserve the
  authored fallback values; non-pixel policies are unchanged.
- `RenderingServer` calls this resolver with `targets.extent.height` and
  `camera.fov` before `PlanetChunkStreamer::SetSelectionSettings`.

### Scatter diagnostics UI and live biome validation

- `VoxelPlanetComponent` adds runtime-only diagnostics fields:
  active state, provider id, provider placement count,
  `PlanetGroveScatterStreamingStats` and last error. They are not serialized.
- `Engine` refreshes diagnostics after each scatter update/sync, including
  missing-recipe/setup errors.
- `EditorInspectors::DrawPlanetScatterInspector` displays active/provider
  placements, active/loaded/unloaded cells, placements, pending jobs,
  generated/skipped/discarded/cancelled counts, terrain gating state/resident
  terrain/evicted cells/ignored events and the last error.
- `DrawPlanetBiomeAssetInspector` reports live planet validation status and the
  bound asset content hash.

## 2. Automated validation

- `tests/planet_chunk_test.cpp`: live policy override/fallback/non-pixel
  no-mutation checks, plus a bounded 24-frame moving-camera pixel-budget
  selection benchmark.
  - Result on this machine: `[planet-lod] frames=24 chunks=3024
    avgChunks=126 selectionMicros=230237`.
- `tests/engine_lifecycle_test.cpp`:
  - publishes scatter diagnostics (provider id, placements, resident cells);
  - enables terrain gating and verifies scatter waits with zero placements;
  - drives real Engine/RenderingServer frames until terrain chunks are resident;
  - verifies residency events unlock gated scatter placements and diagnostics;
  - verifies missing-recipe errors surface in diagnostics and remove provider
    placements.
- `tests/editor_ui_validation_test.cpp`: renders planet scatter diagnostics
  and live biome validation in the headless inspector path.
- `tests/installed_sdk_test.cmake`: compiles and calls the new public LOD
  policy resolver.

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

Result: **30/30 tests passed**, including installed SDK test.

### Notes

- Phase 13R changes are intentionally left uncommitted for review.

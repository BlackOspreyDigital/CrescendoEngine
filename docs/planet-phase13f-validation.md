# Grove Phase 13F validation — terrain residency bridge for planetary scatter streaming

Date: 2027-01-01. Repository: Crescendo. Phase 13F connects the planetary
Grove scatter streamer to `PlanetChunkStreamer` surface-chunk residency
notifications so vegetation cells are gated by, and evicted alongside, their
supporting terrain regions.

## 1. Implemented pieces

### Residency-gated scatter API

`include/crescendo/PlanetGrove.hpp` and `src/scene/PlanetGrove.cpp` add:

- `SetTerrainResidencyGating(bool enabled)` / `TerrainResidencyGatingEnabled()`;
  disabled by default so existing scatter behavior is unchanged;
- `ApplyTerrainResidencyEvent(const PlanetChunkResidencyEvent&)` accepting
  `Loaded`/`Evicted` notifications from `PlanetChunkStreamer`;
- `ReplaceTerrainResidency(keys, streamRevision)` for priming from
  `PlanetChunkStreamer::ResidentKeys()`/`Stats().revision`;
- `ResidentTerrainChunks()`.

`PlanetGroveScatterStreamingStats` adds `terrainGating`,
`terrainResidentChunks`, `terrainEvictedCells` and `terrainIgnoredEvents`.

### Gating and revision semantics

- Only radial-band-0 surface terrain chunks matching the planet are tracked.
- A scatter cell is resident/allowed only when its cube-face/UV center is
  covered by at least one tracked resident terrain chunk.
- A newer `streamRevision` replaces the tracked terrain set before applying
  the event; older stream or per-key chunk revisions are ignored and counted.
- `Evicted` and `ReplaceTerrainResidency` prune uncovered cached cells
  immediately, rebuild provider placements and update stats/serial.
- Async streaming cancels queued uncovered jobs, drops completed uncovered
  results, reports `cancelledJobs`/`discardedStaleResults`, and rejects
  in-flight results through the normal wanted-cell filtering on later updates.
- `Shutdown()` clears tracked terrain residency; `Invalidate()`/`Clear()`
  retain terrain residency while resetting scatter caches.

`PlanetChunkStreamer` callbacks remain safe to forward directly:
`gatedStreamer.ApplyTerrainResidencyEvent(event)` performs only owner-thread
state changes and does not re-enter the chunk streamer.

## 2. Automated validation

`tests/planet_grove_test.cpp` adds `CheckPlanetGroveTerrainResidency`:
- gating enabled without terrain produces no resident cells or placements;
- a `Loaded` surface chunk allows deterministic scatter generation and provider
  sync;
- stale stream-revision loads, stale chunk-revision evictions and stale
  `ReplaceTerrainResidency` revisions are ignored and counted;
- `Evicted` prunes cells/placements immediately and clears Grove provider
  placements after sync;
- reloaded terrain reproduces identical placement identities;
- async eviction cancels/rejects pending work with no stale cells or placements;
- an actual `PlanetChunkStreamer` callback drives scatter generation, and
  `PlanetChunkStreamer::Invalidate()` evicts all scatter cells/placements.

`tests/installed_sdk_test.cmake` now constructs the public
`PlanetGroveScatterStreamer`, toggles residency gating, applies a residency
event, calls `ReplaceTerrainResidency` and verifies clean shutdown.

## 3. Full validation

### Debug

Command: `cmake --build build -j$(nproc) && ctest --test-dir build --output-on-failure`

Result: **37/37 tests passed**, including `crescendo_planet_grove_test`
(5 consecutive standalone runs also passed), `crescendo_planet_streaming_test`,
all GPU tests and `crescendo_installed_sdk_test`.

### Release

Command:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DCRESCENDO_BUILD_GPU_TESTS=OFF
cmake --build build-release -j$(nproc)
ctest --test-dir build-release --output-on-failure
```

Result: **30/30 tests passed**, including the installed SDK test.

### Notes

- No renderer/Vulkan paths changed in Phase 13F; GPU tests were exercised in
  the Debug configuration.
- `git diff --check` was run after final documentation edits.
- Phase 13F changes are intentionally left uncommitted for review.

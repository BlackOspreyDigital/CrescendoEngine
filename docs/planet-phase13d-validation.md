# Grove Phase 13D validation — bounded async planetary scatter streaming

Date: 2027-01-01. Repository: Crescendo. Phase 13D removes the caller-thread
cell generation bottleneck from `PlanetGroveScatterStreamer` while preserving
the Phase 13C synchronous default, deterministic selection output, Grove
provider placement ownership, and lifecycle safety.

## 1. Implemented pieces

### Async streaming contract

`include/crescendo/PlanetGrove.hpp` extends
`PlanetGroveScatterStreamingSettings` with:

- `async` (default `false`, preserving Phase 13C synchronous behavior);
- `workerThreads` (clamped to 1–4, default 1);
- `maxPendingJobs` (clamped to 1–64, default 8).

`PlanetGroveScatterStreamingStats` adds `async`, `pendingJobs`,
`discardedStaleResults` and `cancelledJobs`.

`PlanetGroveScatterStreamer` adds:

- `Shutdown()` — idempotently stops and joins planet-owned workers, clears
  queued/completed work, resident cells and exposed placements;
- `Pending()` — true while queued, active or unconsumed completed work exists;
- deleted copy operations and a destructor that calls `Shutdown()`.

### Bounded worker and rejection behavior

`src/scene/PlanetGrove.cpp` implements a stream-owned bounded worker pool.
Jobs carry immutable snapshots of the planet definition, reference frame,
recipe and variant count, so recipe/frame changes cannot race in-flight
generation.

On each async `Update`:

1. Pending queued jobs that are no longer wanted by the current camera center
   and load/unload radius are cancelled and counted.
2. Completed cells are consumed on the caller thread. Results with a stale
   epoch, outside the current wanted cell set, or duplicating an already cached
   cell are rejected and counted as discarded stale results.
3. Resident cell selection runs deterministically in the same nearest-first
   order and under the same `maxResidentCells`/`maxResidentInstances` budgets
   as the synchronous path.
4. Missing wanted cells are enqueued nearest-first, bounded by
   `maxPendingJobs`; queued/active/completed work is included in the pending
   count reported by `Stats()` and `Pending()`.
5. `Invalidate` (also used by `Clear`, `SetRecipe`, `SetReferenceFrame` and
   frame changes) advances the job epoch, clears cached cells/placements and
   drops queued/completed work; in-flight workers remain safe and their old
   epoch results are rejected when consumed.

The Grove provider placement contract is unchanged: `SyncToVegetation` still
replaces only this streamer's provider placements and preserves manual or
terrain-scatter placements in `Grove::Vegetation`.

## 2. Automated validation

`tests/planet_grove_test.cpp` adds `CheckPlanetGroveAsyncStreaming` coverage:

- opt-in async update queues bounded pending work (`pendingJobs <= 3` with
  `maxPendingJobs = 3`, two workers) and reports `Pending()`;
- pumping updates until settled produces resident cells and placements
  identical to a synchronous streamer at the same camera pose, including
  placement IDs, planet/region IDs, positions and orientation `up` vectors;
- repeat async updates reuse cached cells and do not regenerate placements;
- changing to the opposite side of the planet while prior work is pending
  cancels/discards stale results, settles to the synchronous opposite-side
  residency and exposes no stale placement IDs;
- provider sync and clear remove async-provided placements from Grove;
- `Shutdown()` while work is pending clears `Pending()`, and subsequent
  `Update` calls fail with an explicit shutdown error.

`tests/installed_sdk_test.cmake` now also compiles and runs against the
installed public `PlanetGroveScatterStreamingSettings` and
`PlanetGroveScatterStreamingStats` async fields.

## 3. Full validation

### Debug

Command: `cmake --build build -j$(nproc) && ctest --test-dir build --output-on-failure`

Result: **37/37 tests passed**, including `crescendo_planet_grove_test`
(10 consecutive standalone runs also passed) and `crescendo_installed_sdk_test`.

### Release

Command:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DCRESCENDO_BUILD_GPU_TESTS=OFF
cmake --build build-release -j$(nproc)
ctest --test-dir build-release --output-on-failure
```

Result: **30/30 tests passed**, including the installed SDK test.

### Notes

- No renderer/Vulkan paths changed in Phase 13D; GPU tests were exercised in
  the Debug configuration only.
- `git diff --check` was run after final documentation edits.
- Phase 13D changes are intentionally left uncommitted for review.

# Planet Phase 13W validation — chunk LOD selection performance caching

Date: 2027-01-01. Repository: Crescendo. Phase 13W optimizes the renderer-side
planet chunk LOD selector while preserving deterministic selection output and
all existing streaming/neighbor-restriction semantics.

## 1. Implemented pieces

`PlanetChunkHierarchy::Select` in `src/scene/PlanetChunk.cpp` previously
recomputed each candidate's 50-sample planet chunk bounds and previous-detail
hysteresis state on every refinement iteration, and rescanned all selected
chunks for neighbor-level enforcement each iteration.

The selector now:

- computes candidate bounds, screen-space score, nearest distance and
  hysteresis state once when a candidate is inserted;
- stores candidates with their cached metrics so split selection only compares
  cached values;
- preserves the previous float-threshold comparison and deterministic tie order;
- enforces neighbor-level differences with a selected-key set, ancestor lookup
  instead of full-selected scans, and a per-Selection neighbor cache;
- updates the set alongside vector splits/merges so subsequent iterations see
  current selection state.

## 2. Validation and benchmark

`tests/planet_chunk_test.cpp` existing hierarchy, selection, neighbor
restriction, LOD policy and max-view-distance tests all pass unchanged, and its
24-frame moving-camera pixel-budget benchmark reports:

- Before: `frames=24 chunks=3024 avgChunks=126 selectionMicros=242995`
- After: `frames=24 chunks=3024 avgChunks=126 selectionMicros=63527`

The selected chunk count is identical (`3024`, average `126`) with about a
**3.8x** reduction in selection time on this machine.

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

- Phase 13W changes are intentionally left uncommitted for review.

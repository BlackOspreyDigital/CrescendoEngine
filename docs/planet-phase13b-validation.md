# Grove Phase 13B validation — per-region capacity budgets and selection compaction

Date: 2027-01-01. Repository: Crescendo. Phase 13B adds explicit per-region
capacity budgets for Grove placements and applies them in both CPU selection
and GPU-driven resident eligibility before output capacity is reserved. The
legacy global-only budgets remain the default (`0` = unlimited per region).

## 1. Implemented pieces

### Budget settings and statistics

`include/crescendo/GroveVegetation.hpp` adds:

- `CullSettings::maxVisibleInstancesPerRegion` and
  `maxShadowInstancesPerRegion` (default `0`, unlimited);
- `GpuResidentSettings::maxResidentInstancesPerRegion` (default `0`,
  unlimited);
- `CullStats` fields:
  - `regions`: number of distinct non-zero placement region ids;
  - `regionBudgetDroppedVisible` / `regionBudgetDroppedShadow`;
  - `regionBudgetDroppedResident` for GPU-driven resident filtering.

Only placements with `Placement::regionId != 0` participate in per-region
budgets; `regionId == 0` remains legacy/unbudgeted so existing authored and
heightfield-scatter scenes keep their previous behavior even when a region
budget is configured.

Serialization in `src/IO/GroveSceneSerializer.cpp` now reads/writes
`MaxVisibleInstancesPerRegion`, `MaxShadowInstancesPerRegion` and
`GPUResident.MaxResidentInstancesPerRegion`, with oversized values rejected
against the Grove instance limit.

### CPU selection compaction

`Vegetation::Select`:

- computes distinct planetary region count;
- sorts candidates deterministically by distance then placement index as
  before;
- applies visible/shadow per-region budgets while constructing the compacted
  selection lists, continuing to the next nearest candidate when a region is
  over budget;
- reports region-budget drops separately while retaining total dropped counts
  and global `maxVisibleInstances`/`maxShadowInstances` limits.

### GPU-driven residency budgeting

In `RenderingServer`, when GPU-driven resident selection is requested and
`maxResidentInstancesPerRegion > 0`:

- valid placement candidates are grouped by `regionId` and the nearest
  placements per region (distance from placement bounds center to the camera,
  deterministic placement-index tie-break) are retained up to the region
  budget;
- excess candidates are excluded before `groveResident.Acquire` and before
  `requiredOutputCapacity`/batch-parameter reservation, reducing output range
  pressure for multi-region/planetary scenes;
- the number of dropped resident candidates is exposed through
  `CullStats::regionBudgetDroppedResident`.

`RegionBudgetDroppedResident` does not change the fixed 131,072 backing
allocation or the existing GPU batch range reservation layout.

## 2. Automated validation

`tests/planet_grove_test.cpp` now additionally covers:

- CPU visible per-region cap of 2 and shadow per-region cap of 1 across two
  planetary regions, including exact selected counts and drop counters;
- legacy region-id 0 placements remaining uncapped;
- zero budgets preserving full legacy selection;
- serializer rejection of oversized visible, shadow and resident per-region
  budgets.

Existing Grove placement/scatter/collision/resident/renderer/Hi-Z parity tests
continue to pass with default zero region budgets.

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

- The GPU path filters over-budget region candidates before reserving output
  ranges; it does not yet share/compact output slots dynamically across
  region ranges or raise the fixed `MaxGroveInstances` backing ceiling.
- Per-region budgets are applied to CPU and GPU-driven resident eligibility,
  but not yet to the XY heightfield scatter cell streaming residency cap;
  planet-cell streaming integration remains a follow-up.
- Automatic Grove scatter/streaming consumption of planet cells and
  `PlanetChunkStreamer` residency notifications, planetary tangent wind and
  impostor orientation, and EditorUI planetary scatter authoring remain
  future Phase 13 work.

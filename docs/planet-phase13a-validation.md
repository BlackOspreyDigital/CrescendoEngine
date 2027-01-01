# Grove Phase 13A validation — planetary placement orientation and scatter cell foundation

Date: 2027-01-01. Repository: Crescendo. Phase 13A starts the Grove planetary
adaptor work identified in the Phase 12 audit: planet-local placement/cell
identities, arbitrary-up placement transforms across Grove bounds/renderer/
collision paths, and a deterministic planetary scatter cell generator consumed
through the existing biome surface layers and Grove surface-filter contract.

## 1. Implemented pieces

### Planetary Grove placement contract

`include/crescendo/GroveVegetation.hpp` extends `Grove::Placement` with:

- `up`: world-space local +Z axis (default `(0, 0, 1)`, preserving legacy
  Z-up behavior);
- `planetId`: stable planet identity (`0` for legacy placements);
- `regionId`: stable streaming region/cell identity (`0` for legacy
  placements).

New shared helpers:

- `PlacementOrientationBasis(placement)`: orthonormal right-handed basis with
  local +Z mapped to normalized `placement.up` and the tangent right axis
  rotated by `yawDegrees` around `up`. For default `up = +Z` the basis matches
  the previous Z-yaw rotation.
- `PlacementModelMatrix(placement, cameraWorldPosition)`: double-precision
  camera-relative translate * orientation * scale matrix.

Integration updated consistently:

- `Vegetation::ValidateManualPlacementBase` validates finite/non-zero `up`.
- `ComputePlacementBounds` transforms prepared bounds through the orientation
  basis instead of assuming Z-yaw only.
- `GroveResidentStorage::SignatureOf` includes `up`, `planetId`, `regionId`;
  `BuildRecord` uses the shared orientation basis for resident models.
- `RenderingServer` legacy and impostor Grove instance uploads use
  `PlacementModelMatrix` instead of hardcoded Z rotation.
- `GroveCollision` aligns trunk capsules to `placement.up` (default path
  remains identical).
- `GroveScatter` cache equality checks include the new placement fields.
- Manual Grove placement serialization writes/reads optional `Up`,
  `PlanetId` and `RegionId` fields; legacy placements serialize unchanged.

### Planetary scatter cell contract

New installed header: `include/crescendo/PlanetGrove.hpp`, with
`src/scene/PlanetGrove.cpp`:

- `PlanetGroveScatterLevel(definition, cellSize)`: selects a cube-sphere cell
  level whose patch arc stays near `cellSize`, clamped to levels 0–20.
- `PlanetGroveCellForWorld(definition, frame, cellSize, worldPosition, out)`:
  maps a world point into a stable `PlanetChunkKey` cell identity
  (`radialBand = 0`, face/level/x/y, deterministic `Hash()` region id).
- `GeneratePlanetGroveCell(definition, frame, recipe, variantCount, cell,
  stats, error)`:
  - validates the planet/frame/cell/recipe, rejects unsupported world-XY
    exclusions and foreign/out-of-range cells;
  - computes cell surface area from a 3x3 integrated terrain surface grid;
  - derives deterministic candidate counts from density, actual cell area and
    seeded cluster weather, bounded to the Grove per-cell candidate cap;
  - samples each candidate through `PlanetBiomeSurfaceSampler`, supporting
    biome layer filters, `densityFromWeight`, tangent edge clearance,
    planet-local radial height bounds and terrain slope bounds;
  - applies deterministic intra-cell spacing and emits `Grove::Placement`
    records with world surface position, radial `up`, `planetId`,
    `regionId = cell.Hash()`, owner, variant, scale, yaw and wind phase;
  - fills `Grove::ScatterStats` with cells/candidates/placed/rejection counts.

## 2. Automated validation

New `crescendo_planet_grove_test` covers:

- legacy Z-yaw orientation parity and camera-relative model translation/scale;
- arbitrary tilted `up` orthonormal/right-handed basis, tangent plane and
  model up/scale transform;
- scatter level monotonicity and invalid cell-size handling;
- deterministic stable world-to-cell mapping and expected cell bounds/hash;
- deterministic planetary scatter generation (ids, counts, positions, up,
  yaw, scale, wind phase, ownership and region identity);
- terrain surface agreement through `PlanetBiomeSurfaceSampler`;
- missing surface layer reporting, zero-slope rejection, unsupported
  exclusion rejection and foreign planet cell rejection.

Existing Grove placement, scatter, collision, resident, renderer, Hi-Z parity
and engine tests continue to pass with default `up = +Z`.

`tests/installed_sdk_test.cmake` installs and includes `PlanetGrove.hpp` and
checks world-to-planet scatter cell mapping in the installed SDK probe.

## 3. Full validation

- Full Debug suite: **37/37 passed**, including installed SDK.
- Full Release suite (`CRESCENDO_BUILD_GPU_TESTS=OFF`): **30/30 passed**,
  including installed SDK.
- `crescendo_planet_grove_test` and all prior planet/Grove/engine tests:
  passed.
- `crescendo_planet_preview_test` visual fixture: passed.
- `git diff --check`: clean.

## 4. Limitations and deferred work

- Phase 13B still needs per-planet/per-region capacity budgeting and output
  compaction for 3-LOD/shadow populations; the fixed 131,072 Grove instance
  ceiling remains unchanged in this slice.
- `GeneratePlanetGroveCell` is a deterministic provider foundation; Grove's
  existing `Vegetation::RebuildScatter` / streaming XY heightfield path does
  not automatically consume planet cells yet, and EditorUI planet scatter
  authoring is not wired.
- World-XY road shoulder/setback/exclusion fields remain unsupported for
  planetary cells; road and exclusion mapping onto tangent regions belongs to
  a later adaptor slice.
- Grove wind remains world-XY direction driven; planet-local tangent wind
  transforms and planetary impostor billboard orientation need a follow-up
  shader/renderer slice.
- Streaming region cells are not yet automatically driven by
  `PlanetChunkStreamer` residency notifications; the stable
  `PlanetChunkKey`/`regionId` contract is ready for that integration.

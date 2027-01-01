# Planet Phase 12J validation — biome data foundations and streaming residency notifications

Date: 2027-01-01. Repository: Crescendo. Phase 12J closes the Phase 12
roadmap with engine-owned planetary biome/layer data and revisioned streamed
chunk residency notifications. The additions are deliberately decoupled from
Grove: no Grove code or vegetation capacity behavior was changed; instead the
new biome surface adapter produces normalized surface layers compatible with
the existing Grove surface-filter contract.

## 1. Implemented pieces

### Public biome and surface-layer contract

New installed header: `include/crescendo/PlanetBiome.hpp`.

- Stable layer names:
  - `SurfacePlanetLowlandLayerName = "planet_lowland"`
  - `SurfacePlanetRockLayerName = "planet_rock"`
  - `SurfacePlanetHighlandLayerName = "planet_highland"`
- `PlanetBiomeKind` (`Lowland`, `Rock`, `Highland`) and
  `PlanetBiomeSample` (valid flag, surface position/normal/up, revision,
  normalized lowland/rock/highland weights, normalized altitude, radial-frame
  slope and dominant biome).
- `SamplePlanetBiome(definition, frame, worldPosition, revision)` samples the
  radial terrain surface deterministically using the same seeded 3D
  value-noise/FBM shape/threshold conventions as the procedural chunk
  surface material; weights are normalized to sum to one and lowland is the
  fallback when thresholds are degenerate.
- `PlanetBiomeSurfaceSampler` implements `SurfaceSampler` and exposes the
  three biome layers with normalized weights, stable names, revision and
  `HasLayer` checks.

### Stable region revisions and streaming notifications

`PlanetStreaming.hpp` now defines:

- `PlanetChunkResidencyChange` (`Loaded`, `Evicted`);
- `PlanetChunkResidencyEvent` carrying the stable `PlanetChunkKey` region
  identity, `streamRevision`, `chunkRevision`, sink `handle` and change kind;
- `PlanetChunkResidencyCallback` and
  `PlanetChunkStreamer::SetResidencyCallback`.

Notification behavior:

- `Loaded` is emitted when a chunk enters residency (including replacements);
- `Evicted` is emitted when a chunk leaves residency due to eviction,
  invalidation, sink replacement/switching, release-all or shutdown;
- callbacks are dispatched outside the streamer's internal mutex, so
  consumers can safely query `Stats`, `ResidentKeys` or request updates from
  the handler;
- `ResidentKeys()` remains the initial-state query; existing chunks are not
  replayed when a callback is installed.

### Grove integration readiness

New `crescendo_planet_biome_test` verifies the biome layer output directly
against the existing, unchanged public Grove
`EvaluateScatterSurfaceFilter` API:

- allowing all three biome layers with `minAllowedWeight = 0.99` returns
  `SurfaceEligibility::Allowed`;
- requesting a non-planet layer (`"grass"`) reports `MissingData` with the
  requested layer id;
- excluding all three biome layers returns `Disallowed`.

The default `PlanetSurfaceSampler`/`Scene::SampleSurface` `"planet"` layer
contract from Phase 12H is unchanged; `PlanetBiomeSurfaceSampler` is the
opt-in biome-aware provider for future Grove/planetary scatter integration.

## 2. Automated validation

New `crescendo_planet_biome_test` covers:

- deterministic normalized biome weights, dominant biome, altitude/slope
  ranges and unit-length normal/up;
- position/normal agreement with `PlanetSurfaceSampler`;
- seed-driven surface position and biome-weight changes on a rough planet;
- center/invalid-definition rejection;
- `PlanetBiomeSurfaceSampler` layer names, weights, revision and
  `HasLayer`, plus unchanged Grove surface-filter compatibility.

`crescendo_planet_streaming_test` adds residency notification coverage:

- Loaded events match resident keys/handles after a selection settles;
- stream/chunk revisions and non-zero handles are reported;
- `Invalidate` emits Evicted for every resident chunk and clears the live
  callback set before rebuilding;
- `Shutdown` emits final evictions, Loaded/Evicted counts balance, and the
  callback can reentrantly call `Stats()` without deadlocking.

`tests/installed_sdk_test.cmake` installs and includes `PlanetBiome.hpp` and
runs a `PlanetBiomeSurfaceSampler` sample with normalized three-layer output.

## 3. Full validation

- Full Debug suite: **36/36 passed**, including installed SDK.
- Full Release suite (`CRESCENDO_BUILD_GPU_TESTS=OFF`): **29/29 passed**,
  including installed SDK.
- `crescendo_planet_biome_test`, `crescendo_planet_streaming_test`,
  `crescendo_planet_camera_test`, `crescendo_planet_collision_test` and all
  prior planet/Grove/engine tests: passed.
- `crescendo_planet_preview_test` visual fixture: passed.
- `git diff --check`: clean.

## 4. Limitations and deferred work

- Biome appearance is procedural palette/weight data; authored biome textures,
  serialized biome asset graphs, moisture/temperature climate simulation and
  multi-layer detail blending remain future work.
- `Scene::SampleSurface` retains the Phase 12H `"planet"` layer for
  compatibility; consumers wanting biome layer filters should use
  `PlanetBiomeSurfaceSampler` (or compose it with `CompositeSurfaceSampler`).
- Streaming notifications are synchronous on the streamer/render thread;
  consumers must copy or digest events before returning and must handle
  compound options; Grove capacity redesign, planetary vegetation adaptation
  and runtime biome scatter integration belong to Phase 13.
- Dedicated chunk GPU buffers, indirect batching, Hi-Z chunk occlusion,
  background collision cooking and full EditorUI planetary streaming remain
  deferred optimization/integration work.
- Teleport detection remains a single-update camera-distance heuristic;
  continuous high-speed traversal can intentionally trigger a teleport reset.

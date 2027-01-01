# Planet Phase 12H validation — planetary surface queries, gravity and chunk collision

Date: 2027-01-01. Repository: Crescendo. Phase 12H wires planetary terrain into
the engine's existing surface-sampling and Jolt physics boundaries. It adds a
public planet surface query contract, inverse-square planet gravity/up helpers,
Scene surface-provider integration and an optional streamed-chunk collision
sink with a Jolt-backed adapter.

## 1. Implemented pieces

### Public planet surface and gravity contract

New installed header: `include/crescendo/PlanetSurface.hpp`.

- `PlanetSurfaceRevision(definition, frame)`: deterministic FNV revision over
  the planet definition and reference frame (origin, orientation, scale).
- `SamplePlanetSurface(definition, frame, SurfaceQuery, SurfaceSample&,
  revision)`: samples the outermost terrain surface along the radial direction
  of the world query, using `PlanetDensityField::SurfaceRadiusAt` and
  `EvaluateGradient`; returns world position, terrain normal, radial `up`,
  revision and the stable `planet` surface layer (`SurfacePlanetLayerName` is
  now in `Surface.hpp`).
- `PlanetSurfaceSampler`: `SurfaceSampler` implementation with `Sample`,
  `Revision`, `LayerNames` (`"planet"`) and `HasLayer`.
- `PlanetGravityAt(definition, frame, worldPosition, surfaceGravity = 9.81f)`:
  gravity acceleration toward the planet center; inverse-square outside the
  surface radius and linearly clamped inside; returns zero for invalid input or
  the exact center.

Supporting query helpers:

- `PlanetReferenceFrame::ToWorldNormal(localNormal)` applies inverse scale and
  frame rotation with normalization and a safe fallback.
- `PlanetDensityField::EvaluateGradient(localPosition, step = 0)` provides a
  central-difference gradient for normals and collision/surface queries.

### Scene surface-provider integration

`Scene::SampleSurface`, `Scene::SurfaceLayerNames`, `Scene::HasSurfaceLayer`
and `Scene::SurfaceRevision` now include `VoxelPlanetComponent` planets after
the existing heightfield provider path:

- heightfield terrain remains first-provider priority; a query outside all
  heightfields falls through to the first valid planet sample;
- planet samples return the stable `planet` layer and planet revision;
- changing planet settings/frame/revision changes `Scene::SurfaceRevision()`.

### Collision generation for streamed chunks

- `PlanetChunkCollisionSink` is an optional collision ownership boundary next
  to `PlanetChunkSink` in `PlanetStreaming.hpp`; `AcquireChunk` receives the
  generated planet-local mesh by const reference before vertex ownership moves
  into the renderer sink, and `ReleaseChunk` receives its own handle.
- `PlanetChunkStreamer` accepts an optional collision sink in its constructor
  and via `SetCollisionSink`; the collision handle follows the same
  upload/replacement/eviction/invalidation/deferred-retirement/shutdown
  lifecycle as the renderer handle. `SetSink`/`SetCollisionSink` flush current
  residency through both sinks so chunks are re-uploaded with the new owner.
- New installed header `include/crescendo/PlanetCollision.hpp` provides
  `PhysicsPlanetChunkCollisionSink`, a Jolt-backed adapter:
  - creates double-sided static mesh colliders in planet-local mesh space,
    positioned with the planet frame transform and friction;
  - tracks handles independently of Jolt body IDs, supports stale/double
    release as a no-op, `Clear()` and `ColliderCount()`;
  - `SetReferenceFrame` moves existing colliders and updates scaled shapes
    without recreating the streamed mesh handles.
- `PhysicsServer` adds `CreatePlanetChunkCollider`, plus static collider
  transform/scale update helpers needed by the adapter. Existing
  `CreateStaticMeshBody`, terrain, Grove and entity collider paths are
  unchanged.

## 2. Automated validation

New `crescendo_planet_collision_test` covers:

- planet surface position/normal/up against `SurfaceRadiusAt` on a rotated,
  uniformly scaled double-precision reference frame;
- planet layer weight/name, explicit sampler revision, revision changes with
  planet settings, center fallback direction and invalid query/definition
  rejection;
- `Scene::SampleSurface` planet fallback, `Scene::HasSurfaceLayer("planet")`
  and `Scene::SurfaceRevision()` changes;
- inverse-square gravity magnitude/direction at surface, two radii, half
  radius inside and zero at center;
- Jolt collider creation for an extracted chunk, ray hit/miss before/after
  release, stale release, frame movement ray relocation and cleanup;
- streamed chunk collision residency matching renderer residency, clean
  `Shutdown`, and `SetCollisionSink(nullptr)` teardown.

`tests/installed_sdk_test.cmake` now installs and includes
`PlanetSurface.hpp` and `PlanetCollision.hpp`, constructs
`PlanetSurfaceSampler`, runs a surface sample and gravity check, and verifies
the collision adapter header is available.

## 3. Full validation

- Full Debug suite: **34/34 passed**, including installed SDK.
- Full Release suite (`CRESCENDO_BUILD_GPU_TESTS=OFF`): **27/27 passed**,
  including installed SDK.
- `crescendo_planet_collision_test`, `crescendo_planet_streaming_test`,
  `crescendo_grove_collision_test` and existing planet tests: passed.
- `crescendo_planet_preview_test` visual fixture: passed.
- `git diff --check`: clean.

## 4. Limitations and deferred work

- Planet surface queries return the outer terrain surface; cave/underground
  interior queries and multi-layer biome masks remain future work (biome data
  foundations are Phase 12J).
- Jolt chunk colliders are cooked on the streaming/main thread when a mesh is
  uploaded; generation itself remains asynchronous, but dedicated background
  collision cooking/LOD collision proxies are future optimization.
- Chunk colliders are double-sided mesh shapes for robustness; collision mesh
  simplification and per-chunk convex decomposition are not implemented.
- `PhysicsPlanetChunkCollisionSink` updates collider transforms when
  `SetReferenceFrame` is called, but it does not automatically follow a scene
  entity every frame; callers must sync the frame when a planet moves.
- `PlanetGravityAt` is a query helper; gameplay/character/vehicle integration
  and dynamic gravity orientation are not yet wired into the engine update
  loop.
- Surface-to-orbit continuity, rapid traversal/teleport handling and broader
  streaming stability remain Phase 12I.

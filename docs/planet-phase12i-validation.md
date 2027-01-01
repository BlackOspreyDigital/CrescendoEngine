# Planet Phase 12I validation — surface-to-orbit camera continuity and traversal stability

Date: 2027-01-01. Repository: Crescendo. Phase 12I adds a double-precision
planet camera pose contract spanning ground-level and orbital altitudes and
hardens chunk streaming against rapid camera movement and teleports. It also
extends the visual fixture with an orbit camera driven through the new pose
path.

## 1. Implemented pieces

### Public planetary camera contract

New installed header: `include/crescendo/PlanetCamera.hpp`.

- `PlanetCameraClipSettings`: continuous near/far policy with bounded near
  growth and planet-radius/altitude-aware far clip inside the renderer's
  precision budget.
- `PlanetViewCoordinates`: planet-local direction, altitude above procedural
  surface, heading and pitch.
- `PlanetCameraPose`: valid flag, double world/local positions, local
  direction, camera forward/up, radial planet-up, local/world altitude,
  surface radius and clip planes.
- `ResolvePlanetCameraPose`: resolves local coordinates on rotated/scaled
  double-precision reference frames using the authoritative density field
  surface radius and tangent frame; produces camera-relative pose and clip
  planes that stay continuous from surface to orbit.
- `BlendPlanetCameraPose`: deterministic continuous transition using
  direction slerp, linear altitude, shortest-angle heading and linear pitch;
  endpoints exactly resolve `from` and `to`.
- `RefreshPlanetCameraPose`: recomputes local coordinates, radial up and clip
  planes from an arbitrary world camera pose.
- `ApplyPlanetCameraPose`: applies a valid pose to `Camera`, preserving the
  double world position and setting up/near/far.

### Streaming traversal and teleport stabilization

- `PlanetStreamingSettings::teleportDistance` (fraction of planet radius,
  default `0.25`) detects large camera jumps as teleports.
- On teleport, selection hysteresis is reset so old-location detail is not
  retained, and queued jobs outside the new target set are cancelled
  immediately (`CancelQueuedJobsOutsideTargetLocked`); active jobs still
  complete and are rejected by missing-target/stale checks.
- Queued jobs outside the current target are also cancelled on ordinary
  camera changes, freeing pending capacity for the new view.
- `PlanetStreamingStats::teleportEvents` reports detected discontinuities.
- `Invalidate` clears the last camera sample so the next update starts a fresh
  traversal baseline.

### Fixture integration

`tests/planet_preview_test.cpp` adds a `chunk-orbit` camera mode using
`ResolvePlanetCameraPose` + `ApplyPlanetCameraPose` on the scene planet's
reference frame, then drives the real `PlanetChunkStreamer` and
`RenderingServer` chunk path. Output remains statistically validated for
residency, visibility, shadows, resize, missing-frame skip, duplicate release
and external frame overrides.

Captured screenshot:
`docs/images/planet/phase12i/chunk-orbit.png`.

Measured `chunk-orbit` validation output:

```text
[planet-preview] chunk-stream expected=24 resident=24 pending=0 bytes=2676672
[planet-preview] chunk-render enabled=1 resident=24 visible=18 frustum=0 horizon=6 skipped=0 draws=18 shadows=72 triangles=6896 bytes=2676672
[planet-preview] chunk-resize visible=18 draws=18 shadows=72
[planet-preview] chunk-lifecycle orphanSkipped=1 releasedResident=24
[planet-preview] chunk-external-frame drawDelta=1 releasedOk=1
```

Vulkan validation run of the `chunk-orbit` child with
`VK_LAYER_KHRONOS_validation` reported no validation errors.

## 2. Automated validation

New `crescendo_planet_camera_test` covers:

- double-precision surface and orbit pose resolution at large world origins;
- radial planet-up, pitch/heading forward, orthogonal camera up, normalized
  basis vectors and monotonic near/far clip growth with altitude;
- `ApplyPlanetCameraPose` double position/up/forward/clip application;
- `RefreshPlanetCameraPose` round-trip local coordinates/altitude and invalid
  center/zero-forward rejection;
- surface-to-orbit blend endpoints, sampled continuity, altitude bounds,
  finite clip planes, direction interpolation and shortest-angle heading;
- non-finite blend parameter and negative altitude rejection.

`crescendo_planet_streaming_test` adds teleport/traversal coverage:

- initial update is not classified as a teleport;
- a cross-planet camera jump increments `teleportEvents`, settles the new
  selection, and preserves sink handle ownership;
- repeated rapid traversal increments teleport events again, limits retained
  handles and shuts down without leaks or double releases.

`tests/installed_sdk_test.cmake` now installs and includes
`PlanetCamera.hpp`, resolves a surface pose and blends a view in the installed
SDK probe.

## 3. Full validation

- Full Debug suite: **35/35 passed**, including installed SDK.
- Full Release suite (`CRESCENDO_BUILD_GPU_TESTS=OFF`): **28/28 passed**,
  including installed SDK.
- `crescendo_planet_camera_test`, `crescendo_planet_streaming_test`,
  `crescendo_planet_collision_test`, `crescendo_planet_preview_test` and all
  prior planet/Grove/engine tests: passed.
- `git diff --check`: clean.

## 4. Limitations and deferred work

- `PlanetCamera` is a pose/blend/query contract, not a full player flight
  controller or input mode; EditorUI/runtime input still drives its own
  camera and can consume these helpers.
- Teleport detection uses a single-step distance threshold relative to the
  planet radius; very fast continuous flight can still trigger teleport
  classification when it crosses the threshold in one update.
- Chunk collision frame synchronization remains explicit through
  `PhysicsPlanetChunkCollisionSink::SetReferenceFrame`; it is not automatically
  attached to a moving scene entity.
- Dedicated chunk GPU buffers, indirect batching, Hi-Z chunk occlusion and
  background collision cooking remain future optimization work.
- Full biome/material data foundations, stable region streaming notifications
  and Grove planetary integration readiness remain Phase 12J.

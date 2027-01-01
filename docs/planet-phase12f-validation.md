# Planet Phase 12F validation — chunk rendering, visibility and GPU residency

Date: 2027-01-01. Repository: Crescendo. Phase 12F consumes streamed planet
chunk handles in the native renderer, draws them in the opaque and shadow
passes with camera-relative transforms, culls them by reversed-Z frustum and
planet horizon tests, and reports residency/visibility/draw statistics.

## 1. Implemented pieces

### Public rendering contract

- `include/crescendo/PlanetChunk.hpp` adds `PlanetRenderStats`:
  `enabled`, resident/visible/frustum-culled/horizon-culled/no-frame-skipped
  chunk counts, color draw calls, shadow draws, submitted triangles and
  resident bytes.
- The same header adds conservative visibility helpers:
  - `PlanetChunkSphereInFrustum(planes, renderCenter, radius)`
  - `PlanetChunkVisibleAboveHorizon(cameraWorld, planetCenter, planetRadius,
    chunkWorldCenter, chunkRadius)`
- Both helpers fail open for malformed/degenerate input (zero/non-finite
  planes, non-finite centers/radii, camera inside/near the planet) so uncertain
  data never hides terrain.
- `IRenderer` adds additive default no-op hooks:
  - `setPlanetReferenceFrame(PlanetId, const PlanetReferenceFrame&, float radius)`
  - `GetPlanetRenderStats() const`
  alongside the existing `acquirePlanetChunkMesh` / `releasePlanetChunkMesh`
  residency hooks.

### Native renderer residency and lifetime

- `RenderingServer::acquirePlanetChunkMesh` computes each incoming chunk mesh's
  local AABB center and bounding radius, rewrites vertices into chunk-local
  space, uploads the mesh through the existing VMA procedural-mesh path, and
  stores `PlanetChunkRenderEntry` metadata keyed by a non-zero handle
  (`meshId + 1`).
- `RenderingServer::releasePlanetChunkMesh` removes the handle from the
  rendered chunk map immediately, then either destroys the mesh slot when no
  submitted work can reference it or queues a `PlanetChunkRetirement` until
  `completedSubmitSerial` covers `lastSubmitSerial`. The normal render/streaming
  path no longer calls `vkDeviceWaitIdle` for chunk retirement.
- Retired chunk mesh slots are reclaimed at frame start after the frame fence
  update, and are cleared on project release and renderer shutdown.
- `setPlanetReferenceFrame` stores an external/standalone planet frame and
  outer horizon radius. Each frame the renderer also synchronizes scene
  `VoxelPlanetComponent` planets and their material templates; scene components
  take precedence over an override with the same planet ID. Chunks whose planet
  has no frame are skipped and counted in `skippedNoFrame`.

### Visibility, staging and drawing

- Resident chunk entries are staged into the per-frame `EntityData` SSBO using
  the planet entity's material fields (or safe opaque defaults), with:
  - world center from the double-precision `PlanetReferenceFrame`;
  - camera-relative float render position;
  - chunk-local vertices and frame rotation/scale;
  - local chunk bounding radius for culling;
  - analytic planet sphere self-shadow/rim terms disabled for local-centered
    chunk draws until dedicated planet shader work.
- Reversed-Z frustum planes are built whenever planet chunks are resident
  (even when clouds and foliage are absent). Visible chunks are tested by
  `PlanetChunkSphereInFrustum`, then by `PlanetChunkVisibleAboveHorizon` using
  the planet's outer shell radius (radius + terrain amplitude + cave amplitude)
  and the chunk's angular radius.
- Visible chunks are drawn in the main opaque pass using `opaquePipeline` with
  the shared scene descriptor set and per-chunk push-constant entity slot.
  They are also drawn in the directional/area shadow cascades using the solid
  shadow pipeline and `ShadowPushConsts`.
- `PlanetRenderStats` records resident/visible/frustum/horizon/skipped counts,
  color draw calls, shadow draws (per cascade), submitted triangles and resident
  bytes. `GetPlanetRenderStats()` returns the latest frame's snapshot.
- Project release and shutdown clear chunk handles, frame overrides, pending
  retirements and stats before GPU mesh storage is torn down.

### Fixture and visual evidence

- `tests/planet_preview_test.cpp` adds a `chunk-render` camera mode that owns a
  real `PlanetChunkStreamer` + `RendererPlanetChunkSink` against a scene planet
  component, pumps until the selected chunks are resident, renders through
  `RenderingServer`, and validates:
  - streamed chunk residency and byte count;
  - opaque color draws, shadow draws, triangles and horizon culling;
  - swapchain/viewport resize with resident chunks;
  - missing-frame skip stats for an orphan handle;
  - duplicate release as a safe no-op and residency restoration;
  - external `setPlanetReferenceFrame` drawing and release.
- Captured screenshot:
  `docs/images/planet/phase12f/chunk-render.png` (streamed chunk set, 24
  resident chunks, 17 visible, 7 horizon-culled).

## 2. Automated validation

### Unit test additions

`crescendo_planet_chunk_test` now covers deterministic frustum and horizon
visibility behavior, including sphere/plane boundary cases, limb visibility,
inside-planet fail-open, invalid radius and non-finite inputs.

### Streamed renderer fixture output

Debug run of the `chunk-render` child:

```text
[planet-preview] chunk-stream expected=24 resident=24 pending=0 bytes=2676672
[planet-preview] chunk-render enabled=1 resident=24 visible=17 frustum=0 horizon=7 skipped=0 draws=17 shadows=68 triangles=6528 bytes=2676672
[planet-preview] chunk-resize visible=17 draws=17 shadows=68
[planet-preview] chunk-lifecycle orphanSkipped=1 releasedResident=24
[planet-preview] chunk-external-frame drawDelta=1 releasedOk=1
```

The 68 shadow draws are 17 visible chunks across 4 shadow cascades.

### Vulkan validation

The streamed `chunk-render` child was also run with
`VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` through
`crescendo_planet_preview_test --child ... chunk-render`; no validation errors
were reported.

## 3. Full validation

- Full Debug suite: **33/33 passed**, including installed SDK probe.
- Full Release suite (`CRESCENDO_BUILD_GPU_TESTS=OFF`): **26/26 passed**,
  including installed SDK probe.
- Installed SDK probe updated to include `PlanetRenderStats` and both visibility
  helpers; passed in Debug and Release.
- `crescendo_planet_chunk_test`, `crescendo_planet_streaming_test`,
  `crescendo_planet_contract_test`, `crescendo_voxel_planet_test` and
  `crescendo_planet_preview_test`: passed.
- `git diff --check`: clean.

## 4. Limitations and deferred work

- Chunk meshes still use the renderer's shared procedural-mesh storage and one
  indexed draw per visible chunk; dedicated chunk buffers, GPU indirect batching
  and Hi-Z occlusion culling for planet chunks are future work. Hi-Z remains
  disabled by default.
- Chunk draws use the planet entity's material fields with local-centered
  geometry; dedicated planetary materials/biome blending, triplanar detail and
  atmosphere/self-shadow terms remain Phase 12G work.
- External frame overrides persist until project release; there is no per-ID
  clear method yet. Scene planet components override same-ID external frames
  every frame.
- EditorUI still uses the Phase 12A/C static preview mesh; the streamer/renderer
  integration is exercised through the `chunk-render` preview fixture and the
  public `PlanetChunkStreamer` + `RendererPlanetChunkSink` API.
- Collision, surface queries and planetary gameplay integration remain Phase
  12H; biome/Grove integration remains future Phase 12J/13 work.

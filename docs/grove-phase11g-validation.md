# Grove Phase 11G validation — Hi-Z occlusion culling

> Phase 11G.1 later corrected MSAA depth-resolve conservatism, odd-dimension mip
> reduction, the depth compute barrier and redundant pre-LOD Hi-Z tests. The
> 27-evaluation figure below was the pre-11G.1 per-LOD-plan behavior; the
> current counter counts accepted-batch candidate tests. See
> [Phase 11G.1 validation](grove-phase11g1-validation.md).

Date: 2026-12-30. Repository: Crescendo. This phase adds opt-in Hi-Z
occlusion culling to the Phase 11F GPU-driven Grove resident selection path.
The CPU selection path, collision data and existing renderer behavior remain
unchanged when the option is disabled.

## Activation

`Grove::CullSettings::hiZOcclusion` is an opt-in boolean (default `false`),
serialized as `Vegetation.HiZOcclusion` with boolean type validation. It is
active only when all of the following hold:

- `HiZOcclusion` is enabled;
- the Phase 11F GPU-driven resident selection path is active (resident storage,
  GPU culling and `GPUDrivenSelection` enabled and within its limits);
- the native Hi-Z pipeline and pyramid resources are ready;
- the current view is not a lighting-debug view and has Grove color draw plans.

Otherwise `RenderStats::hiZOcclusionFallback` records the request and the
existing non-Hi-Z path is used without dropping geometry.

## Reversed-Z Hi-Z pyramid

The renderer's depth convention is reversed Z (near = 1, far = 0). For each
offscreen view target, `createViewportResources` creates:

- `targets.hiZDepth`: an `R32_SFLOAT` image with `STORAGE | SAMPLED` usage and a
  full-resolution-to-1×1 mip chain (`floor(log2(max(width, height))) + 1`
  levels). The chain occupies `ViewRenderTargets` lifetime and is recreated on
  resize and MSAA target rebuilds.
- One `VkImageView` per mip level for storage writes, a dedicated descriptor
  pool and one descriptor set per level. Level 0 reads the resolved scene depth
  view; later levels read the previous Hi-Z mip view.

`src/shaders/grove_hiz.comp` builds each level in 8×8 compute groups:

- level 0 copies the full-resolution scene depth (`sourceSize == destSize`);
- each later level takes the minimum of the 2×2 source texels covering the
  destination texel (odd dimensions clamp to the valid source edge).

Because depth is reversed Z, a tile's **minimum** depth is the farthest visible
surface in that tile. A candidate is conservatively occluded only when its
nearest projected depth is still behind that minimum across every covered tile.

The pyramid is built in the middle of the offscreen scene pass:

1. The first dynamic rendering pass clears color/depth and draws sky, custom
   opaque shaders, opaque entities and terrain.
2. `endViewportRendering(..., wroteDepth=true, ...)` resolves MSAA depth and
   transitions the scene targets to read-only layouts.
3. `grove_hiz.comp` runs once per mip level with compute-write/compute-read
   barriers between levels and a final full-chain barrier.
4. The Grove color cull dispatch runs with Hi-Z enabled (if applicable), then
   `beginViewportRendering(..., VK_ATTACHMENT_LOAD_OP_LOAD, ...)` resumes the
   scene pass with the existing color/depth contents for Grove, impostors and
   foliage draws.

The split costs an extra dynamic-rendering begin/end and attachment transitions
only when Hi-Z is active and Grove color plans exist.

## Selection test

`src/shaders/grove_cull.comp` adds:

- binding 21: sampled Hi-Z depth chain;
- binding 22: per-frame Hi-Z counter buffer.

For input kind 5 (GPU-driven color), after the existing per-slot distance and
AABB frustum tests:

1. Project all eight AABB corners through `global.viewProj` (camera-relative
   view-projection). If any corner has `w <= 1e-5`, or the nearest depth is
   outside `[0, 1]`, or the box is entirely offscreen, skip the Hi-Z test.
2. Compute the screen-space pixel rectangle and choose the smallest mip where
   the rectangle covers at most a 2×2 texel region (up to the pyramid limit).
3. Fetch those covered texels and take the minimum depth.
4. Cull when `nearestZ + 1e-5 < tileDepth`; increment the counter and return
   without emitting an instance.

The test is conservative: extra tile area can only lower `tileDepth` and prevent
culling; only a tile fully farther from the camera than the candidate's nearest
point can cull it. Shadow batches (input kind 6) and the Phase 11E/11F CPU
selection paths do not use the color depth pyramid.

`GroveCullPushConsts::indexCount` (previously zero/unused) carries the active
pyramid level count for input kind 5; zero disables the Hi-Z test. Finalize and
other input kinds retain their existing behavior.

## Counter readback and stats

`RenderStats` adds:

- `hiZOcclusion` — active this frame;
- `hiZOcclusionFallback` — requested but unavailable;
- `hiZPyramidLevels` — pyramid mip count for the active targets;
- `hiZBuildDispatches` — compute dispatches for the current frame;
- `hiZCulledCandidates` — candidates culled in the **previous completed frame**.

The per-frame counter buffer is cleared with `vkCmdFillBuffer` at the start of
command recording and read from its mapped, host-visible slot after the existing
in-flight fence wait on the next use. No additional queue wait or synchronous
device idle is added. The counter increments once per culled per-batch candidate
evaluation, so a placement tested in multiple `(species, variant, LOD)` batches
can contribute more than one count; it is not a unique-placement count.

## Spectra integration

`Window → Grove Vegetation → GPU Culling & Forest Overview` adds **Hi-Z
Occlusion Culling** (requires GPU-driven selection) and reports active/fallback
state, pyramid level count, per-frame build dispatches and the previous-frame
culled candidate count.

## Validation

### Automated coverage

`tests/grove_render_test.cpp` adds:

- `HiZOcclusion` serializer type rejection and round-trip coverage;
- a GPU-driven Hi-Z scenario verifying the pyramid is built every frame
  (`hiZBuildDispatches == hiZPyramidLevels`), the path stays GPU-driven with no
  selection/legacy uploads, and disabling Hi-Z restores plain GPU-driven
  selection;
- 4× MSAA rebuild and 1× restore while Hi-Z is active;
- fallback to CPU selection with `hiZOcclusionFallback` when budgets require
  CPU nearest-first selection.

`tests/installed_sdk_test.cmake` adds public probes for the new setting and
stats fields.

### Occluder fixture validation

A disposable copy of the Grove render fixture added a large vertical
`OccluderWall` between the camera and the nine trees (the wall is an existing
plane model with rotation `[0, 0, 180]` to face the camera).

| Run | Driven | Hi-Z | Levels | Builds | Culled candidates | Pixel diff vs Hi-Z off |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Fixture, no wall, 1× MSAA | yes | on | 10 | 10 | 0 | **0 / 307,200** |
| Fixture + occluder wall, 1× MSAA | yes | on | 10 | 10 | **27** | **0 / 307,200** |
| Fixture + occluder wall, 4× MSAA | yes | on | 10 | 10 | **27** | **0 / 307,200** |

The wall hides all nine trees; each tree is evaluated in three LOD batch
plans, producing 27 culled candidate evaluations. Both the 1× and 4× captures
were byte-identical in decoded pixels to the corresponding Hi-Z-off capture.
The normal fixture also produced identical pixels with Hi-Z on and off,
confirming no false culling.

### Filtered Turismo validation

A disposable hardlinked copy under `build/phase11g-turismo` used the project's
actual landscape semantics: dark `base` terrain is asphalt and only the painted
`grass` layer permits vegetation. All 15 recipes used the Phase 11E.1 filter
(`AllowedLayers = ["grass"]`, `ExcludedLayers = ["base"]`,
`MinAllowedWeight = 0.5`, `ExcludedThreshold = 0.05`,
`DensityFromWeight = 0.25`, `EdgeClearance = 0.75`).

With `GPUResident.Enabled = true`, `GPUDrivenSelection = true`,
`HiZOcclusion = true`, `ImpostorDistance = 0` and `HysteresisMeters = 0`:

- 2,494 grass-only placements; dark asphalt remained clear.
- GPU-driven selection active, no fallback; Hi-Z active (10 levels, 10 build
  dispatches/frame).
- 0 selection-list upload bytes; 1,440 batch-parameter bytes/frame.
- 33 color / 168 shadow draw commands; 201 indirect draws; 0 culled candidates
  from the validated camera (all visible trees were unoccluded).
- `VK_LAYER_VALIDATE_SYNC=1`: exit 0, **0** VUID / Validation Error /
  SYNC-HAZARD messages; clean shutdown.

### Test runs

- Debug full suite: **26/26 passed**.
- Release full suite: **26/26 passed**.
- Installed SDK regression: passed in Debug and Release.
- `VK_LAYER_VALIDATE_SYNC=1` Grove render test (Hi-Z, MSAA rebuilds, edits,
  fallback and project lifecycle): exit 0, **0** validation/sync messages.
- Disposable filtered Turismo Hi-Z run under synchronization validation: exit 0,
  **0** validation/sync messages, clean shutdown.

## Evidence screenshots

| Filtered Turismo with Hi-Z GPU-driven selection | Occluded fixture (wall in front of trees) |
| --- | --- |
| ![Turismo Hi-Z](images/grove/phase11g/01-turismo-hiz-gpu-driven.png) | ![Hi-Z occluder](images/grove/phase11g/02-hiz-occluder-validation.png) |

## Limitations

- Hi-Z affects GPU-driven **color** selection only. Shadow batches still use
  their cascade/area frusta; CPU-selected and legacy batches, impostors,
  foliage batches and non-Grove entities are unchanged.
- The test is single-pass and conservative using the minimum-depth pyramid.
  There is no two-phase occlusion, previous-frame temporal Hi-Z, or GPU
  compaction readback beyond the single per-frame culled counter.
- The pyramid is full-resolution at mip 0 and adds `R32_SFLOAT` storage for the
  chain plus per-mip storage views and descriptor sets to every view target.
  It is rebuilt every frame after opaque geometry and incurs a dynamic-rendering
  split while active.
- `hiZCulledCandidates` is a previous-completed-frame, per-batch candidate count
  and is zero on the first frame or when Hi-Z is not active. No synchronous GPU
  readback is performed.
- The pyramid covers the main render view only; auxiliary views do not render
  Grove and are unchanged. No Emscripten/WebGPU path was added.
- Voxel modernization, branch sculpting, biome authoring and later phases are
  not started.

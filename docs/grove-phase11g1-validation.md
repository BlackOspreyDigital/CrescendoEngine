# Grove Phase 11G.1 validation — Hi-Z correctness, performance and stabilization

Date: 2026-12-30. Repository: Crescendo. This is the focused
correctness/performance review of [Phase 11G](grove-phase11g-validation.md).
Hi-Z remains opt-in (`CullSettings::hiZOcclusion = false` by default) and no
phase 11F+ selection behavior was redesigned.

## 1. Executive summary

Confirmed and fixed five defects in the Phase 11G implementation:

1. MSAA depth resolve used `VK_RESOLVE_MODE_SAMPLE_ZERO_BIT`, which is not
   conservative for partially covered pixels. Hi-Z now uses
   `VK_RESOLVE_MODE_MIN_BIT` when the device reports it and falls back to
   Hi-Z-disabled when MIN resolve is unavailable.
2. Non-power-of-two mip dimensions used ceil halving and 2×2 reduction, which
   omitted odd trailing rows/columns relative to Vulkan's floor-halving mip
   dimensions. Pyramid dimensions, CPU dispatch sizes, reduction spans and
   cull mip selection now use Vulkan floor dimensions and complete source
   intervals.
3. The opaque-to-Hi-Z dependency transitioned depth for fragment sampling only;
   an explicit depth-write/depth-resolve → compute-read barrier is now issued
   before pyramid construction.
4. Hi-Z was tested before LOD batch filtering, evaluating each resident
   candidate once per LOD plan and inflating the reported counter 3× for the
   nine-tree fixture. The test now runs only for the LOD batch that would accept
   the candidate.
5. Requested Hi-Z with no draw plans no longer reports a false fallback.

Reversed-Z comparison semantics were found correct and retained: the pyramid
stores minimum (farthest) depth per tile and an instance is culled only when
`nearestZ + 1e-5 < tileDepth`. Equal/nearly-equal depth, background depth and
uncertain projections remain visible.

Full-resolution 1×/2×/4× MSAA screenshot parity is exact on the new occluder
fixture and on filtered Turismo. Release benchmarks on an RTX 3060 show a real
benefit only when rejection is high: dense visible forest costs about
+0.06–0.15 ms GPU frame time at 1080p, while 10k fully occluded instances save
about 1.83 ms at 1080p (1× MSAA). Hi-Z remains disabled by default.

## 2. Baseline and execution sequence

Phase 11F is `5331027`, `6f7fcda`, `69211d3`. Phase 11G was `f88a330`,
`9b3ce6e`, `286787a`.

Relevant files:

- Renderer: `src/servers/rendering/RenderingServer.cpp`,
  `src/servers/rendering/RenderingServer.hpp`
- Public Grove stats/settings: `include/crescendo/GroveVegetation.hpp`
- CPU reference helpers: `include/crescendo/GroveHiZ.hpp`
- Compute shaders: `src/shaders/grove_hiz.comp`, `src/shaders/grove_cull.comp`
- Serialization/UI: `src/IO/GroveSceneSerializer.cpp`,
  `src/servers/interface/EditorUI.cpp`
- Tests/fixtures: `tests/grove_hiz_test.cpp`,
  `tests/grove_hiz_parity_test.cpp`, `tests/grove_render_test.cpp`,
  `tests/fixtures/grove_vegetation_host/generate_project.py`,
  `tests/grove_benchmark.cpp`

Per-frame GPU sequence with Hi-Z active:

1. CPU prepares rows/batches/plans, resident slot uploads and per-frame batch
   parameters. Shadow cascades (`inputKind = 6`) and CPU fallback selection are
   unchanged and do not use Hi-Z.
2. Dynamic rendering starts the offscreen scene pass (`LOAD_OP_CLEAR`), draws
   skybox, project-opaque and opaque scene geometry. The scene depth target is
   `D32_SFLOAT`; MSAA depth is resolved into the 1× `sceneDepth` image.
3. The pass ends and stores attachments. A barrier makes `sceneDepth` visible
   to compute.
4. `grove_hiz.comp` runs once per mip level. Level 0 copies full-resolution
   resolved depth; each subsequent level reduces complete source intervals
   using reversed-Z minimum. Compute barriers separate levels and expose the
   full chain to culling.
5. `grove_cull.comp` runs for visible GPU-driven plans (`inputKind = 5`):
   species/variant filter, distance, conservative frustum AABB, LOD/crossfade
   selection and final batch-LOD match occur first, then the projected-AABB
   Hi-Z test. Survivors are compacted into batch output ranges and indirect
   draw counts are finalized.
6. Dynamic rendering resumes with `LOAD_OP_LOAD` on the same attachments and
   depth resolve mode; Grove indirect draws, impostors, foliage, transparent
   and lighting work continue normally.
7. The per-frame Hi-Z counter is cleared at command-buffer start and read back
   from a frame previously protected by its fence; no synchronous GPU wait is
   added.

LOD selection is therefore before Hi-Z testing; Hi-Z only rejects a candidate
for the LOD batch that would already have accepted it.

## 3. Confirmed defects and fixes

### MSAA depth resolve was not conservative

`beginViewportRendering` used `VK_RESOLVE_MODE_SAMPLE_ZERO_BIT` for depth
resolve. With reversed Z, sample zero can contain a nearer occluder while
another sample is uncovered background, causing a partially covered pixel to
resolve to the occluder and falsely hide geometry visible through another
sample.

Fix: `createViewportResources` queries
`VkPhysicalDeviceDepthStencilResolveProperties::supportedDepthResolveModes`.
When Hi-Z is active and MSAA is used, depth resolves with
`VK_RESOLVE_MODE_MIN_BIT` (the farthest sample, conservative for reversed Z).
If MIN resolve is unsupported, Hi-Z is reported as fallback and not executed;
`VK_RESOLVE_MODE_SAMPLE_ZERO_BIT` is never used for Hi-Z. Normal non-Hi-Z
rendering retains its previous resolve mode.

### Non-power-of-two mip reduction omitted trailing samples

The implementation used ceiling halving/descending ceil dimensions and a fixed
2×2 reduction. Vulkan mip dimensions are `max(1, floor(size / 2^level))`.
For example a 7-wide source has mip width 3, and a 2×2 reduction of texel 2
only covered columns 4–5, omitting column 6.

Fix: `grove_hiz.comp` maps each destination texel to
`[(gid * source) / dest, ((gid + 1) * source) / dest)` and reduces every
source texel in that complete interval. Renderer dispatch dimensions and cull
mip dimensions use floor halving; cull tile mapping uses the same mip extent.

### Missing compute read barrier for resolved depth

After the offscreen pass ended, `sceneDepth` was exposed for fragment sampling
but not for the Hi-Z compute read. Added an explicit same-layout barrier with
depth-write/color-resolve source stages and compute shader read destination.

### Redundant Hi-Z evaluation and inflated counter

Hi-Z ran before LOD/batch filtering. Every active resident slot was tested for
every LOD plan of its species/variant, even plans that would reject the slot
for a different LOD. In the original nine-tree fixture that produced 9 trees ×
3 LOD plans = 27 counter increments.

Fix: the test now follows the selected-batch match, so an instance is tested
once for the batch that would submit it (and twice only during crossfade).
The counter is documented as **candidate-batch rejections**, not unique
instances.

### False fallback when there are no draw plans

Hi-Z fallback was reported whenever the requested path had no draw plans.
Fallback is now only reported when there is work and the path is unavailable.

## 4. Reversed-Z correctness findings

Audited convention:

- Projection: `glm::perspective(radians(fov), aspect, farClip, nearClip)` with
  `GLM_FORCE_DEPTH_ZERO_TO_ONE` and Y-flip; near maps to 1, far maps to 0.
- Viewport depth range: `0..1`.
- Scene depth clear: `0.0` (background/far).
- Depth test: `VK_COMPARE_OP_GREATER_OR_EQUAL`.
- Pyramid reduction: minimum depth over complete footprint tiles, i.e. the
  farthest occluder (smallest reversed-Z value).
- Bounds depth: maximum NDC z over the eight projected corners, i.e. the
  nearest possible point.
- Occlusion comparison: `nearestZ + 1e-5 < tileDepth` (strict). Equality,
  near-equal values inside the bias, and background depth (`tileDepth == 0`)
  stay visible.
- A corner with `clip.w <= 1e-5`, depth outside `[0, 1]`, or completely
  offscreen bounds fail open.

CPU reference coverage in `tests/grove_hiz_test.cpp` verifies fully occluded,
fully visible, in-front, intersecting, equal-depth, nearly-equal, background,
partially covered, edge-clamped, near-plane-crossing, offscreen and
camera-surrounding cases.

## 5. MSAA correctness findings

- Pyramid level 0 reads the 1× `sceneDepth` resolve target.
- The resolve is `VK_RESOLVE_MODE_MIN_BIT` only when Hi-Z is active, MSAA is
  active, and the device supports MIN depth resolve.
- Hardware queried in validation (NVIDIA RTX 3060) reports
  `SAMPLE_ZERO`, `AVERAGE`, `MIN` and `MAX`; MIN is selected.
- Filename/shadows/legacy paths do not change.
- If MIN is unavailable, `hiZOcclusionFallback` is set and Hi-Z does not run.
- Fixture parity includes 1×, 2× and 4× MSAA; rendered scene crops are
  pixel-identical between Hi-Z on/off.

## 6. Odd-dimension reduction findings

CPU reference checks all requested dimensions: `1x1`, `1x7`, `7x1`, `3x3`,
`5x3`, `7x5`, `17x9`, `641x479`, `1279x719`, `1366x768`, `1920x1080`,
`2560x1440`, `3440x1440`, `3840x2160`. For each level the span function is
verified contiguous with no missing tail, and background samples placed on
the final row, final column and corners propagate to the root.

GPU parity also exercises real full-resolution odd render targets `641x479`
and `1279x719`, in addition to even targets.

## 7. Projected bounds findings

- Bounds come from `Vegetation::ComputePlacementBounds`: all prepared LOD
  bounds, placement yaw and uniform scale, transformed to world space, plus
  wind rotation/flutter envelope. Instance translation uses the camera-relative
  double-precision anchor split.
- Mesh-section bounds are conservatively covered by the union of prepared LOD
  mesh bounds; no per-section shader bound was introduced.
- Projection tests all 8 corners. Any behind-eye/near-plane uncertainty fails
  open. Camera-inside-bounds therefore fails open.
- Screen NDC bounds are clamped to the viewport; pixel coordinates map through
  floor mip dimensions and complete footprint spans. The selected mip is the
  coarsest level where the footprint fits in at most 2×2 tiles; every covered
  tile is fetched with minimum depth.
- Fixture parity includes a wall gap, thin post, diagonal occluder, partially
  occluded side columns, high-speed camera movement, and deterministic wind
  time (`SetSimulationTimeOverride(0.5)`).

## 8. Synchronization and resource lifetime findings

- Depth/color/reflection attachments are stored and reloaded across the pass
  split; the pass is only split when Hi-Z is active.
- Depth layout is `DEPTH_STENCIL_READ_ONLY_OPTIMAL` for pyramid level-0
  sampling and compute-read access is synchronized from depth write/resolve.
- Each pyramid level has a storage view and descriptor set; barriers separate
  compute writes from subsequent level reads and from cull sampling.
- Cull compute reads Hi-Z depth in `GENERAL` layout, writes compacted instance
  and indirect buffers, then the existing barrier exposes them to vertex/input
  and draw-indirect stages before resumed rendering.
- Counter readback uses the fence already waited for the frame; no new queue or
  device idle wait was added. Existing viewport resize still uses the
  pre-existing device-idle rebuild path.
- `VK_LAYER_VALIDATE_SYNC=1` debug runs reported zero VUID, Validation Error or
  SYNC-HAZARD messages for render, parity and filtered Turismo pass.

## 9. Counter semantics

`RenderStats::hiZCulledCandidates` is read back one frame later from the
per-frame counter buffer. It counts atomic rejections from `grove_cull.comp`
for GPU-driven visible plans (`inputKind = 5`) whose candidate passed
species/variant, distance, frustum and final LOD-batch selection, and whose
projected AABB was rejected by Hi-Z.

It is **not** a unique-instance count. A crossfading instance can be tested in
two LOD batches. Shadow candidates, CPU-selected residents, legacy instances
and impostors do not contribute. The counter resets with `vkCmdFillBuffer`
each frame; there is no overflow in normal operation (maximum candidate-batch
tests are bounded by resident capacity × visible LOD batches).

Spectra labels this as “culled candidate-batch tests (prev frame)” so the UI
matches the field meaning.

## 10. GPU memory accounting

Allocation is one `VK_FORMAT_R32_SFLOAT` optimal-tiling image per
`ViewRenderTargets` with `STORAGE_BIT | SAMPLED_BIT`, full-resolution base and
a full mip chain (`floor(log2(max(width,height))) + 1`). It is allocated for
the main view target even while Hi-Z is disabled; there is one view target in
the current renderer, not a per-frame copy. Each mip has one storage `VkImageView`
and one descriptor set containing two descriptors (source sampler + destination
storage); the scene descriptor sets add one combined-image-sampler binding per
frame in flight.

Measured with `vkGetImageMemoryRequirements` on the validation GPU (`R32_SFLOAT`,
mips 11 at ≤1080p and 12 at >1080p):

| Resolution | Mip count | Logical texel bytes (all mips) | Vulkan allocation bytes | Mip 0 bytes |
| --- | ---: | ---: | ---: | ---: |
| 1280×720 | 11 | 4,915,052 | 5,355,520 | 3,686,400 |
| 1920×1080 | 11 | 11,058,620 | 12,374,016 | 8,294,400 |
| 2560×1440 | 12 | 19,660,652 | 21,084,160 | 14,745,600 |
| 3440×1440 | 12 | 26,418,792 | 28,368,896 | 19,814,400 |
| 3840×2160 | 12 | 44,236,220 | 45,797,376 | 33,177,600 |

Descriptors: 2× mip count per view (22 at ≤1080p, 24 at >1080p) for pyramid
sampling/storage, plus one scene descriptor binding per frame. The image is
retained while Hi-Z is disabled (45.8 MiB at 4K) and destroyed on view-target
destruction/resize. It is not duplicated per frame.

This disabled-state retention is a documented limitation rather than a
correctness defect; avoiding it would require lazy target/descriptor rebuilds
and was not changed without measured pressure.

## 11. Performance benchmarks

Hardware / environment:

- GPU: NVIDIA GeForce RTX 3060, device ID 0x2504, discrete GPU
- Driver reported by Vulkan: 620.73.4.0; Vulkan instance 1.4.363, device 1.4.357
- Build: CMake Release (`-O3 -DNDEBUG`)
- VSync: off; validation layers off for benchmarks
- Wind deterministic override 0.5 s; 1920×1080 unless stated; 30-frame warmup
- 300 measured frames for primary configurations; MSAA 4× run 200 frames;
  50k/100k fallback runs 120 frames
- Timestamps available: yes (`VK_QUERY_RESULT_64_BIT`, async query pool)
- GPU timing is reported with CPU frame time separately; GPU opaque includes
  skybox + opaque scene; Hi-Z build includes pass-end transition, depth sync and
  recursive pyramid dispatches. Resume overhead is not isolated.

The 50k/100k runs reported below are CPU-fallback runs: the current
GPU-driven output capacity reserves per-variant/LOD visible and shadow ranges
(maximum `131072` entries), which with 3 LODs × 2 copies limits fully resident
GPU-driven population to about 21,845 instances. `HiZOcclusion` therefore
reports fallback (`hiZ_fallback = true`) at 50k/100k; these rows document the
limit, not a Hi-Z speedup. 250k exceeds `Grove::MaxGroveInstances` (131072)
and was not claimed as a GPU-driven benchmark.

### Scene/population comparison (Release, 1080p, 1× MSAA)

| Scenario | Instances | Rejections | GPU frame p50/p95/p99 off (ms) | GPU frame p50/p95/p99 on (ms) | Δ p50 | Hi-Z build p50 (ms) |
| --- | ---: | ---: | --- | --- | ---: | ---: |
| Open dense visible | 2,500 | 0 (0%) | 3.335 / 3.958 / 4.229 | 3.488 / 4.225 / 4.407 | +0.153 | 0.098 |
| Open dense visible | 10,000 | 0 (0%) | 4.932 / 5.530 / 5.635 | 4.988 / 5.640 / 5.839 | +0.056 | 0.098 |
| Full occluded forest | 2,500 | 2,245 (89.8%) | 2.114 / 2.694 / 2.997 | 1.881 / 2.305 / 2.718 | −0.233 | 0.115 |
| Full occluded forest | 10,000 | 8,662 (86.6%) | 3.604 / 4.204 / 4.309 | 1.774 / 2.195 / 2.580 | −1.830 | 0.112 |
| Partial occlusion | 2,500 | 951 (38.0%) | 2.783 / 3.221 / 3.573 | 2.749 / 3.297 / 3.516 | −0.034 | 0.103 |
| Partial occlusion | 10,000 | 3,993 (39.9%) | 4.085 / 4.930 / 5.148 | 3.598 / 4.246 / 4.411 | −0.487 | 0.103 |
| High-speed traversal (`traverse300`) | 10,000 | 0 (0%) | 4.310 / 5.428 / 5.643 | 4.378 / 5.428 / 5.762 | +0.068 | 0.098 |

GPU opaque p50 remained ~0.052–0.055 ms for open and ~0.34–0.70 ms for occluded
runs; Grove color render p50 dropped from 1.761 to 0.000 ms at 10k full
occlusion and from 2.527 to 1.803 ms at 10k partial occlusion. CPU frame p50
for the full occluded 10k run was 5.512 ms off vs 5.624 ms on (CPU timing is
not a GPU benefit signal).

### Resolution sensitivity (2,500 fully occluded, 1× MSAA)

| Resolution | GPU frame p50 off/on (ms) | Δ p50 | Hi-Z build p50 (ms) | Rejections |
| --- | --- | ---: | ---: | ---: |
| 1280×720 | 1.474 / 1.067 | −0.407 | 0.060 | 2,259 |
| 1920×1080 | 2.114 / 1.881 | −0.233 | 0.115 | 2,245 |
| 2560×1440 | 3.106 / 2.861 | −0.245 | 0.200 | 2,238 |
| 3440×1440 | 3.898 / 3.857 | −0.041 | 0.415 | 2,363 |
| 3840×2160 | 5.919 / 5.662 | −0.257 | 0.545 | 2,230 |

Hi-Z fixed cost grows roughly linearly with resolution (0.06 ms at 720p to
0.55 ms at 4K). At 3440×1440 the measured saving is within frame noise when
the occluded population is only 2,500.

### MSAA and filtered Turismo

| Run | GPU frame p50 off/on (ms) | Δ p50 | Hi-Z build p50 (ms) | Notes |
| --- | --- | ---: | ---: | --- |
| Full occluded 2,500, 1080p, 4× MSAA | 2.719 / 2.646 | −0.073 | 0.366 | MIN depth resolve active; 2,245 rejections |
| Filtered Turismo, 800×450, 1× MSAA (Release) | 5.999 / 6.070 | +0.071 | 0.032 | 2,494 grass-only candidates, 0 culled, 0 upload |

Filtered Turismo disposable variant validation:

- Project copy under `build/phase11g1-turismo`; production project was not
  modified.
- All 15 recipes filtered to `AllowedLayers = ["grass"]`,
  `ExcludedLayers = ["base"]`, `MinAllowedWeight = 0.5`,
  `ExcludedThreshold = 0.05`, `DensityFromWeight = 0.25`,
  `EdgeClearance = 0.75`; dark `base` is asphalt.
- 2,494 placements, 426 cells; GPU-driven selection active (2,494 candidates,
  30 batches), no resident/selection upload bytes, 1,440 batch-parameter
  bytes/frame; Hi-Z active at 10 levels/10 builds; 33 color / 168 shadow draws,
  201 indirect draws.
- Hi-Z on/off screenshot crop: **0 differing pixels** (800×450 render,
  deterministic simulation time 0.5 s, editor panels excluded).
- `VK_LAYER_VALIDATE_SYNC=1`: 0 VUID / Validation Error / SYNC-HAZARD messages.

### Performance decision

- Fixed Hi-Z cost is measurable even with zero rejection: 0.098 ms build and
  +0.056 to +0.153 ms total GPU frame at 1080p/10k open, rising to 0.545 ms
  at 4K.
- Measured crossover is roughly 40% candidate-batch rejection for 10k
  instances at 1080p (`−0.487 ms`); at 38% and 2,500 instances the difference
  is noise (`−0.034 ms`). ~87–90% rejection yields a large saving
  (`−1.83 ms` at 10k).
- Mesh complexity and resolution have not been isolated from instance count in
  this run; the fixture uses an 8-triangle LOD0 tree. Mesh complexity is
  expected to increase the benefit when rejected draws are dense, but that is
  unmeasured.
- Keep Hi-Z disabled by default; no automatic enablement policy is added.

## 12. Regression validation

After final fixes:

- Debug full CTest: **28/28 passed**.
- Release full CTest: **28/28 passed**.
- Debug and Release installed SDK validation: passed (including `GroveHiZ.hpp`
  self-containment/probe).
- `crescendo_grove_hiz_test`: passed (all odd/resolution dimensions, reduction
  propagation, projection and comparison cases).
- `crescendo_grove_hiz_parity_test`: passed at 641×479 1×, 641×479 4×,
  1279×719 1×, 1366×768 1× dynamic traversal, 640×480 2×; screenshot scene
  crops are pixel-identical (0 max diff, 0 differing pixels).
- `crescendo_grove_render_test`: passed, including serializer validation,
  MSAA rebuild/fallback acceptance, resident edits, streaming and fallback.
- Filtered Turismo disposable integration: passed, screenshot parity exact;
  production assets preserved.
- `VK_LAYER_VALIDATE_SYNC=1`: Grove render, Hi-Z parity and filtered Turismo
  runs exit 0 with **0** VUID / Validation Error / SYNC-HAZARD occurrences.
- `git diff --check`: clean.

Existing paths retained: Hi-Z disabled, CPU-selected, legacy instanced,
GPU-driven resident, shadows, impostors, persistent residency, surface-aware
scatter and incremental streaming/paint invalidation.

## 13. Remaining limitations

- Hi-Z retains a full mip pyramid allocation even when disabled (up to ~45.8
  MiB at 4K); it is not per-frame duplicated.
- GPU-driven output capacity limits fully resident 3-LOD + shadow populations
  to ~21k instances; 50k/100k benchmarks therefore fall back to CPU selection.
- No `VK_RESOLVE_MODE_MIN_BIT` path is exercised on hardware that lacks it;
  the fallback path is code-reviewed and covered by stats/configuration logic
  but was not forced on the validation GPU.
- Large-population 250k GPU-driven measurements are impossible under the
  current 131072 resident limit.
- Benchmarks are single-GPU, single-driver measurements; no claim is made for
  other GPUs or software Vulkan.
- Hi-Z runs after LOD selection, so rejection is per candidate-batch entry;
  crossfade can test two entries per instance.

## Evidence

| Filtered Turismo with Hi-Z | Hi-Z gap/thin-occluder fixture |
| --- | --- |
| ![Turismo Hi-Z](images/grove/phase11g1/01-turismo-hiz-filtered.png) | ![Hi-Z gap fixture](images/grove/phase11g1/02-hiz-gap-fixture.png) |

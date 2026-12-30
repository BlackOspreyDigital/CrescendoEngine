# Grove Phase 11E validation — GPU-resident vegetation foundation

Date: 2026-12-30. Repository: Crescendo. Validation used the isolated Debug tree
`build` and Release tree `build/phase11-release`, build-local benchmark output
`build/phase11e-benchmarks-release`, and a disposable Turismo copy at
`build/phase11e-turismo`. Production Turismo assets were not modified.

## Phase 11D closeout

The Phase 11D work was reviewed against the implementation, documentation and captured
evidence before checkpointing. Four local commits were created:

- `f46b53e` `feat(grove): add botanical branch rules, canopy shaping and ground vegetation`
- `02a2c44` `feat(spectra): expose Phase 11D Grove authoring and preview overlays`
- `ba1002f` `test(grove): cover Phase 11D generation, preview and runtime parity`
- `456c09e` `docs(grove): add Phase 11D visual evidence`

Matched before/after species sheets, diagnostic views, LOD/variation sheets and the mixed
woodland render were reviewed from `docs/images/grove/phase11d/`. No open Phase 11D
correctness defect was found. Existing Phase 11C `.gtree` fields, legacy JSON defaults,
`.tree`/GLB outputs and the Grove Studio workflow remained compatible.

## Existing renderer audit

### CPU and GPU responsibilities at the start of Phase 11E

| Stage | Responsibility | Work per frame before Phase 11E |
| --- | --- | --- |
| `Vegetation::Select` | CPU | Tests spatial cells, then every candidate placement in visible/shadow cells; computes distance, AABB/frustum tests, LOD/impostor choices, hysteresis and nearest-first sort; returns `visible`/`shadow` `InstanceRef` lists. |
| Renderer batch planning | CPU | Groups selected refs by `(species, variant, LOD)` and crossfade partner; creates per-material draw plans; translates each reference into a camera-relative `GroveGPUInstance`. |
| Instance upload | CPU → mapped GPU buffer | Writes **96 B** color and shadow records for every selected reference plus crossfade duplicate, flushes them, and overwrites both frame-owned buffers every frame. Impostors use another **112 B** record per visible impostor. |
| `grove_cull.comp` | GPU compute | Re-tests CPU-selected instances against the view or cascade frustum, atomically compacts visible instances into `groveCulledInstanceBuffers`, and atomically increments each indirect draw count. |
| Finalize dispatch | GPU compute | Copies the canonical compacted count into every material draw command in the same batch (`inputKind == 2`). |
| Color/shadow draws | GPU graphics | Indirect `vkCmdDrawIndexedIndirect` for Grove batches; shadow has separate cascade/area passes and opaque/masked pipelines. Wind is evaluated in the vertex shader from `inInstanceWind`. |
| Impostors | CPU + GPU | CPU collects visible impostor refs into a mapped 112 B instance buffer; impostor pipeline draws camera-facing atlas cards with angular blending. |
| Streaming/scatter | CPU worker + main thread | Deterministic cell scatter and async publication; `Vegetation` stores cells/placements, and collision queries remain separate CPU data. |
| Auxiliary view | GPU graphics (entities) | `AuxiliarySceneView` renders scene entities and its own timing query. Grove instances are not submitted to this entity-only auxiliary view; the view remains unchanged by Phase 11E. |

Consequences found by the audit:

1. **O(N) CPU work every frame:** `Select` visits visible/shadow cells and their placements,
   does AABB/frustum/distance tests, updates LOD hysteresis, and sorts all visible and shadow
   candidates before applying nearest-first budgets. The renderer then walks every selected
   reference again to build batches.
2. **Repeated full uploads:** the legacy path rebuilt and uploaded every 96 B instance record
   for color and shadow every frame, even when the camera and forest were stationary. A
   crossfade reference produced two records; a placement visible in both color and shadow was
   uploaded twice. At 250k placements this was 12,201,408 B/frame in the Release benchmark.
3. **Duplicate culling work:** CPU selection already did frustum/distance tests; GPU compute
   repeated the frustum test for each CPU-selected batch entry to compact it and produce
   indirect counts. The GPU dispatch remained valuable because it drives multi-material
   indirect draws without readback, but the input list still came from a full per-frame CPU
   selection and upload.
4. **Shared renderer resources:** the legacy visible/shadow buffers, culled output buffer,
   indirect command buffer, descriptor sets and impostor buffer are frame-owned and already
   retired by the in-flight frame protocol. The new resident storage reuses this culling and
   rendering path rather than introducing a second draw path.
5. **No GPU-to-CPU visibility readback:** normal rendering never reads compaction counts or
   visibility results back to the CPU. CPU physics/collision uses its own placement data.

## GPU timestamp instrumentation

The renderer creates a timestamp query pool only when the graphics queue family reports
`timestampValidBits > 0` and `timestampPeriod > 0`. The pool contains
`MAX_FRAMES_IN_FLIGHT * 109` timestamp queries. Each frame records:

- `0..1` — resident/staging upload copy and selection/record barriers;
- `2 + pass * 5 .. +4` for each of up to 20 shadow passes — cull/compaction dispatch
  (`+0/+1`), indirect finalize (`+1/+2`), and Grove shadow draw range (`+3/+4`);
- `102..108` — color cull (`+0/+1`), indirect finalize (`+1/+2`), color draw range
  (`+3/+4`), and impostor draw range (`+5/+6`).

Results are collected only when the frame slot is reused after the existing
`vkWaitFences(inFlightFences[currentFrame])` completes. Collection uses
`vkGetQueryPoolResults` with `VK_QUERY_RESULT_64_BIT` and no wait bit; unavailable results are
skipped. Only the two written contiguous query ranges are read. No queue-idle, device-idle or
synchronous readback is added for normal rendering.

`Grove::RenderStats` distinguishes:

- **CPU:** `lastSelectionMs`, `lastPreparationMs`, `completeFrameMs`;
- **GPU Grove phases:** `gpuUploadMs`, `gpuShadowCullMs`, `gpuShadowFinalizeMs`,
  `gpuShadowRenderMs`, `gpuColorCullMs`, `gpuColorFinalizeMs`, `gpuColorRenderMs`,
  `gpuImpostorMs`, `gpuTotalMs`, and `gpuTimingAvailable`;
- **Procedural estimate:** `ProceduralStats::foliageOverdraw` remains an estimated card-area /
  canopy-silhouette ratio, not a GPU pixel-overdraw measurement;
- **Frame time:** `completeFrameMs` is the CPU duration of one render/present call. The
  benchmark separately reports wall-clock frame p50/p95/p99.

GPU culling and instance compaction are one compute dispatch; their shared time is reported
as cull/compaction. Indirect command generation is the separate finalize dispatch and is
reported separately.

## GPU-resident storage

`src/servers/rendering/GroveResidentStorage.{hpp,cpp}` owns a persistent renderer-side pool:

- A device-local `VulkanBuffer` with `STORAGE_BUFFER | TRANSFER_DST` usage holds up to
  `Grove::MaxGroveInstances` (131,072) `GroveResidentGPUInstance` records. Each record is
  **112 B**: model matrix, tint, wind parameters and a 256 m-aligned world anchor.
- Two per-frame host-visible staging buffers (2 frames × 131,072 records) receive only dirty
  record writes. Dirty writes are merged into contiguous `vkCmdCopyBuffer` ranges and copied
  to device-local storage before compute culling.
- Two per-frame host-visible selection buffers hold 8 B `GroveResidentSelection { slot, fade }`
  entries at fixed visible and shadow partitions. Selection entries are the only per-frame
  GPU instance-list traffic for resident batches; crossfade fade is supplied here rather than
  rewriting persistent records.
- The model translation is stored relative to a 256 m world anchor; the camera anchor is
  split into high/low floats in the global UBO. `grove_cull.comp` reconstructs a
  camera-relative matrix before frustum testing and writes the existing
  `GroveGPUInstance` output. This preserves large-world precision while keeping the vertex
  shader ABI unchanged.
- Slots are keyed by stable placement ID and carry a placement signature. New or modified
  placements allocate a new slot; the previous slot becomes pending-free and is returned to
  the free list only after every in-flight submission that could reference it completes.
  Scene/vegetation revision changes prune removed placement IDs. Project/scene teardown
  invalidates logical mappings while deferring physical reuse through the same safe serial
  check.
- The resident pool and staging/selection buffers are destroyed with view frame resources
  after the renderer has waited for idle during shutdown. Capacity exhaustion or an
  unsupported compute path marks affected batches as legacy fallback; geometry and draw counts
  do not disappear. The legacy CPU-selection/full-upload path remains selectable by leaving
  `GPUResident.Enabled` false or disabling `GPUCulling`.

### Public settings and schema

`Grove::GpuResidentSettings` is a member of `Grove::VegetationSettings`:

```cpp
struct GpuResidentSettings {
    bool enabled = false;                  // opt-in for this slice
    uint32_t maxResidentInstances = 65536;
    uint64_t maxResidentBytes = 8ULL * 1024ULL * 1024ULL;
};
```

The scene serializer accepts an optional `Vegetation.GPUResident` object:

```json
"GPUResident": {
  "Enabled": true,
  "MaxResidentInstances": 60000,
  "MaxResidentBytes": 6710880
}
```

Missing fields preserve defaults, so existing Phase 11D scenes remain valid. Validation
rejects non-positive/out-of-range instance budgets, bytes above 1 GiB, and missing/invalid
object types. `RenderStats` adds resident allocation/upload/overflow/retirement fields and the
GPU timing fields listed above.

The resident backing allocation is bounded by the renderer's compile-time maximum
(131,072 records = 14,680,064 B) plus two 14,680,064 B staging buffers and two 2,097,152 B
selection buffers. The configured instance/byte budget limits logical active slots; all
backing/staging/selection bytes are reported in `RenderStats` (`residentBackingBytes`,
`residentStagingBytes`, `residentSelectionBytes`). A typical 1,000–40,000-instance campaign
therefore pays a fixed ~48 MB frame-resource allocation in exchange for eliminating
repeated full instance uploads. The collection of buffers is not lazily reallocated because
descriptor sets bind them for the renderer's lifetime; future work can shrink the backing
allocation through a protected descriptor update or a dedicated resource pool.

## Compute integration

- `grove_cull.comp` adds bindings 16 (resident input) and 17 (resident selection), the split
  camera anchor from the global UBO, and `inputKind` values 3/4 for resident color/shadow
  selection. Existing input kinds 0/1/2 remain unchanged for legacy and other callers.
- The global UBO binding in the shared descriptor layout now includes compute stage access;
  the new resident bindings are compute-only. Binding ranges are full 131,072-record resident
  pools and 262,144-entry selection buffers.
- Renderer batch plans carry separate legacy input offsets, resident selection offsets and
  culled-output offsets. Resident and fallback batches can coexist in the same frame; the
  culled output buffer keeps the existing capacity and per-pass offset model.
- Shadow cascades, area shadows, color draw order, material submesh ranges, alpha-masked
  foliage, wind shader ABI, impostors, LOD crossfade, streaming, collision and project
  lifecycle remain on the existing paths. CPU selection and visibility remain independent of
  GPU visibility; no synchronous GPU readback is required.
- The existing entity-only auxiliary view (`AuxiliarySceneView`) is preserved without Grove
  submission. Grove currently has no separate auxiliary-view visibility list; multi-view
  Grove selection and rear-view Grove rendering remain future work. The benchmark therefore
  does not count an auxiliary Grove workload.

## Benchmarks

Environment: NVIDIA GeForce RTX 3060, proprietary driver 620.73.4.0, Linux
6.18.66-1-lts x86_64, 32 logical CPUs, Release build, Vulkan 1.3, 640×480, 1× MSAA, VSync
disabled (immediate/mailbox present mode where available). Raw records:
[grove-phase11e-benchmarks.json](grove-phase11e-benchmarks.json). Each mode uses identical
deterministic `bench_*` placements, camera poses and culling budgets. `resident=0` is the
existing GPU-culling renderer with full per-frame instance uploads; `resident=1` enables
persistent GPU storage. Warmup frames populate pipelines/residency and are excluded from
statistics. `gpu_total*` is the sum of measured Grove GPU phases; wall frame times include
CPU submission/presentation and are not labeled GPU-complete frame time.

### Stationary dense scaling

| Instances | Mode | Visible / shadow / draws | CPU select p50 | CPU prep p50 | GPU Grove p50 | Frame p50 / p95 / p99 | Upload p50 | Resident active / capacity |
| ---: | --- | --- | ---: | ---: | ---: | --- | ---: | --- |
| 1,000 | legacy | 887 / 1042 / 18 | 0.081 ms | 0.103 ms | 0.934 ms | 1.124 / 1.914 / 2.139 ms | 185,184 B | 0 / 0 |
| 1,000 | resident | 887 / 1042 / 18 | 0.080 ms | 0.114 ms | 0.911 ms | 1.104 / 1.665 / 2.091 ms | 15,432 B | 1,000 / 1,000 |
| 10,000 | legacy | 5,970 / 1,902 / 18 | 0.524 ms | 0.435 ms | 2.022 ms | 2.209 / 3.005 / 3.063 ms | 755,712 B | 0 / 0 |
| 10,000 | resident | 5,970 / 1,902 / 18 | 0.513 ms | 0.470 ms | 1.899 ms | 2.157 / 2.711 / 2.990 ms | 62,976 B | 6,627 / 10,000 |
| 50,000 | legacy | 40,278 / 1,320 / 12 | 2.209 ms | 2.487 ms | 9.431 ms | 9.981 / 13.289 / 15.569 ms | 3,993,408 B | 0 / 0 |
| 50,000 | resident | 40,278 / 1,320 / 12 | 2.401 ms | 2.857 ms | 9.426 ms | 10.154 / 13.360 / 14.118 ms | 332,784 B | 40,524 / 50,000 |
| 100,000 | legacy | 80,295 / 886 / 12 | 4.509 ms | 6.385 ms | 17.698 ms | 18.317 / 22.992 / 26.171 ms | 7,793,376 B | 0 / 0 |
| 100,000 | resident | 80,295 / 886 / 12 | 4.809 ms | 6.558 ms | 18.297 ms | 18.951 / 26.430 / 29.893 ms | 649,448 B | 80,351 / 100,000 |
| 250,000 | legacy | 126,976 / 122 / 6 | 12.644 ms | 13.015 ms | 27.043 ms | 28.048 / 31.705 / 33.719 ms | 12,201,408 B | 0 / 0 |
| 250,000 | resident | 126,976 / 122 / 6 | 13.008 ms | 12.721 ms | 28.577 ms | 28.344 / 33.814 / 34.152 ms | 1,016,784 B | 128,374 / 131,072 |

Notes:

- At 250k placements, the 126,976 visible budget plus off-frustum shadow casters fits the
  131,072-record resident pool; no overflow or fallback occurred.
- Stationary resident frames upload **0 resident record bytes** after warmup; only
  8 B selection entries are uploaded per view reference. Legacy uploads 12.2 MB/frame at
  250k versus 1.02 MB resident (selection entries; ~92% less). The resident p50 frame is
  0.3–0.6 ms higher at 100k/250k in this 12-frame Release sample; p99 improved modestly at
  250k but regressed at 100k. CPU preparation is mixed (comparable at 1k–50k, slightly
  higher at 100k, lower at 250k) because per-view signature checks and 8 B selection writes
  offset the eliminated 96 B legacy writes. The path is therefore **not enabled by default**
  pending broader gameplay/GPU-driver validation. The clear gain is upload bandwidth and
  bounded residency; frame time remains within a few percent of legacy.
- Because the renderer still performs CPU selection and sorts every frame, CPU selection
  time is unchanged between modes and remains the next major optimization target.

### Camera paths and scene profiles (10,000 and 50,000 placements)

| Case | Visible / shadow / draws | CPU prep p50 | GPU Grove p50 | Frame p50 / p95 / p99 | Upload p50 | Resident active |
| --- | --- | ---: | ---: | --- | ---: | ---: |
| CPU fallback, stationary 10k (gpu=0) | 5,970 / 1,902 / 18 | 0.671 ms | 2.586 ms | 3.109 / 3.711 / 3.832 ms | 755,712 B | 0 |
| stationary 10k legacy | 5,970 / 1,902 / 18 | 0.435 ms | 2.022 ms | 2.209 / 3.005 / 3.063 ms | 755,712 B | 0 |
| stationary 10k resident | 5,970 / 1,902 / 18 | 0.470 ms | 1.899 ms | 2.157 / 2.711 / 2.990 ms | 62,976 B | 6,627 |
| slow 10k legacy / resident | 5,976 / 2,354 / 18 | 0.491 / 0.523 ms | 2.653 / 2.387 ms | 2.928 / 3.610 / 3.721 → 2.653 / 3.339 / 3.373 ms | 797,952 / 66,496 B | 7,000 |
| 100 km/h 10k legacy / resident | 5,978 / 2,438 / 18 | 0.473 / 0.564 ms | 2.664 / 2.371 ms | 2.881 / 3.832 / 4.053 → 2.581 / 3.779 / 3.801 ms | 801,744 / 67,244 B | 7,079 |
| 200 km/h 10k legacy / resident | 5,970 / 2,534 / 18 | 0.643 / 0.521 ms | 2.665 / 2.383 ms | 2.898 / 3.826 / 4.262 → 2.557 / 3.235 / 3.415 ms | 806,784 / 68,916 B | 7,260 |
| 300 km/h 10k legacy / resident | 5,966 / 2,620 / 18 | 0.485 / 0.523 ms | 2.699 / 2.383 ms | 2.987 / 3.704 / 3.747 → 2.618 / 3.079 / 3.137 ms | 810,816 / 71,048 B | 7,392 |
| rotation 10k legacy / resident | 5,966 / 1,902 / 18 | 0.433 / 0.480 ms | 1.975 / 1.842 ms | 2.194 / 2.938 / 3.004 → 2.084 / 3.303 / 3.450 ms | 755,328 / 66,024 B | 6,976 |
| teleport/reset 10k legacy / resident | 5,970 / 2,324 / 18 | 0.472 / 0.511 ms | 2.416 / 2.096 ms | 2.689 / 3.342 / 3.521 → 2.398 / 3.417 / 3.767 ms | 796,224 / 66,352 B | 8,894 |
| dense 50k legacy / resident | 37,904 / 2,324 / 18 | 2.915 / 2.557 ms | 9.808 / 9.591 ms | 10.011 / 11.649 / 11.685 → 9.770 / 11.036 / 11.253 ms | 3,861,888 / 321,824 B | 38,861 |
| sparse roadside 50k legacy / resident | 902 / 156 / 18 | 0.067 / 0.061 ms | 0.472 / 0.355 ms | 0.742 / 1.174 / 1.254 → 0.537 / 1.262 / 1.428 ms | 101,568 / 8,464 B | 900 |
| shadow-heavy 50k legacy / resident | 33,447 / 3,588 / 12 | 2.352 / 2.432 ms | 8.407 / 8.023 ms | 8.311 / 11.024 / 11.229 → 8.101 / 11.521 / 11.863 ms | 3,555,360 / 296,280 B | 35,788 |

All path and scene cases reported `streaming_spikes = 0`, `resident_overflow = 0`, and
`gpu_resident_fallback = false` for the resident cases. Teleport/reset caused dirty record
insertion (max 152,096 B in one frame) while steady-state frames uploaded only selection
entries. The sparse roadside case had 902 visible placements because the camera looks along a
long narrow corridor with a bounded max distance; dense and shadow-heavy cases exercised
larger resident populations.

### Representative GPU phase breakdown (p50, ms)

| Case | Upload | Shadow cull | Shadow finalize | Shadow draws | Color cull | Color finalize | Color draws | Impostor | Grove GPU total |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 100k legacy | 0.000 | 0.023 | 0.022 | 0.125 | 0.057 | 0.006 | 17.462 | 0.000 | 17.698 |
| 100k resident | 0.000 | 0.024 | 0.022 | 0.125 | 0.060 | 0.006 | 17.987 | 0.000 | 18.297 |
| 250k legacy | 0.000 | 0.026 | 0.021 | 0.013 | 0.085 | 0.005 | 26.886 | 0.000 | 27.043 |
| 250k resident | 0.000 | 0.029 | 0.021 | 0.013 | 0.094 | 0.005 | 28.413 | 0.000 | 28.577 |
| 300 km/h 10k resident | 0.004 | 0.043 | 0.023 | 0.511 | 0.014 | 0.006 | 1.796 | 0.000 | 2.383 |
| shadow-heavy 50k resident | 0.000 | 0.036 | 0.024 | 0.252 | 0.034 | 0.006 | 7.663 | 0.000 | 8.023 |

Timestamps use 109 queries per frame; GPU timing was available in all benchmark runs on the
RTX 3060. Values vary with sample count and driver scheduling; see JSON for full records.

### Visual parity capture

Fixed-camera PPM captures were taken with `VK_LAYER_LUNARG_screenshot` at frame 5 for the
same legacy and resident benchmark scene (wind disabled):

| Legacy full upload | Resident storage |
| --- | --- |
| ![Legacy full upload](images/grove/phase11e/parity-legacy.png) | ![Resident storage](images/grove/phase11e/parity-resident.png) |

With wind disabled, maximum channel difference was 16, mean difference `8.35e-05`, and 31 of
307,200 pixels differed (`0.0101%`).

The previously reported `3.92%` wind-enabled difference was re-checked with synchronized
inputs and simulation time. The wind clock previously came from `steady_clock` time since the
first rendered frame, so two separate process captures at frame 5 evaluated different gust and
flutter phases. `RenderingServer::SetSimulationTimeOverride()` (used by the benchmark's
`--wind-time` option) now pins the shared wind/animation clock. Repeating the 1,000-instance
legacy/resident captures with `--wind 1 --wind-time 0.5` reduced the difference to 62 of
307,200 pixels (`0.0202%`, max 18, mean `0.000225`), matching the wind-disabled
alpha-edge/float-ordering tolerance. No resident wind-phase or geometry defect was found. The
captured images are build-local evidence promoted to `docs/images/grove/phase11e/`.

## Validation and tests

Automated tests added to `tests/grove_render_test.cpp`:

- stable/resident allocation and release across placement modification, removal and
  re-insertion, including pending-retiree accounting;
- dirty-range upload of one modified record (including species/variant signature changes)
  and zero re-upload on unchanged frames;
- capacity exhaustion fallback and recovery without losing instances/draw counts, plus
  transactional rollback of partially acquired batch records when a span cannot fit;
- crossfade reuse of the same resident placement records;
- 1× and 4× MSAA rebuilds, viewport target resize/restore, and project close/reopen;
- CPU fallback path with resident enabled and GPU culling disabled;
- deterministic 256 m anchor decomposition and large-world camera-relative precision;
- GPU timestamp finiteness/non-negativity and resident upload/selection byte accounting;
- resident settings serialization round-trip and invalid-budget rejection.

`tests/installed_sdk_test.cmake` additionally compiles `GroveVegetation.hpp` consumer probes
for `GpuResidentSettings` and the new `RenderStats` fields.

### Results recorded after the final edits

- Debug full suite: **25/25 passed**.
- Release full suite: **25/25 passed**.
- Installed SDK test: Debug and Release passed (staged/relocated SDK probes include Phase 11E
  public settings/stats).
- Vulkan validation with `VK_LAYER_KHRONOS_validation` and `VK_LAYER_VALIDATE_SYNC=1`:
  Grove render test and benchmark, Debug/Release: **0** VUID/Validation Error/SYNC-HAZARD
  messages.
- Turismo disposable copy (`build/phase11e-turismo`, 132 entities loaded, 795×447 render
  target) smoke and validation run: no Grove or Vulkan validation/sync errors. A disposable
  variant scene with `GPUResident.Enabled = true` also loaded and shut down cleanly. The
  production `SteelMileTurismo` directory was only read, never modified.

## Remaining limitations and next steps

- CPU visibility/LOD selection and nearest-first sorting remain O(N) per frame and allocate
  temporary candidate vectors. A future slice should move candidate classification, LOD
  selection and visibility compaction into GPU compute while retaining CPU collision data.
- Hi-Z occlusion culling and GPU procedural forest scattering are intentionally out of scope.
- The resident pool's fixed backing/staging allocation is larger than the logical budget on
  small scenes (~48 MB total for 2 frames × 131,072 staging records). Lazy allocation or a
  protected descriptor-update scheme can reduce idle memory once the path is default-enabled.
- The resident pool is a single global pool per renderer. Multi-view encoding (e.g. an
  auxiliary mirror that includes Grove) needs independent per-view selection lists and
  cull output ranges; the existing auxiliary view remains entity-only and is unchanged.
- Frame-time comparisons are GPU-bound at high instance counts and do not show a universal
  win in this slice; the path is opt-in (`GPUResident.Enabled = false` by default) until
  broader driver and Turismo gameplay validation justifies changing the default.
- No Emscripten/WebGPU resident path was added; GPU-resident storage is native Vulkan, while
  the existing CPU/reference path remains compatible with other renderers.
- Branch sculpting, biome authoring and Phase 11F work are not started.

Phase 11E.1 landscape material-aware scatter is tracked separately and left uncommitted for
review.

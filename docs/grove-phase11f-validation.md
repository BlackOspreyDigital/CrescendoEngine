# Grove Phase 11F validation — GPU-driven visibility and LOD selection

Date: 2026-12-30. Repository: Crescendo. This phase implements the
[Phase 11E](grove-phase11e-validation.md) next slice: moving resident candidate
classification, LOD selection and visibility compaction into compute while
retaining CPU collision data and the existing CPU selection fallback.

## Scope and activation

`Grove::GpuResidentSettings::gpuDrivenSelection` is an opt-in boolean, default
`false`. It is serialized under `Vegetation.GPUResident.GPUDrivenSelection` and
is rejected by the scene serializer when non-boolean. Existing scenes and the
CPU selection path remain unchanged.

The native renderer uses the GPU-driven path when all of the following hold;
otherwise the existing CPU `Vegetation::Select` path runs and
`RenderStats::gpuDrivenFallback` is set:

- `GPUResident.Enabled`, `GPUCulling` and `GPUResident.GPUDrivenSelection` are
  enabled;
- the native GPU culling pipeline and resident backing buffers are ready;
- `impostorDistance <= 0` (impostor LOD/atlas selection remains on the CPU
  path in this first slice);
- every renderable placement fits the resident capacity and both
  `maxVisibleInstances` and `maxShadowInstances` budgets (so the CPU path's
  nearest-first budget drop is never needed);
- conservative per-batch output ranges and the indirect-command/parameter
  budgets fit (`MaxGroveInstances`, `MaxGpuBatchParams = 4096`,
  `MAX_GROVE_INDIRECT_COMMANDS = 8192`);
- the scene's Grove materials fit `MAX_ENTITIES`.

If any check fails, the renderer falls back cleanly to the Phase 11E CPU
selection path without losing residual resident slots or geometry.

## GPU-driven resident data

`src/servers/rendering/GroveResidentStorage.{hpp,cpp}` gains:

- **Per-slot metadata** (`GroveResidentMetadata`, 48 B): anchor-local world
  AABB min/max (using the same 256 m anchor as the 112 B resident record),
  species index, variant, variant LOD count and flags
  (`GroveResidentMetadataCastShadows`, `GroveResidentMetadataHasImpostor`).
- **Per-slot active list**: a compact list of active resident slots exposed
  through per-frame host-visible storage buffers, versioned so a previous
  in-flight frame keeps its own snapshot while new slots are added or retired.
- **Per-batch parameters** (`GroveGpuBatchParams`, 48 B): target species,
  variant and LOD, global LOD thresholds, crossfade width, maximum distance,
  screen-space reference height and screen-space LOD flag. Each frame owns a
  mapped parameter buffer with capacity 4096.

These buffers are flushed and transitioned with explicit host-write to
compute-read barriers in `GroveResidentStorage::RecordUploads`; resident record
and selection barriers retain the Phase 11E protocol. Existing dirty-range
resident record uploads and deferred slot retirement are unchanged.

## Compute selection and compaction

`src/shaders/grove_cull.comp` adds bindings 18 (resident metadata), 19 (active
slots) and 20 (batch parameters), plus input kinds 5 (color) and 6 (shadow).
For each dispatch over the active slot count:

1. The shader reads an active slot and its metadata, rejects non-matching
   species/variant batches and enforces the `castShadows` flag for shadow
   batches.
2. It reconstructs the camera-relative anchor, computes distance, rejects
   candidates beyond the pass distance (`maxDistance` or `shadowDistance`),
   and tests the per-slot AABB against the six supplied frustum planes using
   the same support-point test as `Grove::Frustum::IntersectsAabb`.
3. It computes the LOD tier from global thresholds, optional screen-space LOD
   scaling and the placement bounds height, then computes the dither crossfade
   pair and signed fade when `crossfadeMeters > 0`.
4. It accepts only the batch's target LOD (or crossfade partner), writes the
   camera-relative `GroveGPUInstance` into the batch's disjoint output range
   with the fade in `tint.a`, and atomically increments that batch's indirect
   draw count.
5. The existing finalize dispatch clamps the compacted count to the batch's
   reserved output capacity and copies it to every material sub-draw command.

CPU still owns collision/query data, material and draw-plan mapping, resident
slot allocation/metadata updates, impostor selection, and scene authoring. The
per-frame 8 B selection-list upload is eliminated for GPU-driven batches.

`RenderStats` adds:

- `gpuDrivenSelection`, `gpuDrivenFallback`
- `gpuDrivenCandidates`, `gpuDrivenBatches`
- `uploadedGpuBatchParamsBytes`
- `residentMetadataBytes`, `residentBatchParamBytes`

Because no synchronous GPU readback is performed, per-instance visible/shadow
counts are resolved on the GPU in this mode; `visibleDraws`/`shadowDraws` and
`gpuCullDispatches`/`gpuCullDraws` report emitted work while
`gpuDrivenCandidates` reports the active candidate count.

`Vegetation::PrepareSelectionData` and `Vegetation::PlacementBounds` expose the
lazy cell/bounds preparation needed by renderers that bypass `Select()`.

## Spectra integration

`Window → Grove Vegetation → GPU Culling & Forest Overview` adds:

- **GPU-Driven Selection & Compaction** toggle under **GPU-Resident Instance
  Storage**.
- Active/fallback status, candidate count, batch count and metadata/parameter
  memory diagnostics.
- The renderer stats area shows GPU-resolved draw counts instead of CPU
  visible/shadow counts when the GPU-driven path is active.

## Validation

### Automated coverage

`tests/grove_render_test.cpp` adds GPU-resident settings validation and
serialization coverage plus an opt-in GPU-driven scenario that verifies:

- the GPU-driven path activates with no CPU selection-list upload, no legacy
  instance upload and no resident record re-upload on stationary frames;
- batch parameters upload every frame and candidate/batch counts match the
  fixture;
- crossfade stays on the GPU-driven path;
- placement update/removal/restore dirty-upload and retire resident slots
  without leaving the GPU-driven path;
- lowering the visible budget falls back cleanly to CPU selection.

`tests/installed_sdk_test.cmake` also compiles consumer probes for the new
public setting and stats fields.

### Fixture pixel parity

A build-local harness rendered the nine-instance Grove fixture at 640×480 with
`SetSimulationTimeOverride(0.5)`, 1× MSAA and `hysteresisMeters = 0` in both
CPU-selected resident mode and GPU-driven mode. The captured frame 4 compared
**0 differing pixels out of 307,200** (max channel difference 0, mean 0.0).

Repeating with `lodDistances = {20, 60}` and `crossfadeMeters = 12` also
produced **0 differing pixels out of 307,200** (max 0, mean 0.0). Statistics:

| Mode | Resident | Driven | Candidates | Batches | Selection bytes | Batch param bytes | Dispatches |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| CPU-selected | yes | no | 0 | 0 | 144 | 0 | 15 |
| GPU-driven | yes | yes | 9 | 18 | 0 | 864 | 45 |

Both modes rendered the same visible/shadow draw ranges (6 color / 24 shadow
in the default fixture; 12 color / 48 shadow in the crossfade run); the
GPU-driven path dispatches all possible `(species, variant, LOD)` batches and
compacts zero-count batches on the GPU.

### Turismo disposable validation

A disposable project copy under `build/phase11f-turismo` (production Turismo was
only read) loaded 6 species, 15 recipes and **2,494 grass-only scattered
placements**. The disposable scene uses the project's actual landscape layers:
the dark base terrain is asphalt (`base`) and the painted `grass` layer is the
only permitted vegetation surface, using the Phase 11E.1 Surface filter
configuration (`AllowedLayers = ["grass"]`, `ExcludedLayers = ["base"]`,
`MinAllowedWeight = 0.5`, `ExcludedThreshold = 0.05`,
`DensityFromWeight = 0.25`, `EdgeClearance = 0.75`). The variant enables
`GPUResident.Enabled = true`, `GPUDrivenSelection = true`,
`ImpostorDistance = 0` and `HysteresisMeters = 0` for the GPU-driven test:

- GPU-driven selection active: `driven=1`, `driven_fallback=0`
- 2,494 candidates across 30 batches; the dark asphalt remains clear because
  no asphalt candidate satisfies the grass surface filter
- 2,494 resident slots; stationary frame resident upload **0 B**
- selection-list upload **0 B**; batch-parameter upload **1,440 B/frame**
- 33 color draw commands / 168 shadow draw commands; 102 cull dispatches;
  201 indirect draws
- no Vulkan validation or synchronization messages; clean shutdown

### Test runs

- Debug full suite: **26/26 passed**.
- Release full suite: **26/26 passed**.
- Installed SDK regression: passed in Debug and Release.
- `VK_LAYER_VALIDATE_SYNC=1` Grove render test (including GPU-driven path,
  crossfade, edit/retire and budget fallback): exit 0, **0** VUID / Validation
  Error / SYNC-HAZARD messages.
- Turismo GPU-driven disposable run: exit 0, clean shutdown, no validation or
  synchronization messages.

## Evidence screenshots

| Fixture parity frame (GPU-driven) | Turismo GPU-driven forest (grass-only; dark base is asphalt) |
| --- | --- |
| ![GPU-driven fixture](images/grove/phase11f/01-gpu-driven-selection-fixture.png) | ![Turismo GPU-driven](images/grove/phase11f/02-gpu-driven-turismo.png) |

## Limitations

- The GPU-driven LOD selection is stateless in this first slice: it reproduces
  the CPU tier/crossfade decisions for `hysteresisMeters = 0`, but does not
  carry per-placement hysteresis state across frames. The CPU path retains
  hysteresis and remains the default; enabling GPU-driven selection with
  non-zero hysteresis uses stateless LOD decisions.
- Impostor LOD/atlas selection, nearest-first global budget sorting, collision,
  streaming/scatter authoring and material/draw-plan assignment remain CPU-side.
  GPU-driven selection therefore engages only when candidates fit resident
  capacity and both instance budgets; larger or impostor-enabled scenes use the
  CPU selection path.
- No GPU visibility readback is performed. Per-instance visible/shadow counts
  are not available without adding an asynchronous readback path; batch
  parameters are uploaded every frame (small, bounded by 4096 entries).
- Batches are planned for all `(species, variant, LOD)` tiers in the scene;
  zero-count tiers still dispatch and allocate indirect draws. Larger species/
  LOD counts can exceed the indirect-command budget and fall back to CPU.
- Metadata and active-slot storage adds 48 B per resident slot per frame plus
  per-frame active-slot/parameter buffers (~8 MiB fixed overhead at the 131,072
  slot ceiling). No Emscripten/WebGPU GPU-driven path was added.
- Hi-Z occlusion, voxel modernization, branch sculpting, biome authoring and
  Phase 11F successor work are not started.

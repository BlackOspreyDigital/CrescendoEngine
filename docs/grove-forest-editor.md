# Grove forest editor, GPU culling and async streaming (Phase 6)

Phase 6 builds on [Grove scatter, collision and placement authoring](grove-scatter.md), [wind and LOD crossfades](grove-wind-lod.md) and [impostors and streaming](grove-impostors-streaming.md). It adds a native GPU-driven culling path for instanced Grove batches, worker-thread scatter preparation, expanded Spectra forest authoring controls and read-only validation against a disposable copy of the production Steel Mile: Turismo project.

## GPU-driven instance culling

`CullSettings::gpuCulling` (scene JSON `GPUCulling`, default `true`) enables a native Vulkan compute stage for Grove geometry batches:

- The CPU still performs spatial-cell selection, shadow-list selection, distance/LOD hysteresis, crossfade expansion and impostor selection. Uploaded per-batch instances are then culled per instance by `src/shaders/grove_cull.comp`.
- Each batch upload carries a conservative bounds radius (`GroveLodGPU::boundsRadius`, scaled per placement). The compute shader tests the camera-relative instance origin against six normalized frustum planes and compacts visible instances into `groveCulledInstanceBuffers`.
- The shader writes `instanceCount` into per-batch `VkDrawIndexedIndirectCommand` records in `groveIndirectBuffers`. Color and every cascade/area shadow pass use `vkCmdDrawIndexedIndirect` and the compacted vertex buffer, retaining the existing per-batch mesh/material/pipeline batching.
- Shadow culling uses the actual cascade or rectangular light-space frustum (`lightSpaceMatrices` / `areaShadowMatrices`), not the camera frustum. Output slices are reused sequentially between shadow passes and the color pass with compute-to-vertex-input and compute-to-indirect-read barriers.
- When `GPUCulling` is false, or the command capacity/pipeline is unavailable, the original direct CPU-selected `vkCmdDrawIndexed` path remains active (`RenderStats::gpuCullFallback` reports the fallback). Impostor billboards remain on their CPU-selected far-tier path in this phase.
- `RenderStats` exposes `gpuCulling`, `gpuCullFallback`, `gpuCullDispatches` and `gpuCullDraws`; the Spectra window displays both active/fallback state and dispatch/draw counts.

The GPU culling buffers are frame-owned, mapped only for command headers, flushed before submission, and destroyed with the other view-frame resources. `groveCullPipeline`/`groveCullPipelineLayout` follow the same explicit shutdown ordering as the other pipelines; descriptor bindings 12–15 are compute-only storage buffers and do not alter material texture bindings.

## Async scatter streaming

`StreamingSettings::async` (scene JSON `Streaming.Async`, default `false`) moves scatter candidate preparation off the render/update thread:

1. `Vegetation::UpdateStreaming` snapshots committed terrain heightfields, committed road spline footprints, species variant counts, recipes and manual-placement state on the main thread. No Scene, VkDevice, VkBuffer or renderer object crosses the worker boundary.
2. A worker thread calls the same deterministic `GenerateCellCandidates` routine used by synchronous rebuilds for requested cells inside `UnloadRadius + MinSpacing + CellSize`, plus currently resident/dirty cells. The snapshot copies heights and road samples so terrain/road edits during a job cannot race.
3. The completed candidate map is published only on a subsequent main-thread update when the scene revision, camera position and streaming settings still match. Stale results are discarded and a new job starts; an unchanged camera with clean cells is idempotent. The worker reports errors instead of hanging pending state.
4. Main-thread acceptance, neighbor-cell seam spacing, residency budgets, placement publication and `StreamingStats::updateSerial` use the same Phase 3/5 rebuild logic as synchronous streaming. Residency and generated placement outputs are byte-identical to synchronous updates for the same inputs.
5. `StreamingStats` reports `async` and `pendingJobs`; `Vegetation::StreamingPending()` allows callers to observe an in-flight job. `Vegetation::Clear`, the destructor and disabling streaming join any worker before releasing state.

Streaming remains CPU residency scheduling over deterministic scatter cells; it does not perform asynchronous GPU transfers or disk I/O. Impostor atlas generation is still an explicit offline `CrescendoGrove --impostor` step.

## Spectra forest authoring

`Window → Grove Vegetation` now includes:

- **Manual Placements**: click a manual placement to select it, edit position/yaw/scale/wind phase and apply the edit with undo/redo history. Collision is resynced after each edit; scatter cells near moved placements are dirtied.
- **Impostors & Forest Streaming**: enable streaming, enable **Async Worker Rebuild**, edit load/unload and residency budgets, trigger an update, and read pending-job/resident/dirty state.
- **Surface Filtering** (Phase 11E.1): enable material-aware scatter, choose allowed/excluded scene landscape layers (`base`, `grass`, `dirt`), adjust allowed/excluded weight thresholds, layer-weight density modulation and edge clearance, see missing-layer diagnostics and toggle the viewport surface eligibility overlay.
- **GPU Culling & Forest Overview**: toggle GPU-driven instance culling, opt-in **GPU-Resident Instance Storage** (with resident instance/byte budgets and Phase 11F **GPU-Driven Selection & Compaction**), and Phase 11G **Hi-Z Occlusion Culling** (pyramid levels, build dispatches and previous-frame culled candidate-batch tests), inspect per-recipe cell/resident/dirty counts, GPU-driven candidate/batch/metadata diagnostics and GPU culling/resident fallback state.
- **Collision & Stats**: existing collision, scatter, renderer, impostor, wind, crossfade and upload statistics remain visible, with legacy versus resident upload bytes, deferred retirement/overflow counts, split CPU preparation/selection timing and per-phase GPU timestamp measurements added. Estimated procedural foliage overdraw remains a separate CPU-side estimate.

The Grove panel remains editor-only; runtime sessions do not open it.

## Production Turismo validation

Validation uses a disposable copy of `~/Documents/CrescendoProjects/SteelMileTurismo` (excluding its build directories) and an isolated copy of the built SDK/runtime. The original project tree is never written to; the root project files are checksummed before and after the run.

The validation covers:

- configuring and building the Turismo project against the installed Phase 6 SDK;
- running all three Turismo unit tests (`TurismoRacingGuidance`, `TurismoRacingProgress`, `TurismoMirror`);
- launching the built `SteelMileTurismo` runtime against the copied 105 MB production scene with isolated XDG config/cache directories, Vulkan synchronization validation and the screenshot layer;
- checking the captured frame, entity restoration count (132 entities), absence of validation/synchronization errors and clean runtime shutdown.

Result: the disposable Turismo copy configured and built successfully against both the Phase 6 Debug and Release SDKs, passed **3/3** Turismo unit tests in both configurations, restored all **132** scene entities in the validated Debug runtime smoke, produced a 795×447 retro-rendered 12-frame screenshot, shut down through `[RenderingServer] Shutdown Complete.` and reported no Vulkan validation or synchronization errors. Root project checksums before/after the validation matched exactly.

## Validation and limits

- `crescendo_grove_vegetation_test` remains the CPU cell/culling/LOD/budget regression.
- `crescendo_grove_scatter_test` verifies async candidate parity, deterministic residency, budgets and preservation of manual placements.
- `crescendo_grove_render_test` verifies GPU culling is active, produces the expected indirect dispatch/draw counts for color and four shadow cascades, and that the `GPUCulling=false` fallback preserves geometry draw counts.
- `crescendo_grove_preview_test` and the installed SDK regression cover CLI metadata and installed headers/documentation.

Limits: GPU culling is per-batch instance compaction for geometry, while cell/LOD/impostor selection remains CPU-side; no GPU indirect LOD selection, GPU impostor culling, asynchronous disk streaming or WebGPU compute path is added. Turismo production assets are not modified and no `Vegetation` layer is added to its scene; validation is a read-only compatibility/smoke run.

## Phase 8 GPU cull batch coalescing

Phase 8 reduces redundant compute work in the native GPU cull path and improves impostor angular quality; see [Phase 8 validation](grove-phase8-validation.md).

- Each `(species, variant, LOD)` batch now records one frustum-cull dispatch per pass instead of one per material draw. All draw commands for the batch are allocated as a contiguous command range with the first command as the canonical count slot. After the pass's cull dispatches, one compute-to-compute storage barrier separates the count writes from a tiny finalize pass (`inputKind = 2` in `grove_cull.comp`) that copies the clamped compacted count into every draw command in the batch.
- The finalize count is bounded by both the batch input count and `MAX_GROVE_INSTANCES`; `outputCapacity` remains a hard write guard for compacted instance writes.
- `RenderStats::gpuCullFinalizeDispatches` reports the count-copy dispatches separately from `gpuCullDispatches`; the Spectra overview shows both.
- `Vegetation::Select` keeps the documented nearest-first ordering, but caches placement-to-species indices against vegetation revision and species count, and avoids reserving the full shadow limit when only a small shadow list is expected.
- The fixture render regression now expects **15 cull + 15 finalize dispatches** and **30 indirect draws** (three variants × two material draws, plus four shadow passes) instead of 30 cull dispatches.

The final isolated native engine build passed **23/23 Debug tests** and **23/23 Release tests**, including installed SDK installation, scatter async parity, GPU culling/fallback, editor UI validation and lifecycle/MSAA/resource tests. Debug Vulkan synchronization validation reported no validation errors or synchronization hazards.

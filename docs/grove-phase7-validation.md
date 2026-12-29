# Grove Phase 7 validation

Date: 2026-12-29. Native Linux build with GCC (`CC=gcc CXX=g++`), SDL2/Vulkan Debug and Release builds in isolated disposable directories. No production project files were modified. Clang was not used because vendored GLI can fail under Clang.

## Implemented and audited

- **Async streaming:** camera velocity is plumbed from `Engine` into `Vegetation::UpdateStreaming`. `Streaming.PredictiveSeconds` adds a clamped velocity lookahead. Pending workers receive cooperative cancellation between cells and inside candidate generation; completed results are rejected when revision, settings, cancellation or camera movement makes them stale. `StopAsyncStreaming` requests cancellation before joining.
- **GPU culling hardening:** `GroveCullPushConsts` includes `outputCapacity` (`sizeof == 128`, GLSL layout matches); the compute shader guards writes past capacity; indirect command capacity counts actual per-draw commands; read-to-compute barriers were added before shadow and color cull dispatch phases, with compute-to-vertex/indirect barriers after dispatch.
- **Wind:** shared `grove_wind.glsl` now evaluates coherent spatial gusts (~45–110 m wavelengths) from world tree origins, per-instance authored phase, optional species `wind_stiffness`, root anchoring, trunk bend, secondary branch sway and high-frequency leaf flutter. Color and shadow vertex shaders share the same deformation/frame. Conservative bounds divide the wind margin by species stiffness.
- **LOD/impostors:** optional `ScreenSpaceLOD` scales distance by `ScreenSpaceReferenceHeight / placementBoundsHeight`; `ImpostorHysteresisMeters` holds the geometric/impostor choice around `ImpostorDistance`; impostor normals blend camera-facing and upward bias. New fields are serialized/validated and exposed in the Grove editor panel.
- **Stress coverage:** rapid terrain/road edit accumulation (8 edit cycles) and async streaming at 60/120/200/300 km/h with direction changes, hairpins and respawn/teleport are included in `crescendo_grove_scatter_test`. Screen-space LOD, stiffness hash/validation and bulk placement insertion are covered in `crescendo_grove_vegetation_test`. `crescendo_grove_benchmark` (`--project DIR --instances N --frames F --gpu 0|1 [--wind 0|1]`) measures culling and frame costs.

## Automated validation

| Check | Result |
| --- | --- |
| Debug CTest | **23/23 passed** (`ctest-debug.log`, total 59.01 s) |
| Release CTest | **23/23 passed** (`ctest-release.log`, total 50.78 s) |
| Debug Vulkan validation + sync (`crescendo_grove_render_test`) | Exit 0; no `VUID`, validation error or sync hazard messages |
| Debug Vulkan validation + sync, 1k GPU culling, 8 frames (`crescendo_grove_benchmark`) | Exit 0; no validation/sync messages |
| High-speed streaming (60/120/200/300 km/h, turns, respawn) | Passed in Debug and Release suites |
| Rapid terrain/road edits | Passed (dirty cells rebuilt, road corridor exclusions preserved) |

The GPU render test remains clean with the new cull read barriers and output capacity guard. The benchmark's 1k/8-frame validation run exercised frame-slot reuse and host-mapped uploads without synchronization errors.

## Forest benchmark

Measured with `crescendo_grove_benchmark` on the 8-triangle prepared fixture species, 640x480, 1x MSAA, editor overlay, 4 frames per run after one warm-up render. `frame_ms` is wall-clock `engine.Render()` time including presentation/editor UI on this workstation; hardware GPU timestamp counters were not exposed by the harness. Timings are not normalized to GPU hardware and should be treated as relative measurements of this build. `--wind` was on. All runs had `gpu_cull_fallback=false`, `dropped_visible=0`, and identical CPU/GPU visible/shadow/draw counts.

| Instances | GPU cull | Visible / shadow instances | Visible / shadow draws | Cull dispatches | Upload visible / shadow bytes | CPU select p50 / p95 (ms) | Frame p50 / p95 / p99 (ms) | Peak RSS (MB) |
| ---: | :---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1,000 | on | 862 / 1,008 | 18 / 72 | 90 | 82,752 / 96,768 | 0.325 / 0.341 | 5.221 / 49.911 / 56.155 | 326.445 |
| 1,000 | off | 862 / 1,008 | 18 / 72 | 0 | 82,752 / 96,768 | 0.355 / 0.412 | 5.115 / 48.000 / 54.018 | 297.309 |
| 10,000 | on | 8,172 / 1,824 | 18 / 72 | 90 | 784,512 / 175,104 | 2.607 / 2.766 | 20.020 / 60.287 / 65.916 | 324.793 |
| 10,000 | off | 8,172 / 1,824 | 18 / 72 | 0 | 784,512 / 175,104 | 2.600 / 2.743 | 19.233 / 61.973 / 67.963 | 320.980 |
| 50,000 | on | 40,299 / 1,254 | 9 / 36 | 45 | 3,868,704 / 120,384 | 11.086 / 11.154 | 68.480 / 115.377 / 119.546 | 325.727 |
| 50,000 | off | 40,299 / 1,254 | 9 / 36 | 0 | 3,868,704 / 120,384 | 11.688 / 14.248 | 70.752 / 118.781 / 123.050 | 313.746 |
| 100,000 | on | 80,361 / 837 | 9 / 36 | 45 | 7,714,656 / 80,352 | 21.685 / 21.837 | 134.460 / 179.757 / 183.783 | 340.977 |
| 100,000 | off | 80,361 / 837 | 9 / 36 | 0 | 7,714,656 / 80,352 | 21.761 / 21.992 | 135.350 / 184.326 / 188.679 | 337.160 |

LOD distribution (1k/10k/50k/100k GPU runs): `104/738/0`, `51/8100/0`, `0/40299/0`, `0/80361/0` for LOD0/1/2. The 1k run reported 20 crossfade instances; the 10k run reported 21.

**Reading:** CPU selection already culls placements and selects tiers before upload, so GPU culling here is per-batch instance compaction plus indirect submission. On this low-poly fixture the GPU path has near-parity frame cost with slight dispatch/upload overhead; the primary checked benefits are indirect compaction, overflow safety and parity, not a large frame-time reduction. Only 30,517 of 131,072 upload slots were needed at 50k visible instances, and 80,361 at 100k, with no fallback.

## Visual parity

Screenshots captured with `VK_LAYER_LUNARG_screenshot` from the benchmark window:

- [10k GPU-culled wind forest](images/grove/phase7-forest-gpu.png) — 10k placements, GPU culling on, wind on.
- [1k GPU culling frame](images/grove/phase7-culling-gpu.png) — 1k placements, wind off, GPU culling on.
- [1k CPU fallback frame](images/grove/phase7-culling-cpu.png) — same scene and camera, GPU culling off.

For the wind-off 1k pair, `compare -metric AE` reported 126.018 differing pixels out of 640×480 = 307,200 (about 0.041%). Visible/shadow instance counts, draw counts and uploaded bytes were identical; the small pixel difference is consistent with indirect-compaction instance ordering/rasterization differences. Screenshots include the editor window overlay at 640×480.

## Production Turismo read-only check

`SteelMileTurismo` was copied to a disposable directory (excluding `build`, `build-debug`, and `build-release`; 92 files, 155 MB). Release `Spectra` was launched against the copy with isolated XDG config/cache and `VK_LAYER_LUNARG_screenshot`; it logged `>>> ENGINE READY! <<<` and `[Serializer] Successfully loaded 132 entities.`, captured frame 12 at 1920x1080 ([Turismo smoke frame](images/grove/phase7-turismo.png)), and shut down cleanly after the smoke timeout/termination. A SHA-256 manifest of all production project files excluding local build directories matched before and after (`production_checksum_unchanged=0`). No production project file was written.

## Limits and unverified paths

- Wind is procedural vertex motion with spatial coherence, not branch physics; WebGPU wind is not implemented.
- Impostors remain discrete-azimuth and shadowless; angular atlas blending during camera rotation is not implemented.
- GPU culling does not replace CPU cell/LOD/placement selection in this phase; it compacts uploaded batches and supplies indirect draws.
- Hardware GPU timestamp queries were unavailable in the harness; frame times include CPU/presentation/editor work.
- Vulkan validation was run on the native Debug render test and 1k multi-frame benchmark; the 100k scene was not run under validation layers.

# Grove Phase 8 validation

Date: 2026-12-29. Native Linux build with GCC (`CC=gcc CXX=g++`), SDL2/Vulkan Debug and Release builds in isolated disposable directories. No production project files were modified. Clang was not used because vendored GLI can fail under Clang.

## Implemented

### GPU cull batch coalescing

- `grove_cull.comp` adds `inputKind = 2` finalize mode. A batch now records one frustum cull dispatch per color/shadow pass instead of one dispatch per material draw. Draw commands for the batch are contiguous; the first command is the canonical atomic count slot, and the finalize pass copies the clamped count to every command in the batch.
- `RenderingServer` allocates command ranges first, runs all cull dispatches for a pass, executes one compute-to-compute storage barrier on the indirect buffer, then runs the finalize dispatches before the existing compute-to-vertex/indirect barrier.
- Finalize counts are clamped by the batch input count and `MAX_GROVE_INSTANCES`; compacted instance writes remain guarded by `outputCapacity`.
- `RenderStats::gpuCullFinalizeDispatches` exposes the new pass; the Spectra GPU overview displays cull and finalize counts separately.
- Fixture dispatch accounting changed from 30 cull dispatches to **15 cull + 15 finalize dispatches** with the same 30 indirect draws (3 variants × 2 material draws plus 4 shadow passes). The 100k benchmark changed from 45 cull dispatches in Phase 7 to **15 cull + 15 finalize**.

### CPU selection scaling

- `Vegetation::Select` caches placement-to-species indices keyed by vegetation revision and species count, eliminating a string-map lookup per candidate.
- Shadow candidate storage no longer pre-reserves the full maximum limit for small shadow sets.
- The documented nearest-first `Selection.visible`/`Selection.shadow` ordering and budget semantics are unchanged; Debug 100k CPU selection p50 measured **19.412 ms** (GPU-cull scene) and **19.701 ms** (CPU fallback), compared with the Phase 7 Debug report's **21.685 ms**.

### Impostor angular blending

- `grove_impostor.vert` computes the two adjacent atlas views and the fractional blend weight instead of snapping to one view.
- New `grove_impostor.frag` compiles the shared material surface with `MATERIAL_GROVE_IMPOSTOR`. It samples both adjacent atlas views and stochastically selects between them using the same screen-space Bayer dither as LOD crossfades, preserving binary MASK alpha coverage in the opaque depth-writing pass.
- `grove_render_test` now renders an off-axis impostor frame in addition to the existing aligned-camera impostor assertions.

## Automated validation

| Check | Result |
| --- | --- |
| Debug CTest (Vulkan validation + sync validation layers enabled) | **23/23 passed**, total 64.19 s |
| Release CTest | **23/23 passed**, total 56.36 s |
| Debug `crescendo_grove_render_test` standalone with `VK_LAYER_KHRONOS_validation` and `VK_LAYER_VALIDATE_SYNC=1` | Exit 0; no `VUID`, validation error or sync hazard messages |
| Fixture GPU cull dispatch coverage | 15 cull + 15 finalize, 30 indirect draws, GPU/CPU fallback draw parity |
| Impostor off-axis render | 9 impostor instances, 1 draw, shader executes adjacent-view blend path |
| GPU vs CPU parity (1k wind-off, 640×480) | `compare -metric AE` = **0** differing pixels |
| Production Turismo disposable-copy smoke | Loaded 132 entities, release `Spectra` reached Engine Ready, captured frame 12, logged clean renderer shutdown; production SHA-256 manifest unchanged |

## Forest benchmark

Measured with Release `crescendo_grove_benchmark` on the 8-triangle prepared fixture species, 640×480, 1× MSAA, editor overlay, 4 frames after one warm-up render. `frame_ms` is wall-clock `engine.Render()` time including presentation/editor UI on this workstation; hardware GPU timestamp counters were not exposed by the harness. All runs reported `gpu_cull_fallback=false`, `dropped_visible=0`, and identical visible/shadow/draw counts between GPU-cull and CPU-fallback modes.

| Instances | GPU cull | Visible / shadow | Visible / shadow draws | Cull / finalize dispatches | Upload visible / shadow bytes | CPU select p50 / p95 (ms) | Frame p50 / p95 / p99 (ms) | Peak RSS (MB) |
| ---: | :---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1,000 | on | 862 / 1,008 | 18 / 72 | 30 / 30 | 82,752 / 96,768 | 0.071 / 0.076 | 1.203 / 40.544 / 46.065 | 276.566 |
| 1,000 | off | 862 / 1,008 | 18 / 72 | 0 / 0 | 82,752 / 96,768 | 0.073 / 0.082 | 1.428 / 42.553 / 48.260 | 276.395 |
| 10,000 | on | 8,172 / 1,824 | 18 / 72 | 30 / 30 | 784,512 / 175,104 | 0.535 / 0.539 | 2.404 / 42.906 / 48.510 | 276.930 |
| 10,000 | off | 8,172 / 1,824 | 18 / 72 | 0 / 0 | 784,512 / 175,104 | 0.528 / 0.546 | 2.211 / 38.503 / 43.563 | 276.500 |
| 50,000 | on | 40,299 / 1,254 | 9 / 36 | 15 / 15 | 3,868,704 / 120,384 | 2.063 / 2.156 | 5.223 / 47.272 / 51.010 | 280.797 |
| 50,000 | off | 40,299 / 1,254 | 9 / 36 | 0 / 0 | 3,868,704 / 120,384 | 2.107 / 2.149 | 5.168 / 47.266 / 51.008 | 277.582 |
| 100,000 | on | 80,361 / 837 | 9 / 36 | 15 / 15 | 7,714,656 / 80,352 | 4.150 / 4.294 | 10.966 / 55.902 / 59.896 | 297.477 |
| 100,000 | off | 80,361 / 837 | 9 / 36 | 0 / 0 | 7,714,656 / 80,352 | 4.297 / 4.385 | 11.587 / 52.571 / 56.214 | 294.062 |

Debug 100k verification: GPU cull select p50 19.412 ms, frame p50/p95/p99 130.059/173.406/177.259 ms; CPU fallback select p50 19.701 ms, frame p50/p95/p99 127.167/173.349/177.454 ms.

LOD distribution (1k/10k/50k/100k GPU runs): `104/738/0`, `51/8100/0`, `0/40299/0`, `0/80361/0` for LOD0/1/2. The 1k run reported 20 crossfade instances; the 10k run reported 21. GPU and CPU fallback visible/shadow/draw/uploaded-byte counts matched at every size.

## Screenshots

- [10k GPU-culled wind forest](images/grove/phase8-forest-gpu.png)
- [1k GPU culling frame](images/grove/phase8-culling-gpu.png) and [CPU fallback frame](images/grove/phase8-culling-cpu.png) — identical pixels (`AE=0`).
- [Turismo disposable-copy smoke frame](images/grove/phase8-turismo.png) — 1920×1080 frame 12.

## Limits

- CPU still performs spatial-cell selection, LOD/impostor choice and crossfade expansion; GPU culling compacts geometry batches and, on the shadow path, per-cascade visibility. No GPU indirect LOD selection or GPU impostor culling is added.
- Impostor angular blending is stochastic screen-space dithering between adjacent atlas views; it is not temporal super-resolution or an angle-mipmapped volume. Far impostors remain shadowless and use the same discrete atlas metadata.
- Benchmark frame times include CPU/presentation/editor overhead and are not hardware-normalized; GPU timestamp queries are not exposed by the harness.
- Vulkan validation and synchronization checks were run for Debug CTest and the standalone render regression; the 100k benchmark was not run under validation layers.

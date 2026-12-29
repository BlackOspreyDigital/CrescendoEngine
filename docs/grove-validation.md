# Grove Phase 0 validation

This is the evidence record for the [capability audit, Blender workflow and Grove proposal](grove.md). All runs used independent generated assets; no production project was needed.

## Renderer change

The ordinary native glTF `MASK` path already provides configurable cutoff, depth testing and writes for surviving fragments, double-sided rendering and backface normal orientation, HDR lighting, and alpha-tested sun and area shadow passes. It does not use Flux sprites or the legacy foliage batch shader. No pipeline, shader, MSAA state, or public SDK API changed.

New native imports of ordinary masked base-color images build the existing area-filtered chain, then rescale each lower level’s alpha to approximate the base level’s fraction of passing texels at the effective cutoff. This avoids feeding adjusted alpha back into later filtering. RGB and the base level are untouched. Cache variants use the first passing RGBA8 alpha byte, including the imported base-color factor, so equal effective cutoffs share an image and different masks do not share with ordinary color. Each distinct variant uses a normal texture-bank slot. Vertex alpha still participates in fragment and shadow tests; generated coverage assumes vertex alpha 1. Authored KTX2 levels, standalone overrides, WebGPU, opaque/blended material uploads and project shaders are unchanged. The method cannot promise exact coverage at tiny mip sizes, under texture interpolation, or per atlas island.

The change does not create a new GPU lifetime: variants use the existing image, staging upload and descriptor bank. The queued transfer covers all mip levels with the existing transfer-write to shader-read transition, uses the graphics command pool, submits under `queueMutex`, and waits on its fence before releasing staging resources. The ordinary mesh and shadow passes use the same project-scoped image; reset waits for idle and drops the texture bank. No changes to acquire/present synchronization or swapchain resource ownership.

## Builds and regressions

Native Linux x86-64, GCC 16.2.1, SDL2/X11, NVIDIA GeForce RTX 3060. Clean Debug and Release builds used separate SSD-backed Ninja directories, with `CRESCENDO_BUILD_TESTS=ON` and `CRESCENDO_BUILD_GPU_TESTS=ON`.

| Check | Debug | Release |
| --- | --- | --- |
| Native build including `Spectra` | Pass | Pass |
| Full CTest suite, including installed SDK and three GPU tests | 17/17 passed (55.61 s) | 17/17 passed (42.69 s) |
| Grove host built against separately installed SDK | Pass | Pass |
| Front-view capture | Pass | Pass; matched Debug byte-for-byte |

The mip regression exercises raising and lowering coverage, preservation of RGB and fully transparent texels, odd dimensions, and the discrete last mip. The native lifecycle test exercises mask cache separation/deduplication, project replacement and resource reclamation; the editor and lifecycle tests cover resize and live MSAA rebuilds in both directions. Debug used `VK_LAYER_KHRONOS_validation` with synchronization validation; no Vulkan validation errors or synchronization hazards were logged in the suites or fixture runs. The initial deprecated synchronization setting emitted a layer configuration warning; subsequent targeted runs used `VK_LAYER_VALIDATE_SYNC=1`. The clean builds initially attempted with Clang 23 stopped on existing template diagnostics in vendored GLI (`core/reduce.inl`); the successful builds used GCC. No vendor changes or diagnostic suppressions were applied.

Stock Debug `Spectra` also booted the generated project in game mode, presented a 1920×1080 frame, and shut down normally. With Blender 5.3, a childless Plain Axes Empty exported to both `.gltf` and `.glb` with its name, meshless node, parent, and local transform intact. A temporary installed-SDK probe imported both and asserted the named transform-only child and its engine-space position. This validates data interchange, not automatic socket lookup or attachment. Blender’s optional MeshOptimizer bridge was unavailable; the standard uncompressed exports succeeded.

## Captures and visual checks

Full-resolution, 1280×720 Vulkan swapchain captures from the Debug [standalone SDK fixture](../tests/fixtures/grove_foliage_host/README.md). The default is 4× MSAA. No postprocessing was applied to the evidence images beyond conversion to PNG.

| View | Observation |
| --- | --- |
| [Front](images/grove/front.png) | The amber witness is visible through the leaf gaps and hidden by the surviving leaf pixels. Sun-shadow silhouettes are broken up by the leaf shapes, not card rectangles. |
| [Back](images/grove/back.png) | Fixed cards remain visible from behind with different lighting; the same world-space arrangement does not turn to face the camera. The witness occludes the part of the canopy behind it. |
| [Mid](images/grove/mid.png) | At about 25 m, the canopy is still perforated and does not become a solid patch. |
| [Far](images/grove/far.png) | At about 61 m, fine texture detail merges at screen resolution but the canopy outline remains readable. No forest LOD or impostor path was needed for this check. |

A separate 1× MSAA front capture preserved the depth holes and cutout shadow shapes. During a live 4× run, X11 resize changed the captured swapchain from 1280×720 to 1024×576; the resized frame retained the canopy, witness occlusion and shadows, and the session exited cleanly. Visual shadows in this fixture were directional sun shadows. Area-light cutout support was audited in source but not visually characterized here. These are stationary representative views, not a temporal aliasing or multi-GPU conformance test.

The host logged **3 trees, 4 distinct native mesh handles, 3 masked and 5 opaque scene drawables** (including ground and witness), and no legacy foliage batches. The trees share two primitives and contain 27 cards in total; there are no per-card entities or draws. These are scene counts before pass-specific visibility and shadow repeats, not measured GPU submission counts or performance statistics. The fixture demonstrates mesh reuse, not GPU-instanced forest throughput.

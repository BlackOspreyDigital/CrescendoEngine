# Engineering and validation

This page separates source-confirmed capabilities, available automated coverage, and results already recorded for a release. A registered test is not a passing run. The [v0.1.0-alpha.1 acceptance report](SDK_RELEASE_ACCEPTANCE.md) is the evidence record for the first public binary SDK; its results do not certify later checkouts or each individual engine feature.

## Capability inventory

| Classification | Meaning |
| --- | --- |
| Implemented and validated | Built or exercised for the stated scope in recorded acceptance evidence. This does not imply exhaustive coverage. |
| Implemented but not comprehensively validated | An executable code path exists, but the evidence here does not cover its full behavior or portability; in some cases only source or test registrations were audited. |
| Experimental | A prototype or partial integration exists; it is not a supported equivalent of the native workflow. |
| Planned | No complete supported workflow is implemented. This is a direction, not a delivery promise. |

| Capability | Classification | Evidence and boundary |
| --- | --- | --- |
| Native Linux SDK installation, CMake consumption, and relocation | Implemented and validated | First preview acceptance built consumers against both original and relocated installs; see [distribution](SDK_DISTRIBUTION.md). No cross-distribution or stable ABI claim. |
| External, statically linked Spectra hosts and launcher templates | Implemented and validated | First preview acceptance built all six templates in both configurations and checked Play/Stop, startup, and primary inputs. Launcher-managed cancellation and crash recovery were exercised. No dynamic gameplay loading or exhaustive gameplay validation. |
| VFS resource roots and Engine project lifecycle | Implemented and validated | Release regressions covered namespace and lifecycle contracts. Current tests extend the coverage below; an archive-only install or rollback after a failed scene restore is not implied. |
| Native Vulkan runtime | Implemented and validated | The first preview report records 13 engine runs with no logged validation errors. This is not visual correctness, performance, or broad GPU compatibility evidence. |
| Native renderer features and Spectra authoring | Implemented but not comprehensively validated | [Rendering](rendering.md) and [Spectra](spectra.md) cover the wired passes, lights, previews, and editing tools; current lifecycle coverage is selective, not a visual or complete editor workflow suite. |
| Native procedural Grove tree authoring | Implemented but not comprehensively validated | [Grove procedural tree authoring](grove-procedural-authoring.md), [Phase 11 validation](grove-phase11-validation.md), [Phase 11C validation](grove-phase11c-validation.md) and [Phase 11D validation](grove-phase11d-validation.md) document `.gtree` validation, deterministic generation, presets, runtime compilation, the reusable node graph, Grove Studio, foliage atlas/card authoring, branch distributions/curves, canopy envelopes, forks, foliage coverage, ground clumps/multi-stem shrubs, preview overlays, branch identities and the visual correctness/biological validation evidence; targeted `crescendo_grove_procedural_test`, `crescendo_grove_tree_editor_test` and `crescendo_grove_render_test` cover geometry/index/material invariants, editor state, layout persistence, provenance, preview resizing/lifetime/filtering and validation runs. |
| Native Grove GPU-resident instances | Implemented as opt-in first slice | [Phase 11E validation](grove-phase11e-validation.md) documents persistent 112 B device-local records, 8 B selection entries, dirty-range staging, deferred retirement, GPU timestamp instrumentation, Release 1k–250k benchmarks, parity evidence and remaining CPU-selection/Hi-Z limits. `GPUResident.Enabled` remains false by default. |
| Grove landscape material-aware scatter | Implemented, pending review | [Phase 11E.1 validation](grove-phase11e1-validation.md) documents `Surface.hpp`, landscape weight sampling, scatter allow/exclude/density/edge filters, diff-based paint invalidation, incremental collision/resident updates, Spectra Surface Filtering/overlay and Turismo grass-only validation. Uncommitted for review. |
| Grove GPU-driven visibility/LOD selection | Implemented as opt-in first slice | [Phase 11F validation](grove-phase11f-validation.md) documents resident metadata/active-slot/batch-parameter buffers, `grove_cull.comp` GPU classification and compaction, exact fixture pixel parity, Turismo grass-only validation and remaining stateless-LOD/impostor/budget limits. `GPUResident.GPUDrivenSelection` remains false by default. |
| Grove Hi-Z occlusion culling | Implemented, reviewed and stabilized | [Phase 11G validation](grove-phase11g-validation.md) documents the reversed-Z depth pyramid, post-opaque pass split, conservative compute occlusion test and filtered Turismo validation. [Phase 11G.1 validation](grove-phase11g1-validation.md) adds MSAA MIN-resolve/safe fallback, floor-mip complete-footprint reduction, depth compute barrier, projected-AABB/reference coverage, Release RTX 3060 timings (including fallback/limit cases) and memory accounting. `HiZOcclusion` remains false by default. |
| Native auxiliary scene view | Implemented but not comprehensively validated | [Rendering](rendering.md#auxiliary-scene-view) and [SDK distribution](SDK_DISTRIBUTION.md#native-auxiliary-scene-view) document the HUD-only pass; `crescendo_auxiliary_view_test` exercises device selection, resize, MSAA, PSX sampling, exclusion and Play/Stop/project-close lifetime. |
| Jolt physics and miniaudio | Implemented but not comprehensively validated | Public services are wired into the engine and public hosts. Controller smoke checks and audio lifecycle coverage do not establish full physics or audio conformance; see [architecture](architecture.md). |
| glTF/GLB, material mips, native KTX2, PAK writer, and texture recipes | Implemented but not comprehensively validated | The paths are implemented. Current tests cover selected project asset and VFS archive operations, not a comprehensive importer/codec or Packer end-to-end suite; see [assets](assets.md). |
| Native standalone `CrescendoPlayer` | Implemented but not comprehensively validated | A native source target and install rule exist. The install test includes staged-resource and editor-symbol checks; this is not runtime acceptance. Not part of the first preview archive; see [launch modes](runtime.md#launch-modes). |
| Lemur, Emscripten/WebGPU, Lua, ENet, and voxel tooling | Experimental | A standalone tag editor or partial runtime integration exists; see the [asset pipeline](assets.md), [rendering](rendering.md), and [architecture](architecture.md) for exact boundaries. |
| Archive-only game distribution, end-to-end animation authoring/runtime, additional graphics backends, and published performance baselines | Planned | A PAK writer, linked animation library, renderer interface, or feature prototype is not evidence of a complete workflow. Metal and Direct3D 12 are not implemented backends. |

## Coverage map

Native test names and labels come from [tests/CMakeLists.txt](../tests/CMakeLists.txt). Tests create temporary public fixtures; no external game project is required.

| Label | Test | Coverage in the current source |
| --- | --- | --- |
| `unit` | [`crescendo_flux_test`](../tests/flux_test.cpp) | CPU fixed-step replay, seed and parameter independence, emitter scheduling, particle recycling and overflow, lifecycle, and bounded extraction. |
| `unit` | [`crescendo_flux_asset_test`](../tests/flux_asset_test.cpp) | Versioned `.vfx` schema parsing, diagnostics, bounded limits, save/load round-trip, deterministic compiled playback, shared definitions, transaction replacement, and renderer-independent material binding. |
| `unit` | [`crescendo_flux_workspace_test`](../tests/flux_workspace_test.cpp) | Spectra Flux workspace catalog/create/open/save/reload, asset-local undo/redo, structural emitter/material/module/parameter edits, transactional failed loads, and a headless ImGui draw smoke test. |
| `unit` | [`crescendo_project_shader_validation_test`](../tests/project_shader_validation_test.cpp) | Vulkan SPIR-V module validation and Project Graphics ABI compatibility checks, including set 0 `sampler2D` descriptor reflection and rejection of invalid sets, bindings, image dimensions and separate sampler objects, without a GPU or GLSL compiler. |
| `unit` | [`crescendo_vfs_resource_test`](../tests/vfs_resource_test.cpp) | Namespace resolution, canonical paths, traversal and symlink containment, no implicit working-directory fallback, directory listing, cache identity, archive replacement and unmounting. |
| `unit` | [`crescendo_stb_image_security_test`](../tests/stb_image_security_test.cpp) | stb_image decoding for PNG, JPEG, HDR, GIF, and 16-bit PNG/PNM inputs; malformed dimensions, allocation-overflow guards, invalid data, and truncated-input robustness. |
| `unit` | [`crescendo_miniaudio_audio_test`](../tests/miniaudio_audio_test.cpp) | Headless (`noDevice`) Miniaudio decoding for WAV/MP3/FLAC, seeking, looping, sample-rate conversion, malformed metadata/frame-count arithmetic, missing-file handling, and null-backend cleanup after an injected device allocation failure. |
| `unit` | [`crescendo_xatlas_security_test`](../tests/xatlas_security_test.cpp) | xatlas checked-arithmetic allocation/container paths, valid/degenerate/empty geometry, invalid indices/polygons, allocation-failure and packing-option overflow boundaries, and glTF `GenerateLightmapUVs` integration. |
| `unit` | [`crescendo_launcher_test`](../tests/launcher_test.cpp) | Manifest inspection, recent-project persistence, duplicate/pinned/malformed cases, safe removal, process launch/reaping, installed-prefix path resolution. |
| `unit` | [`crescendo_project_generator_test`](../tests/project_generator_test.cpp) | Public templates, generated project and rendering settings, placeholder and C++ identifier handling, invalid destinations, cleanup on failure. |
| `unit` | [`crescendo_launcher_orchestration_test`](../tests/launcher_orchestration_test.cpp) | SDK discovery, process output and cancellation, per-config CMake directories, launch metadata, stale output handling, incremental reuse, and Linux crash recovery. |
| `unit` | [`crescendo_grove_procedural_test`](../tests/grove_procedural_test.cpp) | Procedural `.gtree` curves and presets, deterministic group streams, variant/LOD generation, disabled-parent pruning, cycle/field/material/count validation, budgets, `.groveatlas.json` validation/selection/material resolution, card modes/distribution/debug markers, starter species targets, runtime `.tree`/GLB/impostor compilation, imported-mesh attachments and variant-LOD `.tree` round-trip. |
| `unit` | [`crescendo_grove_tree_editor_test`](../tests/grove_tree_editor_test.cpp) | Spectra Grove tree editor state: new tree, root/trunk/branch/foliage hierarchy, cached preview, undo/redo, duplicate/reorder/remove subtree, seed randomization, preset loading, `.gtree` save/load round-trip, reusable curve editor helpers, atlas-aware editor APIs, standalone foliage atlas editor operations/save-load/diagnostics/undo and preview/workspace sidecar persistence. |
| `install`, `integration` | [`crescendo_installed_sdk_test`](../tests/installed_sdk_test.cmake) | Staged installation, supported launchers and resources, public header self-containment, external host compilation and staging, configuration isolation, relocation, path/content isolation, a generated Blank project's CPU Flux emitter, the generic `.vfx` asset host against a relocated SDK and copied project, installed `GroveProcedural.hpp` and preview-shader assertions, and native Player editor-symbol checks. No display is needed. Uses `readelf`/`llvm-readelf` for the launcher and `nm`/`llvm-nm` for the Player. |
| `gpu`, `integration` | [`crescendo_engine_lifecycle_test`](../tests/engine_lifecycle_test.cpp) | Native project switching and resource release, Flux handle invalidation across repeated scene changes, preserved instances on failed preflight, editor and material previews, HDR and audio reset, MSAA, portable scene/material references, relocatable assets, and recovery after failed restore. Registers and renders opaque, alpha and additive and textured project shaders; covers invalid/missing stages, missing textures, sRGB/linear texture roles, KTX2 sRGB binding and transfer mismatch rejection, texture replacement, successful/failed/repeated shader reload, deferred retirement and MSAA/scene reload; also covers track-light day/night emission toggling. Requires a graphical session and Vulkan. |
| `gpu`, `integration` | [`crescendo_grove_render_test`](../tests/grove_render_test.cpp) | Native Grove instanced rendering, impostors/streaming, wind and LODs, plus procedural tree preview upload, camera/wireframe re-request, foliage/branch isolation, card wireframe, debug markers, resize/retirement and project-close resource release. Requires a graphical session and Vulkan. |
| `gpu`, `integration` | [`crescendo_auxiliary_view_test`](../tests/auxiliary_view_test.cpp) | Native auxiliary scene view frustum, main-camera isolation, excluded entities, non-refresh reuse, HUD image extent, window/fullscreen changes, 1x/4x main MSAA availability, PSX display sampling and reported retro height, Play/Stop and project-close lifetime. Requires a graphical session and Vulkan. |
| `gpu`, `integration` | [`crescendo_editor_ui_validation_test`](../tests/editor_ui_validation_test.cpp) | Editor ImGui startup (docking, SDL2/Vulkan backends, custom theme), project loading, transform/material inspector interaction, Flux workspace live preview billboard submission, preview pause/restart/origin/texture checks, entity attachment across rename/reindexing plus `VfxPath` scene round-trip and preflight validation, multi-entity scene playback including Editor/Playing/Paused gathering, workspace-preview visibility deduplication, reload, shared ref-counted textured billboard materials across more entities than material slots, and public scene billboard sourcing, viewport resizing, MSAA switching, and shutdown. Requires a graphical session and Vulkan; visual appearance is not asserted. |

## Run the regressions

From the repository root after installing the [source dependencies](SDK_DISTRIBUTION.md#requirements) and initializing submodules, configure a separate Debug build. Tests are enabled by default on a fresh native build unless `BUILD_TESTING` seeds the option off. The display-dependent test is opt-in.

```bash
cmake -S . -B build-validation \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCRESCENDO_BUILD_TESTS=ON \
  -DCRESCENDO_BUILD_GPU_TESTS=ON
cmake --build build-validation --parallel "$(nproc)"
```

Run the category that exercises the change. The `integration` label includes the install test and, if enabled, the GPU test.

```bash
ctest --test-dir build-validation -L unit --output-on-failure
ctest --test-dir build-validation -L install --output-on-failure
ctest --test-dir build-validation -L gpu --verbose
```

For a headless check, configure with `CRESCENDO_BUILD_GPU_TESTS=OFF` and run `unit` or `install`. Run `ctest --test-dir build-validation -N` to list registrations rather than execute them. Use `-R` with the exact test name to narrow a run. Release acceptance should exercise the selected configuration and record results rather than reusing a count from a previous tag.

For a direct GPU lifecycle invocation from the checkout root, CTest's resource environment can be reproduced with:

```bash
CRESCENDO_ENGINE_ROOT="$PWD/build-validation/bin" \
  ./build-validation/bin/crescendo_engine_lifecycle_test
```

## Native Vulkan validation

Install `VK_LAYER_KHRONOS_validation` alongside a compatible loader and driver. Non-`NDEBUG` builds request the layer during instance creation; a missing layer is not a passing run. The GPU test returns CTest skip code `77` when neither `DISPLAY` nor `WAYLAND_DISPLAY` is available. Use verbose output and review layer/loader diagnostics separately from test assertions. The engine does not register a first-party debug-utils messenger in the current renderer.

For renderer, ownership, or scene lifecycle changes, also exercise the changed path in the native UI or runtime. Start and shut down; open, switch, and close projects; check resize or MSAA rebuilds when relevant. Verify fence and semaphore ownership, image barriers, descriptor lifetimes, and shutdown using the [repository engineering guidance](../AGENTS.md#vulkan-synchronization-invariants) and [rendering contract](rendering.md). Record platform, GPU and driver, build configuration, the path exercised, and any warnings, errors, or skips. Do not suppress a validation error to make the run look clean.

## Miniaudio failed-init cleanup (local patch)

The null backend creates a timer thread during backend initialization, before the generic device reaches its stopped state. If device initialization then fails, public uninitialization rejects the still-uninitialized device. This could leave the timer thread using a caller-owned `ma_device` after it went out of scope and retain allocations made during device setup.

The local patch releases initialized resources without trying to join an unstarted generic worker. The backend first shuts down its own threads and resources. The generic cleanup then releases its events, buffers, and converters; it only releases the generic duplex ring buffer if device initialization completed. A failed backend callback releases all generic startup events, and the null backend rolls back its own synchronization primitives if it fails partway through initialization. The newer upstream [0.11.26 release](https://github.com/mackron/miniaudio/releases/tag/0.11.26) and [development snapshot](https://github.com/mackron/miniaudio/commit/65c1fd32a5b89aa821eb4c50af189deacb5b7062) still have the same post-backend-init cleanup gap.

**Earlier Linux runs:** The prepatch Release test crashed; an optimized ASan/UBSan build also reported stack-use-after-return in the null-backend thread and memory leaks. After the initial local fix, the optimized sanitizer binary passed 30 runs with leak detection enabled, the Debug and Release audio binaries each passed 100 runs, and the then-current Debug and Release suites each passed 12/12. These runs predate the explicit allocation-failure regression and the null backend's partial-init rollback; they do not validate hardware audio backends.

## CodeQL reconciliation (published revision)
## CodeQL reconciliation (published revision)

Read-only reconciliation against GitHub code scanning and the published source revision `788add5d97564a2921fe0779859f227d2c417191` (`refs/heads/main`, `origin/main`, `publication/deps-build`). No alerts were dismissed, no source suppressions were added, and no source or history changes were made for this reconciliation. Evidence below is from code-scanning API/SARIF queries and source inspection at `788add5`; tests were not re-executed.

### Analysis provenance

| Check | Result |
| --- | --- |
| Published revision | `788add5d97564a2921fe0779859f227d2c417191` |
| Completed analysis | `2488538242`, CodeQL `2.27.7`, `/language:c-cpp`, `48` results, `58` rules, created `2026-12-26T03:16:07Z` |
| Workflow | `Push on main` run `51887352647`: `headSha 788add5`, job `Analyze (c-cpp)` succeeded, completed `2026-12-26T03:17:16Z` |
| Baseline analysis | `2487475359` at `ef01eb0e64038eda974b1ea9d8864b33470c1a56`, created `2026-12-25T20:59:07Z`, `61` results |
| Dependency commit | Published `ceb9587` is a cherry-pick of local `201d846`; both diffs have patch-id `c60d3b69142e002a8c5dd6ad6608fd477e903c8f` |
| Build commit | Published `788add5` is a cherry-pick of local `6061470`; both diffs have patch-id `23402fe78edb4fa7ceffb754365687bcdb478cdf` |
| Published branch base | `ef01eb0` (`SECURITY.md`); local `main` at `6061470` has a different base and separate uncommitted edits, so these findings apply to `788add5` |

All 17 closed alerts have `state=fixed`, `fixed_at=2026-12-26T03:16:07Z`, and `dismissed_reason=null`; none were dismissed. All 48 open alerts are warnings for `cpp/integer-multiplication-cast-to-long`.

| Bucket | Count |
| --- | --- |
| Baseline open alerts | 61 |
| Closed/fixed by the new analysis | 17 |
| Persisted open alerts | 44 |
| Newly opened alerts | 4 (`#62`–`#65`) |
| Current open alerts | 48 |

### Closed alerts (17)

| Alert(s) | Baseline location | Closure evidence |
| --- | --- | --- |
| `#10`, `#11` | `deps/stb/stb_image.h:6994,7010` (GIF multi-frame `layers * stride`) | Fixed by the stb_image 2.34 GIF rework: per-frame headers plus `stbi__malloc_mad2(layers, stride, 0)` and `stbi__addints_valid`. Old expressions removed. |
| `#12`, `#13` | `deps/stb/stb_image.h:6836,6840` (GIF `background`/`history`) | Fixed by removal: stb_image 2.34 removed the background/history buffers and rewrote disposal handling. |
| `#14` | `deps/stb/stb_image.h:6527` (Softimage PIC `x*y*4`) | Fixed by removal: stb_image 2.34 dropped the PIC decoder; no `stbi__pic*` symbols remain. |
| `#23` | `deps/stb/stb_image.h:1820` (`convert_format16` allocation) | Fixed upstream: replaced with checked `stbi__malloc_mad4(req_comp, x, y, 2, 0)` at line 1884; covered by `stbi__convert_format16` overflow tests. |
| `#17`, `#18`, `#19`, `#20`, `#21`, `#22`, `#24`, `#25`, `#26` | `deps/xatlas.cpp` at 1112, 1059, 1048, 1004, 984, 975, 1370, 1225, 1213 | All nine fixed by local xatlas hardening: checked `checkedMulSize`/`checkedMulU32`/`checkedAddU32` helpers and `size_t` offset arithmetic cover `copyFrom`, `copyTo`, `insertAt`, `push_back`, `removeAt`, `setArrayCapacity`, `fillBytes`/`zeroOutMemory`, `BitImage::resize`, and row-copy paths. No xatlas alerts remain open. |
| `#27` | `deps/miniaudio.h:94954` (MP3 frame count product) | Fixed by the MP3 backport: explicit `(ma_uint64)detectedMP3FrameCount * firstFramePCMFrameCount` at new line 94984 plus Xing/Info bounds checks; regression test asserts a result above 32 bits. |
| `#61` | `deps/imgui/imgui.cpp:21933` (format mismatch) | Fixed by the documented ImGui backport: `"0x%X"` changed to `"0x%" IM_PRIX64` for the 64-bit debug texture ID. |

### Remaining open alerts grouped by dependency and rule

| Dependency / files | Rule | Open alerts |
| --- | --- | --- |
| Dear ImGui: `deps/imgui/imstb_truetype.h`, `imgui_draw.cpp`, `imgui_widgets.cpp` | `cpp/integer-multiplication-cast-to-long` | 9: `#1`–`#4` in `imstb_truetype.h`; `#5`–`#8` in `imgui_draw.cpp`; `#9` in `imgui_widgets.cpp` |
| `deps/stb/stb_image.h` | `cpp/integer-multiplication-cast-to-long` | 5: `#15`, `#16`, `#62`, `#63`, `#64` |
| `deps/miniaudio.h` | `cpp/integer-multiplication-cast-to-long` | 34: `#28`–`#60`, `#65` |
| `deps/xatlas.cpp` | — | 0 |
| **Total** | | **48** |

### Newly opened alerts `#62`–`#65`

| Alert | Published location | Determination |
| --- | --- | --- |
| `#62`, `#63` | `deps/stb/stb_image.h:6591,6596` (GIF first-frame `4 * g->w * g->h` allocation and clear) | Not new defects. They are newly reported expressions in the upstream 2.34 GIF rewrite, immediately guarded by `stbi__mad3sizes_valid(4, g->w, g->h, 0)` at line 6589. The old 2.30 first-frame code used an intermediate `pcount`; the rewrite inlined the product. |
| `#64` | `deps/stb/stb_image.h:3423` (progressive JPEG coefficient zeroing) | Not a new defect. The `memset` line was added by stb_image 2.34, after a preceding checked `stbi__malloc_mad3(w2, h2, sizeof(short), 15)` at line 3418; the allocation guard rejects overflowing dimensions before this line executes. |
| `#65` | `deps/miniaudio.h:82805` (`(MA_SIZE_MAX / bytesPerFrame) * bytesPerFrame`) | Previously undetected, unchanged pre-existing expression: it exists at baseline `ef01eb0:deps/miniaudio.h:82800` (shifted five lines by the resource-manager hunk), with no nearby dependency patch. The floor-multiple is mathematically bounded by `MA_SIZE_MAX`, and the branch is unreachable on 64-bit when `MA_SIZE_MAX == SIZE_MAX`; this is guarded arithmetic/false positive, not a new defect. |

### Comparison with the dependency audit

- **stb_image 2.34 (`docs/dependencies.md`):** the header identifies v2.34; PIC removal, GIF rewrite, and checked `mad3`/`mad4` allocation helpers match the audit. The six closed stb findings are resolved by upstream code changes/removal. The five remaining stb alerts are guarded upstream multiplications (PSD guard at 6216, PNG dimension validation at 4798, GIF guard at 6589, JPEG allocation guard at 3418).
- **Dear ImGui 1.92.6 WIP:** the only documented local patch is the 64-bit format specifier used at `imgui.cpp:21933`, which closes `#61`; the other nine ImGui alerts are untouched upstream code, consistent with the audit's "not a wholesale ImGui update" statement.
- **Miniaudio 0.11.24:** the base version and targeted backports (resource-manager cleanup, MP3 Xing/Info bounds and 64-bit frame count) match the audit. The MP3 finding `#27` is fixed; the remaining miniaudio alerts are upstream arithmetic in downstream device, node-graph, ring-buffer, noise, and WAV paths, including `#65` at an unchanged pre-existing line.
- **xatlas:** the documented local checked arithmetic, mesh-rollback, task-publication, and output-cleanup changes match the source. All nine original xatlas findings are fixed; no open xatlas alert remains. The attached security test exercises checked allocation/overflow boundaries and pack rollback, though it is a registered test, not a recorded run in this reconciliation.
- **Original xatlas and ImGui dispositions:** all nine original xatlas findings closed as fixed; the single ImGui format mismatch `#61` closed as fixed. No alert was closed by dismissal or suppression.

### Classification of the remaining 48 alerts

| Category | Alerts | Evidence and boundary |
| --- | --- | --- |
| Guarded arithmetic or bounded invariants (11) | stb `#15`, `#16`, `#62`, `#63`, `#64`; miniaudio `#33`, `#34`, `#35`, `#65`; ImGui `#6`, `#9` | stb guards are listed above. Miniaudio node cache capacity is clamped to 16 bits (`ma_node_config_get_cache_size_in_frames`) and device channels are validated to `MA_MAX_CHANNELS`; `#65` is a bounded floor-multiple/dead 64-bit branch. ImGui `#6` is bounded by asserted texture-rectangle ranges; `#9` is slider math with `t` clamped to `(0, 1)` and is not a memory-access issue. |
| Unused or non-selected code paths (22) | ImGui stb_truetype `#1`–`#4`; miniaudio noise `#39`–`#44`; miniaudio PCM/duplex ring buffer `#45`–`#52`; miniaudio JACK backend `#54`–`#57` | `stbtt_GetGlyphSDF`, `stbtt_PackBegin`, `stbtt_BakeFontBitmap`, and `stbtt_GetGlyphBitmapSubpixel` have no call sites in the repository; ImGui uses its own atlas builder and `stbtt_MakeGlyphBitmapSubpixelPrefilter`. `ma_noise_*` is unused by `AudioServer` or the engine. `ma_pcm_rb`/`ma_duplex_rb` are used by duplex capture and the public miniaudio API; `AudioServer` creates a playback-only default engine. JACK is compiled conditionally and only runs when that backend is selected; it is not exercised by current audio tests. |
| Unresolved upstream findings on active paths, bounded by current defaults (15) | miniaudio `#28`–`#32`, `#36`–`#38`, `#53`, `#58`–`#60`; ImGui `#5`, `#7`, `#8` | These are unguarded upstream products in the default playback engine/device path or font/texture atlas path. Current `AudioServer` uses `ma_engine_init(NULL)` (device-validated channels, small default period), and ImGui's default atlas clamps textures to `TexMaxWidth`/`TexMaxHeight` 8192 with the default font, so the products fit. Extreme embedder period/window/font configuration could overflow; in particular `#53` (device intermediary allocation) and `#28`/`#38` (processing-cache allocations) could under-allocate if a caller supplies extreme configuration. Keep tracked as unresolved upstream hardening gaps, not reachable from current untrusted project assets. |
| Reachable defects in the published revision | 0 identified | No remaining alert is demonstrated reachable as a memory-safety defect from project assets or current default editor/runtime inputs. Decoder-adjacent stb alerts are guarded, xatlas is clean, and the new alerts `#62`–`#65` are guarded/relocated findings rather than new defects. |

### Post-hardening publication (`519259a`)

The approved hardening was published as `519259a7b2cf72f32dbbb8bf7c34f79bcec74d62` on top of `788add5` (`origin/main`). `Push on main` run `51890495364` (`headSha 519259a`, completed successfully) produced analysis `2488611590`, CodeQL `2.27.7`, `/language:c-cpp`, created `2026-12-26T03:42:21Z`, with **29 results**.

Applied changes:

- **miniaudio:** added checked `size_t`/64-bit arithmetic helpers and applied them to active device, ALSA, node-graph, engine-node, and sound paths (`#28`–`#32`, `#36`–`#38`, `#53`, `#58`–`#60`); hardened node cache/layout sizing (`#33`–`#35`) and the WAV `MA_SIZE_MAX` floor-multiple expression (`#65`); validated node-graph channel counts (`MA_MAX_CHANNELS`) and per-bus channel counts; added extreme-configuration regression coverage using custom allocation limits and the null backend for node-graph, node-bus, engine-period, playback, capture, and duplex device paths.
- **Dear ImGui:** checked `ImTextureData::Create` allocation/clear size arithmetic and overflow rejection, plus glyph rectangle bounds and temporary-buffer sizing before packing (`#5`, `#7`, `#8`); added the display-independent `crescendo_imgui_texture_bounds_test`.
- **Verification:** full `cmake --build build` completed; the eight registered `unit` tests passed (including the new miniaudio extreme-configuration and ImGui texture-bounds tests); `crescendo_editor_ui_validation_test` and `crescendo_engine_lifecycle_test` passed.

CodeQL delta:

- **Closed/fixed (19):** `#28`–`#38`, `#53`, `#58`–`#60`, `#65`, `#5`, `#7`, `#8` (all `fixed`, `dismissed_reason=null`).
- **Newly opened:** 0.
- **Remaining open (29):** ImGui `#1`–`#4`, `#6`, `#9` (6); stb_image `#15`, `#16`, `#62`–`#64` (5); miniaudio `#39`–`#52`, `#54`–`#57` (18). Alert `#6` shifted from line 2965 to 2990 because of the inserted helper and is the same guarded block-copy warning.

Remaining classification at `519259a`: **7 guarded/bounded** (stb `#15`, `#16`, `#62`–`#64`; ImGui `#6`, `#9`), **22 unused or non-selected code paths** (ImGui stb_truetype `#1`–`#4`; miniaudio noise `#39`–`#44`, PCM/duplex ring buffer `#45`–`#52`, JACK `#54`–`#57`), and **0 unresolved active-path or reachable defect alerts**.

### Latest published verification (`24d82a0`)

The latest published feature commit `24d82a009ee7bdad0be0092f774e66ae361b16c8` adds road lighting, spatial audio loops, mesh collider scaling, and bundled audio assets (local commit `c4848d3`, with the `RenderingServer.cpp` change ported onto the published rendering baseline). `Push on main` run `51895331161` (`headSha 24d82a0`) completed successfully on `2026-12-26T04:26:47Z`; job `Analyze (c-cpp)` (`160446073179`) succeeded, producing analysis `2488731776`, CodeQL `2.27.7`, `/language:c-cpp`, created `2026-12-26T04:25:34Z`, with **29 results** and 58 rules.

Current code-scanning state at `24d82a0` matches the post-hardening result: **65 total alerts, 36 fixed, 29 open, 0 dismissed**. All 29 open alerts remain warnings for `cpp/integer-multiplication-cast-to-long`: ImGui 6 (`#1`–`#4`, `#6`, `#9`), stb_image 5 (`#15`, `#16`, `#62`–`#64`), and miniaudio 18 (`#39`–`#52`, `#54`–`#57`). The intervening documentation pushes (`509809b` run `51894176236`, analysis `2488700659`; `42c2584` run `51895091388`, analysis `2488718584`) also succeeded with 29 results. The road-lighting and audio changes introduced no new CodeQL alerts and did not reopen any fixed alert.

### Recommended next steps

1. Keep the remaining 29 alerts open or triaged as upstream guarded/non-selected warnings; do not suppress them without a separate decision.
2. Revisit unused miniaudio surfaces (`MA_NO_GENERATION` for noise and `MA_NO_JACK` if JACK is unsupported) only after confirming no SDK consumer relies on them.
3. Track upstream ImGui/stb_image fixes for the remaining guarded warnings; re-run CodeQL after any future dependency update and repeat the commit/analysis provenance check.

## Unsupported claims and open gaps

- **Vulkan deferred lighting and SSAO:** the current material pass evaluates lighting directly. Screen-space reflection trace/resolve is deferred; the SSAO setting does not establish an active SSAO pass.
- **Platforms and performance:** no supported Windows build, cross-distribution compatibility matrix, browser feature parity, or reproducible rendering/loading/memory benchmark results are claimed. A launcher-only platform branch is not full SDK support.
- **Shipping and extensibility:** a native scene Player is present, but not a session loader or archive-only shipping solution. The SDK does not promise a stable plug-in ABI or a fully backend-neutral public type system.
- **Coverage depth:** dedicated shader/image comparison, broad GPU and driver coverage, road/terrain/undo regression tests, full Packer-to-runtime verification, and broader scene/physics/audio/entity lifetime checks are still needed to make stronger claims. The audit did not establish a validated `ktx` CLI version matrix. See [contribution guidance](contributing.md) for publishing new evidence.
- **SDK scope:** companion planning tools and research directions are not part of the SDK capability inventory unless they have a public build or runtime path. A linked dependency or experimental scene tool does not imply a completed production workflow.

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
| Jolt physics and miniaudio | Implemented but not comprehensively validated | Public services are wired into the engine and public hosts. Controller smoke checks and audio lifecycle coverage do not establish full physics or audio conformance; see [architecture](architecture.md). |
| glTF/GLB, material mips, native KTX2, PAK writer, and texture recipes | Implemented but not comprehensively validated | The paths are implemented. Current tests cover selected project asset and VFS archive operations, not a comprehensive importer/codec or Packer end-to-end suite; see [assets](assets.md). |
| Native standalone `CrescendoPlayer` | Implemented but not comprehensively validated | A native source target and install rule exist. The install test includes staged-resource and editor-symbol checks; this is not runtime acceptance. Not part of the first preview archive; see [launch modes](runtime.md#launch-modes). |
| Lemur, Emscripten/WebGPU, Lua, ENet, and voxel tooling | Experimental | A standalone tag editor or partial runtime integration exists; see the [asset pipeline](assets.md), [rendering](rendering.md), and [architecture](architecture.md) for exact boundaries. |
| Archive-only game distribution, end-to-end animation authoring/runtime, additional graphics backends, and published performance baselines | Planned | A PAK writer, linked animation library, renderer interface, or feature prototype is not evidence of a complete workflow. Metal and Direct3D 12 are not implemented backends. |

## Coverage map

Native test names and labels come from [tests/CMakeLists.txt](../tests/CMakeLists.txt). Tests create temporary public fixtures; no external game project is required.

| Label | Test | Coverage in the current source |
| --- | --- | --- |
| `unit` | [`crescendo_vfs_resource_test`](../tests/vfs_resource_test.cpp) | Namespace resolution, canonical paths, traversal and symlink containment, no implicit working-directory fallback, directory listing, cache identity, archive replacement and unmounting. |
| `unit` | [`crescendo_stb_image_security_test`](../tests/stb_image_security_test.cpp) | stb_image decoding for PNG, JPEG, HDR, GIF, and 16-bit PNG/PNM inputs; malformed dimensions, allocation-overflow guards, invalid data, and truncated-input robustness. |
| `unit` | [`crescendo_miniaudio_audio_test`](../tests/miniaudio_audio_test.cpp) | Headless (`noDevice`) Miniaudio decoding for WAV/MP3/FLAC, seeking, looping, sample-rate conversion, malformed metadata/frame-count arithmetic, resource cleanup, and missing-file failure handling. |
| `unit` | [`crescendo_xatlas_security_test`](../tests/xatlas_security_test.cpp) | xatlas checked-arithmetic allocation/container paths, valid/degenerate/empty geometry, invalid indices/polygons, allocation-failure and packing-option overflow boundaries, and glTF `GenerateLightmapUVs` integration. |
| `unit` | [`crescendo_launcher_test`](../tests/launcher_test.cpp) | Manifest inspection, recent-project persistence, duplicate/pinned/malformed cases, safe removal, process launch/reaping, installed-prefix path resolution. |
| `unit` | [`crescendo_project_generator_test`](../tests/project_generator_test.cpp) | Public templates, generated project and rendering settings, placeholder and C++ identifier handling, invalid destinations, cleanup on failure. |
| `unit` | [`crescendo_launcher_orchestration_test`](../tests/launcher_orchestration_test.cpp) | SDK discovery, process output and cancellation, per-config CMake directories, launch metadata, stale output handling, incremental reuse, and Linux crash recovery. |
| `install`, `integration` | [`crescendo_installed_sdk_test`](../tests/installed_sdk_test.cmake) | Staged installation, supported launchers and resources, public header self-containment, external host compilation and staging, configuration isolation, relocation, path/content isolation, and native Player editor-symbol checks. No display is needed. Uses `readelf`/`llvm-readelf` for the launcher and `nm`/`llvm-nm` for the Player. |
| `gpu`, `integration` | [`crescendo_engine_lifecycle_test`](../tests/engine_lifecycle_test.cpp) | Native project switching and resource release, editor and material previews, HDR and audio reset, MSAA, portable scene/material references, relocatable assets, preflight rejection, and recovery after failed restore. Requires a graphical session and Vulkan. |
| `gpu`, `integration` | [`crescendo_editor_ui_validation_test`](../tests/editor_ui_validation_test.cpp) | Editor ImGui startup (docking, SDL2/Vulkan backends, custom theme), project loading, viewport resizing, MSAA switching, and shutdown. Requires a graphical session and Vulkan; visual appearance is not asserted. |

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

## Unsupported claims and open gaps

- **Vulkan deferred lighting and SSAO:** the current material pass evaluates lighting directly. Screen-space reflection trace/resolve is deferred; the SSAO setting does not establish an active SSAO pass.
- **Platforms and performance:** no supported Windows build, cross-distribution compatibility matrix, browser feature parity, or reproducible rendering/loading/memory benchmark results are claimed. A launcher-only platform branch is not full SDK support.
- **Shipping and extensibility:** a native scene Player is present, but not a session loader or archive-only shipping solution. The SDK does not promise a stable plug-in ABI or a fully backend-neutral public type system.
- **Coverage depth:** dedicated shader/image comparison, broad GPU and driver coverage, road/terrain/undo regression tests, full Packer-to-runtime verification, and broader scene/physics/audio/entity lifetime checks are still needed to make stronger claims. The audit did not establish a validated `ktx` CLI version matrix. See [contribution guidance](contributing.md) for publishing new evidence.
- **SDK scope:** companion planning tools and research directions are not part of the SDK capability inventory unless they have a public build or runtime path. A linked dependency or experimental scene tool does not imply a completed production workflow.

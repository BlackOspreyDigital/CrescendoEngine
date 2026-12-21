# Crescendo Regression Tests

CTest integration is enabled for native builds. Tests generate their own isolated fixtures in
temporary directories and remove them after each run. They do not require or modify private
project content or external project assets.

## Configure and build

Lightweight VFS and launcher tests are built by default with CTest (`CRESCENDO_BUILD_TESTS=ON`).
Standalone Spectra, SpectraLauncher, Lemur, and CrescendoPacker builds can be disabled with
`CRESCENDO_BUILD_SPECTRA=OFF`, `CRESCENDO_BUILD_LAUNCHER=OFF`, `CRESCENDO_BUILD_LEMUR=OFF`, and
`CRESCENDO_BUILD_PACKER=OFF`. Portable builds use the x86-64
SSE2 baseline by default; set `CRESCENDO_ENABLE_MARCH_NATIVE=ON` for build-workstation-specific
`-march=native` and Jolt AVX2 optimization. Distribution artifacts can disable optional Jolt
debug symbols with `-DCRESCENDO_DISTRIBUTION_BUILD=ON`. Display/Vulkan lifecycle tests are
explicitly opt-in:

```bash
cmake -S . -B build \
  -DCRESCENDO_BUILD_GPU_TESTS=ON
cmake --build build --parallel "$(nproc)"
```

## Run tests

Lightweight unit/VFS suite (no display required):

```bash
ctest --test-dir build -L unit --output-on-failure
# or directly:
./build/tests/crescendo_vfs_resource_test
```

Display/GPU integration suite (requires a graphical session and native Vulkan):

```bash
ctest --test-dir build -L gpu --output-on-failure
# or directly:
CRESCENDO_ENGINE_ROOT="$PWD/build/bin" ./build/bin/crescendo_engine_lifecycle_test
```

Run both suites:

```bash
ctest --test-dir build --output-on-failure
```

Installed-SDK consumer validation (non-GPU; requires built SDK targets):

```bash
ctest --test-dir build -L install --output-on-failure
```

The GPU lifecycle test is skipped with CTest skip code `77` when neither `DISPLAY` nor
`WAYLAND_DISPLAY` is available. Debug native builds enable `VK_LAYER_KHRONOS_validation`; monitor
the test output for validation errors when validating renderer/project lifecycle changes.

## Test categories

- `unit` / `crescendo_vfs_resource_test`: namespace resolution, canonical project roots, project-reference
  normalization, read/write, traversal and symlink containment, no-cwd-fallback behavior, explicit
  external-file resolution, project directory/tag listing, cache identities, and archive lifecycle.
- `unit` / `crescendo_launcher_test`: project manifest inspection, recent-project TOML persistence,
  duplicate/pinned/missing/malformed handling, removal safety, process launch/reap behavior, and
  installed-prefix path resolution.
- `unit` / `crescendo_project_generator_test`: versioned template loading and metadata for all controller
  templates, deterministic placeholder substitution, rendering-setting manifest generation, generated
  project/source-contract/privacy checks, C++ identifier validation, destination/SDK/symlink/traversal
  rejection, and template failure cleanup.
- `unit` / `crescendo_launcher_orchestration_test`: argument-vector process execution with cwd/environment
  and async stdout/stderr capture/cancellation, installed SDK validation/discovery/settings persistence,
  asynchronous CMake build phases, Debug/Release build directories, metadata executable resolution,
  incremental reuse, configure/compile failure handling, stale build metadata rejection, and cancellation
  recovery.
- `gpu` / `crescendo_engine_lifecycle_test`: Engine/Vulkan project switching, renderer resource
  release, editor ImGui descriptor isolation, material previews, HDR sky reset, audio stop, MSAA
  switching, nested scenes, portable scene/material references, project config/material/synth/WAV
  persistence, procedural audio generation, project relocation with models/materials/textures/sidecars,
  preflight rejection, and post-teardown neutral recovery.
- `install` / `crescendo_installed_sdk_test`: temporary SDK installation, `find_package(Crescendo
  CONFIG REQUIRED)`, installed public header self-containment, external host compilation, runtime
  resource staging, relocated SDK rebuild, config-specific library isolation, source/build path
  checks, and retired compatibility isolation.

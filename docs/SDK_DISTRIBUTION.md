# SDK distribution and CMake integration

This is the native SDK install and consumer reference. For the public preview download and first-project tutorial, see [Getting started](getting-started.md). Source installs described here are built from the current checkout and may differ from the published preview.

## Requirements

**Supported preview platform:** Arch Linux x86-64 is the validated environment. Windows is not supported. Other distributions, CPU architectures, and binary ABI combinations are not verified. The native runtime needs an SDL2 graphical session, the Vulkan loader, and a Vulkan 1.3 driver/device with swapchain support, dynamic rendering, and synchronization2. See [native rendering requirements](rendering.md) for the renderer contract. Use a compatible Linux userspace and runtime libraries; Crescendo being static does not make the executables system-independent.

| Workflow | Requirements beyond a compatible runtime |
| --- | --- |
| Run the binary SDK | No compiler for generic Spectra. SpectraLauncher itself uses SDL2 and its own ImGui SDL renderer, not the engine or Vulkan. |
| Build a host against an installed SDK | CMake 3.24+, a C++17 compiler/linker, Make or Ninja, SDL2 and Vulkan development files, GLM headers, `pkg-config` with Lua 5.4 development files, the KTX-Software development package (`Ktx` CMake package), and platform thread support. No checkout, shader compiler, or dependency downloads are required by the SDK package. |
| Build the SDK from source | The same native development dependencies plus Git, initialized submodules (including ImGui and Ozz), and `glslc` to compile native shaders. CMake FetchContent obtains Jolt and ENet; access to those sources or a prepared cache is required. |

The Debug native renderer requests `VK_LAYER_KHRONOS_validation`; install the Vulkan validation layers to run Debug builds. See [Engineering and validation](engineering.md#native-vulkan-validation). The optional `ktx` command-line cooker is separate from linking the KTX library; see [Texture recipes](assets.md).

Native hosts link SPIRV-Tools for [project graphics shader validation](project-shaders.md); install its CMake package where the SDK will be used. Source builds also need SPIRV-Headers. Only projects that build their own graphics shaders need `glslc` and `spirv-val` in the SDK consumer build.

The portable x86-64 build defaults to the SSE2 CPU baseline. `CRESCENDO_ENABLE_MARCH_NATIVE=ON` enables workstation-specific code generation including Jolt's AVX2 path; do not use that option to build redistributed archives. `CRESCENDO_DISTRIBUTION_BUILD=ON` disables optional Jolt debug symbols. GNU/Clang native builds remap source and build paths in diagnostics and debug information; that is not a substitute for a publication review.

## Install from source

After initializing submodules as shown in [Getting started](getting-started.md#build-from-source), configure from the repository root. You do not need to run `dev.sh` first. Use a fresh, dedicated prefix you own for each SDK version. CMake installation does not remove outdated files from previous installs.

```bash
sdk_prefix="$(mktemp -d "$HOME/crescendo-sdk.XXXXXXXX")" || exit 1
cmake -S . -B build-install \
  -DCMAKE_BUILD_TYPE=Release \
  -DCRESCENDO_ENABLE_MARCH_NATIVE=OFF \
  -DCRESCENDO_DISTRIBUTION_BUILD=ON \
  -DCMAKE_INSTALL_PREFIX="$sdk_prefix"
cmake --build build-install --parallel "$(nproc)"
cmake --install build-install --prefix "$sdk_prefix"
printf 'Crescendo SDK prefix: %s\n' "$sdk_prefix"
```

These examples use a single-configuration generator, such as Make or Ninja. Use the consumer's matching configuration: the install above provides Release libraries. To add Debug libraries for the *same SDK revision* to that dedicated prefix, configure and build in a separate directory with `-DCMAKE_BUILD_TYPE=Debug` and the same prefix and CPU settings. Libraries use configuration-specific directories; installed executables and runtime files share a common location, so the last install supplies them. Do not layer a different SDK revision on top.

From a native source build, executables are under the build directory's `bin/`. Spectra, SpectraLauncher, Lemur, and CrescendoPacker build by default and can be disabled with `CRESCENDO_BUILD_SPECTRA`, `CRESCENDO_BUILD_LAUNCHER`, `CRESCENDO_BUILD_LEMUR`, and `CRESCENDO_BUILD_PACKER`, respectively. Native `CrescendoPlayer` is not gated by those options. Regression targets and GPU opt-in are described in [Engineering and validation](engineering.md#run-the-regressions).

### Installed layout

With the default GNUInstallDirs layout (the primary library directory may vary):

```text
<prefix>/
  bin/Spectra, bin/SpectraLauncher   editor and project launcher, when enabled
  bin/CrescendoPlayer               current source install, not v0.1.0-alpha.1
  bin/shaders/, bin/conf/           runtime resources beside executables
  include/crescendo/                public SDK headers and bundled public headers
  include/Jolt/                     bundled Jolt headers
  lib/crescendo/<Config>/            SDK and selected bundled static libraries
  lib/cmake/Crescendo/              package, targets, version, resource helper
  share/crescendo/shaders/          precompiled engine shaders
  share/crescendo/conf/             engine_settings.toml
  share/crescendo/templates/        versioned public project templates
  share/crescendo/licenses/         first-party and third-party license material
  share/doc/crescendo/               README, LICENSE, SDK and Flux guides
```

Lemur and CrescendoPacker are source build tools, not installed by these rules. The package includes selected Jolt, ENet, and Ozz artifacts, not their upstream install trees. Jolt's usage requirements come from the actual linked build. The public package exports `Crescendo::Core`, `Crescendo::SpectraHost`, `Crescendo::ImGui`, and `Crescendo::Jolt`; use the target that supplies the interface you need rather than manually linking archives. SDL2, Vulkan/VMA, GLM, Jolt, and ImGui types still appear in parts of the public surface, so dependency compatibility matters. Rebuild consumers when upgrading the SDK; neither API nor ABI stability is promised during the preview. Source-tree `add_subdirectory` builds are available for development, not required by installed external projects.

On Linux, installed Spectra applications include desktop entries and the Crescendo icon. For menu launch and icon lookup from a custom SDK prefix, the desktop session must have the prefix's `bin` directory on `PATH` and its `share` directory on `XDG_DATA_DIRS`. Direct launches set the window icon on X11 and on Wayland compositors that support the window icon protocol.

### Select an SDK in SpectraLauncher

A usable launcher installation includes generic Spectra, the CMake package, public headers, matching libraries, staged resources, and templates. Discovery checks an explicit `--sdk-prefix <absolute-prefix>`, its saved location in `user://spectra/launcher-settings.toml`, or the install relative to the launcher. There is no automatic fallback to an SDK source checkout. The launcher can generate Blank, First Person, Third Person, Top Down, RTS, and Vehicle Sandbox projects from included templates without fetching project assets. Controller templates create procedural meshes at runtime; they do not rely on a persistent general-purpose primitive-mesh scene component. See [launcher actions](runtime.md#launch-modes) for build and launch behavior.

## Consume the installed SDK

The following `CMakeLists.txt` defines a project-owned Spectra host. Supply `src/main.cpp` and `src/GameSession.cpp` in the project. The [runtime guide](runtime.md#external-c-gameplay-sessions) explains the entry point and session contract; the installed Blank template also contains an implementation.

```cmake
cmake_minimum_required(VERSION 3.24)
project(MyGameHost LANGUAGES CXX)

find_package(Crescendo CONFIG REQUIRED)

add_executable(MyGameHost src/main.cpp src/GameSession.cpp)
target_link_libraries(MyGameHost PRIVATE Crescendo::SpectraHost)
crescendo_add_runtime_resources(MyGameHost)

set_target_properties(MyGameHost PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/runtime"
)

file(GENERATE
    OUTPUT "${CMAKE_BINARY_DIR}/crescendo-project-metadata-$<CONFIG>.toml"
    CONTENT "schema_version = 1\nproject_identifier = \"MyGameHost\"\nconfiguration = \"$<CONFIG>\"\nexecutable = \"$<TARGET_FILE:MyGameHost>\"\n"
)
```

`Crescendo::SpectraHost` propagates the C++17 requirement. The generated TOML is used by the launcher to find the host rather than guessing an executable path. `crescendo_add_runtime_resources` stages precompiled shaders and engine configuration beside each executable target. It supports single- and multi-configuration generators and does not invoke `glslc` for installed consumers.

From the project root, with `sdk_prefix` set to the chosen installation prefix and a matching Release library set installed:

```bash
cmake -S . -B build/Release \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$sdk_prefix"
cmake --build build/Release --parallel "$(nproc)"
```

Do not run independent CMake invocations concurrently against the same build directory. Installed consumers sharing an executable directory must use the same SDK resource set. See [resource namespaces](runtime.md#resource-namespaces) for relocating an executable with its staged files.

For native CPU effects, use `<crescendo/Flux.hpp>` from `Crescendo::Core`. The [Flux guide](flux.md) covers standalone use and the Engine-owned project session integration. Versioned authoring data and the renderer/material binding workflow use `<crescendo/FluxAsset.hpp>`, documented in the [`.vfx` asset guide](vfx-assets.md).

For native vegetation preparation, use `<crescendo/Grove.hpp>` from `Crescendo::Core` or the installed `CrescendoGrove` tool. The [`.tree` guide](grove-tree-assets.md) covers validation, deterministic preparation, and preview scene export. For procedural tree authoring, use `<crescendo/GroveProcedural.hpp>` from `Crescendo::Core` and the `CrescendoGrove --preset` / `--compile` workflows; the [procedural authoring guide](grove-procedural-authoring.md) covers `.gtree` validation, deterministic generation, presets, runtime compilation, imported-mesh attachments and impostors. For scene placements, cells, culling and LOD selection, use `<crescendo/GroveVegetation.hpp>` and the [Grove vegetation rendering guide](grove-vegetation.md).

## Native auxiliary scene view

A project session can request one lightweight render of the active scene through
`ProjectSession::RequestAuxiliaryView()`. Return a world-space position, forward and up
vectors, horizontal FOV in degrees, clip planes, and pixel dimensions
(`include/crescendo/AuxiliaryView.hpp`). Return a zero extent when the view is disabled.
Set `refresh = false` to reuse the previous image between updates. The renderer still
draws the first frame and the first frame at a new extent. An optional exclusion array
contains scene entity pointers borrowed for this frame only; exclusion does not hide
an entity from the main view and is not transitive to its children.

In `DrawViewportOverlay()`, use the session context's renderer to get
`GetAuxiliaryViewImage()`. If available, pass the opaque `texture` to the native ImGui
draw list and size the image using its returned dimensions. Do not cache the texture
handle across frames. A rear-view mirror can swap its U coordinates at presentation
time without mirroring scene geometry or the camera. Outside native gameplay, or
on a renderer without this capability, there is no image.

The renderer owns the color/depth targets and schedules their writes before HUD
sampling. The lightweight view uses existing scene assets but does not render a
second HUD or run simulation. It omits editor overlays, custom project materials,
and main-view effects such as screen-space reflections and shadow passes.
`GetAuxiliaryViewStats()` reports the latest auxiliary update, with GPU timing
available only on graphics queues that support timestamps. Rebuild the host
against the same SDK revision as the engine libraries.

When the project PSX/retro profile is enabled, the auxiliary image uses the same
nearest-neighbor HUD sampling, ordered dithering, and 5-bit color quantization as
the main view. `IRenderer::GetRetroRenderHeight()` reports the active main-view
internal height (zero when the profile is off); projects can use it and their HUD
display extent to request a matching lower render resolution.

## Current validation scope

Native Linux x86-64 single-config Debug and Release passed the unit, GPU, and installed SDK suites, including external consumer builds and relocation. Ninja Multi-Config Debug and Release passed both native GPU tests. Vulkan validation was enabled for Debug. Manual integration testing reported clean audio playback, successful gameplay loading, and asset importing.

These results do not certify Windows, cross-distribution ABI compatibility, Emscripten/WebGPU, exhaustive gameplay, or all external asset formats. Installed SDK consumers were tested in separate single-config Debug and Release builds, distinct from the multi-config native GPU run. See [validation coverage](engineering.md#coverage-map) and [dependency provenance and licenses](dependencies.md).

Sources: [build and install rules](../CMakeLists.txt), [installed package](../cmake/CrescendoConfig.cmake.in), [resource staging helper](../cmake/CrescendoRuntimeResources.cmake), [Blank template build](../templates/blank/files/CMakeLists.txt.in).

# Building and Consuming the Crescendo SDK

## Supported target

Phase 3C validates native Linux x86-64 development and static external gameplay
hosts. The distribution CPU baseline is x86-64 with SSE2 only; `-march=native`
and Jolt's AVX/AVX2/FMA/SSE4 options are disabled by default. No cross-CPU or
cross-platform compatibility is claimed beyond the tested configuration.

For local development on the build workstation, opt into native code
generation with:

```bash
cmake -S . -B build -DCRESCENDO_ENABLE_MARCH_NATIVE=ON
```

Do not use that native option for portable distribution builds.

## Required native system dependencies

Configure/build requires:

- CMake 3.24 or newer
- A C++17 compiler and linker
- Ninja or Make
- `glslc` (Vulkan SDK shader compiler)
- SDL2 development headers and library
- Vulkan headers/loader
- GLM development headers
- `pkg-config` and Lua 5.4 development files
- KTX-Software development files and `ktx` CMake package
- Threads/platform runtime libraries

The first source configure uses CMake FetchContent to obtain Jolt Physics and
ENet; Ozz is built from `deps/ozz-animation`. A machine configuring from source
needs network access or a prepared cache/dependency source. Installed SDK
consumption does not require network access.

Portable distribution builds should enable:

```bash
-DCRESCENDO_DISTRIBUTION_BUILD=ON
```

This disables optional Jolt debug symbols for distribution artifacts and relies
on the SDK's source/build path remapping (`-ffile-prefix-map`) so workstation
source and build paths are not baked into Release diagnostics or debug sections.
Local development builds leave `CRESCENDO_DISTRIBUTION_BUILD=OFF` to preserve
optional debugging symbols.

## Build Crescendo from source

Public native development build:

```bash
cmake -S . -B build \
  -DCRESCENDO_BUILD_GPU_TESTS=ON
cmake --build build --parallel "$(nproc)"
```

Standalone behavior builds `Spectra`, `SpectraLauncher`, `Lemur`, and
`CrescendoPacker` by default.
They can be disabled individually with:

- `CRESCENDO_BUILD_SPECTRA=OFF`
- `CRESCENDO_BUILD_LAUNCHER=OFF`
- `CRESCENDO_BUILD_LEMUR=OFF`
- `CRESCENDO_BUILD_PACKER=OFF`
- `CRESCENDO_BUILD_TESTS=OFF`

## Install the SDK

Install into a fresh, dedicated directory you own. Do not install over an older
SDK or use a shared or system prefix such as `/usr` or `/usr/local`. Choose a
fresh prefix for each SDK update, then point consumers and the launcher at the
new prefix. Installation does not remove files from older installs.

```bash
sdk_prefix="$(mktemp -d "$HOME/crescendo-sdk.XXXXXXXX")" || exit 1
cmake -S . -B build-install \
  -DCMAKE_BUILD_TYPE=Release \
  -DCRESCENDO_BUILD_GPU_TESTS=OFF \
  -DCRESCENDO_ENABLE_MARCH_NATIVE=OFF \
  -DCRESCENDO_DISTRIBUTION_BUILD=ON \
  -DCMAKE_INSTALL_PREFIX="$sdk_prefix"
cmake --build build-install --parallel "$(nproc)"
cmake --install build-install --prefix "$sdk_prefix"
printf 'Crescendo SDK prefix: %s\n' "$sdk_prefix"
```

Installed layout (with GNUInstallDirs defaults):

```text
<prefix>/
  include/crescendo/                  canonical public headers
  include/crescendo/components/       public component headers
  include/crescendo/components/...
  include/crescendo/third_party/imgui/ bundled ImGui/ImGuizmo headers
  include/crescendo/vendor/           vk_mem_alloc.h
  include/Jolt/                       bundled Jolt headers
  bin/Spectra                         installed neutral Spectra editor executable
  bin/SpectraLauncher                 lightweight SDL2/ImGui project browser
  bin/shaders/, bin/conf/             runtime resources beside installed Spectra
  lib/crescendo/<Config>/             config-specific SDK and bundled static libraries
  lib/cmake/Crescendo/                CrescendoConfig, targets, version, resource helper
  share/crescendo/shaders/            precompiled engine shaders
  share/crescendo/conf/               engine_settings.toml
  share/crescendo/templates/          versioned installed project templates
  share/crescendo/licenses/           preserved third-party notices/licenses
  share/doc/crescendo/                README, LICENSE, distribution guide
```

Libraries are installed under a configuration-specific directory
(`lib/crescendo/Debug`, `lib/crescendo/Release`, and so on) so installing Debug
and Release SDK builds into the same prefix does not overwrite one another.
Only the SDK-selected Jolt/ENet/Ozz artifacts are installed: the bundled static
libraries and Jolt headers. Upstream install rules do not run.
Jolt's exported usage requirements are generated from the actual Jolt target
configuration, not duplicated in the package config template.

The launcher resolves the installed `bin/Spectra` executable and
`share/crescendo/templates` relative to its own location and supports an explicit
`--sdk-prefix <absolute-prefix>` override. It does not require the working directory
to be the SDK checkout or a project root. `SpectraLauncher` links SDL2 and its own
SDL_Renderer ImGui backends only; it does not link `CrescendoCore`, Vulkan, Jolt,
audio, physics, or rendering servers. The New Project wizard generates external
project-owned source and CMake files from the installed versioned templates and
never compiles or executes generated gameplay code.

Installed controller templates include Blank Project, First Person, Third Person,
Top Down, RTS, and Vehicle Sandbox. Controller templates generate project-owned
session/controller C++ source and CMake files that consume only public Crescendo
headers and exported targets. Templates require no private assets, SDK source
checkout, or external downloads. The generated projects use runtime procedural
mesh primitives and public PhysicsServer/Jolt APIs because the current scene
serialization schema has no persistent native primitive-mesh component.

`SpectraLauncher` validates installed SDKs through their CMake package, public
headers, configuration-specific static libraries, runtime shaders/configuration,
and reusable Spectra executable. SDK discovery supports an explicit
`--sdk-prefix`, the previously configured location in
`user://spectra/launcher-settings.toml`, and launcher-relative installation
discovery. The launcher never falls back to the SDK source checkout. Build
actions run argument-vector CMake configure/build processes asynchronously in
project-owned `build/<Config>` directories, capture stdout/stderr, support
cancellation, reuse valid incremental build directories, and resolve host
executables through CMake-generated per-configuration launch metadata.

The SDK does not require root or installation into system directories.

## Consume through find_package

External projects consume the installed SDK through the exported package:

```cmake
cmake_minimum_required(VERSION 3.24)
project(MyGameHost CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Crescendo CONFIG REQUIRED)

add_executable(MyGameHost
    src/main.cpp
    src/MyGameSession.cpp
)

target_include_directories(MyGameHost PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(MyGameHost PRIVATE Crescendo::SpectraHost)

crescendo_add_runtime_resources(MyGameHost)

set_target_properties(MyGameHost PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/runtime"
)
```

Configure with the installation prefix (`sdk_prefix` from the install step above,
or set it to the chosen prefix in a new shell):

```bash
cmake -S /path/to/my-game -B /path/to/my-game/build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$sdk_prefix"
cmake --build /path/to/my-game/build --parallel "$(nproc)"
```

`crescendo_add_runtime_resources(MyGameHost)` stages the installed `conf/` and
`shaders/` beside the executable. It is generator-independent, supports
single-config and multi-config generators, supports multiple independent host
targets, and does not compile shaders or read the original SDK source tree.

## Minimal external gameplay host entry point

`main.cpp`:

```cpp
#include <crescendo/SpectraHost.hpp>
#include "MyGameSession.hpp"
#include <memory>

namespace {
std::unique_ptr<Crescendo::ProjectSession> CreateSession(
    const Crescendo::Scene& scene) {
    if (!MyGameSession::WantsScene(scene)) {
        return {};
    }
    return std::make_unique<MyGameSession>();
}
}

int main(int argc, char* argv[]) {
    Crescendo::SpectraHostOptions options;
    options.windowWidth = 1280;
    options.windowHeight = 720;
    options.windowTitle = "My Game";
    return RunSpectra(argc, argv, &CreateSession, options);
}
```

The external project provides its own `ProjectSession` implementation,
`project.crescendo`, scenes, assets, gameplay sources, and configuration.
`Engine` remains the authoritative scene and project lifecycle owner; VFS
namespace policies remain `engine://`, `project://`, `user://`, `cache://`, and
reserved `package://`.

## Runtime resource resolution

- Engine-owned resources resolve through `engine://` via
  `VirtualFileSystem::ResolveEnginePath`.
- By default, `engineRoot()` is the directory containing the running executable
  (`SDL_GetBasePath()`), so the executable and its staged `shaders/` and `conf/`
  directories can be relocated together.
- An explicit absolute `CRESCENDO_ENGINE_ROOT` environment variable overrides
  executable-relative engine resource lookup.
- Project scenes, assets, tags, and configuration use `project://` rooted at the
  explicit `-project` path or scene-derived project root. No implicit working
  directory fallback is used.
- User state uses `user://`; disposable generated resources use `cache://`.

## Source and binary compatibility

- This checkpoint does not promise a stable binary ABI.
- SDK libraries are static and configuration-specific; external consumers should
  rebuild when the SDK or its configuration changes.
- Public headers are installed under `include/crescendo/`; internal
  implementation headers are not part of the public install interface.
- Third-party types remain exposed where required by public interfaces:
  GLM, SDL2, Vulkan/VMA, Jolt, ImGui, and `vk_mem_alloc`. These dependencies are
  propagated through target usage requirements and must be compatible with the
  installed SDK's dependency graph.
- The source-tree `add_subdirectory` workflow remains supported for development;
  installed consumers should use `find_package(Crescendo CONFIG REQUIRED)`.
- Installed SDK regression coverage is available as the
  `crescendo_installed_sdk_test` CTest test when `CRESCENDO_BUILD_TESTS=ON`. It
  stages an installation in a temporary prefix, checks launcher and template
  artifacts and preservation of unrelated files, validates public header
  self-containment, compiles an external `find_package` consumer, checks source/build path and
  retired-compatibility isolation, relocates the prefix, and rebuilds against the
  relocated installation.
- WebGPU/Emscripten distribution is not part of Phase 3C/4B and remains deferred;
  the existing Emscripten/Jolt build blocker is unchanged.

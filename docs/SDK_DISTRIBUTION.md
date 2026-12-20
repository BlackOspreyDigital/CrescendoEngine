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

Standalone behavior builds `Spectra`, `Lemur`, and `CrescendoPacker` by default.
They can be disabled individually with:

- `CRESCENDO_BUILD_SPECTRA=OFF`
- `CRESCENDO_BUILD_LEMUR=OFF`
- `CRESCENDO_BUILD_PACKER=OFF`
- `CRESCENDO_BUILD_TESTS=OFF`

## Install the SDK

Use a user-selected prefix; root privileges are not required:

```bash
cmake -S . -B build-install \
  -DCMAKE_BUILD_TYPE=Release \
  -DCRESCENDO_BUILD_GPU_TESTS=OFF \
  -DCRESCENDO_ENABLE_MARCH_NATIVE=OFF \
  -DCRESCENDO_DISTRIBUTION_BUILD=ON \
  -DCMAKE_INSTALL_PREFIX="$HOME/crescendo-sdk"
cmake --build build-install --parallel "$(nproc)"
cmake --install build-install --prefix "$HOME/crescendo-sdk"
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
  lib/crescendo/<Config>/             config-specific SDK and bundled static libraries
  lib/cmake/Crescendo/                CrescendoConfig, targets, version, resource helper
  share/crescendo/shaders/            precompiled engine shaders
  share/crescendo/conf/               engine_settings.toml
  share/crescendo/licenses/           preserved third-party notices/licenses
  share/doc/crescendo/                README, LICENSE, distribution guide
```

Libraries are installed under a configuration-specific directory
(`lib/crescendo/Debug`, `lib/crescendo/Release`, and so on) so installing Debug
and Release SDK builds into the same prefix does not overwrite one another.
Unnecessary upstream Jolt/ENet/Ozz install artifacts are removed during
installation; only the SDK-selected bundled libraries and Jolt headers remain.
Jolt's exported usage requirements are generated from the actual Jolt target
configuration, not duplicated in the package config template.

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

Configure with the installation prefix:

```bash
cmake -S /path/to/my-game -B /path/to/my-game/build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$HOME/crescendo-sdk"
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
  installs into a temporary prefix, validates public header self-containment,
  compiles an external `find_package` consumer, checks source/build path and
  retired-compatibility isolation, relocates the prefix, and rebuilds against the
  relocated installation.
- WebGPU/Emscripten distribution is not part of Phase 3C/4B and remains deferred;
  the existing Emscripten/Jolt build blocker is unchanged.

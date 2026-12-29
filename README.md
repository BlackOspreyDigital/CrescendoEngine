# Crescendo Engine

**SDK Preview** · A modular, data-driven C++17 game engine and development SDK from [Black Osprey Digital](https://github.com/BlackOspreyDigital).

Crescendo brings native gameplay development, world authoring, and asset processing into a local-first workflow. The engine controls scene and project lifetimes and owns its runtime services. Games keep their C++ code, assets, and build in their own projects. Subsystems have explicit ownership boundaries so changes can be verified where resources are created, used, and released.

## What you can build with it

- **Render native 3D scenes.** The Vulkan backend combines forward HDR material shading with deferred screen-space reflections, cascaded sun shadows, local lights and ambient probes, procedural skies, layered transparency, and a native auxiliary scene view for HUD-only mirrors and secondary cameras.
- **Author worlds in Spectra.** Import glTF/GLB, edit scene entities and material presets, lay out roads, sculpt and paint tiled terrain, author procedural Grove trees with a live preview, and play-test in the editor.
- **Build gameplay in C++.** Link a project-owned host to the SDK and provide a `ProjectSession`. Use the engine's Jolt physics and miniaudio services or opt into managing your own simulation through the session policy.
- **Author procedural vegetation.** Build editable `.gtree` tree definitions, generate deterministic variants and LODs, compile runtime `.tree`/GLB species and impostor atlases, and inspect them in the native Spectra preview.
- **Process project assets.** Import common material images, inspect generated mips, use native KTX2 textures, and package `data/` and `tags/` as a PAK. The PAK is a content archive, not a standalone game distribution.

## SDK architecture

`CrescendoCore` is a static library. Public headers live in [`include/crescendo/`](include/crescendo/), and installed projects consume the SDK through `find_package(Crescendo CONFIG REQUIRED)`. `Crescendo::SpectraHost` provides a reusable editor and game-mode entry point for statically linked gameplay. The virtual filesystem separates engine resources, project content, user state, and generated caches. See [Engine architecture](docs/architecture.md) and [Runtime and project integration](docs/runtime.md).

## Development tools

| Tool | Responsibility |
| --- | --- |
| **Spectra** | Native scene and world editor with in-editor Play and a game mode for gameplay hosts. |
| **SpectraLauncher** | Independent project browser, template generator, and Debug/Release CMake build launcher. |
| **CrescendoPlayer** | Native source-tree target for running a scene without the editor. It does not load project C++ sessions and is not in the first preview archive. |
| **Lemur** | Prototype standalone JSON tag editor. |
| **CrescendoGrove** | Command-line Grove tool for `.tree` validation, preparation, preview and impostor export, plus `.gtree` preset generation and runtime compilation. |
| **CrescendoPacker** | Command-line content archiver with optional texture cooking. |

## Engineering and validation

Crescendo uses regression tests for resource paths, project generation, launch orchestration, installed SDK consumption, and native engine lifecycle. Acceptance for **v0.1.0-alpha.1** recorded 434 regression assertions per configuration, 24 template builds across the original and relocated SDKs, and 13 engine runs with no logged Vulkan validation errors. These are release-specific results, not blanket coverage or a result for later source changes. See [Engineering and validation](docs/engineering.md) for scope and gaps.

## Quick start

- **Use the preview:** Download the Linux x86-64 archive and checksum from [v0.1.0-alpha.1](https://github.com/BlackOspreyDigital/CrescendoEngine/releases/tag/v0.1.0-alpha.1). Verify and extract it, then run `bin/SpectraLauncher` from the extracted SDK.
- **Build from source:** After installing the [native build dependencies](docs/SDK_DISTRIBUTION.md#requirements), initialize submodules with `git submodule update --init --recursive` and run `./dev.sh` to build the development SDK and start the launcher.

[Getting started](docs/getting-started.md) covers both paths and walks through the first project.

## Documentation

[Documentation index](docs/index.md) · [Rendering](docs/rendering.md) · [Spectra editor](docs/spectra.md) · [Grove procedural trees](docs/grove-procedural-authoring.md) · [Asset pipeline](docs/assets.md) · [SDK distribution and CMake](docs/SDK_DISTRIBUTION.md)

## Development status

The SDK Preview is validated for Arch Linux x86-64. Windows is not supported, cross-distribution binary compatibility is not guaranteed, and public APIs and ABI can change during alpha. WebGPU/Emscripten is experimental; it is not a supported SDK distribution or a Vulkan feature-parity target today. Current work focuses on API and lifecycle stabilization, broader regression coverage, and a more complete project-to-runtime asset workflow.

## License and contributions

First-party Crescendo Engine and SDK code is [MIT-licensed](LICENSE). Independently owned game projects are not part of the SDK; third-party code and assets retain their own [licenses](cmake/THIRD_PARTY_LICENSES.md) and [notices](cmake/THIRD_PARTY_NOTICES.md).

See [Contributing to the documentation](docs/contributing.md) and the [repository engineering guidance](AGENTS.md). Project updates and discussion are on the [Black Osprey Digital Discord](https://discord.gg/Qad36zEp4K).

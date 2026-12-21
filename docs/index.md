# Crescendo SDK documentation

Crescendo is a native-first C++17 game engine and world-authoring SDK. These pages describe the current source tree unless they explicitly refer to a release or a historical report. The first binary SDK Preview is [v0.1.0-alpha.1](https://github.com/BlackOspreyDigital/CrescendoEngine/releases/tag/v0.1.0-alpha.1) for Linux x86-64.

| Start here | What it covers |
| --- | --- |
| [Getting started](getting-started.md) | Get the preview or build from source, then create and open a project. |
| [Engine architecture](architecture.md) | Public interfaces, server and scene ownership, physics, audio, and integration boundaries. |
| [Rendering](rendering.md) | Native Vulkan frame pipeline, shading and lighting, GPU lifetimes, and WebGPU limits. |
| [Spectra editor](spectra.md) | Scene authoring, terrain and roads, materials, lighting, project settings, and play-testing. |
| [Asset pipeline](assets.md) | Importing, material textures, tag authoring, texture cooking, and PAKs. |
| [Runtime and project integration](runtime.md) | Project manifests, launch modes, external C++ sessions, lifecycle, and VFS namespaces. |
| [SDK distribution and CMake](SDK_DISTRIBUTION.md) | Dependencies, install layout, CMake exports, host builds, and runtime resource staging. |
| [Engineering and validation](engineering.md) | Capability and evidence inventory, regression commands, and current gaps. |
| [Documentation contributions](contributing.md) | Which pages to update, standards for examples and evidence, and publication checks. |

## Historical records

- [First SDK Preview acceptance](SDK_RELEASE_ACCEPTANCE.md): results and limits for the release artifact, not the current checkout.
- [Pre-SDK architecture audit](ARCHITECTURE_AUDIT.md): original boundaries, risks, and migration proposal. Use [Engine architecture](architecture.md) and [Engineering and validation](engineering.md) for current status.

# Crescendo SDK documentation

Crescendo is a native-first C++17 game engine and world-authoring SDK. These pages describe the current source tree unless they explicitly refer to a release or a historical report. The first binary SDK Preview is [v0.1.0-alpha.1](https://github.com/BlackOspreyDigital/CrescendoEngine/releases/tag/v0.1.0-alpha.1) for Linux x86-64.

| Start here | What it covers |
| --- | --- |
| [Getting started](getting-started.md) | Get the preview or build from source, then create and open a project. |
| [Engine architecture](architecture.md) | Public interfaces, server and scene ownership, physics, audio, and integration boundaries. |
| [Rendering](rendering.md) | Native Vulkan frame pipeline, shading and lighting, GPU lifetimes, and WebGPU limits. |
| [Spectra editor](spectra.md) | Scene authoring, terrain and roads, materials, lighting, project settings, and play-testing. |
| [Asset pipeline](assets.md) | Importing, material textures, tag authoring, texture cooking, and PAKs. |
| [Grove vegetation](grove.md) | Blender foliage authoring, native renderer capability audit, and Grove implementation phases. |
| [Grove vegetation rendering](grove-vegetation.md) | Scene placements, spatial cells, culling, LOD hysteresis and native instanced rendering. |
| [Grove scatter and collisions](grove-scatter.md) | Deterministic terrain/road scatter, exclusions, static trunk collision and Spectra authoring. |
| [Grove wind and LOD crossfades](grove-wind-lod.md) | Authored wind weights, world wind/gust deformation, conservative wind bounds and dither LOD transitions. |
| [Grove impostors and streaming](grove-impostors-streaming.md) | Offline azimuth impostor atlases and camera-driven resident scatter-cell streaming. |
| [Grove forest editor and GPU culling](grove-forest-editor.md) | GPU-driven instance culling, async scatter workers, expanded Spectra forest editing and Turismo validation. |
| [Grove Phase 8 validation](grove-phase8-validation.md) | Coalesced GPU cull dispatches, selection caching, impostor angular blending, 1k–100k parity benchmarks and screenshots. |
| [Grove Phase 9 validation](grove-phase9-validation.md) | Enabled toggle, road-edge bands and clustered density, Turismo placeholder library, vegetation scene, gameplay captures and density benchmarks. |
| [Grove procedural tree authoring](grove-procedural-authoring.md) | Editable `.gtree` definitions, deterministic generation, starter presets, runtime `.tree`/GLB/impostor compilation, imported-mesh attachments and CLI workflows. |
| [Grove Phase 10 validation](grove-phase10-validation.md) | Spectra tree editor workflow, Vulkan preview validation, Turismo procedural species and showcase scenes, SDK coverage and limits. |
| [Grove Phase 11 validation](grove-phase11-validation.md) | Grove Studio workspace, reusable node graph, visual reparenting/undo, dynamic preview, grouped inspector, workflow screenshots and test results. |
| [Grove Phase 11C validation](grove-phase11c-validation.md) | Foliage atlas schema and authoring, configurable card geometry/distribution, reusable curve editor, preview isolation/debug overlays, visual correctness audit with matched before/after evidence, starter budgets, workflow screenshots and test results. |
| [Grove Phase 11D validation](grove-phase11d-validation.md) | Branch distributions and curves, canopy envelopes, forks/terminal twigs, foliage coverage/overdraw, ground clumps and multi-stem shrubs, revised starter species, stable branch identities, Studio integration and matched visual/runtime evidence. |
| [Grove Phase 11E validation](grove-phase11e-validation.md) | Opt-in GPU-resident instance storage, dirty staging uploads, cull/finalize timestamp instrumentation, CPU/GPU audit, Release 1k–250k benchmarks, parity capture and Turismo validation. |
| [Grove Phase 11E.1 validation](grove-phase11e1-validation.md) | Reusable landscape surface sampling, material-aware scatter filters, incremental paint invalidation, Spectra Surface Filtering/eligibility overlay and Turismo validation. |
| [Grove Phase 11F validation](grove-phase11f-validation.md) | Opt-in GPU-driven resident visibility/LOD classification and compaction, per-slot metadata/active lists/batch parameters, pixel parity and filtered Turismo validation. |
| [Grove Phase 11G validation](grove-phase11g-validation.md) | Opt-in reversed-Z Hi-Z depth pyramid, post-opaque pass split, conservative GPU-driven occlusion culling, pixel parity and filtered Turismo validation. |
| [Grove Phase 11G.1 validation](grove-phase11g1-validation.md) | Hi-Z correctness/performance stabilization: MSAA MIN resolve or safe fallback, non-power-of-two reduction, projected-AABB and synchronization fixes, odd-dimension reference tests, exact parity and Release RTX 3060 benchmarks. |
| [Native auxiliary scene view](SDK_DISTRIBUTION.md#native-auxiliary-scene-view) | HUD-only native secondary render API, entity exclusion, PSX display sampling and lifecycle limits. |
| [Runtime and project integration](runtime.md) | Project manifests, launch modes, external C++ sessions, lifecycle, and VFS namespaces. |
| [SDK distribution and CMake](SDK_DISTRIBUTION.md) | Dependencies, install layout, CMake exports, host builds, and runtime resource staging. |
| [Engineering and validation](engineering.md) | Capability and evidence inventory, regression commands, and current gaps. |
| [Documentation contributions](contributing.md) | Which pages to update, standards for examples and evidence, and publication checks. |

## Historical records

- [First SDK Preview acceptance](SDK_RELEASE_ACCEPTANCE.md): results and limits for the release artifact, not the current checkout.
- [Pre-SDK architecture audit](ARCHITECTURE_AUDIT.md): original boundaries, risks, and migration proposal. Use [Engine architecture](architecture.md) and [Engineering and validation](engineering.md) for current status.

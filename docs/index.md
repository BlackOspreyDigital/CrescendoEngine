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
| [Planet Phase 12A validation](planet-phase12a-validation.md) | Deterministic seeded planet preview baseline, finite pole-safe smooth normals, generator diagnostics, visual fixture, screenshots and tests. |
| [Planet Phase 12B validation](planet-phase12b-validation.md) | Public planet definition/reference-frame contract, schema-versioned scene persistence, Scene planet cache, double camera accessors and installed SDK coverage. |
| [Planet Phase 12C validation](planet-phase12c-validation.md) | Authoritative signed-density field, seeded ridged terrain, opt-in cave carving, deterministic volumetric tetrahedral extraction, schema v2 and updated visual baseline. |
| [Planet Phase 12D validation](planet-phase12d-validation.md) | Cube-sphere chunk identity/hierarchy, radial bands, neighbor topology, deterministic bounded LOD selection with hysteresis/restriction, chunk extraction, seam skirts and debug LOD preview. |
| [Planet Phase 12E validation](planet-phase12e-validation.md) | Bounded planet-owned async chunk workers, revision/cancellation stale rejection, deterministic streaming parity, upload/memory budgets, deferred retirement, shutdown ownership and renderer residency hooks. |
| [Planet Phase 12F validation](planet-phase12f-validation.md) | Native streamed chunk rendering, camera-relative chunk-local staging, opaque/shadow submissions, conservative reversed-Z frustum and planet-horizon culling, deferred chunk mesh retirement, visibility/render stats and visual fixture evidence. |
| [Planet Phase 12G validation](planet-phase12g-validation.md) | Planetary surface appearance contract and serialization, deterministic procedural regolith/rock/highland shading, micro-relief normals, local-centered analytic planet shadows and atmosphere rim, shader/EntityData integration and visual evidence. |
| [Planet Phase 12H validation](planet-phase12h-validation.md) | Planet surface sampler and Scene provider integration, deterministic surface revision and radial normals, inverse-square gravity helper, streamed-chunk optional collision sink, Jolt mesh collider adapter and lifecycle tests. |
| [Planet Phase 12I validation](planet-phase12i-validation.md) | Double-precision surface-to-orbit camera pose/resolve/blend/refresh contract with continuous clip planes, streaming teleport/traversal stabilization, orbit camera preview fixture and installed SDK coverage. |
| [Planet Phase 12J validation](planet-phase12j-validation.md) | Deterministic normalized planetary biome layer sampler, Grove surface-filter readiness without Grove coupling, revisioned chunk residency Loaded/Evicted notifications and installed SDK coverage. |
| Planet Phase 12 GroveWorld closeout | Closed after manual verification of wireframe alignment, LOD handoffs and seams, and removal of the shading boundary and striping. [Inter-band stitching](https://github.com/BlackOspreyDigital/CrescendoEngine/issues/3) is tracked separately; GroveWorld uses one radial band. |
| [Grove Phase 13A validation](planet-phase13a-validation.md) | Planet-local Grove placement up/planet/region identity, arbitrary-up model/bounds/collision/resident integration, deterministic planetary scatter cell generator and installed SDK coverage. |
| [Grove Phase 13B validation](planet-phase13b-validation.md) | Per-region visible/shadow/GPU-resident capacity budgets, deterministic CPU selection compaction, GPU candidate filtering before output reservation, serializer validation and budget statistics. |
| [Grove Phase 13C validation](planet-phase13c-validation.md) | Camera-driven planetary scatter cell streaming, cube-face neighbor selection and budgets, cached cell generation, Grove provider placement ingestion preserved across scatter rebuilds and sync lifecycle tests. |
| [Grove Phase 13D validation](planet-phase13d-validation.md) | Opt-in bounded asynchronous planetary scatter cell generation, synchronous parity and budgets, stale-result cancellation, teleport/clear/shutdown lifecycle and provider sync consistency. |
| [Grove Phase 13E validation](planet-phase13e-validation.md) | Planet-tangent Grove wind projection, placement-local impostor azimuth/billboard orientation for arbitrary surface up, public wind helper, shader compilation and Grove render validation. |
| [Grove Phase 13F validation](planet-phase13f-validation.md) | Terrain surface-chunk residency gating for planetary scatter streaming, PlanetChunkStreamer callback/revision bridge, immediate eviction pruning, async cancellation and provider sync tests. |
| [Planet Phase 13G validation](planet-phase13g-validation.md) | Authored biome threshold/influence settings, schema v3 persistence with legacy defaults, surface revision hashing, deterministic weight tests and installed SDK coverage. |
| [Planet Phase 13H validation](planet-phase13h-validation.md) | EditorUI planet surface appearance and biome-layer authoring controls, validation-safe clamps, reset defaults and headless inspector interaction coverage. |
| [Planet Phase 13I–13M validation](planet-phase13i-validation.md) | Authored biome asset JSON/VFS format, dynamic shared Grove output-slot compaction, dedicated per-planet chunk GPU batching, renderer-managed planet streaming with EditorUI controls, schema v4 persistence and planet-oriented impostor render fixture. |
| [Planet Phase 13N validation](planet-phase13n-validation.md) | Multi-planet Grove scatter coordinator with deterministic provider ownership, per-planet terrain residency routing, coordinated provider sync/removal and async shutdown coverage. |
| [Planet Phase 13O validation](planet-phase13o-validation.md) | Scene schema v5 biome asset binding, component load/save/hot-reload with content-hash cache, automatic Engine refresh, EditorUI asset controls and contract/UI coverage. |
| [Planet Phase 13P validation](planet-phase13p-validation.md) | Richer streaming LOD policy: bias refinement/coarsening, screen-space pixel budget and vertical-FOV projection, max view distance cutoff, schema v6 persistence and inspector controls. |
| [Planet Phase 13Q validation](planet-phase13q-validation.md) | Runtime multi-planet Grove scatter orchestration: per-planet scatter config in schema v7, Engine reconciliation/sync/removal, unchanged-provider sync stability and EditorUI scatter controls. |
| [Planet Phase 13R validation](planet-phase13r-validation.md) | Runtime renderer-to-scatter terrain residency bridge, automatic live viewport/FOV LOD policy, per-planet scatter diagnostics UI and live biome validation. |
| [Planet Phase 13S validation](planet-phase13s-validation.md) | Runtime Jolt collision for streamed planet chunks: opt-in collision generation, sink factory bridge, Engine teardown ordering, schema v8 persistence, inspector controls and collider diagnostics. |
| [Planet Phase 13T validation](planet-phase13t-validation.md) | Biome authoring polish: create assets with explicit ids, preserve ids on save, palette preview swatches and scatter streaming validation. |
| [Planet Phase 13U validation](planet-phase13u-validation.md) | Multi-recipe planet Grove scatter layers: recipe-keyed coordinator layers, per-layer Engine reconciliation/diagnostics, schema v9 migration and EditorUI layer controls. |
| [Planet Phase 13V validation](planet-phase13v-validation.md) | Stateful planetary orbit camera controller with continuous clip planes and Spectra planet inspector controls for surface-to-orbit framing. |
| [Planet Phase 13W validation](planet-phase13w-validation.md) | Planet chunk LOD selection performance caching: single-pass candidate bounds/score/hysteresis caching, selected-key neighbor enforcement and ~3.8x benchmark improvement with identical selected counts. |
| [Planet Phase 13X validation](planet-phase13x-validation.md) | Deterministic climate sampling: normalized temperature/moisture in biome samples plus live inspector biome sample direction/weights/climate preview. |
| [Planet Phase 13Y validation](planet-phase13y-validation.md) | Incremental scatter layer reconciliation: per-recipe layer signatures preserve sibling streamers/providers during authoring edits; Phase 13 engine stopping point. |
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

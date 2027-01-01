# Engine architecture

Crescendo runs one active project scene through an engine-owned loop. A native project can supply its own C++ gameplay as a statically linked `ProjectSession`; the session uses engine services without taking ownership of them. This page describes the current source tree. See [Runtime and project integration](runtime.md) for launch and project transitions, and [Engineering and validation](engineering.md) for release evidence and coverage.

## Native hosts and build boundaries

```mermaid
flowchart TD
    Spectra["Spectra or project-owned RunSpectra host"] --> Engine["Engine — events, update, render"]
    Player["CrescendoPlayer"] --> Engine
    Spectra --> Editor["EditorUI — Spectra presentation"]
    Engine --> SDL["DisplayServer — SDL2 window and events"]
    Engine --> Scene["Active Scene"]
    Engine --> Session["Optional ProjectSession"]
    Engine --> Physics["PhysicsServer — Jolt"]
    Engine --> Audio["AudioServer — miniaudio"]
    Engine --> RHI["IRenderer"]
    Scene --> Entities["Entities own their components"]
    RHI --> Vulkan["RenderingServer — Vulkan and VMA"]
    Vulkan --> Editor
    Vulkan --> Fullscreen["Fullscreen presentation when no EditorUI is supplied"]
```

The arrows show composition and calls, not ownership in every case. Native Spectra passes an `EditorUI` to the renderer; the renderer owns that presentation and still controls the swapchain, frame submission, and GPU resource lifetime. Spectra's game mode uses the same host and can present a session's UI. Native `CrescendoPlayer` supplies no editor or session factory and uses the renderer's fullscreen path. It exists in current source builds and installs, not in the v0.1.0-alpha.1 binary archive. See [Spectra](spectra.md), [launch modes](runtime.md#launch-modes), and [Rendering](rendering.md).

| Build target | Responsibility |
| --- | --- |
| `CrescendoCore` / `Crescendo::Core` | Static engine library: orchestration, scene, runtime readers, asset loaders, native renderer, input and simulation services. Native editor and authoring sources are excluded. |
| `CrescendoSpectraHost` / `Crescendo::SpectraHost` | Static library with `RunSpectra`. Links Core and ImGui and, on native builds, supplies the editor, inspectors, and authoring writers. The generic `Spectra` executable and project-owned gameplay hosts use this entry point. |
| `CrescendoPlayer` | Native scene executable linked to Core without Spectra authoring or ImGui presentation. It does not load project gameplay code. |
| `SpectraLauncher`, `Lemur`, `CrescendoPacker` | Separate tools, not runtime services. Launcher and Lemur use SDL2/ImGui without linking Core; Packer links Core and writes content archives. |

Sources: [CMake targets and install rules](../CMakeLists.txt), [Spectra host](../src/main.cpp), [native Player](../src/PlayerEntry.cpp), [native presentation interface](../src/servers/rendering/NativePresentation.hpp).

## Public SDK and implementation headers

Include headers as `<crescendo/Name.hpp>` and link the exported CMake targets; do not add `src/` or `modules/` to a consumer's include path. The [CMake integration guide](SDK_DISTRIBUTION.md#consume-the-installed-sdk) covers package discovery and resource staging.

| Installed header group | Use |
| --- | --- |
| [`SpectraHost.hpp`](../include/crescendo/SpectraHost.hpp), [`ProjectSession.hpp`](../include/crescendo/ProjectSession.hpp), `EngineState.hpp` | Host entry point, session factory, per-frame hooks, and Editor/Playing/Paused state. |
| [`Scene.hpp`](../include/crescendo/Scene.hpp), `BaseEntity.hpp`, `Component.hpp`, [`Components.hpp`](../include/crescendo/Components.hpp), `components/`, `Heightfield.hpp`, `TerrainTiles.hpp`, `FoliageTypes.hpp` | Scene and entity data, component ownership, and terrain, road, and foliage types. |
| [`Input.hpp`](../include/crescendo/Input.hpp), `Camera.hpp`, [`PhysicsServer.hpp`](../include/crescendo/PhysicsServer.hpp), [`AudioServer.hpp`](../include/crescendo/AudioServer.hpp) | SDL input, camera controls, Jolt body access and helpers, and audio playback. |
| [`Flux.hpp`](../include/crescendo/Flux.hpp) | [Flux CPU VFX](flux.md): effect definitions, runtime handles, and bounded render snapshots. |
| [`FluxAsset.hpp`](../include/crescendo/FluxAsset.hpp) | [Serializable Flux assets](vfx-assets.md): versioned `.vfx` authoring data, compiled runtime definitions, and instance material/atlas ownership. |
| [`IRenderer.hpp`](../include/crescendo/IRenderer.hpp), `RenderTypes.hpp`, `Vertex.hpp`, `VulkanResources.hpp` | Renderer contract, mesh/vertex data, and Vulkan resource wrappers. |
| [`VirtualFileSystem.hpp`](../include/crescendo/VirtualFileSystem.hpp), `VFSFormat.hpp`, [`AssetLoader.hpp`](../include/crescendo/AssetLoader.hpp), `MaterialTextureSource.hpp`, `MaterialTextureRole.hpp`, `MaterialTextureBindings.hpp` | Resource lookup, packed archive format, model loading and restore, and material bindings. |

[`Engine`](../src/core/Engine.hpp) itself, the concrete renderer and presentation, DisplayServer, scene serialization/authoring, and scripting, networking and synth implementation headers are internal. An installed header is not a stable ABI or a backend-neutral interface: the public surface uses SDL2, GLM, Jolt, and Vulkan/VMA, and the project UI hooks expect ImGui. `IRenderer` is where Engine hands off rendering; it does not make arbitrary renderers interchangeable with the current loaders, which still access backend-specific upload paths.

## Ownership and frame order

| Owner | Lifetime and responsibility |
| --- | --- |
| [`Engine`](../src/core/Engine.cpp) | Holds the active `Scene`, `DisplayServer`, `PhysicsServer`, and `AudioServer` as members. Owns the renderer, script system, and optional session through `std::unique_ptr`. The host provides the session factory; Engine calls it after a successful scene open. The session context borrows the scene and services, including the renderer's camera. |
| [`Scene`](../src/scene/Scene.cpp) | Owns the entities in its pointer vector, along with environment settings and foliage batches. Entity indices are vector positions, not stable IDs: `DeleteEntity` unlinks hierarchy references, destroys the tracked physics body, and reindexes the remaining entities and body-map keys. Entity mutation is immediate. Spectra's separate `SceneManager` can track editor tabs, but selecting a tab does not replace the scene Engine updates and renders. |
| [`CBaseEntity`](../include/crescendo/BaseEntity.hpp) | Owns its `unique_ptr` components and the optional ENet server/client on a `node_network` entity. Component `owner` and entity parent/child pointers are non-owning. `AddComponent` attaches the object but does not call `Start`; the frame loop does not dispatch a generic `Component::Update` or entity `Spawn`/`Think`. Specific components are used by loaders, rendering, or editor code. |
| Native renderer | Owns GPU meshes, textures, descriptors, and frame resources. Entity mesh and texture IDs are renderer-local references, not saved asset identities. For example, road and terrain components release their procedural mesh slots on destruction. The loader and serializer use asset references and supported scene fields to rebuild resources rather than restoring GPU handles or an arbitrary component graph. See [Assets](assets.md). |
| [`VirtualFileSystem`](../include/crescendo/VirtualFileSystem.hpp) | Process-wide service that owns the active project root and mounted archive, not the decoded assets or GPU resources. `Input` also uses process-wide state, and Jolt uses a global factory; the per-object Engine lifecycle is not a guarantee of isolated concurrent engine instances. |

Each frame polls SDL events, updates state and input, then renders. DisplayServer owns the window and sends events to the host's optional event callback; Spectra uses it to feed ImGui. Engine applies queued render-side project requests at the next update, rather than tearing down a project while recording a frame. In Play, the project session receives input and update hooks before the default simulation path. A session opting into `ownsSimulation` supplies the simulation and restoration it needs. Engine retires sessions before their borrowed services, and keeps physics and rendering alive until scene components release their resources. Project replacement waits for GPU work before freeing scene and project resources. See [Runtime](runtime.md#project-replacement-and-resource-ownership) for preflight, failure behavior, and resource namespaces.

## Physics and audio

**Physics.** [`PhysicsServer`](../include/crescendo/PhysicsServer.hpp) owns the Jolt world, temporary allocator, worker pool, and body map. It uses Z-up gravity and moving/non-moving collision layers. The default Play path takes one `1/60`-second step per engine update, not an elapsed-time accumulator, and copies active non-static tracked bodies back to entity transforms. The engine supplies box and mesh helpers; static glTF props and landscape terrain can create tracked colliders, while road splines own their own static collider handles. A project that creates an untracked body or constraint must clean it up; the [Vehicle Sandbox session](../templates/vehicle_sandbox/files/src/VehicleSession.cpp) owns its chassis and vehicle constraint rather than relying on entity deletion. `Scene::Clear` destroys entities, but the engine separately clears tracked bodies on project replacement.

**Audio.** [`AudioServer`](../src/servers/audio/AudioServer.cpp) owns the miniaudio engine, ambient loop, positional emitters, and vehicle and tire loops. If the audio device cannot initialize, the engine can still run. Engine-managed Play loads `env_sound` emitters with a file path, positions them when loaded, and uses the main camera as listener; this does not automatically follow later emitter movement. Ambient audio must be loaded by a caller. The current scene writer does not preserve the emitter file path. The one-shot API plays audio but ignores its per-call volume argument. Playback uses physical files, not direct PAK streaming. [Spectra's synth tools](spectra.md#audition-and-export-procedural-audio) audition generated PCM and export WAVs; editable presets are separate files.

## Partial and experimental integrations

| Area | What is wired and what is missing |
| --- | --- |
| Lua / sol2 | Engine initializes the internal [`ScriptSystem`](../src/core/ScriptSystem.hpp), which binds a few entity and vector fields and can load update functions from physical files. No frame loop calls `RunEntityScript`; there is no supported scripted entity lifecycle or sandbox. |
| ENet | The [Spectra inspector](../src/servers/interface/EditorUI.cpp) can start a host or client for a `node_network` entity. During default Play, Engine polls the first active network node and the host sends transforms for entities flagged for sync. The [implementation](../src/servers/networking/NetworkingServer.cpp) only applies position and rotation to matching IDs. The online indicator reports local ENet host allocation, not a completed peer handshake. There is no spawn/despawn replication, persistent scene network configuration, or supported general multiplayer workflow. |
| Skeletal animation | Ozz animation/base are linked, but the internal [animation header](../src/servers/animation/animation.hpp) has incomplete component and server declarations and no runtime implementation. Neither glTF skinning nor clip playback is wired into Engine or the renderer. |
| Voxel planet | Spectra generates a deterministic seeded preview from the public [PlanetDensityField](../src/scene/PlanetDensity.cpp) and [volumetric extractor](../modules/voxel/PlanetMeshExtractor.cpp); the field supports seeded ridged terrain and opt-in 3D cave carving. Phases 12B–12J add `PlanetDefinition`/`PlanetReferenceFrame` persistence and discovery, deterministic cube-sphere [chunk hierarchy/LOD selection](../src/scene/PlanetChunk.cpp), parameter-space chunk extraction/seam skirts, [bounded async streaming/residency](../src/scene/PlanetStreaming.cpp) with revision rejection, teleport/traversal stabilization, renderer/collision handles and revisioned chunk residency notifications, native streamed chunk rendering in `RenderingServer` with chunk-local camera-relative staging, opaque/shadow draws, conservative reversed-Z frustum and planet-horizon culling, deferred GPU mesh retirement and visibility/render stats, a renderer-facing `PlanetSurfaceAppearance` contract driving deterministic procedural regolith/rock/highland shading, micro-relief, local-centered analytic planet shadows and atmosphere rim, [planet surface queries/gravity](../src/scene/PlanetSurface.cpp) integrated with `Scene::SampleSurface`/surface revision, optional [Jolt chunk collision](../src/scene/PlanetCollision.cpp) through the streamer collision-sink lifecycle, a double-precision [surface-to-orbit camera pose/clip/blend contract](../src/scene/PlanetCamera.cpp), and deterministic [normalized biome layer sampling](../src/scene/PlanetBiome.cpp) consumable by the unchanged Grove surface-filter contract. Phase 13A adds planet-local `Grove::Placement` orientation/planet/region identity, arbitrary-up Grove bounds/renderer/collision integration and deterministic planetary scatter cells ([PlanetGrove](../src/scene/PlanetGrove.cpp)) over biome surface layers. Phase 13B adds per-region visible/shadow/GPU-resident capacity budgets, deterministic CPU selection compaction, GPU candidate filtering before output range reservation, and serializer/statistics coverage. Phase 13C adds camera-driven [planet scatter cell streaming](../src/scene/PlanetGrove.cpp) over the cube-sphere/neighbor hierarchy and a Grove provider-placement ingestion contract (`ReplaceProviderPlacements`) that preserves streamed planet vegetation across terrain scatter rebuilds. Phase 13D adds opt-in bounded asynchronous scatter cell generation with synchronous parity, pending-job limits, revision/epoch stale-result rejection, queued-job cancellation, and safe teleport/clear/shutdown lifecycle. Phase 13E adds planet-tangent wind projection and placement-local impostor azimuth/billboard orientation for arbitrary planet surface up axes, with a public CPU wind projection helper. Dynamic shared output compaction, authored biome assets, dedicated chunk GPU batching and full EditorUI streaming remain future work. Evidence: [Phase 12A](planet-phase12a-validation.md), [Phase 12B](planet-phase12b-validation.md), [Phase 12C](planet-phase12c-validation.md), [Phase 12D](planet-phase12d-validation.md), [Phase 12E](planet-phase12e-validation.md), [Phase 12F](planet-phase12f-validation.md), [Phase 12G](planet-phase12g-validation.md), [Phase 12H](planet-phase12h-validation.md), [Phase 12I](planet-phase12i-validation.md), [Phase 12J](planet-phase12j-validation.md), [Phase 13A](planet-phase13a-validation.md), [Phase 13B](planet-phase13b-validation.md), [Phase 13C](planet-phase13c-validation.md), [Phase 13D](planet-phase13d-validation.md), [Phase 13E](planet-phase13e-validation.md). The authored landscape terrain system is separate. |
| Atmospheric clouds | The [cloud field module](../modules/atmosphere/AtmosphericClouds.hpp) is actively used by the native renderer to populate cloud sprites and lighting data. It is part of [native rendering](rendering.md), not a separate simulation service or a WebGPU parity feature. |
| Emscripten / WebGPU | A separate build branch selects a [demo renderer](../src/servers/rendering/Webgpu/WebGPURenderer.cpp) with a card scene and fallback general texture acquisition. It is not a supported equivalent of the native SDK or Spectra/Player workflow. No Metal or Direct3D 12 backend is implemented. |

See the [capability inventory](engineering.md#capability-inventory) for validation status. A linked dependency, a public declaration, or an editor control alone does not establish a supported end-to-end workflow.

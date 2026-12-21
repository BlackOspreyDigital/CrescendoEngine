# Crescendo Engine

**An [MIT-licensed](LICENSE) modular C++ game engine and SDK by Black Osprey Digital.**

The MIT license applies to first-party Crescendo Engine and SDK code. It does not cover private game projects or separately licensed third-party dependencies or assets. Those retain their own licenses, notices, and attribution requirements.

> Build worlds. Experiment with systems. Make every byte count.

Crescendo is an independently developed, data-driven game engine built around the idea that creators should have control over the technology behind their games. Inspired by the modular development and content-authoring philosophies of Blam and Source, Crescendo brings together real-time rendering, physics, gameplay experimentation and an expanding suite of development tools.

The aim is not to build an engine restricted to a single genre. It is to establish a flexible foundation where different gameplay systems can coexist, evolve independently and be assembled into the experience a developer wants to create.

## Public SDK preview

[**Crescendo SDK v0.1.0-alpha.1**](https://github.com/BlackOspreyDigital/CrescendoEngine/releases/tag/v0.1.0-alpha.1) is the first public SDK release. Download the Linux x86-64 archive and its SHA-256 checksum, verify the download, and extract it into a new directory. Run `bin/SpectraLauncher` from the extracted SDK to create or open a project. See [the SDK guide](docs/SDK_DISTRIBUTION.md) for system dependencies and CMake usage.

The preview was validated on Arch Linux x86-64. Windows is not supported, cross-distribution ABI compatibility is not guaranteed, and public APIs and ABI may change during alpha.

## Procedural Voxel Module

Voxels are currently in another test build that is not public. Those features will move into this repository once operational.

Crescendo is currently in active development, with a focus on **architecture stabilization, runtime efficiency and developer accessibility**.

## From modding to engine development

My journey began in 2007 with game environments and modding. Working with games such as Counter-Strike: Source, Half-Life and Halo sparked an interest in the relationship between the art we create, the systems that drive it and the tools that make it possible.

Over time, that interest developed into 3D modelling, animation, procedural art, programming and eventually the desire to build my own engine. Crescendo is the result of bringing those disciplines together: an ongoing exploration of what an independent developer can create with accessible hardware, open technologies and a willingness to experiment.

## Gameplay development

Crescendo is being developed through practical gameplay prototypes rather than isolated technology demonstrations alone. Each prototype helps reveal weaknesses in the engine and provides a real-world workload for improving its architecture.

The SDK runs without project-specific controllers or assets. Projects can supply their own gameplay sessions without making those implementations dependencies of the engine.

## Engine technology

| Area | Technology and direction |
| --- | --- |
| Core | C++17, modular engine subsystems and component-based scenes. |
| Rendering | Native Vulkan deferred rendering; renderer abstraction intended to support additional graphics APIs. |
| Web | Experimental WebGPU/Emscripten backend under development. |
| Physics | Jolt Physics integration for simulation and gameplay prototypes. |
| Audio | miniaudio-based audio system, spatial sound and procedural sound synthesis experiments. |
| Scripting | Lua integration under development. |
| Networking | Early ENet integration and networked entity experiments. |
| Assets | glTF/GLB loading, JSON data definitions, virtual file system and a custom PAK archive format. |
| Build system | CMake-based native development workflow. |

These systems are at different stages of maturity. Experimental integrations should not be interpreted as production-ready or as feature parity across platforms.

## The Crescendo SDK

For native Linux installation, `find_package(Crescendo CONFIG REQUIRED)` consumption, runtime resource staging, dependency requirements, and CPU/compatibility notes, see [docs/SDK_DISTRIBUTION.md](docs/SDK_DISTRIBUTION.md).

Crescendo is growing beyond the runtime into an ecosystem of tools for programmers, artists and game developers.

| Tool | Purpose | Status |
| --- | --- | --- |
| **CrescendoCore** | Shared engine library and subsystem foundation. | Active development |
| **Spectra** | Scene editing, world development and gameplay testing. | Active development |
| **SpectraLauncher** | Browse projects, generate external hosts, and build or launch them in Debug or Release. | Included in the SDK preview |
| **Lemur** | Structured entity and tag data authoring. | Prototype |
| **Crescendo Packer** | Compile project content into runtime archives. | Prototype; overhaul planned |
| **Crescendo Player** | Lightweight standalone game runtime, without editor dependencies. | Planned |
| **Crescendo Engine Lab** | Local-first development dashboard, visual task boards, research journals and project planning. | Working companion tool |

The vision for this toolchain is a project-first workflow: author content, define its behaviour, compile the required assets and launch the game without having to carry the entire editor into a shipping build.

### Imported material textures

Native Spectra generates mip chains for ordinary glTF/GLB material images and loose material overrides. Color maps are filtered in linear light, packed data stays linear, and normal maps are renormalized. Authored KTX2 levels are used as-is; keep custom chains for alpha coverage and padded atlases. The Material Inspector shows the mip count of the currently bound texture. Open a thumbnail to inspect an exact mip level in RGB or an individual channel, without changing scene sampling.

### Packer texture recipes

Run `./build/bin/CrescendoPacker <project_root>` to write `maps/data.pak`. To cook textures, install the Khronos `ktx` CLI (`ktx create`, tested with KTX-Software 4.4) and add `texture-cook.json` at the project root:

```json
{
  "data/textures/terrain.png": { "role": "albedo" },
  "data/textures/terrain_orm.png": { "role": "data" },
  "data/textures/distant.jpg": { "role": "albedo", "codec": "etc1s" }
}
```

- `albedo` writes sRGB mips. `data` writes linear mips and preserves the RGB channel layout for normal maps and packed material maps.
- `uastc` (default) prioritizes detail; `etc1s` trades quality for smaller files and is albedo-only. Use `rgba8` for an uncompressed reference with the same mip filter.
- Each recipe adds a same-directory `.ktx2` entry to the archive and keeps the source as a fallback. Reference the `.ktx2` path from native texture acquisition or an external glTF `KHR_texture_basisu` image. Packer does not rewrite references or recook existing KTX2 files or embedded GLB images.
- Without a recipe file, no `ktx` executable is needed. Cook failures and output collisions leave the previous PAK intact.

### Spectra spot lights

Use **Ctrl+A > Spot Light** to add a local light. It points down its local −Z axis; aim it with the **Rotate** gizmo. In the inspector, set color, intensity, range, and inner and outer cone half-angles. Light fades from full cone strength at the inner angle to zero at the outer angle. Matching angles make a hard edge. Spot lights share the native point-light budget and are saved with the scene.

### Spectra rectangular area lights

Add a **Rectangular Area Light** from **Ctrl+A**. Set width, height, color, and intensity in the inspector. The rectangle emits along local −Z and its shape appears in material reflections; use a large width and small height for a strip.

Enable **Cast Shadows** per rectangle, or use **Enable Shadows on All Rectangles** in the light inspector. The setting saves with the scene. Each enabled light uses its own depth tile (1024×1024 by default) to test visibility from the emitter center for both diffuse light and the reflected strip. This blocks light behind opaque walls but does not model a wide emitter's soft penumbra. Occlusion is limited to the shadow distance and forward projection. Up to 16 rectangles can contribute light and cast shadows; point and spot lights are unchanged.

### Spectra ambient light probes

Use **Ctrl+A > Ambient Light Probe** to add a local lighting volume. Move and rotate it to fit a room, then use the inspector to set its box size, diffuse tint and intensity, sky reflection strength, and inward edge fade. The viewport outlines the box and its full-strength region. Outside the box, materials retain the scene's normal ambient lighting.

Probes save with the scene. The native renderer uses up to eight enabled probes and blends overlapping volumes. A probe adjusts existing sky lighting and reflections; it does not capture or bake the room.

### Spectra fence materials

Use **Depth + Blend** with **Double Sided** for surfaces like chain-link fences backed by solid panels. The panels write depth; the wire keeps the partial opacity from its filtered mip levels. Use **Blend** for glass.

### Spectra material library

Select an imported mesh primitive and open **Material Library** in its material inspector. Name the current material and choose **Save as New** to add a preset under `tags/materials/` in the active project. Browse the studio thumbnails, then select a preset and choose **Apply to Selected** in any scene in that project. Browsing does not change the selected primitive.

Applying copies the material values and texture bindings into the selected primitive. Save the scene to keep the assignment. Edits to that copy do not change the preset or any other scene. Presets reference the original texture assets, including images inside glTF/GLB files; keep those sources in the project. The destination mesh still supplies the UVs, so an atlas needs compatible UV layout.

### Starting Spectra

Run `./build/bin/Spectra` without arguments to open an empty editor with a procedural sky. To open a scene, choose **File → Load Project**, or pass `-project <project-directory>` to open the startup scene configured in `project.crescendo`. On desktop, `./build/bin/Spectra -game <scene.json>` launches a scene in game-only mode. **File → Close Project** returns to the empty editor.

### Spectra road splines

To author a road, mark the ground mesh **Road Terrain**, then choose **Ctrl+A → Road Spline**. Use **Top View** to lay out the route. **Place** appends points; **Insert** adds a point on the centerline. In **Select / Move**, drag a point to move it in plan, or use **Delete** in the viewport to remove it. Shift-click places points and Ctrl-click inserts them without changing tools.

Set width, asphalt texture, and tile size in the Inspector. Select a point to edit its X, Y, Z, and **Bank Angle** (−30° to +30°). Positive raises the right edge looking from the first point toward the last; negative raises the left. The road transitions between points without changing its surface width. **Fit to Terrain** uses only marked static surfaces and allows clearance for banked edges. It changes point heights only when invoked; bank and grade can otherwise be edited independently. Keep bends broad enough for the selected width. Save through **File → Save Project**; Spectra rebuilds the road and its collision on reopen.

Enable **Painted Edge Lines**, **Corner Curbs**, or **Turn Barriers** in the native Inspector. Curbs follow the low side of banked turns. Barriers follow the outside of bends and have collision.

Enable **Closed Circuit** to join the last point to the first. **Start / Finish Line** paints one shared line on a circuit or separate lines on an open course of at least 12 m.

Use **Edit → Undo / Redo**, **Ctrl+Z**, **Ctrl+Y**, or **Ctrl+Shift+Z** to reverse committed road placement and edits.

### Spectra procedural sky
Select the sky entity and open **Atmosphere (Skybox)**. Enable **Scrolling Clouds** to draw world-space cloud layers that shift as you move the camera. **Cloud Type** selects Mixed, Cumulus, Stratus, Cirrus, Overcast, or Storm. **Cloud Speed** controls wind; 0 pauses the clouds in place. Overcast and Storm retain a distant cloud deck and soften sunlight and its shadows. Storm also adds rain and wets exposed roads and terrain. **Rain Intensity** scales the storm from dry at 0 to heavy rain at 1. Spline asphalt can develop puddles, while painted markings, curbs, dirt, and grass darken without the same glossy pooling. On an **Ambient Light Probe**, enable **Shelter from Weather** to keep rain and wetness out of its box. Shelters have a separate eight-volume limit and do not consume ambient lighting slots.

On the native renderer, cloud banks keep their world-space orientation as the camera moves. They cast soft shadows from the sun and appear in environment reflections on glossy materials and water, even when SSR is disabled.

Enable **Time of Day Lighting** and set **Time of Day** near **17.75 h** (17:45) for sunset. This moves the sun and changes outdoor lighting, shadows, and haze. The time stays fixed until you change it. Save the scene to keep its sky settings.

### Spectra landscaping

Use **Landscape Terrain** to add a sculptable patch, or select a marked flat **Road Terrain** mesh and convert it to a landscape. Choose **Extend Terrain**, then hover a **+** for an outline and click to add a tile. New handles appear around the connected landscape as you extend it. Tiles snap to the landscape grid, share border heights, and save with the scene. Each placement is one undo action.

Choose **Raise**, **Lower**, **Smooth**, or **Flatten** and set the brush radius and strength. **Alt-click** samples the surface for Flatten. A single stroke can cross tile seams, with the mesh updating while you drag and collision updating on release. **Edit → Undo / Redo** reverses whole strokes.

With a road selected, **Grade Terrain to Road** uses the saved road surface to shape a landscape and blend it back into the original ground over the shoulder falloff. It does not move the road. Conversely, **Fit to Terrain** moves only the road when you invoke it. Save the scene to keep the landscape heights.

Switch the terrain inspector from **Sculpt** to **Paint** to brush on **Grass**, **Dirt**, or **Base** (remove paint). Adjust the brush radius and strength and the Grass and Dirt texture paths and tile sizes. Paint and material settings save with the scene; use undo/redo for a whole stroke. On a road, **Paint Road Shoulders** uses the falloff to blend dirt at the asphalt edge into grass and then back into the landscape. It does not change elevations or collision.

### Spectra project rendering settings

Use **Edit > Project Settings > Rendering** to change **Texture Filter** (within a mip level) and **Mip Filter** (between levels) for scene materials. Changes apply to the open viewport and are saved in the project's `project.crescendo` manifest. Projects without these settings use Linear for both. The mip filter only affects textures with mip chains.

Under **Shadows**, choose the per-light rectangle and per-cascade sun resolution. Restart Spectra to apply resolution changes. The highest preset uses about 512 MiB for the shared depth atlas; the default uses about 128 MiB. **Rectangle Distance** and **Rectangle Edge Blend** apply immediately and save with the project. Edge blend smooths the outside of the shadow while retaining conservative wall contacts.

Use **Retro Rendering** to set the internal 3D resolution, enable nearest-neighbor upscaling, and independently toggle ordered dithering and RGB555-style quantization. The editor interface stays at native resolution. **File → Load Project** reads the manifest beside the selected scene, and **Close Project** clears overrides.

Material edits apply to the selected draw primitive. Use **Child Materials** to switch draws inside an imported group. Surfaces baked into the same primitive share its controls. Drag the studio sphere to orbit without moving the scene camera. Click a texture thumbnail to inspect RGB or a single channel of the bound image, including scene overrides. The sphere and image previews are independent of the scene’s retro resolution.

Enable **Fast Glass** on a draw for alpha-blended albedo tint and environment reflection without a refraction snapshot. Use **Transmission** to adjust clarity and **Index of Refraction** to adjust reflections. Fast Glass does not bend or blur the backdrop or model thickness. Leave it off for layered BSDF transmission; imports default to that path.

Spectra uses a graphite-and-cyan editor theme independently of viewport rendering.

```mermaid
flowchart TD
    Project["Game project"] --> Spectra["Spectra — world authoring"]
    Project --> Lemur["Lemur — data authoring"]
    Spectra --> Content["Source assets and tags"]
    Lemur --> Content
    Content --> Packer["Packer — asset pipeline"]
    Packer --> Archive["Cooked runtime content"]
    Archive --> Player["Crescendo Player — planned"]
```

*Target SDK workflow; standalone Player and the full asset cooking pipeline are roadmap objectives.*

## Architecture status

The [pre-SDK architecture audit](docs/ARCHITECTURE_AUDIT.md) describes the starting point, not the current architecture. The [SDK release acceptance report](docs/SDK_RELEASE_ACCEPTANCE.md) records the findings addressed before publication, the validation results, and the remaining limits. The public preview completes several of the audit's migration goals:

- **Public SDK boundary:** Canonical headers live in `include/crescendo/`. External projects use exported CMake targets, configuration-specific static libraries, and staged runtime resources without needing the engine checkout.
- **Scene and gameplay ownership:** `Engine` owns the active scene and project lifecycle. Game projects supply their own statically linked gameplay hosts; the old in-tree gameplay bridge and SymbolServer are retired. A standalone editor-free Player is still planned.
- **Explicit resource roots:** The VFS separates engine resources, project content, user state, and cache data. Engine and project resources do not silently fall back to the working directory.
- **Independent launcher:** SpectraLauncher does not link CrescendoCore, Vulkan, or Jolt. Its wizard ships Blank, First Person, Third Person, Top Down, RTS, and Vehicle Sandbox templates. Launcher-managed builds use separate Debug and Release directories, support cancellation, and prevent another build from overlapping surviving workers after a launcher crash.
- **Release validation:** The preview passed 434 regression assertions per configuration and 24 template builds across the original and relocated SDKs. No Vulkan validation errors were logged in the 13 validated engine runs. See the [release notes](https://github.com/BlackOspreyDigital/CrescendoEngine/releases/tag/v0.1.0-alpha.1) for scope and limitations.

## Development philosophy

- **Modular by design:** Gameplay, rendering, physics, audio and tooling should have clearly defined responsibilities.
- **Data-driven:** Asset definitions and project data should determine how resources are used, rather than requiring constant changes to engine code.
- **Artist-friendly:** Tools should make the transition from creative software to a playable experience as straightforward as possible.
- **Hardware-conscious:** Performance improvements should be measured on accessible consumer hardware, not assumed from flagship GPU specifications.
- **Cross-platform:** Renderer-independent and platform-independent contracts should allow the engine to grow without tying every subsystem to one graphics API.
- **Local-first:** Development tools should remain useful without requiring proprietary cloud services or recurring subscriptions.

## Graphics roadmap

| Backend | Status |
| --- | --- |
| Vulkan | Current native rendering backend |
| WebGPU / WebAssembly | Experimental web development path |
| Direct3D 12 | Planned |
| Metal | Planned |

Additional rendering backends will follow the stabilization of existing renderer contracts. The goal is to preserve the same engine-facing interfaces while allowing each backend to manage its own graphics resources, synchronization and execution model.

## Research and experimentation

Crescendo is also a research environment for exploring more efficient ways to represent, store and render game content.

Areas of interest include:

- **Asset compression and runtime packaging:** content-aware codecs, compact asset representations and independently streamable archive data.
- **Spatial asset loading:** partitioning worlds into regions and maintaining only the resources required for the current view and simulation.
- **GPU-driven rendering:** instancing, visibility culling, level-of-detail selection and reduced CPU submission overhead.
- **Computational art:** procedural geometry, materials and sound generated from mathematical descriptions rather than relying exclusively on baked assets.
- **Neural asset representations:** experimental learned compression and reconstruction techniques, measured against conventional approaches.
- **Hybrid rendering:** research into Gaussian splatting, adaptive spatial detail and temporal or neural reconstruction alongside traditional geometry.

These are research directions, not claims of completed features. Experiments should earn their place through measurable improvements in quality, loading time, memory footprint or rendering performance, with conventional alternatives preserved where appropriate.

> Store the recipe, not necessarily the result.

## Current development priorities

The SDK preview establishes the first public baseline. Remaining priorities are:

1. Extend regression coverage for subsystem contracts, entity lifetimes, and resource teardown.
2. Formalize asset definitions, dependency tracking, and the Packer/VFS contract.
3. Separate editor functionality from the shipping runtime and validate the standalone Crescendo Player workflow.
4. Establish repeatable benchmarks for rendering, loading, and memory usage.

Development is organized around a stable `main` branch and a separate experimental workflow, with research and major changes validated before integration.

## Building and documentation

Initialize dependencies with `git submodule update --init --recursive`. For a native build, install a C++17 toolchain, CMake, SDL2 and SDL2_image, Vulkan development files and `glslc`, GLM, Lua 5.4, KTX-Software, and pkg-config. Run `./dev.sh` to build and start Spectra.

Native executables go in the build directory's `bin/`. `SpectraLauncher` is the lightweight SDL2/ImGui project browser with the New Project wizard, assembled-SDK discovery, asynchronous CMake project build orchestration, and generic/host project launch actions; `Spectra` is the neutral editor executable. To run Spectra elsewhere, keep `shaders/` and `conf/` beside the executable, or set `CRESCENDO_ENGINE_ROOT` to the absolute directory that contains them. Engine resources never fall back to the working directory. On Linux, editor layouts and audio previews use `$XDG_CONFIG_HOME/crescendo` and `$XDG_CACHE_HOME/crescendo`, defaulting to `~/.config/crescendo` and `~/.cache/crescendo`.

For the historical pre-SDK architecture audit and migration analysis, see [the architecture audit](docs/ARCHITECTURE_AUDIT.md). Current installation and consumption guidance is in [docs/SDK_DISTRIBUTION.md](docs/SDK_DISTRIBUTION.md). Contributor and coding-agent guidance is maintained in [AGENTS.md](AGENTS.md).

## Why Crescendo?

Game development is more than drawing triangles or writing gameplay code. It is the intersection of art, mathematics, engineering and imagination. Crescendo exists to explore those relationships and to make the resulting technology approachable for people who want to build something of their own.

This is an evolving project, not a finished commercial engine. The intention is to build a foundation that grows through experimentation, practical games, transparent development and feedback from other creators.

**Less friction. Less bloat. More creative freedom.**

---

Developed by **Bryan Burnett / [Black Osprey Digital](https://github.com/BlackOspreyDigital)**.

## Community

Future updates are available in the [Black Osprey Digital Discord](https://discord.gg/Qad36zEp4K). Developers interested in the project can also get in touch there. We are not actively recruiting, but collaboration enquiries are welcome.

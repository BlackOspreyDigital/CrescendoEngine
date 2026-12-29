# Spectra editor

Spectra is Crescendo’s native scene editor. This guide describes the current source tree, not a promise about what shipped in the first SDK preview. See [Getting started](getting-started.md) for setup and opening a project, and [Engineering and validation](engineering.md) for coverage and release scope.

## Navigate and build a scene

- **Viewport:** Hold the right mouse button to look around. While holding it, use **W/A/S/D** to move, **Q/E** to rise or descend, the wheel to adjust movement speed, and **Left Shift** to move faster.
- **Scene Hierarchy:** Search for and select entities here. Expand an imported model to reach its child nodes and primitives. Use the row’s context menu to duplicate eligible entities or delete them. **Edit → Deselect All** clears selection.
- **Inspector:** Edit properties for the selected entity. Under **Editor Tools**, choose **Translate**, **Rotate**, or **Scale** for the viewport gizmo, or toggle the selection outline. Some entities have dedicated controls instead: a spotlight uses cone angles rather than scale, and roads and landscapes use their own viewport tools.
- **Add Entity:** Press **Left Ctrl+A** outside text fields. Add an **Empty Prop**, a light, an **Atmosphere (Skybox)**, a **Player Spawn Point**, a **Road Spline**, or a **Landscape Terrain** as needed. The grave/backtick key toggles the developer console.
- **Project:** Browse project assets. Use **File → Import Model** for glTF/GLB, or drag a model from **Project** into the viewport. A viewport drop offsets the imported group to a point in front of the camera; menu import does not perform that placement step. For portable scenes, put source assets and their dependencies inside the project before importing. See [Assets](assets.md) for formats, resource references, and packaging contracts.

## Light the scene and set the sky

Add a **Directional Light (Sun)** for scene-wide direct light, or use point, spot, and rectangular lights for local lighting. Rotate a spot to aim it, then set its range and inner and outer cone angles. A rectangular light has width and height and its own **Cast Shadows** toggle. Set **Influence Range** for interior fixtures: light fades over the last fifth of that distance from the emitter center, and shadowed fixtures give no light outside their shadow projection. Zero keeps the legacy unbounded behavior. **Enable Shadows on All Rectangles** changes every rectangular light in the scene; it does not remove the renderer’s shadow budget.

An **Ambient Light Probe** is a box that modifies the current sky contribution; it does not bake a cubemap or replace direct lighting. Set its diffuse tint and intensity, sky reflection multiplier, box size, and inward edge fade. Select the probe in the editor to see its influence box, fade inset (when it forms a box), and center marker. The center is not a capture position; this probe type does not capture the scene. **Shelter from Weather** is independent of the probe’s lighting checkbox. Watch for Inspector warnings when the lighting or shelter limit is exceeded.

Select **Atmosphere (Skybox)** to choose **Solid Color**, **Procedural**, or **HDR Map**. Use **Load Sky…** in the Inspector or **File** menu to select a `.hdr` file. In the procedural sky, enable **Time of Day Lighting** and set the time near 18 h for sunset. In **Scrolling Clouds**, choose Mixed, Cumulus, Stratus, Cirrus, Overcast, or Storm before tuning coverage, opacity, size, height, speed, and wind direction. **Cloud Speed** at 0 stops the wind. **Storm** exposes rain intensity from 0 (dry) to 1; reducing cloud opacity does not reduce rain. The atmosphere also exposes **Ambient HDR Bounce** and fog controls. See [Rendering](rendering.md) for what these settings affect, including shadow limits and weather eligibility.

## Lay out roads

1. Add a **Road Spline** and select it in the hierarchy. Use **Top View** to frame the layout. In **Place** mode, click to append points. Placement samples landscape or eligible static meshes marked **Road Terrain**; if there is no terrain hit it tries the plane at the last point’s height (world Z = 0 for the first point).
2. Use **Select / Move** to select a point and drag it at its current height. **Shift-click** appends and **Ctrl-click** inserts in this mode; **Insert** mode lets you click a segment directly. **Esc** or right mouse cancels a drag. With the viewport hovered, **Delete** removes the selected point; **Delete Point** does the same from the Inspector.
3. Set width, point coordinates, and bank in **Spline Geometry**. Bank ranges from −30° to +30°; positive bank raises the right edge in spline order. Keep bends broad enough for the chosen width. Press **Enter** to commit typed values, including the road name and asphalt texture reference, and set the asphalt repeat distance in meters.
4. Use **Fit to Terrain** to change road point heights using the terrain and banked edge clearance. The inverse operation is **Terrain & Shoulders → Grade Terrain to Road**, which alters the chosen landscape and blends into its shoulders without refitting the road. **Paint Road Shoulders** blends Dirt into Grass without reshaping the terrain. The grading and shoulder tools require a landscape; marking a static mesh **Road Terrain** only makes it eligible for road sampling.

**Closed Circuit** joins the last point to the first and needs at least three points. **Start / Finish Line** needs at least 12 m of road: it paints one shared line on a circuit or separate lines on an open route. Enable **Painted Edge Lines**, **Corner Curbs**, or **Turn Barriers** as needed. Curbs follow the low side of banked turns; barriers follow the outside and are included in the road collider. Saving the scene preserves spline settings, and reopening it rebuilds the road and its collision.

## Sculpt and paint landscapes

**Landscape Terrain** starts as a flat 64 × 64 m tile. Select it and use **Top View** to frame it. To expand the landscape, choose **Extend Terrain**, hover a **+** handle to preview, then click a free edge. Choose **Finish Extending** or press **Esc** to leave extension mode.

- **Sculpt:** Choose **Raise**, **Lower**, **Smooth**, or **Flatten**, then set **Radius (m)** and **Strength**. **Sample Height** or an **Alt-click** on the surface picks a world-Z target for Flatten.
- **Paint:** Drag with **Grass** or **Dirt**, or paint **Base** to remove those layers. Under **Paint Layer Materials**, enter project-relative texture paths and tile sizes in meters, pressing **Enter** for each field. Empty or unavailable textures fall back to layer tint.
- **Tree Paint:** Enter a project asset path for a glTF/GLB model and click the terrain. Each click imports and places a model; this is placement, not a density brush or an instancing workflow.

Sculpt and paint strokes can cross joined tiles. The surface previews while dragging; release to commit and update collision. **Esc** cancels the active stroke. A qualifying static glTF ground primitive can also be marked **Road Terrain** and changed with **Convert Flat Ground to Landscape**. This replaces the mesh and collider with a landscape over its world XY bounds. The source must be horizontal, flat, and untextured; save a separate scene before converting.

## Edit and reuse materials

Select a mesh primitive and open **Material (BSDF & PBR)**. Use **Child Materials** to switch draws within an imported group; surfaces in the same primitive share its controls. Drag the studio sphere to orbit without moving the scene camera. Under **Textures**, click a thumbnail or **Assign texture**. Enter a project-relative path or `project://` reference and choose **Assign** or **Replace**. You can inspect the bound image’s mip count, exact levels, and channels without changing the material sampler. See [Assets](assets.md) for slot and texture contracts and [Rendering](rendering.md) for material behavior.

For a fence with both opaque panels and partially covered wire in the same draw, try **Depth + Blend** with **Double Sided**. The panels write depth while the wire retains filtered partial coverage. Use **Blend** for ordinary alpha-blended glass. On a glass draw, enable **Fast Glass** for tinted blending and environment reflection, then adjust **Transmission** for clarity and **Index of Refraction** for reflection strength. Leave Fast Glass off for layered refraction; imported materials do not opt into the fast path.

Use **Material Library… → Save as New** to write a named project preset. **Apply to Selected** copies the preset into the primitive, not a live link to the library entry. Save the scene to keep the applied values and texture overrides. Saving a preset does not save the scene.

## Author procedural Grove trees

Open **Window → Grove Studio** with a project open. The workspace contains the species/preset
browser, dynamic 3D preview, visual node graph (with synchronized Hierarchy tab), property
inspector, material controls and live statistics/diagnostics. The editor keeps an editable
`.gtree` definition separate from the compiled runtime `.tree` and GLB files; see
[Grove Phase 11 validation](grove-phase11-validation.md) for controls and screenshots.

1. Choose **New Tree** or select a preset in the species browser/toolbar and press **Load Preset**. Add groups with the node/empty-canvas context menus, graph **Add Child**, or the species browser **Add Child** buttons. Drag nodes, pan/zoom the graph, drag input/output ports to reparent, and use the synchronized **Hierarchy** tab for tree operations.
2. Select a node to edit grouped collapsible properties (General, Distribution, Geometry, Growth, Variation, Materials, Wind, LOD, Optimization). The tree root controls variant count, wind stiffness, shadow casting, collision capsule, LOD policy and geometry/instance/depth budgets.
3. Use the preview strip to switch Shading (Shaded, Wireframe, Shaded + Wire), Grid, Wind, Highlight, frame Tree/Sel, open **Settings** (background/light/camera reset), and select Variant/LOD. Left-drag orbits; Shift/right/middle-drag pans; wheel zooms; double-click or `F` frames the selected group. Live statistics below report triangles/budget, vertices, branch/foliage counts, materials, dimensions, generation time, validation warnings and per-group contribution.
4. Press **Randomize Seed** or edit Seed to vary generation. Use **Undo/Redo** (**Ctrl+Z** / **Ctrl+Y**) for definition and node-layout edits. Save/Load `.gtree` files from the species browser Definition section; graph positions/display names persist in the `.gtree.editor.json` sidecar and workspace layout in `grove-studio.json`. Editing does not update compiled runtime assets until you compile.
5. In **Compile Runtime...**, set the runtime `.tree` path and baked GLB directory, optionally enable **Bake Impostor Atlas**, then press **Compile Runtime**. **Panels**, **Maximize Preview / Restore Layout**, resizable splitters and **Reset Layout** manage the workspace.

The `.gtree` format, presets, deterministic generation, imported-mesh attachments, and CLI workflows are documented in [Grove procedural tree authoring](grove-procedural-authoring.md). See [Grove Phase 11 validation](grove-phase11-validation.md) for the current workspace, controls, workflow screenshots and validation record; [Phase 10 validation](grove-phase10-validation.md) documents the original baseline.

## Audition and export procedural audio

Open **Window → Audio Synthesizer** to choose a sound preset, edit oscillator, envelope, and effects controls, and use **Play / Audition** to hear the result. The waveform display and 16-step note sequencer are preview tools. With a project open, set **Export Filepath** and choose **Save to File** to write a WAV. **Preset File Manager** saves and loads the editable JSON parameters separately; the WAV does not store those parameters. See [Tags and Lemur](assets.md#tags-and-lemur) for where preset files belong.

The inspector can configure an **Audio Source** with a file path and volume for engine-managed Play. The current scene serializer does not round-trip the emitter’s audio file path, so do not rely on saving a scene to preserve that assignment.

## Project and engine settings

Open **Edit → Project Settings → Rendering** with a project open. Set texture and mip filtering independently to **Linear** or **Nearest**. Shadow resolution is shown as rectangular-light resolution / sun-cascade resolution and requires a Spectra restart; rectangle distance and edge blend can be adjusted live. **Enable PSX Profile** exposes internal height, nearest upscaling, ordered dithering, and 5-bit color. These controls write their settings to `project.crescendo` independently of scene save; watch for messages that a change applied but could not be saved. See [Runtime](runtime.md) for the manifest contract.

**Window → Engine Settings** is separate: it exposes SSR, its half-resolution mode, and MSAA. Changing MSAA rebuilds pipelines. SSAO controls are visible but do not drive an active render pass. Do not use this window as a substitute for project settings.

**Lighting Debug View** isolates opaque material terms on a black background before fog, SSR, bloom, and PSX color effects. **Probe Weight** shows combined influence (black outside all probes, white at full influence). **Probe Diffuse** shows the local irradiance after the material response; **Probe Specular Added** and **Probe Specular Suppressed** show changes relative to the unmodified sky. **Global Diffuse** shows the remaining sky contribution and **Global Specular** shows the unmodified sky reflection. **Local Direct** excludes the sun and includes shadowing. The rectangle views distinguish light removed by shadows from light that receives full visibility because the receiver is outside the shadow projection. Return to **Off** to compare SSR on and off in the normal view. Debug views are not saved to the project.

## Save, undo, and play-test

- **Save:** Use **File → Save Project** to choose a JSON destination for the active scene. To update a startup scene, explicitly save to the scene path already set in the manifest; choosing a new file does not change startup configuration. **File → Load Project** selects a JSON scene, and **File → Close Project** returns to the neutral editor. Save before clearing, switching, or closing. Use the menu for save/load and the hierarchy context menu for duplication: the current UI displays **Ctrl+S**, **Ctrl+O**, and **Ctrl+D** hints without binding those shortcuts.
- **Undo:** Use **Edit → Undo/Redo**, **Ctrl+Z**, **Ctrl+Y**, or **Ctrl+Shift+Z** in editor mode outside text entry. History records road edits and supported terrain edits such as committed strokes, tile extensions, and road grading and shoulder painting. It is not a general scene history: do not rely on it for transforms, model imports, tree placement, material edits, or entity deletion. Clearing the scene, changing projects, or switching the active scene resets history.
- **Play:** Save first, then use the toolbar’s **Play**, **Pause/Resume**, and **Stop** controls. In the normal docked view, **Esc** toggles pause and resume; a session can present a different interface. Generic Spectra can preview the scene without a project C++ session, but testing project gameplay requires its built host. With engine-managed simulation, Stop restores saved transforms and removes trailing entities created during Play; it does not reload the scene or roll back arbitrary edits or project state. A session that owns simulation is responsible for its own cleanup. See [Runtime](runtime.md) for host and session lifecycle.

Source references: [Editor UI](../src/servers/interface/EditorUI.cpp), [Grove tree editor](../src/servers/interface/GroveTreeEditor.cpp), [road tools](../src/servers/interface/RoadEditor.cpp), [terrain tools](../src/servers/interface/TerrainEditor.cpp), [texture inspector](../src/servers/interface/MaterialTextureEditor.cpp), [material library UI](../src/servers/interface/MaterialLibraryEditor.cpp), [scene writer](../src/servers/interface/SceneSerializerAuthoring.cpp), and [engine lifecycle](../src/core/Engine.cpp).

# Grove vegetation rendering (Phase 2)

Phase 2 turns prepared [`Grove .tree`](grove-tree-assets.md) species into scene-level static vegetation. It adds CPU spatial cells, separate shadow-candidate culling, distance LODs with hysteresis, bounded nearest-first instance budgets, and a native instanced renderer. [Phase 3](grove-scatter.md) adds deterministic terrain/road-aware scatter, exclusion shapes, static trunk collision and Spectra placement authoring. [Phase 4](grove-wind-lod.md) adds authored wind weights, shared wind deformation and LOD dither crossfades. [Phase 5](grove-impostors-streaming.md) adds offline azimuth impostor atlases and deterministic streamed scatter cells. [Phase 6](grove-forest-editor.md) adds GPU-driven Grove instance culling, async scatter workers and expanded forest authoring.

## Scene layer

A scene may contain one optional `Vegetation` object alongside `Entities`. The schema is versioned independently of `.tree` and is validated during project preflight, then loaded and prepared through the active project VFS.

```json
{
  "SceneName": "North verge",
  "Entities": [],
  "Vegetation": {
    "SchemaVersion": 1,
    "CellSize": 64.0,
    "LodDistances": [35.0, 90.0],
    "MaxDistance": 500.0,
    "ShadowDistance": 120.0,
    "HysteresisMeters": 1.5,
    "MaxVisibleInstances": 8192,
    "MaxShadowInstances": 8192,
    "CastShadows": true,
    "Species": ["assets/oak.tree"],
    "Placements": [
      {
        "Id": "approach_oak_01",
        "Species": "assets/oak.tree",
        "Variant": 0,
        "Position": [12.0, -3.5, 0.0],
        "YawDegrees": 35.0,
        "Scale": 1.0,
        "Tint": [1.0, 1.0, 1.0, 1.0]
      }
    ]
  }
}
```

`Species` lists canonical project `.tree` paths. A placement's `Id` is stable, unique, at most 128 characters using ASCII letters, digits, `_` or `-`; `Species` must resolve to a listed species, `Variant` is a zero-based prepared variant index, and `Position` is world-space meters in Crescendo's Z-up frame. `YawDegrees` rotates around +Z and `Scale` is a positive uniform scale. `Tint` is an RGB multiplier on stock vertex/material color; alpha is currently reserved. The optional `collision` recipe in the `.tree` file is not turned into a physics body by this layer.

All `LodDistances` are ascending positive meters; at most two boundaries are accepted because `.tree` supports three tiers. The renderer selects tier 0 below the first boundary, tier 1 below the second, and the last available tier thereafter. If a variant has fewer tiers than the configured boundaries, extra boundaries are ignored; if it has more tiers than supplied boundaries, the last boundary is reused. `HysteresisMeters` prevents tier flapping: moving farther requires crossing the next boundary plus the hysteresis margin, and moving closer requires crossing the previous boundary minus the margin. `MaxVisibleInstances` and `MaxShadowInstances` are capped at the native renderer's 131,072-reference per-view selection capacity. Shadow distance is also capped by the engine's cascade shadow distance. `CastShadows: false` skips the shadow pass.

Use `CrescendoGrove` to write a ready-to-open 3×3 instanced scene from a species:

```sh
CrescendoGrove -project /path/to/project assets/oak.tree --instanced-preview scenes/oak-instanced.json
```

This command refuses to overwrite an existing scene and uses the species' finite variants, deterministic yaw/scale variation, generated sky/sun/spawn entities, and the default `Vegetation` settings. The existing `--preview` command remains a one-tree, per-draw scene for isolating authored geometry, sockets and LODs; it is not an instanced scene.

## CPU selection boundary

`<crescendo/GroveVegetation.hpp>` exposes the renderer-neutral data path:

- `Vegetation::LoadSpecies` reads/prepares a `.tree`; `AddSpecies` accepts an already prepared species. `AddPlacement` validates IDs, species, variants, transform and tint. `RebuildCells` bins placements by `floor(XY / CellSize)` into stable sorted `(x, y)` cells. Cell bounds are the union of placement world AABBs; placement bounds are conservative unions of all LOD bounds transformed by yaw, scale and position. Any edit invalidates cells and increments the revision.
- `SelectionView` carries a world-space `Frustum` (extracted from a reversed-Z native view-projection) and up to four separate shadow frusta. `Select` tests cells first, keeps offscreen shadow cells that can reach a cascade shadow map, then tests placement AABBs. The returned `visible` and `shadow` arrays are independent; each is sorted nearest-first with placement index as the tie-breaker. Budget overflow drops the farthest candidates and records counts in `CullStats`.
- `CullState` stores one previous tier per placement. `Select` resets it when the vegetation revision or placement count changes. Passing no state gives a pure distance choice without hysteresis.
- `Selection.visible` and `Selection.shadow` contain `InstanceRef { placement, species, variant, lod }`. `RenderStats` and `CullStats` expose cell/placement rejection counts, per-tier visible/shadow counts and dropped-budget counts. `HashPreparedSpecies` gives a deterministic content identity over prepared geometry, bounds, references and sockets. When `VegetationSettings::enabled` is false, `Select` returns empty visible/shadow lists, streaming updates stop, scatter rebuild removes generated placements while preserving manual data, and `Scene::SyncGroveCollision` removes Grove bodies.

The CPU cell loop conservatively processes a cell if *either* the color frustum/distance or a shadow frustum/distance can see it. This is why offscreen trees can appear in `Selection.shadow` while absent from `Selection.visible`. The implementation is bounded by `MaxGrovePlacements`, `MaxGroveCells`, `MaxTreeLods` and `MaxGroveInstances`; it does not use a per-frame dynamic allocation for persistent world state. `Select` may lazily rebuild invalid cells, so renderers should normally call `RebuildCells` after batched edits.

## Native instancing

The renderer's `ensureGroveResources` uploads each prepared species once per active project and content hash. Prepared vertices become ordinary `Vertex` buffers; each source primitive resolves its material through the stock glTF material path, preserving alpha cutoff, mask mip variants, double-sided flags, PBR/normal/ORM data and HDR lighting. Original project references and material bindings are retained for diagnostics; no per-tree scene entity is created.

Per frame the renderer:

1. Runs `Vegetation::Select` against the camera frustum, distances and the four cascade shadow frusta.
2. Appends per-material `EntityData` records to the existing scene entity SSBO and groups selected placements by `(species, variant, LOD)`.
3. Writes camera-relative instance model matrices and tints into two frame-owned, mapped vertex buffers (one color list, one shadow list), each bounded to 131,072 instances and flushed after the current frame fence.
4. Draws opaque/masked vegetation with an instanced vertex stage feeding the stock `material.frag`/`material_surface.glsl` fragment path. Dynamic back-face culling follows each source material's `doubleSided` flag; back-facing normals are handled by the stock `gl_FrontFacing` path.
5. Repeats the same instance streams in each cascade/area shadow pass through the stock `shadow_mask.frag` cutout path for `MASK` materials and the solid depth-only path for opaque materials. The separate shadow list is not restricted to the color frustum.

CPU `Select` remains the authoritative visible/shadow reference list and LOD/impostor chooser. The native renderer uploads selected references into per-batch GPU input lists, runs `grove_cull.comp` to compact frustum-visible entries and write indirect draw counts, and then draws instanced color/shadow batches. Only `Opaque` and `MASK` source materials are rendered by the instanced path; `BLEND` or unsupported materials are skipped with a diagnostic so they cannot silently inherit cutout semantics. Wind deformation, LOD dither crossfade, impostors, GPU culling and indirect draws are implemented in later phases; see [Phase 6](grove-forest-editor.md), [Phase 4](grove-wind-lod.md) and [Phase 5](grove-impostors-streaming.md). `GetGroveStats()` reports the selected/uploaded counts, draw counts, culled cells/placements, per-tier counts, bytes uploaded, resident/overflow/retirement state and GPU phase timing.

Prepared meshes, material records and the species cache are project-scoped. `ReleaseProjectResources` and `shutdown` wait for idle, clear the Grove cache and normal mesh resources, and destroy the color/shadow pipelines; frame-owned instance buffers are destroyed with view frame resources. `SetMSAASamples` rebuilds the color pipeline alongside the other MSAA-dependent scene pipelines; shadow pipelines stay 1×.

## GPU-resident instance storage and timing (Phase 11E)

Phase 11E adds an opt-in native renderer path for persistent GPU instance storage. `Grove::GpuResidentSettings` lives in `Grove::VegetationSettings::gpuResident` and defaults to disabled:

- `enabled` — use persistent device-local records; requires GPU culling.
- `maxResidentInstances` — logical active-slot budget (default 65,536, maximum 131,072).
- `maxResidentBytes` — logical record budget (default 8 MiB; validated above 0 and at most 1 GiB).

The scene layer accepts an optional `Vegetation.GPUResident` object (`Enabled`, `MaxResidentInstances`, `MaxResidentBytes`) while preserving scenes without it. The renderer owns a 112 B persistent record per placement (model, tint, wind, 256 m-aligned world anchor), a per-frame 8 B `slot/fade` selection list, dirty-range staging buffers and a device-local resident buffer. Camera-relative matrices are reconstructed from split camera/anchor origins, so large-world precision does not require re-uploading records when only the camera moves. Retired slots wait for the completed submit serial before reuse; capacity exhaustion falls back to the legacy per-frame upload path rather than dropping geometry.

`RenderStats` reports resident allocation/upload/overflow/retirement fields, CPU selection/preparation/render-call timings, and GPU timestamp phase fields (`gpuUploadMs`, `gpuShadowCullMs`, `gpuShadowFinalizeMs`, `gpuShadowRenderMs`, `gpuColorCullMs`, `gpuColorFinalizeMs`, `gpuColorRenderMs`, `gpuImpostorMs`, `gpuTotalMs`, `gpuTimingAvailable`). Timestamps are collected after the existing frame fence at slot reuse without a synchronous readback or device wait. Procedural `foliageOverdraw` remains an area-ratio estimate, distinct from GPU timing and wall frame time.

See [Grove Phase 11E validation](grove-phase11e-validation.md) for the CPU/GPU audit, schema, compute integration, Release benchmark matrix, Turismo validation and remaining limits.

Phase 11E.1 adds landscape material-aware scatter through the renderer-neutral [`Surface.hpp`](../include/crescendo/Surface.hpp) sampler and optional `ScatterRecipe::surface` filters. Heightfield samples expose position, normal, local up, revision and normalized `base`/`grass`/`dirt` weights matching the terrain shader; filtered recipes reject unpainted/asphalt material and missing layer data, support layer-weight density modulation and edge clearance, and regenerate only affected scatter cells after paint/undo/redo or mesh edits. See [Phase 11E.1 validation](grove-phase11e1-validation.md).

Phase 11F adds opt-in **GPU-driven selection** (`GPUResident.GPUDrivenSelection`). Resident slots carry per-slot species/variant/LOD/bounds metadata, a per-frame active-slot list and per-batch selection parameters; `grove_cull.comp` classifies active resident placements, applies distance/frustum tests, LOD tiers, screen-space scaling and dither crossfade, and compacts them directly into per-batch indirect draw ranges. The CPU selection path remains the default and the fallback for budget overflow, resident capacity, impostors and scenes outside the GPU-driven limits; collision data stays CPU-owned. See [Phase 11F validation](grove-phase11f-validation.md).

Phase 11G adds opt-in **Hi-Z occlusion culling** (`CullSettings::hiZOcclusion`). After opaque geometry, the renderer resolves and splits the scene pass, builds a reversed-Z minimum-depth pyramid (`grove_hiz.comp`) from scene depth, and `grove_cull.comp` conservatively rejects GPU-driven resident color candidate-batch entries whose projected AABB is behind every covered Hi-Z tile. A host-visible per-frame counter reports previous-frame rejected candidate-batch entries without synchronous readback. Hi-Z applies to GPU-driven color selection only and falls back to the existing path when unavailable. [Phase 11G.1 validation](grove-phase11g1-validation.md) fixes MSAA depth-resolve conservatism (MIN resolve or fallback), Vulkan floor-mip odd-dimension reduction, the depth compute barrier and pre-LOD redundant evaluations; `include/crescendo/GroveHiZ.hpp` exposes CPU reference math and tests. See [Phase 11G validation](grove-phase11g-validation.md).

## SDK example

```cpp
#include <crescendo/GroveVegetation.hpp>
#include <crescendo/Scene.hpp>

Crescendo::Scene scene;
std::string error;
scene.vegetation.settings.cellSize = 64.0;
scene.vegetation.settings.cull.lodDistances = {35.0, 90.0};
scene.vegetation.LoadSpecies("assets/oak.tree", &error);
scene.vegetation.AddPlacement({
    "oak_01", "project://assets/oak.tree", 0, {12.0, -3.5, 0.0}, 35.0f, 1.0f, {1, 1, 1, 1}}, &error);
scene.vegetation.RebuildCells(&error);
```

The native renderer is selected through Vulkan; other renderer implementations return default `Grove::RenderStats` unless they add an instanced backend. The CPU selection/reference path remains available for compatibility and fallback; the opt-in Phase 11E resident path keeps instance records device-local and only uploads dirty records plus small selection entries.

## Validation and next phases

`crescendo_grove_vegetation_test` covers cell binning, world AABB expansion, frustum/shadow separation, LOD hysteresis, budgets and content hashing. `crescendo_grove_render_test` loads an installed-runtime fixture project with nine instances, verifies material grouping, culling, LOD changes, MSAA rebuild and project resource cleanup, and exercises scene serialization. `crescendo_grove_preview_test` verifies instanced preview export and no-overwrite behavior.

Native validation in the isolated GCC build ran the full suite in both configurations: **21/21 Debug tests** and **21/21 Release tests** passed, including the installed SDK regression, lifecycle/resize/MSAA tests, and the three Grove suites. The Grove render regression observed nine selected visible instances and nine separate shadow candidates, two resolved material batches, six color draws and 24 shadow-pass draws across the four cascades for the three variant groups. The off-frustum render pass produced zero visible instances and nine color-frustum rejections; a distance change advanced all instances to LOD2; 1× and 4× MSAA rebuilds preserved the render; project close released the Grove species/mesh cache. Debug Vulkan validation (including synchronization validation) reported no errors or hazards. A visual smoke capture showed the nine instanced trees on the lit ground with cutout leaf silhouettes and shadow shapes.

The CPU unit test covers cell binning, world bounds expansion, separate shadow-cell retention, LOD hysteresis, nearest-first budget overflow and content hashing. The fixture keeps the production Turismo and Arcanum projects untouched.

Phase 3 is documented in [Grove scatter, collision and placement authoring](grove-scatter.md); Phase 4 wind and LOD crossfade behavior is documented in [Grove wind and LOD crossfades](grove-wind-lod.md); Phase 5 offline impostors and forest streaming are documented in [Grove impostors and streaming](grove-impostors-streaming.md); Phase 6 GPU culling, async scatter workers and forest authoring are documented in [Grove forest editor and GPU culling](grove-forest-editor.md).

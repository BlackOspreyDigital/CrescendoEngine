# Grove procedural tree authoring (Phase 10)

Phase 10 adds a renderer-independent procedural source format (`.gtree`), a deterministic CPU
generator, a runtime compiler and a native **Spectra → Window → Grove Tree Editor** vertical slice.
`GroveProcedural.hpp` has no Vulkan, Spectra or project-specific dependencies. The existing
runtime `.tree` / baked GLB ecosystem is unchanged; procedural output compiles into it.

## Two formats

| Format | Purpose | Edited by | Loaded at runtime |
| --- | --- | --- | --- |
| `.gtree` | Editable procedural source (groups, curves, materials, LOD rules, budgets) | Spectra Grove Tree Editor, text editor, `CrescendoGrove --preset` | No |
| `.tree` + baked GLBs + `.impostor.json/.png` | Compiled runtime species asset | `CrescendoGrove --compile`, editor **Compile Runtime** button | Yes, through existing Grove species loader |

`ProceduralTreeDefinition` (`include/crescendo/GroveProcedural.hpp`) is the public C++ API.
`Validate()` is strict; optional unknown JSON fields are rejected to surface typos at authoring
time. Schema version is currently `1`, generator version is `1`, and `.gtree` files are limited
to 512 KiB. Limits include 128 groups, 16 materials, 32 curve points per curve, depth 12 and
8192 instances; budgets are configurable per definition and enforced during generation.

## Authoring in Spectra

1. Launch Spectra with a project and open **Window → Grove Tree Editor**.
2. Choose a starter preset (`pine`, `birch`, `maple`, `broadleaf`, `bush`, `grass`) and click
   **New from Preset**, or click **New Tree** and use **Add Child** to build a hierarchy:
   `tree` → `trunk` → `branch` → `foliage` (and optional `twig`, `root`, `mesh`).
3. Select a group in the hierarchy. The Properties panel edits:
   - group enable state, local seed and material;
   - stem length/height range, radii, taper, resolutions, curvature, noise, gravity;
   - branch count range, attach range, growth curve, branch angle/azimuth, scale variation;
   - foliage density and card width/height;
   - wind start/end weights;
   - loaded-mesh attachment assets, pivot and attachment offset/rotation for `mesh` groups;
   - tree-level name, id, seed, variants, wind stiffness, shadows, collision capsule;
   - LOD retention/resolution tables and geometry/instance/depth budgets.
4. The live 512×512 native Vulkan preview updates after each edit. Drag to orbit;
   Shift/Right/Middle-drag to pan; wheel to zoom; double-click or `F` to frame selection.
   **Wireframe** toggles line/fill preview; Preview Variant/LOD selects the displayed tier.
   The footer reports triangles, vertices, instances, groups, depth, wind weight, bounds,
   generation time and budget warnings.
5. **Randomize Seed** changes the tree seed without changing the source hierarchy.
   Undo/Redo covers hierarchy operations, seed changes, and coalesced interactive drags.
6. **Save** / **Save As** writes the `.gtree` source through the project VFS. **Load** reloads it.
   The same definition and seed reproduce the same generated geometry.
7. In **Compile Runtime Species**, set the project-relative runtime `.tree`, baked GLB directory
   and optional impostor atlas path, then click **Compile Runtime**.

The editor is state-tested headlessly (`crescendo_grove_tree_editor_test`) and preview GPU
resources are exercised under Vulkan validation (`crescendo_grove_render_test`).

## Group semantics and determinism

Group kinds are `tree`, `trunk`, `branch`, `twig`, `foliage`, `mesh`, `root`. A `tree` root is
required. Except for the tree root, each group names a parent; parent/child cycles, unknown
parents and unreachable groups are rejected. Disabled groups prune that subtree. Foliage is
generated as textured/alpha-masked cards attached along its parent stem. Root groups flare from
the tree base and are clamped at/above ground.

Each group derives an independent deterministic stream from the tree seed, its stable parent
stream and its own ID/local seed. Editing a branch or foliage seed therefore does not perturb
unrelated trunk geometry. `growthCurve` is a normalized piecewise-linear distribution curve
(`x=0` start, `x=1` end, increasing `x`, `y` in `[0, 1]`).

Materials have a base colour, optional project-relative PNG/JPEG base-colour texture,
roughness, metallic, double-sided and alpha-mask/cutoff flags. The compiled glTF materials
reference the shared project texture files by relative URI rather than embedding a duplicate
copy in every variant/LOD GLB, so the runtime texture cache shares one slot per material.
Existing artist textures are never overwritten by preset generation.

## CLI workflow

Build the Grove tool with the engine (`CrescendoGrove`), then run from a project root:

```sh
# Author a starter definition and generate missing placeholder textures.
CrescendoGrove -project . --preset broadleaf \
  --output assets/grove/procedural/species/broadleaf.gtree \
  --texture-dir assets/grove/procedural/textures

# Compile runtime .tree + baked GLB LODs + optional impostor sidecar.
CrescendoGrove -project . --compile assets/grove/procedural/species/broadleaf.gtree \
  --runtime assets/grove/procedural/species/broadleaf.tree \
  --baked-dir assets/grove/procedural/baked/broadleaf \
  --impostor assets/grove/procedural/species/broadleaf.impostor.json \
  --impostor-azimuths 8 --impostor-resolution 128 --impostor-padding 2
```

`--preset` refuses to overwrite an existing `.gtree`. Existing textures at the preset paths
are preserved, so artist replacements survive re-running preset generation. `--compile`
writes per-variant LOD GLBs and emits `variant_lods` in the runtime `.tree`; older `.tree`
files without `variant_lods` continue to load unchanged. Impostor metadata is emitted next to
the runtime `.tree` as `<species>.impostor.json` with a matching atlas so the existing Grove
vegetation sidecar convention discovers it automatically.

Use the installed `CrescendoGrove` help for the full flag list. The tool can also preview and
generate impostors for ordinary `.tree` species as before.

## Imported mesh attachments

A `mesh` group can reference one or more portable `.gltf`/`.glb` project paths. At generation
time the asset is loaded through the existing engine model loader and attached at the selected
stem pivot (`origin`, `base`, `center` or `tip`) with the configured Euler offset/rotation.
Keep imported meshes project-relative and within Grove's existing material restrictions
(Opaque/MASK) for native instancing.

## Limitations and compatibility notes

- The generator is CPU-only and deterministic; it is not invoked per frame. Gameplay uses
  compiled runtime assets.
- Native Spectra preview requires Vulkan; Emscripten builds retain runtime Grove support but do
  not build the native preview panel implementation.
- Placeholder bark/foliage textures are original procedural patterns intended for authoring and
  validation; replace them with project art at the same paths for production art direction.
- Turismo-specific showcase files live in the Turismo project (`SteelMile_Turismo_Procedural.json`
  and `assets/grove/procedural/`), including the `species_gallery.json` and `distant_forest.json`
  showcase scenes; none live in the reusable engine core.

See [Grove tree assets](grove-tree-assets.md) for the runtime `.tree` format and
[Phase 10 validation](grove-phase10-validation.md) for evidence and limitations.

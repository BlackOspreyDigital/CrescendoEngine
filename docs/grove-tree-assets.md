# Grove `.tree` species assets

Grove Phase 1 prepares a small, reusable library of CPU tree meshes from project assets. A `.tree` file is versioned authoring JSON, not a world placement file or a GPU asset. See [Grove](grove.md) for Blender export conventions and later phases.

## Author a species

```json
{
  "schema_version": 1,
  "id": "roadside_oak",
  "seed": 12791343,
  "variants": 4,
  "root": "trunk",
  "collision": {"radius": 0.28, "height": 3.2},
  "parts": [
    {
      "id": "trunk",
      "lods": ["assets/oak/trunk.glb", "assets/oak/trunk_lod1.glb"],
      "attachments": [
        {"id": "first_branch", "part": "branch", "socket": "socket_branch_01"},
        {
          "id": "upper_branches", "part": "branch",
          "placement": {"count": [3, 5], "distance": [1.8, 3.3], "tilt_degrees": [45, 75]},
          "scale": [0.7, 1.1]
        }
      ]
    },
    {
      "id": "branch", "lods": ["assets/oak/branch.glb"],
      "attachments": [{"id": "canopy", "part": "leaves", "socket": "socket_leaf_tip"}]
    },
    {"id": "leaves", "lods": ["assets/oak/leaf_cluster.glb", "assets/oak/leaf_cluster_lod1.glb"]}
  ]
}
```

| Field | Meaning |
| --- | --- |
| `schema_version`, `id`, `seed`, `variants` | Version `1`; stable ASCII ID (letters, digits, `_`, `-`); exact unsigned 64-bit seed; 1–16 variants, numbered from 0. Changing the species ID also changes procedural choices. |
| `root`, `parts` | Root part ID and up to 64 reusable parts. For a complete authored tree use one root part with no attachments. Unreachable parts, cycles, broken references and duplicate IDs are errors. |
| `lods` | One to three `.gltf`/`.glb` inputs in near-to-far order, with matching pivot and axes. References are project relative or `project://`. The greatest tier count defines the library; each part falls back to its last authored tier. |
| `attachments` | Up to 32 stable rules per part. Each rule names the child `part` and selects exactly one of `socket` or `placement`. Optional uniform `scale` range defaults to `[1, 1]` and is bounded to `[0.0625, 4]`. |
| `socket` | An exact, case-sensitive name beginning `socket_`. Resolves one named meshless glTF node in the parent part’s LOD0 scene. Other LODs reuse the LOD0 attachment result. |
| `placement` | Inclusive integer `count` range (0–32 with a nonzero maximum), `distance` range in meters from the parent pivot (0–1000), and `tilt_degrees` range (0–180 from the parent growth axis). The generator evenly spaces azimuths with a seeded starting phase; distance, tilt, and scale vary per child. |
| `collision` | Optional cylinder-and-hemisphere capsule recipe, centered on the vertical trunk axis with its bottom at `Z=0`. `height` is full height and must be at least twice `radius`. Preparation keeps the recipe; it creates no physics bodies. |

Export static triangle meshes. Keep the trunk upright on Blender +Z and modular branches growing along local +Y. Optionally author a scalar point attribute exported as the custom glTF attribute `_GROVE_WIND` with values in `[0, 1]` (0 rigid, 1 flexible); `GroveModel` reads float or normalized byte/short scalar accessors, and missing `_GROVE_WIND` defaults to zero. Do not pack wind into `COLOR_0.a`. In Blender, parent a Plain Axes Empty to the intended part and aim its local +Y along the child’s growth axis; its +Z fixes roll. Give it unit scale, include it in the export, and keep its name unique within the exported part. Grove reads the active glTF scene and composes parent transforms before converting the socket to Crescendo’s Z-up frame. No Scene entity or `socket_*` name heuristic is used by the stock importer. Reject mirrored, sheared or singular mesh transforms and non-rigid socket frames; apply scale in Blender where necessary. Keep texture sidecars in the locations recorded by the glTF. Use precombined foliage cards or clusters rather than adding rules for individual leaves. The maximum tree depth is 12 and the worst-case expanded part count is capped at 1,024 per variant.

## Validate and preview

`CrescendoGrove` is a native SDK tool. Use the installed executable or `build/bin/CrescendoGrove` from a native source build:

```sh
CrescendoGrove -project /path/to/scratch-project assets/species/oak.tree
CrescendoGrove -project /path/to/scratch-project assets/species/oak.tree \
  --variant 1 --lod 0 --preview scenes/oak-preview.json
```

The first command validates source files and runs preparation without writing anything. The second creates a new stock scene JSON; an existing scene is not overwritten. Open the result in Spectra to inspect the generated arrangement and imported materials. Preview selectors are zero-based and default to zero. Try another variant or LOD by writing a different scene. The preview references the original glTF mesh primitives at the prepared transforms; it is not a packed or instanced scene and uses ordinary preview-scene rendering. With physics enabled it can inherit ordinary imported mesh colliders, not the Grove trunk capsule. Do not use a preview scene as production collision or forest-placement data.

## SDK use and reproducibility

Use `<crescendo/Grove.hpp>` with `Crescendo::Core`. With an active project VFS, `TreeAsset::Load` validates authoring data and confirms the model references exist. `TreeAsset::Parse`, `ToJson`, and `Save` also support tools that edit the authoring data. `Grove::Prepare` validates model geometry and socket references, expands all variants, and returns the CPU library only on success. It includes part-local socket tables, a parent-indexed placement list per variant, stock material source references, and material-grouped indexed meshes and bounds per tier. Prepared geometry and preview transforms contain no scene, renderer, or physics handles. There is no serialized prepared format yet.

Generator v1 uses fixed integer arithmetic for the seed stream and stable part/rule ordering. Sibling streams are keyed by rule ID and child index; reordering declarations does not change a tree. The same asset, source contents and generator version repeat within a build. Across platforms the integer choices agree; allow floating-point tolerance for geometric transforms and bounds. Changing source content, IDs, ranges, the seed, or the generator version can change output. Prepare on authoring, import, or a controlled build step; do not rebake in a render loop. Version 1 does not add scatter, renderer instancing, wind weights, runtime LOD selection or collision registration.

## Optional wind stiffness (Phase 7)

`.tree` root JSON accepts an optional `"wind_stiffness"` number in `[0.25, 2.0]` (default `1.0`). It is copied into `PreparedSpecies::windStiffness`, participates in the prepared content hash, and scales procedural wind deformation inversely in both color and shadow vertex shaders: higher values bend less. The authoring writer omits the field at the default `1.0`, so existing `.tree` files round-trip unchanged. Bounds expansion divides by stiffness.

## Optional shadow casting (Phase 9)

`.tree` root JSON accepts an optional boolean `"cast_shadows"` (default `true`). It is copied into `PreparedSpecies::castShadows` and participates in the prepared content hash. When false, the species is excluded from `Selection.shadow` and therefore from every Grove shadow pass while remaining visible in the color pass. The authoring writer omits the field at the default `true`, so existing `.tree` files round-trip unchanged. This is used by lightweight ground-cover species such as grass and bushes; it does not alter stock material shadow settings for ordinary scene meshes.

## Optional per-variant LODs (Phase 10)

A part may include optional `"variant_lods": [[...], [...]]`, a list with one LOD path list per
runtime variant. When present it must match the root `"variants"` count and each tier list must
be non-empty; older `.tree` files without `variant_lods` keep using the shared `"lods"` list.
Procedural definitions (`.gtree`) compile through `CrescendoGrove --compile` into a `.tree` with
`variant_lods`; see [Grove procedural authoring](grove-procedural-authoring.md).

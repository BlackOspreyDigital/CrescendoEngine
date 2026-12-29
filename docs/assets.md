# Asset pipeline

Spectra authors scenes against an active project. Keep source models, images, and their dependencies with that project; a scene or material preset stores references, not copies of those assets. The native renderer can generate material mips at load time or use authored KTX2 levels. `CrescendoPacker` can package selected project directories and cook additional KTX2 files, but the resulting PAK is not a standalone game.

This page describes the current source tree. See [Spectra](spectra.md) for import and editing steps, [Architecture](architecture.md) and [Runtime](runtime.md#resource-namespaces) for resource ownership and roots, and [Engineering and validation](engineering.md) for evidence and gaps.

## Project files

Use paths relative to the project or explicit references such as `project://assets/models/bench.glb` and `project://assets/textures/bench_color.png`. Bare relative asset paths resolve against the active project, not the process working directory. Prefer portable references over machine-local paths.

| Project path | Use |
| --- | --- |
| `assets/` | The starting directory of Spectra’s **Project** browser and the asset directory in the generated templates. |
| `data/` | Content included by Packer; texture recipes also require source files here. `assets/` is not an alias for `data/`. |
| `tags/` | JSON records such as Spectra material presets and procedural audio presets. Packer includes regular files here regardless of extension. |
| `maps/data.pak` | Packer’s output. It is not opened automatically when you open a project. |

## glTF and GLB

Use `.gltf` or `.glb` for static triangle meshes. With `.gltf`, keep external buffers and images in the relative locations recorded in the model, or use embedded data. The [glTF loader](../modules/gltf/AssetLoader.cpp) gives TinyGLTF VFS callbacks for both the model and its sidecars. A GLB can still reference external files, so check those references before moving it.

Import instantiates the default glTF scene (or the first scene if none is marked as default), keeps the node hierarchy, and creates separate draws for mesh primitives. Default import maps glTF’s +Y up to Crescendo’s +Z up by rotating the scene roots, without changing the local mesh data. Saved primitive records identify the model path, mesh, and primitive so the scene can bind the source again on reopen.

The native loader reads positions, normals, tangents, vertex colors, and up to two material UV sets. It imports metallic/roughness materials, alpha mode and cutoff, double-sided state, normal and occlusion strength, and emissive factors. It reads transmission, volume, index of refraction, and emissive strength from the corresponding glTF material extensions. The renderer’s appearance is described in [Rendering](rendering.md). Of `KHR_lights_punctual` lights, the importer creates point lights only; it preserves the authored intensity number, but native attenuation is not photometric.

This is not a full glTF conformance claim: the import path does not play glTF animations or skin meshes, and does not apply glTF sampler settings or `KHR_texture_transform`. Native material slots support `TEXCOORD_0` and `TEXCOORD_1`; a slot using a higher set is skipped. OBJ may appear in the asset browser but has no working importer. The experimental WebGPU path only loads ordinary glTF base-color textures and rejects models requiring `KHR_texture_basisu`; it does not provide the native material pipeline.

## Material textures and mips

Use PNG or JPEG for ordinary material images, or `.ktx2` for an authored chain. The [material slot definitions](../include/crescendo/MaterialTextureBindings.hpp) determine how ordinary images are interpreted and how fresh native material uploads generate mips:

| Slot | Interpretation and mip behavior |
| --- | --- |
| Base Color, Emissive | sRGB color. Average RGB in linear light and encode it back to sRGB. Base-color alpha is kept as linear data. |
| Normal | Linear RGB tangent-space vectors. Average and renormalize the normals before storing each lower level. |
| Metallic / Roughness, Occlusion, Transmission, Thickness | Linear data. Average channels independently. glTF uses green for roughness and blue for metallic, red for occlusion and transmission, and green for thickness. |

A new ordinary material upload builds levels down to 1×1, including for non-power-of-two images. Generic image acquisition is separate and can upload just the base level; the two paths can reuse a cached color texture, so inspect the currently bound image to see what it contains. Native caching is scoped to the project context and distinguishes color, linear data, and ordinary normal-map interpretations. The **Material (BSDF & PBR)** inspector can display the mip count and preview a precise mip and channel without changing scene sampling. See [Spectra](spectra.md) for assigning textures and [Rendering](rendering.md) for sampler controls. The implementation is in the [renderer](../src/servers/rendering/RenderingServer.cpp) and [mip filter](../modules/image/MaterialMipFilter.cpp).

For native glTF `MASK` materials, generated base-color mips rescale alpha to approximate the base level's passing coverage at the imported cutoff and base-color factor. The base level and RGB stay unchanged. Coverage variants are cached separately from ordinary color and from masks with different effective cutoffs. This is an import-time approximation for opaque vertex alpha (`COLOR_0.a = 1`); tiny mip levels, atlases, later material edits and standalone texture overrides may still need an authored chain. See the [Grove authoring guide](grove.md) for foliage cards.

### Authored KTX2

The [native material KTX2 loader](../modules/ktx/KtxLoader.cpp) consumes standalone 2D textures, not arrays or cubemaps. Use top-left orientation, no non-identity channel swizzle, and an explicit sRGB or linear transfer. Match the transfer to the slot: sRGB for Base Color and Emissive, linear for Normal and packed data. Standalone overrides check that match on load; correctly label glTF KTX2 images too. Existing levels are uploaded as supplied, not regenerated. Supply a custom chain when you need tighter control over alpha coverage or padded atlas borders.

- Basis-compressed sources are transcoded to BC7 when the Vulkan device supports the required format and usage, or to RGBA8 otherwise.
- Native BC7 requires device support; it does not transcode to RGBA8 on an unsupported device. Native RGBA8 is also accepted. Native formats must match the declared transfer.
- For glTF, use `KHR_texture_basisu` with Basis KTX2 images, either external or embedded with MIME type `image/ktx2`. If the extension is optional and its image cannot be loaded, the native loader tries the core texture source. If the extension is required and the referenced Basis image cannot be loaded, the import fails. Keep a conventional core source if you intend the asset to have that fallback.

## Package content with CrescendoPacker

`CrescendoPacker` is a native source-build tool (`CRESCENDO_BUILD_PACKER`); it is not installed with the SDK. From the checkout root, with a native build in `build/`, run:

```sh
./build/bin/CrescendoPacker ./example-project
```

The packer takes one project directory argument. It recursively copies the regular files under `data/` and `tags/` into `<project>/maps/data.pak` under their project-relative paths. It does not pick up `assets/`, `scenes/`, `project.crescendo`, or gameplay binaries from their usual locations, follow scene dependencies to add missing content, or rewrite references.

### Optional texture recipes

To cook textures during packaging, install the Khronos `ktx` CLI with `ktx create` on `PATH`. Create `texture-cook.json` at the project root:

```json
{
  "data/textures/terrain.png": { "role": "albedo" },
  "data/textures/terrain_orm.png": { "role": "data" },
  "data/textures/distant.jpg": { "role": "albedo", "codec": "etc1s" }
}
```

- Keys must name existing `.png`, `.jpg`, or `.jpeg` files under `data/`. Use normalized, project-relative paths with forward slashes. Each recipe has a required `role` and an optional `codec`.
- `albedo` cooks sRGB mips; `data` cooks linear mips and keeps RGB channel layout for normal maps and packed maps. Cooking uses the Khronos CLI’s mip filter with wrap enabled, not the runtime normal-map filter. Use a prepared KTX2 chain if you need custom mip treatment.
- `uastc` is the default (with Zstandard compression). `etc1s` is an albedo-only option for smaller files. `rgba8` writes uncompressed RGBA8 with the same mip generation.
- Each recipe adds a same-directory `.ktx2` entry to the PAK and leaves the original entry intact. An existing `.ktx2` file at that path or two recipes with the same output stem cause a collision; duplicate path hashes are also rejected. Packer stages the result before replacing the previous PAK, so a cook failure or collision does not replace it.

Without recipes the `ktx` executable is not needed. Cooking does not write a loose `.ktx2` beside the source or recook existing KTX2 files or images embedded in GLB. To use a cooked image, explicitly reference its `.ktx2` path from a texture binding or an external glTF `KHR_texture_basisu` source. Keeping the input in the PAK does not automatically substitute it when a `.ktx2` is missing. See the [packer source](../src/tools/CrescendoPacker.cpp) for recipe parsing and archive writing.

### PAKs and the VFS

The [PAK format](../include/crescendo/VFSFormat.hpp) stores file bytes and a table of path hashes, offsets, and sizes. Packer writes version 1 and does not sort the files before writing; do not rely on byte-for-byte reproducibility. Path names themselves are not stored, so the archive is used for lookup by known path, not for browsing or inferring dependencies. The reader checks the archive magic and table bounds, but does not validate the version or every entry range on mount.

The [VFS](../src/IO/VirtualFileSystem.cpp) exposes an explicit `Mount` API that requires an active project. There is one mounted archive: mounting another replaces it, a failed mount leaves none, and project teardown unmounts it. Given a mount, VFS byte reads of `project://data/textures/terrain.ktx2` check the archive first, falling back to disk only when the entry is absent. `package://data/textures/terrain.ktx2` reads only the archive. The package namespace is read-only. Physical path resolution, directory browsing, and project writes still operate on loose files, not on archive contents. With an archive mounted, its entry can still take precedence over a loose edit to the same path on subsequent byte reads.

Spectra, its game mode, and `CrescendoPlayer` do not automatically mount `maps/data.pak` or offer a PAK-only launch. Scene preflight checks the loose scene file and required model paths, and consumers that need physical files (for example audio preset loading) cannot read them from a mounted PAK. Keep the loose project for the supported launch workflow described in [Runtime](runtime.md).

## Tags and Lemur

`tags/` is a directory convention, not a general runtime schema or asset registry. Features that use tags define their own records:

- [Spectra material presets](../src/servers/interface/MaterialLibraryAuthoring.cpp) live under `tags/materials/` as `.material.json` files. Applying a preset copies material values and texture bindings into the selected primitive rather than linking that primitive to the preset. Save the scene to persist the copy. Keep the referenced images and source glTF/GLB files in the project. The destination mesh still supplies the UVs, so atlas textures need compatible UV layouts. Follow the [material library workflow](spectra.md) to edit these structured records.
- [Procedural audio presets](../src/servers/audio/SoundSynth.cpp) are JSON files that Spectra’s synth controls can load and save. Those controls suggest a path under `tags/audio/`; presets are read and written on demand, not discovered as arbitrary runtime entities.

[Lemur](../src/tools/lemur/main.cpp) is an experimental native source-build tool (`CRESCENDO_BUILD_LEMUR`), not an installed SDK executable. With the same build layout as above, run:

```sh
./build/bin/Lemur -project ./example-project
```

Lemur requires `-project` and recursively lists loose `.json` files under `tags/`. Select an existing file to inspect it. The inspector edits top-level numbers, Boolean values, strings, and three-component numeric color arrays; it does not edit nested structures or enforce a tag schema. **Save Tag** or **Ctrl+S** writes the selected loose file. Use Spectra for its material or synth records rather than treating Lemur as a schema-aware editor.

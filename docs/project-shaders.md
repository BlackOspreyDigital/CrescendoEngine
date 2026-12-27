# Native project graphics shaders

## Architecture and baseline

The native renderer records indexed scene meshes into HDR dynamic rendering scopes. Stock materials use the engine-owned object buffer, scene uniforms and texture bank (`src/servers/rendering/RenderingServer.cpp`, `src/shaders/material_entity.glsl`). Opaque draws populate scene depth and reflection inputs; after SSR, transparent draws test read-only reversed-Z depth and sort by entity origin. Bloom and tone mapping operate on the resulting HDR color. Material presets and the scene serializer persist stock material values; neither persists runtime pipeline handles.

The project shader path uses the same renderer, meshes, scene transforms, HDR color targets and frame fences, but a separate versioned pipeline layout. Its push constants carry the camera-relative mesh transform and per-draw parameters. Its only descriptor set is set 0 with four fixed combined `sampler2D` bindings backed by per-material descriptor sets and the existing texture manager. Opaque and blended draws use the existing compatible passes; the renderer owns all Vulkan resources and clears the cache on project teardown. Shader and texture assets are resolved within the active project through the VFS, independent of the installed SDK path. WebGPU and stock materials remain unchanged.

Arcanum's original stock-material effect remains selectable as V1 and serves as the comparison baseline. No Arcanum shader or effect logic is part of the engine.

## Author and compile

Author one GLSL vertex shader and one fragment shader. Use `main` in both. The native SDK CMake package exposes `crescendo_compile_project_shaders`:

```cmake
crescendo_compile_project_shaders(MyHost
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/project-shaders"
    SOURCES shaders/sigil.vert shaders/sigil.frag
    INCLUDE_DIRECTORIES shaders)
```

`glslc` targets Vulkan 1.3 with SPIR-V 1.3 output, so GLSL `discard` does not require the optional shader demotion feature. `spirv-val` validates each output before it replaces the previous file. Includes are tracked by a depfile. The output names are `sigil.vert.spv` and `sigil.frag.spv`. Place the output directory under the project root (for example, the launcher's `build/Debug/project-shaders`) and keep the engine shader directory read-only. A shipped project must include its compiled project shaders at those project-relative paths. Runtime loading and reload do not require `glslc` or a Crescendo source checkout; the host links SPIRV-Tools for independent runtime validation. Use the CMake shader target (or run `glslc`/`spirv-val` yourself during development) before requesting a runtime reload.

## Project Graphics ABI v1

| Interface | Contract |
| --- | --- |
| Entry points | One `main` per module, vertex or fragment as appropriate; no specialization constants or optional Vulkan device features. |
| Vertex inputs | Location 0: `vec3` local-space position. Optional location 3: `vec2` primary UV. Indexed triangle-list meshes use the normal scene mesh API. |
| Stage link | Optional matching `vec2` at location 0. No other user varyings. |
| Fragment output | Location 0: `vec4` linear, straight-alpha HDR color. No depth output. RGB above 1 contributes to native bloom. |
| Descriptors | Optional set 0, bindings 0–3: independent combined `sampler2D` descriptors, usable from vertex and fragment stages. The layout is fixed; separate samplers, arrays, non-2D images and other sets are rejected. Stock engine descriptors are not exposed. |
| Push constants | Bytes 0–63: column-major `mat4` with 16-byte column stride. Bytes 64–127: four `uvec4` with 16-byte stride. This fits the Vulkan core push-constant minimum. |

Declare the same block in both GLSL stages if both read it:

```glsl
layout(push_constant) uniform ProjectDraw {
    mat4 clipFromLocal;
    uvec4 params[4];
} draw;
```

The vertex shader normally uses `gl_Position = draw.clipFromLocal * vec4(position, 1.0);`. The renderer already accounts for camera-relative world position and its Vulkan projection conventions. A fragment shader can use `uintBitsToFloat(draw.params[0])` to read four float slots as a linear RGBA color. Float, integer, float vectors and color use the same 16 words; vectors occupy consecutive slots, even across a group boundary. Projects define which slots mean time, lifetime, normalized progress or per-effect controls. `Set` returns `false` for an out-of-range update without modifying the parameters.

## Texture bindings

Bindings are explicit and fixed: set 0, binding 0 maps to `desc.textures[0]`, binding 1 to `desc.textures[1]`, and so on through binding 3. Declare combined samplers in GLSL, for example:

```glsl
layout(set = 0, binding = 0) uniform sampler2D noiseTexture;
layout(set = 0, binding = 1) uniform sampler2D maskTexture;
```

Configure project-relative paths and roles on the material:

```cpp
desc.textures[0].path = "assets/textures/arcane_noise.png";
desc.textures[0].role = Crescendo::MaterialTextureRole::Data;
desc.textures[1].path = "assets/textures/arcane_mask.png";
desc.textures[1].role = Crescendo::MaterialTextureRole::Data;
```

- **Color space:** `Color` loads as sRGB (`R8G8B8A8_SRGB`/`BC7_SRGB_BLOCK`); `Data` and `Normal` load as linear UNORM. KTX2 files must declare a matching transfer function. Non-KTX2 material mips use the existing role-aware filter, including normal-map renormalization and color-space filtering.
- **Fallback:** An empty slot or an omitted texture uses the engine's 1×1 white fallback view, matching stock material fallback. A configured path that is missing, undecodable, has the wrong KTX2 transfer or exceeds the texture bank is a registration error with a binding-specific diagnostic.
- **Reuse and lifecycle:** Bindings use the project-scoped engine texture cache. A path and color/normal/data interpretation identify cached pixels; overwriting the file at the same path does not reload it. Use a new asset path or reopen the project. An unsuccessful multi-binding replacement does not populate new texture-cache entries.
- **Replacement and capacity:** `UpdateProjectMaterialTextures(id, textures)` changes every entity sharing the ID without changing its per-entity parameters. A set used by an in-flight submission is replaced and retired after its last referencing submission completes. An unused set can be updated in place. The native renderer supports 64 live project materials and reserves separate capacity for their in-flight sets. A cached replacement does not wait for the device; a new image uses the engine's synchronous upload path. Material filter changes update descriptors after the existing idle synchronization.

## Register and draw

Register on the main/render thread, before command recording, for the active project. Use a project-relative path or an explicit `project://` URI.

```cpp
Crescendo::ProjectMaterialDesc desc;
desc.vertexShader = "project://build/Debug/project-shaders/sigil.vert.spv";
desc.fragmentShader = "project://build/Debug/project-shaders/sigil.frag.spv";
desc.blend = Crescendo::ProjectBlend::Additive;
desc.cull = Crescendo::ProjectCull::None;
desc.depthWrite = false;
const auto result = renderer.RegisterProjectMaterial(desc);
if (!result) {
    std::cerr << result.error << '\n';
    return false;
}

entity.projectMaterial = std::make_unique<Crescendo::ProjectMaterialBinding>();
entity.projectMaterial->material = result.id;
entity.projectMaterial->parameters.Set(0, glm::vec4(0.7f, 0.2f, 3.0f, 0.8f));
```

The entity needs a normal scene mesh. Update its binding in place during session updates; the command buffer captures the words for that draw. No pipeline rebuild, per-instance descriptor or GPU buffer synchronization is needed. Entities share pipelines, not parameter values. `visible = false` or `alpha <= 0` excludes a custom draw; for visible draws the shader, not the stock entity alpha/PBR fields, supplies output color and coverage. Remove the binding to use the stock material path.

## Render states and lifetime

- **Opaque:** unblended HDR color in the opaque scope; depth test and writes are configurable. Opaque custom surfaces draw before stock opaque surfaces. They do not supply stock normals, reflection terms or shadow/selection silhouettes. Disabling depth writes makes later draws free to cover the custom surface.
- **Alpha:** straight-alpha source-over blending; **additive:** source RGB times source alpha plus destination RGB, preserving destination alpha. Both share the scene's object-level, back-to-front transparent ordering. Both are depth-read-only; asking for depth writes with blending is rejected. Depth writes also require depth testing.
- **Culling:** back, front or none (double-sided); mirrored entity transforms reverse the front face. Depth uses the native reversed-Z depth buffer. The pipeline key accounts for both canonical shader assets, render state, opaque/forward target signature and MSAA sample count. Viewport size does not change the signature.

Shader files and compatible pipelines are cached for the active project. Programs are shared across materials with the same shader pair and render state, including materials with different texture bindings. Play/Stop can reuse registrations; scene reload, project close and shutdown invalidate IDs. The renderer waits for outstanding work before releasing pipelines and layout. IDs are runtime-only and are never serialized.

### Explicit development reload

`ReloadProjectMaterials()` re-reads the canonical SPIR-V files of every registered program, runs SPIRV-Tools validation and Project Graphics reflection, checks compatibility with the fixed texture layout, and creates replacement pipelines for every active MSAA variant. A program swaps to the new pipelines only after every replacement variant succeeds; on a missing/invalid shader or pipeline failure the previous working pipelines remain active and the result contains stage diagnostics. Material IDs, descriptor sets, per-entity parameters, scene state, camera and simulation are preserved. Retired pipelines are destroyed after prior frames complete using frame submission tracking rather than a device-wide wait during normal reloads.

Reload is atomic per program across its MSAA variants, not across programs. A result can report both successes and failures. Keep shared parameter meanings compatible across related shaders; compile and validate all related stages before reloading. A fixed ABI validates their byte layout, not the meaning of their parameters.

Automatic filesystem watching and runtime compilation are not implemented. The development loop compiles source with `crescendo_compile_project_shaders` (or `glslc`/`spirv-val`) and then requests reload; Arcanum binds this to its **Reload shaders** button and F5. Distributed games need only load and validate SPIR-V; `glslc` is never a runtime dependency. WebGPU returns unsupported without changing its rendering behavior.

[Textured billboards](billboards.md) share the project texture bank and filtering settings, but use a stock instanced pipeline. They do not accept Project Graphics ABI v1 shaders or material handles. [Flux `.vfx` assets](vfx-assets.md) reference those textures and roles but do not serialize shader paths or pipeline state.

## Troubleshooting

- **Missing shader:** check the runtime URI against the *active project*, not the current directory or SDK prefix. Verify the generated `.spv` was shipped.
- **Invalid or incompatible shader:** the runtime runs SPIRV-Tools, checks the fixed interface, and returns the stage diagnostics without binding an invalid pipeline. Inspect entry points, locations, push constants and descriptors rather than changing the engine shaders.
- **Pipeline unavailable after MSAA change:** check the renderer log for the failed sample-specific variant. The invalid variant is not drawn.
- **Unexpected opacity:** use linear RGB and straight alpha. For additive output, a zero alpha adds no energy; RGB does not need to be pre-multiplied.
- **Texture diagnostics:** check that the configured path resolves inside the active project and that its role matches the file. KTX2 sRGB/linear transfer must match `Color` versus `Data`/`Normal`. An unconfigured binding intentionally samples white.
- **Reload did not change the image:** verify the build actually regenerated the `.spv` at the project-relative canonical path before requesting reload. A failed reload keeps the previous pipeline and reports diagnostics in the result; an unchanged shader legitimately renders identically.
- **Scene-only opening:** generic Spectra does not load a project's C++ host or execute project registration. Build the host and enter Play.

See [VFX architecture roadmap](vfx-roadmap.md) for compute, streaming and authoring milestones.

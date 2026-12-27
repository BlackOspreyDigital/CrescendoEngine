# Flux serializable `.vfx` assets

`.vfx` files are versioned JSON authoring data. The public header is `<crescendo/FluxAsset.hpp>`. Parsing, validation, saving and compiling do not initialize SDL, Vulkan or a renderer. A compiled effect is immutable; instances own independent simulation state and, when bound, renderer-owned billboard material handles.

## Separation of responsibilities

| Layer | Owner | Contents |
| --- | --- | --- |
| Authoring data (`Flux::Asset`) | Project / future editor | Schema version, display metadata, emitters, module parameters, material references, exposed parameter declarations. No pointers, handles, GPU objects, buffer layouts or absolute paths. |
| Compiled definition (`Flux::CompiledEffect`) | Flux SDK | Immutable `Flux::EffectDefinition` plus compiled material descriptions, emitter mapping, defaults and metadata. May be shared by many instances. |
| Live instance (`Flux::Instance`) | Caller / `ProjectSession` | One Flux runtime handle, transform, parameter values, atlas frame selections, reusable extraction scratch buffers and material handles. |
| Billboards and textures (`BillboardSink`, `IRenderer`) | Project / renderer | CPU billboard submissions and project-scoped GPU resources. Flux simulation never owns or exposes Vulkan resources. |

## Schema version 1

Unknown fields are rejected with a JSON-path diagnostic. Field applicability is also strict: for example, `rate` is rejected on a gravity module and `texture` on a procedural material. Save/load therefore never silently drops supported authoring data. Adding schema additions requires a new `schema_version`; version 1 rejects every version other than `1`. Counts, string lengths, capacities and file size are bounded (see limits below) before allocation-heavy work.

Top-level object:

| Field | Required | Description |
| --- | --- | --- |
| `schema_version` | yes | Integer `1`. |
| `name` | yes | Non-empty display name, up to 128 characters. |
| `description` | no | Optional text, up to 4096 characters. |
| `duration` | yes | Effect cycle in seconds. Looping effects must be at least `1/120` s. Non-looping effects may be `0` for an instant burst; live particles drain after the cycle ends. |
| `looping` | no | Default `false`. |
| `seed` | no | Default `0`; 32-bit unsigned integer. |
| `time_scale` | no | Default `1.0`; finite nonnegative. Automatic playback applies this through `EffectParameters.timeScale`. |
| `rate_scale` | no | Default `1.0`; finite nonnegative continuous emission multiplier. |
| `simulation_space` | no | `"local"` (default) or `"world"`. Local billboard positions add the instance translation during gather. World particles retain their authored world coordinates and ignore the instance translation. Flux still simulates live particles at their spawn positions; local space does not drag already-live particles through velocity transforms. |
| `materials` | no | Array of material definitions, max 64, unique IDs. Material ID `"procedural"` is reserved for the built-in white soft sprite. |
| `emitters` | yes | Array of emitter definitions, max 64, unique stable IDs. May be empty. |
| `exposed_parameters` | no | Array of up to 32 declarations exposing built-in instance controls. |

### Materials

Fields common to all materials: `id` (stable identifier `[A-Za-z0-9_.-]`, 1–64 chars), optional `name`, `kind`, optional `emissive_intensity` (default `1`, finite nonnegative), and optional `tint` (`[r,g,b,a]`, finite nonnegative linear HDR RGB, alpha in `[0,1]`, default white).

- `"kind": "procedural"` creates a soft camera-facing sprite. It cannot define `texture`, `role` or `atlas`. Its `tint` and `emissive_intensity` are applied by `Flux::Instance` when converting particles into billboard colors.
- `"kind": "texture"` requires `texture` (a project-relative path or `project://` URI; absolute paths, traversal and other schemes are rejected) and optional `role` (`"color"` default sRGB, or `"data"` linear; `"normal"` is unsupported for billboards). `tint` is multiplied into each billboard color; `emissive_intensity` is registered with `IRenderer::RegisterBillboardMaterial`. Straight-alpha textures are expected.
- Optional `atlas` is an object `{ "columns": N, "rows": M, "padding": P }`. Columns/rows are positive integers (max 64 each, max 256 frames); `padding` is a nonnegative UV inset applied to every edge of a cell. It must leave a positive sampled area: `2 * padding < min(1/columns, 1/rows)`. Frames are ordered row-major from the top-left. For a `W x H` image with `2x2` cells and 8-pixel gutters, use `padding: 0.0625` (8/128). Keep padding between sampled tiles to avoid bilinear bleeding.

### Emitters

| Field | Required | Description |
| --- | --- | --- |
| `id` | yes | Stable identifier, unique among emitters. |
| `name` | no | Display name; defaults to `id`. |
| `enabled` | no | Default `true`. Disabled emitters compile as zero-capacity emitters that emit nothing. |
| `material` | no | Reference to a material ID; defaults to built-in `"procedural"`. Unknown references are errors. |
| `start_delay` | no | Seconds after effect start; default `0`. |
| `duration` | no | Continuous emission window after `start_delay`; defaults to `effect.duration - start_delay`. `start_delay + duration` must not exceed effect duration. |
| `capacity` | yes | Maximum live particles for this emitter, integer in `[1, 65536]`. Sum of all emitter capacities must not exceed `262144`. |
| `atlas_frame` | no | Initial frame index for its material, default `0`; must be below the referenced material's frame count (1 without an atlas). |
| `modules` | no | Array of up to 32 built-in modules. IDs are unique within the emitter; stable for future editor operations. |

Each module has `id` and `type`, plus type-specific fields. Only `burst` may appear more than once; other duplicate module types are rejected.

| `type` | Fields | Runtime mapping |
| --- | --- | --- |
| `spawn_rate` | `rate` (finite ≥ 0) | Continuous emission rate during `[start_delay, start_delay + duration)`. |
| `burst` | `time` (seconds relative to emitter `start_delay`, in `[0, duration]`), `count` (nonnegative integer ≤ 65536) | Timed burst event. Bursts at the same time keep authored order. Zero-count bursts are permitted. |
| `initial_position` | `min`, `max` (3-number vectors, min ≤ max per axis) | Uniform per-axis spawn range added to the instance simulation origin. |
| `initial_velocity` | `min`, `max` | Uniform per-axis initial velocity range. |
| `lifetime` | `min`, `max` (`0 < min ≤ max`) | Particle lifetime range in seconds. |
| `gravity` | `acceleration` (3-number vector) | Constant acceleration for built-in motion. |
| `drag` | `coefficient` (finite ≥ 0) | Built-in linear drag. |
| `angular_velocity` | `radians_per_second` (finite) | Initial and constant angular velocity. |
| `size_over_life` | `start` (> 0), `end` (≥ 0), optional `aspect` (> 0, default `1`) | Built-in scalar height ramp in meters; billboard width is `size * aspect`, height is `size`. |
| `color_over_life` | `colors` (1–32 RGBA entries) | Uniformly spaced lifetime color keys; linear RGB can exceed 1 for HDR bloom. |

`color_over_life` colors require finite nonnegative RGB and alpha in `[0,1]`. Native C++ `ParticleModules` callbacks are not serialized.

### Exposed parameters

`exposed_parameters` declares editor/host-visible access to existing instance controls rather than introducing an expression language. Entries have unique `id`, optional `name`, and `target`:

- `time_scale` — bounded by optional `min_value` (default `0`) and `max_value` (default `100`); initial value is the top-level `time_scale`.
- `rate_scale` — same bounds; initial value is top-level `rate_scale`.
- `seed` — integer `[0, 4294967295]`; `min_value`/`max_value` are rejected for seed; initial value is top-level `seed`. As with `EffectParameters.seed`, a changed seed applies on the next `Play` or `Restart`.

Each target can be exposed at most once. `Flux::Instance::SetParameter(id, value)` validates the range and updates `EffectParameters`; `Parameter(id)` returns the current value.

## SDK workflow

`Asset::Load` uses the active `VirtualFileSystem` project root, resolves project-relative paths, verifies referenced textures exist and stores canonical `project://` texture references in the returned asset. `Asset::Parse` parses and validates text without requiring an active project; texture existence is then checked by `Compile(true)`. `Asset::Save` validates first and writes through the VFS; pass `Compile(false)` only for CPU-only validation without texture existence checks.

```cpp
#include <crescendo/FluxAsset.hpp>
#include <crescendo/ProjectSession.hpp>

namespace Flux = Crescendo::Flux;

// In ProjectSession::Initialize, after Engine activated the project VFS:
auto loaded = Flux::Asset::Load("assets/vfx/EnergyFountain.vfx");
if (!loaded) return false; // loaded.error has the action and JSON path.
auto compiled = loaded.asset->Compile(true);
if (!compiled) return false; // compiled.error identifies the missing/invalid resource.

instance_.Initialize(context.flux, compiled.effect, Flux::Drive::Automatic);
instance_.BindMaterials(context.renderer); // Keeps prior bindings on failure.
instance_.SetTransform({glm::dvec3(10.0, 0.0, 0.0)}); // Local-space translation.
instance_.Play();

// ProjectSession::GatherBillboards
instance_.GatherBillboards(sink);

// ProjectSession::Shutdown
instance_.ReleaseMaterials();
instance_.Release();
```

Manual deterministic playback uses `Drive::Manual` and `instance.Tick(ticks)` in bounded 16-tick batches. `Play`, `Pause`, `Resume`, `Stop`, `Restart`, `Status`, `Handle`, `SetAtlasFrame(emitterId, frame)` and `Effect()` complete the runtime workflow. `SetAtlasFrame` lets project code drive flipbook timing without a separate material per frame; asset data stores only the initial selection. An instance whose textured material fails to bind omits textured sprites until `BindMaterials` succeeds; procedural sprites remain available.

`ApplyAsset(nextCompiled)` replaces an asset transactionally. New texture registrations are prepared before touching the current instance; matching material IDs/descriptors reuse existing handles. Compatible definitions (same emitter count, per-emitter capacity and burst slot count) use `Runtime::ReplaceDefinition` to preserve live particles. Structural changes create a new runtime handle, preserve Playing/Paused mode, and restart the timeline. On any failure the old definition, parameter values, playback state, transform and material bindings remain intact. A null compiled effect or failed material registration is rejected without changing the current asset.

`Asset::Save` writes human-readable two-space JSON from the authoring struct. Parse/save round-trips all supported fields; `schema_version` must stay `1` for this schema.

## Limits

- File bytes: `1048576`; emitters: 64; materials: 64 (including built-in procedural in compiled index 0).
- Modules per emitter: 32; burst modules per emitter: 128; color stops: 32; exposed parameters: 32.
- Emitter capacity: 65536 per emitter; total authored capacity: 262144.
- Atlas: 64 columns/rows, 256 frames.
- IDs may not contain whitespace or punctuation outside `.`, `_`, `-`.

## Unknown fields and compatibility

Version 1 rejects unknown or inapplicable fields and unsupported enum values with messages naming the object and field path, for example `emitters[1] ("sparks").modules[2] ("gravity"): ...`. Schema additions require a new `schema_version`; no unknown-field preservation is promised inside version 1. This conservative policy prevents an editor save from erasing data it does not understand.

## Reference assets and standalone validation

`tests/fixtures/flux_asset_host` is an independent generic project containing five original `.vfx` assets and textures:

- `SoftGlow.vfx` — procedural soft glow with pulsing HDR color stops.
- `RisingEmbers.vfx` — world-space textured embers plus a procedural heat core.
- `SparkBurst.vfx` — one-shot data-role spark streaks, smoke and a procedural core.
- `MagicDust.vfx` — multi-emitter effect using a padded 2x2 atlas (frames 0 and 2) and procedural motes.
- `EnergyFountain.vfx` — multi-emitter star/glow fountains with aspect ratios, gravity and drag.

The generic `FluxAssetHost` has no effect-specific simulation or rendering code. It loads any asset by path, compiles it, binds its materials, optionally overrides exposed parameters and atlas frames, translates local-space instances, and gathers billboards through the public SDK. Build it against an installed/relocated SDK prefix and run dry-run checks without a window:

```sh
fixture="$PWD/tests/fixtures/flux_asset_host"
build_dir="$PWD/build/flux-asset-host"
cmake -S "$fixture" -B "$build_dir" -DCMAKE_PREFIX_PATH="$SDK_PREFIX" -DCMAKE_BUILD_TYPE=Release
cmake --build "$build_dir" --target FluxAssetHost
"$build_dir/runtime/FluxAssetHost" -project "$fixture" --vfx assets/vfx/MagicDust.vfx --dry-run --ticks 120
"$build_dir/runtime/FluxAssetHost" -project "$fixture" --vfx assets/vfx/RisingEmbers.vfx --dry-run --translate
```

For a visible window, pass `-game scene.json` and omit `--dry-run`; e.g. `--vfx assets/vfx/EnergyFountain.vfx --animate --param tempo=1.5 --param seed=42`. The host prints effect metadata and billboard counts; renderer diagnostics report accepted/overflow counts, draw calls, uploaded bytes and CPU preparation time. `--dry-run` has no renderer, so it validates and compiles textured material references but only untextured procedural sprites appear in its submitted counts; the GUI path binds and renders every material.

## Spectra Flux workspace (first slice)

Spectra now includes an early dockable **Flux Workspace** window accessible from **Window → Flux Workspace** or by clicking a `.vfx` file in the Project browser. It uses `FluxWorkspace` on top of the public `.vfx` API:

- Lists every `.vfx` file under the active project's `assets` tree, opens one through `Asset::Load`, and creates a valid starter effect at `assets/vfx/NewEffect.vfx` (with a unique suffix when needed).
- Validates and compiles the active authoring data after edits, showing the first actionable validation/resource error and a compiled summary of emitters, materials and capacity.
- Edits effect properties (name, description, duration, looping, seed, time scales and simulation space), emitter core properties, built-in emitter modules, materials (including texture roles and atlas grids), and exposed parameters.
- Supports adding/removing emitters, modules, materials (`Remove Material` is disabled while referenced) and exposed parameters.
- Keeps asset-local undo/redo history and prompts before discarding unsaved changes when opening, creating or reloading another asset. `Save` and `Reload` go through the VFS and preserve the previous asset if loading fails.

The editor preview runs the compiled effect through a workspace-owned `Flux::Runtime`/`Instance` and submits its billboards through the editor presentation before frame recording. **Viewport Preview** controls in the workspace show or hide the preview, Play/Pause/Restart the fixed-step simulation, display simulated time and particle count, and adjust the preview origin. Textured materials are bound through `IRenderer` and use the existing project texture cache and fence-safe descriptor replacement. The preview is rendered with the editor camera in the late additive billboard pass, so opaque scene geometry occludes it and bloom applies.

### Scene attachment and multi-entity playback

Selecting **Attach Preview to Selected Entity** writes the current canonical `.vfx` path to that entity's `VfxPath` field and binds the workspace preview to the entity's origin. Attachment requires an open effect with a successful active preview; failed attachments leave the entity path untouched. The preview continues to follow the entity across renames and entity reindexing, remains attached while the workspace window is closed in Editor state, and pauses while disabled or during Play/Paused sessions. **Detach from Entity** removes both the active preview binding and a matching `VfxPath`, while deleting the attached entity safely clears the workspace binding. The entity inspector displays attached paths and can reopen them in the workspace. Opening a `.vfx` that matches an entity's `VfxPath` reattaches the preview to the first matching entity.

`VfxPath` is a canonical `project://` reference serialized/deserialized by `SceneSerializer`, copied when entities are cloned, and validated by scene preflight: the referenced asset must parse as a valid `.vfx` document and every texture reference in it must resolve to an existing project file. The **Add Entity** menu offers a starter `env_vfx` entity.

Engine-owned `SceneVfxPlayback` instantiates one `Flux::Instance` per entity with a `VfxPath`, sharing compiled effects by canonical path in a renderer-independent runtime with its own `Flux::Runtime`. All attached entities simulate and submit billboards in Editor, Playing and Paused states; entering Play restarts scene instances, Paused freezes them, and entity movement updates their translation before gather. Textured materials are bound through `IRenderer`, and equivalent active billboard materials share ref-counted renderer handles so repeated entities do not exhaust material slots. Renderers consume scene effects through the public `SceneBillboardSource` hook on `ProjectFrame`; optional editor coordination hooks default to no-ops for custom sources. Invalid scene instances retry during playback sync when renderer resources or material slots become available. Deleted entities are pruned safely, and scene/project changes and shutdown release all instances and material references before renderer teardown. Saving or reloading an effect in the Flux workspace queues a reload for matching scene playback instances. While the editor workspace is visibly rendering its attached preview, scene playback skips that entity to avoid duplicate billboards; disabling the workspace viewport preview yields the entity back to scene playback, and workspace controls affect only its own preview instance.

Attachment uses entity translation because Flux instance transforms are translation-only; world-space effects keep their authored coordinates. Scene drag/drop, per-entity rotation/scale, per-entity parameter overrides, automatic external file watching, and WebGPU billboard submission for scene effects remain future work.

The authoring and compiled layers remain deliberately separate so those additions do not replace Flux simulation or renderer ownership:

- Future scene integration extends the stored `.vfx` path with optional instance transform/parameter overrides, never runtime handles.
- Curve/gradient editors can replace uniform color/size arrays with versioned curve data; node graphs or GPU simulation can add versioned modules/backends without changing the separation: authoring data -> compiled runtime definition -> instance -> renderer-owned buffers.
- Live preview metrics should distinguish CPU simulation/extraction/renderer preparation from GPU timings; the workspace preview has not added GPU timestamps.

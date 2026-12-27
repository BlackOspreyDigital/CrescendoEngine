# Native billboards

Native project sessions can submit camera-facing sprites with `<crescendo/Billboard.hpp>` and `ProjectSession::GatherBillboards(BillboardSink&) const`. This is opt-in: Flux simulates particles on the CPU but does not draw automatically. Advance an automatic effect through Engine Play or a manual effect through `Flux::Runtime::Tick`; use `Flux::Runtime::Extract` and convert only the `written` records. Keep extraction and submission arrays in the session and reuse them across frames.

`Billboard::center` is in double-precision world coordinates. For a world cell or distant origin, keep Flux's float particle coordinates local and add the double-precision origin when making each billboard. Size is **full** width and height in world meters, roll is in radians around the camera-facing normal, and tint is linear HDR RGB with alpha controlling additive contribution. The renderer expands each quad in camera space. `Billboard::material` defaults to `0`, the procedural soft ellipse, which requires no textures or meshes.

The sink copies during `Submit`; do not retain it beyond the gather callback. All submissions share one frame budget of 8,192 accepted sprites. Invalid entries do not consume capacity; later valid entries beyond the budget are dropped in submission order. The renderer issues one instanced draw per distinct material handle among accepted sprites, including `0` if used. An empty accepted set draws nothing. Play and Pause can gather sprites; don't advance simulation in the callback, so Pause can draw the last state without advancing it.

## Textured materials and atlases

Use the project session's `IRenderer` on the main/render thread before draw recording, outside `GatherBillboards`. In `Initialize`, register the texture and store its handle:

```cpp
Crescendo::BillboardMaterialDesc desc;
desc.texture.path = "textures/glow.png"; // A file relative to the project root.
desc.texture.role = Crescendo::MaterialTextureRole::Color;
desc.emissiveIntensity = 1.6f;
const auto result = context.renderer.RegisterBillboardMaterial(desc);
if (!result) {
    std::cerr << result.error << '\n';
    return false;
}
glowMaterial_ = result.id; // Store in the session; assign to Billboard::material when gathering.
```

`BillboardMaterialDesc::texture` is a `ProjectTextureConfig`. The path must identify an existing project texture. `Color` decodes sRGB color; `Data` samples linear data; `Normal` is not supported here. `emissiveIntensity` is finite and nonnegative and defaults to `1`. For textured sprites the sampled RGB is multiplied by the linear HDR tint and emissive intensity; the sampled alpha multiplies the clamped tint alpha. Use straight-alpha textures.

- `RegisterBillboardMaterial(desc)` creates a new handle, even for matching descriptors. Up to 64 textured handles can be live at once, in addition to procedural handle `0`. Handles are not deduplicated or reference-counted; reuse a handle for sprites that share a material.
- `UpdateBillboardMaterial(id, desc)` keeps the handle and changes the texture and/or intensity for subsequent draws. Register and update both return `BillboardMaterialResult`; check it for success and read `error` on failure. A failed update keeps the old binding.
- `ReleaseBillboardMaterial(id)` invalidates the handle; call it when no longer needed, for example from session shutdown. It returns `false` for unknown handles and for `0`. Submitting an unknown or released handle makes that sprite invalid; it does not fall back to a procedural sprite.
- Handles are project-scoped. The project texture bank reuses backing images by canonical path and role, and keeps old images after update or release until normal project reset. Use a new path to load changed image bytes during the same project lifetime; overwriting a file at a cached path does not reload it.

`Billboard::uvRect` defaults to `{0, 0, 1, 1}`, the full texture. It is `{uMin, vMin, uMax, vMax}` with a **top-left origin**, endpoints in `[0, 1]`, and a positive extent in both axes. For a region with pixel bounds `(x0, y0)` to `(x1, y1)` in a `width × height` texture, use `{x0/width, y0/height, x1/width, y1/height}` (float division). To select flipbook frames, change the UV rectangle per sprite while keeping the same material handle. Multiple tiles of the same atlas can therefore share one draw. The sampler filters the whole texture, not each rectangle independently. Keep the sampled rectangle inside its tile, leave padding between neighboring sampled regions, and allow for wider filtering at smaller sizes.

[`.vfx` assets](vfx-assets.md) can carry billboard material definitions and atlas frames; the generic asset host loads them through the public SDK and binds materials before gathering.

## Compositing limits

These are **late additive** sprites, drawn with a depth test against the scene's existing depth but without writing depth. Opaque objects in front of a sprite occlude it. The billboard pass runs after the normal transparency/refraction/water draws and before HDR bloom and tonemapping. It does not depth-sort or interleave with ordinary transparency and is not present in earlier refraction snapshots or screen-space reflections. Overlapping billboards add light; they do not make opaque silhouettes, erase earlier color, cast shadows, receive lighting, or create a volumetric fog effect.

## Installed SDK validation

Build and install a native SDK first (see [SDK distribution](SDK_DISTRIBUTION.md)). From the repository root, set `sdk_prefix` to the absolute installed SDK prefix. The same commands work against a relocated copy of that prefix. These examples use single-config builds; choose the installed configuration for `CMAKE_BUILD_TYPE`.

```sh
fixture="$PWD/tests/fixtures/flux_billboard_host"
host_build="$PWD/build/flux-billboard-host"
cmake -S "$fixture" -B "$host_build" \
  -DCMAKE_PREFIX_PATH="$sdk_prefix" -DCMAKE_BUILD_TYPE=Release
cmake --build "$host_build" --target FluxBillboardHost
host="$host_build/runtime/FluxBillboardHost"

"$host" --dry-run --count 0
"$host" --dry-run --count 257 --translate --animate
"$host" --dry-run --count 8193
"$host" --dry-run --count 2 --materials atlas --frame 1
"$host" --dry-run --count 13 --materials mixed --frame 3 --animate
```

Dry runs start CPU Flux, extract into the real session buffers, convert and submit to a capture sink, then check counts, marker properties, and material handles and UV rectangles. They use test handle values before SDL/Vulkan initialization; they do not register or sample textures. The over-capacity case confirms that the CPU producer does not truncate the batch; it does **not** test the renderer's rejection or draw behavior. `ctest --test-dir <native-sdk-build-dir> -R '^crescendo_installed_sdk_test$' --output-on-failure` exercises these cases with a relocated SDK, including checks for both staged billboard shaders and the copied fixture textures.

## Visual checks and screenshots

Use a Vulkan-capable desktop/display and launch the staged host with the fixture's scene. The default setup freezes a seeded burst at its initial state so shots can be compared between launches. In the procedural and single-texture presets, the wide orange marker is behind the optional panel and the smaller cyan marker is in front. `--count` includes both markers and any blue particles, in that order. `--count 1` isolates the orange marker and `--count 2` shows both markers without the cloud. Counts from zero through 16,384 are supported.

```sh
run_fixture() { "$host" -project "$fixture" -game "$fixture/scene.json" "$@"; }
run_fixture --count 2                                      # baseline
run_fixture --count 2 --occluder                           # panel masks part of orange, not cyan
run_fixture --count 2 --translate                          # compare with baseline at a distant world origin
run_fixture --count 2 --occluder --yaw 25 --pitch 15 --camera-roll 30
run_fixture --count 2 --no-sprite-roll                     # compare sprite roll against baseline
run_fixture --count 1 --low-radiance                       # weaker source for comparison with --count 1
run_fixture --count 1 --sprite-roll 90                    # change marker roll without moving the camera
```

For the orbit/roll comparison, look for sprites retaining their camera-facing proportions and screen-relative roll as the panel changes perspective and tilt. `--translate` moves the camera and the burst by the same `(1e9, -1e9, 1e9)` meters; the billboard placement should match the untranslated shot. `--low-radiance` reduces RGB; it is **not** a postprocessing toggle. To isolate bloom, launch without `-game` (keep `-project "$fixture"`), enter Play, and compare the same frozen scene at the default and zero **Bloom Strength** under **Inspector → Post Processing**.

`--materials` selects `procedural` (default), `glow`, `spark`, `smoke`, `star`, `atlas`, or `mixed`. These textures are original fixture images under `textures/`. Mixed mode lays out up to five square textured swatches in a row; the sixth particle is a procedural swatch below them. Higher counts add the seeded cloud, cycling through all six materials.

```sh
run_fixture --count 2 --materials glow --no-sprite-roll                # both sprites share one texture
run_fixture --count 2 --materials glow --no-sprite-roll --occluder     # only the rear sprite is masked
run_fixture --count 6 --materials mixed --no-sprite-roll                # five textures + procedural
run_fixture --count 2 --materials atlas --no-sprite-roll --frame 0     # ring (top left)
run_fixture --count 2 --materials atlas --no-sprite-roll --frame 1     # diagonal dots (top right)
run_fixture --count 2 --materials atlas --no-sprite-roll --frame 2     # right-facing chevron (bottom left)
run_fixture --count 2 --materials atlas --no-sprite-roll --frame 3     # plus (bottom right)
```

In mixed mode, look for the glow, diagonal spark, smoke wisps, five-point star, and atlas frame left to right. The smoke should brighten the background, not cover it. In the single-atlas comparisons, both sprites should show only the selected shape, stay in the same positions, and have no visible slice of a neighboring frame. `--frame` also changes the atlas swatch in mixed mode. Repeat the mixed shot with `--translate` to check distant-origin placement with textures.

Capture the same 960×540 window at each setting, keeping the frozen default (no `--animate`) and waiting for the first rendered frame. A normal desktop screenshot tool can capture the window. For example, on X11 with `xdotool` and ImageMagick, run this in another terminal while the one fixture window is visible:

```sh
window=$(xdotool search --onlyvisible --name '^Flux Billboard Validation$' | head -n1)
import -window "$window" billboards-baseline.png
```

For load measurements, use `--animate` to run one 120 Hz simulation tick per rendered frame (a fixed workload, not a wall-clock playback speed) and try `--count 0`, `--count 1024`, `--count 8192`, and `--count 8193`. The host logs initialization separately and reports CPU simulation and CPU extraction/conversion for the first sample and in subsequent 120-sample averages. The native renderer's `GetBillboardStats()` separately reports submitted/accepted/invalid/overflow entries, draw calls, uploaded bytes (56 per accepted sprite), and CPU renderer preparation time (validation, packing, grouping, buffer writes and flushing, not project extraction/simulation or GPU time). With 8,193 valid sprites, expect 8,192 accepted, one overflow, and one draw in a single-material run versus six draws in mixed mode. CPU-only dry runs do not exercise those renderer counters.

### Reference CPU measurements

With 8,192 accepted sprites in the native Linux Release lifecycle fixture, these are single-frame renderer samples, not a material-count scaling benchmark:

| Used material handles | Draws | Uploaded bytes | Renderer CPU preparation |
| ---: | ---: | ---: | ---: |
| 1 | 1 | 458,752 | 103 µs |
| 2 | 2 | 458,752 | 107 µs |
| 5 | 5 | 458,752 | 100 µs |

In a separate installed/relocated SDK host run at 8,192 sprites, a 120-frame average measured about 83 µs CPU simulation and 54 µs extraction/conversion for **glow**, versus 91 µs and 62 µs for **mixed**. None of these measurements is GPU time.

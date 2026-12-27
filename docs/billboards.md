# Native billboards

Native project sessions can submit camera-facing sprites with `<crescendo/Billboard.hpp>` and `ProjectSession::GatherBillboards(BillboardSink&) const`. This is opt-in: Flux simulates particles on the CPU but does not draw automatically. Advance an automatic effect through Engine Play or a manual effect through `Flux::Runtime::Tick`; use `Flux::Runtime::Extract` and convert only the `written` records. Keep extraction and submission arrays in the session and reuse them across frames.

`Billboard::center` is in double-precision world coordinates. For a world cell or distant origin, keep Flux's float particle coordinates local and add the double-precision origin when making each billboard. Size is **full** width and height in world meters, roll is in radians around the camera-facing normal, and tint is linear HDR RGB with alpha controlling additive contribution. The renderer expands each quad in camera space and shades a soft ellipse procedurally; no per-particle textures or meshes are required.

The sink copies during `Submit`; do not retain it beyond the gather callback. All submissions share one frame budget of 8,192 accepted sprites. Invalid entries do not consume capacity; later valid entries beyond the budget are dropped in submission order. An empty accepted set draws nothing; a nonempty set uses one instanced draw. Play and Pause can gather sprites; don't advance simulation in the callback, so Pause can draw the last state without advancing it.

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
```

Dry runs start CPU Flux, extract into the real session buffers, convert and submit to a capture sink, then check the resulting count and marker properties. They run before SDL/Vulkan initialization. The over-capacity case confirms that the CPU producer does not truncate the batch; it does **not** test the renderer's rejection or draw behavior. `ctest --test-dir <native-sdk-build-dir> -R '^crescendo_installed_sdk_test$' --output-on-failure` exercises these cases with a relocated SDK, including a check for both staged billboard shaders.

## Visual checks and screenshots

Use a Vulkan-capable desktop/display and launch the staged host with the fixture's scene. The default setup freezes a seeded burst at its initial state so shots can be compared between launches. The wide orange marker is behind the optional panel; the smaller cyan marker is in front. `--count` includes both markers and any blue particles, in that order. `--count 1` isolates the orange marker and `--count 2` shows both markers without the cloud. Counts from zero through 16,384 are supported.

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

Capture the same 960×540 window at each setting, keeping the frozen default (no `--animate`) and waiting for the first rendered frame. A normal desktop screenshot tool can capture the window. For example, on X11 with `xdotool` and ImageMagick, run this in another terminal while the one fixture window is visible:

```sh
window=$(xdotool search --onlyvisible --name '^Flux Billboard Validation$' | head -n1)
import -window "$window" billboards-baseline.png
```

For load measurements, use `--animate` to run one 120 Hz simulation tick per rendered frame (a fixed workload, not a wall-clock playback speed) and try `--count 0`, `--count 1024`, `--count 8192`, and `--count 8193`. The host logs initialization separately and reports CPU simulation and CPU extraction/conversion for the first sample and in subsequent 120-sample averages. The native renderer's `GetBillboardStats()` separately reports submitted/accepted/invalid/overflow entries, draw calls, uploaded bytes and CPU renderer preparation time (validation, packing and flushing, not project extraction/simulation or GPU time). With 8,193 valid sprites, expect 8,192 accepted, one overflow, and one draw. CPU-only dry runs do not exercise those renderer counters.

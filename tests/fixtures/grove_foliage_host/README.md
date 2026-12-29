# Grove foliage validation host

This standalone native host exercises ordinary glTF `MASK` materials in the SDL2/Vulkan renderer. It uses no billboards, custom shaders or legacy instanced foliage.

## Build and run

With a native Crescendo SDK installed, set `sdk_prefix` to its absolute prefix and run from the repository root. Choose the installed SDK's build configuration.

```sh
fixture="$PWD/tests/fixtures/grove_foliage_host"
build="$PWD/build/grove-foliage-host"
cmake -S "$fixture" -B "$build" \
  -DCMAKE_PREFIX_PATH="$sdk_prefix" -DCMAKE_BUILD_TYPE=Release
cmake --build "$build" --target GroveFoliageHost
host="$build/runtime/GroveFoliageHost"
project="$build/project"

"$host" -project "$project" --view front
"$host" -project "$project" --view back --frames 12
```

With a multi-config generator, use `--config Release` (or the matching configuration) and find the executable under `runtime/Release/`. The build uses Python 3.8+ and the standard library to generate a loose project under `$build/project`. Copy that directory as a unit to run it elsewhere. To regenerate just the project independently, run `python3 "$fixture/generate_project.py" /absolute/path/to/output`. The host does not generate or edit source-project assets at runtime.

`--view front|back|mid|far` defaults to `front`. The camera and trees are stationary. Omit `--frames` for screenshots or interactive window resizing; press Escape or close the window to exit. `--frames N` requests normal shutdown from the Nth runtime viewport frame, useful for finite smoke and automated captures. The session logs one `ready` line on its fourth viewport frame and logs its shutdown.

## What to look for

- **Front:** the central fixed card overlaps an opaque amber panel. The panel should show through the frond's gaps without showing through opaque leaves. Look for perforated canopy shadows beside the trunks on the pale ground; the gaps should let sunlight through.
- **Back:** the center tree is viewed from the other side. The fixed cards should not disappear or turn to face the camera. The panel is now in front of part of the fixed card; inspect the exposed part and the rest of the upper canopy for rear-face lighting.
- **Mid / far:** use these to compare whether the foliage thins out or becomes a solid slab as the same cutout texture minifies. At far distance, fine veins and pinholes need not remain resolved.

The portable `assets/grove.gltf` contains two glTF meshes with four primitives total: tree wood, tree leaves, ground, and witness. Nine woody sections are grouped in one tree primitive; nine cards (three fixed plus three crossed pairs) are grouped in the other. Three placements share both tree primitives, for 27 cards and six tree drawables, plus two stage drawables. There are four unique native mesh handles for eight scene drawables (five opaque, three masked) before per-view culling and separate shadow passes. The original 512² RGBA PNG has large transparent gaps, holes, thin stems and sub-leaf detail; the leaf material uses `alphaCutoff: 0.55` and `doubleSided: true`.

## Screenshots and resizing

On a Vulkan-capable X11 desktop, launch a view without a frame limit and wait for `ready`. With one fixture window open, use its exact title **Grove Foliage Validation** (initial size 1280×720) to capture or resize it:

```sh
window=$(xdotool search --onlyvisible --name '^Grove Foliage Validation$' | head -n 1)
import -window "$window" grove-front.png
xdotool windowsize "$window" 1024 576
```

Alternatively, if the LunarG Vulkan screenshot layer is installed, use its frame trigger and save each view in a separate working directory:

```sh
mkdir -p "$build/captures/front"
(cd "$build/captures/front" && \
  VK_INSTANCE_LAYERS=VK_LAYER_LUNARG_screenshot VK_SCREENSHOT_FRAMES=8 \
  "$host" -project "$project" --view front --frames 12)
```

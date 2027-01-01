# Grove Phase 13E validation — planetary tangent wind and impostor orientation

Date: 2027-01-01. Repository: Crescendo. Phase 13E makes the Grove wind and
impostor vertex shaders respect arbitrary planet-local placement orientation
instead of assuming world-Z up and world-XY yaw.

## 1. Implemented pieces

### Planet-tangent Grove wind

`src/shaders/grove_wind.glsl` now derives the placement up axis from the
instance model's local +Z axis, projects the global world-space wind direction
into that placement's tangent plane, and only then converts the direction to
local space for trunk bend, branch sway and flutter. Wind parallel to the
surface normal produces zero bend. Legacy Z-up placements produce the same
local wind direction as before.

`include/crescendo/PlanetGrove.hpp` and `src/scene/PlanetGrove.cpp` expose the
matching CPU contract:

```cpp
glm::vec3 PlanetGroveTangentWind(const glm::vec3& up,
                                 const glm::vec3& worldWindDirection);
```

It normalizes the projected direction, returns zero for degenerate wind or
wind parallel to the normal, and treats invalid/near-zero `up` as legacy Z-up.
The helper is covered by the installed SDK probe.

### Placement-local impostor orientation

`src/shaders/grove_impostor.vert` now transforms the camera direction into
the instance model's local basis before selecting the baked azimuth view. This
replaces the previous world-XY yaw calculation tied to `model[0]`.

Billboard construction now uses the placement's world-space local +Z as its
up axis and builds the horizontal axis with `cross(placementUp, toCam)`. The
degenerate overhead-camera case falls back to the placement's local +X axis.
Fragment normal, tangent and bitangent outputs use the same oriented frame.
Legacy Z-up placements keep the previous view selection and billboard axes.

## 2. Automated validation

`tests/planet_grove_test.cpp` adds `CheckPlanetTangentWind` coverage:

- legacy Z-up wind direction is unchanged;
- a tilted surface normal projects wind into the tangent plane, stays unit
  length and stays perpendicular to the normal;
- wind parallel/anti-parallel to the surface normal returns zero;
- degenerate up falls back to Z-up and zero wind is rejected.

`tests/installed_sdk_test.cmake` compiles and runs the installed public
`PlanetGroveTangentWind` declaration and checks the legacy Z-up result.

All runtime shaders were regenerated with `SpectraResources` / `glslc`,
including `grove.vert.spv`, `grove_shadow.vert.spv` and
`grove_impostor.vert.spv`.

## 3. Full validation

### Debug

Command: `cmake --build build -j$(nproc) && ctest --test-dir build --output-on-failure`

Result: **37/37 tests passed**, including `crescendo_planet_grove_test`,
`crescendo_grove_render_test`, `crescendo_grove_hiz_parity_test`,
`crescendo_planet_preview_test` and the installed SDK test.

The Grove render test was also run directly with
`VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` and completed without
validation errors.

### Release

Command:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DCRESCENDO_BUILD_GPU_TESTS=OFF
cmake --build build-release -j$(nproc)
ctest --test-dir build-release --output-on-failure
```

Result: **30/30 tests passed**, including the installed SDK test.

### Notes

- The existing Grove render fixture uses legacy Z-up placements; the
  orientation-aware impostor path was compiled and validated through the
  shader build and existing renderer regression suite, but there is no
  dedicated planet-impostor screenshot fixture yet.
- `git diff --check` was run after final documentation edits.
- Phase 13E changes are intentionally left uncommitted for review.

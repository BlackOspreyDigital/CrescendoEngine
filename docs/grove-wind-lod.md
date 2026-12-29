# Grove wind and LOD crossfades (Phase 4)

Phase 4 adds two renderer features on top of [Grove placements and scatter](grove-scatter.md): a procedural vertex-shader wind model driven by an explicit authored weight stream, and cutoff-compatible dither crossfades between adjacent LOD tiers. Both features are implemented in the native instanced Grove path and keep the existing static collision capsules at their authored rest pose.

## Wind weight authoring

Grove consumes an explicit scalar glTF point attribute named `_GROVE_WIND`:

- Values are in `[0, 1]`: `0` keeps a vertex rigid (roots, branch insertions, card stems), `1` permits the maximum bend/flutter.
- The importer accepts `SCALAR` float or normalized unsigned byte/short accessors. Missing `_GROVE_WIND` means weight `0` for every vertex; a missing attribute does not make the asset invalid.
- Do not pack wind into `COLOR_0.a` or RGB. `COLOR_0.a` remains material alpha coverage and participates in masked color/shadow tests. `_GROVE_WIND` is independent of visual color and opacity.
- In Blender, keep a dedicated point scalar attribute (for example `grove_wind`) in the `.blend` master and export it as the custom glTF attribute `_GROVE_WIND` (or write the accessor in an authored `.gltf`/`.glb`). Blender exporter versions differ in custom attribute export support; verify the exported glTF accessor and keep `COLOR_0` white with alpha `1`.
- The prepared LOD cache records the highest weight in each tier (`PreparedLod::maxWindWeight`). Scenes with zero-weight assets remain rigid and keep their exact prepared bounds.

Texture alpha, masking and cutout shadow behavior are unchanged.

## Wind controls

`VegetationSettings::wind` (`Grove::WindSettings`) controls the whole scene layer:

```json
"Vegetation": {
  "SchemaVersion": 1,
  "Wind": {
    "Enabled": true,
    "Direction": [1.0, 0.35],
    "Strength": 0.08,
    "GustStrength": 0.05,
    "Frequency": 0.45,
    "FlutterFrequency": 2.5,
    "FlutterAmplitude": 0.06
  }
}
```

- `Direction` is a world-XY vector, normalized in the shader.
- `Strength` and `GustStrength` are maximum local bend angles in radians; `Strength + GustStrength` must be at most `1.4` radians.
- `Frequency` controls the low-frequency wind/gust cycle (Hz), `FlutterFrequency` controls high-frequency foliage motion (Hz), and `FlutterAmplitude` is local-space flutter displacement in meters at weight `1`.
- `Enabled` defaults to `true`. Wind is opt-in by data: assets without `_GROVE_WIND` receive no displacement.
- `WindPhase` on a placement is an additive phase offset in radians. Generated scatter placements receive deterministic phases from their recipe/cell/candidate hashes; manual placements also get a stable phase derived from placement ID, plus `WindPhase`.

The native renderer passes wind controls through the scene global uniform and time through the existing elapsed-time value. The shared `grove_wind.glsl` routine is used by both `grove.vert` and `grove_shadow.vert`:

1. Convert the world wind direction into tree-local space using the instance model.
2. Rotate weighted vertices around the horizontal axis perpendicular to local wind using a steady bend angle plus a low-frequency gust wave.
3. Add high-frequency local flutter along wind and perpendicular directions.
4. Apply the same bend/flutter frame to the normal, tangent and bitangent so lighting follows the deformed surface.
5. Use the same deformed position in the color and shadow vertex stages; opaque/cutout shadows therefore match the visible canopy.

Culling bounds expand conservatively in `Vegetation::ComputePlacementBounds` using the prepared maximum weight, bend angle, flutter amplitude and placement scale. Authored placement positions, scatter sampling and static trunk collision capsules stay at the rest pose. Wind does not change collision shape or collision lifetime.

`Vegetation::SetWindSettings` validates and updates the scene controls; direct changes to `settings.wind` are also detected by the next selection and bounds rebuild. The Spectra Grove window exposes the controls under **Wind & LOD Crossfade** and lets manual placements set `WindPhase`.

## LOD dither crossfade

`CullSettings::crossfadeMeters` (scene JSON `CrossfadeMeters`, default `0`) is the total width in meters of a transition band centered on each ascending LOD boundary. `0` keeps the Phase 2 hard tier selection.

When a placement falls inside a transition band:

- `Selection` returns one `InstanceRef` per placement with `lod` (lower tier), `lodNext` (higher tier) and `lodBlend` in `(0, 1)` representing the higher-tier weight.
- Hysteresis still updates the selected state for off-band reporting, while the in-band pair makes the visual handoff continuous. Keep `crossfadeMeters` at least twice `hysteresisMeters` if the intended traversal crosses both thresholds without a visible tier snap.
- The renderer expands each transitioning placement into two instance entries: the lower tier with positive fade `1 - lodBlend`, and the next tier with negative fade `-lodBlend`. Negative fade selects the complementary dither phase.
- `grove.frag` (for both `Opaque` and `MASK` stock materials) and `grove_shadow_mask.frag` use a fixed 4×4 Bayer threshold in screen/shadow-map space. Discard happens before shading/coverage; the two complementary tiers partition the surviving pixels. Cutout alpha tests remain active for masked materials, so crossfade never introduces additive transparency or bypasses depth writes.
- The same pair is used for shadow candidates; both tiers are drawn into the shadow map with the same fade signs. The existing shadow depth policy and cutout alpha tests remain in force.

`CullStats` records `visibleCrossfade` and `shadowCrossfade` counts; `RenderStats` exposes the counts, `windEnabled`, and the instance upload bytes. Crossfade increases GPU instance entries and draw groups only while a placement is actually in a transition band. `maxVisibleInstances` and `maxShadowInstances` still budget unique placements; the native 16,384-entry upload buffer guards the expanded pair entries.

## Spectra authoring workflow

Open `Window → Grove Vegetation` in Spectra:

- **Manual Placements**: set `Wind Phase (rad)` along with species, variant, ID, yaw and scale before placing at a terrain camera-ray hit. Manual add/remove remains undoable through editor history and resyncs collision.
- **Wind & LOD Crossfade**: edit wind direction, steady/gust bend, gust and flutter frequencies, flutter amplitude, enable state and crossfade width. Wind changes rebuild conservative culling bounds without restarting physics; crossfade width previews immediately on the next frame.
- **Collision & Stats**: inspect collision body count, scatter statistics and renderer wind/crossfade/culling/upload statistics. Existing `Rebuild Dirty` / `Rebuild All` controls continue to control scatter baking.

Scene Save writes the wind object, `CrossfadeMeters` and manual `WindPhase` values. Scatter recipes are saved as authored inputs and deterministically regenerate their wind phases on load.

## Validation

The native Phase 4 regressions cover:

- `crescendo_grove_vegetation_test`: crossfade pair/blend selection, crossfade statistics, wind-expanded conservative bounds with unchanged rest placement, invalid wind rejection and wind-weight content hashing.
- `crescendo_grove_render_test`: fixture `_GROVE_WIND` loading into prepared geometry, wind-active renderer stats, complementary LOD crossfade batches in color and shadow passes, existing culling/LOD/MSAA/serialization/collision checks.
- `crescendo_grove_collision_test`: static trunk collision remains rest-pose capsule behavior independent of render tier; placement/update/clear lifecycle unchanged.
- Full native Debug and Release suites plus Vulkan validation in the isolated build.

Limits: wind is a procedural vertex displacement, not a physical tree simulation; there is no per-branch/card physics and no WebGPU wind implementation in this phase. Crossfade bands that overlap multiple closely spaced boundaries choose the nearest boundary and should be tuned against authored tier spacing. The Foliage legacy batch path and ordinary imported meshes are unchanged. Offline impostors and streamed scatter cells are covered by [Phase 5](grove-impostors-streaming.md).

Final validation in the isolated native build: **23/23 Debug tests** and **23/23 Release tests** passed, including the installed SDK check, Phase 4 CPU/GPU regressions, editor UI validation and lifecycle/MSAA/resource tests. Debug Vulkan synchronization validation reported no errors or hazards. Offline impostors and resident forest-cell streaming are documented in [Grove impostors and streaming](grove-impostors-streaming.md).

## Phase 7 wind and LOD refinements

- **Spatial gusts:** `grove_wind.glsl` evaluates a three-octave spatial gust field from the tree's world XY origin. Wavelengths are roughly 45-110 m so adjacent trees share coherent gust fronts while each placement's authored `windPhase` (radians) plus stable ID hash preserves per-instance variation.
- **Species stiffness and anchored motion:** instance wind data `.y` carries `PreparedSpecies::windStiffness` (default `1.0`, optional `.tree` field `wind_stiffness` in `[0.25, 2.0]`). Higher stiffness reduces bend and flutter. A vertical anchor ramp suppresses deformation near the root so trunk bases stay planted.
- **Trunk, branch and leaf layers:** the shared vertex function applies trunk bend, a secondary branch sway derived from higher wind weights, and high-frequency local flutter. Both `grove.vert` and `grove_shadow.vert` call the same function with the same instance data, keeping color/shadow deformation, normals/frames and wind-expanded bounds consistent. Wind remains procedural, with no branch physics or WebGPU wind path.
- **Screen-space LOD:** `CullSettings::screenSpaceLod` (scene JSON `ScreenSpaceLOD`) scales LOD decision distance by `screenSpaceReferenceHeight / placementBoundsHeight` (`ScreenSpaceReferenceHeight`, default `5 m`). Larger/taller trees retain nearer tiers longer without replacing authored distance boundaries; default off preserves existing distance semantics.
- **Impostor transition hysteresis:** `CullSettings::impostorHysteresisMeters` (scene JSON `ImpostorHysteresisMeters`, default `2 m`) holds the previous geometric/impostor choice around `ImpostorDistance`. `CullState` tracks the per-placement choice alongside LOD hysteresis.
- **Impostor lighting:** billboard vertex normals now blend the camera-facing normal with an upward bias instead of using pure view-facing normals, reducing lighting discontinuity against geometric canopies. Impostors remain discrete-azimuth and shadowless.
- Editor controls expose predictive lookahead, screen-space LOD/reference height and impostor hysteresis; the serialized scene schema validates the new fields.

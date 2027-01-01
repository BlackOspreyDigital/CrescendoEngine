# Planet Phase 12G validation — planetary surface materials and atmosphere shading

Date: 2027-01-01. Repository: Crescendo. Phase 12G adds a renderer-facing
planetary surface appearance contract and restores local-centered planetary
lighting/atmosphere terms for streamed chunk draws. The generic material
shader now evaluates deterministic macro terrain materials (regolith, exposed
rock and highland/frost), micro-relief and analytic planet shadow/rim behavior
for planet chunks, while preserving existing authored materials and the static
planet preview path.

## 1. Implemented pieces

### Public surface appearance contract

`include/crescendo/Planet.hpp` adds `PlanetSurfaceAppearance`:

- `lowlandColor`, `rockColor`, `highlandColor`;
- `detailStrength` in `[0, 2]`;
- `atmosphereRimStrength` in `[0, 4]`;
- `roughness` in `[0.04, 1]`;
- `Validate(std::string* error)` finite/range validation.

`VoxelPlanetComponent` embeds `PlanetSurfaceAppearance appearance` and calls
its validation from `VoxelPlanetComponent::Validate`. Planet scene
serialization now writes and optionally reads:
`SurfaceLowlandColor`, `SurfaceRockColor`, `SurfaceHighlandColor`,
`SurfaceDetailStrength`, `AtmosphereRimStrength` and `SurfaceRoughness`.
Schema version remains 2; older records without these optional fields receive
the defaults and remain valid.

### Renderer/shader data path

`EntityData` now has 17 `vec4` fields (the MaterialSphere static assertion was
updated):

- `planetCenter`: xyz planet center camera-relative, w deterministic seed
  phase derived from the planet seed;
- `planetLocal`: xyz chunk-local center in planet-local coordinates, w
  reserved;
- `planetRockColor`: exposed rock palette;
- `planetHighColor`: highland/frost palette.

`RenderingServer::packMaterialData` zeroes the planet fields for ordinary
entities. Planet chunk staging packs:

- lowland color from the component appearance into `albedoTint` (preserving
  the base texture ID);
- rock/highland palettes into the new fields;
- component roughness into `pbrParams.x`;
- atmosphere color (`rayleigh * atmosphereIntensity`) into `volumeColor.rgb`
  (preserving the normal texture ID in `.a`);
- `sphereBounds = (amplitude, detailStrength, rimStrength, baseRadius)`;
- planet center relative to the camera and chunk local center;
- `PLANET_SURFACE` (1024) in `alphaParams.w`, matching
  `surfacePlanet` in `material_surface.glsl`.

`shader.vert` now forwards `fragPlanetLocal = planetLocal.xyz + inPosition`
at output location 12. Material fragment shaders consume it only when the
planet flag is set; Grove, material-studio and other non-planet paths do not
depend on it.

### Planetary surface shading

New `src/shaders/planet_surface.glsl` implements:

- deterministic 3D value-noise/FBM in planet-local coordinates, seeded from
  the planet seed phase;
- altitude normalization from `sphereBounds.x/w` and slope from the radial
  frame direction;
- lowland/rock/highland blending with broad/mid/fine noise variation;
- projected local-space micro-relief normal perturbation rotated by the chunk
  frame rotation;
- roughness adjustment from detail/rock weights;
- fail-safe handling of degenerate local/radial positions.

`material_surface.glsl` now:

- evaluates `evaluatePlanetSurface` only for `PLANET_SURFACE` chunks, keeping
  authored/grove/studio material paths unchanged;
- uses `planetCenter` rather than the chunk origin for local-centered
  `analyticPlanetShadow`;
- applies the atmosphere rim using `volumeColor.rgb` with configurable
  `atmosphereRimStrength`;
- keeps the existing static planet preview behavior when the chunk flag is
  absent.

### Fixture and visual evidence

The existing `chunk-render` preview fixture now exercises the planet material
path through streamed `PlanetChunkStreamer` + `RendererPlanetChunkSink` draws.
Captured screenshot:
`docs/images/planet/phase12g/chunk-render.png`.

The fixture remains statically validated for chunk residency, visibility,
shadow draws, resize, missing-frame skip, duplicate release and external
frame overrides, and its rendered output now shows the atmosphere rim and
procedural surface palette.

## 2. Automated validation

- `crescendo_planet_contract_test`: includes non-default appearance
  round-trip through scene serialization, invalid roughness rejection and
  legacy record validation without the new optional fields.
- `tests/installed_sdk_test.cmake`: constructs and validates
  `PlanetSurfaceAppearance` in the installed SDK probe.
- `crescendo_planet_chunk_test`: visibility/frustum/horizon tests continue to
  pass.
- `crescendo_planet_preview_test`: runs the `chunk-render` fixture with the
  new material shader in the visual campaign.
- Vulkan validation run of the streamed `chunk-render` child with
  `VK_LAYER_KHRONOS_validation`: no validation errors reported.
- Debug screenshot run output:

```text
[planet-preview] chunk-stream expected=24 resident=24 pending=0 bytes=2676672
[planet-preview] chunk-render enabled=1 resident=24 visible=17 frustum=0 horizon=7 skipped=0 draws=17 shadows=68 triangles=6528 bytes=2676672
[planet-preview] chunk-resize visible=17 draws=17 shadows=68
[planet-preview] chunk-lifecycle orphanSkipped=1 releasedResident=24
[planet-preview] chunk-external-frame drawDelta=1 releasedOk=1
```

## 3. Full validation

- Full Debug suite: **33/33 passed**, including installed SDK.
- Full Release suite (`CRESCENDO_BUILD_GPU_TESTS=OFF`): **26/26 passed**,
  including installed SDK.
- `git diff --check`: clean.

## 4. Limitations and deferred work

- The surface model is procedural/noise-based and palette-configurable; it
  does not yet sample authored biome masks, height textures or a full
  planetary material graph (biome/data foundations remain Phase 12J).
- Atmosphere rendering is an approximate analytic shadow plus Rayleigh-tinted
  Fresnel rim; full ray-marched transmittance, Mie scattering and sky/atmosphere
  coupling are not yet implemented.
- Chunk draws still use shared procedural mesh storage and one indexed draw per
  visible chunk; dedicated chunk buffers, indirect batching and Hi-Z chunk
  culling remain future work.
- `VoxelPlanetComponent` has no Inspector editing UI for the new appearance
  fields yet; serialization and defaults are wired.
- Static preview planets retain the existing generic preview mesh path; the
  new procedural surface material is enabled on streamed chunk draws.
- Collision/surface-query and planetary gameplay hooks remain Phase 12H;
  Grove/biome integration remains future Phase 12J/13 work.

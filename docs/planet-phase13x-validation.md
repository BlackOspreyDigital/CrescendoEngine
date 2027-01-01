# Planet Phase 13X validation — deterministic climate sampling and biome preview

Date: 2027-01-01. Repository: Crescendo. Phase 13X adds normalized deterministic
temperature and moisture sampling to the planet biome contract and exposes a
live biome sample preview in the Spectra planet inspector.

## 1. Implemented pieces

### Climate sampling contract

`PlanetBiomeSample` now carries:

- `temperature` — normalized `[0, 1]`, driven by planet-local latitude and
  terrain altitude;
- `moisture` — normalized `[0, 1]`, driven by lowland weight, latitude, rock
  suppression and deterministic seed/location noise.

`SamplePlanetBiome` computes both values from the same surface direction, seed,
terrain altitude and biome weights used by the existing three-layer surface
sampler, so climate values are deterministic and revision-stable without
changing the Grove surface layer names or weights.

### Inspector preview

- `VoxelPlanetComponent` has a runtime-only `biomePreviewDirection` field.
- `DrawPlanetSurfaceAndBiomeInspector` adds a `Biome Sample Preview` section:
  - editable preview direction;
  - sampled lowland/rock/highland weights;
  - temperature, moisture and dominant biome kind;
  - invalid-sample diagnostic.
- Existing final-widget ordering for the headless slider interaction test is
  preserved.

## 2. Automated validation

- `tests/planet_biome_test.cpp`:
  - climate fields are finite and within `[0, 1]`;
  - sampling is deterministic for weights, temperature and moisture;
  - equatorial samples are warmer than polar samples;
  - existing biome weight, seed, surface and authored-asset tests continue to
    pass.
- `tests/editor_ui_validation_test.cpp`: headless planet inspector renders the
  new preview controls while preserving biome slider interaction.
- `tests/installed_sdk_test.cmake`: public `SamplePlanetBiome` climate fields
  are compiled and range-checked in the installed SDK probe.

## 3. Full validation

### Debug

Command: `cmake --build build -j$(nproc) && ctest --test-dir build --output-on-failure`

Result: **37/37 tests passed**, including GPU/integration tests and installed
SDK test.

### Release

Command:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DCRESCENDO_BUILD_GPU_TESTS=OFF
cmake --build build-release -j$(nproc)
ctest --test-dir build-release --output-on-failure
```

Result: **30/30 tests passed**, including the installed SDK test.

### Notes

- Phase 13X changes are intentionally left uncommitted for review.

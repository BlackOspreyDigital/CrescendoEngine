# Planet Phase 13H validation — EditorUI surface and biome authoring

Date: 2027-01-01. Repository: Crescendo. Phase 13H exposes the persisted planet
surface appearance and authored biome controls in the Spectra planet inspector,
with validation-safe widget ranges and headless interaction coverage.

## 1. Implemented pieces

### Shared inspector helper

`src/servers/interface/EditorInspectors.hpp` and `EditorInspectors.cpp` add
`DrawPlanetSurfaceAndBiomeInspector(VoxelPlanetComponent&)`, drawing:

- **Planet Surface Appearance**: lowland/rock/highland colors (clamped
  non-negative), detail strength, atmosphere rim strength, surface roughness,
  and a **Reset Surface & Biome Defaults** button;
- **Planet Biome Layers**: rock slope start/end, rock noise influence, rock
  highland reduction, highland altitude start/end, and highland noise
  influence, all using always-clamped sliders with start/end ordering clamped
  to keep `PlanetBiomeSettings::Validate()` satisfied.

The last widget is intentionally stable for headless inspector interaction
tests.

### Spectra planet inspector

`src/servers/interface/EditorUI.cpp` invokes the helper from the selected
planet entity's **Voxel Planet & Atmosphere** section, so surface appearance
and biome changes are authored live and persisted by the Phase 13G schema v3
planet serializer.

## 2. Automated validation

`tests/editor_ui_validation_test.cpp` adds headless ImGui validation:

- renders the planet surface/biome inspector and confirms draw output exists;
- drags the final highland noise influence slider and confirms the authored
  value changes;
- validates the resulting `VoxelPlanetComponent` settings so UI clamping
  cannot leave an invalid planet definition.

Existing editor lifecycle, inspector, project loading, VFX, MSAA and shutdown
checks continue to pass.

## 3. Full validation

### Debug

Command: `cmake --build build -j$(nproc) && ctest --test-dir build --output-on-failure`

Result: **37/37 tests passed**, including `crescendo_editor_ui_validation_test`,
planet tests, all GPU tests and the installed SDK test.

### Release

Command:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DCRESCENDO_BUILD_GPU_TESTS=OFF
cmake --build build-release -j$(nproc)
ctest --test-dir build-release --output-on-failure
```

Result: **30/30 tests passed**, including the installed SDK test.

### Notes

- `crescendo_editor_ui_validation_test` was run directly after the UI changes
  and passed all checks, including the new planet inspector interaction.
- Phase 13H changes are intentionally left uncommitted for review.

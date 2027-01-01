# Planet Phase 13V validation — planetary orbit camera controller and inspector controls

Date: 2027-01-01. Repository: Crescendo. Phase 13V adds a stateful
surface-to-orbit planet camera controller and exposes it in the Spectra planet
inspector so authored planet views can be framed from ground level through
orbit using continuous planet clip planes.

## 1. Implemented pieces

### Public controller

`include/crescendo/PlanetCamera.hpp` / `src/scene/PlanetCamera.cpp` add
`PlanetOrbitController`:

- tracks a validated planet `PlanetDefinition` + `PlanetReferenceFrame`;
- preserves the authored local direction, orbit heading/pitch and altitude when
  the same planet target is refreshed (for example a moving planet);
- `SetCoordinates` sanitizes direction, wraps heading to `[-180, 180]`, clamps
  pitch to `[-89, 89]` and clamps altitude between a low surface minimum and a
  bounded orbit maximum derived from planet radius/amplitude;
- `Orbit(deltaHeading, deltaPitch)` and `Zoom(steps)` provide frame-rate
  independent incremental controls;
- `Resolve` / `Apply` use the existing `ResolvePlanetCameraPose` and
  `ApplyPlanetCameraPose` continuous clip-plane policy;
- `Clear` drops the target and invalidates subsequent resolves.

### Spectra inspector integration

- `DrawPlanetCameraInspector` adds an inspector section with orbit altitude,
  heading and pitch controls, apply/orbit/surface/orbit-view/zoom actions and
  resolved clip-plane readout.
- `EditorUI` owns one `PlanetOrbitController`, updates its target from the
  selected planet definition/reference frame and renders the section inside the
  planet inspector.

## 2. Automated validation

- `tests/planet_camera_test.cpp` adds `CheckPlanetOrbitController`:
  - empty/invalid target rejection;
  - coordinate sanitization, heading wrap and pitch clamp;
  - symmetric zoom in/out and bounded extreme zoom;
  - camera pose application and target refresh coordinate preservation;
  - clear/resolve invalidation.
- `tests/editor_ui_validation_test.cpp`: headless planet inspector renders the
  new camera controls alongside biome, scatter and surface sections.
- `tests/installed_sdk_test.cmake`: compiles/uses `PlanetOrbitController` in the
  installed SDK probe.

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

- Phase 13V changes are intentionally left uncommitted for review.

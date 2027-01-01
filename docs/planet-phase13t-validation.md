# Planet Phase 13T validation — biome authoring, asset identity and validation polish

Date: 2027-01-01. Repository: Crescendo. Phase 13T closes the planet authoring
polish gap: biome assets can be created directly from the inspector with an
explicit asset id, palette values are previewed live, save preserves asset
identity, and scatter streaming settings participate in component validation.

## 1. Implemented pieces

### Public biome asset creation

- `MakePlanetBiomeAsset(id, definition, appearance)` captures current biome and
  surface appearance values into a validated, serializable asset.
- `VoxelPlanetComponent::CreateBiomeAsset(uri, assetId, error)`:
  - rejects empty paths and empty asset ids;
  - validates the captured asset before writing;
  - writes/creates nested project paths through the VFS;
  - canonicalizes and binds the created path, id and content hash.
- `LoadBiomeAsset` and `RefreshBiomeAsset` retain the asset `Id` in a
  runtime-only `biomeAssetId` field.
- `SaveBiomeAsset` preserves the loaded/created asset id instead of deriving a
  new id from the filename.

### EditorUI authoring and validation

- `DrawPlanetBiomeAssetInspector` adds:
  - editable `Biome Asset ID`;
  - `Create Biome Asset` action;
  - live lowland/rock/highland palette swatches;
  - bound path/id/hash diagnostics.
- `VoxelPlanetComponent::Validate` now checks scatter streaming settings when
  scatter is enabled: non-empty recipe, finite non-negative radii with
  `unloadRadius >= loadRadius`, positive cell/instance budgets, worker count in
  `[1, 4]` and pending jobs in `[1, 64]`.

## 2. Automated validation

- `tests/planet_contract_test.cpp`:
  - creating a nested biome asset with a custom id, binding it, loading it in
    another component, and preserving the id across later saves;
  - rejecting an empty asset id without mutating the existing binding;
  - rejecting empty scatter recipe and inverted load/unload radii through
    component validation.
- `tests/editor_ui_validation_test.cpp`: renders the expanded biome asset
  inspector including asset id, create action and palette swatches, and keeps
  existing widget interaction coverage green.
- `tests/installed_sdk_test.cmake`: compiles/uses `MakePlanetBiomeAsset` in the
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

- Phase 13T changes are intentionally left uncommitted for review.

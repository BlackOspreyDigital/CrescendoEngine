# Planet Phase 13O validation — biome asset binding and hot reload

Date: 2027-01-01. Repository: Crescendo. Phase 13O binds authored planet
biome assets to `Voxel::VoxelPlanetComponent`, persists that binding in scene
schema v5 and adds editor/runtime hot reload.

## 1. Implemented pieces

### Component binding and hot reload

`modules/voxel/VoxelPlanetComponent.hpp/.cpp` add:

- `std::string biomeAssetPath` — persisted canonical project-VFS reference;
- `uint64_t biomeAssetHash` — runtime content hash, not serialized;
- `LoadBiomeAsset(uri, error)` — canonicalizes the reference, reads/parses the
  asset, validates it, applies biome settings and surface appearance without
  mutating the current component on failure;
- `SaveBiomeAsset(error)` — validates current component settings/appearance,
  writes the project-VFS asset using the file stem as asset id and refreshes the
  content hash;
- `RefreshBiomeAsset(force, error)` — reloads when file bytes change; skips
  parsing when the content hash matches unless forced.

### Scene persistence

- `PlanetSchemaVersion` is bumped to **5**.
- `PlanetSceneSerializer` writes/reads `Planet.BiomeAsset` and preserves the
  binding on round-trip.
- Deserialization reloads and applies the bound asset before completing, so a
  saved scene picks up the current authored asset contents. Missing or invalid
  assets fail deserialization with a `Planet.BiomeAsset` error.

### Editor and runtime

- `EditorInspectors`/`EditorUI` add a Planet Biome Asset section with path
  entry, Load, Save and Reload buttons plus status/error feedback.
- `Engine::Update` calls `RefreshBiomeAsset(false, ...)` for planet entities
  with a bound asset, enabling automatic hot reload while the scene runs.

## 2. Automated validation

- `tests/planet_contract_test.cpp` adds `CheckBiomeAssetBinding`:
  - asset load/apply and content-hash hot reload;
  - unchanged-content skip;
  - `SaveBiomeAsset` persistence round-trip;
  - scene serialize/deserialize applying a subsequently changed asset file;
  - failed load preserving the previous binding and rejecting empty paths.
- `tests/editor_ui_validation_test.cpp` renders the asset inspector controls
  in the headless planet inspector test.

## 3. Full validation

### Debug

Command: `cmake --build build -j$(nproc) && ctest --test-dir build --output-on-failure`

Result: **37/37 tests passed**, including all GPU/integration tests and the
installed SDK test.

### Release

Command:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DCRESCENDO_BUILD_GPU_TESTS=OFF
cmake --build build-release -j$(nproc)
ctest --test-dir build-release --output-on-failure
```

Result: **30/30 tests passed**, including the installed SDK test.

### Notes

- Phase 13O changes are intentionally left uncommitted for review.

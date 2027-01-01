# Planet Phase 13N validation — multi-planet Grove scatter coordinator

Date: 2027-01-01. Repository: Crescendo. Phase 13N adds engine-owned
orchestration for multiple planetary Grove scatter streamers so placements from
different planets coexist in one `Grove::Vegetation` provider collection.

## 1. Implemented pieces

### Deterministic provider ownership

- `PlanetGroveProviderId(PlanetId, recipeId)` derives a deterministic,
  collision-resistant provider id bounded to Grove's 1–64 character provider-id
  limit (`pg_<planetId>_<recipeHash>`).
- `PlanetGroveScatterStreamer` gains `ProviderId()` / `SetProviderId(...)` and
  uses its provider id in `SyncToVegetation`; the default remains the previous
  `recipe.id` behavior.

### Multi-planet coordinator

`include/crescendo/PlanetGrove.hpp` and `src/scene/PlanetGrove.cpp` add
`PlanetGroveScatterCoordinator`:

- `AddPlanet` validates the planet definition, scatter recipe, variant count
  and duplicate planet id; creates one streamer with a unique provider id and
  optional terrain residency gating (`requireResidentTerrain`);
- `RemovePlanet` optionally removes only that planet's provider bucket from a
  `Grove::Vegetation` and releases its streamer;
- `Update` updates all planet streamers deterministically by planet id;
- `ApplyTerrainResidencyEvent` routes a `PlanetChunkResidencyEvent` to the
  matching planet streamer; `ReplaceTerrainResidency` seeds one planet's
  surface terrain set;
- `SyncToVegetation` publishes every planet provider without overwriting other
  planets or existing manual/terrain placements;
- `Invalidate`, `Clear`, `Shutdown`, `Pending`, `PlanetCount`, `HasPlanet`,
  `FindPlanet` and `ProviderIdForPlanet` complete lifecycle/diagnostics.

## 2. Automated validation

`tests/planet_grove_test.cpp` adds `CheckPlanetGroveCoordinator`:

- deterministic unique provider ids;
- duplicate planet rejection and two-planet streaming into one vegetation;
- separate provider counts whose sum matches `Vegetation::Placements()`;
- per-planet terrain residency gating using coordinator event routing: loading
  planet A does not load planet B, evicting planet A preserves planet B;
- `RemovePlanet` removes only planet A's provider bucket;
- async coordinator work reports `Pending()` and `Shutdown()` clears planets
  and pending work.

`tests/installed_sdk_test.cmake` instantiates the installed coordinator and
checks public provider-id generation.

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

- Phase 13N changes are intentionally left uncommitted for review.

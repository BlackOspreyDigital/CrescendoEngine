# Planet Phase 12B validation — planet contract, reference frames and persistence

Date: 2026-12-31. Repository: Crescendo. Phase 12B extends the Phase 12A
deterministic preview with the durable planet contract, double-precision
reference-frame helpers, schema-versioned scene persistence and installed SDK
surface. Realistic terrain/atmosphere rendering remains the Phase 12 target;
this phase does not change the Phase 12A visual baseline.

## 1. Implemented contract and API

New public installed header: `include/crescendo/Planet.hpp`.

- `PlanetId`, `InvalidPlanetId`, `PlanetSchemaVersion`.
- `PlanetDefinition`: persistent `id`, deterministic `seed`, `revision`,
  radius, amplitude, frequency, octaves, `maxLOD`, split threshold, and
  `Validate()`.
- `PlanetAllocateId()` for nonzero persistent IDs assigned by the editor.
- `PlanetReferenceFrame`: double-precision `origin`, `orientation` quaternion,
  `scale`, `ToWorld`/`ToLocal`, radial `LocalUpAt`/`WorldUpAt`, deterministic
  orthonormal `BuildTangentFrame`, and `SampleSurfaceFrame`.
- `PlanetSurfaceFrame`: world position/normal/tangent/bitangent query result.
- Additive `Camera::GetPositionDouble()` and `Camera::SetPositionDouble()`.
  Existing float `GetPosition`/`SetPosition` signatures remain source
  compatible. Engine Grove streaming now consumes the double getter.

`modules/voxel/VoxelSettings.hpp` aliases the public `PlanetDefinition` so the
preview generator and future chunked terrain share one schema. The private
`VoxelPlanetComponent` now allocates a persistent ID, exposes
`ReferenceFrame()`, validates its preview/atmosphere fields, and records the
Phase 12A mesh diagnostics.

## 2. Scene discovery and serialization

- `Scene::RefreshCaches()` now calls `RefreshPlanetCache()`, which populates
  `Scene::planets` from entities carrying `VoxelPlanetComponent`. Deletion,
  clear, editor creation and scene loading all refresh the cache.
- `SceneSerializer` writes an optional `Planet` object per planet entity:
  `SchemaVersion`, `Id`, `Seed`, `Revision`, definition settings,
  preview resolution, atmosphere fields, and a `ReferenceFrame` with
  double-precision `Origin`, Euler `Rotation` (degrees) and `Scale`.
- `SceneSerializer::ValidateProjectFile` validates planet schema/version,
  numeric ranges, identity, atmosphere values and reference-frame shape/key
  completeness before a scene is loaded.
- Deserialization restores the planet component/definition/frame, gives the
  entity transform and renderer components when needed, regenerates the
  preview mesh through the Phase 12A generator and records diagnostics.
- Existing scenes without a `Planet` object are unchanged.
- Old editor-created planets that were never saved still have no persisted
  state; once created/saved with Phase 12B they round-trip through scene files.

## 3. Automated regression coverage

New `crescendo_planet_contract_test` covers:

- `PlanetDefinition::Validate` acceptance and invalid id/radius/frequency/
  octaves/split-threshold rejection.
- Reference-frame round trips at 1 km, 10 km, 100 km, 1,000 km, 6,371 km and
  10,000 km with error below 1e-6 m.
- Orthonormal tangent frames and surface frames; invalid planet-center query.
- Double-precision camera accessor preserving large-world coordinates.
- `Scene::planets` cache population, deletion, re-creation and clear.
- Full scene serialize/validate/deserialize round trip with a large-world
  planet origin, nonzero seed/id, revision, every definition/atmosphere field,
  reference frame and regenerated preview diagnostics.
- Rejection of malformed ID, radius, schema version and incomplete reference
  frame in planet JSON.

Installed SDK validation now requires `include/crescendo/Planet.hpp` and
compiles/executes a consumer probe for definition validation, reference-frame
precision and surface-frame sampling.

## 4. Validation results

- `crescendo_voxel_planet_test`: passed.
- `crescendo_planet_contract_test`: passed.
- `crescendo_planet_preview_test`: passed (Phase 12A visual fixture retained).
- Full Debug suite: **31/31 passed**, including `crescendo_installed_sdk_test`.
- Full Release suite (no GPU tests): **24/24 passed**, including `crescendo_installed_sdk_test`.
- `git diff --check`: clean.

## 5. Limitations and deferred work

- The preview remains the static UV-sphere generator; Phase 12C replaces it
  with authoritative density/mesh extraction, and Phase 12D adds spherical
  chunk hierarchy/LOD.
- `PlanetSurfaceFrame`/`PlanetReferenceFrame` are contract helpers; no
  planetary `SurfaceSampler`, collision, gravity or terrain streaming is wired
  yet (Phase 12H/J).
- Reference-frame normals assume uniform scale; non-uniform planet scale is
  recorded by the frame but normal transformation is exact for uniform scale.
- Persistent IDs are allocated monotonically by the editor and stored in scene
  JSON; a future scene-level planet registry can provide deterministic IDs
  from authored names if required.
- Dead historical `PlanetManagerComponent.hpp`/`UniverseManager.hpp` headers
  remain outside active compilation and are not used by this phase.

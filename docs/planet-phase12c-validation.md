# Planet Phase 12C validation — volumetric density field and mesh extraction

Date: 2026-12-31. Repository: Crescendo. Phase 12C replaces the Phase 12A
UV-sphere preview generator with an authoritative 3D signed-density field and
isosurface extraction. It builds on the Phase 12B `PlanetDefinition` and
reference-frame contract and keeps the real-terrain/atmosphere target for
later material and streaming phases.

## 1. Implemented pieces

### Authoritative density field

New public header: `include/crescendo/PlanetDensity.hpp`.

- `Crescendo::PlanetDensityField` takes a `PlanetDefinition` and evaluates
  planet-local signed density:
  - positive outside the surface,
  - negative inside,
  - zero at the isosurface.
- Terrain uses seeded multi-octave noise blending fBm with ridged octaves so
  silhouettes and valleys are more readable than the original single-layer
  displacement. Frequency scales with planet radius and preserves the authored
  `frequency`/`octaves`/`amplitude` contract.
- Optional volumetric cave carving is controlled by `PlanetDefinition` fields
  `caveAmplitude`, `caveFrequency`, and `caveOctaves`. Default
  `caveAmplitude = 0` keeps the preview surface-only; nonzero values carve
  air pockets inside the surface shell using a 3D noise field.
- `SurfaceRadiusAt` and `TerrainDisplacement` expose deterministic terrain
  probes for future queries/collision without depending on rendered mesh data.

`PlanetSchemaVersion` is now **2**. `PlanetSceneSerializer` writes the three
cave fields and accepts schema v1 records (defaulting cave settings to disabled)
so Phase 12B scenes remain valid.

### Volumetric extraction

New private module: `modules/voxel/PlanetMeshExtractor.{hpp,cpp}`.

- `PlanetMeshExtractor::GeneratePlanetPreview` builds bounds from radius,
  amplitude, cave amplitude and a small safety margin, then extracts the
  complete volume on a uniform grid.
- `ExtractVolume` decomposes each grid cell into six tetrahedra and extracts
  isosurface triangles for arbitrary signed-density fields, including
  positive-air/negative-solid cave pockets and overhangs. The decomposition is
  table-free and deterministic; cube face diagonal consistency keeps adjacent
  cells watertight in the CPU reference path.
- Normals are interpolated from gradients computed once on the density grid,
  avoiding per-triangle density re-sampling and giving smooth finite shading.
- Vertex output uses the current `Vertex` layout with spherical baseline UVs;
  material/triplanar detail remains Phase 12G.
- `ChunkMesh`/`PlanetMeshDiagnostics` now record `gridResolution` and
  `evaluatedCells`, in addition to Phase 12A counts and validity diagnostics.
- `PlanetGeneratorVersion` is **2**.

`VoxelGenerator::GeneratePlanetMesh` and `EvaluateDensity` now route through
`PlanetDensityField`/`PlanetMeshExtractor`; `GenerateSphereMesh` remains as a
sphere convenience using zero terrain/cave amplitude. `EditorUI` and scene
loading continue to use the same preview path and now display grid/cell
diagnostics. The Phase 12A/12B visual fixture and contract tests were updated
for the new generator.

## 2. Current preview measurements

At the editor preview resolution `64` and fixture seed `42`, a full-planet
preview produces:

| Metric | Value |
| --- | ---: |
| Generator version | 2 |
| Grid / evaluated cells | 64³ cells (65³ density samples) |
| Vertices | 308,340 |
| Triangles | 102,780 |
| Skipped degenerate triangles | 0 |
| Normal fallbacks | 0 |
| Non-finite normals | 0 |

Phase 12A baseline screenshots remain under `docs/images/planet/phase12a/`;
Phase 12C captures are under `docs/images/planet/phase12c/`:

![Phase 12C full planet](images/planet/phase12c/full.png)

![Phase 12C near orbit](images/planet/phase12c/near-orbit.png)

![Phase 12C horizon](images/planet/phase12c/horizon.png)

![Phase 12C close surface](images/planet/phase12c/close.png)

The full/near views now show ridged terrain relief instead of the earlier
smooth noise blobs. Close/horizon renders remain limited by the coarse
whole-planet preview grid, missing authored materials/detail maps, and the
fact that the current preview still uses the generic flat material path;
those are addressed by Phase 12D (chunk resolution/LOD) and 12G (materials).

## 3. Automated validation

- `crescendo_voxel_planet_test`:
  - deterministic seed/mesh digests and density evaluation,
  - finite positions/normals/UVs, normalized normals, valid indices, no
    degenerate emitted triangles across resolutions 8/16/32/64,
  - hemisphere coverage and grid/cell diagnostics,
  - `PlanetDensityField` sign convention and cave enablement,
  - cave density difference from the solid field and valid cave-volume
    extraction,
  - sphere extraction finite/normalized, resolution clamping.
- `crescendo_planet_contract_test`:
  - Phase 12B contract/round-trip coverage extended with cave fields and
    schema-v1 compatibility validation.
 - `crescendo_planet_preview_test`: deterministic GPU screenshots with
   volumetric generator diagnostics.
 - Full Debug suite: **31/31 passed**, including `crescendo_installed_sdk_test`.
 - Full Release suite (`CRESCENDO_BUILD_GPU_TESTS=OFF`): **24/24 passed**,
   including `crescendo_installed_sdk_test`.
 - `git diff --check`: clean.
 - Existing full test suites/installed SDK validation continue to cover the
   public `PlanetDefinition`/`PlanetReferenceFrame`/`PlanetDensityField`
   headers.

## 4. Limitations and deferred work

- The preview extracts one whole-planet uniform grid at `resolution`; it is a
  correctness/visual baseline, not the Phase 12D spherical shell chunk/LOD
  runtime. Whole-planet triangle/vertex counts and memory are therefore
  intentionally not the production streaming representation.
- The CPU reference extractor is authoritative. The older dormant
  `src/shaders/terrain_density.comp` and `terrain_marching_cubes.comp` remain
  unwired and are not used by the active path; GPU parity/capacity-safe shader
  integration is deferred until the chunk/streaming renderer phase.
- Caves are opt-in and exposed in the definition/serializer; no editor
  sliders/overlays for cave fields or material weights are added in this
  phase.
- Close surface detail remains coarse at whole-planet resolution and still
  uses the generic material shader; Phase 12D/12G provide production resolution,
  seams, materials and atmosphere.
- The Phase 12A/12B docs remain historical records of those milestones; this
  document records the current Phase 12C state.

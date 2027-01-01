# Planet Phase 12A validation — deterministic preview baseline

Date: 2026-12-31. Repository: Crescendo. This is the first implementation
milestone of the Phase 12 voxel-planet modernization. The long-term visual
target is **realistic terrain and atmosphere**; this phase establishes a
deterministic, finite, inspectable preview and a reproducible baseline before
coordinate frames, volumetric extraction, streaming and planetary materials
are implemented.

## 1. Scope

Implemented in `modules/voxel/` and the Spectra planet inspector:

- Deterministic `VoxelSettings::seed` (seed 0 preserves the original unshifted
  simplex domain; nonzero seeds deterministically offset the noise domain).
- `PlanetGeneratorVersion = 1` and per-mesh diagnostics on `ChunkMesh`.
- Explicit pole vertices, degenerate-triangle rejection, finite smooth
  vertex normals accumulated from valid triangles, and per-corner spherical
  UVs for the preview mesh.
- `VoxelPlanetComponent` preview diagnostics and a preview-only
  `previewResolution` control.
- Spectra inspector seed/resolution controls, **Regenerate Preview** button,
  mesh diagnostics text, and optional **Planet Diagnostics Overlay** in the
  viewport.
- Neutral rocky preview defaults (`albedoColor`, `roughness`, zero emission)
  replacing the previous green emissive placeholder.
- CPU unit tests and a deterministic GPU screenshot fixture.

Not implemented in this phase: chunk hierarchy/LOD, streaming, volumetric
density extraction, collision, planetary materials/biomes, atmosphere
rebuilding, persistence and public SDK planet APIs. Those remain in Phase 12B
and later subphases.

## 2. Generator behavior

The preview generator still produces a single local-space lat/long sphere
mesh; it is intentionally not the final terrain representation. Changes for
12A are limited to safety, determinism and baseline inspectability:

- Seed offset is derived by splitmix64-like mixing and applied to the simplex
  input domain. Same seed and settings are byte-for-byte deterministic for the
  mesh digest; different seeds produce different noise.
- North and south pole rows are explicit vertices with exact axis normals.
  Pole-degenerate triangles are skipped instead of producing zero-area
  triangles and non-finite normals.
- Normals are accumulated from non-degenerate face cross products and
  normalized per grid vertex, then emitted per triangle corner. Zero-length
  normals fall back to radial direction and are counted in diagnostics.
- `ChunkMesh` records generator version, seed, ring/sector counts, vertex and
  index counts, triangle count, skipped degenerates, normal fallbacks and
  non-finite normal count.
- The preview still uses the existing single-mesh opaque path and existing
  material shader. `rayleigh`/atmosphere settings remain behaviorally
  unchanged; full planetary appearance is Phase 12G.

## 3. Preview diagnostics

At the editor's current preview resolution of 64 and fixture seed 42:

| Metric | Value |
| --- | ---: |
| Generator version | 1 |
| Rings × sectors | 32 × 32 |
| Vertices | 5,952 |
| Triangles | 1,984 |
| Skipped degenerate triangles | 64 |
| Normal fallbacks | 0 |
| Non-finite normals | 0 |

The previous generator emitted 6,144 vertices / 2,048 triangles and 96
non-finite pole normals for resolution 64; those pole cases are now rejected
by construction and covered by regression tests.

## 4. Automated validation

- `crescendo_voxel_planet_test` (unit): deterministic seed behavior, density
  seed determinism, finite positions/normals/UVs, normalized normals, valid
  indices, zero degenerate emitted triangles, explicit pole normals,
  resolution clamping, and `GenerateSphereMesh` safety for resolutions 8, 16,
  32 and 64.
- `crescendo_planet_preview_test` (GPU integration, enabled with
  `CRESCENDO_BUILD_GPU_TESTS=ON`): opens the checked-in
  `tests/fixtures/planet_preview_host`, creates a planet using the Phase 12A
  preview path, renders deterministic full/near-orbit/horizon/close cameras
  at 800×450, verifies child diagnostics and non-blank screenshots.

Representative commands:

```bash
cmake -S . -B build -DCRESCENDO_BUILD_GPU_TESTS=ON
cmake --build build --target crescendo_voxel_planet_test crescendo_planet_preview_test
./build/tests/crescendo_voxel_planet_test
ctest --test-dir build -R '^(crescendo_voxel_planet_test|crescendo_planet_preview_test)$' --output-on-failure
```

## 5. Visual baseline

Captured with the deterministic fixture seed 42 at 800×450, 1× MSAA:

![Full planet preview](images/planet/phase12a/full.png)

![Near-orbit preview](images/planet/phase12a/near-orbit.png)

![Horizon preview](images/planet/phase12a/horizon.png)

![Close surface preview](images/planet/phase12a/close.png)

These are baseline evidence for smooth finite geometry and deterministic
capture, not a claim of final realistic planetary appearance. The preview
still shares the generic opaque material path, has broad low-frequency
displacement and no authored planetary material/detail or full atmosphere
scattering. Those are planned in Phase 12C (density/mesh quality), Phase 12D
(LOD/seams), Phase 12F (chunk rendering) and Phase 12G (materials and
atmosphere).

## 6. Limitations and next steps

- Preview component and seed are not yet persisted; Phase 12B adds the durable
  planet/component contract and discovery cache.
- Procedural mesh ownership remains on the existing renderer procedural mesh
  path; deletion/lifetime cleanup is addressed with the Phase 12E resource
  lifetime work.
- `GeneratePlanetMesh` is still a preview UV-sphere, not the final volumetric
  density/marching-cubes representation. Phase 12C will replace generation
  behind parity tests while retaining this preview as a fallback/comparison.
- Realistic atmosphere/materials are deferred to Phase 12G; the new smooth
  normals and neutral material defaults are only the baseline.
- The preview fixture is an integration test under the GPU-test option;
  deterministic unit tests remain available in headless/CPU-only builds.

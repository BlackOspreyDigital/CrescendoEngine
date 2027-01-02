# Phase 13B.1 validation — GroveWorld environmental lighting correction

Date: 2027-01-02. Repository: Crescendo.

## Implemented fixes

- Removed the legacy `0.15` ambient scale from procedural-sky hemisphere/planet
  atmosphere diffuse ambient in `material_surface.glsl`; sky and ground colors
  are now treated as radiance values.
- Added planet-local up and planet-relative hemisphere basis for diffuse
  ambient and reflection lookups.
- Added analytic planet horizon/terminator visibility for terrain, Grove and
  standard PBR paths.
- Restored procedural sky/ground fallback colors when an `env_sky` entity has
  no explicit Material block.
- Added exact per-placement planet center/base-radius payload to Grove resident,
  culled and impostor instances.
- Added explicit `Environment.PrimaryPlanet.Id` selection for time-of-day sun
  placement, shadow cascade orientation, sky up and the local cloud frame.
- Added planet-anchored cube-sphere cloud cells so cloud decks are continuous
  across cube faces, poles and the terminator; cloud cards, cirrus sheets,
  lighting atlas generation/tracing and cloud/haze up follow the active planet.
  Flat scenes retain world X/Y/Z axes.
- Added `SkyCloudControls::height` (**Cloud Height (from floor)**), measured
  above a footprint-smoothed sample of planet voxel terrain (or world Z = 0 on
  flat scenes), with `HeightOffset` retained as a fine offset.
- Added runtime `IRenderer::setActivePlanet` switching (in addition to the
  scene primary selector) for time-of-day sun placement, shadow orientation,
  sky up and the cloud deck in multi-planet scenes.
- Migrated legacy `foliage.frag` to planet-local physical ambient and shared
  planet-atmosphere ambient sampling; removed its `0.18` ambient constant and
  world-Z hemisphere assumption. The legacy `foliageBatches` path is now
  formally deprecated/frozen for scene compatibility; new vegetation uses
  Grove.

## Automated validation

- Targeted tests after final edits: `crescendo_planet_contract_test`,
  `crescendo_planet_lighting_test`, `crescendo_grove_render_test`,
  `crescendo_grove_procedural_test`, `crescendo_grove_scatter_test`,
  `crescendo_planet_preview_test`, `crescendo_planet_grove_root_test`.
- New `crescendo_planet_lighting_test` captures steep-rotated planet and
  terminator views and asserts central foliage/shadow pixels are not
  near-black (`medianLuma` 68/63 against minimums 45/25 in the final run).
- GroveWorld captures verified day, dusk, night, steep orientation,
  terminator, planet-local cloud cards and cloud heights 245 m vs 700 m above
  the sampled voxel floor.
- Rotated-planet cloud capture with `VK_LAYER_KHRONOS_validation` reported
  zero validation errors.

## Remaining limitations

- Time-of-day sun trajectory uses a local solar model rather than an authored
  orbital ephemeris; one global sun direction still drives all planets.
- Cloud lighting atlas/tracing uses a bounded camera-local tangent projection of
  the spherical cells (it is not a full spherical texture lookup), and clouds
  remain an approximation rather than volumetric simulation.
- Cloud floor smoothing averages a 3x3 footprint at the active planet; one
  active cloud deck is rendered at a time, and multi-planet games switch the
  active planet through the scene selector or `setActivePlanet`.
- Legacy `foliage.frag` remains deprecated and frozen with its dedicated
  material/shadow path; only its ambient/planet orientation is kept in sync.

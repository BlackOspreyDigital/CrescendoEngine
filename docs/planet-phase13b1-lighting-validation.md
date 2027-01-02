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
- Added planet-local cloud chart frame for cloud cards, cirrus sheets, cloud
  lighting atlas generation/tracing and cloud/haze up; flat scenes retain
  world X/Y/Z axes.
- Added `SkyCloudControls::height` (**Cloud Height (from floor)**), measured
  above sampled planet voxel terrain (or world Z = 0 on flat scenes), with
  `HeightOffset` retained as a fine offset.
- Migrated legacy `foliage.frag` to planet-local physical ambient and shared
  planet-atmosphere ambient sampling; removed its `0.18` ambient constant and
  world-Z hemisphere assumption.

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
  orbital ephemeris.
- Cloud field chart wraps at longitude seams and uses a spherical chart around
  the planet axis; near poles a fallback axis avoids singularity but cells are
  not seamless.
- Cloud atlas/tracing is a bounded planar approximation, not a spherical shell
  or volumetric cloud simulation.
- Cloud floor height is sampled at the camera radial direction for the current
  primary planet; multi-planet cloud decks use one primary frame per scene.
- Legacy `foliage.frag` still uses its dedicated material/shadow path rather
  than the full standard material BRDF; only ambient/planet orientation was
  migrated.

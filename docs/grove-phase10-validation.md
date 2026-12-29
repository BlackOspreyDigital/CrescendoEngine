# Grove Phase 10 validation

Date: 2026-12-29. Workspace: Crescendo debug build (GCC; see repository guidance) plus the
Turismo project. Native renderer: SDL2/Vulkan `RenderingServer`.

## Evidence

### Automated checks run

- `crescendo_grove_procedural_test`: definitions, curves, presets, placeholder texture
  creation/preservation, deterministic independent streams, LOD reduction, budgets, imported
  mesh attachments, `.gtree` round-trip, runtime compile, shared-texture GLBs, impostors and
  `variant_lods` round-trip.
- `crescendo_grove_tree_editor_test`: headless editor state — new tree, trunk/branch/foliage
  hierarchy, invalid parent rejection, preview cache boundedness, undo/redo, duplicate/
  reorder/remove subtree, seed randomization, parameter change invalidation, save/load
  round-trip and preset loading.
- `crescendo_grove_render_test`: existing instanced Grove rendering/culling/LOD/crossfade/
  MSAA/impostor coverage plus new preview upload/re-upload/project-close lifecycle assertions.
  Also run with `VK_LAYER_KHRONOS_validation` and synchronization validation enabled with no
  validation errors reported.
- Spectra UI smoke on a disposable project: created a tree, added trunk/branch/foliage groups
  through the hierarchy controls, edited trunk length interactively, randomized the seed,
  saved, created a new tree, loaded the saved definition, and saved again. The saved and
  reloaded `.gtree` files were byte-identical; the reloaded preview rendered the same tree.
  See `docs/images/grove/phase10/editor-tree-authoring.png`.
- Textured procedural Pine preset preview and wireframe toggle inspected in Spectra:
  `editor-pine-shaded.png` and `editor-pine-wireframe.png`.
- Turismo procedural species gallery and distant forest rendered in Spectra using the compiled
  runtime assets (`assets/grove/procedural/showcase/species_gallery.json` and `distant_forest.json`):
  `turismo-procedural-gallery.png` and `turismo-procedural-distant.png`. The distant scene exercises
  streaming, shadow casting, GPU culling and impostor sidecar selection with no Grove load errors.
- Turismo production procedural scene `SteelMile_Turismo_Procedural.json` loaded in
  `CrescendoPlayer` (132 entities) with no Grove load/material/impostor warnings; original
  `SteelMile_Turismo.json` and Phase 9 `SteelMile_Turismo_Vegetation.json` SHA-256 checksums were
  verified unchanged.

### Turismo deliverables

- Source definitions and placeholder textures: `assets/grove/procedural/species/*.gtree`,
  `assets/grove/procedural/textures/`.
- Compiled runtime assets: `assets/grove/procedural/species/*.tree`,
  `assets/grove/procedural/baked/<species>/`, `assets/grove/procedural/species/*.impostor.*`.
- Closeup gallery scene: `assets/grove/procedural/showcase/species_gallery.json`.
- Production integration scene: `SteelMile_Turismo_Procedural.json` (original scene bytes plus
  one top-level `Vegetation` object, using procedural species with the existing road/shoulder/
  sightline scatter scaffolding).
- Reproducible scripts: `tools/generate_procedural_species.py` and
  `tools/generate_procedural_showcase.py`.

## Explicit limits

- The Turismo showcase uses compiled procedural starter species and original placeholder
  textures; art direction (final leaf silhouettes, bark detail, density tuning) remains an art
  pass.
- Production `SteelMile_Turismo_Procedural.json` startup camera begins inside the garage; the
  gallery scene is the camera-friendly check of all six procedural species. Spectra's full
  production-scene load takes roughly 30 seconds in debug due to existing editor physics
  collider generation, not Grove procedural generation.
- `crescendo_installed_sdk_test` passed (34.4 s) with new install assertions for
  `include/crescendo/GroveProcedural.hpp` and `grove_preview.vert/frag.spv`, including external
  consumer build, relocation and installed `CrescendoGrove` execution.

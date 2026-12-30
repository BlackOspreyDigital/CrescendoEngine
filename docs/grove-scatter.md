# Grove scatter, collision and placement authoring (Phase 3)

Phase 3 builds on [Grove vegetation rendering](grove-vegetation.md) and [`.tree` assets](grove-tree-assets.md). It adds deterministic terrain/road-aware scatter, authored exclusion shapes, incremental dirty-cell rebakes, static trunk collision capsules and a Spectra authoring window. Scatter recipes generate ordinary `Grove::Placement` records; generated placements are derived data and are not written into scene JSON. Hand-placed placements remain explicit scene data and are never removed or moved by a scatter rebuild. [Phase 5](grove-impostors-streaming.md) adds camera-driven residency streaming for these scatter cells.

## Scene layer additions

The optional `Vegetation` object now accepts `Collision` and `Scatter`:

```json
{
  "Vegetation": {
    "SchemaVersion": 1,
    "Enabled": true,
    "Collision": true,
    "Species": ["assets/oak.tree"],
    "Placements": [
      {
        "Id": "manual_tree_01",
        "Species": "assets/oak.tree",
        "Variant": 1,
        "Position": [12.0, -4.0, 2.1],
        "YawDegrees": 35.0,
        "Scale": 1.0,
        "Tint": [1.0, 1.0, 1.0, 1.0]
      }
    ],
    "Scatter": [
      {
        "Id": "verge_oaks",
        "Species": "assets/oak.tree",
        "Seed": 42,
        "DensityPerHectare": 35.0,
        "CellSize": 64.0,
        "MinSpacing": 4.0,
        "MaxSlopeDegrees": 30.0,
        "MinHeight": -100.0,
        "MaxHeight": 250.0,
        "RoadShoulder": 2.0,
        "RoadSafetySetback": 1.0,
        "TreeRadius": 0.75,
        "MinRoadEdgeDistance": 0.0,
        "MaxRoadEdgeDistance": 0.0,
        "DensityVariation": 0.0,
        "ClusterScale": 96.0,
        "ScaleMin": 0.85,
        "ScaleMax": 1.15,
        "IncludeRoadBarriers": true,
        "Enabled": true,
        "Exclusions": [
          {"Shape": "Circle", "Center": [10.0, 5.0], "Radius": 8.0, "Margin": 1.0},
          {"Shape": "Polygon", "Points": [[0, 0], [20, 0], [20, 20], [0, 20]], "Margin": 0.5}
        ]
      }
    ]
  }
}
```

- `Collision` defaults to `true`. It controls whether static trunk capsules are created for placements whose species contains a `collision` recipe.
- `Enabled` defaults to `true`. Setting it to `false` hides Grove rendering, clears generated scatter placements and removes Grove collision bodies while keeping species, manual placements and recipes loaded for authoring; the Spectra Grove window exposes the same toggle for direct scene comparison. Generated placements are rebuilt when re-enabled.
- `Placements` contains manual placements only when saved. Generated scatter placements have a non-empty `Placement::owner` and are recreated from `Scatter` recipes on load.
- `Scatter` recipes are validated before project load and again by `Grove::ValidateScatterRecipe`. `DensityPerHectare` is trees per 10,000 m²; `CellSize` is the stable scatter cell edge; `MinSpacing` is center-to-center in world XY.
- `MaxSlopeDegrees` is compared against the committed terrain normal computed from `TerrainComponent::HeightAt`. Height bounds are world Z.
- Road exclusion uses the committed road-spline samples, the paved half width, and `RoadShoulder + RoadSafetySetback + TreeRadius`. When `IncludeRoadBarriers` is true and the road has barriers, `turnBarrierOffset` is added too. Imported tracks without a road spline need explicit circle or polygon exclusion shapes; the engine does not infer track semantics.
- `MinRoadEdgeDistance` and `MaxRoadEdgeDistance` define an optional band measured from the paved road edge (`centerline distance - half width`), not from the centerline. `MaxRoadEdgeDistance: 0` means no upper bound; `0/0` disables band filtering. If a scene has no committed road spline, the band is not applied. Existing `RoadShoulder`/`RoadSafetySetback`/`TreeRadius` clearances and explicit barriers still apply.
- `DensityVariation` in `[0, 1]` scales per-cell candidate density with deterministic smooth value noise sampled at `ClusterScale` meters, producing coherent patches without changing the recipe seed stream. `0` keeps uniform per-cell density.
- Optional `Surface` object (Phase 11E.1): `Enabled`, `AllowedLayers`, `ExcludedLayers`, `MinAllowedWeight`, `ExcludedThreshold`, `DensityFromWeight` and `EdgeClearance`. Layer names resolve to stable landscape layer identifiers (`base`, `grass`, `dirt` for heightfield terrain) sampled through `Surface.hpp`; see [Phase 11E.1 validation](grove-phase11e1-validation.md). Disabled/missing `Surface` objects preserve legacy output.
- Polygon points are a closed world-XY ring. A candidate inside the ring or within `Margin` of an edge is excluded. Circle exclusions exclude within `Radius + Margin`.
- Recipe IDs and manual placement IDs are unique and limited to ASCII letters, digits, `_` and `-`. Scatter recipe IDs are limited to 64 characters so deterministic generated placement IDs stay within the 128-character placement limit.

## Deterministic scatter and incremental cells

Each scatter recipe owns a stable map of `(cellX, cellY)` cells. Candidate generation depends only on the recipe seed/ID, cell coordinates, committed terrain, committed road splines and authored exclusions; it never depends on calls to a global random generator or on entity/update order.

1. A cell's expected count is `DensityPerHectare * CellSize² / 10000`, optionally multiplied by coherent density variation in `[1 - DensityVariation, 1 + DensityVariation]`. The fractional remainder uses a deterministic per-cell hash decision, so density remains stable even below one tree per cell. Each candidate position, variant, yaw and scale comes from separate deterministic hashes of `(seed, recipe ID, cellX, cellY, candidate index, stream)`.
2. Candidates must have committed terrain at their XY (height and slope come from `TerrainComponent::HeightAt`), pass height/slope limits, stay outside road corridors, and stay outside every exclusion shape.
3. Spacing is resolved symmetrically across cell seams. Each surviving candidate has a rank `(cellX, cellY, candidateIndex)`. A candidate is rejected when any lower-ranked candidate from its own cell or a neighboring cell within the spacing radius is closer than `MinSpacing`. The result does not depend on rebuild order, and neighboring cells are included so spacing remains valid at cell boundaries.
4. Manual placements are checked against recipe spacing and are never deleted or transformed by a rebuild. Manual additions, removals and updates dirty only nearby scatter cells.

Rebuilds are dirty-cell based. `Vegetation::RebuildScatter(scene, rebuildAll=false, ...)` regenerates changed cells and their spacing neighbors, then rebuilds only that recipe's generated placements in deterministic recipe/cell order. `rebuildAll=true` is used when opening a scene and by Spectra's explicit **Rebuild All** action.

Terrain and road edits mark affected cells dirty without moving unaffected cells:

- `TerrainComponent::Commit` compares the old/new grids, marks only the smallest changed sample rectangle expanded by one grid cell (or the full old/new footprints on layout changes), increments `TerrainComponent::SurfaceRevision()`, and expands bounds by each recipe's surface edge clearance. `MarkScatterDirtyBounds`/`MarkScatterDirtyPoint` remain available to custom tools.
- When surface filtering is enabled, candidates sample the scene landscape through `Surface.hpp` and reject missing/invalid data, disallowed allowed/excluded weight, edge-clearance ring failures and deterministic density modulation rolls. Pending async jobs whose vegetation revision no longer matches the edited surface are discarded before publishing.
- `RoadSplineComponent::Commit` marks the old and new centerline corridors with `MarkScatterRoadDirty`, using each recipe's shoulder/setback/radius/barrier margin.
- Road deletion also marks its old corridor dirty.
- Dirty state is exposed by `HasDirtyScatter()` and can be resolved explicitly with **Rebuild Dirty** in Spectra or `RebuildScatter`. Dirty cells do not reshuffle unrelated cells.

Scatter behavior without committed terrain is to produce no generated placements. A disabled recipe drops its generated placements on the next rebuild; re-enabling it rebuilds deterministically from the same inputs.

## Static trunk collision

Prepared species may carry the `.tree` capsule recipe `{ "radius": r, "height": h }` (bottom at local `Z=0`, `height >= 2*radius`). The scene layer creates at most one untracked static Jolt capsule per placement with a collision recipe:

- radius and full height use the placement's uniform `Scale`;
- the capsule center is `placement.position + (0, 0, height*scale/2)`;
- the capsule local Y axis is rotated onto engine +Z;
- bodies use the `NON_MOVING` layer and friction `0.0` (matching existing static terrain/road handling);
- a cap of 1,024 vegetation bodies protects the physics scene budget; excess placements are skipped with a warning.

Collision bodies are owned by `Scene`, cached against `Vegetation::Revision()` plus the collision toggle, and destroyed by project close/scene clear before physics teardown. Sync matches placements by stable ID: bodies for unchanged placements are retained, while moved, removed or species-changed placements destroy/recreate only their own capsule. Collision is evaluated at the authored rest pose and is independent of LOD selection, scatter preview state and future wind deformation. Trunk capsules are not per-branch or per-card.

## Spectra authoring

Open `Window → Grove Vegetation` in the editor. The window provides:

- **Species**: load a project-relative `.tree` (or `project://` path) and inspect loaded species and variant counts.
- **Manual Placements**: choose species/variant, enter a unique ID, yaw and scale, then press **Place at Terrain (Camera Ray)**. The editor raycasts the committed terrain collider under the viewport centre. Manual placements are listed with **Remove** buttons. Manual add/remove is recorded in the editor command history, so Ctrl+Z/Ctrl+Y and the Edit menu undo/redo restore them and resync collision bodies.
- **Scatter Recipes**: select an existing recipe or start a new draft, edit seed, density, cell size, spacing, slope/height limits, road margins, scale range, barrier handling, enabled state, **Surface Filtering** and circle exclusions, then **Add Recipe**, **Update Recipe** or **Remove Recipe**. Surface Filtering lists the scene's actual landscape layer names, mutually exclusive allowed/excluded toggles, weight thresholds, layer-weight density modulation, edge clearance, missing-layer diagnostics and an optional viewport **Surface Eligibility Overlay**. Polygon exclusions are supported by the scene format and scatter runtime; the current window edits circle exclusions directly. **Rebuild Dirty** and **Rebuild All** invoke controlled baking and resync collision; committed terrain paint strokes and terrain undo/redo automatically run an incremental rebuild.
- **Collision & Stats**: toggle static trunk collision, inspect body count, last scatter statistics and live native renderer statistics (`GetGroveStats`), including selected visible/shadow instances, draw counts, uploaded bytes and culling counts.

Changes appear in the viewport on the next editor frame (preview is the live scene). Save Scene writes manual placements plus scatter recipes; generated placements are never duplicated into JSON. The existing manual placement records and editor UI remain compatible with scenes without `Vegetation`.

## SDK example

```cpp
#include <crescendo/GroveVegetation.hpp>
#include <crescendo/Scene.hpp>

scene.vegetation.AddSpecies(...); // or LoadSpecies("assets/oak.tree")
scene.vegetation.settings.enableCollision = true;

Grove::ScatterRecipe recipe;
recipe.id = "verge_oaks";
recipe.species = "project://assets/oak.tree";
recipe.seed = 42;
recipe.densityPerHectare = 35.0;
recipe.cellSize = 64.0;
recipe.minSpacing = 4.0;
recipe.roadShoulder = 2.0;
 recipe.roadSafetySetback = 1.0;
 recipe.treeRadius = 0.75;
 recipe.surface.enabled = true;
 recipe.surface.allowedLayers = {"grass"};
 recipe.surface.excludedLayers = {"base"};
 recipe.surface.minAllowedWeight = 0.5;
 recipe.surface.excludedThreshold = 0.05;
 recipe.surface.densityFromWeight = 0.25;
 recipe.surface.edgeClearance = 0.75;
 recipe.exclusions.push_back({Grove::ScatterExclusion::Shape::Circle,
                              {10.0, 5.0}, 8.0, {}, 1.0});

std::string error;
scene.vegetation.AddScatterRecipe(recipe, &error);
scene.vegetation.RebuildScatter(scene, true, nullptr, &error); // explicit controlled bake
scene.SyncGroveCollision();
const Grove::ScatterStats& stats = scene.vegetation.LastScatterStats();
const Grove::RenderStats renderStats = renderer.GetGroveStats();
```

`Vegetation::MarkScatterDirtyBounds`, `MarkScatterDirtyPoint` and `MarkScatterRoadDirty` are available to custom authoring tools. `Vegetation::RemovePlacement` and `UpdatePlacement` invalidate nearby scatter cells. `Scene::GroveCollisionBodyCount()` reports the scene-owned body count. Custom tools can query landscape layers and surface samples with `Scene::SurfaceLayerNames()`, `Scene::SampleSurface()` and `Grove::EvaluateScatterSurfaceFilter()`.

## Validation and constraints

- Unit coverage: `crescendo_grove_scatter_test` exercises deterministic order, terrain height/slope, road/barrier corridors, circle/polygon exclusions, seam spacing, manual preservation, incremental dirty rebuilds and recipe disable/remove. `crescendo_grove_surface_scatter_test` covers surface sampling/transforms, allowed/excluded layers, missing layers/asphalt rejection, density modulation, edge clearance, paint/undo/redo determinism and stale async invalidation. `crescendo_grove_collision_test` exercises vertical/scaled capsules, raycasts, collision toggle, incremental body updates, stale body cleanup and scene teardown.
- Integration coverage: the GPU Grove fixture loads a scene with a scatter recipe, exclusions and collision, and checks scene serialization round-trip, collision lifecycle, instanced draw/culling stats, LOD changes and MSAA rebuilds.
- Limits: scatter requires committed terrain (`TerrainComponent`); scatter does not create terrain. Road exclusion requires committed road-spline samples or authored exclusion shapes. No streaming, collision from branch/cards, wind deformation, impostors or production-project integration is added in Phase 3.
- The production SteelMileTurismo and Arcanum projects are not modified by this phase.
- Validation in the isolated native build: **23/23 Debug tests** and **23/23 Release tests** passed, including the installed SDK check, scatter/collision unit suites, GPU Grove render/collision/serialization round-trip, and the existing lifecycle, resize, MSAA and editor UI suites. Debug Vulkan validation with synchronization validation enabled reported no errors or hazards.

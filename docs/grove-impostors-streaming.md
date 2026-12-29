# Grove impostors and forest streaming (Phase 5)

Phase 5 adds two distant-vegetation features on top of [Grove scatter and collisions](grove-scatter.md) and [Grove wind/LOD crossfades](grove-wind-lod.md): offline discrete-azimuth impostor atlases and camera-driven streaming of deterministic scatter cells. Both use the existing stock cutout material contract (depth-tested, depth-writing, alpha-masked), not additive particle billboards.

## Offline impostor generation

Generate an atlas and sidecar metadata for one prepared species variant and source LOD:

```bash
./CrescendoGrove -project <project-root> assets/oak.tree \
    --impostor assets/oak.impostor.json \
    --impostor-azimuths 8 --impostor-resolution 256 --impostor-padding 4 \
    [--variant N] [--lod N]
```

`CrescendoGrove` prepares the `.tree` through the normal `Grove::Prepare` path and writes two files exclusively (existing outputs are never overwritten):

- `assets/oak.impostor.json` — schema version 1 metadata (`SpeciesId`, `SpeciesHash`, variant/LOD, azimuth count, resolution, padding, atlas dimensions/grid, stable frame center/size, elevation, alpha cutoff, atlas hash, base alpha coverage, mip count, deepest mip coverage, and canonical atlas URI).
- `assets/oak.impostor.png` — a row-major RGBA8 alpha-cutout atlas with `azimuthCount` columns and one row. Each view has a transparent padding gutter so mip generation does not bleed neighboring views. RGB is encoded for the stock sRGB color role; alpha is binary coverage at the configured cutoff.

The offline rasterizer is deterministic and CPU-side:

- Uses the selected `PreparedVariant`/`PreparedLod`, a stable orthographic frame centered on the tier bounds, root-relative framing, configurable elevation and framing padding.
- Loads the source glTF base-color texture and factor, samples the authored UVs, applies vertex color and alpha cutoff, and depth-tests triangles. Missing textures fall back to `baseColorFactor × COLOR_0`.
- Writes every azimuth view with the tree's root-relative orientation. View `k` corresponds to a camera at azimuth `k * 2π / N` around the tree, with the same fixed elevation in metadata.
- Builds a role-correct sRGB color mip chain through `filterMaterialMip` for validation and records coverage. Runtime atlas upload uses the existing material texture upload path (`MaterialTextureRole::Color`), so mip behavior stays consistent with ordinary sRGB textures.
- The metadata schema rejects inconsistent layouts, non-finite settings, excessive atlas dimensions and unsupported versions.

Attach an impostor to a species automatically by placing the metadata sidecar next to the `.tree` using the conventional `<species-stem>.impostor.json` name (`assets/oak.tree` -> `assets/oak.impostor.json`), or explicitly with `Grove::Vegetation::SetSpeciesImpostor`. Scene JSON controls the camera distance at which the far tier takes over:

```json
"Vegetation": {
  "SchemaVersion": 1,
  "ImpostorDistance": 180.0,
  "Species": ["assets/oak.tree"]
}
```

`ImpostorDistance: 0` disables impostor selection. The runtime selects an impostor only for in-view placements at or beyond that distance whose species has a loaded impostor. `InstanceRef::impostor` and `CullStats::visibleImpostors` expose the choice.

### Runtime impostor tier

The native renderer builds an atlas material record from the sidecar metadata (MASK alpha, metadata cutoff, sRGB atlas texture) and draws a camera-facing upright billboard for each selected impostor placement. The vertex shader:

- chooses the discrete atlas view from camera azimuth relative to the tree placement yaw;
- frames the billboard from the metadata frame center/size and placement scale;
- writes the same material fragment outputs (`fragColor`, `fragUV`, `fragNormal`, `fragPos`, `fragFade`) as the geometric union-pass shader, with `fragFade = 1` so no LOD dither discards it;
- uses the stock depth test/write and MASK alpha path, so transparent regions do not obstruct geometry behind them.

The far impostor tier is intentionally **shadowless** in this phase: `Selection` puts impostor placements in the color list only and uses the existing geometric shadow tiers for casters. This is the documented separate shadow-tier policy; a later phase can add a simplified proxy or alpha-tested card shadow without changing the color-tier contract. Wind deformation, collision capsules, scatter sampling and authored placement transforms remain at the rest pose for impostor placements.

The impostor asset is cache-keyed with the species content hash plus metadata path/atlas hash so project release, scene replacement and MSAA pipeline rebuilds cannot retain stale atlases. `RenderStats` reports `impostorInstances`, `impostorDraws`, `uploadedImpostorBytes` and `culling.visibleImpostors`.

## Forest streaming

`StreamingSettings` controls camera-driven residency for deterministic scatter cells:

```json
"Vegetation": {
  "SchemaVersion": 1,
  "Streaming": {
    "Enabled": true,
    "LoadRadius": 250.0,
    "UnloadRadius": 300.0,
    "MaxResidentCells": 64,
    "MaxResidentInstances": 32768
  }
}
```

Streaming operates on Phase 3 scatter cells; manual placements are never streamed away. Each recipe has stable world-XY scatter cells (recipe `CellSize`) and deterministic candidate/accepted data.

- A cell is loaded when its XY AABB distance from the camera is at most `LoadRadius`; a resident cell stays resident until its distance exceeds `UnloadRadius` (hysteresis).
- Candidate cells are sorted deterministically by `(distance, recipe id, cellX, cellY)` and capped by `MaxResidentCells`; cells outside the budget are counted in `StreamingStats::skippedBudget`.
- Only resident cells generate candidates and accepted placements. Unloading clears their candidate/accepted vectors and removes their generated placements while preserving manual placements and unrelated cells.
- `MaxResidentInstances` caps active generated placements deterministically; placements beyond the cap are skipped for that update and reported through the stream budget counter.
- Re-loading the same cell from the same camera/terrain/road state produces byte-for-byte identical placements. Dirty terrain/road cells, manual placement changes and spacing-neighbor invalidation still flow through the Phase 3 incremental rebuild path; dirty nonresident cells stay out of the GPU list until loaded.
- `Vegetation::UpdateStreaming(scene, cameraPosition, &stats, &error)` performs one explicit update. The Engine update path and the native renderer both call it automatically when streaming is enabled. `LastStreamingStats()` and `StreamingStats` expose resident/loaded/unloaded cells, resident instances, pending dirty cells, budget skips and an update serial.

Streaming is CPU residency scheduling, not async disk I/O: scatter cell payloads are derived deterministically from the scene's committed terrain/road and recipe data, and the frame loop consumes the current active placement list. This keeps streaming deterministic and avoids a hidden background thread or an unversioned sidecar format. Manual placements, collision capsules and collision sync follow the active placement list; project close clears all residency state before renderer/physics teardown.

## Spectra authoring

The Grove Vegetation window adds an **Impostors & Forest Streaming** section:

- edit `ImpostorDistance` and see whether a species has a sidecar/impostor atlas loaded;
- enable/disable scatter streaming, edit load/unload radii and resident cell/instance budgets;
- trigger an explicit **Update Streaming Around Camera** and inspect `StreamingStats`;
- inspect impostor instance/draw/byte counts and total culling impostor counts in the renderer statistics section.

The window does not generate impostors in-process; offline generation remains the controlled `CrescendoGrove --impostor` step so authoring does not create GPU or file side effects during a play session.

## Validation and limits

- `crescendo_grove_scatter_test` now covers streaming residency hysteresis, deterministic load/unload/reload, resident cell and instance budgets, manual placement preservation and unchanged-camera idempotence.
- `crescendo_grove_render_test` generates an offline atlas, attaches it as a sidecar, verifies MASK/depth-compatible impostor instance and draw statistics, exercises an off-axis angular blend render, and exercises scene serialization/collision with the Phase 5 fixture.
- `crescendo_grove_preview_test` checks the CLI's impostor metadata/PNG output and no-overwrite behavior.
- Offline rasterization uses base-color textures/factors and binary alpha cutoff at the captured LOD; it is not depth/normal-aware. Discrete atlas views and the shadowless far tier remain Phase 5 limits; Phase 8 adds stochastic angular blending between adjacent atlas views in the dedicated `grove_impostor.frag` shader using the same 4×4 screen-space dither as LOD crossfades, preserving binary alpha coverage in the opaque/MASK pass. Phase 5 streaming itself is synchronous; Phase 6 adds an optional worker-thread path documented in [Grove forest editor and GPU culling](grove-forest-editor.md). No production project changes, impostor wind animation or WebGPU impostor path is added.

Final validation in the isolated native build: **23/23 Debug tests** and **23/23 Release tests** passed, including the installed SDK check, scatter streaming, offline impostor CLI/GPU regressions, editor UI validation and lifecycle/MSAA/resource tests. Debug Vulkan synchronization validation reported no errors or hazards. Phase 6 adds GPU-driven culling and async scatter workers; see [Grove forest editor and GPU culling](grove-forest-editor.md).

## Phase 6/7 async streaming and predictive residency

- `StreamingSettings::predictiveSeconds` (scene JSON `Streaming.PredictiveSeconds`, default `1.0 s`, validated `[0, 10]`) is used with the Engine camera velocity to compute a predicted center. The lookahead vector is clamped to twice the larger load/unload radius, so respawns, teleports and frame spikes cannot schedule distant cells.
- Async candidate generation snapshots terrain/road/scatter state on the main thread and runs candidate generation on a worker. `StreamingAsyncState` exposes atomic readiness and cancellation. `StopAsyncStreaming` requests cancellation before joining; workers check cancellation between cells and inside candidate generation, keeping shutdown and job replacement bounded.
- A pending job that the camera outruns is cancelled. Completed jobs are rejected when the vegetation revision, streaming settings, cancellation flag, or camera prediction moved beyond the max load/unload radius, and a fresh job starts from the applied state. Completion never publishes stale candidates.
- Request selection prioritizes resident cells plus cells near both the current camera and predicted center, capped per recipe (`maxResidentCells * 4 + 32`) so movement does not starve new cells behind old backlog. Streaming update overloads accept an explicit camera velocity; the existing overload retains the last velocity.
- `crescendo_grove_scatter_test` now includes rapid terrain/road edit accumulation and 60/120/200/300 km/h async camera runs with direction changes, hairpins, teleport/respawn and predicted-ahead coverage checks (`CheckHighSpeedStreaming`).
- `ImpostorHysteresisMeters` stabilizes the geometric-to-impostor switch; far impostors remain shadowless and discrete-azimuth. See [Phase 7 validation](grove-phase7-validation.md) for measurements.

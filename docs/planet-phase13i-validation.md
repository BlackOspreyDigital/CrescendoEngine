# Planet Phase 13I–13M validation — remaining roadmap implementation

Date: 2027-01-01. Repository: Crescendo. This batch completes the remaining
items identified after Phase 13H: authored biome assets, dynamic Grove shared
output compaction, dedicated planet chunk GPU batching, renderer/EditorUI
planet streaming, and a planet-oriented impostor render fixture.

## 1. Implemented pieces

### 13I — Authored biome asset format

`include/crescendo/PlanetBiome.hpp` and `src/scene/PlanetBiome.cpp` add
`PlanetBiomeAsset` combining `PlanetBiomeSettings` and
`PlanetSurfaceAppearance`, with:

- `ParsePlanetBiomeAssetJson` / `SerializePlanetBiomeAssetJson`;
- `LoadPlanetBiomeAsset` / `SavePlanetBiomeAsset` through the project VFS;
- `ApplyPlanetBiomeAsset` for copying validated settings into a planet
  definition and surface appearance.

The JSON asset is schema-versioned (`PlanetBiomeAssetSchemaVersion = 1`) and
validates ids, biome ranges and surface appearance through the existing
contract validators.

### 13J — Dynamic shared Grove output-slot compaction

`src/shaders/grove_cull.comp` and `src/servers/rendering/RenderingServer.cpp`
replace fixed GPU-driven output-range reservation with a shared atomic cursor
(`hiZCounter[1]`):

- GPU-driven resident culls allocate output slots from a shared cursor and
  record the batch base with `atomicMin` into the indirect command
  `firstInstance` field.
- A new finalize dispatch (`inputKind = 9`) clamps each batch count to the
  shared buffer capacity and publishes `[firstInstance, instanceCount]` to
  every draw in the batch.
- The shared cursor is reset per shadow tile and per color cull pass with
  explicit transfer/compute barriers; dynamic culls are serialized with
  compute storage barriers so per-batch slots remain contiguous.
- Indirect draws bind the culled instance buffer at offset 0 and use the GPU
  written `firstInstance`; non-GPU/legacy paths retain their previous offset
  behavior.
- The GPU-driven eligibility no longer rejects candidates based on the sum of
  all reserved LOD/shadow ranges; actual survivors compact into the existing
  `Grove::MaxGroveInstances` backing buffer.

### 13K — Dedicated per-planet chunk GPU batching

- `include/crescendo/Vertex.hpp` adds `chunkOrigin` (location 15) with a
  matching shader input in `shader.vert` and `shadow.vert`.
- `RenderingServer` stores centered chunk geometry in
  `PlanetChunkRenderEntry` and builds per-frame shared vertex/index batches
  (`ViewFrameResources::planetBatchVertexBuffers/IndexBuffers`, bounded to
  262144 vertices / 786432 indices per frame).
- All visible chunks of one planet share one scene material/planet data slot;
  each vertex carries its planet-local chunk origin so chunk-local float
  precision is preserved.
- Shadow and color passes draw one `vkCmdDrawIndexed` per planet batch instead
  of one draw per chunk. `PlanetRenderStats` exposes `batchedChunks` and
  `batchDraws`.

### 13L — Renderer-managed planet streaming and EditorUI controls

- `VoxelPlanetComponent` now stores `PlanetChunkHierarchySettings`,
  `PlanetChunkSelectionSettings` and `PlanetStreamingSettings`, validated by
  `VoxelPlanetComponent::Validate` and persisted by the planet serializer
  (`PlanetSchemaVersion = 4`, optional `Streaming` object with legacy defaults).
- `RenderingServer` owns one `PlanetChunkStreamer` +
  `RendererPlanetChunkSink` per streaming-enabled planet, driven from the
  active camera each render, recreated on definition/hierarchy/worker changes
  and released on disable/project shutdown.
- `IRenderer::GetPlanetStreamingStats(PlanetId)` exposes live per-planet
  streaming statistics.
- EditorUI's Voxel Planet inspector adds streaming enablement, worker/pending
  limits, hierarchy/selection budgets, resident MiB, upload budget, parent
  retention and teleport controls with live resident/pending/uploaded stats.
- When streaming is enabled, the planet's static preview mesh entity is
  skipped in favor of streamed chunks.

### 13M — Planet-oriented impostor render fixture

`tests/grove_render_test.cpp` extends the existing generated-impostor render
fixture with a tilted planetary placement (`up`, `yaw`, `planetId`,
`regionId`) while `impostorDistance = 1.0`, asserting the planet-local
billboard path still renders in the expected impostor batch.

## 2. Automated validation

- `tests/planet_biome_test.cpp`: JSON/VFS biome asset save/load round-trip,
  parse rejection, apply-to-definition and surface palette checks.
- `tests/planet_contract_test.cpp`: streaming settings round-trip, schema v4
  output, legacy records without `Streaming`, and invalid streaming validation.
- `tests/grove_render_test.cpp`: planet-oriented impostor placement render
  check; run directly with `VK_LAYER_KHRONOS_validation` with no errors.
- `tests/grove_hiz_parity_test.cpp`: Hi-Z/GPU-driven pixel parity remains
  exactly zero-diff with dynamic output compaction.
- `tests/planet_preview_test.cpp`: renderer-managed runtime streaming
  (`GetPlanetStreamingStats`), dedicated batch draw counts and stream release
  after disabling streaming; existing chunk-render/lifecycle checks continue
  to pass.
- `tests/editor_ui_validation_test.cpp`: existing headless surface/biome
  inspector checks remain green; runtime streaming UI compiles and participates
  in editor lifecycle validation.
- `tests/installed_sdk_test.cmake`: validates public biome asset API and
  previous installed SDK probes.

## 3. Full validation

### Debug

Command: `cmake --build build -j$(nproc) && ctest --test-dir build --output-on-failure`

Result: **37/37 tests passed**, including all GPU/integration tests and the
installed SDK test.

`crescendo_grove_render_test` was also run directly with
`VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` with no validation errors.

### Release

Command:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DCRESCENDO_BUILD_GPU_TESTS=OFF
cmake --build build-release -j$(nproc)
ctest --test-dir build-release --output-on-failure
```

Result: **30/30 tests passed**, including the installed SDK test.

### Notes and limits

- Dedicated chunk batches are bounded per frame by their fixed vertex/index
  buffer capacities; the normal streaming budgets remain far below those
  bounds, and exceeding the bounds stops adding batches for that frame.
- Dynamic compaction shares the existing `MaxGroveInstances` backing buffer; it
  removes fixed per-LOD/shadow range reservation pressure but does not raise
  the backing allocation ceiling.
- Phase 13H and this Phase 13I–13M batch remain uncommitted for review.

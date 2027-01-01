# Planet Phase 12E validation — bounded async streaming and resource residency

Date: 2027-01-01. Repository: Crescendo. Phase 12E adds a planet-owned bounded
asynchronous chunk generation and render-thread residency controller on top of
the Phase 12D hierarchy/chunk extractor. It also adds the additive renderer
hook used to carry generated chunk handles into native GPU storage.

## 1. Implemented pieces

### Public streaming contract

New installed header: `include/crescendo/PlanetStreaming.hpp`.

- `PlanetChunkSink`: render-thread ownership boundary with
  `AcquireChunk(key, revision, vertices&&, indices&&)` and `ReleaseChunk(handle)`.
- `RendererPlanetChunkSink`: adapter over additive `IRenderer` hooks
  `acquirePlanetChunkMesh` / `releasePlanetChunkMesh`. The native
  `RenderingServer` implementation stages/releases through its existing VMA
  procedural mesh storage until the Phase 12F chunk renderer consumes the
  handles directly.
- `PlanetStreamingSettings`: worker count, bounded `maxPendingJobs`, cells per
  chunk, resident chunk/byte budgets, ready-byte/uploads-per-update budgets,
  parent retention and retirement delay.
- `PlanetStreamingStats`: revision/frame, queued/active/completed/pending
  jobs, ready/resident counts and bytes, generated/uploaded/evicted counts,
  cancellation/stale/budget rejects, deferred retirements, upload bytes,
  generation timing and peak pending/resident usage.
- `PlanetChunkStreamer`: owned by the render/main thread, with a planet-owned
  bounded worker pool (not a general job system), `SetSink`, `SetDefinition`,
  `SetSelectionSettings`, `SetStreamingSettings`, `Invalidate`,
  `Update(cameraLocalPosition)`, `Shutdown`, `Pending`, `Stats` and
  `ResidentKeys`.

### Streaming behavior

- Workers only consume immutable copied definitions/hierarchy settings and a
  `PlanetChunkKey`; they generate with the authoritative `PlanetDensityField`
  and `PlanetMeshExtractor::ExtractChunk`, then publish ownership of the mesh
  to the render thread through a completed-result queue.
- Queued + active + completed-but-unconsumed jobs are bounded by
  `maxPendingJobs`; each frame schedules nearest missing target chunks first
  using deterministic target selection/hysteresis from Phase 12D.
- `Update` drains completed results, rejects stale epoch/revision or
  no-longer-target results, bounds ready CPU bytes, uploads at most
  `maxUploadsPerUpdate` / `maxUploadBytesPerUpdate`, and releases/replaces
  handles through the render-thread sink.
- Resident chunk/byte budgets evict non-target chunks first, then retained
  parents, then the farthest target chunks. Parent retention keeps a coarse
  resident parent while target descendants are still missing.
- `Invalidate` advances revision/epoch, cancels queued jobs, discards stale
  completed/in-flight results, retires resident handles and clears target
  selection. `Shutdown` stops/joins workers, discards pending work, releases
  all resident/retired handles and is idempotent.
- Handle retirement is frame-deferred by default (`retirementDelayFrames = 1`);
  `Shutdown` flushes all handles immediately.
- `RendererPlanetChunkSink` passes moved mesh buffers to the native renderer's
  procedural GPU storage; Phase 12F will replace this staging adapter with a
  dedicated chunk buffer/batch renderer.

## 2. Automated validation

New `crescendo_planet_streaming_test` covers:

- Async completion of a deterministic selection and byte-for-byte mesh-hash
  parity with synchronous `PlanetMeshExtractor::ExtractChunk`.
- Deterministic repeated async runs, sink handle ownership, no double releases
  and clean `Shutdown`.
- Bounded pending jobs, per-update upload counts/bytes and ready/upload pacing.
- `Invalidate` revision advance, cancellation/stale-result rejection, rebuild
  of only the new-revision target and stale-revision residency rejection.
- `Shutdown` while work is pending (workers joined, no pending work, all sink
  handles released, subsequent updates rejected).
- Resident count/byte budget eviction with sink teardown, and camera-change
  eviction/retirement cleanup.

Measured Debug run summary for the default test selection:

```text
[planet-streaming] target=9 resident=9 uploaded=9 peakPending=4
                   residentBytes=456192 maxGenerationUs=11028
```

`tests/installed_sdk_test.cmake` installs `PlanetStreaming.hpp` and constructs
a streamer, then shuts it down.

## 3. Full validation

- `crescendo_planet_streaming_test`: passed.
- `crescendo_planet_chunk_test`, `crescendo_voxel_planet_test`,
  `crescendo_planet_contract_test`: passed.
- Full Debug suite: **33/33 passed**, including installed SDK.
- Full Release suite (`CRESCENDO_BUILD_GPU_TESTS=OFF`): **26/26 passed**,
  including installed SDK.
- `git diff --check`: clean.

## 4. Limitations and deferred work

- `RendererPlanetChunkSink` uses the existing procedural mesh path
  (`setProceduralMesh`), which currently waits for device idle per replacement
  and does not draw chunk sets; Phase 12F adds dedicated chunk buffers,
  batching/visibility and true per-frame GPU residency.
- `PlanetChunkStreamer` is not yet driven by a Spectra planet preview/streaming
  mode; EditorUI still uses the Phase 12A/C static preview. Integration into
  the editor/runtime loop is deferred to 12F after chunk rendering exists.
- Running extraction jobs do not abort mid-grid; cancellation prevents
  queued work and rejects in-flight stale results, bounded by `maxPendingJobs`
  and per-chunk extraction time. Collision generation hooks are not wired
  yet (Phase 12H).
- Settings changing `workerThreads` after construction leaves the existing
  worker pool size unchanged; worker topology is fixed for a streamer instance.
- Full asynchronous GPU timestamp instrumentation remains future renderer
  instrumentation; CPU generation/update latency and upload accounting are
  exposed in `PlanetStreamingStats`.

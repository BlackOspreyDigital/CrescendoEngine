# Planet Phase 13S validation — runtime planet chunk collision

Date: 2027-01-01. Repository: Crescendo. Phase 13S wires streamed planet chunk
meshes into Jolt collision at runtime, with opt-in per-planet collision
generation, schema persistence, EditorUI controls and collision diagnostics.

## 1. Implemented pieces

### Collision sink factory and renderer lifecycle

- `PlanetChunkCollisionSink` adds optional `ColliderCount()` and
  `SetReferenceFrame(...)` hooks; `PhysicsPlanetChunkCollisionSink` overrides
  both.
- `PlanetCollisionSinkFactory` is a `std::function` creating a collision sink
  for a `PlanetDefinition` and `PlanetReferenceFrame`.
- `IRenderer` adds `SetPlanetChunkCollisionSinkFactory(...)`, default no-op for
  non-native renderers.
- `RenderingServer` keeps an optional per-planet collision sink alongside the
  render sink and `PlanetChunkStreamer`:
  - opt-in via `PlanetStreamingSettings::generateCollision`;
  - recreated only when a planet's streamer runtime is rebuilt;
  - toggled at runtime through `PlanetChunkStreamer::SetCollisionSink`;
  - reference-frame changes are forwarded to live colliders;
  - clearing the factory releases collision sinks before physics teardown;
  - runtime removal resets the streamer before destroying its collision sink.
- `PlanetStreamingStats` adds `collisionChunks`, exposed by the EditorUI
  streaming diagnostics.

### Engine bridge and shutdown ordering

- `Engine::Initialize` installs a collision sink factory after
  `PhysicsServer::Initialize()`, producing `PhysicsPlanetChunkCollisionSink`
  instances bound to the Engine-owned physics server.
- `Engine::Shutdown` clears the factory before `PhysicsServer::Cleanup()`, so
  all streamed planet colliders are released while Jolt is still valid.

### Settings, persistence and editor UI

- `PlanetStreamingSettings::generateCollision` defaults to `false` to preserve
  existing scenes and streaming cost.
- `PlanetSchemaVersion` is bumped to **8**;
  `PlanetSceneSerializer` reads/writes `Planet.Streaming.GenerateCollision`,
  defaulting legacy records to disabled.
- `EditorUI` adds a `Generate Planet Collision` checkbox and shows the live
  collider count in streaming diagnostics.

## 2. Automated validation

- `tests/planet_collision_test.cpp`: existing Jolt mesh collider and raycast
  coverage continues to pass, including the new virtual sink contract.
- `tests/planet_contract_test.cpp`: collision generation round-trips through
  schema v8 while legacy schema validation remains compatible.
- `tests/engine_lifecycle_test.cpp`: drives real Engine/RenderingServer frames
  with streaming enabled and verifies:
  - planet chunk terrain becomes resident;
  - enabling collision produces non-zero `collisionChunks` while chunks remain
    resident;
  - disabling collision releases all planet chunk colliders.
- `tests/installed_sdk_test.cmake`: compiles/uses the new public streaming
  collision setting and stats field in the installed SDK probe.

## 3. Full validation

### Debug

Command: `cmake --build build -j$(nproc) && ctest --test-dir build --output-on-failure`

Result: **37/37 tests passed**, including GPU/integration tests and the
installed SDK test.

### Release

Command:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DCRESCENDO_BUILD_GPU_TESTS=OFF
cmake --build build-release -j$(nproc)
ctest --test-dir build-release --output-on-failure
```

Result: **30/30 tests passed**, including the installed SDK test.

### Notes

- Phase 13S changes are intentionally left uncommitted for review.

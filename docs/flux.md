# Flux Phase 1: native CPU effects

## Architecture and migration audit

Flux belongs in `Crescendo::Core`; `ProjectSessionContext` borrows the active Engine's runtime. Engine advances automatic instances on the main thread during Play, after session input and before session update/render extraction. Stop Play, scene replacement, and shutdown clear the runtime after the outgoing session's shutdown hook. Failed scene preflight does not clear the current scene or its effects. A successful session can destroy its own handles sooner. Headless consumers can own a standalone runtime and drive the same API without creating a scene, renderer, or window.

Arcanum's old simulator used a 120 Hz accumulator, seeded random stream, stable particle compaction, substep continuous births, and timeline-locked bursts. Flux now supplies those mechanics. Arcanum maps the rise and activation stages to one emitter's continuous window and places a burst at the start of activation. It drives manual handles with one shared Flux clock so global pause and time scale still affect all instances together. The five stages, local transforms, orbital/noise trajectory, HDR palette and V1–V3 rendering stay project-owned. Arcanum uses native callbacks for its closed-form spark motion and presents bounded Flux snapshots through its existing scene entities and shader bindings. There is no second simulator in production.

Arcanum intentionally keeps its legacy session timing: Engine caps the project frame delta at 100 ms before Arcanum scales it and passes it to its shared clock. A suspension gap can therefore contribute 100 ms (12 nominal ticks at 1×); the shared clock retains fractional time and caps catch-up at 16 ticks. Automatic Flux effects instead see the raw wall gap and discard it at or above 0.5 seconds.

## Definitions, instances and storage

An immutable definition can be shared by many instances. Each instance owns its clock, seed streams, emission credits, playback state and per-emitter storage. Handles are local to the runtime that created them and become invalid on destruction/clear; slot reuse never revives an old handle. Runtime mutation and queries are single-threaded. Native callbacks are synchronous, non-owning and must not reenter the runtime. Definition replacement with compatible emitter slots supports live authoring without rewinding a running effect.

Phase 1 uses a packed array of CPU particle records per emitter. Update and stable compaction touch most attributes together, and spawn order is observable in Arcanum's existing entity pools. A structure-of-arrays layout would split useful locality for this workload; a future SIMD/GPU backend can have its own buffers. Creation reserves configured capacity once, survivors stay in spawn order, and expiry returns space for later emission. At most as many continuous births are attempted as there are free slots, from oldest to newest among births within the maximum lifetime. An attempt can still expire at birth if it sampled a shorter lifetime. Excess events are dropped, fractional spawn credit is retained, and nothing accumulates into a later burst. Render samples are separate from simulation storage.

## Scheduling and renderer boundary

The pipeline is instance/emitter setup, timeline scheduling, spawn/initialization, particle update and expiration, then explicit extraction. Built-in initialization uses position, velocity and lifetime ranges; updates use constant acceleration, linear drag, a linear size ramp and a color ramp. Optional C++ callbacks allow project-owned initialization and motion without introducing a graph or serializable callback format.

Automatic effects advance at 120 Hz, up to 16 ticks per frame. The clock applies time scale before capping the tick count. Excess whole ticks are dropped; wall deltas at or above 0.5 seconds are ignored as suspension gaps, even at low time scale. The fractional remainder survives pauses, suspension, and time-scale changes, but resets on stop/restart. No ticks are accrued while paused or stopped. A caller may instead create manual effects and drive explicit batches of at most 16 ticks for a replay or for a group with one shared clock. Determinism requires identical definition/parameter changes at the same ticks and the same executable/floating-point environment. Frame sequences that drop different amounts of time do not represent identical playback.

Looping wraps emission windows without killing existing particles or reseeding. A loop must be at least one tick long. A one-shot stops emitting at its cycle end and stays at that timeline time while draining already-live particles. Each emitter has an independent continuous emission window and seed stream. Timed burst slots can occur at the cycle end and are evaluated after continuous births at that boundary. Live definition replacement keeps the number of emitters, their reserved capacities and the number of burst slots unchanged; already fired slots do not fire again until the next loop. Changing the capacity limit trims newest particles first and does not reallocate.

Extraction copies up to the caller's capacity, reports the full live count and preserves emitter and spawn order. It exposes CPU positions, color, size, rotation, and age, not mesh handles, descriptors, Vulkan objects, or storage aliases. Snapshot data remains caller-owned; production rendering stays with the project or renderer. Future billboards, mesh particles and ribbons should consume renderer-owned per-frame buffers, written only after that frame's fence; GPU simulation will additionally need a declared compute-to-draw dependency, per-resource completion, quota/overflow policy, and teardown/swapchain handling. This phase submits no GPU work and changes no renderer synchronization.

## SDK example

Link `Crescendo::Core` (or `Crescendo::SpectraHost` for a gameplay host) from `find_package(Crescendo CONFIG REQUIRED)`.

```cpp
#include <crescendo/Flux.hpp>
#include <array>

namespace Flux = Crescendo::Flux;

// Create and Play from ProjectSession::Initialize, using context.flux.
Flux::EffectHandle BeginSparks(Flux::Runtime& runtime) {
    Flux::EmitterDefinition sparks;
    sparks.capacity = 64;
    sparks.rate = 18;
    sparks.bursts = {{0.0, 10}};
    sparks.velocityMin = {-1.0f, -1.0f, 2.0f};
    sparks.velocityMax = {1.0f, 1.0f, 4.0f};
    sparks.gravity = {0.0f, 0.0f, -4.0f};
    sparks.lifetimeMin = 0.5f;
    sparks.lifetimeMax = 1.0f;
    sparks.startSize = 0.10f;
    sparks.endSize = 0.03f;
    std::vector<Flux::EmitterDefinition> emitters;
    emitters.push_back(std::move(sparks));
    auto definition = std::make_shared<const Flux::EffectDefinition>(2.0, false, std::move(emitters));
    auto handle = runtime.Create(definition, {42});
    runtime.Play(handle);
    return handle;
}

// In ProjectSession::Update, sample the state Engine just advanced.
// Keep the array with the session and reuse it for each frame.
Flux::Extraction ReadSparks(const Flux::Runtime& runtime, Flux::EffectHandle handle,
                           std::array<Flux::ParticleRenderData, 64>& particles) {
    return runtime.Extract(handle, particles.data(), particles.size());
}
```

Use only the first `written` records. Compare `written` with `total` to detect truncation. A stale or foreign handle cannot mutate another effect; its status is absent and extraction returns zero records. `Destroy` releases an effect immediately. `Stop` clears particles but retains the allocation for reuse. Use `Pause`/`Resume` to keep live particles and timeline time unchanged. For a standalone CPU harness, call `AdvanceFrame` directly on the runtime you own.

## Limits and editor path

Flux has no automatic draw submission, collision, depth sorting, serialization, renderer interpolation, graph compiler, or GPU backend in Phase 1. The base update uses semi-implicit integration with optional linear drag, and supports a linear size ramp and uniformly spaced color keys. Native callbacks can replace motion and consume an instance-owned project context, but cannot modify runtime-owned age, lifetime or seed. Their data must outlive registered instances, and callbacks must not mutate the runtime. A future editor can construct the same definitions from asset data and preview changes by replacing compatible snapshots or explicitly restarting; no editor state belongs in particle storage.

#include <crescendo/Flux.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string_view>

using namespace Crescendo::Flux;

namespace {

constexpr float TickTime = FixedStepClock::StepSeconds;

void Require(bool value, const char* message) {
    if (!value) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

bool Near(double a, double b) { return std::abs(a - b) < 1.0e-6; }

auto Definition(double duration, bool loop, std::vector<EmitterDefinition> emitters) {
    return std::make_shared<const EffectDefinition>(duration, loop, std::move(emitters));
}

EffectHandle Play(Runtime& runtime, const std::shared_ptr<const EffectDefinition>& definition,
                  const EffectParameters& parameters = {}, Drive drive = Drive::Automatic) {
    const auto handle = runtime.Create(definition, parameters, drive);
    Require(runtime.Play(handle), "could not start fixture effect");
    return handle;
}

bool Same(const ParticleRenderData& a, const ParticleRenderData& b) {
    return a.position == b.position && a.color == b.color && a.size == b.size && a.rotation == b.rotation &&
           a.age == b.age && a.lifetime == b.lifetime && a.emitter == b.emitter;
}

void Determinism() {
    Runtime runtime;
    EmitterDefinition emitter;
    emitter.rate = 51.0;
    emitter.bursts = {{0.0, 5}, {0.75, 8}};
    emitter.velocityMin = {-1.0f, -1.0f, 0.0f};
    emitter.velocityMax = {1.0f, 1.0f, 2.0f};
    emitter.lifetimeMin = 0.5f;
    emitter.lifetimeMax = 1.5f;
    const auto definition = Definition(1.0, true, {emitter});
    std::array<ParticleRenderData, 256> reference{};
    std::size_t referenceCount = 0;
    double referenceTime = 0.0;
    for (const auto& [fps, seed] : std::array<std::pair<int, unsigned>, 3>{{{30, 8}, {144, 8}, {144, 9}}}) {
        const auto effect = Play(runtime, definition, {seed});
        for (int i = 0; i < fps * 2; ++i) runtime.AdvanceFrame(1.0f / fps);
        std::array<ParticleRenderData, 256> particles{};
        const auto count = runtime.Extract(effect, particles.data(), particles.size()).written;
        Require(count > 0, "replay did not leave live particles");
        if (fps == 30) {
            reference = particles;
            referenceCount = count;
            referenceTime = runtime.Status(effect)->time;
        } else if (seed == 8) {
            Require(runtime.Status(effect)->time == referenceTime && count == referenceCount, "frame rate changed timeline or count");
            for (std::size_t i = 0; i < count; ++i) Require(Same(particles[i], reference[i]), "same-seed replay changed a particle");
        } else {
            Require(!Same(particles[0], reference[0]), "changing the seed did not change the particle stream");
        }
        runtime.Destroy(effect);
    }
}

void EmittersAndParameters() {
    Runtime runtime;
    EmitterDefinition early;
    early.capacity = 8;
    early.bursts = {{0.0, 2}};
    early.rate = 120.0;
    early.gravity = {0.0f, 0.0f, -4.0f};
    early.velocityMin = early.velocityMax = {2.0f, 0.0f, 0.0f};
    early.linearDrag = 6.0f;
    early.angularVelocity = 3.0f;
    early.lifetimeMin = early.lifetimeMax = 4 * TickTime;
    early.startSize = 4.0f;
    early.endSize = 0.0f;
    early.colorOverLife = {glm::vec4(1.0f), glm::vec4(0.0f)};
    EmitterDefinition delayed;
    delayed.startDelay = 2 * TickTime;
    delayed.bursts = {{delayed.startDelay, 1}};
    const auto definition = Definition(4 * TickTime, false, {early, delayed});
    EffectParameters parameters{10, 1.0f, 0.0f, {10.0f, 0.0f, 0.0f}};
    const auto a = Play(runtime, definition, {}, Drive::Manual);
    const auto b = Play(runtime, definition, parameters, Drive::Manual);
    Require(runtime.Tick(a) && runtime.Tick(b), "manual tick rejected");
    std::array<ParticleRenderData, 8> particles{};
    auto result = runtime.Extract(a, particles.data(), particles.size());
    Require(result.total == 3 && result.written == 3 && particles[2].emitter == 0, "delayed emitter spawned early");
    const auto& p = particles[0];
    Require(p.position.x > 0.0f && p.position.x < 2.0f * TickTime && p.position.z < 0.0f &&
            Near(p.rotation, 3 * TickTime) && Near(p.size, 3) && Near(p.color.r, 0.75),
            "motion, drag, gravity, angular velocity or lifetime ramps were not applied");
    Require(runtime.Extract(b, particles.data(), 2).total == 2 && particles[0].position.x > 10.0f,
            "instance emission rate/origin changed the wrong effect");
    runtime.Tick(a);
    Require(runtime.Extract(a, particles.data(), particles.size()).total == 5 &&
            particles[4].emitter == 1 && particles[4].age == 0.0f, "delayed burst missed its boundary");
    Require(runtime.Status(b)->particles == 2 && Near(runtime.Status(b)->time, TickTime), "instances shared clock or storage");
    runtime.Tick(a, 2);
    Require(runtime.Status(a)->playback == Playback::Playing && Near(runtime.Status(a)->time, 4 * TickTime),
            "one-shot did not clamp while draining");
    for (int i = 0; i < 8; ++i) runtime.Tick(a, FixedStepClock::MaxTicks);
    Require(runtime.Status(a)->playback == Playback::Finished && runtime.Status(a)->particles == 0,
            "one-shot failed to expire all particles");
}

void Capacity() {
    Runtime runtime;
    EmitterDefinition emitter;
    emitter.capacity = 2;
    emitter.bursts = {{0.0, 20}};
    emitter.rate = 120.0;
    emitter.lifetimeMin = emitter.lifetimeMax = 2.5f * TickTime;
    const auto effect = Play(runtime, Definition(10 * TickTime, false, {emitter}), {}, Drive::Manual);
    std::array<ParticleRenderData, 2> samples{};
    samples[1].size = -1.0f;
    const auto extracted = runtime.Extract(effect, samples.data(), 1);
    Require(extracted.total == 2 && extracted.written == 1 && samples[1].size == -1.0f, "burst or extraction overran capacity");
    Require(runtime.Extract(effect, nullptr, 99).total == 2 && runtime.Extract(effect, nullptr, 99).written == 0,
            "count-only extraction consumed output capacity");
    runtime.Tick(effect, 2);
    Require(runtime.Status(effect)->particles == 2, "saturated continuous emission displaced existing particles");
    runtime.Tick(effect);
    Require(runtime.Extract(effect, samples.data(), 2).total == 1 && samples[0].age < TickTime,
            "recycling failed, or dropped spawn events accumulated into a backlog");
    runtime.Tick(effect);
    Require(runtime.Status(effect)->particles == 2, "expired particle slots were not reusable");
    Require(runtime.SetCapacity(effect, 0, 1) && runtime.SetCapacity(effect, 0, 2) &&
            runtime.Status(effect)->particles == 1 && !runtime.SetCapacity(effect, 0, 3),
            "live capacity changes revived trimmed particles or exceeded the reservation");
}

void TimingAndHandles() {
    Runtime runtime;
    EmitterDefinition emitter;
    emitter.bursts = {{0.0, 1}};
    emitter.lifetimeMin = emitter.lifetimeMax = 10.0f;
    const auto definition = Definition(1.0, true, {emitter});
    const auto effect = Play(runtime, definition, {7, 0.5f});
    runtime.AdvanceFrame(TickTime);
    Require(runtime.Status(effect)->time == 0.0, "half tick advanced time early");
    runtime.Pause(effect);
    runtime.AdvanceFrame(0.25f);
    Require(runtime.Status(effect)->playback == Playback::Paused && runtime.Status(effect)->time == 0.0,
            "paused playback accrued time");
    runtime.Resume(effect);
    runtime.AdvanceFrame(TickTime);
    Require(Near(runtime.Status(effect)->time, TickTime), "resume lost the fractional clock");
    runtime.SetParameters(effect, {7, 2.0f});
    runtime.AdvanceFrame(TickTime);
    Require(Near(runtime.Status(effect)->time, 3 * TickTime), "time-scale edit reset or ignored the clock");
    runtime.AdvanceFrame(0.25f);
    const double capped = (3 + FixedStepClock::MaxTicks) * TickTime;
    Require(Near(runtime.Status(effect)->time, capped), "large delta did not enforce catch-up cap");
    runtime.AdvanceFrame(15.0f);
    runtime.AdvanceFrame(std::numeric_limits<float>::infinity());
    runtime.AdvanceFrame(0.0f);
    Require(Near(runtime.Status(effect)->time, capped), "suspension or invalid delta advanced time");
    runtime.AdvanceFrame(TickTime * 0.5f);
    Require(Near(runtime.Status(effect)->time, capped + TickTime), "dropped ticks ran on a later frame");
    runtime.Stop(effect);
    Require(runtime.Status(effect)->playback == Playback::Stopped && runtime.Status(effect)->particles == 0 &&
            runtime.Status(effect)->time == 0.0, "Stop did not reset playback");
    runtime.Restart(effect);
    Require(runtime.Status(effect)->particles == 1 && runtime.Status(effect)->time == 0.0, "Restart did not re-emit the zero-time burst");

    Runtime other;
    const auto foreign = Play(other, definition);
    Require(!runtime.Destroy(foreign) && !runtime.Play({}) && !runtime.Tick(effect), "invalid or wrong-drive handle accepted");
    Require(runtime.Destroy(effect), "live handle could not be destroyed");
    const auto recycled = Play(runtime, definition);
    Require(!runtime.Status(effect) && !runtime.Destroy(effect) && runtime.Extract(effect, nullptr, 0).total == 0 &&
            runtime.Status(recycled)->particles == 1, "recycled runtime slot revived a stale handle");
    runtime.Clear();
    const auto empty = Play(runtime, Definition(0.0, false, {}));
    Require(!runtime.Status(recycled) && runtime.Status(empty)->playback == Playback::Finished &&
            runtime.Extract(empty, nullptr, 0).total == 0, "Clear or empty one-shot did not finish safely");
}

void EmptyBurstMotion() {
    Runtime runtime;
    EmitterDefinition emitter;
    emitter.bursts = {{0.0, 1}};
    emitter.velocityMin = emitter.velocityMax = {2.0f, 0.0f, 0.0f};
    emitter.gravity.z = -9.8f;
    emitter.linearDrag = 6.0f;
    const auto control = Play(runtime, Definition(1.0, false, {emitter}), {}, Drive::Manual);
    emitter.bursts.push_back({TickTime / 2, 0});
    const auto empty = Play(runtime, Definition(1.0, false, {emitter}), {}, Drive::Manual);
    runtime.Tick(control);
    runtime.Tick(empty);
    ParticleRenderData a{}, b{};
    Require(runtime.Extract(control, &a, 1).total == 1 && runtime.Extract(empty, &b, 1).total == 1 &&
            Same(a, b) && b.position.z < 0.0f && b.position.x < 2.0f * TickTime,
            "an empty burst changed motion under gravity and drag");

    emitter.bursts.back().count = 1;
    Require(runtime.ReplaceDefinition(empty, Definition(1.0, false, {emitter})), "burst edit rejected");
    runtime.Tick(empty, 0);
    Require(runtime.Status(empty)->particles == 1, "editing a delivered empty burst fired it again");
    runtime.Restart(empty);
    runtime.Tick(empty);
    Require(runtime.Status(empty)->particles == 2, "restart did not rearm the edited burst");
}

void ParticleSeeds() {
    struct Probe {
        mutable std::array<std::uint32_t, 4> seeds{};
        mutable std::array<float, 4> draws{};
        mutable std::size_t count = 0;
    };
    Probe probe;
    Runtime runtime;
    EmitterDefinition emitter;
    emitter.bursts = {{0.0, 4}};
    emitter.modules.initialize = [](Particle& particle, const SpawnContext& context) noexcept {
        const auto& sink = *static_cast<const Probe*>(context.userData);
        sink.seeds[sink.count] = particle.seed;
        sink.draws[sink.count++] = context.random.Next();
    };
    const auto effect = runtime.Create(Definition(1.0, false, {emitter}), {17}, Drive::Manual, &probe);
    Require(runtime.Play(effect) && probe.count == 4, "fixed-range seed fixture did not spawn");
    RandomStream original(17);
    for (std::size_t i = 0; i < probe.count; ++i) {
        Require(probe.draws[i] == original.Next(), "particle seed generation changed emitter sampling");
        for (std::size_t j = 0; j < i; ++j)
            Require(probe.seeds[i] != probe.seeds[j], "fixed-range particles shared a seed");
    }
    const auto initial = probe.seeds;
    probe.count = 0;
    Require(runtime.Restart(effect) && probe.count == 4 && probe.seeds == initial,
            "particle seeds did not replay deterministically");
}

void Benchmark() {
    for (const std::size_t count : {96, 1024, 8192}) {
        Runtime runtime;
        EmitterDefinition emitter;
        emitter.capacity = count;
        emitter.bursts = {{0.0, count}};
        emitter.lifetimeMin = emitter.lifetimeMax = 10.0f;
        emitter.gravity.z = -9.8f;
        emitter.linearDrag = 0.1f;
        emitter.colorOverLife = {glm::vec4(1.0f), glm::vec4(0.0f)};
        const auto effect = Play(runtime, Definition(5.0, false, {emitter}), {}, Drive::Manual);
        constexpr int ticks = 240;
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < ticks; ++i) runtime.Tick(effect);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        Require(runtime.Status(effect)->particles == count, "benchmark did not retain the requested population");
        std::cout << count << " live: " << std::chrono::duration<double, std::micro>(elapsed).count() / ticks
                  << " us/tick (CPU simulation only)\n";
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--benchmark") {
        Benchmark();
        return 0;
    }
    Determinism();
    EmittersAndParameters();
    Capacity();
    TimingAndHandles();
    EmptyBurstMotion();
    ParticleSeeds();
    return 0;
}

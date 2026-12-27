#include <crescendo/Flux.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>
#include <glm/common.hpp>

namespace Crescendo::Flux {

unsigned FixedStepClock::Consume(float frameDelta, float timeScale) {
    if (!(frameDelta > 0.0f && frameDelta < SuspensionSeconds && timeScale > 0.0f) ||
        !std::isfinite(timeScale)) return 0;
    const double accumulated = remainder_ + static_cast<double>(frameDelta) * timeScale * 120.0;
    // Float frame lengths can land just below a tick. Keep signed rounding error;
    // discard only whole ticks above the catch-up limit, never carry a backlog.
    const double ticks = std::floor(accumulated + 1.0e-4);
    remainder_ = accumulated - ticks;
    return static_cast<unsigned>(std::min(ticks, static_cast<double>(MaxTicks)));
}

void FixedStepClock::Reset() {
    remainder_ = 0.0;
}

float RandomStream::Next() {
    state_ = state_ * 1664525u + 1013904223u;
    return static_cast<float>(state_ >> 8) * (1.0f / 16777216.0f);
}

namespace {

bool Finite(glm::vec3 value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool Valid(const EffectParameters& p) {
    return std::isfinite(p.timeScale) && p.timeScale >= 0.0f &&
           std::isfinite(p.rateScale) && p.rateScale >= 0.0f && Finite(p.origin);
}

bool Valid(const EffectDefinition& definition) {
    // At most one full repeat of a looping timeline within any fixed tick.
    if (!std::isfinite(definition.duration) ||
        definition.duration < (definition.looping ? FixedStepClock::StepSeconds : 0.0)) return false;
    for (const auto& e : definition.emitters) {
        if (!std::isfinite(e.startDelay) || e.startDelay < 0.0 ||
            !(e.emissionEnd >= e.startDelay) || !(e.rate >= 0.0 && e.rate <= std::numeric_limits<float>::max()) ||
            !std::isfinite(e.linearDrag) || e.linearDrag < 0.0f ||
            !std::isfinite(e.lifetimeMax) || !(e.lifetimeMin > 0.0f && e.lifetimeMin <= e.lifetimeMax) ||
            !Finite(e.positionMin) || !Finite(e.positionMax) || !Finite(e.velocityMin) || !Finite(e.velocityMax) ||
            !Finite(e.gravity) || !std::isfinite(e.angularVelocity) ||
            !std::isfinite(e.startSize) || !std::isfinite(e.endSize)) return false;
        for (glm::length_t axis = 0; axis < 3; ++axis) {
            if (e.positionMin[axis] > e.positionMax[axis] || e.velocityMin[axis] > e.velocityMax[axis]) return false;
        }
        for (const auto& color : e.colorOverLife) {
            if (!Finite(glm::vec3(color)) || !std::isfinite(color.a)) return false;
        }
        double previous = e.startDelay;
        for (const auto& burst : e.bursts) {
            if (!(burst.time >= previous && burst.time <= definition.duration)) return false;
            previous = burst.time;
        }
    }
    return true;
}

struct EmitterInstance {
    std::vector<Particle> particles;
    std::size_t capacity = 0;
    std::size_t nextBurst = 0;
    double credit = 0.0;
    RandomStream random;
    std::uint32_t particleSeed = 0;

    std::uint32_t NextParticleSeed() {
        // Mix a separate counter so seed generation never consumes sampling draws.
        auto value = (particleSeed += 0x9e3779b9u);
        value = (value ^ (value >> 16)) * 0x85ebca6bu;
        value = (value ^ (value >> 13)) * 0xc2b2ae35u;
        return value ^ (value >> 16);
    }

    void Reset(std::uint32_t seed) {
        particles.clear();
        nextBurst = 0;
        credit = 0.0;
        random = RandomStream(seed);
        particleSeed = seed;
    }
};

struct EffectInstance {
    std::shared_ptr<const EffectDefinition> definition;
    std::vector<EmitterInstance> emitters;
    EffectParameters parameters;
    Drive drive;
    const void* userData;
    FixedStepClock clock;
    Playback playback = Playback::Stopped;
    double time = 0.0;

    void Stop() {
        playback = Playback::Stopped;
        time = 0.0;
        clock.Reset();
        for (std::size_t i = 0; i < emitters.size(); ++i) {
            emitters[i].Reset(parameters.seed + static_cast<std::uint32_t>(i) * 0x9e3779b9u);
        }
    }
};

float Sample(RandomStream& random, float min, float max) {
    return min == max ? min : glm::mix(min, max, random.Next());
}

glm::vec3 Sample(RandomStream& random, const glm::vec3& min, const glm::vec3& max) {
    return {Sample(random, min.x, max.x), Sample(random, min.y, max.y), Sample(random, min.z, max.z)};
}

void Update(Particle& p, const EmitterDefinition& definition, float elapsed, const void* userData) {
    const float progress = static_cast<float>(p.age) / p.lifetime;
    p.size = glm::mix(definition.startSize, definition.endSize, progress);
    const auto& colors = definition.colorOverLife;
    if (colors.empty()) {
        p.color = glm::vec4(1.0f);
    } else if (colors.size() == 1) {
        p.color = colors.front();
    } else {
        const auto last = colors.size() - 1;
        const float key = progress * static_cast<float>(last);
        const auto i = std::min(static_cast<std::size_t>(key), last - 1);
        p.color = glm::mix(colors[i], colors[i + 1], key - static_cast<float>(i));
    }
    if (definition.modules.motion) {
        definition.modules.motion(p, elapsed, userData);
    } else if (elapsed > 0.0f) {
        p.velocity += p.acceleration * elapsed;
        if (definition.linearDrag > 0.0f) p.velocity /= 1.0f + definition.linearDrag * elapsed;
        p.position += p.velocity * elapsed;
        p.rotation += p.angularVelocity * elapsed;
    }
}

void Spawn(EmitterInstance& e, const EmitterDefinition& definition, const EffectInstance& effect,
           bool burst, double age) {
    const float lifetime = Sample(e.random, definition.lifetimeMin, definition.lifetimeMax);
    if (age >= lifetime) return;

    auto& p = e.particles.emplace_back();
    p.seed = e.NextParticleSeed();
    p.age = age;
    p.lifetime = lifetime;
    p.position = effect.parameters.origin + Sample(e.random, definition.positionMin, definition.positionMax);
    p.velocity = Sample(e.random, definition.velocityMin, definition.velocityMax);
    p.acceleration = definition.gravity;
    p.angularVelocity = definition.angularVelocity;
    if (definition.modules.initialize) definition.modules.initialize(p, {e.random, burst, effect.userData});
    Update(p, definition, static_cast<float>(age), effect.userData);
}

void EmitContinuous(EmitterInstance& e, const EmitterDefinition& definition, const EffectInstance& effect,
                    double rate, double elapsed) {
    if (rate == 0.0) return;
    const double accrued = e.credit + elapsed * rate;
    const double wholeEvents = std::floor(accrued);
    e.credit = accrued - wholeEvents;
    if (wholeEvents == 0.0 || e.particles.size() == e.capacity) return;

    // Discard possible births older than even the longest lifetime, then bound
    // attempts by free slots. Range-sampled short lifetimes can expire within the step.
    const double livingEvents = std::ceil(definition.lifetimeMax * rate - e.credit);
    const auto births = static_cast<std::size_t>(std::min({wholeEvents, std::max(0.0, livingEvents),
                                                        static_cast<double>(e.capacity - e.particles.size())}));
    for (auto left = births; left > 0; --left) {
        const double age = (e.credit + static_cast<double>(left - 1)) / rate;
        Spawn(e, definition, effect, false, age);
    }
}

void AdvanceParticles(EmitterInstance& e, const EmitterDefinition& definition, const void* userData, double elapsed) {
    if (elapsed <= 0.0) return;
    std::size_t alive = 0;
    for (std::size_t i = 0; i < e.particles.size(); ++i) {
        const double age = e.particles[i].age + elapsed;
        if (age >= e.particles[i].lifetime) continue;
        if (i != alive) e.particles[alive] = e.particles[i];
        auto& p = e.particles[alive++];
        p.age = age;
        Update(p, definition, static_cast<float>(elapsed), userData);
    }
    e.particles.resize(alive);
}

void AdvanceEmitter(EmitterInstance& e, const EmitterDefinition& definition, const EffectInstance& effect,
                    double time, double elapsed, double end) {
    const auto& bursts = definition.bursts;
    const double rate = definition.rate * effect.parameters.rateScale;
    for (;;) {
        while (e.nextBurst < bursts.size() && bursts[e.nextBurst].time <= time) {
            const auto births = std::min(bursts[e.nextBurst++].count, e.capacity - e.particles.size());
            for (std::size_t i = 0; i < births; ++i) Spawn(e, definition, effect, true, 0.0);
        }
        if (elapsed <= 0.0) return;

        double boundary = end;
        if (time < definition.startDelay) boundary = std::min(boundary, definition.startDelay);
        else if (time < definition.emissionEnd) boundary = std::min(boundary, definition.emissionEnd);
        // Empty bursts are still delivered at their scheduled time, but do not split motion.
        for (auto i = e.nextBurst; i < bursts.size() && bursts[i].time < boundary; ++i) {
            if (bursts[i].count != 0) {
                boundary = bursts[i].time;
                break;
            }
        }
        const double delta = boundary == end ? elapsed : boundary - time;
        AdvanceParticles(e, definition, effect.userData, delta);
        if (time >= definition.startDelay && time < definition.emissionEnd) EmitContinuous(e, definition, effect, rate, delta);
        if (boundary == end) {
            time = end;
            elapsed = 0.0;
        } else {
            time = boundary;
            elapsed -= delta;
        }
    }
}

void Advance(EffectInstance& effect, double elapsed) {
    const auto& definition = *effect.definition;
    for (;;) {
        const double untilEnd = std::max(0.0, definition.duration - effect.time);
        const double delta = std::min(elapsed, untilEnd);
        const double end = delta == untilEnd ? definition.duration : effect.time + delta;
        for (std::size_t i = 0; i < effect.emitters.size(); ++i) {
            AdvanceEmitter(effect.emitters[i], definition.emitters[i], effect, effect.time, delta, end);
        }
        effect.time = end;
        if (delta != untilEnd) return;
        elapsed -= delta;

        if (!definition.looping) {
            bool alive = false;
            for (std::size_t i = 0; i < effect.emitters.size(); ++i) {
                auto& e = effect.emitters[i];
                AdvanceParticles(e, definition.emitters[i], effect.userData, elapsed);
                alive |= !e.particles.empty();
            }
            if (!alive) effect.playback = Playback::Finished;
            return;
        }
        effect.time = 0.0;
        for (auto& e : effect.emitters) e.nextBurst = 0;
    }
}

void RestartInstance(EffectInstance& effect) {
    effect.Stop();
    effect.playback = Playback::Playing;
    Advance(effect, 0.0);
}

void RunTicks(EffectInstance& effect, unsigned ticks) {
    if (effect.playback != Playback::Playing) return;
    if (ticks == 0) Advance(effect, 0.0);
    for (unsigned i = 0; i < ticks && effect.playback == Playback::Playing; ++i) {
        Advance(effect, FixedStepClock::StepSeconds);
    }
}

constexpr std::size_t NoSlot = std::numeric_limits<std::size_t>::max();
std::atomic<std::uint64_t> nextOwner{1};

} // namespace

struct Runtime::State {
    struct Slot {
        std::optional<EffectInstance> effect;
        std::size_t next = NoSlot;
        std::uint64_t serial = 0;
    };

    const std::uint64_t owner = nextOwner.fetch_add(1, std::memory_order_relaxed);
    std::uint64_t nextSerial = 1;
    std::size_t freeSlot = NoSlot;
    std::vector<Slot> slots;

    EffectInstance* Lookup(EffectHandle handle) {
        if (!handle || handle.owner_ != owner || handle.slot_ >= slots.size()) return nullptr;
        auto& slot = slots[handle.slot_];
        return slot.serial == handle.serial_ && slot.effect ? &*slot.effect : nullptr;
    }
};

Runtime::Runtime() : state_(std::make_unique<State>()) {}
Runtime::~Runtime() = default;

EffectHandle Runtime::Create(std::shared_ptr<const EffectDefinition> definition, const EffectParameters& parameters,
                             Drive drive, const void* userData) {
    if (!definition || !Valid(*definition) || !Valid(parameters)) return {};
    EffectInstance effect{std::move(definition), {}, parameters, drive, userData, {}};
    effect.emitters.resize(effect.definition->emitters.size());
    for (std::size_t i = 0; i < effect.emitters.size(); ++i) {
        auto& e = effect.emitters[i];
        e.capacity = effect.definition->emitters[i].capacity;
        e.particles.reserve(e.capacity);
    }

    auto& state = *state_;
    EffectHandle handle;
    handle.owner_ = state.owner;
    handle.serial_ = state.nextSerial++;
    if (state.freeSlot == NoSlot) {
        handle.slot_ = state.slots.size();
        state.slots.push_back({std::move(effect), NoSlot, handle.serial_});
    } else {
        handle.slot_ = state.freeSlot;
        auto& slot = state.slots[handle.slot_];
        state.freeSlot = slot.next;
        slot.effect.emplace(std::move(effect));
        slot.serial = handle.serial_;
    }
    return handle;
}

bool Runtime::Destroy(EffectHandle handle) {
    auto& state = *state_;
    if (!state.Lookup(handle)) return false;
    auto& slot = state.slots[handle.slot_];
    slot.effect.reset();
    slot.next = state.freeSlot;
    state.freeSlot = handle.slot_;
    return true;
}

void Runtime::Clear() {
    state_->slots.clear();
    state_->freeSlot = NoSlot;
}

bool Runtime::Play(EffectHandle handle) {
    auto* effect = state_->Lookup(handle);
    if (!effect) return false;
    if (effect->playback == Playback::Stopped || effect->playback == Playback::Finished) RestartInstance(*effect);
    return true;
}

bool Runtime::Pause(EffectHandle handle) {
    auto* effect = state_->Lookup(handle);
    if (!effect) return false;
    if (effect->playback == Playback::Playing) effect->playback = Playback::Paused;
    return true;
}

bool Runtime::Resume(EffectHandle handle) {
    auto* effect = state_->Lookup(handle);
    if (!effect) return false;
    if (effect->playback == Playback::Paused) effect->playback = Playback::Playing;
    return true;
}

bool Runtime::Stop(EffectHandle handle) {
    auto* effect = state_->Lookup(handle);
    if (!effect) return false;
    effect->Stop();
    return true;
}

bool Runtime::Restart(EffectHandle handle) {
    auto* effect = state_->Lookup(handle);
    if (!effect) return false;
    RestartInstance(*effect);
    return true;
}

bool Runtime::SetParameters(EffectHandle handle, const EffectParameters& parameters) {
    auto* effect = state_->Lookup(handle);
    if (!effect || !Valid(parameters)) return false;
    effect->parameters = parameters;
    return true;
}

bool Runtime::ReplaceDefinition(EffectHandle handle, std::shared_ptr<const EffectDefinition> definition) {
    auto* effect = state_->Lookup(handle);
    if (!effect || !definition || !Valid(*definition)) return false;
    const auto& current = effect->definition->emitters;
    if (current.size() != definition->emitters.size()) return false;
    for (std::size_t i = 0; i < current.size(); ++i) {
        const auto& replacement = definition->emitters[i];
        if (current[i].capacity != replacement.capacity || current[i].bursts.size() != replacement.bursts.size()) return false;
    }
    effect->definition = std::move(definition);
    return true;
}

bool Runtime::SetCapacity(EffectHandle handle, std::size_t emitter, std::size_t limit) {
    auto* effect = state_->Lookup(handle);
    if (!effect || emitter >= effect->emitters.size() || limit > effect->definition->emitters[emitter].capacity) return false;
    auto& e = effect->emitters[emitter];
    e.capacity = limit;
    if (e.particles.size() > limit) e.particles.resize(limit);
    return true;
}

std::optional<EffectStatus> Runtime::Status(EffectHandle handle) const {
    const auto* effect = state_->Lookup(handle);
    if (!effect) return std::nullopt;
    std::size_t count = 0;
    for (const auto& e : effect->emitters) count += e.particles.size();
    return EffectStatus{effect->playback, effect->time, count};
}

Extraction Runtime::Extract(EffectHandle handle, ParticleRenderData* destination, std::size_t capacity) const {
    const auto* effect = state_->Lookup(handle);
    Extraction result{};
    if (!effect) return result;
    if (!destination) capacity = 0;
    for (std::size_t i = 0; i < effect->emitters.size(); ++i) {
        const auto& particles = effect->emitters[i].particles;
        result.total += particles.size();
        const auto count = std::min(particles.size(), capacity - result.written);
        for (std::size_t j = 0; j < count; ++j) {
            const auto& p = particles[j];
            destination[result.written++] = {p.position, p.color, p.size, p.rotation, static_cast<float>(p.age), p.lifetime, i};
        }
    }
    return result;
}

void Runtime::AdvanceFrame(float frameDelta) {
    for (auto& slot : state_->slots) {
        if (!slot.effect) continue;
        auto& effect = *slot.effect;
        if (effect.drive != Drive::Automatic || effect.playback != Playback::Playing) continue;
        const unsigned ticks = effect.clock.Consume(frameDelta, effect.parameters.timeScale);
        if (ticks) RunTicks(effect, ticks);
    }
}

bool Runtime::Tick(EffectHandle handle, unsigned ticks) {
    auto* effect = state_->Lookup(handle);
    if (!effect || effect->drive != Drive::Manual || ticks > FixedStepClock::MaxTicks) return false;
    RunTicks(*effect, ticks);
    return true;
}

} // namespace Crescendo::Flux

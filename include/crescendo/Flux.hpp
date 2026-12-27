#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <utility>
#include <vector>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace Crescendo::Flux {

class FixedStepClock {
public:
    static constexpr float StepSeconds = 1.0f / 120.0f;
    static constexpr unsigned MaxTicks = 16;
    static constexpr float SuspensionSeconds = 0.5f;

    unsigned Consume(float frameDelta, float timeScale = 1.0f);
    void Reset();

private:
    double remainder_ = 0.0;
};

class RandomStream {
public:
    explicit RandomStream(std::uint32_t seed = 0) : state_(seed) {}
    std::uint32_t State() const { return state_; }
    float Next(); // Uniform in [0, 1).

private:
    std::uint32_t state_;
};

// Callback-facing record, not a GPU format or a storage reference for consumers.
struct Particle {
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
    glm::vec3 acceleration{0.0f};
    double age = 0.0;
    float lifetime = 1.0f;
    glm::vec4 color{1.0f};
    float size = 1.0f;
    float rotation = 0.0f;
    float angularVelocity = 0.0f;
    std::uint32_t seed = 0;
    glm::vec4 custom{0.0f};
};

struct SpawnContext {
    RandomStream& random;
    bool burst;
    const void* userData;
};

struct ParticleModules {
    // Initialize after built-in ranges are applied. Age, lifetime and seed are runtime-owned.
    void (*initialize)(Particle&, const SpawnContext&) noexcept = nullptr;
    // Replace built-in motion; called at birth (possibly already substep-aged) and on update.
    // Size and color ramps are sampled before motion; it may override their results.
    void (*motion)(Particle&, float elapsed, const void* userData) noexcept = nullptr;
};

struct Burst {
    double time = 0.0; // Absolute seconds within the effect cycle, at or after startDelay.
    std::size_t count = 0;
};

struct EmitterDefinition {
    std::size_t capacity = 256;
    double startDelay = 0.0;
    double emissionEnd = std::numeric_limits<double>::infinity(); // Continuous emission only.
    double rate = 0.0;
    std::vector<Burst> bursts; // In nondecreasing time order.
    glm::vec3 positionMin{0.0f};
    glm::vec3 positionMax{0.0f};
    glm::vec3 velocityMin{0.0f};
    glm::vec3 velocityMax{0.0f};
    float lifetimeMin = 1.0f;
    float lifetimeMax = 1.0f;
    glm::vec3 gravity{0.0f};
    float linearDrag = 0.0f;
    float angularVelocity = 0.0f;
    float startSize = 1.0f;
    float endSize = 1.0f;
    std::vector<glm::vec4> colorOverLife; // Uniformly spaced keys; empty means white.
    ParticleModules modules;
};

struct EffectDefinition {
    EffectDefinition(double duration, bool looping, std::vector<EmitterDefinition> emitters)
        : duration(duration), looping(looping), emitters(std::move(emitters)) {}

    const double duration;
    const bool looping;
    const std::vector<EmitterDefinition> emitters;
};

enum class Playback { Stopped, Playing, Paused, Finished };
enum class Drive { Automatic, Manual };

struct EffectParameters {
    std::uint32_t seed = 0; // Applied at Play (from stopped/finished) and Restart.
    float timeScale = 1.0f; // Automatic advancement only.
    float rateScale = 1.0f; // Continuous emission only.
    glm::vec3 origin{0.0f}; // Added at spawn; changing it does not move live particles.
};

class EffectHandle {
public:
    explicit operator bool() const { return serial_ != 0; } // Non-null, not necessarily live.

private:
    friend class Runtime;
    std::uint64_t owner_ = 0;
    std::uint64_t serial_ = 0;
    std::size_t slot_ = 0;
};

struct EffectStatus {
    Playback playback;
    double time; // Cycle-local; clamped to the duration during one-shot drain.
    std::size_t particles;
};

struct ParticleRenderData {
    glm::vec3 position;
    glm::vec4 color;
    float size;
    float rotation;
    float age;
    float lifetime;
    std::size_t emitter;
};

struct Extraction {
    std::size_t total;
    std::size_t written;
};

// Single-threaded. Invalid handles return false, nullopt, or an empty extraction.
class Runtime {
public:
    Runtime();
    ~Runtime();
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // The runtime retains the definition, but userData (if used) is borrowed until Destroy/Clear.
    // Invalid definitions/parameters produce a null handle. Allocation failure propagates.
    EffectHandle Create(std::shared_ptr<const EffectDefinition> definition,
                        const EffectParameters& parameters = {}, Drive drive = Drive::Automatic,
                        const void* userData = nullptr);
    bool Destroy(EffectHandle effect);
    void Clear();
    bool Play(EffectHandle effect); // Starts stopped/finished instances; use Resume to unpause.
    bool Pause(EffectHandle effect);
    bool Resume(EffectHandle effect);
    bool Stop(EffectHandle effect); // Clears particles and rewinds.
    bool Restart(EffectHandle effect); // Rewinds, reseeds and begins playing.

    bool SetParameters(EffectHandle effect, const EffectParameters& parameters);
    // Keep emitter count, reserved capacities and number of burst slots by emitter index.
    // Preserve live state; already delivered burst slots remain delivered until the next cycle.
    bool ReplaceDefinition(EffectHandle effect, std::shared_ptr<const EffectDefinition> definition);
    // Trim the newest particles immediately. Cannot exceed the definition's reserved capacity.
    bool SetCapacity(EffectHandle effect, std::size_t emitter, std::size_t limit);
    std::optional<EffectStatus> Status(EffectHandle effect) const;
    // A null destination is a count-only query; even when truncated, total reports all live particles.
    Extraction Extract(EffectHandle effect, ParticleRenderData* destination, std::size_t capacity) const;

    void AdvanceFrame(float frameDelta); // Automatic instances only.
    // Direct fixed ticks for manual instances. Zero processes due timeline events without aging.
    bool Tick(EffectHandle effect, unsigned ticks = 1);

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace Crescendo::Flux

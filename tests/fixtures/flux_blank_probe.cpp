#include <crescendo/Flux.hpp>
#include <array>
#include <iostream>

int main() {
    namespace Flux = Crescendo::Flux;
    Flux::Runtime flux;
    Flux::EmitterDefinition emitter;
    emitter.capacity = 8;
    emitter.startDelay = Flux::FixedStepClock::StepSeconds;
    emitter.bursts = {{emitter.startDelay, 3}};
    emitter.velocityMin = emitter.velocityMax = {0.0f, 0.0f, 5.0f};
    std::vector<Flux::EmitterDefinition> emitters;
    emitters.push_back(std::move(emitter));
    auto effect = flux.Create(std::make_shared<const Flux::EffectDefinition>(0.5, false, std::move(emitters)), {42});
    std::array<Flux::ParticleRenderData, 8> samples{};
    if (!flux.Play(effect) || flux.Extract(effect, samples.data(), samples.size()).total != 0) return 1;
    flux.AdvanceFrame(2 * Flux::FixedStepClock::StepSeconds);
    const auto result = flux.Extract(effect, samples.data(), samples.size());
    if (result.total != 3 || result.written != 3 || samples[0].age <= 0.0f || samples[0].position.z <= 0.0f) {
        std::cerr << "Flux Blank project did not spawn and advance its delayed emitter\n";
        return 1;
    }
    return 0;
}

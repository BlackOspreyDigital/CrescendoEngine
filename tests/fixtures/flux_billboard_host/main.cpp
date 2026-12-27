#include <crescendo/Billboard.hpp>
#include <crescendo/Camera.hpp>
#include <crescendo/Flux.hpp>
#include <crescendo/IRenderer.hpp>
#include <crescendo/Scene.hpp>
#include <crescendo/SpectraHost.hpp>

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace Flux = Crescendo::Flux;
using Crescendo::Billboard;
using Crescendo::BillboardSink;
using Clock = std::chrono::steady_clock;

struct Options {
    std::size_t count = 128;
    float yaw = 0;
    float pitch = 0;
    float cameraRoll = 0;
    float spriteRoll = 0.5f;
    bool translate = false;
    bool occluder = false;
    bool lowRadiance = false;
    bool noSpriteRoll = false;
    bool animate = false;
    bool dryRun = false;
};

Options options;
constexpr glm::dvec3 distantOrigin{1.0e9, -1.0e9, 1.0e9};
constexpr glm::vec3 rearMarker{0.125f, 0.0f, 0.125f};

double MicrosecondsSince(Clock::time_point start) {
    return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}

void InitializeMarker(Flux::Particle& particle, const Flux::SpawnContext&) noexcept {
    particle.rotation = options.spriteRoll;
}

void InitializeCloudParticle(Flux::Particle& particle, const Flux::SpawnContext& spawn) noexcept {
    particle.custom = glm::vec4(particle.position, 6.2831853f * spawn.random.Next());
}

void MoveCloudParticle(Flux::Particle& particle, float, const void*) noexcept {
    const float phase = particle.custom.w;
    const float angle = phase + static_cast<float>(particle.age) * 2.0f;
    particle.position = glm::vec3(particle.custom) + glm::vec3(std::sin(angle) - std::sin(phase),
                                                            0.0f, std::cos(angle) - std::cos(phase)) * 0.3f;
    particle.rotation = phase + static_cast<float>(particle.age) * particle.angularVelocity;
}

class FluxSprites {
public:
    bool Start(Flux::Runtime& runtime, const Options& opts) {
        runtime_ = &runtime;
        origin_ = opts.translate ? distantOrigin : glm::dvec3(0.0);
        noSpriteRoll_ = opts.noSpriteRoll;
        snapshot_.resize(opts.count);
        sprites_.resize(opts.count);
        const auto start = Clock::now();
        if (opts.count != 0) {
            const float gain = opts.lowRadiance ? 0.065f : 1.0f;
            std::vector<Flux::EmitterDefinition> emitters;
            Flux::EmitterDefinition marker;
            marker.capacity = 1;
            marker.bursts = {{0.0, 1}};
            marker.positionMin = marker.positionMax = rearMarker;
            marker.lifetimeMin = marker.lifetimeMax = 60.0f;
            marker.startSize = marker.endSize = 2.3f;
            marker.colorOverLife = {{8.5f * gain, 2.2f * gain, 0.25f * gain, 0.85f}};
            marker.modules.initialize = InitializeMarker;
            emitters.push_back(marker);
            if (opts.count >= 2) {
                marker.positionMin = marker.positionMax = {0.58f, -3.0f, -0.32f};
                marker.startSize = marker.endSize = 0.75f;
                marker.colorOverLife = {{0.4f * gain, 5.5f * gain, 7.0f * gain, 0.85f}};
                emitters.push_back(std::move(marker));
            }
            if (opts.count > 2) {
                Flux::EmitterDefinition cloud;
                cloud.capacity = opts.count - 2;
                cloud.bursts = {{0.0, cloud.capacity}};
                cloud.positionMin = {-4.5f, -1.0f, -2.6f};
                cloud.positionMax = {4.5f, 1.0f, 2.6f};
                cloud.lifetimeMin = cloud.lifetimeMax = 60.0f;
                const float size = opts.count > 256 ? 0.1f : 0.38f;
                cloud.startSize = cloud.endSize = size;
                cloud.colorOverLife = {{0.6f * gain, 2.3f * gain, 5.5f * gain, 0.5f}};
                cloud.angularVelocity = 0.7f;
                cloud.modules = {InitializeCloudParticle, MoveCloudParticle};
                emitters.push_back(std::move(cloud));
            }
            Flux::EffectParameters parameters;
            parameters.seed = 0x18ef7a11;
            effect_ = runtime.Create(std::make_shared<const Flux::EffectDefinition>(60.0, true, std::move(emitters)),
                                     parameters, Flux::Drive::Manual);
            if (!runtime.Play(effect_) || !runtime.Tick(effect_, 0)) {
                Stop();
                return false;
            }
        }
        initialSimulationUs_ = MicrosecondsSince(start);
        return true;
    }

    double Tick() {
        if (sprites_.empty()) return 0;
        const auto start = Clock::now();
        runtime_->Tick(effect_);
        return MicrosecondsSince(start);
    }

    Flux::Extraction Gather(BillboardSink& sink, double& extractionUs) const {
        const auto start = Clock::now();
        const auto extracted = sprites_.empty() ? Flux::Extraction{0, 0}
            : runtime_->Extract(effect_, snapshot_.data(), snapshot_.size());
        for (std::size_t i = 0; i < extracted.written; ++i) {
            const auto& p = snapshot_[i];
            // Keep Flux coordinates local and compose the origin in double precision.
            sprites_[i] = {origin_ + glm::dvec3(p.position), {p.size, p.size * 0.55f},
                           noSpriteRoll_ ? 0.0f : p.rotation, p.color};
        }
        extractionUs = MicrosecondsSince(start);
        if (extracted.written != 0) sink.Submit(sprites_.data(), extracted.written);
        return extracted;
    }

    double InitialSimulationUs() const { return initialSimulationUs_; }

    void Stop() {
        if (effect_) runtime_->Destroy(effect_);
        effect_ = {};
        runtime_ = nullptr;
    }

private:
    Flux::Runtime* runtime_ = nullptr;
    Flux::EffectHandle effect_;
    glm::dvec3 origin_{0.0};
    bool noSpriteRoll_ = false;
    double initialSimulationUs_ = 0;
    mutable std::vector<Flux::ParticleRenderData> snapshot_;
    mutable std::vector<Billboard> sprites_;
};

int MakeOccluder(const Crescendo::ProjectSessionContext& context, glm::dvec3 origin) {
    std::vector<Vertex> vertices(4);
    const glm::vec3 corners[] = {{-0.7f, 0, -1.25f}, {0.7f, 0, -1.25f},
                                 {0.7f, 0, 1.25f}, {-0.7f, 0, 1.25f}};
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        auto& v = vertices[i];
        v.pos = corners[i];
        v.color = glm::vec3(1.0f);
        v.normal = {0, -1, 0};
        v.texCoord = v.texCoord1 = v.lightmapUV = glm::vec2(0);
        v.tangent = {1, 0, 0};
        v.bitangent = {0, 0, 1};
    }
    const int mesh = context.renderer.setProceduralMesh(-1, vertices, {0, 1, 2, 0, 2, 3});
    if (mesh < 0) return -1;
    auto* panel = context.scene.CreateEntity("prop_dynamic");
    panel->targetName = "Opaque depth panel";
    panel->modelIndex = mesh;
    panel->origin = origin + glm::dvec3(0.0, -2.0, 0.0);
    panel->albedoColor = {0.42f, 0.46f, 0.53f};
    panel->roughness = 1.0f;
    panel->doubleSided = true;
    panel->alphaMode = Crescendo::CBaseEntity::AlphaMode::Opaque;
    return mesh;
}

class Session final : public Crescendo::ProjectSession {
public:
    Crescendo::ProjectSessionPolicy PolicyFor(const Crescendo::Scene&) const override {
        return {};
    }

    bool Initialize(const Crescendo::ProjectSessionContext& context, glm::vec3) override {
        if (!sprites_.Start(context.flux, options)) return false;
        firstSample_ = true;
        samples_ = 0;
        simulationUs_ = simulationSumUs_ = extractionSumUs_ = 0;
        const glm::dvec3 origin = options.translate ? distantOrigin : glm::dvec3(0.0);
        if (options.occluder) {
            occluderMesh_ = MakeOccluder(context, origin);
            if (occluderMesh_ < 0) {
                sprites_.Stop();
                return false;
            }
        }
        renderer_ = &context.renderer;
        auto& env = context.scene.environment;
        env.skyType = Crescendo::SkyType::SolidColor;
        env.skyColor = env.groundColor = {0.017f, 0.021f, 0.030f};
        if (auto* sky = context.scene.activeSky) {
            sky->albedoColor = env.skyColor;
            sky->attenuationColor = env.groundColor;
        }
        const float yaw = glm::radians(options.yaw);
        const float pitch = glm::radians(options.pitch);
        auto& camera = context.camera;
        camera.Position = origin + 12.0 * glm::dvec3(std::sin(yaw) * std::cos(pitch),
                                                    -std::cos(yaw) * std::cos(pitch), std::sin(pitch));
        camera.LookAt(origin);
        camera.fov = 45.0f;
        const float roll = glm::radians(options.cameraRoll);
        const auto right = camera.Right;
        const auto up = camera.Up;
        camera.Right = right * std::cos(roll) + up * std::sin(roll);
        camera.Up = up * std::cos(roll) - right * std::sin(roll);
        std::cout << "[Flux billboards] init_simulation_us=" << sprites_.InitialSimulationUs() << std::endl;
        return true;
    }

    void Update(const Crescendo::ProjectSessionContext&, float, float) override {
        simulationUs_ = options.animate ? sprites_.Tick() : 0.0;
    }

    void GatherBillboards(BillboardSink& sink) const override {
        double extractionUs;
        const auto extracted = sprites_.Gather(sink, extractionUs);
        ++samples_;
        simulationSumUs_ += simulationUs_;
        extractionSumUs_ += extractionUs;
        if (firstSample_ || samples_ == 120) {
            std::cout << "[Flux billboards] frames=" << samples_ << " particles=" << extracted.total
                      << " submitted=" << extracted.written << " simulation_us=" << simulationSumUs_ / samples_
                      << " extraction_and_conversion_us=" << extractionSumUs_ / samples_ << std::endl;
            firstSample_ = false;
            samples_ = 0;
            simulationSumUs_ = extractionSumUs_ = 0;
        }
    }

    void Shutdown() override {
        sprites_.Stop();
        if (occluderMesh_ >= 0) {
            renderer_->setProceduralMesh(occluderMesh_, {}, {});
            occluderMesh_ = -1;
        }
    }

private:
    FluxSprites sprites_;
    Crescendo::IRenderer* renderer_ = nullptr;
    int occluderMesh_ = -1;
    double simulationUs_ = 0;
    mutable unsigned samples_ = 0;
    mutable bool firstSample_ = true;
    mutable double simulationSumUs_ = 0;
    mutable double extractionSumUs_ = 0;
};

std::unique_ptr<Crescendo::ProjectSession> CreateSession(const Crescendo::Scene&) {
    return std::make_unique<Session>();
}

class CaptureSink final : public BillboardSink {
public:
    void Submit(const Billboard* sprites, std::size_t count) override {
        received.insert(received.end(), sprites, sprites + count);
    }
    std::vector<Billboard> received;
};

int DryRun(const Options& opts) {
    Flux::Runtime runtime;
    FluxSprites sprites;
    if (!sprites.Start(runtime, opts)) throw std::runtime_error("could not start probe effect");
    CaptureSink sink;
    double extractionUs;
    glm::dvec3 previousCenter{0.0};
    if (opts.animate) {
        sprites.Gather(sink, extractionUs);
        if (sink.received.size() != opts.count) throw std::runtime_error("burst did not populate the snapshot");
        if (opts.count > 2) previousCenter = sink.received[2].center;
        sink.received.clear();
        sprites.Tick();
    }
    const auto extracted = sprites.Gather(sink, extractionUs);
    if (extracted.total != opts.count || extracted.written != opts.count || sink.received.size() != opts.count) {
        throw std::runtime_error("unexpected extracted/submitted count");
    }
    if (opts.count != 0) {
        const auto& marker = sink.received.front();
        const auto expected = glm::dvec3(rearMarker) + (opts.translate ? distantOrigin : glm::dvec3(0.0));
        if (marker.center != expected || marker.size.x != 2.3f || marker.size.y >= marker.size.x ||
            marker.roll != (opts.noSpriteRoll ? 0.0f : opts.spriteRoll) ||
            marker.color.r != (opts.lowRadiance ? 8.5f * 0.065f : 8.5f)) {
            throw std::runtime_error("marker center, dimensions, roll, or HDR radiance were lost");
        }
    }
    if (opts.animate && opts.count > 2 && sink.received[2].center == previousCenter) {
        throw std::runtime_error("animated cloud particle did not move after a manual tick");
    }
    sprites.Stop();
    std::cout << "[Flux billboards] dry-run submitted=" << extracted.written << '\n';
    return 0;
}

float ReadAngle(const char* text, float limit) {
    char* end;
    const float angle = std::strtof(text, &end);
    if (end == text || *end != '\0' || !std::isfinite(angle) || std::abs(angle) > limit) {
        throw std::runtime_error(std::string("invalid camera angle: ") + text);
    }
    return angle;
}
} // namespace

int main(int argc, char* argv[]) try {
    std::vector<char*> hostArgs{argv[0]};
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        auto value = [&] {
            if (++i == argc) throw std::runtime_error(std::string(arg) + " requires a value");
            return argv[i];
        };
        if (arg == "--count") {
            const std::string_view text(value());
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), options.count);
            if (error != std::errc{} || end != text.data() + text.size() ||
                options.count > 2 * Crescendo::BillboardCapacity) {
                throw std::runtime_error("--count requires an integer in [0, 16384]");
            }
        } else if (arg == "--yaw") options.yaw = ReadAngle(value(), 360.0f);
        else if (arg == "--pitch") options.pitch = ReadAngle(value(), 89.0f);
        else if (arg == "--camera-roll") options.cameraRoll = ReadAngle(value(), 360.0f);
        else if (arg == "--sprite-roll") options.spriteRoll = glm::radians(ReadAngle(value(), 360.0f));
        else if (arg == "--translate") options.translate = true;
        else if (arg == "--occluder") options.occluder = true;
        else if (arg == "--low-radiance") options.lowRadiance = true;
        else if (arg == "--no-sprite-roll") options.noSpriteRoll = true;
        else if (arg == "--animate") options.animate = true;
        else if (arg == "--dry-run") options.dryRun = true;
        else if (arg == "-project" || arg == "-game") {
            hostArgs.push_back(argv[i]);
            hostArgs.push_back(value());
        } else {
            throw std::runtime_error(std::string("unknown option: ") + argv[i]);
        }
    }
    if (options.dryRun) return DryRun(options);
    Crescendo::SpectraHostOptions host;
    host.windowTitle = "Flux Billboard Validation";
    host.windowWidth = 960;
    host.windowHeight = 540;
    const int hostArgc = static_cast<int>(hostArgs.size());
    hostArgs.push_back(nullptr);
    return RunSpectra(hostArgc, hostArgs.data(), &CreateSession, host);
} catch (const std::exception& error) {
    std::cerr << "[Flux billboards] " << error.what() << '\n';
    return 1;
}

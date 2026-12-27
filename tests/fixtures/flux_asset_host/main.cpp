#include <crescendo/Billboard.hpp>
#include <crescendo/Camera.hpp>
#include <crescendo/Flux.hpp>
#include <crescendo/FluxAsset.hpp>
#include <crescendo/IRenderer.hpp>
#include <crescendo/ProjectSession.hpp>
#include <crescendo/Scene.hpp>
#include <crescendo/SpectraHost.hpp>
#include <crescendo/VirtualFileSystem.hpp>

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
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

constexpr glm::dvec3 distantOrigin{1.0e9, -1.0e9, 1.0e9};
constexpr unsigned defaultTicks = 90; // 0.75 s at Flux's fixed 120 Hz step.

struct ParameterAssignment {
    std::string id;
    double value = 0.0;
};

struct AtlasFrameAssignment {
    std::string emitter;
    std::uint32_t frame = 0;
};

struct Options {
    std::string project;
    std::string game;
    std::string vfx = "assets/vfx/SoftGlow.vfx";
    unsigned ticks = defaultTicks;
    bool animate = false;
    bool dryRun = false;
    bool translate = false;
    bool hasOrigin = false;
    glm::dvec3 origin{0.0};
    std::vector<ParameterAssignment> parameters;
    std::vector<AtlasFrameAssignment> atlasFrames;
};

Options sessionOptions;

glm::dvec3 TranslationFor(const Options& options) {
    if (options.hasOrigin) return options.origin;
    if (options.translate) return distantOrigin;
    return glm::dvec3(0.0);
}

std::uint64_t ParseUnsigned(std::string_view text, std::uint64_t maximum, const char* option) {
    if (text.empty()) throw std::runtime_error(std::string(option) + " requires a nonnegative integer");
    std::uint64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value > maximum) {
        throw std::runtime_error(std::string(option) + " requires an integer in [0, " +
                                 std::to_string(maximum) + "]");
    }
    return value;
}

double ParseDouble(std::string_view text, const char* option) {
    if (text.empty()) throw std::runtime_error(std::string(option) + " requires a finite number");
    const std::string buffer(text);
    char* end = nullptr;
    const double value = std::strtod(buffer.c_str(), &end);
    if (end != buffer.c_str() + buffer.size() || !std::isfinite(value)) {
        throw std::runtime_error(std::string(option) + " requires a finite number, got '" +
                                 std::string(text) + "'");
    }
    return value;
}

std::pair<std::string_view, std::string_view> SplitAssignment(std::string_view text, const char* option) {
    const auto separator = text.find('=');
    if (separator == std::string_view::npos || separator == 0 || separator + 1 == text.size()) {
        throw std::runtime_error(std::string(option) + " expects id=value");
    }
    return {text.substr(0, separator), text.substr(separator + 1)};
}

void PrintUsage(const char* executable) {
    std::cout
        << "Usage: " << executable << " -project <dir> [-game <scene>] [options]\n"
        << "  --vfx <project-relative .vfx>      Effect asset (default assets/vfx/SoftGlow.vfx)\n"
        << "  --ticks N                          Manual fixed ticks at 120 Hz (default 90)\n"
        << "  --animate                          Automatic runtime advancement in the GUI\n"
        << "  --translate                        Use the large distant origin preset\n"
        << "  --origin x y z | x,y,z             Explicit instance translation\n"
        << "  --param id=value                   Set an exposed effect parameter\n"
        << "  --atlas-frame emitter=frame        Override an emitter's atlas frame\n"
        << "  --dry-run                          CPU-only load/compile/tick/gather check\n";
}

using Clock = std::chrono::steady_clock;

double MicrosecondsSince(Clock::time_point start) {
    return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}

class CaptureSink final : public BillboardSink {
public:
    void Submit(const Billboard* sprites, std::size_t count) override {
        if (count != 0) received.insert(received.end(), sprites, sprites + count);
    }
    void Clear() { received.clear(); }

    std::vector<Billboard> received;
};

bool ApplyControls(Flux::Instance& instance, const Options& options, std::string& error) {
    const Flux::InstanceTransform transform{TranslationFor(options)};
    if (!instance.SetTransform(transform)) {
        error = "instance rejected the requested transform";
        return false;
    }
    for (const auto& parameter : options.parameters) {
        if (!instance.SetParameter(parameter.id, parameter.value, &error)) return false;
    }
    for (const auto& assignment : options.atlasFrames) {
        if (!instance.SetAtlasFrame(assignment.emitter, assignment.frame, &error)) return false;
    }
    error.clear();
    return true;
}

int DryRun(const Options& options) {
    if (options.project.empty()) throw std::runtime_error("--dry-run requires -project <path>");
    auto& vfs = VirtualFileSystem::Get();
    vfs.SetProjectRoot(options.project);
    if (!vfs.HasProject()) {
        throw std::runtime_error("could not activate project root '" + options.project + "'");
    }

    const auto loadStart = Clock::now();
    auto loaded = Flux::Asset::Load(options.vfx);
    const auto loadUs = MicrosecondsSince(loadStart);
    if (!loaded) throw std::runtime_error(loaded.error);
    std::string error;
    if (!loaded.asset->Validate(&error)) {
        throw std::runtime_error("invalid .vfx asset: " + error);
    }
    const auto compileStart = Clock::now();
    auto compiled = loaded.asset->Compile(true);
    const auto compileUs = MicrosecondsSince(compileStart);
    if (!compiled) throw std::runtime_error(compiled.error);
    if (!compiled.effect) throw std::runtime_error("compile returned an empty effect");

    const auto& effect = compiled.effect;
    Flux::Runtime runtime;
    Flux::Instance instance;
    if (!instance.Initialize(runtime, effect, Flux::Drive::Manual, &error)) {
        throw std::runtime_error("instance initialize failed: " + error);
    }
    if (!ApplyControls(instance, options, error)) {
        throw std::runtime_error("control application failed: " + error);
    }
    if (!instance.Play()) throw std::runtime_error("instance Play failed");

    CaptureSink sink;
    std::size_t peak = 0;
    std::size_t total = 0;
    std::size_t frames = 0;
    double tickUs = 0.0;
    double gatherUs = 0.0;
    if (options.animate) {
        for (unsigned tick = 0; tick < options.ticks; ++tick) {
            const auto tickStart = Clock::now();
            const bool ticked = instance.Tick(1);
            tickUs += MicrosecondsSince(tickStart);
            if (!ticked) {
                throw std::runtime_error("manual tick failed at step " + std::to_string(tick + 1));
            }
            sink.Clear();
            const auto gatherStart = Clock::now();
            instance.GatherBillboards(sink);
            gatherUs += MicrosecondsSince(gatherStart);
            peak = std::max(peak, sink.received.size());
            total += sink.received.size();
            ++frames;
        }
    } else {
        const auto tickStart = Clock::now();
        const bool ticked = instance.Tick(options.ticks);
        tickUs += MicrosecondsSince(tickStart);
        if (!ticked) throw std::runtime_error("manual tick failed");
        const auto gatherStart = Clock::now();
        instance.GatherBillboards(sink);
        gatherUs += MicrosecondsSince(gatherStart);
        peak = sink.received.size();
        total = peak;
        frames = 1;
    }

    const std::size_t submitted = sink.received.size();
    if (options.ticks != 0 && peak == 0) {
        throw std::runtime_error("gather submitted no billboards after " +
                                 std::to_string(options.ticks) + " ticks");
    }

    for (const auto& billboard : sink.received) {
        const auto center = billboard.center;
        if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) ||
            !std::isfinite(billboard.size.x) || !std::isfinite(billboard.size.y) ||
            !std::isfinite(billboard.roll) || !std::isfinite(billboard.color.r) ||
            !std::isfinite(billboard.color.g) || !std::isfinite(billboard.color.b) ||
            !std::isfinite(billboard.color.a)) {
            throw std::runtime_error("gather produced a non-finite billboard");
        }
    }

    if (options.translate && !options.hasOrigin && !sink.received.empty()) {
        if (effect->simulationSpace == Flux::SimulationSpace::Local) {
            const bool shifted = std::any_of(sink.received.begin(), sink.received.end(),
                [](const Billboard& billboard) { return glm::length(billboard.center) > 1.0e8; });
            if (!shifted) throw std::runtime_error("local-space translation was not applied at gather");
        } else {
            const bool displaced = std::any_of(sink.received.begin(), sink.received.end(),
                [](const Billboard& billboard) { return glm::length(billboard.center) > 1.0e6; });
            if (displaced) throw std::runtime_error("world-space billboards were translated at gather");
        }
    }

    std::cout << "[FluxAssetHost] dry-run vfx=" << options.vfx << " effect=\"" << effect->name << "\""
              << " space=" << (effect->simulationSpace == Flux::SimulationSpace::Local ? "local" : "world")
              << " emitters=" << effect->emitters.size()
              << " materials=" << effect->materials.size()
              << " capacity=" << effect->totalCapacity
              << " ticks=" << options.ticks
              << " frames=" << frames
              << " submitted=" << submitted
              << " peak=" << peak
              << " total=" << total
              << " animated=" << (options.animate ? 1 : 0)
              << " load_us=" << loadUs
              << " compile_us=" << compileUs
              << " tick_us=" << tickUs
              << " gather_us=" << gatherUs
              << '\n' << std::flush;

    instance.ReleaseMaterials();
    instance.Release();
    return 0;
}

class Session final : public Crescendo::ProjectSession {
public:
    explicit Session(Options options) : options_(std::move(options)) {}

    Crescendo::ProjectSessionPolicy PolicyFor(const Crescendo::Scene&) const override {
        return {};
    }

    bool Initialize(const Crescendo::ProjectSessionContext& context, glm::vec3) override {
        std::string error;
        auto loaded = Flux::Asset::Load(options_.vfx);
        if (!loaded) {
            Fail("load", loaded.error);
            return false;
        }
        auto compiled = loaded.asset->Compile(true);
        if (!compiled) {
            Fail("compile", compiled.error);
            return false;
        }
        effect_ = compiled.effect;
        const auto drive = options_.animate ? Flux::Drive::Automatic : Flux::Drive::Manual;
        if (!instance_.Initialize(context.flux, effect_, drive, &error)) {
            Fail("initialize", error);
            Shutdown();
            return false;
        }
        if (!instance_.BindMaterials(context.renderer, &error)) {
            Fail("bind materials", error);
            Shutdown();
            return false;
        }
        if (!ApplyControls(instance_, options_, error)) {
            Fail("controls", error);
            Shutdown();
            return false;
        }
        if (!instance_.Play()) {
            Fail("play", "instance Play failed");
            Shutdown();
            return false;
        }
        if (!options_.animate && !instance_.Tick(options_.ticks)) {
            Fail("tick", "manual tick failed");
            Shutdown();
            return false;
        }

        auto& environment = context.scene.environment;
        environment.skyType = Crescendo::SkyType::SolidColor;
        environment.skyColor = environment.groundColor = {0.017f, 0.021f, 0.030f};
        if (auto* sky = context.scene.activeSky) {
            sky->albedoColor = environment.skyColor;
            sky->attenuationColor = environment.groundColor;
        }

        const auto translation = TranslationFor(options_);
        const auto focus = effect_->simulationSpace == Flux::SimulationSpace::Local
            ? translation : glm::dvec3(0.0);
        auto& camera = context.camera;
        camera.Position = focus + glm::dvec3(3.4, -8.6, 2.4);
        camera.LookAt(focus + glm::dvec3(0.0, 0.0, 1.15));
        camera.fov = 45.0f;

        std::cout << "[FluxAssetHost] loaded vfx=" << options_.vfx << " effect=\"" << effect_->name << "\""
                  << " space=" << (effect_->simulationSpace == Flux::SimulationSpace::Local ? "local" : "world")
                  << " emitters=" << effect_->emitters.size()
                  << " materials=" << effect_->materials.size()
                  << " capacity=" << effect_->totalCapacity
                  << " drive=" << (options_.animate ? "automatic" : "manual")
                  << " ticks=" << options_.ticks
                  << " translation=" << translation.x << ',' << translation.y << ',' << translation.z
                  << '\n' << std::flush;
        return true;
    }

    void Update(const Crescendo::ProjectSessionContext&, float, float) override {}

    void GatherBillboards(BillboardSink& sink) const override {
        struct CountingSink final : BillboardSink {
            explicit CountingSink(BillboardSink& sink) : target(sink) {}
            BillboardSink& target;
            std::size_t count = 0;
            void Submit(const Billboard* sprites, std::size_t submitted) override {
                count += submitted;
                if (submitted != 0) target.Submit(sprites, submitted);
            }
        } counting(sink);
        instance_.GatherBillboards(counting);
        if (!reportedBillboards_) {
            std::cout << "[FluxAssetHost] gathered billboards=" << counting.count << std::endl;
            reportedBillboards_ = true;
        }
    }

    void Shutdown() override {
        instance_.ReleaseMaterials();
        instance_.Release();
        effect_.reset();
    }

private:
    static void Fail(const char* stage, const std::string& message) {
        std::cerr << "[FluxAssetHost] " << stage << " failed: " << message << '\n';
    }

    Options options_;
    Flux::Instance instance_;
    std::shared_ptr<const Flux::CompiledEffect> effect_;
    mutable bool reportedBillboards_ = false;
};

std::unique_ptr<Crescendo::ProjectSession> CreateSession(const Crescendo::Scene&) {
    return std::make_unique<Session>(sessionOptions);
}
} // namespace

int main(int argc, char* argv[]) try {
    Options options;
    std::vector<char*> hostArgs{argv[0]};
    bool helpRequested = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        char* flag = argv[i];
        auto value = [&]() -> char* {
            if (++i == argc) throw std::runtime_error(std::string(arg) + " requires a value");
            return argv[i];
        };

        if (arg == "-project") {
            char* projectValue = value();
            options.project = projectValue;
            hostArgs.push_back(flag);
            hostArgs.push_back(projectValue);
        } else if (arg == "-game") {
            char* gameValue = value();
            options.game = gameValue;
            hostArgs.push_back(flag);
            hostArgs.push_back(gameValue);
        } else if (arg == "--vfx") {
            options.vfx = value();
            if (options.vfx.empty()) throw std::runtime_error("--vfx requires a project-relative path");
        } else if (arg == "--ticks") {
            options.ticks = static_cast<unsigned>(ParseUnsigned(value(), 1000000, "--ticks"));
        } else if (arg == "--animate") {
            options.animate = true;
        } else if (arg == "--dry-run") {
            options.dryRun = true;
        } else if (arg == "--translate") {
            options.translate = true;
        } else if (arg == "--origin") {
            const std::string first(value());
            if (first.find(',') != std::string::npos) {
                std::vector<std::string_view> pieces;
                std::string_view view(first);
                std::size_t start = 0;
                while (true) {
                    const auto comma = view.find(',', start);
                    pieces.push_back(view.substr(start, comma == std::string_view::npos
                        ? std::string_view::npos : comma - start));
                    if (comma == std::string_view::npos) break;
                    start = comma + 1;
                }
                if (pieces.size() != 3) throw std::runtime_error("--origin expects x,y,z or three numbers");
                options.origin = {ParseDouble(pieces[0], "--origin"),
                                  ParseDouble(pieces[1], "--origin"),
                                  ParseDouble(pieces[2], "--origin")};
            } else {
                const double x = ParseDouble(first, "--origin");
                const double y = ParseDouble(value(), "--origin");
                const double z = ParseDouble(value(), "--origin");
                options.origin = {x, y, z};
            }
            options.hasOrigin = true;
        } else if (arg == "--param") {
            const auto [id, rawValue] = SplitAssignment(value(), "--param");
            options.parameters.push_back({std::string(id), ParseDouble(rawValue, "--param")});
        } else if (arg == "--atlas-frame") {
            const auto [emitter, rawFrame] = SplitAssignment(value(), "--atlas-frame");
            options.atlasFrames.push_back({std::string(emitter),
                static_cast<std::uint32_t>(ParseUnsigned(rawFrame, 0xffffffffu, "--atlas-frame"))});
        } else if (arg == "--help" || arg == "-h") {
            helpRequested = true;
        } else {
            throw std::runtime_error("unknown option: " + std::string(arg));
        }
    }

    if (helpRequested) {
        PrintUsage(argv[0]);
        return 0;
    }
    if (options.dryRun) return DryRun(options);

    sessionOptions = options;
    Crescendo::SpectraHostOptions host;
    host.windowTitle = "Flux Asset Validation";
    host.windowWidth = 1280;
    host.windowHeight = 720;
    const int hostArgc = static_cast<int>(hostArgs.size());
    hostArgs.push_back(nullptr);
    return RunSpectra(hostArgc, hostArgs.data(), &CreateSession, host);
} catch (const std::exception& error) {
    std::cerr << "[FluxAssetHost] " << error.what() << '\n';
    return 1;
}

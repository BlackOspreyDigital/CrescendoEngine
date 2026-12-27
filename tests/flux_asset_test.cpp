#include <crescendo/Billboard.hpp>
#include <crescendo/Flux.hpp>
#include <crescendo/FluxAsset.hpp>
#include <crescendo/IRenderer.hpp>
#include <crescendo/VirtualFileSystem.hpp>

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace Crescendo;
using namespace Crescendo::Flux;

namespace {

constexpr const char* FixtureRoot = CRESCENDO_FLUX_ASSET_FIXTURE_DIR;
constexpr double TickTime = FixedStepClock::StepSeconds;
constexpr double SafetyEpsilon = 1.0e-6;

int failures = 0;

void Check(bool condition, const std::string& label) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << label << '\n';
    }
}

bool Near(double a, double b, double epsilon = SafetyEpsilon) {
    return std::abs(a - b) <= epsilon;
}

bool NearVec3(const glm::vec3& a, const glm::vec3& b) {
    return Near(a.x, b.x) && Near(a.y, b.y) && Near(a.z, b.z);
}

bool NearVec4(const glm::vec4& a, const glm::vec4& b) {
    return Near(a.x, b.x) && Near(a.y, b.y) && Near(a.z, b.z) && Near(a.w, b.w);
}

bool NearVec2(const glm::vec2& a, const glm::vec2& b) {
    return Near(a.x, b.x) && Near(a.y, b.y);
}

bool NearDVec3(const glm::dvec3& a, const glm::dvec3& b) {
    return Near(a.x, b.x) && Near(a.y, b.y) && Near(a.z, b.z);
}

bool Contains(std::string_view text, std::string_view needle) {
    return text.find(needle) != std::string_view::npos;
}

std::string Quote(const std::string& value) {
    return "\"" + value + "\"";
}

std::string Num(double value) {
    std::ostringstream out;
    out << std::setprecision(17) << value;
    return out.str();
}

std::string Join(const std::vector<std::string>& parts, const char* separator = ",") {
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i != 0) out += separator;
        out += parts[i];
    }
    return out;
}

std::string ReadText(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

void WriteText(const fs::path& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
}

void CopyDirectory(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::remove_all(to, ec);
    fs::create_directories(to.parent_path(), ec);
    fs::copy(from, to, fs::copy_options::recursive, ec);
    Check(!ec, "fixture directory could be copied into temporary project: " + ec.message());
}

class TempDirectory {
public:
    TempDirectory() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root = fs::temp_directory_path() / ("crescendo-flux-asset-test-" + std::to_string(stamp));
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root, ec);
        Check(!ec, "temporary test directory can be created");
    }

    ~TempDirectory() {
        VirtualFileSystem::Get().ClearProjectRoot();
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;

    fs::path root;
};

class VfsRootScope {
public:
    explicit VfsRootScope(const fs::path& path) {
        VirtualFileSystem::Get().SetProjectRoot(path.string());
    }
    ~VfsRootScope() { VirtualFileSystem::Get().ClearProjectRoot(); }
};

class CaptureSink final : public BillboardSink {
public:
    void Submit(const Billboard* sprites, std::size_t count) override {
        if (count != 0) billboards.insert(billboards.end(), sprites, sprites + count);
    }

    void Clear() { billboards.clear(); }

    std::vector<Billboard> billboards;
};

class FakeRenderer final : public IRenderer {
public:
    struct Registered {
        std::string path;
        MaterialTextureRole role = MaterialTextureRole::Color;
        float emissiveIntensity = 1.0f;
    };

    bool initialize(DisplayServer*) override { return true; }
    bool isInitialized() const override { return true; }
    void shutdown() override {}
    void render(Scene*, SceneManager*, EngineState&, const ProjectFrame&) override {}
    Camera* GetMainCamera() override { return nullptr; }
    int acquireMesh(const std::string&, const std::string&, const std::vector<Vertex>&,
                    const std::vector<std::uint32_t>&) override {
        return 0;
    }
    int setProceduralMesh(int, const std::vector<Vertex>&, const std::vector<std::uint32_t>&) override {
        return 0;
    }
    int acquireTexture(const std::string&) override { return 0; }

    BillboardMaterialResult RegisterBillboardMaterial(const BillboardMaterialDesc& desc) override {
        ++registerCalls;
        if (failRegisterCall >= 0 && static_cast<std::size_t>(failRegisterCall) == registerCalls)
            return {0, "synthetic register failure"};
        const BillboardMaterialId id = nextId++;
        live.insert(id);
        descriptors[id] = Registered{desc.texture.path, desc.texture.role, desc.emissiveIntensity};
        return {id, ""};
    }

    bool ReleaseBillboardMaterial(BillboardMaterialId id) override {
        if (live.erase(id) == 0) return false;
        released.push_back(id);
        descriptors.erase(id);
        return true;
    }

    bool HasLive(BillboardMaterialId id) const { return live.count(id) != 0; }
    void ArmFailureAt(std::size_t call) { failRegisterCall = static_cast<int>(call); }
    void ClearFailure() { failRegisterCall = -1; }

    std::size_t registerCalls = 0;
    int failRegisterCall = -1;
    BillboardMaterialId nextId = 1;
    std::set<BillboardMaterialId> live;
    std::vector<BillboardMaterialId> released;
    std::map<BillboardMaterialId, Registered> descriptors;
};

struct FixtureExpectation {
    const char* path;
    const char* name;
    double duration;
    bool looping;
    std::uint32_t seed;
    SimulationSpace space;
    std::size_t materialCount;
    std::size_t emitterCount;
    std::size_t totalCapacity;
    const char* firstEmitter;
    const char* lastEmitter;
    std::size_t exposedCount;
};

const std::array<FixtureExpectation, 5> kFixtures{{
    {"assets/vfx/SoftGlow.vfx", "Soft Glow", 2.0, true, 1031, SimulationSpace::Local,
     0, 1, 96, "glow", "glow", 2},
    {"assets/vfx/RisingEmbers.vfx", "Rising Embers", 2.5, true, 2217, SimulationSpace::World,
     1, 2, 240, "embers", "heat_core", 3},
    {"assets/vfx/SparkBurst.vfx", "Spark Burst", 1.6, false, 4401, SimulationSpace::Local,
     2, 3, 240, "sparks", "smoke", 2},
    {"assets/vfx/MagicDust.vfx", "Magic Dust", 3.0, true, 7333, SimulationSpace::Local,
     1, 3, 320, "sparkles", "motes", 3},
    {"assets/vfx/EnergyFountain.vfx", "Energy Fountain", 2.6, true, 9151, SimulationSpace::Local,
     2, 3, 348, "fountain_streaks", "spark_kernel", 3},
}};

Asset LoadFixtureAsset(const FixtureExpectation& expected, const char* label) {
    const auto result = Asset::Load(expected.path);
    Check(result.asset.has_value(), std::string(label) + " loads fixture " + expected.path +
                                        (result.error.empty() ? "" : ": " + result.error));
    Check(result.error.empty(), std::string(label) + " load clears error");
    if (result.asset) return *result.asset;
    return Asset{};
}

void CheckAssetAgainstFixture(const Asset& asset, const FixtureExpectation& expected, const std::string& label) {
    Check(asset.schemaVersion == VfxSchemaVersion, label + " schema version");
    Check(asset.name == expected.name, label + " name");
    Check(!asset.description.empty(), label + " has description");
    Check(Near(asset.duration, expected.duration), label + " duration");
    Check(asset.looping == expected.looping, label + " looping");
    Check(asset.seed == expected.seed, label + " seed");
    Check(asset.simulationSpace == expected.space, label + " simulation space");
    Check(asset.materials.size() == expected.materialCount, label + " authored material count");
    Check(asset.emitters.size() == expected.emitterCount, label + " emitter count");
    Check(asset.exposedParameters.size() == expected.exposedCount, label + " exposed parameter count");
    Check(!asset.emitters.empty() && asset.emitters.front().id == expected.firstEmitter, label + " first emitter");
    Check(!asset.emitters.empty() && asset.emitters.back().id == expected.lastEmitter, label + " last emitter");
    std::size_t capacity = 0;
    for (const auto& emitter : asset.emitters) capacity += emitter.capacity;
    Check(capacity == expected.totalCapacity, label + " total authored capacity");
    for (const auto& material : asset.materials) {
        if (material.kind == AssetMaterialKind::Texture) {
            Check(Contains(material.texture, "project://assets/textures/"),
                  label + " texture canonicalized to project URI: " + material.texture);
        }
    }
}

void CheckCompiledAgainstFixture(const Asset& asset, const FixtureExpectation& expected,
                                 const std::shared_ptr<const CompiledEffect>& compiled,
                                 const std::string& label) {
    Check(compiled != nullptr, label + " compiled effect exists");
    if (!compiled) return;
    Check(compiled->name == expected.name, label + " compiled name");
    Check(compiled->seed == expected.seed, label + " compiled seed");
    Check(compiled->simulationSpace == expected.space, label + " compiled simulation space");
    Check(compiled->materials.size() == expected.materialCount + 1, label + " compiled material count");
    Check(compiled->emitters.size() == expected.emitterCount, label + " compiled emitter count");
    Check(compiled->definition != nullptr, label + " compiled definition exists");
    Check(compiled->totalCapacity == expected.totalCapacity, label + " compiled total capacity");
    Check(compiled->exposedParameters.size() == expected.exposedCount, label + " compiled exposed count");
    Check(compiled->definition && compiled->definition->emitters.size() == asset.emitters.size(),
          label + " definition emitter count matches");
    if (!compiled->materials.empty()) {
        Check(compiled->materials[0].id == "procedural", label + " compiled material 0 is procedural");
        Check(compiled->materials[0].kind == AssetMaterialKind::Procedural,
              label + " compiled material 0 kind");
    }
    for (std::size_t i = 0; i < asset.materials.size() && i + 1 < compiled->materials.size(); ++i) {
        Check(compiled->materials[i + 1].id == asset.materials[i].id, label + " compiled material order");
        Check(compiled->materials[i + 1].name == asset.materials[i].name, label + " compiled material name");
        Check(compiled->materials[i + 1].kind == asset.materials[i].kind, label + " compiled material kind");
        Check(NearVec4(compiled->materials[i + 1].tint, asset.materials[i].tint),
              label + " compiled material tint");
        Check(compiled->FindMaterial(asset.materials[i].id) == &compiled->materials[i + 1],
              label + " FindMaterial resolves authored material");
    }
    Check(compiled->FindMaterial("missing") == nullptr, label + " FindMaterial missing returns null");
    for (std::size_t i = 0; i < asset.emitters.size() && i < compiled->emitters.size(); ++i) {
        const auto& source = asset.emitters[i];
        const auto& emitter = compiled->emitters[i];
        Check(emitter.id == source.id && emitter.name == source.name, label + " compiled emitter identity");
        Check(emitter.enabled == source.enabled, label + " compiled emitter enabled");
        Check(emitter.materialId == source.material, label + " compiled emitter material id");
        Check(emitter.capacity == source.capacity, label + " compiled emitter capacity");
        Check(emitter.atlasFrame == source.atlasFrame, label + " compiled emitter atlas frame");
        Check(emitter.materialIndex < compiled->materials.size(), label + " compiled emitter material index");
        if (emitter.materialIndex < compiled->materials.size()) {
            Check(compiled->materials[emitter.materialIndex].id == source.material,
                  label + " compiled emitter material index resolves");
        }
        Check(compiled->FindEmitter(source.id) == std::optional<std::size_t>(i),
              label + " FindEmitter resolves index");
    }
    Check(!compiled->FindEmitter("missing").has_value(), label + " FindEmitter missing returns nullopt");
    if (compiled->definition) {
        for (std::size_t i = 0; i < asset.emitters.size() && i < compiled->definition->emitters.size(); ++i) {
            Check(compiled->definition->emitters[i].capacity == asset.emitters[i].capacity,
                  label + " definition capacity");
        }
    }
}

// ---- JSON builders for parser/validator tests --------------------------------

std::string Va3(double x, double y, double z) {
    return "[" + Num(x) + "," + Num(y) + "," + Num(z) + "]";
}

std::string Va4(double x, double y, double z, double w) {
    return "[" + Num(x) + "," + Num(y) + "," + Num(z) + "," + Num(w) + "]";
}

std::string DefaultModules(bool includeBurst = false) {
    std::vector<std::string> modules{
        R"({"id":"rate","type":"spawn_rate","rate":10.0})",
        R"({"id":"origin","type":"initial_position","min":[-0.1,-0.1,0.0],"max":[0.1,0.1,0.2]})",
        R"({"id":"speed","type":"initial_velocity","min":[0.0,0.0,0.0],"max":[0.2,0.2,0.5]})",
        R"({"id":"life","type":"lifetime","min":0.1,"max":0.5})",
        R"({"id":"gravity","type":"gravity","acceleration":[0.0,0.0,-1.0]})",
        R"({"id":"drag","type":"drag","coefficient":0.5})",
        R"({"id":"spin","type":"angular_velocity","radians_per_second":1.0})",
        R"({"id":"size","type":"size_over_life","start":0.5,"end":0.1,"aspect":1.0})",
        R"({"id":"color","type":"color_over_life","colors":[[1,1,1,1],[1,1,1,0]]})",
    };
    if (includeBurst) modules.insert(modules.begin(), R"({"id":"burst","type":"burst","time":0.0,"count":2})");
    return "[" + Join(modules) + "]";
}

std::string MakeMaterial(const std::string& id, const std::string& kind, const std::string& fields = "",
                         const std::string& name = "") {
    std::string out = "{\"id\":" + Quote(id) + ",\"name\":" + Quote(name.empty() ? id : name) +
                      ",\"kind\":" + Quote(kind);
    if (!fields.empty()) out += "," + fields;
    return out + "}";
}

std::string MakeEmitter(const std::string& id, const std::string& material = "procedural",
                        const std::string& capacity = "4", const std::string& startDelay = "0",
                        const std::string& duration = "1.0", const std::string& atlasFrame = "0",
                        const std::string& enabled = "true",
                        const std::string& modules = DefaultModules(), const std::string& name = "") {
    return "{\"id\":" + Quote(id) + ",\"name\":" + Quote(name.empty() ? id : name) +
           ",\"enabled\":" + enabled + ",\"material\":" + Quote(material) +
           ",\"start_delay\":" + startDelay + ",\"duration\":" + duration +
           ",\"capacity\":" + capacity + ",\"atlas_frame\":" + atlasFrame +
           ",\"modules\":" + modules + "}";
}

std::string MakeRoot(const std::string& extra = "", const std::string& schema = "1",
                     const std::string& name = "\"Test\"", const std::string& duration = "1.0") {
    const std::string suffix = extra.empty() ? "" : (extra.front() == ',' ? extra : "," + extra);
    return "\"schema_version\":" + schema + ",\"name\":" + name + ",\"duration\":" + duration + suffix;
}

std::string MakeAsset(const std::string& rootFields, const std::string& materials = "[]",
                      const std::string& emitters = "[]", const std::string& exposed = "") {
    std::string out = "{" + rootFields + ",\"materials\":" + materials + ",\"emitters\":" + emitters;
    if (!exposed.empty()) out += ",\"exposed_parameters\":" + exposed;
    return out + "}";
}

std::string BaseAssetJson(const std::string& rootExtra = "", const std::string& materials = "[]",
                          const std::string& emitters = "", const std::string& exposed = "") {
    const auto emitterList = emitters.empty() ? "[" + MakeEmitter("e") + "]" : emitters;
    return MakeAsset(MakeRoot(rootExtra), materials, emitterList, exposed);
}

void ExpectParseFail(const std::string& json, const std::string& label, const std::string& expected = "") {
    const auto result = Asset::Parse(json);
    Check(!result.asset.has_value(), label + " should be rejected");
    Check(!result.error.empty(), label + " should report an error");
    if (!expected.empty())
        Check(Contains(result.error, expected),
              label + " error should contain '" + expected + "' (got: " + result.error + ")");
}

Flux::AssetParseResult ExpectParseOk(const std::string& json, const std::string& label) {
    auto result = Asset::Parse(json);
    Check(result.asset.has_value(), label + " should parse" + (result.error.empty() ? "" : ": " + result.error));
    Check(result.error.empty(), label + " should clear error");
    return result;
}

Asset MakeValidAsset() {
    Asset asset;
    asset.name = "Test";
    asset.duration = 1.0;
    AssetEmitter emitter;
    emitter.id = "e";
    emitter.name = "E";
    emitter.capacity = 4;
    emitter.duration = 1.0;
    AssetModule lifetime;
    lifetime.id = "life";
    lifetime.type = ModuleType::Lifetime;
    lifetime.minLifetime = 0.1f;
    lifetime.maxLifetime = 0.5f;
    emitter.modules.push_back(lifetime);
    asset.emitters.push_back(emitter);
    return asset;
}

Asset MakeAssetWithModule(const AssetModule& module) {
    Asset asset = MakeValidAsset();
    asset.emitters[0].modules = {module};
    return asset;
}

Asset MakeAssetWithEmitters(std::size_t count, std::size_t capacity = 4) {
    Asset asset;
    asset.name = "Limits";
    asset.duration = 1.0;
    for (std::size_t i = 0; i < count; ++i) {
        AssetEmitter emitter;
        emitter.id = "e" + std::to_string(i);
        emitter.name = emitter.id;
        emitter.capacity = capacity;
        emitter.duration = 1.0;
        asset.emitters.push_back(std::move(emitter));
    }
    return asset;
}

std::vector<AssetModule> MakeModules(std::size_t count) {
    std::vector<AssetModule> modules;
    const std::array<ModuleType, 9> singletons{{ModuleType::SpawnRate, ModuleType::InitialPosition,
                                               ModuleType::InitialVelocity, ModuleType::Lifetime,
                                               ModuleType::Gravity, ModuleType::Drag,
                                               ModuleType::AngularVelocity, ModuleType::SizeOverLife,
                                               ModuleType::ColorOverLife}};
    for (std::size_t i = 0; i < count && i < singletons.size(); ++i) {
        AssetModule module;
        module.id = "m" + std::to_string(i);
        module.type = singletons[i];
        switch (module.type) {
            case ModuleType::SpawnRate: module.rate = 1.0f; break;
            case ModuleType::InitialPosition:
            case ModuleType::InitialVelocity:
                module.min = glm::vec3(0.0f);
                module.max = glm::vec3(1.0f);
                break;
            case ModuleType::Lifetime:
                module.minLifetime = 0.1f;
                module.maxLifetime = 0.2f;
                break;
            case ModuleType::Gravity: module.acceleration = glm::vec3(0.0f, 0.0f, -1.0f); break;
            case ModuleType::Drag: module.drag = 0.5f; break;
            case ModuleType::AngularVelocity: module.angularVelocity = 1.0f; break;
            case ModuleType::SizeOverLife:
                module.startSize = 1.0f;
                module.endSize = 0.5f;
                module.aspectRatio = 1.0f;
                break;
            case ModuleType::ColorOverLife: module.colors = {glm::vec4(1.0f)}; break;
            case ModuleType::Burst: break;
        }
        modules.push_back(std::move(module));
    }
    std::size_t burst = 0;
    while (modules.size() < count) {
        AssetModule module;
        module.id = "burst" + std::to_string(burst++);
        module.type = ModuleType::Burst;
        module.time = 0.0;
        module.count = 1;
        modules.push_back(std::move(module));
    }
    return modules;
}

void ExpectValidateFail(const Asset& asset, const std::string& label, const std::string& expected = "") {
    std::string error;
    const bool valid = asset.Validate(&error);
    Check(!valid, label + " should fail validation");
    Check(!error.empty(), label + " should report validation error");
    if (!expected.empty())
        Check(Contains(error, expected), label + " validation error should contain '" + expected +
                                             "' (got: " + error + ")");
}

void ExpectValidateOk(const Asset& asset, const std::string& label) {
    std::string error = "stale";
    const bool valid = asset.Validate(&error);
    Check(valid, label + " should validate" + (error.empty() ? "" : ": " + error));
    Check(error.empty(), label + " should clear validation error");
}

bool SameBillboard(const Billboard& a, const Billboard& b, bool compareMaterial = true) {
    return NearDVec3(a.center, b.center) && NearVec2(a.size, b.size) && Near(a.roll, b.roll) &&
           NearVec4(a.color, b.color) && (!compareMaterial || a.material == b.material) &&
           NearVec4(a.uvRect, b.uvRect);
}

bool SameBillboardLists(const std::vector<Billboard>& a, const std::vector<Billboard>& b,
                        std::string& mismatch) {
    if (a.size() != b.size()) {
        mismatch = "count " + std::to_string(a.size()) + " vs " + std::to_string(b.size());
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!SameBillboard(a[i], b[i])) {
            mismatch = "billboard " + std::to_string(i);
            return false;
        }
    }
    return true;
}

void Gather(Instance& instance, CaptureSink& sink) {
    sink.Clear();
    instance.GatherBillboards(sink);
}

std::size_t CountEmitterParticles(Runtime& runtime, Instance& instance, std::size_t emitter) {
    const auto total = runtime.Extract(instance.Handle(), nullptr, 0).total;
    if (total == 0) return 0;
    std::vector<ParticleRenderData> particles(total);
    const auto result = runtime.Extract(instance.Handle(), particles.data(), particles.size());
    std::size_t count = 0;
    for (std::size_t i = 0; i < result.written; ++i)
        if (particles[i].emitter == emitter) ++count;
    return count;
}

std::size_t CountBillboardsWithMaterial(const std::vector<Billboard>& billboards, BillboardMaterialId material) {
    std::size_t count = 0;
    for (const auto& sprite : billboards)
        if (sprite.material == material) ++count;
    return count;
}

std::size_t CountBillboardsWithUv(const std::vector<Billboard>& billboards, const glm::vec4& uv) {
    std::size_t count = 0;
    for (const auto& sprite : billboards)
        if (NearVec4(sprite.uvRect, uv)) ++count;
    return count;
}

bool HasUv(const std::vector<Billboard>& billboards, const glm::vec4& uv) {
    return CountBillboardsWithUv(billboards, uv) != 0;
}

// ---- Test sections ------------------------------------------------------------

void TestLoadAndSerializationRoundtrip(const TempDirectory& temp) {
    auto& vfs = VirtualFileSystem::Get();
    vfs.ClearProjectRoot();

    const auto withoutProject = Asset::Load("assets/vfx/SoftGlow.vfx");
    Check(!withoutProject.asset.has_value(), "Load fails without active project root");
    Check(!withoutProject.error.empty(), "Load without project reports an error");

    std::vector<Asset> loaded;
    {
        VfsRootScope root(FixtureRoot);
        Check(vfs.HasProject(), "fixture VFS project root is active");
        for (const auto& expected : kFixtures) {
            const std::string label = expected.path;
            Asset asset = LoadFixtureAsset(expected, "roundtrip");
            if (!asset.name.empty()) {
                CheckAssetAgainstFixture(asset, expected, label);
                const std::string json = asset.ToJson();
                const auto reparsed = Asset::Parse(json);
                Check(reparsed.asset.has_value(), label + " Parse(ToJson) succeeds" +
                                                       (reparsed.error.empty() ? "" : ": " + reparsed.error));
                Check(reparsed.error.empty(), label + " Parse(ToJson) clears error");
                if (reparsed.asset) {
                    Check(reparsed.asset->ToJson() == json, label + " Parse(ToJson) is semantically stable");
                    CheckAssetAgainstFixture(*reparsed.asset, expected, label + " reparsed");
                    ExpectValidateOk(*reparsed.asset, label + " reparsed Validate");
                }
                ExpectValidateOk(asset, label + " loaded Validate");
                const auto compiled = asset.Compile(true);
                Check(compiled.effect != nullptr, label + " Compile(true) succeeds" +
                                                         (compiled.error.empty() ? "" : ": " + compiled.error));
                Check(compiled.error.empty(), label + " Compile(true) clears error");
                CheckCompiledAgainstFixture(asset, expected, compiled.effect, label);
                if (compiled.effect && reparsed.asset) {
                    const auto reparsedCompile = reparsed.asset->Compile(true);
                    Check(reparsedCompile.effect != nullptr, label + " reparsed Compile(true) succeeds");
                    CheckCompiledAgainstFixture(*reparsed.asset, expected, reparsedCompile.effect,
                                                label + " reparsed");
                }
                const auto secondLoad = Asset::Load(expected.path);
                Check(secondLoad.asset.has_value() && secondLoad.asset->ToJson() == json,
                      label + " repeated Load is stable");
                loaded.push_back(std::move(asset));
            }
        }

        // Verify the canonicalized texture paths resolve through the same project.
        for (const auto& asset : loaded) {
            Check(asset.Validate(nullptr), "loaded asset validates without explicit error");
        }

        // Missing/corrupt assets inside the fixture project.
        const auto missing = Asset::Load("assets/vfx/DoesNotExist.vfx");
        Check(!missing.asset.has_value() && !missing.error.empty(), "Load missing asset fails");
        const auto directory = Asset::Load("assets/vfx");
        Check(!directory.asset.has_value() && !directory.error.empty(), "Load directory fails");
        const auto traversal = Asset::Load("../outside.vfx");
        Check(!traversal.asset.has_value() && !traversal.error.empty(), "Load traversal path fails");
        const auto absolute = Asset::Load("/etc/passwd");
        Check(!absolute.asset.has_value() && !absolute.error.empty(), "Load outside absolute path fails");
    }
    Check(!vfs.HasProject(), "VFS project root is cleared after fixture scope");

    // Parse(ToJson) and Compile(false) must work without an active project VFS;
    // Compile(true) must require existing texture files only for textured assets.
    for (std::size_t i = 0; i < loaded.size(); ++i) {
        const Asset& asset = loaded[i];
        const std::string label = kFixtures[i].path;
        const auto reparsed = Asset::Parse(asset.ToJson());
        Check(reparsed.asset.has_value(), label + " can Parse(ToJson) without VFS");
        const auto compiledOffline = asset.Compile(false);
        Check(compiledOffline.effect != nullptr, label + " Compile(false) works without VFS");
        Check(compiledOffline.error.empty(), label + " Compile(false) clears error");
        const auto compiledOnline = asset.Compile(true);
        if (kFixtures[i].materialCount == 0) {
            Check(compiledOnline.effect != nullptr, label + " procedural asset Compile(true) needs no VFS");
        } else {
            Check(compiledOnline.effect == nullptr, label + " textured asset Compile(true) fails without VFS");
            Check(!compiledOnline.error.empty(), label + " offline Compile(true) reports missing texture");
        }
        if (reparsed.asset) {
            Check(reparsed.asset->ToJson() == asset.ToJson(),
                  label + " reparsed ToJson stable without VFS");
        }
    }

    // Save rejects writes without an active project root.
    {
        Asset asset = loaded.empty() ? MakeValidAsset() : loaded.front();
        std::string error;
        Check(!asset.Save("assets/vfx/NoRoot.vfx", &error), "Save fails without active project");
        Check(!error.empty(), "Save without project reports error");
    }

    // Temporary project with copied textures for Save/Load/root isolation.
    const fs::path project = temp.root / "project";
    CopyDirectory(fs::path(FixtureRoot) / "assets", project / "assets");
    {
        VfsRootScope root(project);
        auto softGlow = Asset::Load("assets/vfx/SoftGlow.vfx");
        Check(softGlow.asset.has_value(), "temp project SoftGlow loads");
        if (softGlow.asset) {
            Asset saved = *softGlow.asset;
            saved.name = "Soft Glow Copy";
            saved.description = "Saved through the active project VFS";
            saved.seed = 99991;
            saved.timeScale = 1.25f;
            saved.rateScale = 0.75f;
            ExpectValidateOk(saved, "saved SoftGlow variant Validate");
            std::string error;
            Check(saved.Save("assets/vfx/Saved.vfx", &error), "Save writes to relative project path");
            Check(error.empty(), "Save clears error");
            const fs::path savedPhysical = project / "assets/vfx/Saved.vfx";
            Check(fs::exists(savedPhysical), "Save creates the vfx file on disk");
            const auto loadedSaved = Asset::Load("assets/vfx/Saved.vfx");
            Check(loadedSaved.asset.has_value(), "saved asset loads");
            if (loadedSaved.asset) {
                Check(loadedSaved.asset->ToJson() == saved.ToJson(), "Save/Load preserves semantics");
                Check(loadedSaved.asset->name == "Soft Glow Copy", "Save/Load preserves name");
                Check(loadedSaved.asset->seed == 99991, "Save/Load preserves seed");
                Check(Near(loadedSaved.asset->timeScale, 1.25), "Save/Load preserves time_scale");
            }
            Check(saved.Save("project://assets/vfx/SavedExplicit.vfx", &error),
                  "Save accepts explicit project URI");
            const auto loadedExplicit = Asset::Load("assets/vfx/SavedExplicit.vfx");
            Check(loadedExplicit.asset && loadedExplicit.asset->ToJson() == saved.ToJson(),
                  "Save/Load with explicit project URI preserves semantics");
            Check(saved.Save("assets/vfx/Nested/Deeper/Deep.vfx", &error),
                  "Save creates missing parent directories");
            Check(Asset::Load("assets/vfx/Nested/Deeper/Deep.vfx").asset.has_value(),
                  "saved nested asset loads");
        }

        // Textured Save/Load roundtrip with canonical project:// references.
        auto spark = Asset::Load("assets/vfx/SparkBurst.vfx");
        Check(spark.asset.has_value(), "temp project SparkBurst loads");
        if (spark.asset) {
            Asset saved = *spark.asset;
            saved.description = "Texture references survive save/load";
            saved.seed += 11;
            const std::string before = saved.ToJson();
            Check(saved.Save("assets/vfx/SparkBurstSaved.vfx"), "textured asset Save succeeds");
            const auto reloaded = Asset::Load("assets/vfx/SparkBurstSaved.vfx");
            Check(reloaded.asset.has_value(), "textured saved asset loads");
            if (reloaded.asset) {
                Check(reloaded.asset->ToJson() == before, "textured Save/Load preserves semantics");
                const auto compiled = reloaded.asset->Compile(true);
                Check(compiled.effect != nullptr, "textured saved asset Compile(true) succeeds");
            }
        }

        // Invalid Save inputs.
        {
            Asset invalid = MakeValidAsset();
            invalid.name.clear();
            std::string error;
            Check(!invalid.Save("assets/vfx/Invalid.vfx", &error), "invalid asset Save fails");
            Check(!error.empty(), "invalid Save reports validation error");
            Check(!fs::exists(project / "assets/vfx/Invalid.vfx"), "invalid Save does not create file");

            Asset valid = MakeValidAsset();
            error.clear();
            Check(!valid.Save("../Escape.vfx", &error), "Save traversal path is rejected");
            Check(!error.empty(), "Save traversal reports error");
            Check(!fs::exists(temp.root / "Escape.vfx"), "Save traversal does not escape project root");
            error.clear();
            Check(!valid.Save("", &error), "Save empty path is rejected");
        }

        // Root switching: loading the same project-relative path reads the active root.
        const fs::path tempSoftGlow = project / "assets/vfx/SoftGlow.vfx";
        std::string text = ReadText(tempSoftGlow);
        const std::string needle = "\"name\": \"Soft Glow\"";
        const auto pos = text.find(needle);
        Check(pos != std::string::npos, "temp SoftGlow contains expected name field");
        if (pos != std::string::npos)
            text.replace(pos, needle.size(), "\"name\": \"Temp Glow Project\"");
        WriteText(tempSoftGlow, text);
        const auto fromTemp = Asset::Load("assets/vfx/SoftGlow.vfx");
        Check(fromTemp.asset && fromTemp.asset->name == "Temp Glow Project",
              "Load reflects modified active temp project");

        vfs.SetProjectRoot(FixtureRoot);
        const auto fromFixture = Asset::Load("assets/vfx/SoftGlow.vfx");
        Check(fromFixture.asset && fromFixture.asset->name == "Soft Glow",
              "Load reflects fixture root after project switch");
        vfs.SetProjectRoot(project.string());
        const auto backToTemp = Asset::Load("assets/vfx/SoftGlow.vfx");
        Check(backToTemp.asset && backToTemp.asset->name == "Temp Glow Project",
              "Load reflects temp root after switching back");
    }

    // Temp project corruption/missing texture/oversize/version failures.
    {
        VfsRootScope root(project);
        WriteText(project / "assets/vfx/Broken.vfx", "{ \"schema_version\": 1, ");
        const auto broken = Asset::Load("assets/vfx/Broken.vfx");
        Check(!broken.asset.has_value() && Contains(broken.error, "Malformed .vfx JSON"),
              "Load corrupt JSON reports malformed error");

        WriteText(project / "assets/vfx/Empty.vfx", "");
        const auto empty = Asset::Load("assets/vfx/Empty.vfx");
        Check(!empty.asset.has_value() && !empty.error.empty(), "Load empty asset fails");

        const std::string missingTextureJson = MakeAsset(
            MakeRoot(),
            "[" + MakeMaterial("m", "texture", R"("texture":"assets/textures/missing.png")") + "]",
            "[" + MakeEmitter("e", "m") + "]");
        WriteText(project / "assets/vfx/MissingTexture.vfx", missingTextureJson);
        const auto missingTexture = Asset::Load("assets/vfx/MissingTexture.vfx");
        Check(!missingTexture.asset.has_value(), "Load rejects missing texture resource");
        Check(Contains(missingTexture.error, "missing.png"), "Load missing texture error identifies reference");
        const auto parsedMissing = Asset::Parse(missingTextureJson);
        Check(parsedMissing.asset.has_value(), "Parse accepts syntactically valid missing texture reference");
        if (parsedMissing.asset) {
            const auto offline = parsedMissing.asset->Compile(false);
            Check(offline.effect != nullptr, "Compile(false) ignores missing texture resource");
            const auto online = parsedMissing.asset->Compile(true);
            Check(online.effect == nullptr && !online.error.empty(),
                  "Compile(true) rejects missing texture resource");
        }

        const std::string unsupportedVersion = MakeAsset(
            MakeRoot("", "2", "\"Future\"", "1.0"), "[]", "[" + MakeEmitter("e") + "]");
        WriteText(project / "assets/vfx/Future.vfx", unsupportedVersion);
        const auto future = Asset::Load("assets/vfx/Future.vfx");
        Check(!future.asset.has_value() && Contains(future.error, "schema_version"),
              "Load rejects unsupported schema version");

        const std::string oversized(MaxVfxFileBytes + 1, ' ');
        WriteText(project / "assets/vfx/Oversized.vfx", oversized);
        const auto oversizedAsset = Asset::Load("assets/vfx/Oversized.vfx");
        Check(!oversizedAsset.asset.has_value() && Contains(oversizedAsset.error, "exceeds"),
              "Load rejects oversized file");
    }
}

void TestParseDefaultsAndModuleMapping() {
    // Optional defaults: name, looping, seed, scales, simulation space, material,
    // enabled, start_delay, emitter duration, atlas frame, modules, exposed params.
    const std::string defaultsJson = R"({
        "schema_version": 1,
        "name": "Defaults",
        "duration": 2.5,
        "materials": [
            {"id": "proc", "kind": "procedural"},
            {"id": "tex", "kind": "texture", "texture": "assets/textures/glow.png", "atlas": {}}
        ],
        "emitters": [
            {"id": "e", "start_delay": 0.5, "capacity": 3},
            {"id": "textured", "material": "tex", "enabled": false, "capacity": 2}
        ]
    })";
    const auto defaults = ExpectParseOk(defaultsJson, "defaults asset");
    if (defaults.asset) {
        const Asset& asset = *defaults.asset;
        Check(asset.description.empty(), "default description empty");
        Check(!asset.looping, "default looping false");
        Check(asset.seed == 0, "default seed zero");
        Check(Near(asset.timeScale, 1.0) && Near(asset.rateScale, 1.0), "default scale values");
        Check(asset.simulationSpace == SimulationSpace::Local, "default simulation space local");
        Check(asset.materials.size() == 2, "defaults materials parsed");
        if (asset.materials.size() == 2) {
            Check(asset.materials[0].name == "proc", "procedural material name defaults to id");
            Check(asset.materials[0].kind == AssetMaterialKind::Procedural, "procedural kind");
            Check(asset.materials[0].role == MaterialTextureRole::Color, "procedural role default color");
            Check(Near(asset.materials[0].emissiveIntensity, 1.0), "material emissive default 1");
            Check(NearVec4(asset.materials[0].tint, glm::vec4(1.0f)), "material tint default white");
            Check(asset.materials[1].name == "tex", "texture material name defaults to id");
            Check(asset.materials[1].kind == AssetMaterialKind::Texture, "texture kind");
            Check(asset.materials[1].role == MaterialTextureRole::Color, "texture role default color");
            Check(asset.materials[1].atlas.has_value(), "empty atlas object creates atlas");
            if (asset.materials[1].atlas) {
                Check(asset.materials[1].atlas->columns == 1 && asset.materials[1].atlas->rows == 1 &&
                          Near(asset.materials[1].atlas->padding, 0.0),
                      "atlas defaults columns/rows 1 padding 0");
            }
        }
        Check(asset.emitters.size() == 2, "defaults emitters parsed");
        if (asset.emitters.size() == 2) {
            Check(asset.emitters[0].name == "e", "emitter name defaults to id");
            Check(asset.emitters[0].enabled, "emitter enabled defaults true");
            Check(asset.emitters[0].material == "procedural", "emitter material defaults procedural");
            Check(Near(asset.emitters[0].duration, 2.0), "emitter duration defaults to effect remainder");
            Check(asset.emitters[0].atlasFrame == 0, "emitter atlas frame defaults 0");
            Check(asset.emitters[0].modules.empty(), "emitter modules default empty");
            Check(!asset.emitters[1].enabled, "emitter enabled false parsed");
            Check(asset.emitters[1].material == "tex", "emitter material reference parsed");
            Check(Near(asset.emitters[1].duration, 2.5), "second emitter duration defaults to effect duration");
        }
        Check(asset.exposedParameters.empty(), "exposed parameters default empty");
    }

    const std::string allModulesJson = R"({
        "schema_version": 1,
        "name": "All Modules",
        "duration": 1.0,
        "looping": false,
        "seed": 42,
        "time_scale": 1.5,
        "rate_scale": 0.5,
        "simulation_space": "local",
        "emitters": [
            {
                "id": "all",
                "name": "All Modules",
                "capacity": 16,
                "start_delay": 0.1,
                "duration": 0.9,
                "modules": [
                    {"id": "rate", "type": "spawn_rate", "rate": 12.5},
                    {"id": "b1", "type": "burst", "time": 0.75, "count": 3},
                    {"id": "b2", "type": "burst", "time": 0.25, "count": 7},
                    {"id": "pos", "type": "initial_position", "min": [-1,-2,-3], "max": [4,5,6]},
                    {"id": "vel", "type": "initial_velocity", "min": [0.1,0.2,0.3], "max": [0.4,0.5,0.6]},
                    {"id": "life", "type": "lifetime", "min": 0.7, "max": 1.3},
                    {"id": "grav", "type": "gravity", "acceleration": [0,-9.8,1.5]},
                    {"id": "drag", "type": "drag", "coefficient": 2.25},
                    {"id": "spin", "type": "angular_velocity", "radians_per_second": -3.5},
                    {"id": "size", "type": "size_over_life", "start": 2.5, "end": 0.25, "aspect": 1.75},
                    {"id": "color", "type": "color_over_life",
                     "colors": [[1,0.5,0,1],[0,0.25,1,0.5]]}
                ]
            }
        ],
        "exposed_parameters": [
            {"id": "tempo", "target": "time_scale", "min_value": 0.5, "max_value": 2.0},
            {"id": "rate", "name": "Rate", "target": "rate_scale", "min_value": 0.25, "max_value": 1.5},
            {"id": "seed", "target": "seed"}
        ]
    })";
    const auto all = ExpectParseOk(allModulesJson, "all module types");
    if (all.asset) {
        const Asset& asset = *all.asset;
        Check(asset.seed == 42, "seed parsed");
        Check(Near(asset.timeScale, 1.5) && Near(asset.rateScale, 0.5), "scales parsed");
        Check(asset.emitters.size() == 1, "all modules has one emitter");
        Check(asset.exposedParameters.size() == 3, "exposed parameter count");
        if (asset.exposedParameters.size() == 3) {
            Check(asset.exposedParameters[0].name == "tempo", "exposed name defaults to id");
            Check(asset.exposedParameters[0].target == ExposedParameterTarget::TimeScale, "tempo target");
            Check(Near(asset.exposedParameters[0].minValue, 0.5) &&
                      Near(asset.exposedParameters[0].maxValue, 2.0),
                  "exposed range parsed");
            Check(asset.exposedParameters[1].name == "Rate", "exposed explicit name");
            Check(asset.exposedParameters[1].target == ExposedParameterTarget::RateScale, "rate target");
            Check(asset.exposedParameters[2].target == ExposedParameterTarget::Seed, "seed target");
        }
        if (asset.emitters.size() == 1) {
            const AssetEmitter& emitter = asset.emitters[0];
            Check(emitter.modules.size() == 11, "all modules parsed count");
            if (emitter.modules.size() == 11) {
                Check(emitter.modules[0].type == ModuleType::SpawnRate &&
                          Near(emitter.modules[0].rate, 12.5),
                      "spawn_rate parsed");
                Check(emitter.modules[1].type == ModuleType::Burst &&
                          Near(emitter.modules[1].time, 0.75) && emitter.modules[1].count == 3,
                      "first burst parsed");
                Check(emitter.modules[2].type == ModuleType::Burst &&
                          Near(emitter.modules[2].time, 0.25) && emitter.modules[2].count == 7,
                      "second burst parsed");
                Check(emitter.modules[3].type == ModuleType::InitialPosition &&
                          NearVec3(emitter.modules[3].min, glm::vec3(-1.0f, -2.0f, -3.0f)) &&
                          NearVec3(emitter.modules[3].max, glm::vec3(4.0f, 5.0f, 6.0f)),
                      "initial_position parsed");
                Check(emitter.modules[4].type == ModuleType::InitialVelocity &&
                          NearVec3(emitter.modules[4].min, glm::vec3(0.1f, 0.2f, 0.3f)) &&
                          NearVec3(emitter.modules[4].max, glm::vec3(0.4f, 0.5f, 0.6f)),
                      "initial_velocity parsed");
                Check(emitter.modules[5].type == ModuleType::Lifetime &&
                          Near(emitter.modules[5].minLifetime, 0.7) &&
                          Near(emitter.modules[5].maxLifetime, 1.3),
                      "lifetime parsed");
                Check(emitter.modules[6].type == ModuleType::Gravity &&
                          NearVec3(emitter.modules[6].acceleration, glm::vec3(0.0f, -9.8f, 1.5f)),
                      "gravity parsed");
                Check(emitter.modules[7].type == ModuleType::Drag &&
                          Near(emitter.modules[7].drag, 2.25),
                      "drag parsed");
                Check(emitter.modules[8].type == ModuleType::AngularVelocity &&
                          Near(emitter.modules[8].angularVelocity, -3.5),
                      "angular_velocity parsed");
                Check(emitter.modules[9].type == ModuleType::SizeOverLife &&
                          Near(emitter.modules[9].startSize, 2.5) &&
                          Near(emitter.modules[9].endSize, 0.25) &&
                          Near(emitter.modules[9].aspectRatio, 1.75),
                      "size_over_life parsed");
                Check(emitter.modules[10].type == ModuleType::ColorOverLife &&
                          emitter.modules[10].colors.size() == 2 &&
                          NearVec4(emitter.modules[10].colors[0], glm::vec4(1.0f, 0.5f, 0.0f, 1.0f)) &&
                          NearVec4(emitter.modules[10].colors[1], glm::vec4(0.0f, 0.25f, 1.0f, 0.5f)),
                      "color_over_life parsed");
            }
        }
        const auto compiled = asset.Compile(false);
        Check(compiled.effect != nullptr, "all modules compile");
        if (compiled.effect && compiled.effect->definition) {
            const auto& definition = *compiled.effect->definition;
            Check(definition.duration == 1.0 && !definition.looping, "definition duration/looping");
            Check(definition.emitters.size() == 1, "definition one emitter");
            if (definition.emitters.size() == 1) {
                const auto& emitter = definition.emitters[0];
                Check(emitter.capacity == 16 && Near(emitter.startDelay, 0.1) &&
                          Near(emitter.emissionEnd, 1.0),
                      "definition capacity and emission window");
                Check(Near(emitter.rate, 12.5), "definition spawn rate");
                Check(emitter.bursts.size() == 2, "definition burst count");
                if (emitter.bursts.size() == 2) {
                    Check(Near(emitter.bursts[0].time, 0.35) && emitter.bursts[0].count == 7 &&
                              Near(emitter.bursts[1].time, 0.85) && emitter.bursts[1].count == 3,
                          "definition bursts are sorted with start delay applied");
                }
                Check(NearVec3(emitter.positionMin, glm::vec3(-1.0f, -2.0f, -3.0f)) &&
                          NearVec3(emitter.positionMax, glm::vec3(4.0f, 5.0f, 6.0f)),
                      "definition positions");
                Check(NearVec3(emitter.velocityMin, glm::vec3(0.1f, 0.2f, 0.3f)) &&
                          NearVec3(emitter.velocityMax, glm::vec3(0.4f, 0.5f, 0.6f)),
                      "definition velocities");
                Check(Near(emitter.lifetimeMin, 0.7) && Near(emitter.lifetimeMax, 1.3),
                      "definition lifetimes");
                Check(NearVec3(emitter.gravity, glm::vec3(0.0f, -9.8f, 1.5f)), "definition gravity");
                Check(Near(emitter.linearDrag, 2.25), "definition drag");
                Check(Near(emitter.angularVelocity, -3.5), "definition angular velocity");
                Check(Near(emitter.startSize, 2.5) && Near(emitter.endSize, 0.25), "definition sizes");
                Check(emitter.colorOverLife.size() == 2, "definition color stops");
                Check(compiled.effect->emitters.size() == 1 &&
                          Near(compiled.effect->emitters[0].aspectRatio, 1.75),
                      "compiled aspect ratio");
            }
        }
        if (compiled.effect) {
            CheckCompiledAgainstFixture(asset,
                                        {"", asset.name.c_str(), 1.0, false, 42, SimulationSpace::Local,
                                         0, 1, 16, "all", "all", 3},
                                        compiled.effect, "all modules");
        }
    }
}

void TestParseRejectsInvalidAssets() {
    const std::string malformedPrefix = "malformed JSON ";
    ExpectParseFail("", malformedPrefix + "empty");
    ExpectParseFail("   ", malformedPrefix + "whitespace");
    ExpectParseFail("{", malformedPrefix + "unterminated");
    ExpectParseFail("not json", malformedPrefix + "text");
    ExpectParseFail("[]", malformedPrefix + "array root");
    ExpectParseFail("null", malformedPrefix + "null root");
    ExpectParseFail("{}", malformedPrefix + "empty object");
    ExpectParseFail(BaseAssetJson() + " trailing", malformedPrefix + "trailing input");

    const std::string sizedTooLarge(MaxVfxFileBytes + 1, ' ');
    ExpectParseFail(sizedTooLarge, "oversized JSON", "exceeds");
    ExpectParseFail(std::string("{") + std::string(MaxVfxFileBytes, ' '), "oversized malformed JSON", "exceeds");

    // Missing required top-level fields and wrong top-level types.
    ExpectParseFail(R"({"name":"Test","duration":1.0,"emitters":[]})", "missing schema_version", "schema_version");
    ExpectParseFail(R"({"schema_version":1,"duration":1.0,"emitters":[]})", "missing name", "name");
    ExpectParseFail(R"({"schema_version":1,"name":"Test","emitters":[]})", "missing duration", "duration");
    ExpectParseFail(R"({"schema_version":1,"name":"Test","duration":1.0})", "missing emitters", "emitters");
    ExpectParseFail(MakeAsset(MakeRoot("", "\"1\"")), "schema_version wrong type");
    ExpectParseFail(MakeAsset(MakeRoot("", "1.5")), "fractional schema_version");
    ExpectParseFail(MakeAsset(MakeRoot("", "-1")), "negative schema_version");
    ExpectParseFail(MakeAsset(MakeRoot("", "2")), "unsupported version 2", "schema_version");
    ExpectParseFail(MakeAsset(MakeRoot("", "0")), "unsupported version 0", "schema_version");
    ExpectParseFail(MakeAsset(MakeRoot("", "999")), "unsupported version 999", "schema_version");
    ExpectParseFail(MakeAsset(MakeRoot("", "4294967296")), "schema_version overflow", "schema_version");
    ExpectParseFail(MakeAsset(MakeRoot("", "1", "123")), "name wrong type");
    ExpectParseFail(MakeAsset(MakeRoot("", "1", "\"\"")), "empty name");
    ExpectParseFail(MakeAsset(MakeRoot("", "1", Quote(std::string(129, 'a')))), "name too long");
    ExpectParseFail(MakeAsset(MakeRoot("", "1", "\"Test\"", "\"1\"")), "duration wrong type");
    ExpectParseFail(MakeAsset(MakeRoot("", "1", "\"Test\"", "-1")), "negative duration");
    ExpectParseFail(MakeAsset(MakeRoot(), "[]", "{}"), "emitters wrong type");
    ExpectParseFail(MakeAsset(MakeRoot(), "{}", "[" + MakeEmitter("e") + "]"), "materials wrong type");
    ExpectParseFail(MakeAsset(MakeRoot(), "[1]", "[" + MakeEmitter("e") + "]"), "material not object");
    ExpectParseFail(MakeAsset(MakeRoot(",\"looping\":1")), "looping wrong type");
    ExpectParseFail(MakeAsset(MakeRoot(",\"time_scale\":\"1\"")), "time_scale wrong type");
    ExpectParseFail(MakeAsset(MakeRoot(",\"rate_scale\":-0.1")), "negative rate_scale");
    ExpectParseFail(MakeAsset(MakeRoot(",\"time_scale\":-0.1")), "negative time_scale");
    ExpectParseFail(MakeAsset(MakeRoot(",\"simulation_space\":\"galaxy\"")), "unknown simulation space");
    ExpectParseFail(MakeAsset(MakeRoot(",\"seed\":-1")), "negative seed");
    ExpectParseFail(MakeAsset(MakeRoot(",\"seed\":1.5")), "fractional seed");
    ExpectParseFail(MakeAsset(MakeRoot(",\"seed\":4294967296")), "seed overflow");
    ExpectParseFail(MakeAsset(MakeRoot(",\"seed\":\"7\"")), "seed wrong type");
    ExpectParseFail(MakeAsset(MakeRoot(",\"unknown\":1")), "unknown root field", "unknown field");
    ExpectParseFail(MakeAsset(MakeRoot(), "[]", "[" + MakeEmitter("e") + "]", "[1]"),
                    "exposed parameter not object");
    ExpectParseFail(MakeAsset(MakeRoot(), "[]", "[" + MakeEmitter("e") + "]", "{}"),
                    "exposed_parameters not array entries");
    ExpectParseFail(MakeAsset(MakeRoot(",\"description\":" + Quote(std::string(4097, 'd')))), "description too long");

    // Looping duration minimum boundary.
    {
        const std::string tooShort = MakeAsset(MakeRoot(",\"looping\":true", "1", "\"Test\"", "0.001"), "[]",
                                               "[" + MakeEmitter("e", "procedural", "1", "0", "0.001",
                                                                 "0", "true", "[]") + "]", "");
        ExpectParseFail(tooShort, "looping duration below fixed step");
        const std::string minimum = MakeAsset(
            MakeRoot(",\"looping\":true", "1", "\"Test\"", Num(TickTime)), "[]",
            "[" + MakeEmitter("e", "procedural", "1", "0", Num(TickTime), "0", "true", "[]") + "]");
        ExpectParseOk(minimum, "looping duration at fixed step minimum");
        const std::string oneShotZero = MakeAsset(
            MakeRoot(",\"looping\":false", "1", "\"Test\"", "0"), "[]",
            "[" + MakeEmitter("e", "procedural", "1", "0", "0", "0", "true", "[]") + "]");
        ExpectParseOk(oneShotZero, "zero-duration non-looping asset with zero-duration emitter");
    }

    // Materials.
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "procedural") + "," +
                                              MakeMaterial("m", "procedural") + "]"),
                    "duplicate material id", "duplicate");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("procedural", "procedural") + "]"),
                    "reserved procedural material id", "reserved");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "procedural") + "," +
                                              MakeMaterial("m", "texture", R"("texture":"assets/textures/glow.png")") + "]"),
                    "duplicate material id across kinds", "duplicate");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "shader") + "]"),
                    "unknown material kind", "kind");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "procedural", R"("texture":"assets/textures/glow.png")") + "]"),
                    "procedural material texture field", "unknown field");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "procedural", R"("role":"color")") + "]"),
                    "procedural material role field", "unknown field");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "procedural", R"("atlas":{"columns":1,"rows":1})") + "]"),
                    "procedural material atlas field", "unknown field");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + std::string(R"({"id":"m","name":")") +
                                              std::string(129, 'n') +
                                              R"(","kind":"procedural"})" + "]"),
                    "material name too long");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "procedural",
                                                             R"("emissive_intensity":-1)") + "]"),
                    "negative emissive intensity");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "procedural", R"("tint":[-1,1,1,1])") + "]"),
                    "negative tint component");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "procedural", R"("tint":[1,1,1,1.5])") + "]"),
                    "tint alpha above one");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "procedural", R"("tint":[1,1,1,-0.1])") + "]"),
                    "tint alpha negative");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "procedural", R"("tint":[1,1,1])") + "]"),
                    "tint wrong length");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "procedural", R"("unknown":1)") + "]"),
                    "unknown material field", "unknown field");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + std::string(R"({"kind":"procedural"})") + "]"),
                    "material missing id", "id");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + std::string(R"({"id":"m"})") + "]"),
                    "material missing kind", "kind");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture") + "]"),
                    "texture material missing texture", "texture");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture", R"("texture":"")") + "]"),
                    "texture path empty");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture", R"("texture":"/abs/glow.png")") + "]"),
                    "texture path absolute");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture", R"("texture":"../escape.png")") + "]"),
                    "texture path traversal");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture", R"("texture":"assets/../glow.png")") + "]"),
                    "texture path internal traversal");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture", R"("texture":"assets//glow.png")") + "]"),
                    "texture path empty segment");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture", R"("texture":"assets\\glow.png")") + "]"),
                    "texture path backslash");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture", R"("texture":"file://assets/glow.png")") + "]"),
                    "texture path unsupported scheme");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture", R"("texture":"C:/glow.png")") + "]"),
                    "texture path drive");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                             R"("texture":")" + std::string(513, 'p') + R"(")") + "]"),
                    "texture path too long");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                             R"("texture":"assets/textures/glow.png","role":"normal")") + "]"),
                    "texture role normal rejected");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                             R"("texture":"assets/textures/glow.png","role":"bogus")") + "]"),
                    "texture role bogus");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                             R"("texture":"assets/textures/glow.png","unknown":1)") + "]"),
                    "unknown texture material field");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                             R"("texture":"assets/textures/glow.png","atlas":{"columns":0})") + "]"),
                    "atlas zero columns");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                             R"("texture":"assets/textures/glow.png","atlas":{"rows":0})") + "]"),
                    "atlas zero rows");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                             R"("texture":"assets/textures/glow.png","atlas":{"columns":65})") + "]"),
                    "atlas columns above 64");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                             R"("texture":"assets/textures/glow.png","atlas":{"rows":65})") + "]"),
                    "atlas rows above 64");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                             R"("texture":"assets/textures/glow.png","atlas":{"columns":17,"rows":16})") + "]"),
                    "atlas frame count above 256");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                             R"("texture":"assets/textures/glow.png","atlas":{"padding":-0.1})") + "]"),
                    "atlas negative padding");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                             R"("texture":"assets/textures/glow.png","atlas":{"padding":0.5})") + "]"),
                    "atlas padding consumes cell");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                             R"("texture":"assets/textures/glow.png","atlas":{"columns":2,"rows":2,"padding":0.25})") + "]"),
                    "atlas padding exactly half cell");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                             R"("texture":"assets/textures/glow.png","atlas":{"unknown":1})") + "]"),
                    "unknown atlas field");
    ExpectParseFail(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                             R"("texture":"assets/textures/glow.png","atlas":{"columns":4294967296})") + "]"),
                    "atlas dimensions overflow");
    ExpectParseOk(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                           R"("texture":"assets/textures/glow.png","atlas":{"columns":16,"rows":16})") + "]"),
                  "atlas max frame count accepted");
    ExpectParseOk(MakeAsset(MakeRoot(), "[" + MakeMaterial("m", "texture",
                                                           R"("texture":"assets/textures/glow.png","atlas":{"columns":2,"rows":2,"padding":0.24})") + "]"),
                  "atlas padding near boundary accepted");

    // Emitters.
    const std::string textureMat = "[" + MakeMaterial("tex", "texture",
        R"("texture":"assets/textures/glow.png","atlas":{"columns":2,"rows":2,"padding":0.0625})") + "]";
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e") + "," + MakeEmitter("e") + "]"),
                    "duplicate emitter id", "duplicate");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "missing") + "]"),
                    "unknown material reference", "material");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("") + "]"), "empty emitter id");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("bad id") + "]"), "invalid emitter id character");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter(std::string(65, 'e')) + "]"),
                    "emitter id too long");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                              "true", DefaultModules(), std::string(129, 'n')) + "]"),
                    "emitter name too long");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "-0.1") + "]"),
                    "negative emitter start delay");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "-0.1") + "]"),
                    "negative emitter duration");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0.6", "0.5") + "]"),
                    "emitter window exceeds effect duration");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "1.5", "0") + "]"),
                    "emitter start delay exceeds effect duration");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "0") + "]"),
                    "zero emitter capacity");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "-1") + "]"),
                    "negative emitter capacity");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "1.5") + "]"),
                    "fractional emitter capacity");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "65537") + "]"),
                    "emitter capacity above max");
    ExpectParseOk(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "65536") + "]"),
                  "emitter capacity at max");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "1") + "]"),
                    "procedural emitter atlas frame beyond frame count");
    ExpectParseFail(BaseAssetJson("", textureMat, "[" + MakeEmitter("e", "tex", "4", "0", "1", "4") + "]"),
                    "atlas emitter frame beyond material frame count");
    ExpectParseOk(BaseAssetJson("", textureMat, "[" + MakeEmitter("e", "tex", "4", "0", "1", "3") + "]"),
                  "atlas emitter max frame accepted");
    {
        std::string raw = R"({"schema_version":1,"name":"NoDuration","duration":2.0,"emitters":[)"
                          R"({"id":"e","start_delay":0.5,"capacity":2,"material":"procedural"}]})";
        auto parsed = ExpectParseOk(raw, "emitter without modules or explicit duration");
        if (parsed.asset && !parsed.asset->emitters.empty())
            Check(Near(parsed.asset->emitters[0].duration, 1.5) &&
                      parsed.asset->emitters[0].modules.empty(),
                  "emitter omits duration and modules defaults");
        const std::string startPastEnd =
            R"({"schema_version":1,"name":"Past","duration":1.0,"emitters":[)"
            R"({"id":"e","start_delay":2.0,"capacity":2}]})";
        ExpectParseFail(startPastEnd, "emitter omitted duration with start past effect end");
    }
    {
        std::vector<std::string> emitters;
        for (std::size_t i = 0; i < 4; ++i)
            emitters.push_back(MakeEmitter("e" + std::to_string(i), "procedural", "65536", "0", "1",
                                           "0", "true", "[]"));
        ExpectParseOk(BaseAssetJson("", "[]", "[" + Join(emitters) + "]"),
                      "total capacity exactly max accepted");
        emitters.push_back(MakeEmitter("e4", "procedural", "1", "0", "1", "0", "true", "[]"));
        ExpectParseFail(BaseAssetJson("", "[]", "[" + Join(emitters) + "]"),
                        "total capacity exceeds max", "total emitter capacity");
    }

    // Modules: missing/invalid fields and value ranges.
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                              "true", "{}") + "]"),
                    "modules not array");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                              "true", "[1]") + "]"),
                    "module not object");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                              "true", R"([{"id":"m","type":"bogus"}])") + "]"),
                    "unknown module type");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                              "true", R"([{"type":"spawn_rate","rate":1}])") + "]"),
                    "module missing id");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                              "true", R"([{"id":"m"}])") + "]"),
                    "module missing type");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                              "true", R"([{"id":"m","type":"spawn_rate","rate":1,"extra":1}])") + "]"),
                    "unknown module field");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                              "true", R"([{"id":"a","type":"spawn_rate","rate":1},{"id":"a","type":"spawn_rate","rate":2}])") + "]"),
                    "duplicate module id");
    ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                              "true", R"([{"id":"a","type":"lifetime","min":0.1,"max":1},{"id":"b","type":"lifetime","min":0.1,"max":1}])") + "]"),
                    "duplicate singleton module type");
    ExpectParseOk(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                            "true", R"([{"id":"a","type":"burst","time":0,"count":1},{"id":"b","type":"burst","time":0.5,"count":2}])") + "]"),
                  "multiple burst modules allowed");
    {
        // Missing required fields for every module type.
        const std::array<std::pair<const char*, const char*>, 10> missingFields{{
            {"spawn_rate", R"([{"id":"m","type":"spawn_rate"}])"},
            {"burst time", R"([{"id":"m","type":"burst","count":1}])"},
            {"burst count", R"([{"id":"m","type":"burst","time":0}])"},
            {"initial_position min", R"([{"id":"m","type":"initial_position","max":[1,1,1]}])"},
            {"initial_position max", R"([{"id":"m","type":"initial_position","min":[0,0,0]}])"},
            {"initial_velocity max", R"([{"id":"m","type":"initial_velocity","min":[0,0,0]}])"},
            {"lifetime min", R"([{"id":"m","type":"lifetime","max":1}])"},
            {"gravity acceleration", R"([{"id":"m","type":"gravity"}])"},
            {"drag coefficient", R"([{"id":"m","type":"drag"}])"},
            {"color colors", R"([{"id":"m","type":"color_over_life"}])"},
        }};
        for (const auto& [name, modules] : missingFields)
            ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                                      "true", modules) + "]"),
                            std::string("module missing ") + name);
        ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                                  "true", R"([{"id":"m","type":"angular_velocity"}])") + "]"),
                        "module missing angular velocity");
        ExpectParseFail(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                                  "true", R"([{"id":"m","type":"size_over_life","start":1}])") + "]"),
                        "module size_over_life missing end");
    }
    {
        // size_over_life: start and end are required, aspect is optional.
        ExpectParseOk(BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                                "true", R"([{"id":"m","type":"size_over_life","start":1,"end":0.5}])") + "]"),
                      "size_over_life aspect is optional");
    }

    auto moduleAsset = [](const std::string& modules) {
        return BaseAssetJson("", "[]", "[" + MakeEmitter("e", "procedural", "4", "0", "1", "0",
                                                         "true", modules) + "]");
    };
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"spawn_rate","rate":-1}])"), "negative spawn rate");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"spawn_rate","rate":"1"}])"), "spawn rate wrong type");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"burst","time":-0.1,"count":1}])"), "negative burst time");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"burst","time":1.1,"count":1}])"),
                    "burst time past emitter duration");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"burst","time":0,"count":-1}])"), "negative burst count");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"burst","time":0,"count":1.5}])"),
                    "fractional burst count");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"burst","time":0,"count":65537}])"),
                    "burst count above max");
    ExpectParseOk(moduleAsset(R"([{"id":"m","type":"burst","time":0.5,"count":65536}])"),
                  "burst count at max accepted");
    {
        const std::string delayed = MakeAsset(
            MakeRoot(), "[]",
            "[{\"id\":\"e\",\"material\":\"procedural\",\"capacity\":4,\"start_delay\":0.2,\"duration\":0.5,"
            "\"atlas_frame\":0,\"enabled\":true,\"name\":\"e\",\"modules\":[{\"id\":\"b\",\"type\":\"burst\",\"time\":0.5,\"count\":1}]}]");
        ExpectParseOk(delayed, "burst time at emitter duration boundary accepted");
        const std::string delayedOver = MakeAsset(
            MakeRoot(), "[]",
            "[{\"id\":\"e\",\"material\":\"procedural\",\"capacity\":4,\"start_delay\":0.2,\"duration\":0.5,"
            "\"atlas_frame\":0,\"enabled\":true,\"name\":\"e\",\"modules\":[{\"id\":\"b\",\"type\":\"burst\",\"time\":0.5001,\"count\":1}]}]");
        ExpectParseFail(delayedOver, "burst time just past emitter duration rejected");
    }
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"initial_position","min":[2,0,0],"max":[1,0,0]}])"),
                    "initial_position min exceeds max");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"initial_position","min":[0,0],"max":[1,1]}])"),
                    "initial_position wrong vector length");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"initial_velocity","min":[0,1,0],"max":[1,0,0]}])"),
                    "initial_velocity min exceeds max");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"initial_velocity","min":[0,0,0],"max":"bad"}])"),
                    "initial_velocity wrong type");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"lifetime","min":0,"max":1}])"), "zero lifetime min");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"lifetime","min":-0.1,"max":1}])"), "negative lifetime min");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"lifetime","min":1,"max":0.5}])"), "lifetime min above max");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"gravity","acceleration":[0,-9.8]}])"),
                    "gravity wrong vector length");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"gravity","acceleration":"down"}])"),
                    "gravity wrong type");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"drag","coefficient":-0.1}])"), "negative drag");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"drag","coefficient":"0.5"}])"), "drag wrong type");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"angular_velocity","radians_per_second":"fast"}])"),
                    "angular velocity wrong type");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"size_over_life","start":0,"end":1,"aspect":1}])"),
                    "size_over_life zero start");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"size_over_life","start":1,"end":-1,"aspect":1}])"),
                    "size_over_life negative end");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"size_over_life","start":1,"end":0.5,"aspect":0}])"),
                    "size_over_life zero aspect");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"size_over_life","start":1,"end":0.5,"aspect":-1}])"),
                    "size_over_life negative aspect");
    ExpectParseOk(moduleAsset(R"([{"id":"m","type":"size_over_life","start":1,"end":0}])"),
                  "size_over_life defaults aspect and permits zero end");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"color_over_life","colors":[]}])"),
                    "color_over_life empty colors");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"color_over_life","colors":[1]}])"),
                    "color_over_life non-array color");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"color_over_life","colors":[[1,1,1]]}])"),
                    "color_over_life short color");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"color_over_life","colors":[[1,1,1,1.5]]}])"),
                    "color_over_life alpha above one");
    ExpectParseFail(moduleAsset(R"([{"id":"m","type":"color_over_life","colors":[[-0.1,1,1,1]]}])"),
                    "color_over_life negative channel");
    {
        std::vector<std::string> stops(33, "[1,1,1,1]");
        ExpectParseFail(moduleAsset("[{\"id\":\"m\",\"type\":\"color_over_life\",\"colors\":[" +
                                    Join(stops) + "]}]"),
                        "color_over_life too many stops");
        stops.resize(32);
        ExpectParseOk(moduleAsset("[{\"id\":\"m\",\"type\":\"color_over_life\",\"colors\":[" +
                                  Join(stops) + "]}]"),
                      "color_over_life max stops accepted");
    }
    {
        std::vector<std::string> modules;
        for (std::size_t i = 0; i < 33; ++i)
            modules.push_back(R"({"id":"b)" + std::to_string(i) + "\",\"type\":\"burst\",\"time\":0,\"count\":1}");
        ExpectParseFail(moduleAsset("[" + Join(modules) + "]"), "too many modules", "too many modules");
    }
    {
        std::vector<std::string> modules;
        for (std::size_t i = 0; i < 32; ++i)
            modules.push_back(R"({"id":"b)" + std::to_string(i) + "\",\"type\":\"burst\",\"time\":0,\"count\":1}");
        ExpectParseOk(moduleAsset("[" + Join(modules) + "]"), "max modules accepted");
    }

    // Exposed parameters.
    ExpectParseFail(BaseAssetJson("", "[]", "[]", R"([{"id":"p","target":"time_scale","min_value":0,"max_value":2},{"id":"p","target":"rate_scale","min_value":0,"max_value":2}])"),
                    "duplicate exposed parameter id");
    ExpectParseFail(BaseAssetJson("", "[]", "[]", R"([{"id":"a","target":"time_scale","min_value":0,"max_value":2},{"id":"b","target":"time_scale","min_value":0,"max_value":2}])"),
                    "duplicate exposed parameter target");
    ExpectParseFail(BaseAssetJson("", "[]", "[]", R"([{"id":"s","target":"seed","min_value":0}])"),
                    "seed exposed parameter min_value rejected");
    ExpectParseFail(BaseAssetJson("", "[]", "[]", R"([{"id":"s","target":"seed","max_value":10}])"),
                    "seed exposed parameter max_value rejected");
    ExpectParseFail(BaseAssetJson("", "[]", "[]", R"([{"target":"seed"}])"), "exposed parameter missing id");
    ExpectParseFail(BaseAssetJson("", "[]", "[]", R"([{"id":"p"}])"), "exposed parameter missing target");
    ExpectParseFail(BaseAssetJson("", "[]", "[]", R"([{"id":"p","target":"speed"}])"),
                    "exposed parameter unknown target");
    ExpectParseFail(BaseAssetJson("", "[]", "[]", R"([{"id":"p","target":"time_scale","min_value":1.5,"max_value":2}])"),
                    "exposed parameter excludes default");
    ExpectParseFail(BaseAssetJson("", "[]", "[]", R"([{"id":"p","target":"time_scale","min_value":-1,"max_value":2}])"),
                    "exposed parameter negative min");
    ExpectParseFail(BaseAssetJson("", "[]", "[]", R"([{"id":"p","target":"time_scale","min_value":2,"max_value":1}])"),
                    "exposed parameter max below min");
    ExpectParseFail(BaseAssetJson("", "[]", "[]", R"([{"id":"p","target":"rate_scale","min_value":0,"max_value":0.5}])"),
                    "rate_scale parameter excludes default");
    ExpectParseFail(BaseAssetJson("", "[]", "[]", R"([{"id":"p","target":"seed","unknown":1}])"),
                    "unknown exposed parameter field");
    ExpectParseFail(BaseAssetJson("", "[]", "[]", R"([{"id":"p","name":")" + std::string(129, 'p') +
                                                        R"(","target":"seed"}])"),
                    "exposed parameter name too long");
    {
        std::vector<std::string> parameters;
        for (std::size_t i = 0; i < 33; ++i)
            parameters.push_back("{\"id\":\"p" + std::to_string(i) + "\",\"target\":\"seed\"}");
        ExpectParseFail(BaseAssetJson("", "[]", "[]", "[" + Join(parameters) + "]"),
                        "too many exposed parameters", "too many exposed parameters");
    }
    ExpectParseOk(BaseAssetJson("", "[]", "[]", R"([{"id":"p","target":"seed"}])"),
                  "minimal seed exposed parameter accepted");

    // Material/emitter/module counts from parsed JSON.
    {
        std::vector<std::string> materials;
        for (std::size_t i = 0; i < 64; ++i)
            materials.push_back(MakeMaterial("m" + std::to_string(i), "procedural"));
        ExpectParseOk(MakeAsset(MakeRoot(), "[" + Join(materials) + "]", "[" + MakeEmitter("e") + "]"),
                      "64 materials accepted");
        materials.push_back(MakeMaterial("m64", "procedural"));
        ExpectParseFail(MakeAsset(MakeRoot(), "[" + Join(materials) + "]", "[" + MakeEmitter("e") + "]"),
                        "65 materials rejected", "too many materials");
    }
    {
        std::vector<std::string> emitters;
        for (std::size_t i = 0; i < 64; ++i)
            emitters.push_back(MakeEmitter("e" + std::to_string(i), "procedural", "1", "0", "1",
                                           "0", "true", "[]"));
        ExpectParseOk(MakeAsset(MakeRoot(), "[]", "[" + Join(emitters) + "]"),
                      "64 emitters accepted");
        emitters.push_back(MakeEmitter("e64", "procedural", "1", "0", "1", "0", "true", "[]"));
        ExpectParseFail(MakeAsset(MakeRoot(), "[]", "[" + Join(emitters) + "]"),
                        "65 emitters rejected", "too many emitters");
    }
}

void TestValidateDirectAndBounds() {
    ExpectValidateOk(MakeValidAsset(), "basic constructed asset validates");

    // Enum, nonfinite, and field-level validation that JSON cannot express.
    {
        Asset asset = MakeValidAsset();
        asset.name.clear();
        ExpectValidateFail(asset, "Validate empty name");
    }
    {
        Asset asset = MakeValidAsset();
        asset.duration = std::numeric_limits<double>::quiet_NaN();
        ExpectValidateFail(asset, "Validate NaN duration", "duration");
        asset.duration = std::numeric_limits<double>::infinity();
        ExpectValidateFail(asset, "Validate infinite duration", "duration");
        asset.duration = -1.0;
        ExpectValidateFail(asset, "Validate negative duration", "duration");
        asset.looping = true;
        asset.duration = TickTime * 0.5;
        ExpectValidateFail(asset, "Validate looping duration below tick", "duration");
        asset.duration = 1.0;
        asset.timeScale = std::numeric_limits<float>::quiet_NaN();
        ExpectValidateFail(asset, "Validate NaN time_scale", "time_scale");
        asset.timeScale = -1.0f;
        ExpectValidateFail(asset, "Validate negative time_scale", "time_scale");
        asset.timeScale = 1.0f;
        asset.rateScale = std::numeric_limits<float>::infinity();
        ExpectValidateFail(asset, "Validate infinite rate_scale", "rate_scale");
        asset.rateScale = -1.0f;
        ExpectValidateFail(asset, "Validate negative rate_scale", "rate_scale");
        asset.rateScale = 1.0f;
        asset.simulationSpace = static_cast<SimulationSpace>(99);
        ExpectValidateFail(asset, "Validate invalid simulation space");
    }
    {
        Asset asset = MakeValidAsset();
        AssetMaterial material;
        material.id = "m";
        material.name = "M";
        material.kind = AssetMaterialKind::Procedural;
        material.texture = "assets/textures/glow.png";
        asset.materials.push_back(material);
        ExpectValidateFail(asset, "Validate procedural material texture", "procedural material");
        asset.materials[0].texture.clear();
        asset.materials[0].role = MaterialTextureRole::Data;
        ExpectValidateFail(asset, "Validate procedural material role", "procedural material");
        asset.materials[0].role = MaterialTextureRole::Color;
        asset.materials[0].atlas = AssetAtlas{1, 1, 0.0f};
        ExpectValidateFail(asset, "Validate procedural material atlas", "procedural material");
        asset.materials[0].atlas.reset();
        asset.materials[0].kind = static_cast<AssetMaterialKind>(99);
        ExpectValidateFail(asset, "Validate invalid material kind");
    }
    {
        Asset asset = MakeValidAsset();
        AssetMaterial material;
        material.id = "m";
        material.name = "M";
        material.kind = AssetMaterialKind::Texture;
        material.texture = "assets/textures/glow.png";
        asset.materials.push_back(material);
        asset.emitters[0].material = "m";
        ExpectValidateOk(asset, "Validate valid texture material");
        asset.materials[0].texture.clear();
        ExpectValidateFail(asset, "Validate texture material empty texture", "texture");
        asset.materials[0].texture = "assets/textures/glow.png";
        asset.materials[0].role = MaterialTextureRole::Normal;
        ExpectValidateFail(asset, "Validate texture normal role", "role");
        asset.materials[0].role = MaterialTextureRole::Color;
        asset.materials[0].emissiveIntensity = -1.0f;
        ExpectValidateFail(asset, "Validate negative emissive intensity", "emissive_intensity");
        asset.materials[0].emissiveIntensity = std::numeric_limits<float>::quiet_NaN();
        ExpectValidateFail(asset, "Validate NaN emissive intensity", "emissive_intensity");
        asset.materials[0].emissiveIntensity = 1.0f;
        asset.materials[0].tint = glm::vec4(-1.0f, 1.0f, 1.0f, 1.0f);
        ExpectValidateFail(asset, "Validate negative tint", "tint");
        asset.materials[0].tint = glm::vec4(1.0f, 1.0f, 1.0f, 1.1f);
        ExpectValidateFail(asset, "Validate tint alpha > 1", "tint");
        asset.materials[0].tint = glm::vec4(1.0f);
        asset.materials[0].atlas = AssetAtlas{0, 1, 0.0f};
        ExpectValidateFail(asset, "Validate atlas zero columns", "atlas columns");
        asset.materials[0].atlas = AssetAtlas{1, 0, 0.0f};
        ExpectValidateFail(asset, "Validate atlas zero rows", "atlas columns");
        asset.materials[0].atlas = AssetAtlas{65, 1, 0.0f};
        ExpectValidateFail(asset, "Validate atlas columns > 64", "atlas columns");
        asset.materials[0].atlas = AssetAtlas{17, 16, 0.0f};
        ExpectValidateFail(asset, "Validate atlas frame count > 256", "frame count");
        asset.materials[0].atlas = AssetAtlas{2, 2, std::numeric_limits<float>::quiet_NaN()};
        ExpectValidateFail(asset, "Validate NaN atlas padding", "padding");
        asset.materials[0].atlas = AssetAtlas{2, 2, -0.1f};
        ExpectValidateFail(asset, "Validate negative atlas padding", "padding");
        asset.materials[0].atlas = AssetAtlas{2, 2, 0.25f};
        ExpectValidateFail(asset, "Validate atlas padding leaves no area", "padding");
        asset.materials[0].atlas = AssetAtlas{16, 16, 0.0f};
        ExpectValidateOk(asset, "Validate max atlas frame count 256");
        asset.materials[0].atlas.reset();
        asset.materials[0].texture = "assets/" + std::string(505, 'p');
        ExpectValidateOk(asset, "Validate texture path length 512");
        asset.materials[0].texture = "assets/" + std::string(506, 'p');
        ExpectValidateFail(asset, "Validate texture path length 513", "512");
        asset.materials[0].texture = "assets/textures/glow.png";
        asset.materials[0].name = std::string(128, 'n');
        ExpectValidateOk(asset, "Validate material name length 128");
        asset.materials[0].name = std::string(129, 'n');
        ExpectValidateFail(asset, "Validate material name length 129", "name");
        asset.materials[0].name = "M";
        asset.emitters[0].material = "missing";
        ExpectValidateFail(asset, "Validate unknown material reference", "material");
    }
    {
        Asset asset = MakeValidAsset();
        asset.emitters[0].atlasFrame = 1;
        ExpectValidateFail(asset, "Validate procedural emitter non-zero atlas frame");
    }
    {
        Asset asset = MakeValidAsset();
        asset.emitters[0].startDelay = std::numeric_limits<double>::quiet_NaN();
        ExpectValidateFail(asset, "Validate NaN emitter start delay", "start_delay");
        asset.emitters[0].startDelay = -1.0;
        ExpectValidateFail(asset, "Validate negative emitter start delay", "start_delay");
        asset.emitters[0].startDelay = 0.0;
        asset.emitters[0].duration = std::numeric_limits<double>::infinity();
        ExpectValidateFail(asset, "Validate infinite emitter duration", "duration");
        asset.emitters[0].duration = -1.0;
        ExpectValidateFail(asset, "Validate negative emitter duration", "duration");
        asset.emitters[0].duration = 1.5;
        ExpectValidateFail(asset, "Validate emitter window exceeds effect", "exceeds");
        asset.emitters[0].duration = 1.0;
        asset.emitters[0].startDelay = 1.0;
        asset.emitters[0].duration = 0.0;
        ExpectValidateOk(asset, "Validate emitter window exact effect boundary");
        asset.emitters[0].startDelay = 1.0 + 1.0e-12;
        ExpectValidateFail(asset, "Validate emitter start past effect boundary", "exceeds");
        asset.emitters[0].startDelay = 0.0;
        asset.emitters[0].capacity = 0;
        ExpectValidateFail(asset, "Validate zero emitter capacity", "capacity");
        asset.emitters[0].capacity = 65537;
        ExpectValidateFail(asset, "Validate oversized emitter capacity", "capacity");
        asset.emitters[0].capacity = 4;
        asset.emitters[0].id = "bad id";
        ExpectValidateFail(asset, "Validate invalid emitter id");
        asset.emitters[0].id = std::string(65, 'e');
        ExpectValidateFail(asset, "Validate emitter id too long");
        asset.emitters[0].id = "e";
        asset.emitters[0].name = std::string(129, 'n');
        ExpectValidateFail(asset, "Validate emitter name too long");
        asset.emitters[0].name = "E";
        ExpectValidateOk(MakeValidAsset(), "Validate baseline still valid");
    }

    // Module validation direct.
    auto validateModule = [](const AssetModule& module, const std::string& label, bool expectValid = false) {
        const Asset asset = MakeAssetWithModule(module);
        if (expectValid) ExpectValidateOk(asset, label);
        else ExpectValidateFail(asset, label);
    };
    {
        AssetModule module;
        module.id = "m";
        module.type = ModuleType::SpawnRate;
        module.rate = -1.0f;
        validateModule(module, "Validate negative spawn rate");
        module.rate = std::numeric_limits<float>::quiet_NaN();
        validateModule(module, "Validate NaN spawn rate");
        module.type = static_cast<ModuleType>(99);
        validateModule(module, "Validate unknown module type");
    }
    {
        AssetModule module;
        module.id = "b";
        module.type = ModuleType::Burst;
        module.time = -0.1;
        module.count = 1;
        validateModule(module, "Validate negative burst time");
        module.time = 1.1;
        validateModule(module, "Validate burst time past emitter duration");
        module.time = 1.0;
        module.count = 1;
        validateModule(module, "Validate burst at exact emitter boundary", true);
        {
            const Asset exact = MakeAssetWithModule(module);
            const auto compiled = exact.Compile(false);
            Check(compiled && compiled.effect && compiled.effect->definition,
                  "exact-boundary burst compiles: " + compiled.error);
            Runtime runtime;
            const auto handle = compiled.effect ? runtime.Create(compiled.effect->definition) : EffectHandle{};
            Check(static_cast<bool>(handle), "exact-boundary burst satisfies Flux runtime validation");
        }
        module.time = 1.0 + 1.0e-12;
        validateModule(module, "Validate burst just past emitter boundary");
        module.time = std::numeric_limits<double>::quiet_NaN();
        validateModule(module, "Validate NaN burst time");
        module.time = 0.0;
        module.count = MaxVfxEmitterCapacity + 1;
        validateModule(module, "Validate burst count above max");
    }
    {
        AssetModule module;
        module.id = "p";
        module.type = ModuleType::InitialPosition;
        module.min = glm::vec3(2.0f, 0.0f, 0.0f);
        module.max = glm::vec3(1.0f, 1.0f, 1.0f);
        validateModule(module, "Validate position min above max");
        module.min = glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f);
        module.max = glm::vec3(1.0f);
        validateModule(module, "Validate NaN position");
        module.type = ModuleType::InitialVelocity;
        module.min = glm::vec3(0.0f);
        module.max = glm::vec3(-1.0f, 0.0f, 0.0f);
        validateModule(module, "Validate velocity min above max");
        module.max = glm::vec3(std::numeric_limits<float>::infinity(), 0.0f, 0.0f);
        validateModule(module, "Validate infinite velocity");
    }
    {
        AssetModule module;
        module.id = "l";
        module.type = ModuleType::Lifetime;
        module.minLifetime = 0.0f;
        module.maxLifetime = 1.0f;
        validateModule(module, "Validate zero lifetime");
        module.minLifetime = 1.0f;
        module.maxLifetime = 0.5f;
        validateModule(module, "Validate lifetime min above max");
        module.minLifetime = std::numeric_limits<float>::quiet_NaN();
        module.maxLifetime = 1.0f;
        validateModule(module, "Validate NaN lifetime");
    }
    {
        AssetModule module;
        module.id = "g";
        module.type = ModuleType::Gravity;
        module.acceleration = glm::vec3(0.0f, 0.0f, std::numeric_limits<float>::quiet_NaN());
        validateModule(module, "Validate NaN gravity");
        module.type = ModuleType::Drag;
        module.drag = -0.1f;
        validateModule(module, "Validate negative drag");
        module.drag = std::numeric_limits<float>::infinity();
        validateModule(module, "Validate infinite drag");
        module.type = ModuleType::AngularVelocity;
        module.angularVelocity = std::numeric_limits<float>::quiet_NaN();
        validateModule(module, "Validate NaN angular velocity");
    }
    {
        AssetModule module;
        module.id = "s";
        module.type = ModuleType::SizeOverLife;
        module.startSize = 0.0f;
        module.endSize = 1.0f;
        module.aspectRatio = 1.0f;
        validateModule(module, "Validate zero start size");
        module.startSize = 1.0f;
        module.endSize = -1.0f;
        validateModule(module, "Validate negative end size");
        module.endSize = 0.0f;
        module.aspectRatio = 0.0f;
        validateModule(module, "Validate zero aspect ratio");
        module.aspectRatio = std::numeric_limits<float>::quiet_NaN();
        validateModule(module, "Validate NaN aspect ratio");
        module.aspectRatio = 1.0f;
        module.endSize = 0.0f;
        validateModule(module, "Validate zero end size accepted", true);
    }
    {
        AssetModule module;
        module.id = "c";
        module.type = ModuleType::ColorOverLife;
        validateModule(module, "Validate empty color stops");
        module.colors = {glm::vec4(std::numeric_limits<float>::quiet_NaN(), 1.0f, 1.0f, 1.0f)};
        validateModule(module, "Validate NaN color stop");
        module.colors = {glm::vec4(1.0f, 1.0f, 1.0f, 1.5f)};
        validateModule(module, "Validate color alpha above one");
        module.colors = std::vector<glm::vec4>(MaxVfxColorStops + 1, glm::vec4(1.0f));
        validateModule(module, "Validate too many color stops", false);
        module.colors = std::vector<glm::vec4>(MaxVfxColorStops, glm::vec4(1.0f));
        validateModule(module, "Validate max color stops accepted", true);
    }
    {
        Asset asset = MakeValidAsset();
        asset.emitters[0].modules = MakeModules(MaxVfxModulesPerEmitter);
        ExpectValidateOk(asset, "Validate max modules per emitter");
        asset.emitters[0].modules = MakeModules(MaxVfxModulesPerEmitter + 1);
        ExpectValidateFail(asset, "Validate too many modules per emitter", "too many modules");
    }
    {
        Asset asset = MakeAssetWithEmitters(64, 1);
        ExpectValidateOk(asset, "Validate 64 emitters");
        asset.emitters = MakeAssetWithEmitters(65, 1).emitters;
        ExpectValidateFail(asset, "Validate 65 emitters", "too many emitters");
    }
    {
        Asset asset = MakeValidAsset();
        for (std::size_t i = 0; i < 64; ++i) {
            AssetMaterial material;
            material.id = "m" + std::to_string(i);
            material.name = material.id;
            material.kind = AssetMaterialKind::Procedural;
            asset.materials.push_back(material);
        }
        ExpectValidateOk(asset, "Validate 64 materials");
        AssetMaterial extra;
        extra.id = "m64";
        extra.name = "m64";
        asset.materials.push_back(extra);
        ExpectValidateFail(asset, "Validate 65 materials", "too many materials");
    }
    {
        Asset asset = MakeValidAsset();
        asset.emitters[0].capacity = MaxVfxEmitterCapacity;
        ExpectValidateOk(asset, "Validate max emitter capacity");
        asset.emitters[0].capacity = MaxVfxEmitterCapacity + 1;
        ExpectValidateFail(asset, "Validate emitter capacity over max", "capacity");
    }
    {
        Asset asset;
        asset.name = "Total capacity";
        asset.duration = 1.0;
        for (std::size_t i = 0; i < 4; ++i) {
            AssetEmitter emitter;
            emitter.id = "e" + std::to_string(i);
            emitter.name = emitter.id;
            emitter.capacity = MaxVfxEmitterCapacity;
            emitter.duration = 1.0;
            asset.emitters.push_back(emitter);
        }
        ExpectValidateOk(asset, "Validate total capacity at max");
        AssetEmitter extra;
        extra.id = "e4";
        extra.name = extra.id;
        extra.capacity = 1;
        extra.duration = 1.0;
        asset.emitters.push_back(extra);
        ExpectValidateFail(asset, "Validate total capacity over max", "total emitter capacity");
    }
    {
        Asset asset = MakeValidAsset();
        ExposedParameterDefinition enabled;
        enabled.id = "tempo";
        enabled.name = "Tempo";
        enabled.target = ExposedParameterTarget::TimeScale;
        enabled.minValue = 0.0;
        enabled.maxValue = 2.0;
        asset.exposedParameters.push_back(enabled);
        ExpectValidateOk(asset, "Validate valid exposed parameter");
        asset.exposedParameters[0].minValue = 1.5;
        ExpectValidateFail(asset, "Validate exposed parameter excludes default");
        asset.exposedParameters[0].minValue = 0.0;
        asset.exposedParameters[0].maxValue = 2.0;
        asset.exposedParameters[0].maxValue = std::numeric_limits<double>::quiet_NaN();
        ExpectValidateFail(asset, "Validate NaN exposed max");
        asset.exposedParameters[0].maxValue = 2.0;
        asset.exposedParameters[0].target = static_cast<ExposedParameterTarget>(99);
        ExpectValidateFail(asset, "Validate invalid exposed target");
        asset.exposedParameters[0].target = ExposedParameterTarget::TimeScale;
        ExposedParameterDefinition duplicate = enabled;
        duplicate.id = "tempo2";
        asset.exposedParameters.push_back(duplicate);
        ExpectValidateFail(asset, "Validate duplicate exposed target", "duplicate exposed");
        asset.exposedParameters.resize(1);
        for (std::size_t i = 0; i < MaxVfxExposedParameters; ++i) {
            ExposedParameterDefinition parameter;
            parameter.id = "p" + std::to_string(i);
            parameter.name = parameter.id;
            parameter.target = ExposedParameterTarget::Seed;
            asset.exposedParameters.push_back(parameter);
        }
        ExpectValidateFail(asset, "Validate too many exposed parameters", "too many exposed");
    }
    {
        // Constructed asset with duplicate ids and invalid vector fields.
        Asset asset = MakeValidAsset();
        asset.emitters.push_back(asset.emitters[0]);
        ExpectValidateFail(asset, "Validate duplicate emitter id", "duplicate");

        asset = MakeValidAsset();
        asset.emitters[0].material = "procedural";
        AssetModule duplicate = asset.emitters[0].modules[0];
        duplicate.id = "life2";
        asset.emitters[0].modules.push_back(duplicate);
        ExpectValidateFail(asset, "Validate duplicate module type", "duplicate module type");

        asset = MakeValidAsset();
        asset.emitters[0].modules[0].minLifetime = std::numeric_limits<float>::quiet_NaN();
        ExpectValidateFail(asset, "Validate lifetime NaN direct");
    }
    {
        Asset asset = MakeValidAsset();
        asset.description = std::string(4096, 'd');
        ExpectValidateOk(asset, "Validate description at max length");
        asset.description = std::string(4097, 'd');
        ExpectValidateFail(asset, "Validate description over max length", "description");
        asset.description.clear();
        asset.emitters[0].id = std::string(64, 'e');
        ExpectValidateOk(asset, "Validate emitter id length 64");
        asset.emitters[0].id = std::string(65, 'e');
        ExpectValidateFail(asset, "Validate emitter id length 65");
    }
}

void TestFixturePlaybackAndParameters() {
    VfsRootScope root(FixtureRoot);
    auto softGlowAsset = Asset::Load("assets/vfx/SoftGlow.vfx");
    auto magicDustAsset = Asset::Load("assets/vfx/MagicDust.vfx");
    auto risingAsset = Asset::Load("assets/vfx/RisingEmbers.vfx");
    Check(softGlowAsset.asset && magicDustAsset.asset && risingAsset.asset, "playback fixtures load");
    if (!softGlowAsset.asset || !magicDustAsset.asset || !risingAsset.asset) return;
    const auto softGlow = softGlowAsset.asset->Compile(true).effect;
    const auto magicDust = magicDustAsset.asset->Compile(true).effect;
    const auto rising = risingAsset.asset->Compile(true).effect;
    Check(softGlow && magicDust && rising, "playback fixtures compile");
    if (!softGlow || !magicDust || !rising) return;

    // Uninitialized instance behavior.
    {
        FakeRenderer defaultRenderer;
        Instance bez;
        std::string error = "stale";
        Check(!bez.Valid(), "default instance invalid");
        Check(!bez.Release(), "default instance Release false");
        Check(!bez.Play() && !bez.Pause() && !bez.Resume() && !bez.Stop() && !bez.Restart(),
              "default instance playback methods false");
        Check(!bez.Tick(1), "default instance Tick false");
        Check(!bez.Status().has_value(), "default instance Status empty");
        Check(!static_cast<bool>(bez.Handle()), "default instance Handle empty");
        Check(bez.Effect() == nullptr, "default instance Effect empty");
        Check(!bez.SetTransform(InstanceTransform{}), "default instance SetTransform false");
        Check(!bez.SetParameter("tempo", 1.0, &error), "default instance SetParameter false");
        Check(!error.empty(), "default instance SetParameter reports error");
        Check(!bez.Parameter("tempo").has_value(), "default instance Parameter empty");
        Check(!bez.SetAtlasFrame("glow", 0, &error), "default instance SetAtlasFrame false");
        Check(!bez.BindMaterials(defaultRenderer, &error), "default instance BindMaterials false");
        Check(defaultRenderer.live.empty(), "uninitialized BindMaterials registers nothing");
        Check(!bez.MaterialsBound(), "default instance no materials bound");
        Check(!bez.ApplyAsset(softGlow, &error), "default instance ApplyAsset false");
        CaptureSink sink;
        bez.GatherBillboards(sink);
        Check(sink.billboards.empty(), "default instance gathers nothing");
    }

    Runtime runtime;
    FakeRenderer renderer;
    {
        Instance instance;
        std::string error;
        Check(!instance.Initialize(runtime, nullptr, Drive::Manual, &error),
              "Initialize rejects empty compiled effect");
        Check(!error.empty(), "Initialize empty effect reports error");
        Check(!instance.Valid(), "failed Initialize leaves instance invalid");
        Check(!instance.Initialize(runtime, std::shared_ptr<const CompiledEffect>{}, Drive::Manual, &error),
              "Initialize rejects null shared compiled effect");
        Check(!instance.Valid(), "second failed Initialize leaves instance invalid");

        Check(instance.Initialize(runtime, softGlow, Drive::Manual, &error),
              "Initialize accepts compiled asset: " + error);
        Check(error.empty(), "Initialize clears error");
        Check(instance.Valid(), "initialized instance valid");
        Check(static_cast<bool>(instance.Handle()), "initialized instance Handle non-null");
        Check(instance.Effect().get() == softGlow.get(), "instance exposes its compiled effect");
        Check(instance.Status().has_value() && instance.Status()->playback == Playback::Stopped,
              "initialized instance starts stopped");
        Check(instance.Tick(1) && instance.Status() && instance.Status()->time == 0.0,
              "manual Tick while stopped does not advance");
    }
    // Run the explicit lifecycle on a fresh instance below.

    {
        Instance instance;
        Check(instance.Initialize(runtime, softGlow, Drive::Manual), "manual instance initializes");
        Check(instance.Play(), "Play succeeds");
        auto status = instance.Status();
        Check(status && status->playback == Playback::Playing, "Play transitions to Playing");
        Check(instance.Tick(4), "manual Tick succeeds while playing");
        status = instance.Status();
        Check(status && Near(status->time, 4 * TickTime), "manual Tick advances fixed steps");
        Check(instance.Pause(), "Pause succeeds");
        Check(instance.Status() && instance.Status()->playback == Playback::Paused, "Pause transitions");
        const double pausedTime = instance.Status()->time;
        Check(instance.Tick(2), "manual Tick while paused stays valid");
        Check(instance.Status() && instance.Status()->playback == Playback::Paused,
              "Tick keeps paused playback paused");
        Check(Near(instance.Status()->time, pausedTime), "Tick while paused does not advance time");
        Check(instance.Resume(), "Resume succeeds");
        Check(instance.Status() && instance.Status()->playback == Playback::Playing, "Resume transitions");
        Check(instance.Stop(), "Stop succeeds");
        Check(instance.Status() && instance.Status()->playback == Playback::Stopped &&
                  instance.Status()->time == 0.0 && instance.Status()->particles == 0,
              "Stop clears and rewinds");
        Check(instance.Restart(), "Restart succeeds");
        Check(instance.Status() && instance.Status()->playback == Playback::Playing &&
                  instance.Status()->time == 0.0,
              "Restart starts playing at time zero");
        Check(instance.Tick(200), "Tick batches large counts");
        Check(instance.Status() && instance.Status()->playback == Playback::Playing,
              "looping instance remains playing after batched ticks");

        // Automatic instance advances via Runtime::AdvanceFrame, not Instance::Tick.
        Instance automatic;
        Check(automatic.Initialize(runtime, softGlow, Drive::Automatic), "automatic instance initializes");
        Check(!automatic.Tick(1), "automatic instance rejects manual Tick");
        Check(automatic.Play(), "automatic instance Play");
        runtime.AdvanceFrame(static_cast<float>(TickTime));
        Check(automatic.Status() && Near(automatic.Status()->time, TickTime),
              "automatic AdvanceFrame advances one fixed step");

        // Exposed time_scale parameter affects automatic advancement.
        Check(automatic.SetParameter("tempo", 2.0), "SetParameter tempo accepted");
        runtime.AdvanceFrame(static_cast<float>(TickTime));
        Check(automatic.Status() && Near(automatic.Status()->time, 3 * TickTime),
              "time_scale parameter changes automatic advancement");
        std::string error;
        Check(!automatic.SetParameter("tempo", -1.0, &error), "out-of-range low tempo rejected");
        Check(!error.empty(), "low tempo error reported");
        error.clear();
        Check(!automatic.SetParameter("tempo", 4.1, &error), "out-of-range high tempo rejected");
        Check(!error.empty(), "high tempo error reported");
        error.clear();
        Check(!automatic.SetParameter("tempo", std::numeric_limits<double>::quiet_NaN(), &error),
              "NaN tempo rejected");
        Check(!automatic.SetParameter("tempo", std::numeric_limits<double>::infinity(), &error),
              "infinite tempo rejected");
        Check(Near(*automatic.Parameter("tempo"), 2.0), "rejected parameter preserves value");
        error.clear();
        Check(!automatic.SetParameter("missing", 1.0, &error), "unexposed parameter rejected");
        Check(!error.empty(), "unexposed parameter error");
        error.clear();
        Check(!automatic.SetParameter("seed", -1.0, &error), "negative seed rejected");
        Check(!automatic.SetParameter("seed", 1.5, &error), "fractional seed rejected");
        Check(!automatic.SetParameter("seed", 4294967296.0, &error), "seed overflow rejected");
        Check(automatic.SetParameter("seed", 4294967295.0), "max seed accepted");
        Check(Near(*automatic.Parameter("seed"), 4294967295.0), "max seed stored");
        Check(Near(*automatic.Parameter("tempo"), 2.0), "failed seed sets did not alter tempo");
        Check(!automatic.Parameter("missing").has_value(), "unknown Parameter is nullopt");

        // Rate scale exposed parameter controls continuous emission.
        Instance dust;
        Check(dust.Initialize(runtime, magicDust, Drive::Manual), "MagicDust instance initializes");
        Check(dust.Parameter("density").has_value() && Near(*dust.Parameter("density"), 1.0),
              "density default exposed");
        Check(dust.SetParameter("density", 0.0), "density zero accepted");
        Check(dust.SetParameter("seed", 77.0), "dust seed set");
        Check(dust.Play(), "dust Play");
        Check(dust.Tick(10), "dust Tick 10");
        Check(dust.Status() && dust.Status()->particles == 0,
              "rate_scale zero suppresses continuous emission before burst");
        Check(dust.Restart(), "dust Restart");
        Check(dust.SetParameter("density", 1.0), "density one accepted");
        Check(dust.Restart(), "dust restart at density one");
        Check(dust.Tick(10), "dust tick at density one");
        const std::size_t defaultCount = dust.Status() ? dust.Status()->particles : 0;
        Check(defaultCount > 0, "density one emits particles");
        Check(dust.SetParameter("density", 2.0), "density two accepted");
        Check(dust.Restart(), "dust restart at density two");
        Check(dust.Tick(10), "dust tick at density two");
        const std::size_t doubledCount = dust.Status() ? dust.Status()->particles : 0;
        Check(doubledCount > defaultCount, "rate_scale above one increases emission");
        std::string rateError;
        Check(!dust.SetParameter("density", 3.1, &rateError), "density above max rejected");
        Check(!rateError.empty(), "density error reported");

        // Seed affects deterministic stream through both the asset and exposed parameter.
        Instance seedA;
        Check(seedA.Initialize(runtime, magicDust, Drive::Manual), "seed instance initializes");
        Check(seedA.Play() && seedA.Tick(20), "seed instance plays");
        CaptureSink sinkA;
        Gather(seedA, sinkA);
        Instance seedB;
        Check(seedB.Initialize(runtime, magicDust, Drive::Manual), "seed instance B initializes");
        Check(seedB.Play() && seedB.Tick(20), "seed instance B plays");
        CaptureSink sinkB;
        Gather(seedB, sinkB);
        std::string mismatch;
        Check(SameBillboardLists(sinkA.billboards, sinkB.billboards, mismatch),
              "same default seed yields identical billboard stream: " + mismatch);
        Instance seedC;
        Check(seedC.Initialize(runtime, magicDust, Drive::Manual), "seed instance C initializes");
        Check(seedC.SetParameter("seed", 424242.0), "seed C parameter set");
        Check(seedC.Play() && seedC.Tick(20), "seed instance C plays");
        CaptureSink sinkC;
        Gather(seedC, sinkC);
        bool different = sinkC.billboards.size() != sinkA.billboards.size();
        if (!different && !sinkC.billboards.empty()) {
            for (std::size_t i = 0; i < sinkC.billboards.size(); ++i)
                if (!SameBillboard(sinkC.billboards[i], sinkA.billboards[i])) {
                    different = true;
                    break;
                }
        }
        Check(different, "different seed changes billboard stream");

        // Transform: local is added at gather, world is retained as authored.
        Instance local;
        Check(local.Initialize(runtime, softGlow, Drive::Manual), "local instance initializes");
        Check(local.SetTransform(InstanceTransform{glm::dvec3(1.0, 2.0, 3.0)}), "SetTransform accepts translation");
        Check(NearDVec3(local.Transform().translation, glm::dvec3(1.0, 2.0, 3.0)), "Transform returns translation");
        Check(!local.SetTransform(InstanceTransform{glm::dvec3(
                  std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0)}),
              "SetTransform rejects NaN");
        Check(!local.SetTransform(InstanceTransform{glm::dvec3(
                  0.0, std::numeric_limits<double>::infinity(), 0.0)}),
              "SetTransform rejects infinity");
        Check(NearDVec3(local.Transform().translation, glm::dvec3(1.0, 2.0, 3.0)),
              "rejected transform preserves stored translation");
        Check(local.Play() && local.Tick(10), "local instance plays");
        CaptureSink localMoved;
        Gather(local, localMoved);
        Check(!localMoved.billboards.empty(), "local instance emits billboards");
        Check(local.SetTransform(InstanceTransform{}), "local transform reset");
        CaptureSink localBase;
        Gather(local, localBase);
        Check(SameBillboardLists(localBase.billboards, localMoved.billboards, mismatch) == false ||
                  localMoved.billboards.empty(),
              "local transform changes billboard centers");
        if (localBase.billboards.size() == localMoved.billboards.size()) {
            for (std::size_t i = 0; i < localBase.billboards.size(); ++i) {
                Check(NearDVec3(localMoved.billboards[i].center,
                                localBase.billboards[i].center + glm::dvec3(1.0, 2.0, 3.0)),
                      "local transform adds translation to billboard center");
                Check(localBase.billboards[i].material == localMoved.billboards[i].material &&
                          NearVec2(localBase.billboards[i].size, localMoved.billboards[i].size) &&
                          NearVec4(localBase.billboards[i].color, localMoved.billboards[i].color) &&
                          NearVec4(localBase.billboards[i].uvRect, localMoved.billboards[i].uvRect),
                      "local transform only changes center");
            }
        }

        Instance world;
        Check(world.Initialize(runtime, rising, Drive::Manual), "world instance initializes");
        Check(world.Play() && world.Tick(10), "world instance plays");
        CaptureSink worldBase;
        Gather(world, worldBase);
        Check(!worldBase.billboards.empty(), "world instance emits billboards");
        Check(world.SetTransform(InstanceTransform{glm::dvec3(100.0, 200.0, 300.0)}),
              "world instance accepts transform storage");
        CaptureSink worldTranslated;
        Gather(world, worldTranslated);
        Check(SameBillboardLists(worldBase.billboards, worldTranslated.billboards, mismatch),
              "world-space asset ignores instance translation: " + mismatch);

        // Exposed value default and restoration after failed setting.
        Check(Near(*automatic.Parameter("tempo"), 2.0), "parameter value persists across reads");
        Check(local.Parameter("missing").has_value() == false, "local missing parameter nullopt");
    }

    // SetAtlasFrame on MagicDust (2x2 padded atlas, two frames in use).
    {
        FakeRenderer atlasRenderer;
        Instance dust;
        CaptureSink sink;
        Check(dust.Initialize(runtime, magicDust, Drive::Manual), "atlas instance initializes");
        Check(dust.Play() && dust.Tick(40), "atlas instance plays past rune delay");
        CaptureSink unbound;
        Gather(dust, unbound);
        const std::size_t proceduralCount = CountEmitterParticles(runtime, dust, 2);
        Check(proceduralCount > 0, "MagicDust procedural motes emitted");
        Check(unbound.billboards.size() == proceduralCount,
              "textured emitters are omitted before BindMaterials");
        for (const auto& sprite : unbound.billboards)
            Check(sprite.material == 0, "unbound billboards use default procedural material");

        std::string error;
        Check(!dust.SetAtlasFrame("missing", 0, &error), "SetAtlasFrame unknown emitter rejected");
        Check(!error.empty(), "SetAtlasFrame unknown emitter error");
        error.clear();
        Check(!dust.SetAtlasFrame("rune_sprites", 4, &error), "SetAtlasFrame beyond atlas frames rejected");
        Check(!error.empty(), "SetAtlasFrame range error");
        error.clear();
        Check(!dust.SetAtlasFrame("motes", 1, &error), "SetAtlasFrame beyond procedural frame rejected");
        Check(dust.SetAtlasFrame("motes", 0, &error), "SetAtlasFrame procedural frame 0 accepted");

        Check(dust.BindMaterials(atlasRenderer, &error), "MagicDust BindMaterials succeeds: " + error);
        Check(dust.MaterialsBound(), "MagicDust materials bound flag");
        Check(atlasRenderer.live.size() == 1, "MagicDust registers one textured material");
        const BillboardMaterialId atlasHandle =
            atlasRenderer.live.empty() ? 0 : *atlasRenderer.live.begin();
        const auto* compiledAtlas = magicDust->FindMaterial("magic_atlas");
        Check(compiledAtlas && compiledAtlas->FrameCount() == 4 && compiledAtlas->atlas.has_value(),
              "MagicDust atlas material has 4 frames");
        if (compiledAtlas) {
            const auto registered = atlasRenderer.descriptors.find(atlasHandle);
            Check(registered != atlasRenderer.descriptors.end() &&
                      registered->second.path == "project://assets/textures/atlas.png" &&
                      registered->second.role == MaterialTextureRole::Color &&
                      Near(registered->second.emissiveIntensity, 2.2),
                  "MagicDust registered descriptor matches compiled material");
        }
        Gather(dust, sink);
        Check(sink.billboards.size() > unbound.billboards.size(),
              "binding materials makes textured billboards visible");
        Check(CountBillboardsWithMaterial(sink.billboards, atlasHandle) > 0,
              "atlas material handle appears in gathered billboards");
        if (compiledAtlas) {
            const glm::vec4 frame0 = compiledAtlas->UvRect(0);
            const glm::vec4 frame2 = compiledAtlas->UvRect(2);
            const glm::vec4 frame3 = compiledAtlas->UvRect(3);
            Check(HasUv(sink.billboards, frame0), "sparkles emitter uses atlas frame 0 by default");
            Check(HasUv(sink.billboards, frame2), "rune emitter uses atlas frame 2 by default");
            Check(!HasUv(sink.billboards, frame3), "atlas frame 3 unused by default");

            Check(dust.SetAtlasFrame("sparkles", 3), "SetAtlasFrame sparkles -> 3");
            CaptureSink changed;
            Gather(dust, changed);
            Check(HasUv(changed.billboards, frame3), "SetAtlasFrame changes sparkles UV rect");
            Check(HasUv(changed.billboards, frame2), "SetAtlasFrame leaves rune frame unchanged");
            Check(!HasUv(changed.billboards, frame0), "SetAtlasFrame removes old sparkles frame");
            error.clear();
            Check(!dust.SetAtlasFrame("sparkles", 4, &error), "SetAtlasFrame rejects out-of-range frame");
            Check(!error.empty(), "SetAtlasFrame invalid frame reports error");
            CaptureSink afterFailure;
            Gather(dust, afterFailure);
            Check(HasUv(afterFailure.billboards, frame3) && !HasUv(afterFailure.billboards, frame0),
                  "failed SetAtlasFrame preserves prior frame");
            Check(dust.SetAtlasFrame("sparkles", 0), "SetAtlasFrame restores frame 0");
        }

        // Bind twice releases old handles; ReleaseMaterials cleans up.
        const std::size_t registrationsBefore = atlasRenderer.registerCalls;
        Check(dust.BindMaterials(atlasRenderer), "BindMaterials second time succeeds");
        Check(atlasRenderer.registerCalls == registrationsBefore + 1,
              "BindMaterials registers a fresh material set");
        Check(atlasRenderer.live.size() == 1, "old material released on rebind");
        const BillboardMaterialId newAtlasHandle =
            atlasRenderer.live.empty() ? 0 : *atlasRenderer.live.begin();
        Check(newAtlasHandle != atlasHandle && !atlasRenderer.HasLive(atlasHandle),
              "rebind releases previous handle");
        dust.ReleaseMaterials();
        Check(!dust.MaterialsBound(), "ReleaseMaterials clears bound flag");
        Check(atlasRenderer.live.empty(), "ReleaseMaterials releases live handles");
        dust.ReleaseMaterials();
        Check(!dust.MaterialsBound() && atlasRenderer.live.empty(), "double ReleaseMaterials is safe");
        Check(dust.BindMaterials(atlasRenderer), "BindMaterials after release succeeds");
        Check(dust.MaterialsBound() && atlasRenderer.live.size() == 1, "rebinding after release works");
    }
}

void TestMultiEmitterAndDisabledEmitter() {
    VfsRootScope root(FixtureRoot);
    auto magicAsset = Asset::Load("assets/vfx/MagicDust.vfx");
    auto sparkAsset = Asset::Load("assets/vfx/SparkBurst.vfx");
    Check(magicAsset.asset && sparkAsset.asset, "multi-emitter fixtures load");
    if (!magicAsset.asset || !sparkAsset.asset) return;
    const auto magic = magicAsset.asset->Compile(true).effect;
    const auto spark = sparkAsset.asset->Compile(true).effect;
    Check(magic && spark, "multi-emitter fixtures compile");

    Runtime runtime;
    FakeRenderer magicRenderer;
    {
        Instance instance;
        Check(instance.Initialize(runtime, magic, Drive::Manual), "multi-emitter MagicDust initializes");
        Check(instance.BindMaterials(magicRenderer), "multi-emitter MagicDust binds");
        Check(instance.Play() && instance.Tick(40), "multi-emitter MagicDust plays");
        // All three emitters should have live particles after 40 ticks.
        Check(CountEmitterParticles(runtime, instance, 0) > 0, "MagicDust sparkles emitter has particles");
        Check(CountEmitterParticles(runtime, instance, 1) > 0, "MagicDust rune emitter has particles");
        Check(CountEmitterParticles(runtime, instance, 2) > 0, "MagicDust motes emitter has particles");
        CaptureSink sink;
        Gather(instance, sink);
        Check(sink.billboards.size() >= 3, "multi-emitter gather includes many billboards");
        std::size_t procedural = 0;
        std::size_t textured = 0;
        for (const auto& sprite : sink.billboards) {
            if (sprite.material == 0) ++procedural;
            else ++textured;
        }
        Check(procedural > 0 && textured > 0, "multi-emitter gather mixes procedural and textured materials");
        Check(magicRenderer.live.size() == 1, "MagicDust has one live texture material");
    }

    FakeRenderer sparkRenderer;
    {
        Instance instance;
        Check(instance.Initialize(runtime, spark, Drive::Manual), "multi-emitter SparkBurst initializes");
        Check(instance.BindMaterials(sparkRenderer), "multi-emitter SparkBurst binds");
        Check(sparkRenderer.live.size() == 2, "SparkBurst registers two textured materials");
        std::string error;
        Check(!instance.SetAtlasFrame("sparks", 1, &error), "non-atlas material rejects frame 1");
        Check(instance.SetAtlasFrame("core", 0, &error), "procedural emitter frame 0 accepted");
        Check(instance.Play() && instance.Tick(10), "SparkBurst plays");
        Check(CountEmitterParticles(runtime, instance, 0) > 0, "SparkBurst sparks emitter has particles");
        Check(CountEmitterParticles(runtime, instance, 1) > 0, "SparkBurst core emitter has particles");
        Check(CountEmitterParticles(runtime, instance, 2) > 0, "SparkBurst smoke emitter has particles");
        Check(instance.Status() && instance.Status()->particles > 0, "SparkBurst emits particles");
        CaptureSink sink;
        Gather(instance, sink);
        std::size_t materialIds[2] = {0, 0};
        for (auto it = sparkRenderer.descriptors.begin(); it != sparkRenderer.descriptors.end(); ++it) {
            materialIds[0] = materialIds[0] == 0 ? it->first : materialIds[0];
            materialIds[1] = materialIds[1] == 0 && it->first != materialIds[0] ? it->first : materialIds[1];
        }
        Check(sink.billboards.size() > 0, "SparkBurst gathered billboards");
        std::size_t textured = 0;
        std::size_t procedural = 0;
        for (const auto& sprite : sink.billboards) {
            if (sprite.material == 0) ++procedural;
            else if (sprite.material == materialIds[0] || sprite.material == materialIds[1]) ++textured;
        }
        Check(procedural > 0, "SparkBurst gathers procedural core billboards");
        Check(textured > 0, "SparkBurst gathers textured spark/smoke billboards");

        Check(sparkRenderer.descriptors.size() == 2, "SparkBurst descriptor count");
        for (const auto& entry : sparkRenderer.descriptors) {
            if (Contains(entry.second.path, "spark.png")) {
                Check(entry.second.role == MaterialTextureRole::Data &&
                          Near(entry.second.emissiveIntensity, 4.0),
                      "SparkBurst data-role spark material descriptor");
            } else if (Contains(entry.second.path, "smoke.png")) {
                Check(entry.second.role == MaterialTextureRole::Color &&
                          Near(entry.second.emissiveIntensity, 0.6),
                      "SparkBurst color-role smoke material descriptor");
            } else {
                Check(false, "SparkBurst unexpected texture descriptor " + entry.second.path);
            }
        }
    }

    // Disabled emitters compile to zero runtime capacity and never emit, while
    // keeping their authored capacity available in CompiledEmitter.
    {
        Asset asset;
        asset.name = "Disabled Emitter";
        asset.duration = 1.0;
        AssetEmitter disabled;
        disabled.id = "disabled";
        disabled.name = "Disabled";
        disabled.enabled = false;
        disabled.capacity = 32;
        disabled.duration = 1.0;
        AssetModule burstDisabled;
        burstDisabled.id = "burst";
        burstDisabled.type = ModuleType::Burst;
        burstDisabled.time = 0.0;
        burstDisabled.count = 10;
        disabled.modules.push_back(burstDisabled);

        AssetEmitter enabled;
        enabled.id = "enabled";
        enabled.name = "Enabled";
        enabled.capacity = 16;
        enabled.duration = 1.0;
        AssetModule burstEnabled = burstDisabled;
        burstEnabled.id = "burst";
        enabled.modules.push_back(burstEnabled);
        asset.emitters = {disabled, enabled};
        ExpectValidateOk(asset, "disabled emitter asset validates");
        const auto compiledResult = asset.Compile(false);
        Check(compiledResult.effect != nullptr, "disabled emitter asset compiles");
        if (compiledResult.effect) {
            const auto& compiled = *compiledResult.effect;
            Check(compiled.emitters.size() == 2, "disabled compile emitter count");
            Check(compiled.emitters[0].enabled == false && compiled.emitters[0].capacity == 32,
                  "compiled emitter retains authored disabled capacity");
            Check(compiled.totalCapacity == 16, "totalCapacity excludes disabled emitter");
            Check(compiled.definition && compiled.definition->emitters.size() == 2 &&
                      compiled.definition->emitters[0].capacity == 0 &&
                      compiled.definition->emitters[1].capacity == 16,
                  "disabled definition emitter allocates zero runtime capacity");
            Check(compiled.FindEmitter("disabled") == std::optional<std::size_t>(0),
                  "disabled emitter still findable");
            Instance instance;
            Check(instance.Initialize(runtime, compiledResult.effect, Drive::Manual),
                  "disabled emitter instance initializes");
            Check(instance.Play() && instance.Tick(2), "disabled emitter instance plays");
            const std::size_t total = runtime.Extract(instance.Handle(), nullptr, 0).total;
            std::vector<ParticleRenderData> particles(std::max<std::size_t>(total, 1));
            const auto extraction = runtime.Extract(instance.Handle(), particles.data(), particles.size());
            std::size_t enabledParticles = 0;
            for (std::size_t i = 0; i < extraction.written; ++i) {
                if (particles[i].emitter == 1) ++enabledParticles;
                Check(particles[i].emitter != 0, "disabled emitter spawned no particles");
            }
            Check(enabledParticles == 10, "enabled emitter spawned its burst");
        }
    }
}

void TestDeterminismAfterLoad() {
    VfsRootScope root(FixtureRoot);
    auto loadedA = Asset::Load("assets/vfx/EnergyFountain.vfx");
    auto loadedB = Asset::Load("assets/vfx/EnergyFountain.vfx");
    Check(loadedA.asset && loadedB.asset, "determinism fixtures load");
    if (!loadedA.asset || !loadedB.asset) return;
    const auto compiledA = loadedA.asset->Compile(true).effect;
    const auto compiledB = loadedB.asset->Compile(true).effect;
    Check(compiledA && compiledB, "determinism fixtures compile");
    if (!compiledA || !compiledB) return;

    Runtime runtime;
    FakeRenderer rendererA;
    FakeRenderer rendererB;
    FakeRenderer rendererDifferentSeed;
    Instance a, b, different;
    Check(a.Initialize(runtime, compiledA, Drive::Manual) && a.BindMaterials(rendererA),
          "determinism instance A initializes");
    Check(b.Initialize(runtime, compiledB, Drive::Manual) && b.BindMaterials(rendererB),
          "determinism instance B initializes");
    Check(a.Play() && b.Play(), "determinism instances play");
    Check(a.Tick(36) && b.Tick(36), "determinism instances tick identical");
    CaptureSink sinkA, sinkB;
    Gather(a, sinkA);
    Gather(b, sinkB);
    std::string mismatch;
    Check(!sinkA.billboards.empty(), "determinism playback emitted billboards");
    Check(SameBillboardLists(sinkA.billboards, sinkB.billboards, mismatch),
          "same seed after independent loads is deterministic: " + mismatch);

    Check(different.Initialize(runtime, compiledA, Drive::Manual) &&
              different.BindMaterials(rendererDifferentSeed),
          "different-seed instance initializes");
    Check(different.SetParameter("seed", 123456.0), "different-seed parameter set");
    Check(different.Play() && different.Tick(36), "different-seed instance ticks");
    CaptureSink sinkDifferent;
    Gather(different, sinkDifferent);
    bool changed = sinkDifferent.billboards.size() != sinkA.billboards.size();
    if (!changed) {
        for (std::size_t i = 0; i < sinkA.billboards.size(); ++i)
            if (!SameBillboard(sinkA.billboards[i], sinkDifferent.billboards[i])) {
                changed = true;
                break;
            }
    }
    Check(changed, "different seed after load changes deterministic billboards");

    // Reloading from disk with the same seed reproduces the same stream.
    auto reloaded = Asset::Load("assets/vfx/EnergyFountain.vfx");
    Check(reloaded.asset.has_value(), "determinism asset reloads");
    if (reloaded.asset) {
        const auto recompiled = reloaded.asset->Compile(true).effect;
        FakeRenderer rendererReloaded;
        Instance c;
        Check(recompiled && c.Initialize(runtime, recompiled, Drive::Manual) &&
                  c.BindMaterials(rendererReloaded),
              "reloaded determinism instance initializes");
        Check(c.Play() && c.Tick(36), "reloaded determinism instance ticks");
        CaptureSink sinkC;
        Gather(c, sinkC);
        Check(SameBillboardLists(sinkA.billboards, sinkC.billboards, mismatch),
              "reloaded asset reproduces deterministic playback: " + mismatch);
    }
}

void TestSharedCompiledEffectAndIndependentInstances() {
    VfsRootScope root(FixtureRoot);
    auto asset = Asset::Load("assets/vfx/MagicDust.vfx");
    Check(asset.asset.has_value(), "shared effect fixture loads");
    if (!asset.asset) return;
    const auto compiled = asset.asset->Compile(true).effect;
    Check(compiled != nullptr, "shared effect compiles");
    if (!compiled) return;

    Runtime runtime;
    Instance first, second;
    Check(first.Initialize(runtime, compiled, Drive::Manual), "shared instance A initializes");
    Check(second.Initialize(runtime, compiled, Drive::Manual), "shared instance B initializes");
    Check(first.Effect().get() == compiled.get() && second.Effect().get() == compiled.get(),
          "instances share the same CompiledEffect pointer");
    Check(static_cast<bool>(first.Handle()) && static_cast<bool>(second.Handle()) &&
              runtime.Status(first.Handle()).has_value() && runtime.Status(second.Handle()).has_value(),
          "shared effect instances own live handles");

    Check(first.Play() && second.Play(), "shared instances play");
    Check(first.Tick(12) && second.Tick(3), "shared instances tick independently");
    Check(first.Status() && second.Status() &&
              Near(first.Status()->time, 12 * TickTime) && Near(second.Status()->time, 3 * TickTime),
          "shared instances keep independent clocks");
    Check(first.SetParameter("tempo", 2.5), "shared instance A parameter set");
    Check(first.Parameter("tempo") && Near(*first.Parameter("tempo"), 2.5) &&
              second.Parameter("tempo") && Near(*second.Parameter("tempo"), 1.0),
          "shared instances keep independent exposed parameters");
    Check(first.SetAtlasFrame("sparkles", 3) && second.SetAtlasFrame("sparkles", 0),
          "shared instances accept independent atlas frames");
    Check(first.SetTransform(InstanceTransform{glm::dvec3(50.0, 0.0, 0.0)}),
          "shared instance A transform set");
    Check(NearDVec3(second.Transform().translation, glm::dvec3(0.0)),
          "shared instance B transform unaffected");
    CaptureSink sinkA, sinkB;
    Gather(first, sinkA);
    Gather(second, sinkB);
    Check(sinkA.billboards.size() != sinkB.billboards.size() ||
              sinkA.billboards.empty() == false,
          "shared instances gather independently");
    for (const auto& sprite : sinkA.billboards)
        Check(sprite.center.x >= 49.0, "shared instance A billboards use its transform");
    for (const auto& sprite : sinkB.billboards)
        Check(sprite.center.x < 49.0, "shared instance B billboards ignore instance A transform");

    Check(second.Release(), "shared instance B releases");
    Check(!second.Valid(), "released second instance invalid");
    Check(first.Valid(), "first instance remains valid after second release");
    Check(first.Tick(2), "first instance still ticks after second release");
    CaptureSink sinkAfter;
    Gather(first, sinkAfter);
    Check(!sinkAfter.billboards.empty(), "first instance still gathers after second release");
    Check(first.MaterialsBound() == false, "materials not bound on unbound shared instance");
}

void TestBindMaterialsAndCleanup() {
    VfsRootScope root(FixtureRoot);
    auto asset = Asset::Load("assets/vfx/SparkBurst.vfx");
    Check(asset.asset.has_value(), "materials fixture loads");
    if (!asset.asset) return;
    const auto compiled = asset.asset->Compile(true).effect;
    Check(compiled != nullptr, "materials fixture compiles");
    if (!compiled) return;

    Runtime runtime;
    // Bind failure after registering the first material must roll back the
    // partial set and leave MaterialsBound false and the instance usable.
    {
        FakeRenderer renderer;
        Instance instance;
        Check(instance.Initialize(runtime, compiled, Drive::Manual), "bind-failure instance initializes");
        renderer.ArmFailureAt(renderer.registerCalls + 2);
        std::string error;
        Check(!instance.BindMaterials(renderer, &error), "BindMaterials fails on second material");
        Check(Contains(error, "smoke_puff") || Contains(error, "synthetic"),
              "BindMaterials failing material reported: " + error);
        Check(!instance.MaterialsBound(), "failed BindMaterials leaves unbound");
        Check(renderer.live.empty(), "failed BindMaterials rolls back registered handle");
        Check(renderer.released.size() == 1, "failed BindMaterials released partial handle");
        Check(instance.Valid(), "instance remains valid after BindMaterials failure");
        Check(instance.Play() && instance.Tick(6), "instance still plays after BindMaterials failure");
        CaptureSink sink;
        Gather(instance, sink);
        Check(!sink.billboards.empty(), "unbound instance still gathers procedural billboards");
        for (const auto& sprite : sink.billboards)
            Check(sprite.material == 0, "unbound instance only submits procedural billboards");

        renderer.ClearFailure();
        Check(instance.BindMaterials(renderer, &error), "BindMaterials retry succeeds");
        Check(renderer.live.size() == 2, "retry registers both textured materials");
        Check(instance.MaterialsBound(), "retry sets MaterialsBound true");
    }
    // Destructor releases materials without explicit Release().
    {
        FakeRenderer renderer;
        {
            Instance instance;
            Check(instance.Initialize(runtime, compiled, Drive::Manual), "scope instance initializes");
            Check(instance.BindMaterials(renderer), "scope instance binds materials");
            Check(renderer.live.size() == 2, "scope instance has live materials");
        }
        Check(renderer.live.empty(), "instance destructor releases bound materials");
        Check(renderer.released.size() == 2, "instance destructor reports releases");
    }

    // Repeated load/compile/instance/bind/unload must not leak resources.
    {
        FakeRenderer renderer;
        const std::array<const char*, 5> paths{
            "assets/vfx/SoftGlow.vfx", "assets/vfx/RisingEmbers.vfx", "assets/vfx/SparkBurst.vfx",
            "assets/vfx/MagicDust.vfx", "assets/vfx/EnergyFountain.vfx"};
        for (int iteration = 0; iteration < 15; ++iteration) {
            const auto loaded = Asset::Load(paths[static_cast<std::size_t>(iteration) % paths.size()]);
            Check(loaded.asset.has_value(), "repeated load iteration " + std::to_string(iteration));
            if (!loaded.asset) continue;
            const auto compiledIteration = loaded.asset->Compile(true).effect;
            Check(compiledIteration != nullptr, "repeated compile iteration " + std::to_string(iteration));
            if (!compiledIteration) continue;
            Runtime localRuntime;
            Instance instance;
            Check(instance.Initialize(localRuntime, compiledIteration, Drive::Manual),
                  "repeated initialize iteration " + std::to_string(iteration));
            Check(instance.BindMaterials(renderer), "repeated bind iteration " + std::to_string(iteration));
            Check(instance.Play() && instance.Tick(12), "repeated play iteration " + std::to_string(iteration));
            CaptureSink sink;
            Gather(instance, sink);
            Check(instance.Release(), "repeated release iteration " + std::to_string(iteration));
            Check(!instance.Valid(), "released iteration invalid " + std::to_string(iteration));
            Check(renderer.live.empty(), "repeated iteration releases all materials");
            Check(renderer.released.size() == renderer.registerCalls,
                  "every registered material is released across iterations");
        }
    }

    // Release/stale instance behavior on a bound instance.
    {
        FakeRenderer renderer;
        Instance instance;
        std::string error;
        Check(instance.Initialize(runtime, compiled, Drive::Manual), "stale instance initializes");
        Check(instance.BindMaterials(renderer), "stale instance binds");
        const EffectHandle oldHandle = instance.Handle();
        Check(static_cast<bool>(oldHandle), "stale instance has handle");
        Check(instance.Play() && instance.Tick(4), "stale instance plays");
        Check(instance.Release(), "stale instance Release returns true");
        Check(!instance.Release(), "second Release returns false");
        Check(!instance.Valid(), "released instance invalid");
        Check(!static_cast<bool>(instance.Handle()), "released instance Handle empty");
        Check(instance.Effect() == nullptr, "released instance Effect empty");
        Check(!instance.Status().has_value(), "released instance Status empty");
        Check(!runtime.Status(oldHandle).has_value(), "runtime destroys released instance handle");
        Check(!instance.Play() && !instance.Pause() && !instance.Resume() && !instance.Stop() &&
                  !instance.Restart() && !instance.Tick(1),
              "released instance playback methods fail");
        Check(!instance.SetTransform(InstanceTransform{}), "released instance SetTransform fails");
        Check(!instance.SetParameter("tempo", 1.0, &error), "released instance SetParameter fails");
        Check(!instance.Parameter("tempo").has_value(), "released instance Parameter empty");
        Check(!instance.SetAtlasFrame("sparks", 0, &error), "released instance SetAtlasFrame fails");
        Check(!instance.BindMaterials(renderer, &error), "released instance BindMaterials fails");
        Check(!instance.ApplyAsset(compiled, &error), "released instance ApplyAsset fails");
        Check(!instance.MaterialsBound(), "released instance MaterialsBound false");
        Check(renderer.live.empty(), "released instance released materials");
        CaptureSink sink;
        Gather(instance, sink);
        Check(sink.billboards.empty(), "released instance gathers nothing");

        // Re-initialization after release works.
        Check(instance.Initialize(runtime, compiled, Drive::Manual, &error),
              "released instance can reinitialize: " + error);
        Check(instance.Valid() && static_cast<bool>(instance.Handle()) &&
                  runtime.Status(instance.Handle()).has_value() &&
                  !runtime.Status(oldHandle).has_value(),
              "reinitialized instance gets a fresh live handle");
        Check(instance.Play(), "reinitialized instance plays");
        Check(instance.Release(), "reinitialized instance releases");
    }

    // Move construction/assignment leaves moved-from stale.
    {
        Instance source;
        Check(source.Initialize(runtime, compiled, Drive::Manual), "move source initializes");
        Instance moved(std::move(source));
        Check(moved.Valid() && !source.Valid(), "move construction transfers validity");
        Check(!source.Play() && !source.Status().has_value(), "moved-from instance is stale");
        Check(moved.Play(), "moved-to instance works");
        Instance target;
        Check(target.Initialize(runtime, compiled, Drive::Manual), "move assignment target initializes");
        Check(target.Valid(), "move assignment target valid before assignment");
        target = std::move(moved);
        Check(target.Valid() && !moved.Valid(), "move assignment transfers validity");
        Check(target.Release(), "move assignment target releases");
    }
}

void TestLocalWorldTransformAndGather() {
    VfsRootScope root(FixtureRoot);
    auto sparkAsset = Asset::Load("assets/vfx/SparkBurst.vfx");
    auto risingAsset = Asset::Load("assets/vfx/RisingEmbers.vfx");
    Check(sparkAsset.asset && risingAsset.asset, "transform fixtures load");
    if (!sparkAsset.asset || !risingAsset.asset) return;
    const auto spark = sparkAsset.asset->Compile(true).effect;
    const auto rising = risingAsset.asset->Compile(true).effect;
    Check(spark && rising, "transform fixtures compile");
    if (!spark || !rising) return;

    Runtime runtime;
    FakeRenderer renderer;
    Instance local;
    Check(local.Initialize(runtime, spark, Drive::Manual), "local transform instance initializes");
    Check(local.BindMaterials(renderer), "local transform instance binds");
    Check(local.Play() && local.Tick(12), "local transform instance plays");
    CaptureSink base;
    Gather(local, base);
    Check(!base.billboards.empty(), "local transform instance emits billboards");
    const InstanceTransform offset{glm::dvec3(-3.5, 7.25, 1000.0)};
    Check(local.SetTransform(offset), "local transform SetTransform");
    CaptureSink moved;
    Gather(local, moved);
    Check(base.billboards.size() == moved.billboards.size(), "local transform keeps billboard count");
    for (std::size_t i = 0; i < std::min(base.billboards.size(), moved.billboards.size()); ++i) {
        Check(NearDVec3(moved.billboards[i].center,
                        base.billboards[i].center + offset.translation),
              "local transform adds translation to center");
        Check(moved.billboards[i].material == base.billboards[i].material &&
                  NearVec2(moved.billboards[i].size, base.billboards[i].size) &&
                  Near(moved.billboards[i].roll, base.billboards[i].roll) &&
                  NearVec4(moved.billboards[i].color, base.billboards[i].color) &&
                  NearVec4(moved.billboards[i].uvRect, base.billboards[i].uvRect),
              "local transform preserves size, roll, color, material, uv");
    }
    Check(!local.SetTransform(InstanceTransform{glm::dvec3(
              std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0)}),
          "local transform rejects NaN");
    Check(local.Play() && local.Tick(1), "local instance continues playing after rejected transform");
    Check(local.Valid(), "local instance remains valid");

    Instance world;
    Check(world.Initialize(runtime, rising, Drive::Manual), "world transform instance initializes");
    Check(world.BindMaterials(renderer), "world transform instance binds");
    Check(world.Play() && world.Tick(12), "world transform instance plays");
    CaptureSink worldBase;
    Gather(world, worldBase);
    Check(!worldBase.billboards.empty(), "world transform instance emits billboards");
    Check(world.SetTransform(offset), "world transform stores translation");
    Check(NearDVec3(world.Transform().translation, offset.translation),
          "world transform reports stored translation");
    CaptureSink worldMoved;
    Gather(world, worldMoved);
    std::string mismatch;
    Check(SameBillboardLists(worldBase.billboards, worldMoved.billboards, mismatch),
          "world simulation space ignores transform translation: " + mismatch);

    // No materials bound: textured emitters omitted, procedural still present.
    Instance unbound;
    Check(unbound.Initialize(runtime, spark, Drive::Manual), "unbound transform instance initializes");
    Check(unbound.Play() && unbound.Tick(12), "unbound transform instance plays");
    CaptureSink unboundSink;
    Gather(unbound, unboundSink);
    Check(!unboundSink.billboards.empty(), "unbound instance gathers procedural emitter");
    for (const auto& sprite : unboundSink.billboards)
        Check(sprite.material == 0, "unbound billboard material handle is zero");
}

void TestApplyAssetTransactional() {
    VfsRootScope root(FixtureRoot);
    auto sparkAsset = Asset::Load("assets/vfx/SparkBurst.vfx");
    auto dustAsset = Asset::Load("assets/vfx/MagicDust.vfx");
    auto softAsset = Asset::Load("assets/vfx/SoftGlow.vfx");
    Check(sparkAsset.asset && dustAsset.asset && softAsset.asset, "apply fixtures load");
    if (!sparkAsset.asset || !dustAsset.asset || !softAsset.asset) return;

    const auto sparkA = sparkAsset.asset->Compile(true).effect;
    const auto dustA = dustAsset.asset->Compile(true).effect;
    const auto softA = softAsset.asset->Compile(true).effect;
    Check(sparkA && dustA && softA, "apply fixtures compile");

    Runtime runtime;
    FakeRenderer renderer;
    Instance instance;
    Check(instance.Initialize(runtime, sparkA, Drive::Manual), "apply instance initializes");
    Check(instance.BindMaterials(renderer), "apply instance binds");
    Check(renderer.live.size() == 2, "apply baseline materials bound");
    const std::set<BillboardMaterialId> originalLive = renderer.live;
    const std::size_t originalReleases = renderer.released.size();
    const EffectHandle originalHandle = instance.Handle();
    Check(instance.Play() && instance.Tick(8), "apply instance plays");
    const auto baselineStatus = instance.Status();
    Check(baselineStatus && baselineStatus->particles > 0, "apply baseline has particles");
    CaptureSink baselineSink;
    Gather(instance, baselineSink);
    Check(!baselineSink.billboards.empty(), "apply baseline gathers");

    // Null and empty apply failures.
    {
        std::string error;
        Check(!instance.ApplyAsset(nullptr, &error), "ApplyAsset null fails");
        Check(!error.empty(), "ApplyAsset null reports error");
        error.clear();
        Check(!instance.ApplyAsset(std::shared_ptr<const CompiledEffect>{}, &error),
              "ApplyAsset null shared_ptr fails");
        Check(!error.empty(), "ApplyAsset null shared_ptr reports error");
        error.clear();
        Check(!instance.ApplyAsset(std::make_shared<CompiledEffect>(), &error),
              "ApplyAsset CompiledEffect with null definition fails");
        Check(!error.empty(), "ApplyAsset null definition reports error");
        Check(instance.Valid() && runtime.Status(originalHandle).has_value(),
              "null ApplyAsset leaves instance intact");
        Check(instance.Effect().get() == sparkA.get(), "null ApplyAsset leaves effect unchanged");
        Check(instance.MaterialsBound() && renderer.live == originalLive,
              "null ApplyAsset leaves material bindings unchanged");
        Check(instance.Status() && baselineStatus &&
                  Near(instance.Status()->time, baselineStatus->time) &&
                  instance.Status()->particles == baselineStatus->particles,
              "null ApplyAsset preserves playback state");
        CaptureSink sink;
        Gather(instance, sink);
        Check(!sink.billboards.empty(), "null ApplyAsset leaves instance gathering");
    }

    // Transactional failure when renderer rejects a new material registration.
    {
        Asset edited = *sparkAsset.asset;
        edited.materials[0].emissiveIntensity += 1.0f;
        edited.materials[1].emissiveIntensity += 1.0f;
        edited.description = "Renderer failure transaction";
        const auto editedCompiled = edited.Compile(true).effect;
        Check(editedCompiled != nullptr, "edited material asset compiles");
        if (editedCompiled) {
            // Let the first new material register and fail the second; rollback must
            // release the temporary first registration and preserve the old set.
            renderer.ArmFailureAt(renderer.registerCalls + 2);
            std::string error;
            Check(!instance.ApplyAsset(editedCompiled, &error),
                  "ApplyAsset fails when renderer rejects new material");
            Check(!error.empty(), "failed ApplyAsset reports material error");
            Check(instance.Valid() && runtime.Status(originalHandle).has_value(),
                  "failed ApplyAsset keeps old runtime handle");
            Check(instance.Effect().get() == sparkA.get(), "failed ApplyAsset keeps old effect");
            Check(instance.MaterialsBound(), "failed ApplyAsset keeps materials bound");
            Check(renderer.live == originalLive,
                  "failed ApplyAsset restores original material set");
            Check(renderer.released.size() == originalReleases + 1,
                  "failed ApplyAsset releases only temporary registration");
            Check(instance.Status() && baselineStatus &&
                      Near(instance.Status()->time, baselineStatus->time),
                  "failed ApplyAsset preserves playback time");
            Check(instance.Status()->particles > 0, "failed ApplyAsset preserves particles");
            CaptureSink sink;
            Gather(instance, sink);
            Check(!sink.billboards.empty(), "failed ApplyAsset leaves old asset rendering");
            Check(instance.Tick(2), "failed ApplyAsset leaves instance ticking");
            renderer.ClearFailure();
        }
    }

    // Incompatible material update with renderer failure using a different asset.
    {
        Asset edited = *sparkAsset.asset;
        edited.emitters[0].capacity -= 10;
        edited.materials[0].emissiveIntensity += 2.0f;
        const auto editedCompiled = edited.Compile(true).effect;
        Check(editedCompiled != nullptr, "incompatible edited asset compiles");
        if (editedCompiled) {
            // Re-establish baseline state after the previous failure changed playback.
            const EffectHandle beforeHandle = instance.Handle();
            const auto beforeStatus = instance.Status();
            const std::set<BillboardMaterialId> beforeLive = renderer.live;
            const std::size_t beforeReleased = renderer.released.size();
            renderer.ArmFailureAt(renderer.registerCalls + 1);
            std::string error;
            Check(!instance.ApplyAsset(editedCompiled, &error),
                  "incompatible ApplyAsset fails on renderer rejection");
            Check(!error.empty(), "incompatible failed ApplyAsset reports error");
            Check(instance.Valid() && runtime.Status(beforeHandle).has_value(),
                  "incompatible failed ApplyAsset keeps handle");
            Check(instance.Effect().get() == sparkA.get(),
                  "incompatible failed ApplyAsset keeps effect");
            Check(renderer.live == beforeLive && renderer.released.size() == beforeReleased,
                  "incompatible failed ApplyAsset does not alter materials");
            Check(instance.Status() && beforeStatus &&
                      Near(instance.Status()->time, beforeStatus->time) &&
                      instance.Status()->particles == beforeStatus->particles,
                  "incompatible failed ApplyAsset preserves runtime state");
            renderer.ClearFailure();
        }
    }

    // Compatible SoftGlow update preserves live particles and updates parameters.
    {
        const auto softCompiledA = softA;
        FakeRenderer softRenderer;
        Instance soft;
        Check(soft.Initialize(runtime, softCompiledA, Drive::Manual), "soft apply instance initializes");
        Check(soft.BindMaterials(softRenderer), "soft apply instance binds");
        Check(soft.SetParameter("tempo", 2.5), "soft tempo set before apply");
        Check(soft.Play() && soft.Tick(10), "soft instance plays");
        const auto beforeHandle = soft.Handle();
        const auto beforeStatus = soft.Status();
        Check(beforeStatus && beforeStatus->particles > 0, "soft instance has particles");
        Asset updated = *softAsset.asset;
        updated.description = "Compatible SoftGlow update";
        updated.duration = softAsset.asset->duration;
        updated.exposedParameters[0].maxValue = 2.0;
        updated.emitters[0].modules[0].rate += 10.0f;
        const auto compiledUpdated = updated.Compile(true).effect;
        Check(compiledUpdated != nullptr, "compatible SoftGlow update compiles");
        if (compiledUpdated) {
            std::string error;
            Check(soft.ApplyAsset(compiledUpdated, &error),
                  "compatible ApplyAsset succeeds: " + error);
            Check(soft.Valid() && runtime.Status(beforeHandle).has_value() &&
                      runtime.Status(soft.Handle()).has_value(),
                  "compatible ApplyAsset preserves runtime handle");
            Check(soft.Effect().get() == compiledUpdated.get(), "compatible ApplyAsset updates effect");
            Check(soft.Status() && beforeStatus &&
                      Near(soft.Status()->time, beforeStatus->time) &&
                      soft.Status()->particles == beforeStatus->particles,
                  "compatible ApplyAsset preserves live particles and time");
            Check(soft.Parameter("tempo") && Near(*soft.Parameter("tempo"), 1.0),
                  "out-of-range preserved exposed value resets to new default");
            Check(soft.MaterialsBound(), "SoftGlow bound flag remains true after ApplyAsset");
            const auto same = soft.ApplyAsset(compiledUpdated, &error);
            Check(same, "ApplyAsset with identical compiled pointer succeeds");
        }
    }

    // Compatible material edit reuses unchanged handles; incompatible success
    // transfers playback and releases obsolete handles.
    {
        FakeRenderer dustRenderer;
        Instance dust;
        Check(dust.Initialize(runtime, dustA, Drive::Manual), "dust apply instance initializes");
        Check(dust.BindMaterials(dustRenderer), "dust apply instance binds");
        const BillboardMaterialId atlasHandle = *dustRenderer.live.begin();
        const std::size_t registrationsBefore = dustRenderer.registerCalls;

        Asset tinted = *dustAsset.asset;
        tinted.materials[0].tint *= 0.5f;
        const auto tintedCompiled = tinted.Compile(true).effect;
        Check(tintedCompiled != nullptr, "tinted compatible asset compiles");
        Check(dust.Play() && dust.Tick(20), "dust instance plays");
        const auto beforeTintStatus = dust.Status();
        if (tintedCompiled) {
            Check(dust.ApplyAsset(tintedCompiled), "compatible tint ApplyAsset succeeds");
            Check(dustRenderer.registerCalls == registrationsBefore && dustRenderer.live.size() == 1 &&
                      dustRenderer.live.count(atlasHandle) == 1,
                  "compatible tint change reuses existing material handle");
            Check(dust.Status() && beforeTintStatus &&
                      Near(dust.Status()->time, beforeTintStatus->time) &&
                      dust.Status()->particles == beforeTintStatus->particles,
                  "compatible tint ApplyAsset preserves live state");
            CaptureSink sink;
            Gather(dust, sink);
            Check(CountBillboardsWithMaterial(sink.billboards, atlasHandle) > 0,
                  "compatible tint change still gathers with reused handle");
        }

        // Changing emissive intensity forces new registration; success must
        // release the old handle and replace it with the new one.
        Asset brighter = *dustAsset.asset;
        brighter.materials[0].emissiveIntensity += 1.0f;
        const auto brighterCompiled = brighter.Compile(true).effect;
        Check(brighterCompiled != nullptr, "brighter compatible asset compiles");
        if (brighterCompiled) {
            const std::size_t beforeReleases = dustRenderer.released.size();
            Check(dust.ApplyAsset(brighterCompiled), "compatible material intensity ApplyAsset succeeds");
            Check(dustRenderer.released.size() == beforeReleases + 1, "old material released after replacement");
            Check(!dustRenderer.HasLive(atlasHandle), "old material handle no longer live");
            Check(dustRenderer.live.size() == 1 && *dustRenderer.live.begin() != atlasHandle,
                  "new material handle registered");
            const BillboardMaterialId newHandle = *dustRenderer.live.begin();
            const auto registered = dustRenderer.descriptors.find(newHandle);
            Check(registered != dustRenderer.descriptors.end() &&
                      Near(registered->second.emissiveIntensity, 3.2),
                  "new descriptor has updated emissive intensity");
            Check(dust.MaterialsBound(), "material replacement keeps MaterialsBound true");
            CaptureSink sink;
            Gather(dust, sink);
            Check(CountBillboardsWithMaterial(sink.billboards, newHandle) > 0,
                  "gather uses new material handle after replacement");
        }

        // Incompatible success changes capacity, creates a new runtime handle,
        // transfers Playing playback, and retains matching material handles.
        Asset resized = brighter;
        resized.emitters[0].capacity -= 20;
        const auto resizedCompiled = resized.Compile(true).effect;
        Check(resizedCompiled != nullptr, "resized incompatible asset compiles");
        if (resizedCompiled) {
            const EffectHandle oldHandle = dust.Handle();
            const std::size_t beforeRegistrations = dustRenderer.registerCalls;
            const std::size_t beforeReleases = dustRenderer.released.size();
            const std::set<BillboardMaterialId> beforeLive = dustRenderer.live;
            Check(dust.ApplyAsset(resizedCompiled), "incompatible ApplyAsset succeeds");
            Check(dust.Valid() && runtime.Status(dust.Handle()).has_value(),
                  "incompatible ApplyAsset installs a fresh live runtime handle");
            Check(!runtime.Status(oldHandle).has_value(),
                  "incompatible ApplyAsset destroys old runtime handle");
            Check(dust.Effect().get() == resizedCompiled.get(),
                  "incompatible ApplyAsset updates effect pointer");
            Check(dust.Status() && dust.Status()->playback == Playback::Playing,
                  "incompatible ApplyAsset preserves Playing playback");
            Check(dustRenderer.registerCalls == beforeRegistrations &&
                      dustRenderer.released.size() == beforeReleases &&
                      dustRenderer.live == beforeLive,
                  "identical materials reused across incompatible definition change");
        }
    }

    // Verify instance still usable and cleanup.
    Check(instance.Valid(), "apply instance still valid at end of test");
    Check(instance.Play() && instance.Tick(2), "apply instance still plays at end");
    Check(instance.Release(), "apply instance releases at end");
    Check(renderer.live.empty(), "apply instance release cleans all materials");
}

} // namespace

int main() {
    TempDirectory temp;
    TestLoadAndSerializationRoundtrip(temp);
    TestParseDefaultsAndModuleMapping();
    TestParseRejectsInvalidAssets();
    TestValidateDirectAndBounds();
    TestFixturePlaybackAndParameters();
    TestMultiEmitterAndDisabledEmitter();
    TestDeterminismAfterLoad();
    TestSharedCompiledEffectAndIndependentInstances();
    TestBindMaterialsAndCleanup();
    TestLocalWorldTransformAndGather();
    TestApplyAssetTransactional();

    if (failures != 0) {
        std::cerr << failures << " check(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "All Flux asset tests passed\n";
    return EXIT_SUCCESS;
}

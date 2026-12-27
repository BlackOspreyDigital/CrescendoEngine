#pragma once

#include <crescendo/Billboard.hpp>
#include <crescendo/Flux.hpp>
#include <crescendo/IRenderer.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Crescendo::Flux {

inline constexpr std::uint32_t VfxSchemaVersion = 1;
inline constexpr std::size_t MaxVfxFileBytes = 1024 * 1024;
inline constexpr std::size_t MaxVfxEmitters = 64;
inline constexpr std::size_t MaxVfxModulesPerEmitter = 32;
inline constexpr std::size_t MaxVfxBurstsPerEmitter = 128;
inline constexpr std::size_t MaxVfxMaterials = 64;
inline constexpr std::size_t MaxVfxColorStops = 32;
inline constexpr std::size_t MaxVfxExposedParameters = 32;
inline constexpr std::size_t MaxVfxEmitterCapacity = 65536;
inline constexpr std::size_t MaxVfxTotalCapacity = 262144;

enum class SimulationSpace { Local, World };
enum class AssetMaterialKind { Procedural, Texture };

enum class ModuleType {
    SpawnRate,
    Burst,
    InitialPosition,
    InitialVelocity,
    Lifetime,
    Gravity,
    Drag,
    AngularVelocity,
    SizeOverLife,
    ColorOverLife
};

enum class ExposedParameterTarget { TimeScale, RateScale, Seed };

struct AssetAtlas {
    std::uint32_t columns = 1;
    std::uint32_t rows = 1;
    float padding = 0.0f; // Normalized UV inset on each edge of every frame.

    std::uint32_t FrameCount() const { return columns * rows; }
    glm::vec4 UvRect(std::uint32_t frame) const;
};

struct AssetMaterial {
    std::string id;
    std::string name;
    AssetMaterialKind kind = AssetMaterialKind::Procedural;
    std::string texture; // Project-relative reference for Texture materials.
    MaterialTextureRole role = MaterialTextureRole::Color;
    float emissiveIntensity = 1.0f;
    glm::vec4 tint{1.0f};
    std::optional<AssetAtlas> atlas;
};

struct AssetModule {
    std::string id;
    ModuleType type = ModuleType::Gravity;
    float rate = 0.0f;                              // SpawnRate
    double time = 0.0;                              // Burst, relative to emitter start.
    std::size_t count = 0;                          // Burst
    glm::vec3 min{0.0f};                            // InitialPosition, InitialVelocity
    glm::vec3 max{0.0f};                            // InitialPosition, InitialVelocity
    float minLifetime = 1.0f;                       // Lifetime
    float maxLifetime = 1.0f;                       // Lifetime
    glm::vec3 acceleration{0.0f};                   // Gravity
    float drag = 0.0f;                              // Drag coefficient
    float angularVelocity = 0.0f;                   // Radians per second
    float startSize = 1.0f;                         // SizeOverLife, height in meters
    float endSize = 1.0f;                           // SizeOverLife, height in meters
    float aspectRatio = 1.0f;                       // SizeOverLife, width / height
    std::vector<glm::vec4> colors;                  // ColorOverLife, uniform lifetime keys
};

struct AssetEmitter {
    std::string id;
    std::string name;
    bool enabled = true;
    std::string material = "procedural";
    double startDelay = 0.0;
    double duration = 1.0; // Continuous emission window after startDelay.
    std::size_t capacity = 256;
    std::uint32_t atlasFrame = 0;
    std::vector<AssetModule> modules;
};

struct ExposedParameterDefinition {
    std::string id;
    std::string name;
    ExposedParameterTarget target = ExposedParameterTarget::TimeScale;
    double minValue = 0.0;
    double maxValue = 100.0;
};

struct AssetParseResult;
struct AssetLoadResult;
struct CompileResult;

// Authoring data only: no runtime handles, pointers, GPU layouts or absolute paths.
struct Asset {
    std::uint32_t schemaVersion = VfxSchemaVersion;
    std::string name;
    std::string description;
    double duration = 1.0;
    bool looping = false;
    std::uint32_t seed = 0;
    float timeScale = 1.0f;
    float rateScale = 1.0f;
    SimulationSpace simulationSpace = SimulationSpace::Local;
    std::vector<AssetMaterial> materials;
    std::vector<AssetEmitter> emitters;
    std::vector<ExposedParameterDefinition> exposedParameters;

    bool Validate(std::string* error = nullptr) const;
    std::string ToJson() const;
    static AssetParseResult Parse(std::string_view jsonText);
    // Uses the active project VFS and verifies referenced textures exist.
    static AssetLoadResult Load(std::string_view projectPath);
    bool Save(std::string_view projectPath, std::string* error = nullptr) const;
    // Compiles authoring data into an immutable Flux runtime definition and
    // renderer-neutral material descriptions. With checkTextureResources false,
    // parsing/validation/compilation do not require an active project.
    CompileResult Compile(bool checkTextureResources = true) const;
};

struct AssetParseResult {
    std::optional<Asset> asset;
    std::string error;
    explicit operator bool() const { return asset.has_value(); }
};

struct AssetLoadResult {
    std::optional<Asset> asset;
    std::string error;
    explicit operator bool() const { return asset.has_value(); }
};

struct CompiledMaterial {
    std::string id;
    std::string name;
    AssetMaterialKind kind = AssetMaterialKind::Procedural;
    BillboardMaterialDesc billboard; // texture path (canonical when compiled with VFS), role, intensity
    glm::vec4 tint{1.0f};
    std::optional<AssetAtlas> atlas;

    std::uint32_t FrameCount() const;
    glm::vec4 UvRect(std::uint32_t frame) const;
};

struct CompiledEmitter {
    std::string id;
    std::string name;
    bool enabled = true;
    std::string materialId;
    std::size_t materialIndex = 0;
    std::uint32_t atlasFrame = 0;
    float aspectRatio = 1.0f;
    std::size_t capacity = 0; // Authored capacity. Disabled emitters allocate no runtime particles.
};

struct CompiledEffect {
    std::shared_ptr<const EffectDefinition> definition;
    std::string name;
    std::string description;
    std::uint32_t seed = 0;
    float timeScale = 1.0f;
    float rateScale = 1.0f;
    SimulationSpace simulationSpace = SimulationSpace::Local;
    std::vector<CompiledEmitter> emitters;   // Aligned with definition->emitters.
    std::vector<CompiledMaterial> materials; // Index 0 is built-in procedural.
    std::vector<ExposedParameterDefinition> exposedParameters;
    std::size_t totalCapacity = 0; // Sum of enabled emitter capacities.

    std::optional<std::size_t> FindEmitter(std::string_view id) const;
    const CompiledMaterial* FindMaterial(std::string_view id) const;
};

struct CompileResult {
    std::shared_ptr<const CompiledEffect> effect;
    std::string error;
    explicit operator bool() const { return effect != nullptr; }
};

// Translation only: applied to local-space instance billboards at gather time.
// World-space assets retain their authored world coordinates.
struct InstanceTransform {
    glm::dvec3 translation{0.0};
};

// Owns a Flux runtime handle and optional renderer material handles. Single-threaded.
// The Runtime must outlive the Instance. Releasing materials is separate from CPU state.
class Instance {
public:
    Instance();
    ~Instance();
    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;
    Instance(Instance&&) noexcept;
    Instance& operator=(Instance&&) noexcept;

    bool Initialize(Runtime& runtime, std::shared_ptr<const CompiledEffect> effect,
                    Drive drive = Drive::Automatic, std::string* error = nullptr);
    bool Valid() const;
    bool Release();

    bool Play();
    bool Pause();
    bool Resume();
    bool Stop();
    bool Restart();
    bool Tick(unsigned ticks); // Manual instances; processes in bounded batches.
    std::optional<EffectStatus> Status() const;
    EffectHandle Handle() const;
    const std::shared_ptr<const CompiledEffect>& Effect() const;

    bool SetTransform(const InstanceTransform& transform);
    InstanceTransform Transform() const;

    bool SetParameter(std::string_view id, double value, std::string* error = nullptr);
    std::optional<double> Parameter(std::string_view id) const;
    bool SetAtlasFrame(std::string_view emitterId, std::uint32_t frame, std::string* error = nullptr);

    // Registers this asset's textured material descriptions through IRenderer.
    bool BindMaterials(IRenderer& renderer, std::string* error = nullptr);
    void ReleaseMaterials();
    bool MaterialsBound() const;

    // Transactional replacement: failures leave the current asset, instance and
    // material bindings untouched. Compatible definitions preserve live particles.
    bool ApplyAsset(std::shared_ptr<const CompiledEffect> effect, std::string* error = nullptr);

    // Extracts and submits billboards; untextured (procedural) materials always
    // work, while textured emitters are omitted until BindMaterials succeeds.
    void GatherBillboards(BillboardSink& sink) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace Crescendo::Flux

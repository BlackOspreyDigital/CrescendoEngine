#pragma once

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Crescendo::Grove {

inline constexpr uint32_t TreeSchemaVersion = 1;
inline constexpr uint32_t TreeGeneratorVersion = 1;
inline constexpr std::size_t MaxTreeFileBytes = 256 * 1024;
inline constexpr std::size_t MaxTreeParts = 64;
inline constexpr std::size_t MaxTreeRulesPerPart = 32;
inline constexpr uint32_t MaxTreeVariants = 16;
inline constexpr std::size_t MaxTreeLods = 3;
inline constexpr uint32_t MaxTreePartsPerVariant = 1024;
inline constexpr uint32_t MaxTreeDepth = 12;
inline constexpr std::size_t MaxPreparedVertices = 1'000'000;
inline constexpr std::size_t MaxPreparedIndices = 3'000'000;
inline constexpr std::size_t MaxPreparedDraws = 16'384;

struct Range {
    double min = 0.0;
    double max = 0.0;
};

struct Attachment {
    std::string id;
    std::string part;
    std::string socket; // Empty selects procedural placement along the parent growth axis.
    uint32_t minCount = 1;
    uint32_t maxCount = 1;
    Range distance;    // Parent-local meters from the pivot.
    Range tiltDegrees; // Angle from the parent growth axis.
    Range scale{1.0, 1.0};
};

struct Part {
    std::string id;
    std::vector<std::string> lods; // Project glTF/GLB paths; later tiers use the last authored tier if absent.
    // Optional per-variant LOD lists (size == TreeAsset::variants). Empty keeps the shared lods above.
    std::vector<std::vector<std::string>> variantLods;
    std::vector<Attachment> attachments;
};

struct TrunkCapsule {
    double radius = 0.0;
    double height = 0.0; // Full height; rests on Z=0, centered on the tree's vertical axis.
};

struct TreeAssetResult;
struct TreeAsset {
    uint32_t schemaVersion = TreeSchemaVersion;
    std::string id;
    uint64_t seed = 0;
    uint32_t variants = 1;
    std::string root;
    std::vector<Part> parts;
    std::optional<TrunkCapsule> collision;
    float windStiffness = 1.0f; // Multiplier; larger values bend less in the same wind.
    bool castShadows = true;

    bool Validate(std::string* error = nullptr) const;
    std::string ToJson() const;
    static TreeAssetResult Parse(std::string_view jsonText);
    static TreeAssetResult Load(std::string_view projectPath);
    bool Save(std::string_view projectPath, std::string* error = nullptr) const;
};

struct TreeAssetResult {
    std::optional<TreeAsset> asset;
    std::string error;
    explicit operator bool() const { return asset.has_value(); }
};

struct MeshVertex {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 0.0f, 1.0f};
    glm::vec4 color{1.0f};
    glm::vec4 tangent{0.0f}; // w is the handedness, or zero if no tangent was authored.
    glm::vec2 uv0{0.0f};
    glm::vec2 uv1{0.0f};
    float windWeight = 0.0f; // Levels 0 (rigid) .. 1 (flexible). Source glTF attribute: _GROVE_WIND.
};

struct MeshReference {
    std::string modelPath;
    int mesh = -1;
    int primitive = -1;
};

struct Bounds {
    glm::vec3 min{0.0f};
    glm::vec3 max{0.0f};
};

struct PreparedMesh {
    uint32_t materialSource = 0; // Index into PreparedSpecies::sources, for stock glTF material binding.
    glm::vec4 materialColor{1.0f}; // Offline impostor tint; runtime still uses the stock bound material.
    std::vector<MeshVertex> vertices;
    std::vector<uint32_t> indices;
};

struct PreviewDraw {
    uint32_t source = 0;
    glm::dmat4 meshToTree{1.0}; // Source glTF mesh-local to engine tree-local coordinates.
};

struct PreparedLod {
    Bounds bounds;
    std::vector<PreparedMesh> meshes;
    std::vector<PreviewDraw> preview;
    float maxWindWeight = 0.0f; // Highest authored _GROVE_WIND weight in this tier.
};

struct PreparedSocket {
    std::string name;
    glm::dmat4 socketToPart{1.0};
};

struct PreparedPart {
    std::string id;
    std::vector<PreparedSocket> sockets; // LOD0 frames, in name order.
};

struct PartPlacement {
    uint32_t part = 0; // Index into PreparedSpecies::parts.
    int32_t parent = -1; // Index into this variant's placements; -1 for the root.
    glm::dmat4 partToTree{1.0};
};

struct PreparedVariant {
    std::vector<PartPlacement> placements;
    std::vector<PreparedLod> lods;
};

struct PreparedSpecies {
    uint32_t generatorVersion = TreeGeneratorVersion;
    std::string id;
    std::optional<TrunkCapsule> collision;
    float windStiffness = 1.0f;
    bool castShadows = true;
    std::vector<PreparedPart> parts;
    std::vector<MeshReference> sources;
    std::vector<PreparedVariant> variants;
};

struct PrepareResult {
    std::optional<PreparedSpecies> species;
    std::string error;
    explicit operator bool() const { return species.has_value(); }
};

// Bake CPU geometry in the active project. No scene, physics or GPU state is created.
PrepareResult Prepare(const TreeAsset& asset);

} // namespace Crescendo::Grove

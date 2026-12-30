#pragma once

#include <crescendo/Grove.hpp>
#include <crescendo/GroveFoliageAtlas.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Crescendo::Grove {

inline constexpr uint32_t ProceduralSchemaVersion = 1;
inline constexpr uint32_t ProceduralGeneratorVersion = 1;
inline constexpr std::size_t MaxProceduralFileBytes = 512 * 1024;
inline constexpr std::size_t MaxProceduralGroups = 128;
inline constexpr std::size_t MaxProceduralMaterials = 16;
inline constexpr std::size_t MaxProceduralCurvePoints = 32;
inline constexpr std::size_t MaxProceduralMeshAssets = 16;
inline constexpr uint32_t MaxProceduralDepth = 12;
inline constexpr uint32_t MaxProceduralInstances = 8192;
inline constexpr std::size_t MaxProceduralVertices = 500'000;
inline constexpr std::size_t MaxProceduralIndices = 1'500'000;
inline constexpr uint32_t MaxProceduralTriangles = 500'000;
inline constexpr uint32_t MaxProceduralBudgetTriangles = 1'000'000;
inline constexpr uint32_t MaxProceduralBudgetVertices = 1'000'000;
inline constexpr uint32_t MaxProceduralCount = 1024;
inline constexpr uint32_t MaxProceduralResolution = 32;
inline constexpr uint32_t MaxProceduralLongitudinalResolution = 64;
inline constexpr uint32_t MaxProceduralCardSegments = 8;

// Piecewise-linear editable distribution/taper curve in normalized [0, 1] space.
// Points must have strictly increasing x, start at x=0, end at x=1, and finite y in [0, 1].
struct DistributionCurve {
    std::vector<glm::dvec2> points{{0.0, 0.0}, {1.0, 1.0}};
    double Evaluate(double t) const;
    bool Validate(std::string* error = nullptr) const;
    static DistributionCurve Linear(double start = 0.0, double end = 1.0);
};

enum class ProceduralGroupKind {
    Tree,
    Trunk,
    Branch,
    Twig,
    Foliage,
    Mesh,
    Root,
    GroundClump,
    MultiStem,
};

std::string_view ProceduralGroupKindName(ProceduralGroupKind kind);
std::optional<ProceduralGroupKind> ParseProceduralGroupKind(std::string_view name);

enum class BranchDistribution {
    Random,
    Alternating,
    Opposite,
    Spiral,
    Whorled,
    Forked,
};

std::string_view BranchDistributionName(BranchDistribution distribution);
std::optional<BranchDistribution> ParseBranchDistribution(std::string_view name);

enum class GroundClumpShape {
    Cluster,
    Tuft,
    Tall,
    Spreading,
    Fan,
};

std::string_view GroundClumpShapeName(GroundClumpShape shape);
std::optional<GroundClumpShape> ParseGroundClumpShape(std::string_view name);

enum class CanopyEnvelopeShape {
    None,
    Conical,
    Rounded,
    Ellipsoidal,
    Columnar,
    Spreading,
    InvertedCone,
    Custom,
};

std::string_view CanopyEnvelopeShapeName(CanopyEnvelopeShape shape);
std::optional<CanopyEnvelopeShape> ParseCanopyEnvelopeShape(std::string_view name);

struct DistributionCurve;
struct ProceduralCanopy {
    CanopyEnvelopeShape shape = CanopyEnvelopeShape::None;
    double startHeight = 2.0;
    double height = 6.0;
    double radius = 2.5;
    double lowerClearance = 0.0;
    double density = 1.0;
    double irregularity = 0.12;
    double branchExtension = 0.0;
    double outerVariation = 0.15;
    glm::dvec2 asymmetry{0.0, 0.0};
    DistributionCurve silhouette = DistributionCurve::Linear(1.0, 0.05);

    bool Enabled() const { return shape != CanopyEnvelopeShape::None; }
    double Profile(double normalizedHeight) const;
    double RadiusAtHeight(double heightMeters) const;
    glm::dvec2 CenterAtHeight(double heightMeters) const;
};

enum class FoliageCardMode {
    SingleQuad,
    BentCard,
    CrossedCards,
    TripleCrossedCards,
    FoldedCard,
};

std::string_view FoliageCardModeName(FoliageCardMode mode);
std::optional<FoliageCardMode> ParseFoliageCardMode(std::string_view name);

enum class FoliageArrangement {
    Random,
    Alternating,
    Spiral,
    TipClusters,
};

std::string_view FoliageArrangementName(FoliageArrangement arrangement);
std::optional<FoliageArrangement> ParseFoliageArrangement(std::string_view name);

uint32_t EffectiveFoliageCardSegments(FoliageCardMode mode, uint32_t segments, uint32_t lod = 0);
uint32_t FoliageCardTriangleCount(FoliageCardMode mode, uint32_t segments, uint32_t lod = 0);
uint32_t FoliageCardVertexCount(FoliageCardMode mode, uint32_t segments, uint32_t lod = 0);

struct ProceduralMaterial {
    std::string id = "bark";
    glm::vec4 baseColor{1.0f, 1.0f, 1.0f, 1.0f};
    std::string baseColorTexture; // Optional portable project-relative PNG/JPEG path.
    float roughness = 0.85f;
    float metallic = 0.0f;
    bool doubleSided = false;
    bool alphaMasked = false;
    float alphaCutoff = 0.5f;
};

struct ProceduralGroup {
    std::string id;
    ProceduralGroupKind kind = ProceduralGroupKind::Branch;
    std::string parent; // Empty only for the root Tree group.
    bool enabled = true;
    uint64_t seed = 0; // Local seed offset; combined with stable group id and tree seed.

    // Stem geometry.
    Range length{1.0, 1.0}; // Height for trunks/roots, length for branches/twigs.
    double baseRadius = 0.08;
    double tipRadius = 0.01;
    double taper = 1.0; // Radius falloff exponent: radius = tip + (base - tip) * (1 - t)^taper.
    uint32_t radialResolution = 6;
    uint32_t longitudinalResolution = 3;
    double curvature = 0.0;        // Lateral bow amplitude in tree units.
    double directionalNoise = 0.0; // Smooth directional wobble amplitude.
    double gravity = 0.0;          // World-down droop along the stem.

    // Placement on the parent stem.
    Range count{1.0, 1.0};
    double attachStart = 0.0;
    double attachEnd = 1.0;
    DistributionCurve growthCurve = DistributionCurve::Linear(1.0, 1.0);
    Range branchAngle{45.0, 75.0}; // Degrees from parent tangent.
    Range azimuth{0.0, 360.0};     // Degrees around parent tangent.
    Range scaleVariation{1.0, 1.0};
    double orientationVariation = 0.0; // Degrees.

    // Branch distribution and natural structure.
    BranchDistribution branchDistribution = BranchDistribution::Random;
    uint32_t branchesPerWhorl = 3;
    uint32_t whorlCount = 0;
    double verticalSpacing = 0.0;     // Normalized parent interval; 0 derives from whorl/count.
    double angularOffset = 0.0;       // Degrees per level/pattern step.
    double azimuthVariation = 0.0;    // Degrees of deterministic azimuth jitter.
    double growthDirection = 0.0;     // [-1, 1], negative droop, positive upward.
    DistributionCurve lengthCurve = DistributionCurve::Linear(1.0, 1.0);
    DistributionCurve thicknessCurve = DistributionCurve::Linear(1.0, 1.0);
    DistributionCurve angleCurve = DistributionCurve::Linear(1.0, 1.0);
    DistributionCurve densityCurve = DistributionCurve::Linear(1.0, 1.0);
    uint32_t maxForkDepth = 2;
    double forkProbability = 0.0;
    double forkAngle = 35.0;
    double childRadiusRatio = 0.65;
    double childLengthRatio = 0.65;
    bool terminalTwigFormation = false;
    uint32_t terminalTwigCount = 2;

    // Foliage cards.
    double foliageDensity = 1.0;
    double cardWidth = 1.0;
    double cardHeight = 1.0;
    std::string foliageAtlas; // Optional project-relative .groveatlas.json reference.
    FoliageCardMode cardMode = FoliageCardMode::SingleQuad;
    double bendAmount = 0.25;
    double foldAngle = 45.0;
    uint32_t cardSegments = 2;
    bool preserveAspect = false;
    bool randomRotation = true;
    bool horizontalMirror = false;
    double surfaceAlignment = 1.0;
    double cardOrientation = 0.0;
    double attachmentPivotU = 0.5;
    double attachmentPivotV = 1.0;
    bool overrideAtlasPivot = false;
    FoliageArrangement arrangement = FoliageArrangement::Random;
    double tipClustering = 0.0;
    double radialSpread = 0.0;
    double spacingJitter = 0.0;
    double upwardBias = 0.0;
    double outerCanopyBias = 0.0;
    double branchTipCoverage = 0.0;
    double interiorDensity = 1.0;
    double foliageClustering = 0.0;
    double clusterRadius = 0.0;
    double clusterOrientation = 0.0;
    DistributionCurve cardScaleCurve = DistributionCurve::Linear(1.0, 1.0);
    double densityVariation = 0.0;
    double minimumSpacing = 0.0;

    // Ground clumps and multi-stem shrubs.
    GroundClumpShape clumpShape = GroundClumpShape::Cluster;
    double clumpRadius = 0.35;
    double groundEmbedding = 0.0;
    double baseSpread = 0.55;
    double leanDirection = 0.0;  // World azimuth in degrees.
    double heightVariation = 0.25;
    double radialArrangement = 0.7;
    Range bladeWidth{0.045, 0.08};
    Range bladeHeight{0.35, 0.75};
    bool texturedCards = false;
    double windFlexibility = 0.85;

    // Wind response sampled along the generated stem/card.
    double windStart = 0.0;
    double windEnd = 1.0;

    std::string material = "bark";

    // Imported mesh attachments (Mesh kind).
    std::vector<std::string> meshAssets; // Portable .gltf/.glb project paths; deterministic random choice.
    std::string pivot = "base";          // origin | base | center | tip
    glm::dvec3 attachmentOffset{0.0};
    glm::dvec3 attachmentRotation{0.0};  // Euler degrees, applied after pivot selection.
};

struct ProceduralLodPolicy {
    uint32_t count = 3;
    std::array<double, 3> branchRetain{{1.0, 0.65, 0.35}};
    std::array<double, 3> twigRetain{{1.0, 0.55, 0.25}};
    std::array<double, 3> foliageRetain{{1.0, 0.60, 0.30}};
    std::array<uint32_t, 3> minRadial{{4, 3, 3}};
    std::array<uint32_t, 3> minLongitudinal{{2, 1, 1}};
};

struct ProceduralBudget {
    uint32_t maxTriangles = 50'000;
    uint32_t maxVertices = 120'000;
    uint32_t maxGroups = 48;
    uint32_t maxInstances = 4096;
    uint32_t maxDepth = 10;
};

struct ProceduralTreeDefinitionResult;
struct ProceduralTreeDefinition {
    uint32_t schemaVersion = ProceduralSchemaVersion;
    uint32_t generatorVersion = ProceduralGeneratorVersion;
    std::string id;
    std::string name;
    uint64_t seed = 0;
    uint32_t variants = 1;
    float windStiffness = 1.0f;
    bool castShadows = true;
    std::optional<TrunkCapsule> collision;
    std::vector<ProceduralMaterial> materials;
    std::vector<ProceduralGroup> groups;
    ProceduralLodPolicy lod;
    ProceduralBudget budget;
    ProceduralCanopy canopy;

    bool Validate(std::string* error = nullptr) const;
    std::string ToJson() const;
    static ProceduralTreeDefinitionResult Parse(std::string_view jsonText);
    static ProceduralTreeDefinitionResult Load(std::string_view projectPath);
    bool Save(std::string_view projectPath, std::string* error = nullptr) const;
};

struct ProceduralTreeDefinitionResult {
    std::optional<ProceduralTreeDefinition> definition;
    std::string error;
    explicit operator bool() const { return definition.has_value(); }
};

// CPU-side draw range attribution for editor previews/selection. Runtime compile
// paths only consume vertices/indices, so compiled .tree/GLB formats are unchanged.
struct ProceduralGroupRange {
    std::string group;
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    uint32_t baseVertex = 0;
    uint32_t vertexCount = 0;
};

struct ProceduralMeshData {
    std::string material;
    std::vector<MeshVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<ProceduralGroupRange> groupRanges;
};

struct ProceduralGroupStats {
    uint32_t instances = 0;
    uint32_t foliageCards = 0;
    std::size_t vertices = 0;
    std::size_t triangles = 0;
    bool foliage = false;
    bool stem = false;
};

struct ProceduralDebugMarker {
    glm::vec3 position{0.0f};
    glm::vec3 direction{0.0f, 0.0f, 1.0f};
    uint8_t kind = 0; // 0 = attachment pivot, 1 = card normal.
    std::string group;
};

struct ProceduralOverlayLine {
    glm::vec3 start{0.0f};
    glm::vec3 end{0.0f};
    uint8_t kind = 0; // 0 canopy envelope, 1 branch skeleton, 2 whorl level, 3 attachment, 4 ground.
    std::string group;
};

// Deterministic, seed-derived branch identity for future per-branch authoring.
// Identity does not depend on material ordering or unrelated foliage groups.
struct ProceduralBranchIdentity {
    uint64_t id = 0;
    uint64_t parentId = 0;
    std::string group;
    uint32_t depth = 0;
    uint32_t forkLevel = 0;
    double attachT = 0.0;
};

struct ProceduralStats {
    uint32_t groups = 0;
    uint32_t instances = 0;
    uint32_t maxDepth = 0;
    uint32_t branchInstances = 0;
    uint32_t foliageCards = 0;
    std::size_t vertices = 0;
    std::size_t indices = 0;
    std::size_t triangles = 0;
    double foliageOverdraw = 0.0; // Estimated card-area sum / canopy projected area.
};

struct ProceduralLodData {
    Bounds bounds;
    float maxWindWeight = 0.0f;
    std::vector<ProceduralMeshData> meshes;
    std::map<std::string, Bounds> groupBounds;
    std::map<std::string, ProceduralGroupStats> groupStats;
    std::map<std::string, uint32_t> foliageRegionCards;
    std::vector<ProceduralDebugMarker> debugMarkers; // CPU-only preview markers (capped).
    std::vector<ProceduralOverlayLine> overlayLines; // CPU-only preview overlays (capped).
    std::vector<ProceduralBranchIdentity> branchIdentities; // Stable per generated branch.
    ProceduralStats stats;
};

struct ProceduralVariantData {
    std::vector<ProceduralLodData> lods;
    ProceduralStats stats;
};

struct ProceduralLodResult {
    std::optional<ProceduralLodData> lod;
    std::string error;
    std::vector<std::string> warnings;
    explicit operator bool() const { return lod.has_value(); }
};

struct ProceduralVariantResult {
    std::optional<ProceduralVariantData> variant;
    std::string error;
    std::vector<std::string> warnings;
    explicit operator bool() const { return variant.has_value(); }
};

// Generation is CPU-only, deterministic and independent of renderer/UI code.
ProceduralLodResult GenerateProceduralLod(const ProceduralTreeDefinition& definition, uint32_t variant, uint32_t lod);
ProceduralVariantResult GenerateProceduralVariant(const ProceduralTreeDefinition& definition, uint32_t variant);

struct ProceduralCompileImpostorOptions {
    bool enabled = false;
    std::string metadataPath; // Project-relative .impostor.json; atlas uses the matching .png.
    uint32_t variant = 0;
    uint32_t lod = 0;
    uint32_t azimuths = 8;
    uint32_t resolution = 128;
    uint32_t padding = 2;
    float alphaCutoff = 0.5f;
};

struct ProceduralCompileOptions {
    std::string runtimeTreePath; // Project-relative .tree runtime asset.
    std::string bakedDirectory;  // Project-relative directory for generated GLB LOD files.
    ProceduralCompileImpostorOptions impostor;
};

struct ProceduralCompileResult {
    bool compiled = false;
    std::string error;
    std::vector<std::string> files;
    std::vector<ProceduralStats> variantStats;
    std::vector<std::string> warnings;
    explicit operator bool() const { return compiled; }
};

// Compiles the source definition to a standalone .tree species + baked GLB LODs
// compatible with TreeAsset/Prepare and the existing Grove runtime.
ProceduralCompileResult CompileProceduralRuntime(const ProceduralTreeDefinition& definition,
                                                 const ProceduralCompileOptions& options);

enum class ProceduralPreset {
    Pine,
    Birch,
    Maple,
    Broadleaf,
    Bush,
    Grass,
};

std::string_view ProceduralPresetName(ProceduralPreset preset);
std::optional<ProceduralPreset> ParseProceduralPreset(std::string_view name);
ProceduralTreeDefinition MakeProceduralPreset(ProceduralPreset preset,
                                              std::string_view textureDirectory = {});
// Creates missing original placeholder PNG textures referenced by a preset's materials.
// Existing files are left untouched so artist replacements are never overwritten.
bool WritePresetPlaceholderTextures(ProceduralPreset preset, std::string_view textureDirectory,
                                    std::string* error = nullptr);

// Resolves referenced foliage atlases into the material set used by preview and
// runtime compilation (shared textures, alpha-mask and two-sided state).
bool ResolveProceduralFoliageMaterials(const ProceduralTreeDefinition& definition,
                                       const std::vector<ProceduralMaterial>& sourceMaterials,
                                       std::vector<ProceduralMaterial>& resolvedMaterials,
                                       std::string* error = nullptr);

} // namespace Crescendo::Grove

#pragma once

#include <crescendo/Grove.hpp>
#include <crescendo/GroveImpostor.hpp>
#include <crescendo/Surface.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Crescendo {
class Scene;
}

namespace Crescendo::Grove {

inline constexpr std::size_t MaxGroveInstances = 131072;
inline constexpr std::size_t MaxGrovePlacements = 1'000'000;
inline constexpr std::size_t MaxGroveCells = 1'000'000;
inline constexpr std::size_t MaxGroveShadowFrusta = 4;
inline constexpr std::size_t MaxPlacementIdLength = 128;

// World placement of one finite prepared variant. Yaw is degrees around `up`.
struct Placement {
    std::string id;
    std::string species; // Key returned by Vegetation::Species::path.
    uint32_t variant = 0;
    glm::dvec3 position{0.0};
    float yawDegrees = 0.0f;
    float scale = 1.0f;
    glm::vec4 tint{1.0f, 1.0f, 1.0f, 1.0f}; // rgb multiplies material/vertex color.
    std::string owner; // Empty for manual placements; scatter recipe ID for generated placements.
    float windPhase = 0.0f; // Additive phase offset in radians; renderer also uses a stable ID-derived phase.
    glm::vec3 up{0.0f, 0.0f, 1.0f}; // Local +Z axis in world space; default preserves legacy Z-up behavior.
    uint64_t planetId = 0;  // Stable planet identity for planetary placements; 0 for legacy placements.
    uint64_t regionId = 0;  // Stable region/cell identity for streaming invalidation; 0 for legacy placements.
};

// Shared placement basis used by bounds and renderer instance construction.
// Maps local +Z to placement.up and rotates the tangent basis by yaw around up.
glm::dmat3 PlacementOrientationBasis(const Placement& placement);
glm::dmat4 PlacementModelMatrix(const Placement& placement, glm::dvec3 cameraWorldPosition);

struct ScatterSurfaceFilter {
    bool enabled = false;
    // Stable landscape layer names (for example "grass", "dirt", "base"). Empty lists
    // impose no constraint on that side.
    std::vector<std::string> allowedLayers;
    std::vector<std::string> excludedLayers;
    // Allowed total weight must reach this threshold; excluded total weight must not exceed
    // `excludedThreshold`. Both are expressed in the landscape renderer's normalized weights.
    double minAllowedWeight = 0.5;
    double excludedThreshold = 0.05;
    // 0 = uniform recipe density, 1 = density scales linearly with allowed layer weight.
    double densityFromWeight = 0.0;
    // Reject candidates within this distance of a disallowed / invalid surface boundary.
    double edgeClearance = 0.0;
};

struct ScatterExclusion {
    enum class Shape { Circle, Polygon };
    Shape shape = Shape::Circle;
    glm::dvec2 center{0.0}; // Circle center in world XY.
    double radius = 1.0;
    double margin = 0.0;
    std::vector<glm::dvec2> points; // Closed polygon in world XY.
};

struct ScatterRecipe {
    std::string id;
    std::string species; // Key returned by Vegetation::Species::path.
    uint64_t seed = 0;
    double densityPerHectare = 40.0;
    double cellSize = 64.0;
    double minSpacing = 3.0;
    double maxSlopeDegrees = 30.0;
    double minHeight = -1.0e9;
    double maxHeight = 1.0e9;
    double roadShoulder = 2.0;
    double roadSafetySetback = 1.0;
    double treeRadius = 0.75;
    // Optional road-edge distance band in meters from the paved edge. Max <= 0 means no upper bound.
    double minRoadEdgeDistance = 0.0;
    double maxRoadEdgeDistance = 0.0;
    // Optional deterministic low-frequency density modulation (0 = uniform recipe density).
    double densityVariation = 0.0;
    double clusterScale = 96.0;
    double scaleMin = 0.85;
    double scaleMax = 1.15;
    bool includeRoadBarriers = true;
    bool enabled = true;
    std::vector<ScatterExclusion> exclusions;
    // Optional landscape material filter. Disabled recipes preserve legacy scatter output.
    ScatterSurfaceFilter surface;
};

struct ScatterStats {
    uint32_t cellsConsidered = 0;
    uint32_t cellsRebuilt = 0;
    uint32_t candidates = 0;
    uint32_t placed = 0;
    uint32_t rejectedTerrain = 0;
    uint32_t rejectedHeight = 0;
    uint32_t rejectedSlope = 0;
    uint32_t rejectedRoad = 0;
    uint32_t rejectedExclusion = 0;
    uint32_t rejectedSpacing = 0;
    uint32_t rejectedSurface = 0;
    uint32_t rejectedSurfaceMissing = 0;
    uint32_t rejectedSurfaceEdge = 0;
    uint32_t rejectedSurfaceDensity = 0;
    uint32_t skippedDisabled = 0;
};

bool ValidateScatterRecipe(const ScatterRecipe& recipe, std::string* error = nullptr);

enum class SurfaceEligibility { Allowed, Disallowed, MissingData };
struct SurfaceFilterResult {
    SurfaceEligibility state = SurfaceEligibility::Allowed;
    float allowedWeight = 1.0f;
    float excludedWeight = 0.0f;
    SurfaceLayerId missingLayer = 0;
};

// Evaluates a scatter surface filter against one sampled surface. Disabled filters always
// allow. Enabled filters reject invalid samples and layers absent from the surface.
SurfaceFilterResult EvaluateScatterSurfaceFilter(const ScatterSurfaceFilter& filter,
                                                 const SurfaceSample& sample);

// Planes are normalized; inside is dot(normal, point) + w >= 0.
struct Frustum {
    std::array<glm::dvec4, 6> planes{};

    // Matches the native renderer's reversed-Z, zero-to-one clip volume.
    static Frustum FromViewProjection(const glm::dmat4& worldViewProjection);
    bool ContainsPoint(const glm::dvec3& point) const;
    bool IntersectsAabb(const glm::dvec3& min, const glm::dvec3& max) const;
};

struct SelectionView {
    glm::dvec3 cameraPosition{0.0};
    Frustum frustum;
    // Separate shadow frusta keep offscreen casters out of the color list.
    std::array<Frustum, MaxGroveShadowFrusta> shadowFrusta{};
    uint32_t shadowFrustumCount = 0;
};

struct CullSettings {
    // Ascending boundaries between successive authored LOD tiers in meters.
    std::vector<double> lodDistances{35.0, 90.0};
    double maxDistance = 500.0;
    double shadowDistance = 120.0;
    double hysteresisMeters = 1.5;
    uint32_t maxVisibleInstances = 8192;
    uint32_t maxShadowInstances = 8192;
    // Optional per-region (Placement::regionId != 0) budgets. Zero preserves
    // the legacy global-only budget behavior.
    uint32_t maxVisibleInstancesPerRegion = 0;
    uint32_t maxShadowInstancesPerRegion = 0;
    bool castShadows = true;
    // Total width in meters of the dither crossfade band centered on each LOD boundary.
    // Zero keeps the Phase 2 hard tier switch.
    double crossfadeMeters = 0.0;
    // Native Vulkan compute culling compacts uploaded batches into indirect draws.
    bool gpuCulling = true;
    // Phase 11G opt-in Hi-Z occlusion culling for GPU-driven resident selection.
    bool hiZOcclusion = false;
    // Optional screen-space LOD scaling: larger/taller trees retain near tiers longer.
    bool screenSpaceLod = false;
    double screenSpaceReferenceHeight = 5.0;
    // Hysteresis around the geometric-to-impostor distance switch.
    double impostorHysteresisMeters = 2.0;
};

struct WindSettings {
    bool enabled = true;
    // World XY wind direction. Normalized by the shader.
    glm::vec2 direction{1.0f, 0.0f};
    // Bend angles in radians at wind weight 1 (steady + gust).
    float strength = 0.08f;
    float gustStrength = 0.05f;
    float frequency = 0.45f;        // Wind/gust cycles per second.
    float flutterFrequency = 2.5f;  // Foliage flutter cycles per second.
    float flutterAmplitude = 0.06f; // Local-space flutter amplitude in meters at weight 1.
    bool operator==(const WindSettings& other) const {
        return enabled == other.enabled && direction == other.direction &&
            strength == other.strength && gustStrength == other.gustStrength &&
            frequency == other.frequency && flutterFrequency == other.flutterFrequency &&
            flutterAmplitude == other.flutterAmplitude;
    }
    bool operator!=(const WindSettings& other) const { return !(*this == other); }
};
bool ValidateWindSettings(const WindSettings& wind, std::string* error = nullptr);

struct StreamingSettings {
    bool enabled = false;
    // Prepare scatter cell candidates/accepted lists on a worker thread and publish on a later frame.
    bool async = false;
    double loadRadius = 250.0;
    double unloadRadius = 300.0;
    // Lookahead time used with camera velocity to load cells ahead of fast-moving cameras.
    double predictiveSeconds = 1.0;
    uint32_t maxResidentCells = 64;
    uint32_t maxResidentInstances = 32768;
};

struct StreamingStats {
    bool enabled = false;
    bool async = false;
    uint32_t residentCells = 0;
    uint32_t loadedThisUpdate = 0;
    uint32_t unloadedThisUpdate = 0;
    uint32_t pendingDirtyCells = 0;
    uint32_t residentInstances = 0;
    uint32_t skippedBudget = 0;
    uint32_t pendingJobs = 0;
    uint64_t updateSerial = 0;
    double lastUpdateMs = 0.0;
};

struct GpuResidentSettings {
    // Opt-in first production slice. The legacy per-frame upload path remains
    // available as the reference renderer when disabled.
    bool enabled = false;
    uint32_t maxResidentInstances = 65536;
    // Logical budget for resident instance records. The renderer also caps the
    // backing allocation at Grove::MaxGroveInstances records.
    uint64_t maxResidentBytes = 8ULL * 1024ULL * 1024ULL;
    // Optional per-region resident cap used by GPU-driven eligibility before
    // output capacity is reserved. Zero preserves the legacy behavior.
    uint32_t maxResidentInstancesPerRegion = 0;
    // Phase 11F opt-in GPU visibility/LOD selection. Resident placements are
    // classified and visibly compacted by compute; CPU selection remains the
    // fallback for scenes that exceed resident capacity/budgets or use impostors.
    bool gpuDrivenSelection = false;
};

struct VegetationSettings {
    bool enabled = true;
    double cellSize = 64.0;
    CullSettings cull;
    bool enableCollision = true;
    double impostorDistance = 0.0;
    StreamingSettings streaming;
    WindSettings wind;
    GpuResidentSettings gpuResident;
};

struct InstanceRef {
    uint32_t placement = 0;
    uint32_t species = 0;
    uint32_t variant = 0;
    uint32_t lod = 0;
    uint32_t lodNext = 0;       // Crossfade partner tier when lodBlend > 0.
    float lodBlend = 0.0f;      // Higher-tier weight in (0, 1), or zero for a single tier.
    bool impostor = false;      // Far atlas billboard; shadow policy is shadowless.
};

struct CullStats {
    uint32_t placements = 0;
    uint32_t cellsTotal = 0;
    uint32_t cellsTested = 0;
    uint32_t cellsCulledFrustum = 0;
    uint32_t cellsCulledDistance = 0;
    uint32_t candidates = 0;
    uint32_t culledFrustum = 0;
    uint32_t culledDistance = 0;
    uint32_t culledShadow = 0;
    uint32_t visibleBeforeBudget = 0;
    uint32_t shadowBeforeBudget = 0;
    uint32_t droppedVisible = 0;
    uint32_t droppedShadow = 0;
    uint32_t visible = 0;
    uint32_t shadow = 0;
    std::array<uint32_t, MaxTreeLods> visibleLods{};
    std::array<uint32_t, MaxTreeLods> shadowLods{};
    uint32_t visibleCrossfade = 0;
    uint32_t shadowCrossfade = 0;
    uint32_t visibleImpostors = 0;
    uint32_t regions = 0;
    uint32_t regionBudgetDroppedVisible = 0;
    uint32_t regionBudgetDroppedShadow = 0;
    uint32_t regionBudgetDroppedResident = 0;
};

struct Selection {
    std::vector<InstanceRef> visible;
    std::vector<InstanceRef> shadow;
    CullStats stats;
};

// Per-view hysteresis state. Reset automatically when the vegetation revision changes.
struct CullState {
    uint64_t revision = 0;
    std::vector<int8_t> lastLod;
    std::vector<int8_t> lastImpostor;
};

struct WorldBounds {
    glm::dvec3 min{0.0};
    glm::dvec3 max{0.0};
};

// Renderer-owned root correction for a placement whose canonical position may be
// displaced from the currently submitted terrain (for example, coarse planet chunks).
struct PlacementRenderOverride {
    glm::dvec3 position{0.0};
    WorldBounds bounds;
    bool drawable = true;
};

struct RenderStats {
    bool enabled = false;
    uint32_t speciesCount = 0;
    uint32_t planetTerrainProjected = 0;
    uint32_t planetTerrainDeferred = 0;
    uint32_t materialCount = 0;
    CullStats culling;
    uint32_t visibleInstances = 0;
    uint32_t shadowInstances = 0;
    uint32_t visibleDraws = 0;
    uint32_t shadowDraws = 0;
    uint32_t uploadedVisibleBytes = 0;
    uint32_t uploadedShadowBytes = 0;
    bool materialOverflow = false;
    bool windEnabled = false;
    uint32_t visibleCrossfade = 0;
    uint32_t shadowCrossfade = 0;
    uint32_t impostorInstances = 0;
    uint32_t impostorDraws = 0;
    uint32_t uploadedImpostorBytes = 0;
    bool gpuCulling = false;
    bool gpuCullFallback = false;
    uint32_t gpuCullDispatches = 0;
    uint32_t gpuCullFinalizeDispatches = 0;
    uint32_t gpuCullDraws = 0;
    double lastSelectionMs = 0.0;
    double lastPreparationMs = 0.0;
    bool gpuResident = false;
    bool gpuResidentFallback = false;
    bool gpuDrivenSelection = false;
    bool gpuDrivenFallback = false;
    bool hiZOcclusion = false;
    bool hiZOcclusionFallback = false;
    uint32_t hiZPyramidLevels = 0;
    uint32_t hiZBuildDispatches = 0;
    // Candidate-batch rejections from the previous completed frame (no synchronous
    // readback). A crossfading instance can be tested against two LOD batches.
    uint32_t hiZCulledCandidates = 0;
    uint32_t gpuDrivenCandidates = 0;
    uint32_t gpuDrivenBatches = 0;
    uint32_t uploadedGpuBatchParamsBytes = 0;
    uint32_t residentInstances = 0;
    uint32_t residentCapacity = 0;
    uint32_t residentOverflow = 0;
    uint32_t residentEvictions = 0;
    uint32_t residentPendingRetirees = 0;
    uint32_t residentUploadRanges = 0;
    uint32_t uploadedResidentBytes = 0;
    uint32_t uploadedSelectionBytes = 0;
    uint64_t residentBytes = 0;
    uint64_t residentBackingBytes = 0;
    uint64_t residentStagingBytes = 0;
    uint64_t residentSelectionBytes = 0;
    uint64_t residentMetadataBytes = 0;
    uint64_t residentBatchParamBytes = 0;
    bool gpuTimingAvailable = false;
    double gpuUploadMs = 0.0;
    double gpuShadowCullMs = 0.0;
    double gpuShadowFinalizeMs = 0.0;
    double gpuShadowRenderMs = 0.0;
    double gpuColorCullMs = 0.0;
    double gpuColorFinalizeMs = 0.0;
    double gpuColorRenderMs = 0.0;
    double gpuOpaqueMs = 0.0;
    double gpuHiZBuildMs = 0.0;
    double gpuFrameMs = 0.0;
    double gpuImpostorMs = 0.0;
    double gpuTotalMs = 0.0;
    double completeFrameMs = 0.0;
};

// Content identity for prepared geometry; independent of scene entities and GPU handles.
uint64_t HashPreparedSpecies(const PreparedSpecies& species);

struct StreamingAsyncState;
class Vegetation {
public:
    ~Vegetation();
    // Internal scatter cache types are public so scene/authoring integrations can inspect dirty state.
    struct ScatterCellCache {
        bool dirty = true;
        bool resident = false;
        bool candidatesValid = false;
        bool acceptedValid = false;
        std::vector<Placement> candidates;
        std::vector<Placement> accepted;
    };
    struct ScatterLayerCache {
        bool initialized = false;
        std::map<std::pair<int32_t, int32_t>, ScatterCellCache> cells;
    };

    struct Species {
        std::string path;
        PreparedSpecies prepared;
        uint64_t contentHash = 0;
        std::optional<ImpostorMetadata> impostor;
        std::string impostorMetadataPath;
    };

    struct Cell {
        int32_t x = 0;
        int32_t y = 0;
        glm::dvec3 min{0.0};
        glm::dvec3 max{0.0};
        std::vector<uint32_t> placements;
    };

    VegetationSettings settings;

    // Load and prepare a .tree through the active VFS. Path is canonicalized.
    bool LoadSpecies(std::string_view projectPath, std::string* error = nullptr);
    bool AddSpecies(std::string path, PreparedSpecies prepared, std::string* error = nullptr);
    bool SetSpeciesImpostor(std::string_view speciesPath, std::string_view metadataPath,
                            std::string* error = nullptr);
    bool AddPlacement(Placement placement, std::string* error = nullptr);
    bool AddPlacements(std::vector<Placement> placements, std::string* error = nullptr);
    bool RemovePlacement(std::string_view id, std::string* error = nullptr);
    // Provider-owned generated placements (for example planetary scatter cells).
    // They are preserved across RebuildScatter, excluded from manual placement
    // serialization by their non-empty owner, and replaced atomically by id.
    bool ReplaceProviderPlacements(std::string_view providerId, std::vector<Placement> placements,
                                   std::string* error = nullptr);
    bool RemoveProviderPlacements(std::string_view providerId, std::string* error = nullptr);
    std::size_t ProviderPlacementCount(std::string_view providerId) const;
    bool UpdatePlacement(Placement placement, std::string* error = nullptr);
    bool RebuildCells(std::string* error = nullptr);
    bool SetWindSettings(WindSettings wind, std::string* error = nullptr);
    void Clear();

    bool AddScatterRecipe(ScatterRecipe recipe, std::string* error = nullptr);
    bool UpdateScatterRecipe(std::size_t index, ScatterRecipe recipe, std::string* error = nullptr);
    bool RemoveScatterRecipe(std::size_t index, std::string* error = nullptr);
    const std::vector<ScatterRecipe>& ScatterRecipes() const { return scatterRecipes_; }
    bool RebuildScatter(const Scene& scene, bool rebuildAll = false, ScatterStats* stats = nullptr,
                        std::string* error = nullptr);
    bool UpdateStreaming(const Scene& scene, glm::dvec3 cameraPosition, StreamingStats* stats = nullptr,
                         std::string* error = nullptr);
    bool UpdateStreaming(const Scene& scene, glm::dvec3 cameraPosition, glm::dvec3 cameraVelocity,
                         StreamingStats* stats = nullptr, std::string* error = nullptr);
    bool StreamingPending() const;
    const StreamingStats& LastStreamingStats() const { return lastStreamingStats_; }
    void MarkScatterDirtyBounds(glm::dvec2 min, glm::dvec2 max);
    void MarkScatterDirtyPoint(glm::dvec2 point, double radius);
    void MarkScatterRoadDirty(const std::vector<glm::dvec2>& centerline, bool closedLoop,
                              double halfWidth, double barrierOffset);
    bool HasDirtyScatter() const;
    const ScatterStats& LastScatterStats() const { return lastScatterStats_; }
    const std::map<std::string, ScatterLayerCache>& ScatterLayers() const { return scatterLayers_; }
    using ScatterCandidateMap = std::map<std::pair<std::string, std::pair<int32_t, int32_t>>,
        std::pair<std::vector<Placement>, ScatterStats>>;
    const Placement* FindPlacement(std::string_view id) const;

    bool CellsValid() const { return cellsValid_; }
    uint64_t Revision() const { return revision_; }
    const std::vector<Species>& SpeciesList() const { return species_; }
    const std::vector<Placement>& Placements() const { return placements_; }
    const std::vector<Cell>& Cells() const { return cells_; }
    const Species* FindSpecies(std::string_view path) const;
    std::size_t FindSpeciesIndex(std::string_view path) const;

    Selection Select(const SelectionView& view, CullState* state = nullptr) const;
    Selection Select(const SelectionView& view, const CullSettings& config, CullState* state = nullptr) const;
    Selection Select(const SelectionView& view, const CullSettings& config, CullState* state,
                     const std::vector<PlacementRenderOverride>& overrides) const;
    // Ensures placement bounds (including wind margin and updated cells) are current
    // for renderers that perform selection on the GPU without calling Select().
    bool PrepareSelectionData(std::string* error = nullptr) const;
    const std::vector<WorldBounds>& PlacementBounds() const { return placementBounds_; }

private:
    std::vector<Species> species_;
    std::vector<Placement> placements_;
    std::vector<Cell> cells_;
    std::vector<WorldBounds> placementBounds_;
    mutable std::vector<uint32_t> placementSpeciesCache_;
    mutable uint64_t placementSpeciesCacheRevision_ = 0;
    mutable std::size_t placementSpeciesCacheSpeciesCount_ = 0;
    WindSettings placementBoundsWind_{};
    std::vector<ScatterRecipe> scatterRecipes_;
    std::map<std::string, ScatterLayerCache> scatterLayers_;
    std::map<std::string, std::vector<Placement>> providerPlacements_;
    std::shared_ptr<StreamingAsyncState> asyncStreaming_;
    ScatterStats lastScatterStats_{};
    StreamingStats lastStreamingStats_{};
    glm::dvec3 streamingCamera_{0.0};
    glm::dvec3 streamingVelocity_{0.0};
    bool streamingCameraValid_ = false;
    bool streamingApplied_ = false;
    StreamingSettings appliedStreamingSettings_{};
    uint64_t streamingSerial_ = 0;
    bool cellsValid_ = false;
    uint64_t revision_ = 1;

    bool RebuildCellsInternal(std::string* error);
    bool ComputePlacementBounds(std::string* error) const;
    bool ValidateManualPlacementBase(const Placement& placement, std::string* error) const;
    bool ValidateManualPlacement(const Placement& placement, std::string_view ignoreId,
                                 std::string* error) const;
    void MarkScatterDirtyNear(glm::dvec2 point, double radius);
    Selection SelectResolved(const SelectionView& view, const CullSettings& config, CullState* state,
                             const std::vector<PlacementRenderOverride>* overrides) const;
    bool RebuildScatterInternal(const Scene& scene, bool rebuildAll, ScatterStats* outStats,
                                std::string* error, const ScatterCandidateMap* precomputed);
    void StopAsyncStreaming();
 };

} // namespace Crescendo::Grove

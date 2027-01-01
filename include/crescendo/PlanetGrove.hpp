#pragma once
#include <crescendo/GroveVegetation.hpp>
#include <crescendo/Planet.hpp>
#include <crescendo/PlanetBiome.hpp>
#include <crescendo/PlanetChunk.hpp>
#include <crescendo/PlanetStreaming.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Crescendo {

    // Selects the cube-sphere cell level whose patch arc stays near `cellSize`
    // for a planet-local scatter cell grid. Levels are clamped to [0, 20].
    int PlanetGroveScatterLevel(const PlanetDefinition& definition, double cellSize);

    // Maps a world position to its stable planet-local scatter cell key.
    // The returned key uses radialBand 0, a planet-local cube face, level/x/y
    // and a deterministic PlanetChunkKey::Hash() region identity.
    bool PlanetGroveCellForWorld(const PlanetDefinition& definition,
                                 const PlanetReferenceFrame& frame,
                                 double cellSize,
                                 glm::dvec3 worldPosition,
                                 PlanetChunkKey& out);

    // Projects a world-space wind direction into the surface tangent plane at
    // `up`. Returns a normalized tangent direction, or zero when the wind is
    // degenerate or parallel to the surface normal. Invalid/near-zero `up`
    // falls back to legacy Z-up so callers match Grove renderer semantics.
    glm::vec3 PlanetGroveTangentWind(const glm::vec3& up,
                                     const glm::vec3& worldWindDirection);

    struct PlanetGrovePresetWeight {
        std::string species;
        double weight = 1.0;
        // Resolved from the prepared Grove species at runtime; not serialized.
        std::size_t variants = 1;

        bool operator==(const PlanetGrovePresetWeight& other) const {
            return species == other.species && weight == other.weight && variants == other.variants;
        }
    };

    struct PlanetGrovePlacementSettings {
        static constexpr std::size_t MaxPresets = 16;
        std::vector<PlanetGrovePresetWeight> presets;
        double normalAlignment = 0.0;
        bool randomYaw = true;

        bool operator==(const PlanetGrovePlacementSettings& other) const {
            return presets == other.presets && normalAlignment == other.normalAlignment &&
                randomYaw == other.randomYaw;
        }
    };

    bool ValidatePlanetGrovePlacementSettings(const PlanetGrovePlacementSettings& settings,
                                             std::string* error = nullptr);

    // Generates deterministic Grove placements for one planet scatter cell.
    // Surface layers come from PlanetBiomeSurfaceSampler, placements carry
    // world-space tangent `up`, `planetId`/`regionId`, and the recipe surface
    // filter is evaluated through the unchanged Grove filter contract.
    // World-XY road/exclusion fields are not applicable and must be empty.
    std::vector<Grove::Placement> GeneratePlanetGroveCell(
        const PlanetDefinition& definition,
        const PlanetReferenceFrame& frame,
        const Grove::ScatterRecipe& recipe,
        std::size_t variantCount,
        const PlanetChunkKey& cell,
        Grove::ScatterStats* stats = nullptr,
        std::string* error = nullptr,
        const PlanetGrovePlacementSettings& placementSettings = {});

    struct PlanetGroveCellOrder {
        bool operator()(const PlanetChunkKey& a, const PlanetChunkKey& b) const;
    };

    struct PlanetGroveScatterStreamingSettings {
        double loadRadius = 512.0;
        double unloadRadius = 640.0;
        uint32_t maxResidentCells = 16;
        uint32_t maxResidentInstances = 2048;
        // Opt-in bounded async cell generation. Disabled keeps the synchronous
        // Phase 13C behavior. Worker count is clamped to [1, 4].
        bool async = false;
        int workerThreads = 1;
        int maxPendingJobs = 8;
        // When set before Update, coordinator-created streamers gate cells by
        // terrain surface-chunk residency (Phase 13F bridge).
        bool requireResidentTerrain = false;
        PlanetGrovePlacementSettings placement;
    };

    struct PlanetGroveScatterStreamingStats {
        bool async = false;
        uint32_t residentCells = 0;
        uint32_t loadedCells = 0;
        uint32_t unloadedCells = 0;
        uint32_t generatedCells = 0;
        uint32_t skippedCells = 0;
        uint32_t placements = 0;
        uint32_t pendingJobs = 0;
        uint64_t discardedStaleResults = 0;
        uint64_t cancelledJobs = 0;
        uint64_t serial = 0;
        bool terrainGating = false;
        uint32_t terrainResidentChunks = 0;
        uint64_t terrainEvictedCells = 0;
        uint64_t terrainIgnoredEvents = 0;
    };

    // Streams deterministic planet-local scatter cells around a camera and
    // exposes them as provider-owned Grove placements. SyncToVegetation()
    // atomically updates a Vegetation provider so manual placements, terrain
    // scatter and planet cells coexist without changing Grove's recipe cache.
    class PlanetGroveScatterStreamer {
    public:
        PlanetGroveScatterStreamer(const PlanetDefinition& definition,
                                   const PlanetReferenceFrame& frame,
                                   const Grove::ScatterRecipe& recipe,
                                   std::size_t variantCount,
                                   const PlanetGroveScatterStreamingSettings& settings = {});
        ~PlanetGroveScatterStreamer();
        PlanetGroveScatterStreamer(const PlanetGroveScatterStreamer&) = delete;
        PlanetGroveScatterStreamer& operator=(const PlanetGroveScatterStreamer&) = delete;

        void SetReferenceFrame(const PlanetReferenceFrame& frame);
        void SetRecipe(const Grove::ScatterRecipe& recipe, std::size_t variantCount);
        void SetStreamingSettings(const PlanetGroveScatterStreamingSettings& settings);
        // Optional terrain surface-chunk residency gate. Disabled by default.
        // When enabled, only cells whose face/UV center is covered by a
        // resident radial-band-0 terrain chunk can be loaded or retained.
        void SetTerrainResidencyGating(bool enabled);
        bool TerrainResidencyGatingEnabled() const { return terrainGating_; }
        // Applies PlanetChunkStreamer residency notifications. Events from an
        // older streamRevision or chunkRevision are ignored; a newer stream
        // revision replaces the tracked terrain set before applying the event.
        void ApplyTerrainResidencyEvent(const PlanetChunkResidencyEvent& event);
        // Replaces the tracked surface terrain set, for priming from
        // PlanetChunkStreamer::ResidentKeys()/Stats().revision.
        void ReplaceTerrainResidency(const std::vector<PlanetChunkKey>& keys,
                                     uint64_t streamRevision);
        uint32_t ResidentTerrainChunks() const {
            return static_cast<uint32_t>(terrainResident_.size());
        }
        bool Update(glm::dvec3 cameraWorldPosition, std::string* error = nullptr);
        void Invalidate();
        void Clear();
        void Shutdown();
        bool Pending() const;
        bool SyncToVegetation(Grove::Vegetation& vegetation, std::string* error = nullptr) const;
        const std::string& ProviderId() const { return providerId_; }
        void SetProviderId(std::string providerId);

        const std::vector<Grove::Placement>& Placements() const { return placements_; }
        const std::vector<PlanetChunkKey>& ResidentCells() const { return residentCells_; }
        const PlanetGroveScatterStreamingStats& Stats() const { return stats_; }
        uint64_t PlacementsSignature() const { return placementsSignature_; }

    private:
        struct AsyncState;
        void EnsureWorkers();
        void StopWorkers();
        bool TerrainCoversCell(const PlanetChunkKey& cell) const;
        void PruneTerrainResidency();
        bool shutdown_ = false;
        uint64_t epoch_ = 0;
        bool terrainGating_ = false;
        uint64_t terrainStreamRevision_ = 0;
        std::map<PlanetChunkKey, uint64_t, PlanetGroveCellOrder> terrainResident_;
        std::unique_ptr<AsyncState> async_;
        PlanetDefinition definition_;
        PlanetReferenceFrame frame_;
        Grove::ScatterRecipe recipe_;
        std::string providerId_;
        std::size_t variantCount_ = 0;
        PlanetGroveScatterStreamingSettings settings_;
        std::map<PlanetChunkKey, std::vector<Grove::Placement>, PlanetGroveCellOrder> cells_;
        std::vector<PlanetChunkKey> residentCells_;
        std::vector<Grove::Placement> placements_;
        uint64_t placementsSignature_ = 0;
        PlanetGroveScatterStreamingStats stats_;
    };

    // Stable provider id for one planet + scatter recipe pair. The result is
    // deterministic and bounded to Grove's 1-64 character provider-id limit.
    std::string PlanetGroveProviderId(PlanetId planetId, std::string_view recipeId);

    // Engine-owned coordinator for multiple planetary Grove scatter streamers.
    // Each planet owns one provider id, so streamed placements coexist in one
    // Grove::Vegetation without overwriting another planet's provider bucket.
    class PlanetGroveScatterCoordinator {
    public:
        PlanetGroveScatterCoordinator();
        ~PlanetGroveScatterCoordinator();
        PlanetGroveScatterCoordinator(const PlanetGroveScatterCoordinator&) = delete;
        PlanetGroveScatterCoordinator& operator=(const PlanetGroveScatterCoordinator&) = delete;

        bool AddPlanet(const PlanetDefinition& definition,
                       const PlanetReferenceFrame& frame,
                       const Grove::ScatterRecipe& recipe,
                       std::size_t variantCount,
                       const PlanetGroveScatterStreamingSettings& settings = {},
                       std::string* error = nullptr);
        // Adds or replaces one recipe layer on a planet. Multiple recipe layers
        // may coexist per planet, each owning its deterministic provider id.
        bool AddPlanetLayer(const PlanetDefinition& definition,
                            const PlanetReferenceFrame& frame,
                            const Grove::ScatterRecipe& recipe,
                            std::size_t variantCount,
                            const PlanetGroveScatterStreamingSettings& settings = {},
                            std::string* error = nullptr);
        bool RemovePlanet(PlanetId planetId, Grove::Vegetation* vegetation = nullptr,
                          std::string* error = nullptr);
        bool RemovePlanetLayer(PlanetId planetId, std::string_view recipeId,
                               Grove::Vegetation* vegetation = nullptr,
                               std::string* error = nullptr);
        bool Update(glm::dvec3 cameraWorldPosition, std::string* error = nullptr);
        void ApplyTerrainResidencyEvent(const PlanetChunkResidencyEvent& event);
        void ReplaceTerrainResidency(PlanetId planetId,
                                     const std::vector<PlanetChunkKey>& keys,
                                     uint64_t streamRevision);
        bool SyncToVegetation(Grove::Vegetation& vegetation, std::string* error = nullptr) const;
        void Invalidate();
        void Clear();
        void Shutdown();
        bool Pending() const;
        std::size_t PlanetCount() const { return planets_.size(); }
        bool HasPlanet(PlanetId planetId) const;
        bool HasPlanetLayer(PlanetId planetId, std::string_view recipeId) const;
        std::size_t PlanetLayerCount() const;
        const PlanetGroveScatterStreamer* FindPlanet(PlanetId planetId) const;
        const PlanetGroveScatterStreamer* FindPlanetLayer(PlanetId planetId,
                                                          std::string_view recipeId) const;
        std::string ProviderIdForPlanet(PlanetId planetId) const;

    private:
        struct LayerEntry {
            std::string providerId;
            std::unique_ptr<PlanetGroveScatterStreamer> streamer;
            mutable uint64_t syncedSignature = 0;
            mutable bool synced = false;
        };
        struct PlanetEntry {
            std::map<std::string, LayerEntry> layers;
        };
        bool InsertPlanetLayer(const PlanetDefinition& definition,
                               const PlanetReferenceFrame& frame,
                               const Grove::ScatterRecipe& recipe,
                               std::size_t variantCount,
                               const PlanetGroveScatterStreamingSettings& settings,
                               std::string* error);
        std::map<PlanetId, PlanetEntry> planets_;
    };

} // namespace Crescendo

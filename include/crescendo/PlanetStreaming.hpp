#pragma once
#include <crescendo/PlanetChunk.hpp>
#include <crescendo/Vertex.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace Crescendo {

    class IRenderer;

    // Render-thread ownership boundary for generated planet chunk meshes.
    // AcquireChunk/ReleaseChunk are called only from PlanetChunkStreamer::Update
    // or Shutdown on the thread that owns the renderer/GPU resource store.
    class PlanetChunkSink {
    public:
        virtual ~PlanetChunkSink() = default;
        virtual uint64_t AcquireChunk(const PlanetChunkKey& key, uint64_t revision,
                                      std::vector<Vertex>&& vertices,
                                      std::vector<uint32_t>&& indices) = 0;
        virtual void ReleaseChunk(uint64_t handle) = 0;
        // Publish draw eligibility on the render thread, independently of handle lifetime.
        virtual void SetChunkDrawn(uint64_t, bool) {}
    };

    // Optional collision-data ownership boundary. Called alongside the render
    // sink on the render/main thread with the same generated chunk mesh before
    // vertex ownership is moved into the renderer sink. A zero return value
    // means collision creation failed/skipped and does not block rendering.
    class PlanetChunkCollisionSink {
    public:
        virtual ~PlanetChunkCollisionSink() = default;
        virtual uint64_t AcquireChunk(const PlanetChunkKey& key, uint64_t revision,
                                      const std::vector<Vertex>& vertices,
                                      const std::vector<uint32_t>& indices) = 0;
        virtual void ReleaseChunk(uint64_t handle) = 0;
        virtual std::size_t ColliderCount() const { return 0; }
        virtual void SetReferenceFrame(const PlanetReferenceFrame& frame) { (void)frame; }
    };

    using PlanetCollisionSinkFactory =
        std::function<std::unique_ptr<PlanetChunkCollisionSink>(
            const PlanetDefinition&, const PlanetReferenceFrame&)>;

    enum class PlanetChunkResidencyChange : uint8_t {
        Loaded = 0,
        Evicted = 1
    };

    // Stable region/chunk identity + revision notification for consumers such
    // as surface scatter/vegetation caches. Callbacks run on the thread that
    // calls Update/Invalidate/SetSink/SetCollisionSink/Shutdown, outside the
    // streamer's internal lock.
    struct PlanetChunkResidencyEvent {
        PlanetChunkKey key;
        uint64_t streamRevision = 0;
        uint64_t chunkRevision = 0;
        uint64_t handle = 0;
        PlanetChunkResidencyChange change = PlanetChunkResidencyChange::Loaded;
    };
    using PlanetChunkResidencyCallback = std::function<void(const PlanetChunkResidencyEvent&)>;

    // Adapter over the additive IRenderer planet-chunk residency hooks. This
    // uses the renderer's procedural GPU storage until Phase 12F's chunk
    // renderer consumes it directly.
    class RendererPlanetChunkSink final : public PlanetChunkSink {
    public:
        explicit RendererPlanetChunkSink(IRenderer& renderer);
        ~RendererPlanetChunkSink() override;
        uint64_t AcquireChunk(const PlanetChunkKey& key, uint64_t revision,
                              std::vector<Vertex>&& vertices,
                              std::vector<uint32_t>&& indices) override;
        void ReleaseChunk(uint64_t handle) override;
        void SetChunkDrawn(uint64_t handle, bool drawn) override;

    private:
        IRenderer* renderer_ = nullptr;
    };

    struct PlanetStreamingSettings {
        bool enabled = true;
        // Opt-in Jolt mesh colliders owned by streamed planet chunks.
        bool generateCollision = false;
        // Planet-owned bounded worker pool. No global/general job system is
        // used; workers only read immutable definitions and generate meshes.
        int workerThreads = 2;
        // Bound on queued + active + completed-but-not-consumed jobs.
        int maxPendingJobs = 8;
        int cellsPerChunk = 6;
        // Steady-state limits. In-flight replacement chunks may temporarily coexist
        // with the drawn coverage, bounded by the current target and per-mesh limits.
        int maxResidentChunks = 64;
        uint64_t maxResidentBytes = 64ULL * 1024ULL * 1024ULL;
        uint64_t maxReadyBytes = 32ULL * 1024ULL * 1024ULL;
        int maxUploadsPerUpdate = 2;
        uint64_t maxUploadBytesPerUpdate = 4ULL * 1024ULL * 1024ULL;
        // Legacy serialized option. Atomic draw coverage always retains the fallback.
        bool parentRetention = true;
        int retirementDelayFrames = 1;
        // Camera jumps larger than this fraction of the planet radius are
        // treated as teleports: selection hysteresis is reset and queued work
        // outside the new target is cancelled immediately.
        float teleportDistance = 0.25f;
    };

    struct PlanetStreamingStats {
        uint64_t revision = 0;
        uint32_t frame = 0;
        bool enabled = false;
        uint32_t collisionChunks = 0;
        uint32_t queuedJobs = 0;
        uint32_t activeJobs = 0;
        uint32_t completedJobs = 0;
        uint32_t pendingJobs = 0;
        uint32_t readyChunks = 0;
        uint32_t residentChunks = 0;
        uint64_t readyBytes = 0;
        uint64_t residentBytes = 0;
        uint64_t generatedChunks = 0;
        uint64_t uploadedChunks = 0;
        uint64_t evictedChunks = 0;
        uint64_t cancelledJobs = 0;
        uint64_t discardedStaleResults = 0;
        uint64_t discardedBudgetResults = 0;
        uint64_t deferredRetirements = 0;
        uint64_t uploadBytes = 0;
        uint64_t generationMicrosTotal = 0;
        uint64_t maxGenerationMicros = 0;
        uint64_t peakPendingJobs = 0;
        uint64_t peakResidentBytes = 0;
        uint64_t updateUploads = 0;
        uint64_t updateBytes = 0;
        uint64_t teleportEvents = 0;
    };

    // Bounded asynchronous planet chunk generation, streaming and render-thread
    // residency controller. The streamer is owned by the render/main thread;
    // only its worker pool and generation results are asynchronous.
    class PlanetChunkStreamer {
    public:
        PlanetChunkStreamer(const PlanetDefinition& definition,
                            const PlanetChunkHierarchySettings& hierarchySettings,
                            const PlanetChunkSelectionSettings& selectionSettings,
                            const PlanetStreamingSettings& streamingSettings,
                            PlanetChunkSink* sink = nullptr,
                            PlanetChunkCollisionSink* collisionSink = nullptr);
        ~PlanetChunkStreamer();

        PlanetChunkStreamer(const PlanetChunkStreamer&) = delete;
        PlanetChunkStreamer& operator=(const PlanetChunkStreamer&) = delete;

        void SetSink(PlanetChunkSink* sink);
        // Swaps the optional collision sink and releases all current residency
        // through both sinks so chunks are re-uploaded with the new ownership.
        void SetCollisionSink(PlanetChunkCollisionSink* collisionSink);
        // Installs a callback for chunk residency changes. Existing resident
        // chunks are not replayed; query ResidentKeys() for the initial set.
        void SetResidencyCallback(PlanetChunkResidencyCallback callback);
        void SetDefinition(const PlanetDefinition& definition);
        void SetSelectionSettings(const PlanetChunkSelectionSettings& selectionSettings);
        void SetStreamingSettings(const PlanetStreamingSettings& streamingSettings);

        // Increments the generation epoch/revision, cancels queued jobs,
        // rejects in-flight stale results and retires resident handles.
        void Invalidate();

        // Render/main-thread update. Non-blocking with respect to workers:
        // consumes ready results, enforces upload/memory budgets and schedules
        // bounded jobs for the current camera selection.
        bool Update(const glm::dvec3& cameraLocalPosition);

        // Stops/joins workers and releases every resident handle. Idempotent.
        void Shutdown();

        bool Pending() const;
        PlanetStreamingStats Stats() const;
        std::vector<PlanetChunkKey> ResidentKeys() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace Crescendo

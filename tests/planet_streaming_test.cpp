#include <crescendo/PlanetChunk.hpp>
#include <crescendo/PlanetStreaming.hpp>
#include "modules/voxel/PlanetMeshExtractor.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

using namespace Crescendo;
using namespace Crescendo::Voxel;

namespace {
void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

uint64_t MixHash(uint64_t hash, uint64_t value) {
    hash ^= value;
    hash *= 1099511628211ull;
    return hash;
}

uint64_t HashFloat(uint64_t hash, float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return MixHash(hash, bits);
}

uint64_t HashMesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) {
    uint64_t hash = 1469598103934665603ull;
    hash = MixHash(hash, vertices.size());
    for (const Vertex& vertex : vertices) {
        hash = HashFloat(hash, vertex.pos.x);
        hash = HashFloat(hash, vertex.pos.y);
        hash = HashFloat(hash, vertex.pos.z);
        hash = HashFloat(hash, vertex.normal.x);
        hash = HashFloat(hash, vertex.normal.y);
        hash = HashFloat(hash, vertex.normal.z);
    }
    hash = MixHash(hash, indices.size());
    for (uint32_t index : indices) hash = MixHash(hash, index);
    return hash;
}

struct TestKeyLess {
    bool operator()(const PlanetChunkKey& a, const PlanetChunkKey& b) const {
        return std::tie(a.planetId, a.face, a.radialBand, a.level, a.y, a.x) <
               std::tie(b.planetId, b.face, b.radialBand, b.level, b.y, b.x);
    }
};

class FakePlanetChunkSink final : public PlanetChunkSink {
public:
    struct Entry {
        uint64_t handle = 0;
        uint64_t revision = 0;
        uint64_t hash = 0;
        uint64_t bytes = 0;
        uint32_t triangles = 0;
    };

    uint64_t AcquireChunk(const PlanetChunkKey& key, uint64_t revision,
                          std::vector<Vertex>&& vertices, std::vector<uint32_t>&& indices) override {
        std::lock_guard<std::mutex> lock(mutex_);
        Entry entry;
        entry.handle = nextHandle_++;
        entry.revision = revision;
        entry.hash = HashMesh(vertices, indices);
        entry.bytes = static_cast<uint64_t>(vertices.size()) * sizeof(Vertex) +
            static_cast<uint64_t>(indices.size()) * sizeof(uint32_t);
        entry.triangles = static_cast<uint32_t>(indices.size() / 3);
        entries_[key] = entry;
        active_.insert(entry.handle);
        ++acquired_;
        return entry.handle;
    }

    void ReleaseChunk(uint64_t handle) override {
        if (handle == 0) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if (active_.erase(handle) == 0) ++doubleReleases_;
        ++released_;
    }

    bool Has(const PlanetChunkKey& key) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return entries_.find(key) != entries_.end();
    }

    Entry Get(const PlanetChunkKey& key) const {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = entries_.find(key);
        if (it == entries_.end()) throw std::runtime_error("sink has no chunk entry");
        return it->second;
    }

    size_t ActiveHandles() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return active_.size();
    }

    size_t EntryCount() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return entries_.size();
    }

    uint64_t DoubleReleases() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return doubleReleases_;
    }

private:
    mutable std::mutex mutex_;
    std::map<PlanetChunkKey, Entry, TestKeyLess> entries_;
    std::set<uint64_t> active_;
    uint64_t nextHandle_ = 1;
    uint64_t acquired_ = 0;
    uint64_t released_ = 0;
    uint64_t doubleReleases_ = 0;
};

PlanetDefinition TestDefinition() {
    PlanetDefinition definition;
    definition.id = PlanetAllocateId();
    definition.seed = 42;
    definition.radius = 1000.0f;
    definition.amplitude = 100.0f;
    definition.frequency = 0.08f;
    definition.octaves = 3;
    return definition;
}

PlanetChunkHierarchySettings TestHierarchySettings() {
    PlanetChunkHierarchySettings settings;
    settings.cellsPerChunk = 4;
    settings.maxLevel = 2;
    settings.radialBandCount = 1;
    return settings;
}

PlanetChunkSelectionSettings TestSelection(const glm::dvec3& camera, int maxChunks = 12) {
    PlanetChunkSelectionSettings selection;
    selection.cameraLocalPosition = camera;
    selection.maxLevel = 2;
    selection.maxChunks = maxChunks;
    selection.splitThreshold = 0.22f;
    selection.hysteresis = 0.1f;
    return selection;
}

PlanetStreamingSettings TestStreamingSettings() {
    PlanetStreamingSettings settings;
    settings.enabled = true;
    settings.workerThreads = 2;
    settings.maxPendingJobs = 4;
    settings.cellsPerChunk = 4;
    settings.maxResidentChunks = 32;
    settings.maxResidentBytes = 16ULL * 1024ULL * 1024ULL;
    settings.maxReadyBytes = 16ULL * 1024ULL * 1024ULL;
    settings.maxUploadsPerUpdate = 2;
    settings.maxUploadBytesPerUpdate = 4ULL * 1024ULL * 1024ULL;
    settings.parentRetention = true;
    settings.retirementDelayFrames = 1;
    return settings;
}

bool Pump(PlanetChunkStreamer& streamer, const glm::dvec3& camera,
          const std::function<bool()>& done, int maxIterations = 2000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    for (int i = 0; i < maxIterations && std::chrono::steady_clock::now() < deadline; ++i) {
        streamer.Update(camera);
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

void CheckAsyncParityAndDeterminism() {
    const PlanetDefinition definition = TestDefinition();
    const PlanetChunkHierarchySettings hierarchySettings = TestHierarchySettings();
    const glm::dvec3 camera(1250.0, 0.0, 0.0);
    const PlanetChunkSelectionSettings selection = TestSelection(camera);
    FakePlanetChunkSink sink;
    PlanetChunkStreamer streamer(definition, hierarchySettings, selection,
        TestStreamingSettings(), &sink);

    const PlanetChunkHierarchy hierarchy(definition, hierarchySettings);
    const auto expectedChunks = hierarchy.Select(selection);
    Require(!expectedChunks.empty(), "test selection produced no target chunks");

    const bool completed = Pump(streamer, camera, [&]() {
        const auto stats = streamer.Stats();
        return stats.residentChunks == expectedChunks.size() && !streamer.Pending();
    });
    Require(completed, "async streamer did not finish the deterministic initial selection");
    const PlanetStreamingStats stats = streamer.Stats();
    Require(stats.peakPendingJobs <= 4, "pending job count exceeded maxPendingJobs");
    Require(stats.residentChunks == expectedChunks.size(), "resident count differs from target");
    Require(stats.residentBytes <= 16ULL * 1024ULL * 1024ULL, "resident budget was exceeded");
    Require(stats.peakResidentBytes <= 16ULL * 1024ULL * 1024ULL, "peak resident budget was exceeded");
    Require(stats.uploadedChunks >= expectedChunks.size(), "streamer did not upload every target chunk");
    Require(stats.evictedChunks == 0, "initial selection unexpectedly evicted chunks");
    std::cout << "[planet-streaming] target=" << expectedChunks.size()
              << " resident=" << stats.residentChunks
              << " uploaded=" << stats.uploadedChunks
              << " peakPending=" << stats.peakPendingJobs
              << " residentBytes=" << stats.residentBytes
              << " maxGenerationUs=" << stats.maxGenerationMicros << "\n";
    const PlanetDensityField field(definition);
    std::vector<uint8_t> masks;
    Require(hierarchy.TransitionMasks(expectedChunks, masks), "test selection is not balanced");
    for (size_t i = 0; i < expectedChunks.size(); ++i) {
        const PlanetChunkKey& key = expectedChunks[i];
        Require(sink.Has(key), "sink is missing a generated target chunk");
        const auto entry = sink.Get(key);
        const ChunkMesh sync = PlanetMeshExtractor::ExtractChunk(
            field, hierarchy, key, TestStreamingSettings().cellsPerChunk, masks[i]);
        Require(sync.hasGeometry, "synchronous reference chunk has no geometry");
        Require(entry.hash == HashMesh(sync.vertices, sync.indices),
                "async chunk content differs from synchronous extraction");
        Require(entry.revision == stats.revision, "sink revision does not match streaming revision");
    }
    Require(sink.ActiveHandles() == expectedChunks.size(), "sink handle count differs from residency");
    Require(sink.DoubleReleases() == 0, "streamer double-released a sink handle");

    // A second deterministic run must produce the same hash map.
    FakePlanetChunkSink sink2;
    PlanetChunkStreamer streamer2(definition, hierarchySettings, selection,
        TestStreamingSettings(), &sink2);
    Require(Pump(streamer2, camera, [&]() {
        return streamer2.Stats().residentChunks == expectedChunks.size() && !streamer2.Pending();
    }), "second async streamer run did not finish");
    for (const PlanetChunkKey& key : expectedChunks)
        Require(sink.Get(key).hash == sink2.Get(key).hash, "async generation is not deterministic across runs");
    streamer2.Shutdown();
    Require(sink2.ActiveHandles() == 0, "Shutdown did not release all second-run handles");
    Require(sink2.DoubleReleases() == 0, "second-run Shutdown double-released handles");
}

void CheckBoundedQueueAndUploadPacing() {
    const PlanetDefinition definition = TestDefinition();
    const PlanetChunkHierarchySettings hierarchySettings = TestHierarchySettings();
    const glm::dvec3 camera(1250.0, 0.0, 0.0);
    const PlanetChunkSelectionSettings selection = TestSelection(camera);
    PlanetStreamingSettings streaming = TestStreamingSettings();
    streaming.maxPendingJobs = 2;
    streaming.maxUploadsPerUpdate = 1;
    streaming.maxUploadBytesPerUpdate = 256ULL * 1024ULL;
    FakePlanetChunkSink sink;
    PlanetChunkStreamer streamer(definition, hierarchySettings, selection, streaming, &sink);
    const PlanetChunkHierarchy hierarchy(definition, hierarchySettings);
    const size_t expectedChunks = hierarchy.Select(selection).size();

    const bool completed = Pump(streamer, camera, [&]() {
        const auto stats = streamer.Stats();
        return stats.residentChunks == expectedChunks && !streamer.Pending();
    });
    Require(completed, "paced streamer did not finish target chunks");
    const PlanetStreamingStats stats = streamer.Stats();
    Require(stats.peakPendingJobs <= 2, "streamer exceeded its bounded pending job limit");
    Require(stats.updateUploads <= 1, "streamer exceeded maxUploadsPerUpdate");
    Require(stats.updateBytes <= 256ULL * 1024ULL, "streamer exceeded maxUploadBytesPerUpdate");
    Require(sink.ActiveHandles() == expectedChunks, "paced streamer lost resident handles");
}

void CheckStaleInvalidationAndShutdown() {
    const PlanetDefinition definition = TestDefinition();
    const PlanetChunkHierarchySettings hierarchySettings = TestHierarchySettings();
    const glm::dvec3 camera(1250.0, 0.0, 0.0);
    PlanetStreamingSettings streaming = TestStreamingSettings();
    streaming.workerThreads = 1;
    streaming.maxPendingJobs = 2;
    streaming.cellsPerChunk = 8;
    streaming.maxUploadsPerUpdate = 8;
    FakePlanetChunkSink sink;
    PlanetChunkStreamer streamer(definition, hierarchySettings, TestSelection(camera),
        streaming, &sink);
    const uint64_t oldRevision = streamer.Stats().revision;
    streamer.Update(camera); // enqueue work
    streamer.Invalidate();   // invalidate while jobs are queued/running
    const uint64_t newRevision = streamer.Stats().revision;
    Require(newRevision > oldRevision, "Invalidate did not advance the streaming revision");
    const PlanetChunkHierarchy staleHierarchy(definition, hierarchySettings);
    const size_t expectedTarget = staleHierarchy.Select(TestSelection(camera)).size();
    const bool drained = Pump(streamer, camera, [&]() {
        return streamer.Stats().residentChunks == expectedTarget && !streamer.Pending();
    });
    Require(drained, "invalidated streamer did not rebuild the target selection");
    const PlanetStreamingStats stats = streamer.Stats();
    Require(stats.cancelledJobs + stats.discardedStaleResults > 0,
            "invalidation did not cancel or discard stale work");
    Require(stats.residentChunks == expectedTarget, "invalidated streamer did not restore target residency");
    for (const PlanetChunkKey& key : streamer.ResidentKeys())
        Require(sink.Get(key).revision == newRevision,
                "a stale-revision chunk became resident after Invalidate");
    Require(sink.DoubleReleases() == 0, "invalidation double-released handles");

    FakePlanetChunkSink shutdownSink;
    PlanetChunkStreamer shutdownStreamer(definition, hierarchySettings, TestSelection(camera),
        streaming, &shutdownSink);
    shutdownStreamer.Update(camera);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    shutdownStreamer.Shutdown();
    Require(!shutdownStreamer.Pending(), "Shutdown left pending work");
    Require(shutdownStreamer.Stats().residentChunks == 0, "Shutdown left resident chunks");
    Require(shutdownSink.ActiveHandles() == 0, "Shutdown left sink handles alive");
    Require(shutdownSink.DoubleReleases() == 0, "Shutdown double-released handles");
    Require(!shutdownStreamer.Update(camera), "Shutdown streamer accepted a new update");
}

void CheckInitialResidentBudget() {
    const PlanetDefinition definition = TestDefinition();
    const PlanetChunkHierarchySettings hierarchySettings = TestHierarchySettings();
    const glm::dvec3 camera(1250.0, 0.0, 0.0);
    PlanetStreamingSettings streaming = TestStreamingSettings();
    streaming.maxResidentChunks = 4;
    streaming.maxUploadsPerUpdate = 2;
    FakePlanetChunkSink sink;
    PlanetChunkStreamer streamer(definition, hierarchySettings, TestSelection(camera),
        streaming, &sink);
    Require(Pump(streamer, camera, [&] {
        return streamer.Stats().residentChunks == 4 && !streamer.Pending();
    }), "initial admission did not settle at the residency cap");
    for (int i = 0; i < 10; ++i) streamer.Update(camera);
    const PlanetStreamingStats stats = streamer.Stats();
    Require(stats.residentChunks == 4 && stats.uploadedChunks == 4 && !streamer.Pending(),
        "steady budget pressure replaced already admitted chunks or kept regenerating them");
    Require(stats.residentBytes <= streaming.maxResidentBytes, "resident byte budget was exceeded");
    streamer.Shutdown();
    Require(sink.ActiveHandles() == 0, "budget eviction shutdown leaked sink handles");
    Require(sink.DoubleReleases() == 0, "budget eviction double-released handles");
}

void CheckTeleportAndTraversalStability() {
    const PlanetDefinition definition = TestDefinition();
    const PlanetChunkHierarchySettings hierarchySettings = TestHierarchySettings();
    PlanetStreamingSettings streaming = TestStreamingSettings();
    streaming.maxUploadsPerUpdate = 4;
    streaming.teleportDistance = 0.25f;
    const glm::dvec3 firstCamera(1250.0, 0.0, 0.0);
    const glm::dvec3 secondCamera(-1250.0, 0.0, 0.0);
    const glm::dvec3 thirdCamera(0.0, 1250.0, 0.0);
    FakePlanetChunkSink sink;
    PlanetChunkStreamer streamer(definition, hierarchySettings, TestSelection(firstCamera),
        streaming, &sink);
    const PlanetChunkHierarchy hierarchy(definition, hierarchySettings);
    const size_t firstCount = hierarchy.Select(TestSelection(firstCamera)).size();
    Require(Pump(streamer, firstCamera, [&]() {
        return streamer.Stats().residentChunks == firstCount && !streamer.Pending();
    }), "teleport test first camera did not settle");
    Require(streamer.Stats().teleportEvents == 0,
            "initial camera update was incorrectly classified as a teleport");

    streamer.Update(secondCamera);
    const PlanetStreamingStats teleportStats = streamer.Stats();
    Require(teleportStats.teleportEvents >= 1,
            "large camera jump was not detected as a teleport");
    const size_t secondCount = hierarchy.Select(TestSelection(secondCamera)).size();
    Require(Pump(streamer, secondCamera, [&]() {
        const auto stats = streamer.Stats();
        return stats.residentChunks == secondCount && !streamer.Pending();
    }), "teleport destination selection did not settle");
    Require(streamer.Stats().teleportEvents >= 1,
            "teleport event was lost after settling");

    streamer.Update(thirdCamera);
    Require(streamer.Stats().teleportEvents >= 2,
            "repeated rapid traversal was not tracked as a second teleport");
    Require(Pump(streamer, thirdCamera, [&]() {
        const auto stats = streamer.Stats();
        return stats.residentChunks > 0 && !streamer.Pending();
    }), "rapid traversal destination did not settle");
    Require(sink.ActiveHandles() <= streamer.Stats().residentChunks + 2,
            "teleport traversal retained too many sink handles");
    streamer.Shutdown();
    Require(sink.ActiveHandles() == 0, "teleport traversal shutdown leaked sink handles");
    Require(sink.DoubleReleases() == 0, "teleport traversal double-released handles");
}

void CheckResidencyNotifications() {
    const PlanetDefinition definition = TestDefinition();
    const PlanetChunkHierarchySettings hierarchySettings = TestHierarchySettings();
    const glm::dvec3 camera(1250.0, 0.0, 0.0);
    FakePlanetChunkSink sink;
    PlanetChunkStreamer streamer(definition, hierarchySettings, TestSelection(camera),
        TestStreamingSettings(), &sink);
    std::mutex eventMutex;
    std::vector<PlanetChunkResidencyEvent> events;
    std::set<uint64_t> liveHandles;
    std::set<PlanetChunkKey, TestKeyLess> loadedKeys;
    uint64_t loaded = 0;
    uint64_t evicted = 0;
    streamer.SetResidencyCallback([&](const PlanetChunkResidencyEvent& event) {
        // Callback must run outside the streamer lock, so reentrant read APIs
        // are safe to call from a consumer notification handler.
        (void)streamer.Stats();
        std::lock_guard<std::mutex> lock(eventMutex);
        events.push_back(event);
        if (event.change == PlanetChunkResidencyChange::Loaded) {
            Require(event.handle != 0, "residency Loaded event has no handle");
            Require(liveHandles.insert(event.handle).second,
                    "residency Loaded event duplicated a live handle");
            loadedKeys.insert(event.key);
            ++loaded;
        } else {
            Require(liveHandles.erase(event.handle) == 1,
                    "residency Evicted event released an unknown handle");
            loadedKeys.erase(event.key);
            ++evicted;
        }
    });

    const PlanetChunkHierarchy hierarchy(definition, hierarchySettings);
    const size_t expected = hierarchy.Select(TestSelection(camera)).size();
    Require(Pump(streamer, camera, [&]() {
        return streamer.Stats().residentChunks == expected && !streamer.Pending();
    }), "notification test initial selection did not settle");
    const PlanetStreamingStats initialStats = streamer.Stats();
    {
        std::lock_guard<std::mutex> lock(eventMutex);
        Require(loaded - evicted == expected && loadedKeys.size() == expected,
                "net residency notifications do not match resident chunks");
        Require(liveHandles.size() == expected,
                "residency callback live handle count does not match residency");
        for (const PlanetChunkResidencyEvent& event : events) {
            Require(event.streamRevision == initialStats.revision,
                    "residency event stream revision is wrong");
            Require(event.chunkRevision == initialStats.revision,
                    "residency event chunk revision is wrong");
        }
    }

    streamer.Invalidate();
    {
        std::lock_guard<std::mutex> lock(eventMutex);
        Require(evicted == loaded && liveHandles.empty() && loadedKeys.empty(),
                "Invalidate did not emit Evicted notifications for every resident chunk");
    }
    Require(Pump(streamer, camera, [&]() {
        return streamer.Stats().residentChunks == expected && !streamer.Pending();
    }), "notification test post-invalidation selection did not settle");
    streamer.Shutdown();
    {
        std::lock_guard<std::mutex> lock(eventMutex);
        Require(liveHandles.empty(), "Shutdown did not emit Evicted for all resident chunks");
        Require(loaded == evicted, "residency notification Loaded/Evicted counts diverged");
        Require(!events.empty(), "residency callback received no events");
    }
    Require(sink.ActiveHandles() == 0 && sink.DoubleReleases() == 0,
            "residency notification test left sink handles inconsistent");
}

void CheckEvictionAndParentRetention() {
    const PlanetDefinition definition = TestDefinition();
    const PlanetChunkHierarchySettings hierarchySettings = TestHierarchySettings();
    PlanetStreamingSettings streaming = TestStreamingSettings();
    streaming.maxUploadsPerUpdate = 1;
    const glm::dvec3 firstCamera(1250.0, 0.0, 0.0);
    const glm::dvec3 secondCamera(-1250.0, 0.0, 0.0);
    FakePlanetChunkSink sink;
    PlanetChunkStreamer streamer(definition, hierarchySettings, TestSelection(firstCamera),
        streaming, &sink);
    const PlanetChunkHierarchy hierarchy(definition, hierarchySettings);
    const size_t firstCount = hierarchy.Select(TestSelection(firstCamera)).size();
    Require(Pump(streamer, firstCamera, [&]() {
        return streamer.Stats().residentChunks == firstCount && !streamer.Pending();
    }), "first camera selection did not settle");

    Require(Pump(streamer, secondCamera, [&]() {
        const auto stats = streamer.Stats();
        return stats.evictedChunks > 0 && stats.residentChunks > 0 && !streamer.Pending();
    }), "camera change did not evict old chunks");
    const PlanetStreamingStats stats = streamer.Stats();
    Require(stats.evictedChunks > 0, "camera change produced no evictions");
    Require(stats.residentChunks <= static_cast<uint32_t>(streaming.maxResidentChunks),
            "eviction exceeded resident chunk budget");
    Require(stats.residentBytes <= streaming.maxResidentBytes, "eviction exceeded resident byte budget");
    Require(sink.ActiveHandles() <= stats.residentChunks + 2,
            "deferred retirement retained too many sink handles");
    streamer.Shutdown();
    Require(sink.ActiveHandles() == 0, "shutdown after eviction leaked sink handles");
    Require(sink.DoubleReleases() == 0, "eviction/shutdown double-released handles");
}

} // namespace

int main() {
    try {
        CheckAsyncParityAndDeterminism();
        CheckBoundedQueueAndUploadPacing();
        CheckStaleInvalidationAndShutdown();
        CheckInitialResidentBudget();
        CheckEvictionAndParentRetention();
        CheckTeleportAndTraversalStability();
        CheckResidencyNotifications();
        std::cout << "planet streaming tests passed\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "planet streaming test failed: " << exception.what() << "\n";
        return 1;
    }
}

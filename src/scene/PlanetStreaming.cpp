#include <crescendo/PlanetStreaming.hpp>
#include <crescendo/IRenderer.hpp>
#include <crescendo/PlanetDensity.hpp>
#include "modules/voxel/PlanetMeshExtractor.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <tuple>

namespace Crescendo {
    namespace {
        struct KeyLess {
            bool operator()(const PlanetChunkKey& a, const PlanetChunkKey& b) const {
                return std::tie(a.planetId, a.face, a.radialBand, a.level, a.y, a.x) <
                       std::tie(b.planetId, b.face, b.radialBand, b.level, b.y, b.x);
            }
        };

        bool AncestorOf(const PlanetChunkKey& ancestor, const PlanetChunkKey& key) {
            if (ancestor.planetId != key.planetId || ancestor.face != key.face ||
                ancestor.radialBand != key.radialBand || ancestor.level > key.level) {
                return false;
            }
            const int shift = key.level - ancestor.level;
            return ancestor.x == (key.x >> shift) && ancestor.y == (key.y >> shift);
        }

        uint64_t NowMicros() {
            return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        }

        uint64_t MeshBytes(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) {
            return static_cast<uint64_t>(vertices.size()) * sizeof(Vertex) +
                static_cast<uint64_t>(indices.size()) * sizeof(uint32_t);
        }

        PlanetChunkSelectionSettings ClampSelection(PlanetChunkSelectionSettings selection) {
            selection.maxChunks = std::max(PlanetCubeFaceCount, selection.maxChunks);
            selection.maxLevel = std::max(0, selection.maxLevel);
            selection.splitThreshold = std::isfinite(selection.splitThreshold) ?
                std::max(0.0001f, selection.splitThreshold) : 0.18f;
            selection.hysteresis = std::isfinite(selection.hysteresis) ?
                std::clamp(selection.hysteresis, 0.0f, 1.0f) : 0.0f;
            selection.lodBias = std::isfinite(selection.lodBias) ?
                std::clamp(selection.lodBias, -4.0f, 4.0f) : 0.0f;
            selection.targetPixelSize = std::isfinite(selection.targetPixelSize) ?
                std::max(0.0f, selection.targetPixelSize) : 0.0f;
            selection.viewportHeight = std::isfinite(selection.viewportHeight) ?
                std::max(0.0f, selection.viewportHeight) : 0.0f;
            selection.verticalFovDegrees = std::isfinite(selection.verticalFovDegrees) ?
                std::clamp(selection.verticalFovDegrees, 10.0f, 170.0f) : 60.0f;
            selection.maxViewDistance = std::isfinite(selection.maxViewDistance) ?
                std::max(0.0, selection.maxViewDistance) : 0.0;
            return selection;
        }

        PlanetStreamingSettings ClampStreaming(PlanetStreamingSettings settings) {
            settings.workerThreads = std::clamp(settings.workerThreads, 1, 16);
            settings.maxPendingJobs = std::max(1, settings.maxPendingJobs);
            settings.cellsPerChunk = std::clamp(settings.cellsPerChunk, 1, 32);
            settings.maxResidentChunks = std::max(1, settings.maxResidentChunks);
            settings.maxUploadsPerUpdate = std::max(0, settings.maxUploadsPerUpdate);
            settings.retirementDelayFrames = std::max(0, settings.retirementDelayFrames);
            settings.teleportDistance = std::max(0.0f, settings.teleportDistance);
            return settings;
        }
    }

    RendererPlanetChunkSink::RendererPlanetChunkSink(IRenderer& renderer) : renderer_(&renderer) {}

    RendererPlanetChunkSink::~RendererPlanetChunkSink() = default;

    uint64_t RendererPlanetChunkSink::AcquireChunk(const PlanetChunkKey& key, uint64_t revision,
                                                    std::vector<Vertex>&& vertices,
                                                    std::vector<uint32_t>&& indices) {
        if (!renderer_) return 0;
        return renderer_->acquirePlanetChunkMesh(key, revision, vertices, indices);
    }

    void RendererPlanetChunkSink::ReleaseChunk(uint64_t handle) {
        if (renderer_ && handle != 0) renderer_->releasePlanetChunkMesh(handle);
    }

    struct PlanetChunkStreamer::Impl {
        struct Job {
            PlanetDefinition definition;
            PlanetChunkHierarchySettings hierarchySettings;
            PlanetChunkKey key;
            uint64_t revision = 0;
            uint64_t epoch = 0;
            int cellsPerChunk = 6;
            std::shared_ptr<std::atomic<bool>> cancelled;
        };

        struct Completed {
            PlanetChunkKey key;
            uint64_t revision = 0;
            uint64_t epoch = 0;
            bool cancelled = false;
            uint64_t generationMicros = 0;
            Voxel::ChunkMesh mesh;
        };

        struct Ready {
            PlanetChunkKey key;
            uint64_t revision = 0;
            uint64_t bytes = 0;
            Voxel::ChunkMesh mesh;
        };

        struct Resident {
            uint64_t handle = 0;
            uint64_t collisionHandle = 0;
            uint64_t revision = 0;
            uint64_t bytes = 0;
            uint32_t triangles = 0;
            int level = 0;
        };

        struct Retire {
            uint64_t handle = 0;
            uint64_t collisionHandle = 0;
            uint64_t releaseFrame = 0;
        };

        Impl(const PlanetDefinition& definition,
             const PlanetChunkHierarchySettings& hierarchySettings,
             const PlanetChunkSelectionSettings& selectionSettings,
             const PlanetStreamingSettings& streamingSettings,
             PlanetChunkSink* sink,
             PlanetChunkCollisionSink* collisionSink)
            : definition_(definition), hierarchySettings_(hierarchySettings),
              selectionSettings_(ClampSelection(selectionSettings)),
              settings_(ClampStreaming(streamingSettings)),
              hierarchy_(definition, hierarchySettings), sink_(sink),
              collisionSink_(collisionSink) {
            WorkersStart();
        }

        ~Impl() { Shutdown(); }

        void WorkersStart() {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = false;
            workers_.reserve(static_cast<size_t>(settings_.workerThreads));
            for (int i = 0; i < settings_.workerThreads; ++i)
                workers_.emplace_back([this]() { WorkerLoop(); });
        }

        void WorkerLoop() {
            for (;;) {
                Job job;
                {
                    std::unique_lock<std::mutex> lock(mutex_);
                    cv_.wait(lock, [&]() { return stop_ || !queue_.empty(); });
                    if (stop_ && queue_.empty()) return;
                    job = std::move(queue_.front());
                    queue_.pop_front();
                    ++activeJobs_;
                }
                const uint64_t start = NowMicros();
                bool cancelled = job.cancelled && job.cancelled->load(std::memory_order_acquire);
                Voxel::ChunkMesh mesh;
                if (!cancelled) {
                    const PlanetChunkHierarchy hierarchy(job.definition, job.hierarchySettings);
                    const PlanetDensityField field(job.definition);
                    mesh = Voxel::PlanetMeshExtractor::ExtractChunk(
                        field, hierarchy, job.key, job.cellsPerChunk);
                }
                const uint64_t elapsed = NowMicros() - start;
                cancelled = cancelled || (job.cancelled && job.cancelled->load(std::memory_order_acquire));
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    --activeJobs_;
                    Completed completed;
                    completed.key = job.key;
                    completed.revision = job.revision;
                    completed.epoch = job.epoch;
                    completed.cancelled = cancelled;
                    completed.generationMicros = elapsed;
                    completed.mesh = std::move(mesh);
                    completed_.push_back(std::move(completed));
                }
            }
        }

        void CancelQueuedJobs() {
            std::lock_guard<std::mutex> lock(mutex_);
            while (!queue_.empty()) {
                Job job = std::move(queue_.front());
                queue_.pop_front();
                if (job.cancelled) job.cancelled->store(true, std::memory_order_release);
                ++cancelledJobs_;
                scheduled_.erase(job.key);
            }
        }

        void ReleaseRetiredHandles() {
            std::vector<uint64_t> handles;
            std::vector<uint64_t> collisionHandles;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                std::vector<Retire> remaining;
                remaining.reserve(retire_.size());
                for (const Retire& retire : retire_) {
                    if (retire.releaseFrame <= frame_) {
                        if (retire.handle != 0) handles.push_back(retire.handle);
                        if (retire.collisionHandle != 0) collisionHandles.push_back(retire.collisionHandle);
                    } else {
                        remaining.push_back(retire);
                    }
                }
                retire_ = std::move(remaining);
            }
            if (sink_) {
                for (uint64_t handle : handles) sink_->ReleaseChunk(handle);
            }
            if (collisionSink_) {
                for (uint64_t handle : collisionHandles) collisionSink_->ReleaseChunk(handle);
            }
        }

        void RetireResidentLocked(const Resident& resident) {
            if (resident.handle == 0 && resident.collisionHandle == 0) return;
            if (!sink_ && !collisionSink_) return;
            retire_.push_back({resident.handle, resident.collisionHandle,
                frame_ + static_cast<uint64_t>(settings_.retirementDelayFrames)});
            ++deferredRetirements_;
        }

        void ReleaseAllResidentImmediate() {
            std::vector<uint64_t> handles;
            std::vector<uint64_t> collisionHandles;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (const auto& [key, resident] : resident_) {
                    PushResidencyEventLocked(PlanetChunkResidencyChange::Evicted, key, resident);
                    if (resident.handle != 0) handles.push_back(resident.handle);
                    if (resident.collisionHandle != 0) collisionHandles.push_back(resident.collisionHandle);
                }
                for (const Retire& retire : retire_) {
                    if (retire.handle != 0) handles.push_back(retire.handle);
                    if (retire.collisionHandle != 0) collisionHandles.push_back(retire.collisionHandle);
                }
                resident_.clear();
                retire_.clear();
                ready_.clear();
                readyBytes_ = 0;
                residentBytes_ = 0;
            }
            if (sink_) {
                for (uint64_t handle : handles) sink_->ReleaseChunk(handle);
            }
            if (collisionSink_) {
                for (uint64_t handle : collisionHandles) collisionSink_->ReleaseChunk(handle);
            }
            DispatchResidencyEvents();
        }

        void InvalidateLocked() {
            ++revision_;
            ++epoch_;
            CancelQueuedJobsLocked();
            for (const Completed& completed : completed_) {
                if (!completed.cancelled) ++discardedStaleResults_;
                else ++cancelledJobs_;
                scheduled_.erase(completed.key);
            }
            completed_.clear();
            for (const auto& [key, resident] : resident_) {
                PushResidencyEventLocked(PlanetChunkResidencyChange::Evicted, key, resident);
                RetireResidentLocked(resident);
            }
            resident_.clear();
            residentBytes_ = 0;
            ready_.clear();
            readyBytes_ = 0;
            target_.clear();
            targetSet_.clear();
            lastSelected_.clear();
            hasLastCamera_ = false;
        }

        void CancelQueuedJobsLocked() {
            while (!queue_.empty()) {
                Job job = std::move(queue_.front());
                queue_.pop_front();
                if (job.cancelled) job.cancelled->store(true, std::memory_order_release);
                ++cancelledJobs_;
                scheduled_.erase(job.key);
            }
        }

        void PushResidencyEventLocked(PlanetChunkResidencyChange change,
                                      const PlanetChunkKey& key, const Resident& resident) {
            if (!residencyCallback_) return;
            PlanetChunkResidencyEvent event;
            event.key = key;
            event.streamRevision = revision_;
            event.chunkRevision = resident.revision;
            event.handle = resident.handle;
            event.change = change;
            notifications_.push_back(event);
        }

        void DispatchResidencyEvents() {
            PlanetChunkResidencyCallback callback;
            std::vector<PlanetChunkResidencyEvent> events;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                callback = residencyCallback_;
                events.swap(notifications_);
            }
            if (!callback) return;
            for (const PlanetChunkResidencyEvent& event : events) callback(event);
        }

        void CancelQueuedJobsOutsideTargetLocked() {
            for (auto it = queue_.begin(); it != queue_.end();) {
                if (targetSet_.find(it->key) == targetSet_.end()) {
                    if (it->cancelled) it->cancelled->store(true, std::memory_order_release);
                    ++cancelledJobs_;
                    scheduled_.erase(it->key);
                    it = queue_.erase(it);
                } else {
                    ++it;
                }
            }
        }

        void Shutdown() {
            std::vector<uint64_t> handles;
            std::vector<uint64_t> collisionHandles;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (shutdownComplete_) return;
                stop_ = true;
                ++epoch_;
                CancelQueuedJobsLocked();
                for (const Completed& completed : completed_) {
                    if (completed.cancelled) ++cancelledJobs_;
                    else ++discardedStaleResults_;
                }
                completed_.clear();
                scheduled_.clear();
                cv_.notify_all();
            }
            for (std::thread& worker : workers_) {
                if (worker.joinable()) worker.join();
            }
            workers_.clear();
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (const auto& [key, resident] : resident_) {
                    PushResidencyEventLocked(PlanetChunkResidencyChange::Evicted, key, resident);
                    if (resident.handle != 0) handles.push_back(resident.handle);
                    if (resident.collisionHandle != 0) collisionHandles.push_back(resident.collisionHandle);
                }
                for (const Retire& retire : retire_) {
                    if (retire.handle != 0) handles.push_back(retire.handle);
                    if (retire.collisionHandle != 0) collisionHandles.push_back(retire.collisionHandle);
                }
                resident_.clear();
                retire_.clear();
                ready_.clear();
                readyBytes_ = 0;
                residentBytes_ = 0;
                target_.clear();
                targetSet_.clear();
                queue_.clear();
                completed_.clear();
                scheduled_.clear();
                shutdownComplete_ = true;
            }
            if (sink_) {
                for (uint64_t handle : handles) sink_->ReleaseChunk(handle);
            }
            if (collisionSink_) {
                for (uint64_t handle : collisionHandles) collisionSink_->ReleaseChunk(handle);
            }
            DispatchResidencyEvents();
        }

        double DistanceToCamera(const PlanetChunkKey& key, const glm::dvec3& camera) const {
            const PlanetChunkBounds bounds = hierarchy_.Bounds(key);
            return glm::length(camera - bounds.Center());
        }

        bool IsTarget(const PlanetChunkKey& key) const {
            return targetSet_.find(key) != targetSet_.end();
        }

        bool IsRetainedParent(const PlanetChunkKey& key) const {
            if (!settings_.parentRetention) return false;
            bool hasTargetDescendant = false;
            for (const PlanetChunkKey& target : target_) {
                if (target.level <= key.level || !AncestorOf(key, target)) continue;
                hasTargetDescendant = true;
                const auto resident = resident_.find(target);
                if (resident == resident_.end() || resident->second.revision != revision_) return true;
            }
            (void)hasTargetDescendant;
            return false;
        }

        void EvictResidentLocked(const PlanetChunkKey& key) {
            const auto it = resident_.find(key);
            if (it == resident_.end()) return;
            PushResidencyEventLocked(PlanetChunkResidencyChange::Evicted, key, it->second);
            RetireResidentLocked(it->second);
            residentBytes_ -= std::min(residentBytes_, it->second.bytes);
            resident_.erase(it);
            ++evictedChunks_;
        }

        void EvictForBudgetLocked(const glm::dvec3& camera) {
            const auto overBudget = [&]() {
                return static_cast<int>(resident_.size()) > settings_.maxResidentChunks ||
                    residentBytes_ > settings_.maxResidentBytes;
            };
            if (!overBudget()) return;
            std::vector<std::pair<int, PlanetChunkKey>> candidates;
            candidates.reserve(resident_.size());
            for (const auto& [key, resident] : resident_) {
                (void)resident;
                int priority = 0; // higher evicted first
                if (!IsTarget(key)) priority = 2;
                else if (IsRetainedParent(key)) priority = 1;
                candidates.push_back({priority, key});
            }
            std::sort(candidates.begin(), candidates.end(), [&](const auto& a, const auto& b) {
                if (a.first != b.first) return a.first > b.first;
                const double da = DistanceToCamera(a.second, camera);
                const double db = DistanceToCamera(b.second, camera);
                if (da != db) return da > db;
                return KeyLess{}(a.second, b.second);
            });
            for (const auto& [priority, key] : candidates) {
                (void)priority;
                if (!overBudget()) break;
                EvictResidentLocked(key);
            }
        }

        bool EnqueueJobLocked(const PlanetChunkKey& key, const glm::dvec3& camera) {
            (void)camera;
            const uint64_t pending = queue_.size() + static_cast<uint64_t>(activeJobs_) + completed_.size();
            if (pending >= static_cast<uint64_t>(settings_.maxPendingJobs)) return false;
            if (!scheduled_.insert(key).second) return false;
            Job job;
            job.definition = definition_;
            job.hierarchySettings = hierarchySettings_;
            job.key = key;
            job.revision = revision_;
            job.epoch = epoch_;
            job.cellsPerChunk = settings_.cellsPerChunk;
            job.cancelled = std::make_shared<std::atomic<bool>>(false);
            queue_.push_back(std::move(job));
            const uint64_t after = queue_.size() + static_cast<uint64_t>(activeJobs_) + completed_.size();
            peakPendingJobs_ = std::max(peakPendingJobs_, after);
            cv_.notify_one();
            return true;
        }

        bool Update(const glm::dvec3& cameraLocalPosition) {
            bool uploadedAny = false;
            bool teleport = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (shutdownComplete_) return false;
                ++frame_;
                updateUploads_ = 0;
                updateBytes_ = 0;
                if (!settings_.enabled) return false;
                if (settings_.teleportDistance > 0.0f && hasLastCamera_) {
                    const double jump = glm::length(cameraLocalPosition - lastCamera_);
                    const double threshold = static_cast<double>(settings_.teleportDistance) *
                        std::max(static_cast<double>(definition_.radius), 1.0);
                    if (std::isfinite(jump) && jump > threshold) {
                        teleport = true;
                        ++teleportEvents_;
                    }
                }
                lastCamera_ = cameraLocalPosition;
                hasLastCamera_ = true;
            }
            ReleaseRetiredHandles();
            if (!sink_) return false;

            PlanetChunkSelectionSettings selection = selectionSettings_;
            selection.cameraLocalPosition = cameraLocalPosition;
            std::vector<PlanetChunkKey> newTarget;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                newTarget = hierarchy_.Select(selection, teleport
                    ? std::vector<PlanetChunkKey>{} : lastSelected_);
                lastSelected_ = newTarget;
                target_ = newTarget;
                targetSet_.clear();
                for (const PlanetChunkKey& key : target_) targetSet_.insert(key);
                CancelQueuedJobsOutsideTargetLocked();
            }

            std::vector<Completed> completed;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                completed.swap(completed_);
                for (const Completed& item : completed) scheduled_.erase(item.key);
            }

            for (Completed& item : completed) {
                bool valid = item.epoch == epoch_ && item.revision == revision_;
                if (!valid) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    ++discardedStaleResults_;
                    continue;
                }
                std::lock_guard<std::mutex> lock(mutex_);
                ++generatedChunks_;
                generationMicrosTotal_ += item.generationMicros;
                maxGenerationMicros_ = std::max(maxGenerationMicros_, item.generationMicros);
                if (item.cancelled) {
                    ++cancelledJobs_;
                    continue;
                }
                if (!item.mesh.hasGeometry || !IsTarget(item.key)) {
                    ++discardedStaleResults_;
                    continue;
                }
                const auto existing = resident_.find(item.key);
                if (existing != resident_.end() && existing->second.revision == item.revision) {
                    ++discardedStaleResults_;
                    continue;
                }
                const uint64_t bytes = MeshBytes(item.mesh.vertices, item.mesh.indices);
                if (bytes > settings_.maxReadyBytes ||
                    readyBytes_ + bytes > settings_.maxReadyBytes) {
                    ++discardedBudgetResults_;
                    continue;
                }
                Ready ready;
                ready.key = item.key;
                ready.revision = item.revision;
                ready.bytes = bytes;
                ready.mesh = std::move(item.mesh);
                ready_.push_back(std::move(ready));
                readyBytes_ += bytes;
            }

            // Upload at a bounded rate on the render/main thread.
            {
                std::lock_guard<std::mutex> lock(mutex_);
                std::sort(ready_.begin(), ready_.end(), [&](const Ready& a, const Ready& b) {
                    const double da = DistanceToCamera(a.key, cameraLocalPosition);
                    const double db = DistanceToCamera(b.key, cameraLocalPosition);
                    if (da != db) return da < db;
                    return KeyLess{}(a.key, b.key);
                });
                int uploads = 0;
                while (!ready_.empty() &&
                       uploads < settings_.maxUploadsPerUpdate &&
                       (uploads == 0 || updateBytes_ + ready_.front().bytes <= settings_.maxUploadBytesPerUpdate)) {
                    Ready entry = std::move(ready_.front());
                    ready_.erase(ready_.begin());
                    readyBytes_ -= std::min(readyBytes_, entry.bytes);
                    if (uploads > 0 && updateBytes_ + entry.bytes > settings_.maxUploadBytesPerUpdate) {
                        ready_.insert(ready_.begin(), std::move(entry));
                        break;
                    }
                    uint64_t collisionHandle = 0;
                    if (collisionSink_) {
                        collisionHandle = collisionSink_->AcquireChunk(entry.key, entry.revision,
                            entry.mesh.vertices, entry.mesh.indices);
                    }
                    const uint64_t handle = sink_->AcquireChunk(entry.key, entry.revision,
                        std::move(entry.mesh.vertices), std::move(entry.mesh.indices));
                    if (handle == 0) {
                        if (collisionSink_ && collisionHandle != 0)
                            collisionSink_->ReleaseChunk(collisionHandle);
                        ++discardedBudgetResults_;
                        continue;
                    }
                    const auto existing = resident_.find(entry.key);
                    if (existing != resident_.end()) {
                        PushResidencyEventLocked(PlanetChunkResidencyChange::Evicted, entry.key,
                            existing->second);
                        RetireResidentLocked(existing->second);
                        residentBytes_ -= std::min(residentBytes_, existing->second.bytes);
                        resident_.erase(existing);
                    }
                    Resident resident;
                    resident.handle = handle;
                    resident.collisionHandle = collisionHandle;
                    resident.revision = entry.revision;
                    resident.bytes = entry.bytes;
                    resident.triangles = entry.mesh.triangleCount;
                    resident.level = entry.key.level;
                    const auto inserted = resident_.emplace(entry.key, resident);
                    PushResidencyEventLocked(PlanetChunkResidencyChange::Loaded, entry.key,
                        inserted.first->second);
                    residentBytes_ += entry.bytes;
                    peakResidentBytes_ = std::max(peakResidentBytes_, residentBytes_);
                    ++uploadedChunks_;
                    ++uploads;
                    updateUploads_ += 1;
                    updateBytes_ += entry.bytes;
                    uploadBytes_ += entry.bytes;
                    uploadedAny = true;
                }
            }

            {
                std::lock_guard<std::mutex> lock(mutex_);
                // Release chunks no longer in the target, unless they are
                // retained parents while child chunks are still being uploaded.
                std::vector<PlanetChunkKey> staleResidents;
                for (const auto& [key, resident] : resident_) {
                    (void)resident;
                    if (!IsTarget(key) && !IsRetainedParent(key)) staleResidents.push_back(key);
                }
                for (const PlanetChunkKey& key : staleResidents) EvictResidentLocked(key);
                EvictForBudgetLocked(cameraLocalPosition);

                // Schedule bounded work for missing target chunks, nearest first.
                struct Wanted {
                    PlanetChunkKey key;
                    double distance = 0.0;
                };
                std::vector<Wanted> wanted;
                for (const PlanetChunkKey& key : target_) {
                    if (resident_.count(key) != 0) continue;
                    if (scheduled_.count(key) != 0) continue;
                    bool inReady = false;
                    for (const Ready& ready : ready_)
                        inReady = inReady || ready.key == key;
                    if (inReady) continue;
                    wanted.push_back({key, DistanceToCamera(key, cameraLocalPosition)});
                }
                std::sort(wanted.begin(), wanted.end(), [](const Wanted& a, const Wanted& b) {
                    if (a.distance != b.distance) return a.distance < b.distance;
                    return KeyLess{}(a.key, b.key);
                });
                for (const Wanted& want : wanted) {
                    if (!EnqueueJobLocked(want.key, cameraLocalPosition)) break;
                }
            }

            DispatchResidencyEvents();
            return uploadedAny;
        }

        PlanetStreamingStats SnapshotStats() const {
            std::lock_guard<std::mutex> lock(mutex_);
            PlanetStreamingStats stats;
            stats.revision = revision_;
            stats.frame = static_cast<uint32_t>(frame_);
            stats.enabled = settings_.enabled;
            stats.queuedJobs = static_cast<uint32_t>(queue_.size());
            stats.activeJobs = static_cast<uint32_t>(activeJobs_);
            stats.completedJobs = static_cast<uint32_t>(completed_.size());
            stats.pendingJobs = static_cast<uint32_t>(queue_.size() + activeJobs_ + completed_.size());
            stats.readyChunks = static_cast<uint32_t>(ready_.size());
            stats.residentChunks = static_cast<uint32_t>(resident_.size());
            stats.readyBytes = readyBytes_;
            stats.residentBytes = residentBytes_;
            stats.generatedChunks = generatedChunks_;
            stats.uploadedChunks = uploadedChunks_;
            stats.evictedChunks = evictedChunks_;
            stats.cancelledJobs = cancelledJobs_;
            stats.discardedStaleResults = discardedStaleResults_;
            stats.discardedBudgetResults = discardedBudgetResults_;
            stats.deferredRetirements = deferredRetirements_;
            stats.uploadBytes = uploadBytes_;
            stats.generationMicrosTotal = generationMicrosTotal_;
            stats.maxGenerationMicros = maxGenerationMicros_;
            stats.peakPendingJobs = peakPendingJobs_;
            stats.peakResidentBytes = peakResidentBytes_;
            stats.updateUploads = updateUploads_;
            stats.updateBytes = updateBytes_;
            stats.teleportEvents = teleportEvents_;
            return stats;
        }

        bool Pending() const {
            std::lock_guard<std::mutex> lock(mutex_);
            return !queue_.empty() || activeJobs_ > 0 || !completed_.empty() ||
                !ready_.empty() || !retire_.empty();
        }

        std::vector<PlanetChunkKey> ResidentKeys() const {
            std::lock_guard<std::mutex> lock(mutex_);
            std::vector<PlanetChunkKey> keys;
            keys.reserve(resident_.size());
            for (const auto& [key, resident] : resident_) {
                (void)resident;
                keys.push_back(key);
            }
            return keys;
        }

        // All members below are protected by mutex_ unless noted as render-thread
        // owned. Workers only touch queue_/completed_/activeJobs_/stop_/cv_.
        mutable std::mutex mutex_;
        std::condition_variable cv_;
        std::deque<Job> queue_;
        std::vector<Completed> completed_;
        std::set<PlanetChunkKey, KeyLess> scheduled_;
        std::map<PlanetChunkKey, Resident, KeyLess> resident_;
        std::vector<Ready> ready_;
        std::vector<Retire> retire_;
        std::vector<PlanetChunkKey> target_;
        std::set<PlanetChunkKey, KeyLess> targetSet_;
        std::vector<PlanetChunkKey> lastSelected_;
        std::vector<std::thread> workers_;
        int activeJobs_ = 0;
        bool stop_ = false;
        bool shutdownComplete_ = false;

        PlanetDefinition definition_;
        PlanetChunkHierarchySettings hierarchySettings_;
        PlanetChunkSelectionSettings selectionSettings_;
        PlanetStreamingSettings settings_;
        PlanetChunkHierarchy hierarchy_;
        PlanetChunkSink* sink_ = nullptr;
        PlanetChunkCollisionSink* collisionSink_ = nullptr;
        PlanetChunkResidencyCallback residencyCallback_;
        std::vector<PlanetChunkResidencyEvent> notifications_;
        glm::dvec3 lastCamera_{0.0};
        bool hasLastCamera_ = false;

        uint64_t revision_ = 0;
        uint64_t epoch_ = 0;
        uint64_t frame_ = 0;
        uint64_t readyBytes_ = 0;
        uint64_t residentBytes_ = 0;
        uint64_t generatedChunks_ = 0;
        uint64_t uploadedChunks_ = 0;
        uint64_t evictedChunks_ = 0;
        uint64_t cancelledJobs_ = 0;
        uint64_t discardedStaleResults_ = 0;
        uint64_t discardedBudgetResults_ = 0;
        uint64_t deferredRetirements_ = 0;
        uint64_t uploadBytes_ = 0;
        uint64_t generationMicrosTotal_ = 0;
        uint64_t maxGenerationMicros_ = 0;
        uint64_t peakPendingJobs_ = 0;
        uint64_t peakResidentBytes_ = 0;
        uint64_t updateUploads_ = 0;
        uint64_t updateBytes_ = 0;
        uint64_t teleportEvents_ = 0;
    };

    PlanetChunkStreamer::PlanetChunkStreamer(const PlanetDefinition& definition,
                                              const PlanetChunkHierarchySettings& hierarchySettings,
                                              const PlanetChunkSelectionSettings& selectionSettings,
                                              const PlanetStreamingSettings& streamingSettings,
                                              PlanetChunkSink* sink,
                                              PlanetChunkCollisionSink* collisionSink)
        : impl_(std::make_unique<Impl>(definition, hierarchySettings, selectionSettings,
                                       streamingSettings, sink, collisionSink)) {}

    PlanetChunkStreamer::~PlanetChunkStreamer() {
        if (impl_) impl_->Shutdown();
    }

    void PlanetChunkStreamer::SetSink(PlanetChunkSink* sink) {
        if (!impl_) return;
        std::vector<uint64_t> handles;
        std::vector<uint64_t> collisionHandles;
        PlanetChunkSink* oldSink = nullptr;
        PlanetChunkCollisionSink* oldCollisionSink = nullptr;
        {
            std::lock_guard<std::mutex> lock(impl_->mutex_);
            oldSink = impl_->sink_;
            oldCollisionSink = impl_->collisionSink_;
            for (const auto& [key, resident] : impl_->resident_) {
                impl_->PushResidencyEventLocked(PlanetChunkResidencyChange::Evicted, key, resident);
                if (resident.handle != 0) handles.push_back(resident.handle);
                if (resident.collisionHandle != 0) collisionHandles.push_back(resident.collisionHandle);
            }
            for (const Impl::Retire& retire : impl_->retire_) {
                if (retire.handle != 0) handles.push_back(retire.handle);
                if (retire.collisionHandle != 0) collisionHandles.push_back(retire.collisionHandle);
            }
            impl_->resident_.clear();
            impl_->retire_.clear();
            impl_->ready_.clear();
            impl_->readyBytes_ = 0;
            impl_->residentBytes_ = 0;
            impl_->sink_ = sink;
        }
        if (oldSink) {
            for (uint64_t handle : handles) oldSink->ReleaseChunk(handle);
        }
        if (oldCollisionSink) {
            for (uint64_t handle : collisionHandles) oldCollisionSink->ReleaseChunk(handle);
        }
        impl_->DispatchResidencyEvents();
    }

    void PlanetChunkStreamer::SetCollisionSink(PlanetChunkCollisionSink* collisionSink) {
        if (!impl_) return;
        std::vector<uint64_t> handles;
        std::vector<uint64_t> collisionHandles;
        PlanetChunkSink* oldSink = nullptr;
        PlanetChunkCollisionSink* oldCollisionSink = nullptr;
        {
            std::lock_guard<std::mutex> lock(impl_->mutex_);
            oldSink = impl_->sink_;
            oldCollisionSink = impl_->collisionSink_;
            for (const auto& [key, resident] : impl_->resident_) {
                impl_->PushResidencyEventLocked(PlanetChunkResidencyChange::Evicted, key, resident);
                if (resident.handle != 0) handles.push_back(resident.handle);
                if (resident.collisionHandle != 0) collisionHandles.push_back(resident.collisionHandle);
            }
            for (const Impl::Retire& retire : impl_->retire_) {
                if (retire.handle != 0) handles.push_back(retire.handle);
                if (retire.collisionHandle != 0) collisionHandles.push_back(retire.collisionHandle);
            }
            impl_->resident_.clear();
            impl_->retire_.clear();
            impl_->ready_.clear();
            impl_->readyBytes_ = 0;
            impl_->residentBytes_ = 0;
            impl_->collisionSink_ = collisionSink;
        }
        if (oldSink) {
            for (uint64_t handle : handles) oldSink->ReleaseChunk(handle);
        }
        if (oldCollisionSink) {
            for (uint64_t handle : collisionHandles) oldCollisionSink->ReleaseChunk(handle);
        }
        impl_->DispatchResidencyEvents();
    }

    void PlanetChunkStreamer::SetDefinition(const PlanetDefinition& definition) {
        if (!impl_) return;
        {
            std::lock_guard<std::mutex> lock(impl_->mutex_);
            impl_->definition_ = definition;
            impl_->hierarchy_ = PlanetChunkHierarchy(definition, impl_->hierarchySettings_);
        }
        Invalidate();
    }

    void PlanetChunkStreamer::SetSelectionSettings(const PlanetChunkSelectionSettings& selectionSettings) {
        if (!impl_) return;
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        impl_->selectionSettings_ = ClampSelection(selectionSettings);
    }

    void PlanetChunkStreamer::SetStreamingSettings(const PlanetStreamingSettings& streamingSettings) {
        if (!impl_) return;
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        impl_->settings_ = ClampStreaming(streamingSettings);
        impl_->settings_.workerThreads = static_cast<int>(impl_->workers_.size());
    }

    void PlanetChunkStreamer::Invalidate() {
        if (!impl_) return;
        {
            std::lock_guard<std::mutex> lock(impl_->mutex_);
            impl_->InvalidateLocked();
        }
        impl_->DispatchResidencyEvents();
    }

    void PlanetChunkStreamer::SetResidencyCallback(PlanetChunkResidencyCallback callback) {
        if (!impl_) return;
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        impl_->residencyCallback_ = std::move(callback);
    }

    bool PlanetChunkStreamer::Update(const glm::dvec3& cameraLocalPosition) {
        return impl_ ? impl_->Update(cameraLocalPosition) : false;
    }

    void PlanetChunkStreamer::Shutdown() {
        if (impl_) impl_->Shutdown();
    }

    bool PlanetChunkStreamer::Pending() const {
        return impl_ ? impl_->Pending() : false;
    }

    PlanetStreamingStats PlanetChunkStreamer::Stats() const {
        return impl_ ? impl_->SnapshotStats() : PlanetStreamingStats{};
    }

    std::vector<PlanetChunkKey> PlanetChunkStreamer::ResidentKeys() const {
        return impl_ ? impl_->ResidentKeys() : std::vector<PlanetChunkKey>{};
    }
}

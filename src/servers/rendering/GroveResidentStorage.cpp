#include "servers/rendering/GroveResidentStorage.hpp"

#include <algorithm>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <stdexcept>
#include <unordered_set>

namespace Crescendo {
namespace {
void HashBytes(uint64_t& hash, const void* data, std::size_t bytes) {
    const auto* bytesPtr = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < bytes; ++i) {
        hash ^= bytesPtr[i];
        hash *= 1099511628211ULL;
    }
}
}

void GroveResidentStorage::Initialize(VmaAllocator allocator, uint32_t frameCount) {
    Destroy();
    allocator_ = allocator;
    frameCount_ = frameCount;
    if (!allocator_ || frameCount_ == 0) return;

    const VkDeviceSize residentSize = VkDeviceSize(MaxInstances) * sizeof(GroveResidentGPUInstance);
    residentBuffer_ = VulkanBuffer(
        allocator_,
        residentSize,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        0,
        VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);

    stagingBuffers_.resize(frameCount_);
    stagingBuffersMapped_.assign(frameCount_, nullptr);
    selectionBuffers_.resize(frameCount_);
    selectionBuffersMapped_.assign(frameCount_, nullptr);
    metadataBuffer_ = VulkanBuffer(
        allocator_,
        VkDeviceSize(MaxInstances) * sizeof(GroveResidentMetadata),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
        VMA_MEMORY_USAGE_AUTO_PREFER_HOST);
    if (vmaMapMemory(allocator_, metadataBuffer_.allocation, &metadataMapped_) != VK_SUCCESS)
        throw std::runtime_error("Failed to map Grove resident metadata buffer");
    std::memset(metadataMapped_, 0, VkDeviceSize(MaxInstances) * sizeof(GroveResidentMetadata));
    activeSlotsBuffers_.resize(frameCount_);
    activeSlotsBuffersMapped_.assign(frameCount_, nullptr);
    activeSlotsFrameVersion_.assign(frameCount_, 0);
    batchParamBuffers_.resize(frameCount_);
    batchParamBuffersMapped_.assign(frameCount_, nullptr);
    for (uint32_t frame = 0; frame < frameCount_; ++frame) {
        stagingBuffers_[frame] = VulkanBuffer(
            allocator_,
            residentSize,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
            VMA_MEMORY_USAGE_AUTO_PREFER_HOST);
        if (vmaMapMemory(allocator_, stagingBuffers_[frame].allocation, &stagingBuffersMapped_[frame]) != VK_SUCCESS)
            throw std::runtime_error("Failed to map Grove resident staging buffer");
        selectionBuffers_[frame] = VulkanBuffer(
            allocator_,
            VkDeviceSize(ResidentSelectionCapacity) * sizeof(GroveResidentSelection),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
            VMA_MEMORY_USAGE_AUTO_PREFER_HOST);
        if (vmaMapMemory(allocator_, selectionBuffers_[frame].allocation, &selectionBuffersMapped_[frame]) != VK_SUCCESS)
            throw std::runtime_error("Failed to map Grove resident selection buffer");
        activeSlotsBuffers_[frame] = VulkanBuffer(
            allocator_,
            VkDeviceSize(MaxInstances) * sizeof(uint32_t),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
            VMA_MEMORY_USAGE_AUTO_PREFER_HOST);
        if (vmaMapMemory(allocator_, activeSlotsBuffers_[frame].allocation, &activeSlotsBuffersMapped_[frame]) != VK_SUCCESS)
            throw std::runtime_error("Failed to map Grove resident active-slot buffer");
        batchParamBuffers_[frame] = VulkanBuffer(
            allocator_,
            VkDeviceSize(MaxGpuBatchParams) * sizeof(GroveGpuBatchParams),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
            VMA_MEMORY_USAGE_AUTO_PREFER_HOST);
        if (vmaMapMemory(allocator_, batchParamBuffers_[frame].allocation, &batchParamBuffersMapped_[frame]) != VK_SUCCESS)
            throw std::runtime_error("Failed to map Grove resident batch parameter buffer");
    }

    slots_.assign(MaxInstances, {});
    for (uint32_t slot = 0; slot < MaxInstances; ++slot) slots_[slot].index = slot;
    freeSlots_.clear();
    pendingFree_.clear();
    keyToSlot_.clear();
    placementSlots_.clear();
    activeSlots_.clear();
    activeIndexBySlot_.assign(MaxInstances, UINT32_MAX);
    metadataDirty_ = false;
    activeSlotsVersion_ = 1;
    batchParamsCount_ = 0;
    capacity_ = 0;
    activeCount_ = 0;
    dirtyCopies_.clear();
    stagedNewSlots_.clear();
    stagedRecordCount_ = 0;
    selectionVisibleCount_ = 0;
    selectionShadowCount_ = 0;
}

void GroveResidentStorage::Destroy() {
    dirtyCopies_.clear();
    stagedNewSlots_.clear();
    freeSlots_.clear();
    pendingFree_.clear();
    keyToSlot_.clear();
    placementSlots_.clear();
    slots_.clear();
    activeSlots_.clear();
    activeIndexBySlot_.clear();
    activeSlotsFrameVersion_.clear();
    if (allocator_) {
        for (size_t i = 0; i < selectionBuffersMapped_.size() && i < selectionBuffers_.size(); ++i) {
            if (selectionBuffersMapped_[i] != nullptr && selectionBuffers_[i].allocation != VK_NULL_HANDLE)
                vmaUnmapMemory(allocator_, selectionBuffers_[i].allocation);
        }
        for (size_t i = 0; i < stagingBuffersMapped_.size() && i < stagingBuffers_.size(); ++i) {
            if (stagingBuffersMapped_[i] != nullptr && stagingBuffers_[i].allocation != VK_NULL_HANDLE)
                vmaUnmapMemory(allocator_, stagingBuffers_[i].allocation);
        }
        for (size_t i = 0; i < batchParamBuffersMapped_.size() && i < batchParamBuffers_.size(); ++i) {
            if (batchParamBuffersMapped_[i] != nullptr && batchParamBuffers_[i].allocation != VK_NULL_HANDLE)
                vmaUnmapMemory(allocator_, batchParamBuffers_[i].allocation);
        }
        if (metadataMapped_ != nullptr && metadataBuffer_.allocation != VK_NULL_HANDLE)
            vmaUnmapMemory(allocator_, metadataBuffer_.allocation);
        for (size_t i = 0; i < activeSlotsBuffersMapped_.size() && i < activeSlotsBuffers_.size(); ++i) {
            if (activeSlotsBuffersMapped_[i] != nullptr && activeSlotsBuffers_[i].allocation != VK_NULL_HANDLE)
                vmaUnmapMemory(allocator_, activeSlotsBuffers_[i].allocation);
        }
    }
    metadataMapped_ = nullptr;
    metadataBuffer_.destroy();
    activeSlotsBuffersMapped_.clear();
    activeSlotsBuffers_.clear();
    batchParamBuffersMapped_.clear();
    batchParamBuffers_.clear();
    selectionBuffersMapped_.clear();
    selectionBuffers_.clear();
    stagingBuffersMapped_.clear();
    stagingBuffers_.clear();
    residentBuffer_.destroy();
    allocator_ = nullptr;
    frameCount_ = 0;
    capacity_ = 0;
    activeCount_ = 0;
}

VkBuffer GroveResidentStorage::SelectionBuffer(uint32_t frameIndex) const {
    if (frameIndex >= selectionBuffers_.size()) return VK_NULL_HANDLE;
    return selectionBuffers_[frameIndex].handle;
}

GroveResidentSelection* GroveResidentStorage::SelectionMapped(uint32_t frameIndex) const {
    if (frameIndex >= selectionBuffersMapped_.size()) return nullptr;
    return static_cast<GroveResidentSelection*>(selectionBuffersMapped_[frameIndex]);
}

VkBuffer GroveResidentStorage::ActiveSlotsBuffer(uint32_t frameIndex) const {
    if (frameIndex >= activeSlotsBuffers_.size()) return VK_NULL_HANDLE;
    return activeSlotsBuffers_[frameIndex].handle;
}

VkBuffer GroveResidentStorage::BatchParamsBuffer(uint32_t frameIndex) const {
    if (frameIndex >= batchParamBuffers_.size()) return VK_NULL_HANDLE;
    return batchParamBuffers_[frameIndex].handle;
}

GroveGpuBatchParams* GroveResidentStorage::BatchParamsMapped(uint32_t frameIndex) const {
    if (frameIndex >= batchParamBuffersMapped_.size()) return nullptr;
    return static_cast<GroveGpuBatchParams*>(batchParamBuffersMapped_[frameIndex]);
}

void GroveResidentStorage::MarkBatchParamsFlush(uint32_t frameIndex, uint32_t count) {
    if (frameIndex != frameIndex_) return;
    batchParamsCount_ = std::min(count, MaxGpuBatchParams);
}

void GroveResidentStorage::SetBudget(uint32_t maxInstances, uint64_t maxBytes) {
    const uint64_t byteCapacity = maxBytes / sizeof(GroveResidentGPUInstance);
    const uint64_t cap = std::min<uint64_t>({static_cast<uint64_t>(maxInstances),
        byteCapacity, static_cast<uint64_t>(MaxInstances)});
    SetCapacity(static_cast<uint32_t>(cap));
}

void GroveResidentStorage::SetCapacity(uint32_t capacity) {
    capacity = std::min(capacity, MaxInstances);
    if (capacity == capacity_) return;
    const uint32_t oldCapacity = capacity_;
    capacity_ = capacity;
    if (capacity > oldCapacity) {
        for (uint32_t slot = oldCapacity; slot < capacity; ++slot) {
            if (slots_[slot].state == SlotState::Free && !slots_[slot].inFreeList) PushFree(slot);
        }
        return;
    }
    freeSlots_.erase(std::remove_if(freeSlots_.begin(), freeSlots_.end(), [&](uint32_t slot) {
        if (slot < capacity) return false;
        slots_[slot].inFreeList = false;
        return true;
    }), freeSlots_.end());
    for (uint32_t slot = capacity; slot < oldCapacity; ++slot) {
        if (slots_[slot].state == SlotState::Active) RetireSlot(slot);
    }
}

void GroveResidentStorage::PushFree(uint32_t slot) {
    if (slot >= slots_.size()) return;
    if (slot >= capacity_) {
        slots_[slot].state = SlotState::Free;
        slots_[slot].inFreeList = false;
        return;
    }
    if (slots_[slot].inFreeList) return;
    slots_[slot].state = SlotState::Free;
    slots_[slot].inFreeList = true;
    slots_[slot].lastUsedSubmit = 0;
    slots_[slot].signature = 0;
    slots_[slot].key.clear();
    freeSlots_.push_back(slot);
}

bool GroveResidentStorage::AllocateSlot(uint32_t& outSlot) {
    while (!freeSlots_.empty()) {
        const uint32_t slot = freeSlots_.back();
        freeSlots_.pop_back();
        if (slot >= slots_.size() || slot >= capacity_) continue;
        auto& entry = slots_[slot];
        entry.inFreeList = false;
        if (entry.state != SlotState::Free) continue;
        outSlot = slot;
        return true;
    }
    return false;
}

void GroveResidentStorage::RetireSlot(uint32_t slot) {
    if (slot >= slots_.size()) return;
    auto& entry = slots_[slot];
    if (entry.state != SlotState::Active) return;
    if (!entry.key.empty()) {
        const auto found = keyToSlot_.find(entry.key);
        if (found != keyToSlot_.end() && found->second == slot) keyToSlot_.erase(found);
        entry.key.clear();
    }
    RemoveActiveSlot(slot);
    entry.state = SlotState::PendingFree;
    entry.inFreeList = false;
    pendingFree_.push_back(slot);
    if (activeCount_ > 0) --activeCount_;
    ++evictedThisFrame_;
}

void GroveResidentStorage::AddActiveSlot(uint32_t slot) {
    if (slot >= activeIndexBySlot_.size() || activeIndexBySlot_[slot] != UINT32_MAX) return;
    activeIndexBySlot_[slot] = static_cast<uint32_t>(activeSlots_.size());
    activeSlots_.push_back(slot);
    ++activeSlotsVersion_;
}

void GroveResidentStorage::RemoveActiveSlot(uint32_t slot) {
    if (slot >= activeIndexBySlot_.size()) return;
    const uint32_t index = activeIndexBySlot_[slot];
    if (index == UINT32_MAX) return;
    const uint32_t last = activeSlots_.back();
    activeSlots_[index] = last;
    activeIndexBySlot_[last] = index;
    activeSlots_.pop_back();
    activeIndexBySlot_[slot] = UINT32_MAX;
    ++activeSlotsVersion_;
}

void GroveResidentStorage::BeginFrame(uint32_t frameIndex, uint64_t completedSubmitSerial, uint64_t currentSubmitSerial) {
    frameIndex_ = frameIndex;
    currentSubmitSerial_ = currentSubmitSerial;
    dirtyCopies_.clear();
    stagedNewSlots_.clear();
    stagedRecordCount_ = 0;
    selectionVisibleCount_ = 0;
    selectionShadowCount_ = 0;
    overflowThisFrame_ = 0;
    evictedThisFrame_ = 0;
    if (!Ready()) return;
    // Retired slots can only return to the free list once every submission that could
    // still reference them has completed. The caller has already waited on the fence
    // for the frame being reused; compare against the completed serial rather than
    // issuing a device-wide wait.
    const uint64_t completed = completedSubmitSerial;
    if (!pendingFree_.empty()) {
        std::vector<uint32_t> stillPending;
        stillPending.reserve(pendingFree_.size());
        for (uint32_t slot : pendingFree_) {
            if (slot >= slots_.size()) continue;
            const auto& entry = slots_[slot];
            if (entry.lastUsedSubmit == 0 || entry.lastUsedSubmit <= completed) PushFree(slot);
            else stillPending.push_back(slot);
        }
        pendingFree_.swap(stillPending);
    }
}

void GroveResidentStorage::InvalidateAll() {
    std::vector<uint32_t> active;
    active.reserve(activeCount_);
    for (uint32_t slot = 0; slot < slots_.size(); ++slot) {
        if (slots_[slot].state == SlotState::Active) active.push_back(slot);
    }
    for (uint32_t slot : active) RetireSlot(slot);
    keyToSlot_.clear();
    placementSlots_.clear();
}

void GroveResidentStorage::SyncPlacements(const std::vector<Grove::Placement>& placements) {
    placementSlots_.assign(placements.size(), UINT32_MAX);
    if (keyToSlot_.empty()) return;
    std::unordered_set<std::string> currentIds;
    currentIds.reserve(placements.size());
    for (const auto& placement : placements) currentIds.insert(placement.id);
    std::vector<uint32_t> toRetire;
    toRetire.reserve(keyToSlot_.size());
    for (const auto& entry : keyToSlot_) {
        if (currentIds.find(entry.first) == currentIds.end()) toRetire.push_back(entry.second);
    }
    for (uint32_t slot : toRetire) RetireSlot(slot);
}

void GroveResidentStorage::RetirePlacement(uint32_t placementIndex, const std::string& key) {
    if (placementIndex < placementSlots_.size()) {
        const uint32_t slot = placementSlots_[placementIndex];
        if (slot != UINT32_MAX) RetireSlot(slot);
        placementSlots_[placementIndex] = UINT32_MAX;
    }
    const auto found = keyToSlot_.find(key);
    if (found != keyToSlot_.end()) RetireSlot(found->second);
}

uint64_t GroveResidentStorage::SignatureOf(const Grove::Placement& placement, float windStiffness,
                                           const GroveResidentPlanetInfo& planet) {
    uint64_t hash = 14695981039346656037ULL;
    HashBytes(hash, &placement.position, sizeof(placement.position));
    HashBytes(hash, &placement.yawDegrees, sizeof(placement.yawDegrees));
    HashBytes(hash, &placement.scale, sizeof(placement.scale));
    HashBytes(hash, &placement.tint, sizeof(placement.tint));
    HashBytes(hash, &placement.windPhase, sizeof(placement.windPhase));
    HashBytes(hash, &placement.up, sizeof(placement.up));
    HashBytes(hash, &placement.planetId, sizeof(placement.planetId));
    HashBytes(hash, &placement.regionId, sizeof(placement.regionId));
    HashBytes(hash, &windStiffness, sizeof(windStiffness));
    HashBytes(hash, &planet.center, sizeof(planet.center));
    HashBytes(hash, &planet.radius, sizeof(planet.radius));
    HashBytes(hash, placement.species.data(), placement.species.size());
    HashBytes(hash, &placement.variant, sizeof(placement.variant));
    HashBytes(hash, placement.id.data(), placement.id.size());
    return hash;
}

float GroveResidentStorage::PlacementPhase(const Grove::Placement& placement) {
    uint32_t hash = 2166136261u;
    for (const unsigned char ch : placement.id) {
        hash ^= ch;
        hash *= 16777619u;
    }
    return placement.windPhase + (static_cast<float>(hash % 10000u) / 10000.0f) * 6.28318530718f;
}

GroveResidentGPUInstance GroveResidentStorage::BuildRecord(const Grove::Placement& placement, float windStiffness,
    const GroveResidentPlanetInfo& planet) {
    const glm::dvec3 position = placement.position;
    const glm::dvec3 anchor = glm::floor(position / AnchorGridMeters) * AnchorGridMeters;
    const glm::dvec3 local = position - anchor;
    const glm::mat4 localModel = glm::mat4(
        glm::translate(glm::dmat4(1.0), local) *
        glm::dmat4(Grove::PlacementOrientationBasis(placement)) *
        glm::scale(glm::dmat4(1.0), glm::dvec3(placement.scale)));
    GroveResidentGPUInstance record;
    record.model = localModel;
    record.tint = glm::vec4(placement.tint.r, placement.tint.g, placement.tint.b, 1.0f);
    record.wind = glm::vec4(PlacementPhase(placement), windStiffness, 0.0f, 0.0f);
    record.anchorHigh = glm::vec4(glm::vec3(anchor), 0.0f);
    if (planet.radius > 0.0f) {
        const glm::dvec3 planetRelative = planet.center - anchor;
        record.planet = glm::vec4(glm::vec3(planetRelative), planet.radius);
    }
    return record;
}

void GroveResidentStorage::SplitCameraOrigin(const glm::dvec3& camera, glm::vec4& high, glm::vec4& low) {
    const glm::dvec3 anchor = glm::floor(camera / AnchorGridMeters) * AnchorGridMeters;
    const glm::dvec3 remainder = camera - anchor;
    high = glm::vec4(glm::vec3(anchor), 0.0f);
    low = glm::vec4(glm::vec3(remainder), 0.0f);
}

glm::vec3 GroveResidentStorage::ResolveCameraRelativePosition(const GroveResidentGPUInstance& record,
                                                             const glm::vec4& cameraHigh,
                                                             const glm::vec4& cameraLow) {
    return glm::vec3(record.model[3]) +
        (glm::vec3(record.anchorHigh) - glm::vec3(cameraHigh) - glm::vec3(cameraLow));
}

void GroveResidentStorage::WriteMetadata(uint32_t slot, const Grove::Placement& placement,
                                         const GroveResidentMetadataInput& metadata) {
    if (slot >= MaxInstances || metadataMapped_ == nullptr) return;
    const glm::dvec3 anchor = glm::floor(placement.position / AnchorGridMeters) * AnchorGridMeters;
    GroveResidentMetadata record;
    record.boundsMin = glm::vec4(glm::vec3(metadata.bounds.min - anchor), 0.0f);
    record.boundsMax = glm::vec4(glm::vec3(metadata.bounds.max - anchor), 0.0f);
    record.species = metadata.species;
    record.variant = metadata.variant;
    record.lodCount = metadata.lodCount;
    record.flags = metadata.flags;
    auto* entries = static_cast<GroveResidentMetadata*>(metadataMapped_);
    if (std::memcmp(&entries[slot], &record, sizeof(record)) == 0) return;
    entries[slot] = record;
    metadataDirty_ = true;
}

bool GroveResidentStorage::Acquire(uint32_t frameIndex, uint32_t placementIndex, const Grove::Placement& placement,
                                   float windStiffness, uint32_t& outSlot, const GroveResidentPlanetInfo& planet) {
    GroveResidentMetadataInput empty;
    return Acquire(frameIndex, placementIndex, placement, windStiffness, empty, outSlot, planet);
}

bool GroveResidentStorage::Acquire(uint32_t frameIndex, uint32_t placementIndex, const Grove::Placement& placement,
                                   float windStiffness, const GroveResidentMetadataInput& metadata, uint32_t& outSlot,
                                   const GroveResidentPlanetInfo& planet) {
    outSlot = UINT32_MAX;
    if (!Ready() || capacity_ == 0 || frameIndex >= stagingBuffersMapped_.size() ||
        placementIndex >= placementSlots_.size()) {
        ++overflowThisFrame_;
        return false;
    }
    if (stagedRecordCount_ >= MaxInstances) {
        ++overflowThisFrame_;
        return false;
    }
    const uint64_t signature = SignatureOf(placement, windStiffness, planet);
    const auto useExisting = [&](uint32_t slot) {
        if (slot >= slots_.size()) return false;
        auto& entry = slots_[slot];
        if (entry.state != SlotState::Active || entry.signature != signature) return false;
        entry.lastUsedSubmit = currentSubmitSerial_;
        if (metadata.lodCount > 0) WriteMetadata(slot, placement, metadata);
        outSlot = slot;
        return true;
    };

    uint32_t& cached = placementSlots_[placementIndex];
    if (cached != UINT32_MAX) {
        if (useExisting(cached)) return true;
        cached = UINT32_MAX;
    }
    const auto found = keyToSlot_.find(placement.id);
    if (found != keyToSlot_.end()) {
        const uint32_t slot = found->second;
        if (useExisting(slot)) {
            cached = slot;
            return true;
        }
        RetireSlot(slot);
    }

    uint32_t slot = UINT32_MAX;
    if (!AllocateSlot(slot)) {
        ++overflowThisFrame_;
        return false;
    }
    auto& entry = slots_[slot];
    entry.state = SlotState::Active;
    entry.inFreeList = false;
    entry.signature = signature;
    entry.lastUsedSubmit = currentSubmitSerial_;
    entry.key = placement.id;
    keyToSlot_[placement.id] = slot;
    placementSlots_[placementIndex] = slot;
    ++activeCount_;
    AddActiveSlot(slot);
    WriteMetadata(slot, placement, metadata);

    const GroveResidentGPUInstance record = BuildRecord(placement, windStiffness, planet);
    auto* staging = static_cast<GroveResidentGPUInstance*>(stagingBuffersMapped_[frameIndex]);
    if (!staging) {
        if (placementSlots_[placementIndex] == slot) placementSlots_[placementIndex] = UINT32_MAX;
        RetireSlot(slot);
        ++overflowThisFrame_;
        return false;
    }
    staging[stagedRecordCount_] = record;
    if (!dirtyCopies_.empty()) {
        auto& last = dirtyCopies_.back();
        if (last.slot + last.count == slot && last.stagedFirst + last.count == stagedRecordCount_) {
            ++last.count;
        } else {
            dirtyCopies_.push_back({slot, stagedRecordCount_, 1u});
        }
    } else {
        dirtyCopies_.push_back({slot, stagedRecordCount_, 1u});
    }
    ++stagedRecordCount_;
    stagedNewSlots_.push_back({slot, placementIndex});
    outSlot = slot;
    return true;
}

void GroveResidentStorage::RollbackAcquisitions(uint32_t stagedStart) {
    while (stagedRecordCount_ > stagedStart && !stagedNewSlots_.empty()) {
        const StagedNewSlot last = stagedNewSlots_.back();
        stagedNewSlots_.pop_back();
        const uint32_t newCount = stagedRecordCount_ - 1;
        while (!dirtyCopies_.empty()) {
            DirtyCopy& dirty = dirtyCopies_.back();
            if (dirty.stagedFirst >= newCount) {
                dirtyCopies_.pop_back();
                continue;
            }
            if (dirty.stagedFirst + dirty.count > newCount)
                dirty.count = newCount - dirty.stagedFirst;
            break;
        }
        stagedRecordCount_ = newCount;
        if (last.placementIndex < placementSlots_.size() &&
            placementSlots_[last.placementIndex] == last.slot) {
            placementSlots_[last.placementIndex] = UINT32_MAX;
        }
        if (last.slot >= slots_.size()) continue;
        Slot& entry = slots_[last.slot];
        if (!entry.key.empty()) {
            const auto found = keyToSlot_.find(entry.key);
            if (found != keyToSlot_.end() && found->second == last.slot) keyToSlot_.erase(found);
            entry.key.clear();
        }
        if (entry.state == SlotState::Active) {
            RemoveActiveSlot(last.slot);
            if (activeCount_ > 0) --activeCount_;
            PushFree(last.slot);
        }
    }
}

void GroveResidentStorage::MarkSelectionFlush(uint32_t frameIndex, uint32_t visibleCount, uint32_t shadowCount) {
    if (frameIndex != frameIndex_) return;
    selectionVisibleCount_ = std::min(visibleCount, MaxInstances);
    selectionShadowCount_ = std::min(shadowCount, MaxInstances);
}

bool GroveResidentStorage::RecordUploads(VkCommandBuffer commandBuffer, uint32_t frameIndex, uint32_t& uploadedBytes,
                                         uint32_t& uploadedRanges) {
    uploadedBytes = 0;
    uploadedRanges = 0;
    if (!Ready() || frameIndex >= stagingBuffers_.size() || !commandBuffer) return false;

    const auto appendHostBarrier = [](std::vector<VkBufferMemoryBarrier>& barriers, VkBuffer buffer) {
        if (buffer == VK_NULL_HANDLE) return;
        VkBufferMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = buffer;
        barrier.offset = 0;
        barrier.size = VK_WHOLE_SIZE;
        barriers.push_back(barrier);
    };
    std::vector<VkBufferMemoryBarrier> hostBarriers;
    if (selectionVisibleCount_ > 0 || selectionShadowCount_ > 0) {
        const VkDeviceSize visibleBytes = VkDeviceSize(selectionVisibleCount_) * sizeof(GroveResidentSelection);
        const VkDeviceSize shadowBytes = VkDeviceSize(selectionShadowCount_) * sizeof(GroveResidentSelection);
        if (selectionVisibleCount_ > 0 &&
            vmaFlushAllocation(allocator_, selectionBuffers_[frameIndex].allocation, 0, visibleBytes) != VK_SUCCESS)
            return false;
        if (selectionShadowCount_ > 0) {
            const VkDeviceSize shadowOffset = VkDeviceSize(MaxInstances) * sizeof(GroveResidentSelection);
            if (vmaFlushAllocation(allocator_, selectionBuffers_[frameIndex].allocation, shadowOffset, shadowBytes) != VK_SUCCESS)
                return false;
        }
        appendHostBarrier(hostBarriers, selectionBuffers_[frameIndex].handle);
    }
    if (metadataDirty_) {
        if (vmaFlushAllocation(allocator_, metadataBuffer_.allocation, 0,
                VkDeviceSize(MaxInstances) * sizeof(GroveResidentMetadata)) != VK_SUCCESS)
            return false;
        appendHostBarrier(hostBarriers, metadataBuffer_.handle);
        metadataDirty_ = false;
    }
    if (frameIndex < activeSlotsFrameVersion_.size() &&
        activeSlotsFrameVersion_[frameIndex] != activeSlotsVersion_) {
        auto* mapped = static_cast<uint32_t*>(activeSlotsBuffersMapped_[frameIndex]);
        if (mapped) {
            if (!activeSlots_.empty()) {
                std::memcpy(mapped, activeSlots_.data(), activeSlots_.size() * sizeof(uint32_t));
                if (vmaFlushAllocation(allocator_, activeSlotsBuffers_[frameIndex].allocation, 0,
                        VkDeviceSize(activeSlots_.size()) * sizeof(uint32_t)) != VK_SUCCESS)
                    return false;
            }
            appendHostBarrier(hostBarriers, activeSlotsBuffers_[frameIndex].handle);
            activeSlotsFrameVersion_[frameIndex] = activeSlotsVersion_;
        }
    }
    if (batchParamsCount_ > 0) {
        if (vmaFlushAllocation(allocator_, batchParamBuffers_[frameIndex].allocation, 0,
                VkDeviceSize(batchParamsCount_) * sizeof(GroveGpuBatchParams)) != VK_SUCCESS)
            return false;
        appendHostBarrier(hostBarriers, batchParamBuffers_[frameIndex].handle);
        batchParamsCount_ = 0;
    }
    if (!hostBarriers.empty()) {
        vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 0, nullptr, static_cast<uint32_t>(hostBarriers.size()), hostBarriers.data(), 0, nullptr);
    }

    if (stagedRecordCount_ == 0 || dirtyCopies_.empty()) return true;
    const VkDeviceSize stagedBytes = VkDeviceSize(stagedRecordCount_) * sizeof(GroveResidentGPUInstance);
    if (vmaFlushAllocation(allocator_, stagingBuffers_[frameIndex].allocation, 0, stagedBytes) != VK_SUCCESS)
        return false;

    VkBufferMemoryBarrier preBarriers[2]{};
    preBarriers[0].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    preBarriers[0].srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
    preBarriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    preBarriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    preBarriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    preBarriers[0].buffer = stagingBuffers_[frameIndex].handle;
    preBarriers[0].offset = 0;
    preBarriers[0].size = VK_WHOLE_SIZE;
    preBarriers[1].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    preBarriers[1].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    preBarriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    preBarriers[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    preBarriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    preBarriers[1].buffer = residentBuffer_.handle;
    preBarriers[1].offset = 0;
    preBarriers[1].size = VK_WHOLE_SIZE;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 2, preBarriers, 0, nullptr);

    for (const auto& copy : dirtyCopies_) {
        VkBufferCopy region{};
        region.srcOffset = VkDeviceSize(copy.stagedFirst) * sizeof(GroveResidentGPUInstance);
        region.dstOffset = VkDeviceSize(copy.slot) * sizeof(GroveResidentGPUInstance);
        region.size = VkDeviceSize(copy.count) * sizeof(GroveResidentGPUInstance);
        vkCmdCopyBuffer(commandBuffer, stagingBuffers_[frameIndex].handle, residentBuffer_.handle, 1, &region);
    }
    uploadedBytes = static_cast<uint32_t>(stagedBytes);
    uploadedRanges = static_cast<uint32_t>(dirtyCopies_.size());

    VkBufferMemoryBarrier postBarrier{};
    postBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    postBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    postBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    postBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    postBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    postBarrier.buffer = residentBuffer_.handle;
    postBarrier.offset = 0;
    postBarrier.size = VK_WHOLE_SIZE;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, nullptr, 1, &postBarrier, 0, nullptr);
    return true;
}

} // namespace Crescendo

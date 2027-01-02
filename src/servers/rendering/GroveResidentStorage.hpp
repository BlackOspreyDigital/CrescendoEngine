#pragma once

#include <crescendo/GroveVegetation.hpp>
#include <crescendo/VulkanResources.hpp>

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace Crescendo {

// One persistent, world-stable vegetation instance record. The model translation is
// relative to `anchorHigh`, a power-of-two aligned world-space cell origin, so the
// compute culler can reconstruct camera-relative transforms without a full upload when
// the camera moves. `tint.a` is supplied per view by GroveResidentSelection.
struct GroveResidentGPUInstance {
    glm::mat4 model{1.0f};
    glm::vec4 tint{1.0f};
    glm::vec4 wind{0.0f};
    glm::vec4 anchorHigh{0.0f};
    glm::vec4 planet{0.0f}; // xyz = planet center relative anchorHigh, w = base radius
};
static_assert(sizeof(GroveResidentGPUInstance) == 128);

struct GroveResidentPlanetInfo {
    glm::dvec3 center{0.0};
    float radius = 0.0f;
};

// Per-view cull input. `fade` carries LOD crossfade weight (positive or complementary)
// without making the persistent instance record view-dependent.
struct GroveResidentSelection {
    uint32_t slot = 0;
    float fade = 1.0f;
};
static_assert(sizeof(GroveResidentSelection) == 8);

// Per-slot metadata consumed by the Phase 11F GPU selection compute. Bounds are
// anchor-local for the same large-world precision model as GroveResidentGPUInstance.
struct GroveResidentMetadata {
    glm::vec4 boundsMin{0.0f};
    glm::vec4 boundsMax{0.0f};
    uint32_t species = 0;
    uint32_t variant = 0;
    uint32_t lodCount = 0;
    uint32_t flags = 0;
};
static_assert(sizeof(GroveResidentMetadata) == 48);
inline constexpr uint32_t GroveResidentMetadataCastShadows = 1u << 0;
inline constexpr uint32_t GroveResidentMetadataHasImpostor = 1u << 1;

struct GroveResidentMetadataInput {
    Grove::WorldBounds bounds;
    uint32_t species = 0;
    uint32_t variant = 0;
    uint32_t lodCount = 0;
    uint32_t flags = 0;
};

// One GPU-driven selection batch (species, variant, target LOD tier) plus its
// global LOD/distance parameters. The selection shader dispatches over active slots
// and writes only placements matching this batch.
struct GroveGpuBatchParams {
    glm::vec4 lodDistances{0.0f}; // xyz = LOD thresholds, w = crossfade width in meters
    glm::vec4 distances{0.0f};    // x = max distance, y = screen-space reference height
    uint32_t species = 0;
    uint32_t variant = 0;
    uint32_t lod = 0;
    uint32_t flags = 0; // bit 0 = screen-space LOD
};
static_assert(sizeof(GroveGpuBatchParams) == 48);

class GroveResidentStorage {
public:
    static constexpr uint32_t MaxInstances = static_cast<uint32_t>(Grove::MaxGroveInstances);
    static constexpr uint32_t ResidentSelectionCapacity = MaxInstances * 2u;
    static constexpr uint32_t MaxGpuBatchParams = 4096u;
    static constexpr double AnchorGridMeters = 256.0;

    void Initialize(VmaAllocator allocator, uint32_t frameCount);
    void Destroy();
    bool Ready() const { return residentBuffer_.handle != VK_NULL_HANDLE; }

    VkBuffer ResidentBuffer() const { return residentBuffer_.handle; }
    VkBuffer MetadataBuffer() const { return metadataBuffer_.handle; }
    VkBuffer ActiveSlotsBuffer(uint32_t frameIndex) const;
    VkBuffer BatchParamsBuffer(uint32_t frameIndex) const;
    VkBuffer SelectionBuffer(uint32_t frameIndex) const;
    GroveResidentSelection* SelectionMapped(uint32_t frameIndex) const;
    GroveGpuBatchParams* BatchParamsMapped(uint32_t frameIndex) const;
    void MarkBatchParamsFlush(uint32_t frameIndex, uint32_t count);
    uint32_t ActiveSlotCount() const { return static_cast<uint32_t>(activeSlots_.size()); }
    const std::vector<uint32_t>& ActiveSlots() const { return activeSlots_; }

    void SetBudget(uint32_t maxInstances, uint64_t maxBytes);
    void BeginFrame(uint32_t frameIndex, uint64_t completedSubmitSerial, uint64_t currentSubmitSerial);
    void SyncPlacements(const std::vector<Grove::Placement>& placements);
    void RetirePlacement(uint32_t placementIndex, const std::string& key);
    void InvalidateAll();
    bool Acquire(uint32_t frameIndex, uint32_t placementIndex, const Grove::Placement& placement,
                 float windStiffness, uint32_t& outSlot, const GroveResidentPlanetInfo& planet = {});
    bool Acquire(uint32_t frameIndex, uint32_t placementIndex, const Grove::Placement& placement,
                 float windStiffness, const GroveResidentMetadataInput& metadata, uint32_t& outSlot,
                 const GroveResidentPlanetInfo& planet = {});
    uint32_t StagedRecordCount() const { return stagedRecordCount_; }
    void RollbackAcquisitions(uint32_t stagedStart);
    void MarkSelectionFlush(uint32_t frameIndex, uint32_t visibleCount, uint32_t shadowCount);
    bool RecordUploads(VkCommandBuffer commandBuffer, uint32_t frameIndex, uint32_t& uploadedBytes,
                       uint32_t& uploadedRanges);

    uint32_t ActiveCount() const { return activeCount_; }
    uint32_t Capacity() const { return capacity_; }
    uint32_t PendingRetireCount() const { return pendingFree_.size(); }
    uint32_t OverflowCount() const { return overflowThisFrame_; }
    uint32_t EvictionCount() const { return evictedThisFrame_; }
    uint64_t ResidentBytes() const { return static_cast<uint64_t>(capacity_) * sizeof(GroveResidentGPUInstance); }
    uint64_t BackingBytes() const { return static_cast<uint64_t>(MaxInstances) * sizeof(GroveResidentGPUInstance); }
    uint64_t StagingBytes() const {
        return static_cast<uint64_t>(stagingBuffers_.size()) * MaxInstances * sizeof(GroveResidentGPUInstance);
    }
    uint64_t SelectionBytes() const {
        return static_cast<uint64_t>(selectionBuffers_.size()) * ResidentSelectionCapacity * sizeof(GroveResidentSelection);
    }
    uint64_t MetadataBytes() const {
        return static_cast<uint64_t>(MaxInstances) * sizeof(GroveResidentMetadata);
    }
    uint64_t ActiveSlotBytes() const {
        return static_cast<uint64_t>(activeSlotsBuffers_.size()) * MaxInstances * sizeof(uint32_t);
    }
    uint64_t BatchParamBytes() const {
        return static_cast<uint64_t>(batchParamBuffers_.size()) * MaxGpuBatchParams * sizeof(GroveGpuBatchParams);
    }

    // Shared by renderer uploads and tests so camera-relative decomposition has
    // one deterministic definition.
    static GroveResidentGPUInstance BuildRecord(const Grove::Placement& placement, float windStiffness,
        const GroveResidentPlanetInfo& planet = {});
    static void SplitCameraOrigin(const glm::dvec3& camera, glm::vec4& high, glm::vec4& low);
    static glm::vec3 ResolveCameraRelativePosition(const GroveResidentGPUInstance& record,
                                                   const glm::vec4& cameraHigh, const glm::vec4& cameraLow);

private:
    enum class SlotState : uint8_t { Free, Active, PendingFree };
    struct Slot {
        SlotState state = SlotState::Free;
        bool inFreeList = false;
        uint32_t index = 0;
        uint64_t signature = 0;
        uint64_t lastUsedSubmit = 0;
        std::string key;
    };
    struct DirtyCopy {
        uint32_t slot = 0;
        uint32_t stagedFirst = 0;
        uint32_t count = 0;
    };
    struct StagedNewSlot {
        uint32_t slot = 0;
        uint32_t placementIndex = 0;
    };

    static uint64_t SignatureOf(const Grove::Placement& placement, float windStiffness,
        const GroveResidentPlanetInfo& planet);
    static float PlacementPhase(const Grove::Placement& placement);

    void SetCapacity(uint32_t capacity);
    void PushFree(uint32_t slot);
    bool AllocateSlot(uint32_t& outSlot);
    void RetireSlot(uint32_t slot);
    void AddActiveSlot(uint32_t slot);
    void RemoveActiveSlot(uint32_t slot);
    void WriteMetadata(uint32_t slot, const Grove::Placement& placement, const GroveResidentMetadataInput& metadata);

    VmaAllocator allocator_ = nullptr;
    uint32_t frameCount_ = 0;
    VulkanBuffer residentBuffer_;
    std::vector<VulkanBuffer> stagingBuffers_;
    std::vector<void*> stagingBuffersMapped_;
    std::vector<VulkanBuffer> selectionBuffers_;
    std::vector<void*> selectionBuffersMapped_;
    VulkanBuffer metadataBuffer_;
    void* metadataMapped_ = nullptr;
    std::vector<VulkanBuffer> activeSlotsBuffers_;
    std::vector<void*> activeSlotsBuffersMapped_;
    std::vector<uint64_t> activeSlotsFrameVersion_;
    uint64_t activeSlotsVersion_ = 0;
    std::vector<VulkanBuffer> batchParamBuffers_;
    std::vector<void*> batchParamBuffersMapped_;
    std::vector<uint32_t> activeSlots_;
    std::vector<uint32_t> activeIndexBySlot_;
    bool metadataDirty_ = false;
    uint32_t batchParamsCount_ = 0;

    std::vector<Slot> slots_;
    std::vector<uint32_t> freeSlots_;
    std::vector<uint32_t> pendingFree_;
    std::unordered_map<std::string, uint32_t> keyToSlot_;
    std::vector<uint32_t> placementSlots_;
    uint32_t capacity_ = 0;
    uint32_t activeCount_ = 0;

    std::vector<DirtyCopy> dirtyCopies_;
    std::vector<StagedNewSlot> stagedNewSlots_;
    uint32_t stagedRecordCount_ = 0;
    uint32_t selectionVisibleCount_ = 0;
    uint32_t selectionShadowCount_ = 0;
    uint32_t frameIndex_ = 0;
    uint64_t currentSubmitSerial_ = 0;
    uint32_t overflowThisFrame_ = 0;
    uint32_t evictedThisFrame_ = 0;
};

} // namespace Crescendo

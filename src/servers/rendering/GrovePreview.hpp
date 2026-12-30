#pragma once

#include <crescendo/GroveProcedural.hpp>
#include "servers/rendering/Vertex.hpp"
#include "servers/rendering/vulkan/VulkanResources.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace Crescendo {
struct GrovePreviewRenderOptions;
class NativePresentation;

struct GrovePreviewDraw {
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    int32_t vertexOffset = 0;
    uint32_t materialIndex = 0;
    uint32_t groupIndex = 0xffffffffu; // Index into groupNames; 0xffffffff = unattributed.
    bool foliage = false;
};

struct GrovePreviewGeometry {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<GrovePreviewDraw> draws;
};

// Builds the combined preview vertex/index buffers from per-material CPU
// batches. All indices are remapped to the combined vertex buffer so draw ranges
// can address it directly with vertexOffset=0.
bool BuildGrovePreviewGeometry(const std::vector<Grove::ProceduralMeshData>& meshes,
                               const std::vector<Grove::ProceduralMaterial>& materials,
                               const std::vector<std::string>& groupNames,
                               const std::vector<bool>& groupIsFoliage,
                               GrovePreviewGeometry& output, std::string* error = nullptr);

struct GrovePreviewState {
    using MarkerRange = std::pair<uint32_t, uint32_t>; // first vertex, vertex count (LINE_LIST)
    struct Frame {
        VulkanImage color;
        VulkanImage depth;
        uint32_t width = 0;
        uint32_t height = 0;
        VulkanBuffer vertices;
        VulkanBuffer indices;
        VkDescriptorSet displaySet = VK_NULL_HANDLE;
        VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
        std::vector<GrovePreviewDraw> draws;
        std::vector<int> textureIds;
        std::vector<MarkerRange> pivotMarkerRanges;
        std::vector<MarkerRange> normalMarkerRanges;
        MarkerRange allPivotMarkers{0, 0};
        MarkerRange allNormalMarkers{0, 0};
        std::array<MarkerRange, 5> overlayLineRanges{};
        uint64_t uploadedHash = 0;
        bool hasContent = false;
        bool bindingsValid = false;
    };
    struct RetiredTarget {
        std::size_t frameIndex = 0;
        VkDescriptorSet displaySet = VK_NULL_HANDLE;
        VulkanImage color;
        VulkanImage depth;
    };

    GrovePreviewState(VkDevice device, NativePresentation& presentation, std::size_t frameCount);
    void CollectRetiredTargets(std::size_t frameIndex);
    ~GrovePreviewState();

    VkDevice device = VK_NULL_HANDLE;
    NativePresentation& presentation;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline fillPipeline = VK_NULL_HANDLE;
    VkPipeline fillCulledPipeline = VK_NULL_HANDLE;
    VkPipeline linePipeline = VK_NULL_HANDLE;
    VkPipeline gridPipeline = VK_NULL_HANDLE;
    VkPipeline markerPipeline = VK_NULL_HANDLE;
    std::vector<Frame> frames;
    std::vector<RetiredTarget> retiredTargets;

    uint64_t contentHash = 0;
    bool hasData = false;
    bool requested = false;
    bool wireframe = false;
    bool shadedWireframe = false;
    bool showGrid = false;
    bool foliageOnly = false;
    bool branchesOnly = false;
    bool cardWireframe = false;
    bool showDebugMarkers = false;
    bool showCanopyEnvelope = false;
    bool showBranchSkeleton = false;
    bool showWhorlLevels = false;
    bool showAttachments = false;
    bool showGroundPlane = false;
    bool respectBackfaceCulling = false;
    std::string isolateGroup;
    std::vector<Grove::ProceduralMeshData> meshes;
    std::vector<Grove::ProceduralMaterial> materials;
    std::vector<int> textureIds;
    std::vector<std::string> groupNames;
    std::vector<bool> groupIsFoliage;
    std::vector<Grove::ProceduralDebugMarker> debugMarkers;
    std::vector<Grove::ProceduralOverlayLine> overlayLines;
    std::string highlightGroup;
    int32_t highlightGroupIndex = -1;
    int32_t isolateGroupIndex = -1;
    glm::vec3 background{0.10f, 0.12f, 0.15f};
    glm::vec3 lightDirection{0.45f, -0.35f, 0.82f};
    float windTime = 0.0f;
    float windStrength = 0.0f;
    uint32_t requestedWidth = 512;
    uint32_t requestedHeight = 512;
    uint32_t lastWidth = 0;
    uint32_t lastHeight = 0;
    uint64_t resizeCount = 0;
    VulkanBuffer gridVertices;
    uint32_t gridMinorVertexCount = 0;
    uint32_t gridMajorVertexStart = 0;
    uint32_t gridMajorVertexCount = 0;
    bool gridBuilt = false;
    glm::vec3 target{0.0f, 0.0f, 4.0f};
    float yaw = 0.55f;
    float pitch = 0.25f;
    float distance = 12.0f;
};
}

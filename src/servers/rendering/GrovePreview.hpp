#pragma once

#include <crescendo/GroveProcedural.hpp>
#include "servers/rendering/Vertex.hpp"
#include "servers/rendering/vulkan/VulkanResources.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace Crescendo {
struct GrovePreviewRenderOptions;
class NativePresentation;

struct GrovePreviewState {
    struct CpuMesh {
        std::string material;
        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices;
        std::vector<Grove::ProceduralGroupRange> groupRanges;
    };
    struct Draw {
        uint32_t firstIndex = 0;
        uint32_t indexCount = 0;
        int32_t vertexOffset = 0;
        uint32_t materialIndex = 0;
        uint32_t groupIndex = 0xffffffffu; // Index into groupNames; 0xffffffff = unattributed.
    };
    struct Frame {
        VulkanImage color;
        VulkanImage depth;
        uint32_t width = 0;
        uint32_t height = 0;
        VulkanBuffer vertices;
        VulkanBuffer indices;
        VkDescriptorSet displaySet = VK_NULL_HANDLE;
        VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
        std::vector<Draw> draws;
        std::vector<int> textureIds;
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
    VkPipeline linePipeline = VK_NULL_HANDLE;
    VkPipeline gridPipeline = VK_NULL_HANDLE;
    std::vector<Frame> frames;
    std::vector<RetiredTarget> retiredTargets;

    uint64_t contentHash = 0;
    bool hasData = false;
    bool requested = false;
    bool wireframe = false;
    bool shadedWireframe = false;
    bool showGrid = false;
    std::vector<CpuMesh> meshes;
    std::vector<Grove::ProceduralMaterial> materials;
    std::vector<int> textureIds;
    std::vector<std::string> groupNames;
    std::string highlightGroup;
    int32_t highlightGroupIndex = -1;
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

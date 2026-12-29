#pragma once

#include <crescendo/GroveProcedural.hpp>
#include "servers/rendering/Vertex.hpp"
#include "servers/rendering/vulkan/VulkanResources.hpp"

#include <cstdint>
#include <vector>

namespace Crescendo {
class NativePresentation;

struct GrovePreviewState {
    struct CpuMesh {
        std::string material;
        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices;
    };
    struct Draw {
        uint32_t firstIndex = 0;
        uint32_t indexCount = 0;
        int32_t vertexOffset = 0;
        uint32_t materialIndex = 0;
    };
    struct Frame {
        VulkanImage color;
        VulkanImage depth;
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

    GrovePreviewState(VkDevice device, NativePresentation& presentation, std::size_t frameCount);
    ~GrovePreviewState();

    VkDevice device = VK_NULL_HANDLE;
    NativePresentation& presentation;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline fillPipeline = VK_NULL_HANDLE;
    VkPipeline linePipeline = VK_NULL_HANDLE;
    std::vector<Frame> frames;

    uint64_t contentHash = 0;
    bool hasData = false;
    bool requested = false;
    bool wireframe = false;
    std::vector<CpuMesh> meshes;
    std::vector<Grove::ProceduralMaterial> materials;
    std::vector<int> textureIds;
    glm::vec3 target{0.0f, 0.0f, 4.0f};
    float yaw = 0.55f;
    float pitch = 0.25f;
    float distance = 12.0f;
};
}

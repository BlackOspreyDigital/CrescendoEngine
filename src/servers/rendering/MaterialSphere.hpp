#pragma once

#include "servers/rendering/vulkan/VulkanResources.hpp"

#include <cstddef>
#include <vector>

namespace Crescendo {
    class CBaseEntity;

    struct MaterialSphereState {
        struct Frame;

        MaterialSphereState(VkDevice device, std::size_t frameCount);
        ~MaterialSphereState();

        VkDevice device;
        VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
        VkPipeline background = VK_NULL_HANDLE;
        VkPipeline opaque = VK_NULL_HANDLE;
        VkPipeline translucent = VK_NULL_HANDLE;
        VulkanBuffer indices;
        std::vector<Frame> frames;

        const CBaseEntity* requestedEntity = nullptr;
        float yaw = 0.0f;
        float pitch = 0.0f;
    };
}

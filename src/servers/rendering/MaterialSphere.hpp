#pragma once

#include "servers/rendering/vulkan/VulkanResources.hpp"

#include <cstddef>
#include <vector>

namespace Crescendo {
    class CBaseEntity;
    class NativePresentation;

    struct MaterialSphereState {
        struct Frame;

        MaterialSphereState(VkDevice device, NativePresentation& presentation, std::size_t frameCount);
        ~MaterialSphereState();

        VkDevice device;
        NativePresentation& presentation;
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

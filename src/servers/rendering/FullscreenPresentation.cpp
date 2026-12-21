#include "servers/rendering/RenderingServer.hpp"
#include "servers/rendering/vulkan/VulkanUtils.hpp"

namespace Crescendo {
    bool RenderingServer::createPresentResources() {
        const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                                   VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = 1;
        setInfo.pBindings = &binding;
        if (vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &presentSetLayout) != VK_SUCCESS) return false;

        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &presentSetLayout;
        if (vkCreatePipelineLayout(device, &layoutInfo, nullptr, &presentPipelineLayout) != VK_SUCCESS) return false;

        constexpr uint32_t setCount = 2;
        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, setCount};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = setCount;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &size;
        if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &presentPool) != VK_SUCCESS) return false;
        const VkDescriptorSetLayout layouts[] = {presentSetLayout, presentSetLayout};
        VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocation.descriptorPool = presentPool;
        allocation.descriptorSetCount = setCount;
        allocation.pSetLayouts = layouts;
        return vkAllocateDescriptorSets(device, &allocation, presentSets.data()) == VK_SUCCESS && createPresentPipeline();
    }

    bool RenderingServer::createPresentPipeline() {
        const ShaderModule vertex(device, "shaders/fullscreen_vert.vert.spv");
        const ShaderModule fragment(device, "shaders/present.frag.spv");
        const VkBool32 encodeSrgb = swapChainImageFormat != VK_FORMAT_B8G8R8A8_SRGB &&
                                    swapChainImageFormat != VK_FORMAT_R8G8B8A8_SRGB &&
                                    swapChainImageFormat != VK_FORMAT_A8B8G8R8_SRGB_PACK32;
        const VkSpecializationMapEntry entry{0, 0, sizeof(encodeSrgb)};
        const VkSpecializationInfo specialization{1, &entry, sizeof(encodeSrgb), &encodeSrgb};
        const VkPipelineShaderStageCreateInfo stages[] = {
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex.module, "main", nullptr},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragment.module, "main", &specialization}
        };
        const VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.cullMode = VK_CULL_MODE_NONE;
        rasterizer.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState attachment{};
        attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount = 1;
        blend.pAttachments = &attachment;
        const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = states;

        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.stageCount = 2;
        info.pStages = stages;
        info.pVertexInputState = &input;
        info.pInputAssemblyState = &assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &rasterizer;
        info.pMultisampleState = &samples;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = presentPipelineLayout;
        info.renderPass = renderPass;
        return vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &presentPipeline) == VK_SUCCESS;
    }

    void RenderingServer::destroyPresentResources() {
        vkDestroyPipeline(device, presentPipeline, nullptr);
        vkDestroyPipelineLayout(device, presentPipelineLayout, nullptr);
        vkDestroyDescriptorPool(device, presentPool, nullptr);
        vkDestroyDescriptorSetLayout(device, presentSetLayout, nullptr);
    }

    void RenderingServer::recordPresent(VkCommandBuffer command, bool nearest) const {
        const VkViewport viewport{0.0f, 0.0f, static_cast<float>(swapChainExtent.width),
                                  static_cast<float>(swapChainExtent.height), 0.0f, 1.0f};
        const VkRect2D scissor{{0, 0}, swapChainExtent};
        vkCmdSetViewport(command, 0, 1, &viewport);
        vkCmdSetScissor(command, 0, 1, &scissor);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, presentPipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, presentPipelineLayout,
                                0, 1, &presentSets[nearest ? 1 : 0], 0, nullptr);
        vkCmdDraw(command, 3, 1, 0, 0);
    }
}

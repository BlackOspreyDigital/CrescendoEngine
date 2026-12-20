#ifndef __EMSCRIPTEN__
#include "servers/rendering/MaterialTexturePreview.hpp"

#include "backends/imgui_impl_vulkan.h"
#include "scene/MaterialTextureBindings.hpp"
#include "servers/rendering/RenderingServer.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace Crescendo {
    namespace {
        constexpr std::size_t thumbnailCount = materialTextureBindings.size();
        constexpr std::size_t slotCount = thumbnailCount + 1; // One enlarged popup at a time.
        constexpr uint32_t thumbnailSide = 112;
        constexpr uint32_t popupSide = 320;
        // Store the value ImGui should send to the swapchain, without 8-bit linear quantization.
        constexpr VkFormat previewFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

        struct PreviewPushConstants {
            MaterialTextureChannel channel = MaterialTextureChannel::RGB;
            uint32_t flags = 0;
            int32_t mip = -1;
        };
        static_assert(sizeof(PreviewPushConstants) == 3 * sizeof(uint32_t));

        struct PreviewSlot {
            VulkanImage output;
            VkDescriptorSet sourceSet = VK_NULL_HANDLE;
            VkDescriptorSet displaySet = VK_NULL_HANDLE;
            VkImageView pendingView = VK_NULL_HANDLE;
            VkImageView renderedView = VK_NULL_HANDLE;
            VkExtent2D renderExtent{};
            PreviewPushConstants pending;
            PreviewPushConstants rendered;
        };

        void check(VkResult result, const char* action) {
            if (result != VK_SUCCESS) throw std::runtime_error(std::string("Material textures: ") + action);
        }

        struct ShaderModule {
            VkDevice device;
            VkShaderModule module = VK_NULL_HANDLE;

            ShaderModule(VkDevice device, const char* path) : device(device) {
                std::ifstream file(path, std::ios::ate | std::ios::binary);
                const auto size = static_cast<std::streamoff>(file.tellg());
                if (size <= 0 || size % sizeof(uint32_t) != 0) {
                    throw std::runtime_error(std::string("Material textures: invalid shader ") + path);
                }
                std::vector<uint32_t> code(static_cast<std::size_t>(size) / sizeof(uint32_t));
                file.seekg(0);
                if (!file.read(reinterpret_cast<char*>(code.data()), static_cast<std::streamsize>(size))) {
                    throw std::runtime_error(std::string("Material textures: could not read shader ") + path);
                }
                VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
                info.codeSize = static_cast<std::size_t>(size);
                info.pCode = code.data();
                check(vkCreateShaderModule(device, &info, nullptr, &module), path);
            }

            ~ShaderModule() { vkDestroyShaderModule(device, module, nullptr); }
            ShaderModule(const ShaderModule&) = delete;
            ShaderModule& operator=(const ShaderModule&) = delete;
        };

        bool srgbPresentation(VkFormat format) {
            return format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_SRGB ||
                format == VK_FORMAT_A8B8G8R8_SRGB_PACK32 || format == VK_FORMAT_R8G8B8_SRGB ||
                format == VK_FORMAT_B8G8R8_SRGB;
        }

        VkExtent2D previewRenderExtent(VkExtent2D source, uint32_t side) {
            const uint32_t longest = std::max(source.width, source.height);
            if (longest <= side) return source;
            const auto fit = [side, longest](uint32_t length) {
                return std::max(1u, static_cast<uint32_t>(uint64_t(length) * side / longest));
            };
            return {fit(source.width), fit(source.height)};
        }
    }

    struct MaterialTexturePreviewState {
        VkDevice device;
        VkSampler sampler = VK_NULL_HANDLE;
        VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
        std::vector<std::array<PreviewSlot, slotCount>> frames;

        MaterialTexturePreviewState(VkDevice device, std::size_t frameCount) : device(device), frames(frameCount) {}

        ~MaterialTexturePreviewState() {
            for (const auto& frame : frames) {
                for (const auto& slot : frame) {
                    if (slot.displaySet) ImGui_ImplVulkan_RemoveTexture(slot.displaySet);
                }
            }
            vkDestroyPipeline(device, pipeline, nullptr);
            vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
            vkDestroyDescriptorPool(device, pool, nullptr);
            vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
            vkDestroySampler(device, sampler, nullptr);
        }

        void initialize() {
            VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            samplerInfo.magFilter = VK_FILTER_LINEAR;
            samplerInfo.minFilter = VK_FILTER_LINEAR;
            samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
            samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            samplerInfo.maxLod = VK_LOD_CLAMP_NONE;
            check(vkCreateSampler(device, &samplerInfo, nullptr, &sampler), "could not create sampler");

            const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
            VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            setInfo.bindingCount = 1;
            setInfo.pBindings = &binding;
            check(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout), "could not create set layout");

            const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                static_cast<uint32_t>(frames.size() * slotCount)};
            VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            poolInfo.maxSets = poolSize.descriptorCount;
            poolInfo.poolSizeCount = 1;
            poolInfo.pPoolSizes = &poolSize;
            check(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool), "could not create descriptor pool");

            const VkPushConstantRange pushRange{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PreviewPushConstants)};
            VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            layoutInfo.setLayoutCount = 1;
            layoutInfo.pSetLayouts = &setLayout;
            layoutInfo.pushConstantRangeCount = 1;
            layoutInfo.pPushConstantRanges = &pushRange;
            check(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &pipelineLayout), "could not create pipeline layout");

            ShaderModule vertex(device, "shaders/fullscreen_vert.vert.spv");
            ShaderModule fragment(device, "shaders/material_texture_preview.frag.spv");
            const VkPipelineShaderStageCreateInfo stages[] = {
                {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex.module, "main"},
                {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragment.module, "main"}
            };
            VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
            viewportState.viewportCount = 1;
            viewportState.scissorCount = 1;
            VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
            rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
            rasterizer.cullMode = VK_CULL_MODE_NONE;
            rasterizer.lineWidth = 1.0f;
            VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
            multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            VkPipelineColorBlendAttachmentState colorMask{};
            colorMask.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
            VkPipelineColorBlendStateCreateInfo colorBlend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            colorBlend.attachmentCount = 1;
            colorBlend.pAttachments = &colorMask;
            const VkDynamicState dynamicStates[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dynamicState{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
            dynamicState.dynamicStateCount = 2;
            dynamicState.pDynamicStates = dynamicStates;
            VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
            rendering.colorAttachmentCount = 1;
            rendering.pColorAttachmentFormats = &previewFormat;
            VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
            pipelineInfo.stageCount = 2;
            pipelineInfo.pStages = stages;
            pipelineInfo.pVertexInputState = &vertexInput;
            pipelineInfo.pInputAssemblyState = &assembly;
            pipelineInfo.pViewportState = &viewportState;
            pipelineInfo.pRasterizationState = &rasterizer;
            pipelineInfo.pMultisampleState = &multisample;
            pipelineInfo.pColorBlendState = &colorBlend;
            pipelineInfo.pDynamicState = &dynamicState;
            pipelineInfo.layout = pipelineLayout;
            check(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline),
                "could not create preview pipeline");
        }

        void createSlot(PreviewSlot& slot, VmaAllocator allocator, uint32_t side, VkSampler displaySampler) const {
            slot.output = VulkanImage(allocator, device, side, side, previewFormat,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
            VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            allocation.descriptorPool = pool;
            allocation.descriptorSetCount = 1;
            allocation.pSetLayouts = &setLayout;
            check(vkAllocateDescriptorSets(device, &allocation, &slot.sourceSet), "could not allocate source set");
            slot.displaySet = ImGui_ImplVulkan_AddTexture(displaySampler, slot.output.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
    };

    void MaterialTexturePreviewStateDeleter::operator()(MaterialTexturePreviewState* state) const { delete state; }

    uint32_t RenderingServer::materialTextureMipLevels(int textureID) const {
        if (textureID <= 0 || static_cast<std::size_t>(textureID) >= textureBank.size()) return 0;
        return textureBank[textureID].image.mipLevels;
    }

    MaterialTexturePreview RenderingServer::requestMaterialTexturePreview(int textureID, std::size_t index,
        MaterialTextureChannel channel, bool color, int mip) {
        if (textureID <= 0 || static_cast<std::size_t>(textureID) >= textureBank.size() || index >= slotCount) return {};
        const auto& image = textureBank[textureID].image;
        if (!image.view) return {};
        if (!materialTexturePreview) {
            decltype(materialTexturePreview) state(new MaterialTexturePreviewState(device, MAX_FRAMES_IN_FLIGHT));
            state->initialize();
            materialTexturePreview = std::move(state);
        }
        auto& state = *materialTexturePreview;
        auto& slot = state.frames[currentFrame][index];
        const bool popup = index == thumbnailCount;
        const uint32_t side = popup ? popupSide : thumbnailSide;
        if (!slot.output.handle)
            state.createSlot(slot, allocator, side, popup ? nearestPresentationSampler : state.sampler);

        slot.pendingView = image.view;
        slot.pending.channel = channel;
        slot.pending.flags = (color ? 1u : 0u) | (materialTextureIsSrgb(textureID) ? 2u : 0u) |
            (srgbPresentation(swapChainImageFormat) ? 4u : 0u);
        slot.pending.mip = std::clamp(mip, -1, static_cast<int>(image.mipLevels) - 1);
        const auto level = std::max(0, slot.pending.mip);
        const VkExtent2D sourceExtent{std::max(1u, image.extent.width >> level), std::max(1u, image.extent.height >> level)};
        slot.renderExtent = previewRenderExtent(sourceExtent, side);
        // Keep filtered taps inside the written subrectangle of the fixed-size image.
        const float invSide = 1.0f / side;
        return {slot.displaySet, sourceExtent, image.mipLevels, 0.5f * invSide, 0.5f * invSide,
            (slot.renderExtent.width - 0.5f) * invSide, (slot.renderExtent.height - 0.5f) * invSide};
    }

    void RenderingServer::recordMaterialTexturePreviews(VkCommandBuffer commandBuffer) {
        if (!materialTexturePreview) return;
        auto& state = *materialTexturePreview;
        for (auto& slot : state.frames[currentFrame]) {
            const VkImageView source = std::exchange(slot.pendingView, VkImageView{VK_NULL_HANDLE});
            if (!source) continue;
            const bool sourceChanged = source != slot.renderedView;
            if (!sourceChanged && slot.pending.channel == slot.rendered.channel && slot.pending.flags == slot.rendered.flags &&
                slot.pending.mip == slot.rendered.mip) continue;
            if (sourceChanged) {
                // Prepare waited this frame's fence. The other frame owns separate sets and outputs.
                const VkDescriptorImageInfo image{state.sampler, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                write.dstSet = slot.sourceSet;
                write.dstBinding = 0;
                write.descriptorCount = 1;
                write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                write.pImageInfo = &image;
                vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
            }

            const bool initialized = slot.renderedView != VK_NULL_HANDLE;
            transitionSceneImage(commandBuffer, slot.output.handle, VK_IMAGE_ASPECT_COLOR_BIT,
                initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                initialized ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_2_NONE,
                initialized ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

            VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            attachment.imageView = slot.output.view;
            attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
            rendering.renderArea = {{0, 0}, slot.renderExtent};
            rendering.layerCount = 1;
            rendering.colorAttachmentCount = 1;
            rendering.pColorAttachments = &attachment;
            vkCmdBeginRendering(commandBuffer, &rendering);
            vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, state.pipeline);
            const VkViewport viewport{0.0f, 0.0f, float(slot.renderExtent.width), float(slot.renderExtent.height), 0.0f, 1.0f};
            vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
            vkCmdSetScissor(commandBuffer, 0, 1, &rendering.renderArea);
            vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, state.pipelineLayout, 0, 1,
                &slot.sourceSet, 0, nullptr);
            vkCmdPushConstants(commandBuffer, state.pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(slot.pending), &slot.pending);
            vkCmdDraw(commandBuffer, 3, 1, 0, 0);
            vkCmdEndRendering(commandBuffer);

            transitionSceneImage(commandBuffer, slot.output.handle, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            slot.renderedView = source;
            slot.rendered = slot.pending;
        }
    }

    void RenderingServer::destroyMaterialTexturePreviews() { materialTexturePreview.reset(); }
}
#endif

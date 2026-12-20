#ifndef __EMSCRIPTEN__
#include "servers/rendering/MaterialSphere.hpp"
#include "servers/rendering/RenderingServer.hpp"

#include "backends/imgui_impl_vulkan.h"
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace Crescendo {
    namespace {
        // This is an editor target, not a scene target: never scale it with the retro profile.
        constexpr uint32_t studioSize = 512;
        constexpr uint32_t thumbnailSize = 96;
        constexpr VkFormat studioFormat = VK_FORMAT_R8G8B8A8_SRGB;
        constexpr uint32_t textureCount = 8; // Matches the studio material shader, including slot zero.
        constexpr std::array<uint32_t, 2> sphereGrid{64, 32};
        constexpr uint32_t indexCount = 6 * sphereGrid[0] * (sphereGrid[1] - 1);

        struct StudioCamera {
            glm::mat4 viewProj;
            glm::vec4 cameraPos;
        };
        static_assert(sizeof(StudioCamera) == 80);
        static_assert(sizeof(EntityData) == 13 * sizeof(glm::vec4));

        void check(VkResult result, const char* action) {
            if (result != VK_SUCCESS) throw std::runtime_error(std::string("Material studio: ") + action);
        }

        VulkanBuffer createMappedBuffer(VmaAllocator allocator, VkDeviceSize size, VkBufferUsageFlags usage,
            void*& mapping) {
            VulkanBuffer buffer(allocator, size, usage, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
            check(vmaMapMemory(allocator, buffer.allocation, &mapping), "could not map buffer");
            return buffer;
        }

        VulkanBuffer createSphereIndices(VmaAllocator allocator) {
            void* mapping;
            auto buffer = createMappedBuffer(allocator, indexCount * sizeof(uint16_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, mapping);
            auto* index = static_cast<uint16_t*>(mapping);
            const auto [slices, stacks] = sphereGrid;
            for (uint32_t y = 0; y < stacks; ++y) {
                for (uint32_t x = 0; x < slices; ++x) {
                    const uint16_t a = static_cast<uint16_t>(y * (slices + 1) + x);
                    const uint16_t b = a + 1;
                    const uint16_t c = a + slices + 1;
                    const uint16_t d = c + 1;
                    // Keep the UV seam and pole tangents, but omit degenerate pole triangles.
                    if (y != 0) { *index++ = a; *index++ = c; *index++ = b; }
                    if (y + 1 != stacks) { *index++ = b; *index++ = c; *index++ = d; }
                }
            }
            check(vmaFlushAllocation(allocator, buffer.allocation, 0, VK_WHOLE_SIZE), "could not flush sphere indices");
            vmaUnmapMemory(allocator, buffer.allocation);
            return buffer;
        }

        struct ShaderModule {
            VkDevice device;
            VkShaderModule module = VK_NULL_HANDLE;

            ShaderModule(VkDevice device, const char* path) : device(device) {
                std::ifstream file(path, std::ios::ate | std::ios::binary);
                const auto size = static_cast<std::streamoff>(file.tellg());
                if (size <= 0 || size % sizeof(uint32_t) != 0) {
                    throw std::runtime_error(std::string("Material studio: invalid shader ") + path);
                }
                std::vector<uint32_t> code(static_cast<size_t>(size) / sizeof(uint32_t));
                file.seekg(0);
                if (!file.read(reinterpret_cast<char*>(code.data()), static_cast<std::streamsize>(size))) {
                    throw std::runtime_error(std::string("Material studio: could not read shader ") + path);
                }
                VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
                info.codeSize = static_cast<size_t>(size);
                info.pCode = code.data();
                check(vkCreateShaderModule(device, &info, nullptr, &module), path);
            }

            ~ShaderModule() { vkDestroyShaderModule(device, module, nullptr); }
            ShaderModule(const ShaderModule&) = delete;
            ShaderModule& operator=(const ShaderModule&) = delete;
        };

        void createStudioPipeline(const MaterialSphereState& state, VkShaderModule vertex, VkShaderModule fragment,
            bool background, bool translucent, VkPipeline& pipeline) {
            VkPipelineShaderStageCreateInfo stages[2]{
                {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex, "main"},
                {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragment, "main"}
            };
            constexpr VkSpecializationMapEntry gridEntries[]{{0, 0, sizeof(uint32_t)}, {1, sizeof(uint32_t), sizeof(uint32_t)}};
            const VkSpecializationInfo grid{2, gridEntries, sizeof(sphereGrid), sphereGrid.data()};
            const VkBool32 blendMaterial = translucent;
            const VkSpecializationMapEntry materialEntry{0, 0, sizeof(blendMaterial)};
            const VkSpecializationInfo material{1, &materialEntry, sizeof(blendMaterial), &blendMaterial};
            if (!background) {
                stages[0].pSpecializationInfo = &grid;
                stages[1].pSpecializationInfo = &material;
            }

            VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
            viewportState.viewportCount = 1;
            viewportState.scissorCount = 1;
            constexpr VkDynamicState dynamicStates[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
            dynamic.dynamicStateCount = std::size(dynamicStates);
            dynamic.pDynamicStates = dynamicStates;
            VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
            rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
            rasterizer.cullMode = background ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
            rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rasterizer.lineWidth = 1.0f;
            VkPipelineMultisampleStateCreateInfo multisampling{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
            multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            VkPipelineColorBlendAttachmentState blend{};
            blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                VK_COLOR_COMPONENT_A_BIT;
            blend.blendEnable = translucent;
            blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blend.colorBlendOp = VK_BLEND_OP_ADD;
            blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blend.alphaBlendOp = VK_BLEND_OP_ADD;
            VkPipelineColorBlendStateCreateInfo colorBlend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            colorBlend.attachmentCount = 1;
            colorBlend.pAttachments = &blend;
            VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
            rendering.colorAttachmentCount = 1;
            rendering.pColorAttachmentFormats = &studioFormat;
            VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
            info.stageCount = 2;
            info.pStages = stages;
            info.pVertexInputState = &vertexInput;
            info.pInputAssemblyState = &assembly;
            info.pViewportState = &viewportState;
            info.pRasterizationState = &rasterizer;
            info.pMultisampleState = &multisampling;
            info.pColorBlendState = &colorBlend;
            info.pDynamicState = &dynamic;
            info.layout = state.pipelineLayout;
            // A convex, back-face-culled sphere needs no depth attachment in this pass.
            check(vkCreateGraphicsPipelines(state.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline),
                "could not create graphics pipeline");
        }

        void transitionStudioImage(VkCommandBuffer commandBuffer, VkImage image, VkImageLayout oldLayout,
            VkImageLayout newLayout, VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage,
            VkAccessFlags srcAccess, VkAccessFlags dstAccess) {
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcAccessMask = srcAccess;
            barrier.dstAccessMask = dstAccess;
            barrier.oldLayout = oldLayout;
            barrier.newLayout = newLayout;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = image;
            barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(commandBuffer, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        }
    }

    namespace {
        struct StudioTarget {
            VulkanImage output;
            VulkanBuffer material;
            VulkanBuffer camera;
            void* materialMapping = nullptr;
            void* cameraMapping = nullptr;
            VkDescriptorSet set = VK_NULL_HANDLE;
            VkDescriptorSet imgui = VK_NULL_HANDLE;
            std::array<VkImageView, textureCount> textureViews{};
            EntityData lastMaterial{};
            float lastYaw = 0.0f;
            float lastPitch = 0.0f;
            bool hasContent = false;
            bool bindingsValid = false;

            ~StudioTarget() {
                if (imgui) ImGui_ImplVulkan_RemoveTexture(imgui);
            }
        };

        void ensureTarget(const MaterialSphereState& state, StudioTarget& target, VmaAllocator allocator,
            VkSampler sampler, uint32_t size) {
            if (target.imgui) return;
            target.output = VulkanImage(allocator, state.device, size, size, studioFormat,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
            target.imgui = ImGui_ImplVulkan_AddTexture(sampler, target.output.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            target.material = createMappedBuffer(allocator, sizeof(EntityData), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, target.materialMapping);
            target.camera = createMappedBuffer(allocator, sizeof(StudioCamera), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, target.cameraMapping);

            VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            allocation.descriptorPool = state.pool;
            allocation.descriptorSetCount = 1;
            allocation.pSetLayouts = &state.setLayout;
            check(vkAllocateDescriptorSets(state.device, &allocation, &target.set), "could not allocate descriptor set");
            VkDescriptorBufferInfo materialBuffer{target.material.handle, 0, sizeof(EntityData)};
            VkDescriptorBufferInfo cameraBuffer{target.camera.handle, 0, sizeof(StudioCamera)};
            const VkWriteDescriptorSet writes[] = {
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, target.set, 2, 0, 1,
                    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &materialBuffer, nullptr},
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, target.set, 3, 0, 1,
                    VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &cameraBuffer, nullptr}
            };
            vkUpdateDescriptorSets(state.device, 2, writes, 0, nullptr);
        }
    }

    struct MaterialSphereState::Frame {
        StudioTarget inspector;
        std::array<StudioTarget, RenderingServer::materialThumbnailSlots> thumbnails;
        std::array<EntityData, RenderingServer::materialThumbnailSlots> thumbnailMaterials{};
        std::bitset<RenderingServer::materialThumbnailSlots> pending;
    };

    MaterialSphereState::MaterialSphereState(VkDevice device, std::size_t frameCount) : device(device), frames(frameCount) {}

    MaterialSphereState::~MaterialSphereState() {
        if (translucent) vkDestroyPipeline(device, translucent, nullptr);
        if (opaque) vkDestroyPipeline(device, opaque, nullptr);
        if (background) vkDestroyPipeline(device, background, nullptr);
        if (pipelineLayout) vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
        if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
        if (setLayout) vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
    }

    void RenderingServer::packMaterialData(EntityData& data, const CBaseEntity& material) const {
        data.rot.w = material.occlusionStrength;
        data.albedoTint = glm::vec4(material.albedoColor, float(boundBaseColorTexture(material)));
        data.pbrParams = glm::vec4(material.roughness, material.metallic, material.emission, material.normalStrength);
        data.volumeParams = glm::vec4(material.transmission, material.thickness, material.attenuationDistance, material.ior);
        data.volumeColor = glm::vec4(material.attenuationColor, float(material.normalTextureID));
        data.advancedPbr = glm::vec4(material.clearcoat, material.clearcoatRoughness, material.sheen, float(material.ormTextureID));
        data.extendedPbr = glm::vec4(material.subsurface, material.specularWeight, material.specularTint, material.anisotropic);
        data.alphaParams = glm::vec4(material.alpha, float(material.alphaMode), material.alphaCutoff, float(material.materialUV1));
        const int opticsFlags = (material.gltfOptics ? 1 : 0) | (material.fastGlass ? 2 : 0);
        data.volumeTextures = glm::vec4(material.transmissionTextureID, material.thicknessTextureID, opticsFlags,
            material.occlusionTextureID);
        data.emissive = glm::vec4(material.emissiveRadiance, float(material.emissiveTextureID));
    }

    MaterialSphereState& RenderingServer::ensureMaterialSphere() {
        if (!materialSphere) {
            auto state = std::make_unique<MaterialSphereState>(device, MAX_FRAMES_IN_FLIGHT);
            const VkDescriptorSetLayoutBinding layouts[] = {
                {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, textureCount, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                {3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}
            };
            VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            setInfo.bindingCount = 3;
            setInfo.pBindings = layouts;
            check(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &state->setLayout), "could not create set layout");
            VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            layoutInfo.setLayoutCount = 1;
            layoutInfo.pSetLayouts = &state->setLayout;
            check(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &state->pipelineLayout), "could not create pipeline layout");

            ShaderModule backgroundVert(device, "shaders/fullscreen_vert.vert.spv");
            ShaderModule backgroundFrag(device, "shaders/material_studio_background.frag.spv");
            ShaderModule materialVert(device, "shaders/material_studio.vert.spv");
            ShaderModule materialFrag(device, "shaders/material_studio.frag.spv");
            createStudioPipeline(*state, backgroundVert.module, backgroundFrag.module, true, false, state->background);
            createStudioPipeline(*state, materialVert.module, materialFrag.module, false, false, state->opaque);
            createStudioPipeline(*state, materialVert.module, materialFrag.module, false, true, state->translucent);
            state->indices = createSphereIndices(allocator);

            constexpr uint32_t targets = MAX_FRAMES_IN_FLIGHT * (1 + materialThumbnailSlots);
            const VkDescriptorPoolSize poolSizes[] = {
                {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, targets * textureCount},
                {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, targets},
                {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, targets}
            };
            VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            poolInfo.maxSets = targets;
            poolInfo.poolSizeCount = 3;
            poolInfo.pPoolSizes = poolSizes;
            check(vkCreateDescriptorPool(device, &poolInfo, nullptr, &state->pool), "could not create descriptor pool");
            materialSphere = std::move(state);
        }
        return *materialSphere;
    }

    VkDescriptorSet RenderingServer::requestMaterialSphere(const CBaseEntity& material, float yaw, float pitch) {
        auto& state = ensureMaterialSphere();
        auto& target = state.frames[currentFrame].inspector;
        ensureTarget(state, target, allocator, textureSampler, studioSize);
        state.requestedEntity = &material;
        state.yaw = yaw;
        state.pitch = std::clamp(pitch, -1.5f, 1.5f);
        return target.imgui;
    }

    VkDescriptorSet RenderingServer::requestMaterialThumbnail(const CBaseEntity& material, std::size_t slot) {
        auto& state = ensureMaterialSphere();
        auto& frame = state.frames[currentFrame];
        auto& target = frame.thumbnails[slot];
        ensureTarget(state, target, allocator, textureSampler, thumbnailSize);
        auto& data = frame.thumbnailMaterials[slot];
        data.scale = glm::vec4(1.0f);
        packMaterialData(data, material);
        frame.pending.set(slot);
        return target.imgui;
    }

    void RenderingServer::recordMaterialSphere(VkCommandBuffer commandBuffer) {
        if (!materialSphere) return;
        auto& state = *materialSphere;
        auto& frame = state.frames[currentFrame];

        const auto record = [&](StudioTarget& target, EntityData& data, float yaw, float pitch) {
            const std::array<float*, textureCount - 1> textures{&data.albedoTint.w, &data.volumeColor.w, &data.advancedPbr.w,
                &data.volumeTextures.x, &data.volumeTextures.y, &data.volumeTextures.w, &data.emissive.w};
            std::array<VkImageView, textureCount> views;
            views[0] = textureImage.view;
            for (uint32_t slot = 1; slot < textureCount; ++slot) {
                float& textureID = *textures[slot - 1];
                const int id = int(textureID);
                const VkImageView view = id > 0 && static_cast<size_t>(id) < textureBank.size()
                    ? textureBank[id].image.view : VK_NULL_HANDLE;
                textureID = view != VK_NULL_HANDLE ? float(slot) : 0.0f;
                views[slot] = view != VK_NULL_HANDLE ? view : views[0];
            }
            const bool materialChanged = !target.hasContent || std::memcmp(&target.lastMaterial, &data, sizeof(data)) != 0;
            const bool cameraChanged = !target.hasContent || target.lastYaw != yaw || target.lastPitch != pitch;
            const bool texturesChanged = !target.bindingsValid || target.textureViews != views;
            if (!materialChanged && !cameraChanged && !texturesChanged) return;

            // Edit only this frame's buffers and descriptor sets, after its fence was waited.
            const VkExtent2D extent{target.output.extent.width, target.output.extent.height};
            if (materialChanged) {
                std::memcpy(target.materialMapping, &data, sizeof(data));
                check(vmaFlushAllocation(allocator, target.material.allocation, 0, VK_WHOLE_SIZE), "could not flush material");
                target.lastMaterial = data;
            }
            if (cameraChanged) {
                const float horizontal = std::cos(pitch);
                const glm::vec3 eye = 3.3f * glm::vec3(std::sin(yaw) * horizontal,
                    -std::cos(yaw) * horizontal, std::sin(pitch));
                auto projection = glm::perspectiveRH_ZO(glm::radians(43.0f), 1.0f, 0.1f, 10.0f);
                projection[1][1] *= -1.0f;
                const StudioCamera camera{
                    projection * glm::lookAt(glm::vec3(0.0f), -eye, glm::vec3(0, 0, 1)),
                    glm::vec4(eye, 1.0f / extent.width)
                };
                std::memcpy(target.cameraMapping, &camera, sizeof(camera));
                check(vmaFlushAllocation(allocator, target.camera.allocation, 0, VK_WHOLE_SIZE), "could not flush camera");
                target.lastYaw = yaw;
                target.lastPitch = pitch;
            }
            if (texturesChanged) {
                std::array<VkDescriptorImageInfo, textureCount> images;
                for (uint32_t slot = 0; slot < textureCount; ++slot) {
                    images[slot] = {materialSampler, views[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                }
                VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                write.dstSet = target.set;
                write.dstBinding = 0;
                write.descriptorCount = textureCount;
                write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                write.pImageInfo = images.data();
                vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
                target.textureViews = views;
                target.bindingsValid = true;
            }

            transitionStudioImage(commandBuffer, target.output.handle,
                target.hasContent ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                target.hasContent ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                target.hasContent ? VK_ACCESS_SHADER_READ_BIT : 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
            VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            attachment.imageView = target.output.view;
            attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
            rendering.renderArea = {{0, 0}, extent};
            rendering.layerCount = 1;
            rendering.colorAttachmentCount = 1;
            rendering.pColorAttachments = &attachment;
            const VkViewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
            vkCmdBeginRendering(commandBuffer, &rendering);
            vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
            vkCmdSetScissor(commandBuffer, 0, 1, &rendering.renderArea);
            vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, state.pipelineLayout, 0, 1, &target.set, 0, nullptr);
            vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, state.background);
            vkCmdDraw(commandBuffer, 3, 1, 0, 0);
            using AlphaMode = CBaseEntity::AlphaMode;
            const auto mode = static_cast<AlphaMode>(int(data.alphaParams.y));
            const bool fastGlass = (int(data.volumeTextures.z) & 2) != 0;
            const bool translucent = mode == AlphaMode::DepthBlend || fastGlass || data.volumeParams.x > 0.0f ||
                mode == AlphaMode::Blend || (mode != AlphaMode::Mask && data.alphaParams.x < 1.0f);
            vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, translucent ? state.translucent : state.opaque);
            vkCmdBindIndexBuffer(commandBuffer, state.indices.handle, 0, VK_INDEX_TYPE_UINT16);
            vkCmdDrawIndexed(commandBuffer, indexCount, 1, 0, 0, 0);
            vkCmdEndRendering(commandBuffer);
            transitionStudioImage(commandBuffer, target.output.handle, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
            target.hasContent = true;
        };

        // Prepare borrows the Inspector selection for this submission. Pack after its controls ran.
        if (const auto* selected = std::exchange(state.requestedEntity, nullptr)) {
            EntityData material{};
            material.pos = glm::vec4(0.0f);
            material.rot = glm::vec4(0.0f);
            material.scale = glm::vec4(1.0f);
            material.sphereBounds = glm::vec4(0.0f);
            packMaterialData(material, *selected);
            record(frame.inspector, material, state.yaw, state.pitch);
        }
        for (std::size_t slot = 0; slot < frame.thumbnails.size(); ++slot) {
            if (frame.pending.test(slot))
                record(frame.thumbnails[slot], frame.thumbnailMaterials[slot], 0.45f, 0.18f);
        }
        frame.pending.reset();
    }

    void RenderingServer::invalidateMaterialSphere() {
        if (!materialSphere) return;
        for (auto& frame : materialSphere->frames) {
            frame.inspector.bindingsValid = false;
            for (auto& target : frame.thumbnails) target.bindingsValid = false;
        }
    }

    void RenderingServer::destroyMaterialSphere() {
        materialSphere.reset();
    }
}
#endif

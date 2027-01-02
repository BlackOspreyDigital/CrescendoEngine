#include "servers/rendering/RenderingServer.hpp"

#include "scene/Scene.hpp"
#include "scene/components/RoadSplineComponent.hpp"
#include "servers/rendering/NativePresentation.hpp"
#include "servers/rendering/vulkan/VulkanUtils.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace Crescendo {
    namespace {
        constexpr VkFormat colorFormat = VK_FORMAT_R8G8B8A8_SRGB;
        constexpr VkFormat depthFormat = VK_FORMAT_D32_SFLOAT;
        constexpr VkShaderStageFlags pushStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        constexpr VkPipelineStageFlags2 depthStages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        using Clock = std::chrono::steady_clock;

        void check(VkResult result, const char* message) {
            if (result != VK_SUCCESS) throw std::runtime_error(message);
        }

        struct AuxiliaryCamera {
            glm::vec3 forward;
            glm::mat4 view;
            glm::mat4 projection;
        };

        bool finite(glm::vec3 v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        std::optional<AuxiliaryCamera> makeCamera(const AuxiliaryViewRequest& request) {
            if (!finite(glm::vec3(request.position)) || !finite(request.forward) || !finite(request.up) ||
                !(request.horizontalFovDegrees > 0.0f && request.horizontalFovDegrees < 180.0f) ||
                !(request.nearClip > 0.0f && request.nearClip < request.farClip && std::isfinite(request.farClip)))
                return std::nullopt;

            const glm::dvec3 forward = glm::normalize(glm::dvec3(request.forward));
            const glm::dvec3 up = glm::normalize(glm::dvec3(request.up));
            const auto side = glm::cross(forward, up);
            if (!(glm::dot(side, side) > 1e-10)) return std::nullopt;

            const double aspect = double(request.width) / request.height;
            const double vertical = 2.0 * std::atan(std::tan(glm::radians(double(request.horizontalFovDegrees)) * 0.5) / aspect);
            glm::mat4 projection = glm::perspectiveRH_ZO(vertical, aspect, double(request.farClip), double(request.nearClip));
            projection[1][1] *= -1.0f;
            if (!std::isfinite(projection[0][0]) || !std::isfinite(projection[1][1]) ||
                !std::isfinite(projection[2][2]) || !std::isfinite(projection[3][2])) return std::nullopt;
            return AuxiliaryCamera{glm::vec3(forward), glm::lookAtRH(glm::vec3(0), glm::vec3(forward), glm::vec3(up)), projection};
        }

        std::array<glm::vec4, 6> frustumPlanes(const glm::mat4& viewProj) {
            const glm::mat4 rows = glm::transpose(viewProj);
            std::array<glm::vec4, 6> planes{rows[3] + rows[0], rows[3] - rows[0], rows[3] + rows[1],
                rows[3] - rows[1], rows[2], rows[3] - rows[2]};
            for (auto& plane : planes) plane = glm::dvec4(plane) / glm::length(glm::dvec3(plane));
            return planes;
        }

        bool intersects(const std::array<glm::vec4, 6>& planes, const MeshResource& mesh,
            const CBaseEntity& entity, glm::vec3 position) {
            if (mesh.boundsHalfExtent.x < 0.0f) return true;
            const glm::mat3 rotation = glm::mat3_cast(entity.Rotation());
            const glm::mat3 inverseRotation = glm::transpose(rotation);
            const auto center = position + rotation * (entity.scale * mesh.boundsCenter);
            const auto halfSize = glm::abs(entity.scale) * mesh.boundsHalfExtent;
            for (const auto& plane : planes) {
                const glm::vec3 normal(plane);
                const float radius = glm::dot(halfSize, glm::abs(inverseRotation * normal));
                if (glm::dot(normal, center) + plane.w < -radius - 0.001f) return false;
            }
            return true;
        }

        struct AuxiliaryTarget {
            NativePresentation* presentation = nullptr;
            VulkanImage color;
            VulkanImage depth;
            VkDescriptorSet display = VK_NULL_HANDLE;
            uint64_t lastUse = 0;
            bool rendered = false;
            bool nearestSampler = false;

            AuxiliaryTarget() = default;
            AuxiliaryTarget(AuxiliaryTarget&& other) noexcept { *this = std::move(other); }
            AuxiliaryTarget& operator=(AuxiliaryTarget&& other) noexcept {
                unregister();
                presentation = std::exchange(other.presentation, nullptr);
                color = std::move(other.color);
                depth = std::move(other.depth);
                display = std::exchange(other.display, VK_NULL_HANDLE);
                lastUse = std::exchange(other.lastUse, 0);
                rendered = std::exchange(other.rendered, false);
                nearestSampler = std::exchange(other.nearestSampler, false);
                return *this;
            }
            ~AuxiliaryTarget() { unregister(); }

            void unregister() {
                if (display) presentation->UnregisterTexture(display);
            }
        };

        VulkanBuffer mappedBuffer(VmaAllocator allocator, VkDeviceSize size, VkBufferUsageFlags usage, void*& mapping) {
            VulkanBuffer buffer(allocator, size, usage, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
            check(vmaMapMemory(allocator, buffer.allocation, &mapping), "could not map frame buffer");
            return buffer;
        }

        struct AuxiliaryFrame {
            VulkanBuffer uniforms;
            VulkanBuffer entities;
            GlobalUniforms* mappedUniforms = nullptr;
            EntityData* mappedEntities = nullptr;
            VkDescriptorSet set = VK_NULL_HANDLE;
            uint64_t timingSubmit = 0;
        };

        struct AuxiliaryResources {
            explicit AuxiliaryResources(VkDevice device) : device(device) {}
            ~AuxiliaryResources() {
                if (queries) vkDestroyQueryPool(device, queries, nullptr);
                if (sky) vkDestroyPipeline(device, sky, nullptr);
                if (opaque) vkDestroyPipeline(device, opaque, nullptr);
                if (translucent) vkDestroyPipeline(device, translucent, nullptr);
                if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
                if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
                if (setLayout) vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
                if (displaySampler) vkDestroySampler(device, displaySampler, nullptr);
                if (displaySamplerNearest) vkDestroySampler(device, displaySamplerNearest, nullptr);
            }
            AuxiliaryResources(const AuxiliaryResources&) = delete;
            AuxiliaryResources& operator=(const AuxiliaryResources&) = delete;

            VkDevice device;
            VkDescriptorPool pool = VK_NULL_HANDLE;
            VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
            VkPipelineLayout layout = VK_NULL_HANDLE;
            VkPipeline sky = VK_NULL_HANDLE;
            VkPipeline opaque = VK_NULL_HANDLE;
            VkPipeline translucent = VK_NULL_HANDLE;
            VkSampler displaySampler = VK_NULL_HANDLE;
            VkSampler displaySamplerNearest = VK_NULL_HANDLE;
            VkQueryPool queries = VK_NULL_HANDLE;
            uint32_t timestampBits = 0;
            float timestampPeriod = 0.0f;

            void createPipeline(VkShaderModule vertex, VkShaderModule fragment, bool isSky, bool blend, VkPipeline& pipeline) {
                const VkSpecializationMapEntry map{0, 0, sizeof(VkBool32)};
                const VkBool32 enable = isSky || blend;
                const VkSpecializationInfo specialization{1, &map, sizeof(enable), &enable};
                const VkPipelineShaderStageCreateInfo stages[] = {
                    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex, "main", nullptr},
                    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragment, "main", &specialization}
                };
                const auto binding = Vertex::getBindingDescription();
                const auto attributes = Vertex::getAttributeDescriptions();
                VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
                if (!isSky) {
                    vertexInput.vertexBindingDescriptionCount = 1;
                    vertexInput.pVertexBindingDescriptions = &binding;
                    vertexInput.vertexAttributeDescriptionCount = uint32_t(attributes.size());
                    vertexInput.pVertexAttributeDescriptions = attributes.data();
                }
                VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
                assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
                VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
                viewport.viewportCount = viewport.scissorCount = 1;
                VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
                raster.polygonMode = VK_POLYGON_MODE_FILL;
                raster.cullMode = VK_CULL_MODE_NONE;
                raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
                raster.lineWidth = 1.0f;
                VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
                samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
                VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
                depth.depthTestEnable = !isSky;
                depth.depthWriteEnable = !isSky && !blend;
                depth.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
                VkPipelineColorBlendAttachmentState attachment{};
                attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
                attachment.blendEnable = blend;
                attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                attachment.colorBlendOp = VK_BLEND_OP_ADD;
                attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
                attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                attachment.alphaBlendOp = VK_BLEND_OP_ADD;
                VkPipelineColorBlendStateCreateInfo color{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
                color.attachmentCount = 1;
                color.pAttachments = &attachment;
                const VkDynamicState dynamics[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                    VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE};
                VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
                dynamic.dynamicStateCount = isSky ? 2 : uint32_t(std::size(dynamics));
                dynamic.pDynamicStates = dynamics;
                VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
                rendering.colorAttachmentCount = 1;
                rendering.pColorAttachmentFormats = &colorFormat;
                rendering.depthAttachmentFormat = depthFormat;
                VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
                info.stageCount = uint32_t(std::size(stages));
                info.pStages = stages;
                info.pVertexInputState = &vertexInput;
                info.pInputAssemblyState = &assembly;
                info.pViewportState = &viewport;
                info.pRasterizationState = &raster;
                info.pMultisampleState = &samples;
                info.pDepthStencilState = &depth;
                info.pColorBlendState = &color;
                info.pDynamicState = &dynamic;
                info.layout = layout;
                check(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline),
                    "could not create scene pipeline");
            }

            void initialize(uint32_t textureCount, uint32_t frameCount) {
                const VkDescriptorSetLayoutBinding bindings[] = {
                    {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, textureCount, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                    {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                    {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, pushStages, nullptr},
                    {3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, pushStages, nullptr},
                    {7, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}
                };
                VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
                setInfo.bindingCount = uint32_t(std::size(bindings));
                setInfo.pBindings = bindings;
                check(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout), "could not create descriptor set layout");
                const VkPushConstantRange push{pushStages, 0, sizeof(SkyboxPushConsts)};
                VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
                layoutInfo.setLayoutCount = 1;
                layoutInfo.pSetLayouts = &setLayout;
                layoutInfo.pushConstantRangeCount = 1;
                layoutInfo.pPushConstantRanges = &push;
                check(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &layout), "could not create pipeline layout");

                const VkDescriptorPoolSize sizes[] = {
                    {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, (textureCount + 2) * frameCount},
                    {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, frameCount},
                    {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, frameCount}
                };
                VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
                poolInfo.maxSets = frameCount;
                poolInfo.poolSizeCount = uint32_t(std::size(sizes));
                poolInfo.pPoolSizes = sizes;
                check(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool), "could not create descriptor pool");

                VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
                sampler.minFilter = sampler.magFilter = VK_FILTER_LINEAR;
                sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                check(vkCreateSampler(device, &sampler, nullptr, &displaySampler), "could not create HUD sampler");
                sampler.minFilter = sampler.magFilter = VK_FILTER_NEAREST;
                check(vkCreateSampler(device, &sampler, nullptr, &displaySamplerNearest), "could not create nearest HUD sampler");

                const ShaderModule skyVertex(device, "shaders/sky.vert.spv");
                const ShaderModule skyFragment(device, "shaders/sky.frag.spv");
                createPipeline(skyVertex.module, skyFragment.module, true, false, sky);
                const ShaderModule sceneVertex(device, "shaders/shader.vert.spv");
                const ShaderModule sceneFragment(device, "shaders/material_auxiliary.frag.spv");
                createPipeline(sceneVertex.module, sceneFragment.module, false, false, opaque);
                createPipeline(sceneVertex.module, sceneFragment.module, false, true, translucent);
            }

            void initializeQueries(VkPhysicalDevice physicalDevice, uint32_t graphicsFamily,
                uint32_t frameCount, float period) {
                uint32_t count = 0;
                vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, nullptr);
                std::vector<VkQueueFamilyProperties> families(count);
                vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, families.data());
                timestampBits = families[graphicsFamily].timestampValidBits;
                timestampPeriod = period;
                if (timestampBits == 0) return;
                VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
                info.queryType = VK_QUERY_TYPE_TIMESTAMP;
                info.queryCount = frameCount * 2;
                if (vkCreateQueryPool(device, &info, nullptr, &queries) != VK_SUCCESS) queries = VK_NULL_HANDLE;
            }

            void prepareFrame(AuxiliaryFrame& frame, VmaAllocator allocator, size_t entityCapacity) const {
                if (frame.set) return;
                void* uniforms = nullptr;
                void* entities = nullptr;
                const VkDeviceSize entityBytes = sizeof(EntityData) * entityCapacity;
                auto uniformBuffer = mappedBuffer(allocator, sizeof(GlobalUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, uniforms);
                auto entityBuffer = mappedBuffer(allocator, entityBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, entities);

                VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
                allocation.descriptorPool = pool;
                allocation.descriptorSetCount = 1;
                allocation.pSetLayouts = &setLayout;
                VkDescriptorSet set = VK_NULL_HANDLE;
                check(vkAllocateDescriptorSets(device, &allocation, &set), "could not allocate frame descriptor set");
                const VkDescriptorBufferInfo objectInfo{entityBuffer.handle, 0, entityBytes};
                const VkDescriptorBufferInfo uniformInfo{uniformBuffer.handle, 0, sizeof(GlobalUniforms)};
                const VkWriteDescriptorSet writes[] = {
                    {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 2, 0, 1,
                        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &objectInfo, nullptr},
                    {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 3, 0, 1,
                        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &uniformInfo, nullptr}
                };
                vkUpdateDescriptorSets(device, uint32_t(std::size(writes)), writes, 0, nullptr);
                frame.uniforms = std::move(uniformBuffer);
                frame.entities = std::move(entityBuffer);
                frame.mappedUniforms = static_cast<GlobalUniforms*>(uniforms);
                frame.mappedEntities = static_cast<EntityData*>(entities);
                frame.set = set;
            }
        };

        struct AuxiliaryDraw {
            uint32_t mesh;
            uint32_t entity;
            VkCullModeFlags cull;
            VkFrontFace front;
            double depth;
        };

        VkImageMemoryBarrier2 imageBarrier(VkImage image, VkImageAspectFlags aspect, VkImageLayout before,
            VkImageLayout after, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
            VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
            VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            barrier.srcStageMask = srcStage;
            barrier.srcAccessMask = srcAccess;
            barrier.dstStageMask = dstStage;
            barrier.dstAccessMask = dstAccess;
            barrier.oldLayout = before;
            barrier.newLayout = after;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = image;
            barrier.subresourceRange = {aspect, 0, 1, 0, 1};
            return barrier;
        }

        void transition(VkCommandBuffer cmd, uint32_t count, const VkImageMemoryBarrier2* barriers) {
            VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            info.imageMemoryBarrierCount = count;
            info.pImageMemoryBarriers = barriers;
            vkCmdPipelineBarrier2(cmd, &info);
        }
    }

    struct AuxiliaryViewState {
        AuxiliaryViewState(VkPhysicalDevice physicalDevice, uint32_t frameCount) : frames(frameCount) {
            vkGetPhysicalDeviceProperties(physicalDevice, &properties);
            retired.reserve(frameCount);
        }

        VkPhysicalDeviceProperties properties{};
        std::optional<AuxiliaryResources> resources;
        std::vector<AuxiliaryFrame> frames;
        AuxiliaryTarget target;
        std::vector<AuxiliaryTarget> retired;
        std::vector<AuxiliaryDraw> opaque;
        std::vector<AuxiliaryDraw> translucent;
        AuxiliaryCamera camera{};
        AuxiliaryViewStats stats{};
        uint64_t recordSubmit = 0;
        uint64_t gpuStatsSubmit = 0;
        double prepareMilliseconds = 0.0;
        bool warned = false;

        void retireTarget(uint64_t completed) {
            if (target.lastUse > completed) retired.push_back(std::move(target));
            else target = AuxiliaryTarget{};
        }

        void collect(VkDevice device, uint32_t frameIndex, uint64_t completed) {
            retired.erase(std::remove_if(retired.begin(), retired.end(),
                [&](const auto& entry) { return entry.lastUse <= completed; }), retired.end());
            auto& frame = frames[frameIndex];
            const uint64_t timingSubmit = frame.timingSubmit;
            if (timingSubmit == 0 || timingSubmit > completed) return;
            frame.timingSubmit = 0;
            if (timingSubmit <= gpuStatsSubmit) return;

            uint64_t ticks[2];
            if (vkGetQueryPoolResults(device, resources->queries, frameIndex * 2, 2, sizeof(ticks), ticks,
                sizeof(ticks[0]), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
                uint64_t elapsed = ticks[1] - ticks[0];
                if (resources->timestampBits < 64) elapsed &= (uint64_t(1) << resources->timestampBits) - 1;
                stats.gpuMilliseconds = double(elapsed) * resources->timestampPeriod * 1e-6;
                gpuStatsSubmit = timingSubmit;
            }
        }
    };

    void AuxiliaryViewStateDeleter::operator()(AuxiliaryViewState* state) const noexcept { delete state; }

    void RenderingServer::prepareAuxiliaryView(const AuxiliaryViewRequest& request, uint64_t drawSerial) {
        const auto start = Clock::now();
        const bool active = presentationInitialized && request.width && request.height;
        if (auxiliaryView) {
            auxiliaryView->collect(device, currentFrame, completedSubmitSerial);
            auxiliaryView->recordSubmit = 0;
            if (!active) auxiliaryView->retireTarget(completedSubmitSerial);
        }
        if (!active) return;

        try {
            if (!auxiliaryView) auxiliaryView.reset(new AuxiliaryViewState(physicalDevice, MAX_FRAMES_IN_FLIGHT));
            auto& state = *auxiliaryView;
            const bool nearestDisplay = retroSettings.enabled && retroSettings.nearestUpscaling;
            const bool sameSize = state.target.color.extent.width == request.width &&
                state.target.color.extent.height == request.height &&
                state.target.nearestSampler == nearestDisplay;
            if (!sameSize || request.refresh || !state.target.rendered) {
                const auto& limits = state.properties.limits;
                const auto camera = request.width <= std::min({limits.maxImageDimension2D, limits.maxFramebufferWidth,
                    limits.maxViewportDimensions[0]}) &&
                    request.height <= std::min({limits.maxImageDimension2D, limits.maxFramebufferHeight,
                        limits.maxViewportDimensions[1]})
                    ? makeCamera(request) : std::nullopt;
                if (camera) {
                    if (!state.resources) {
                        auto& resources = state.resources.emplace(device);
                        try {
                            state.opaque.reserve(MAX_ENTITIES);
                            state.translucent.reserve(MAX_ENTITIES);
                            resources.initialize(MAX_TEXTURES, MAX_FRAMES_IN_FLIGHT);
                        } catch (const std::exception&) {
                            state.resources.reset();
                            throw;
                        }
                        const auto indices = findQueueFamilies(physicalDevice);
                        resources.initializeQueries(physicalDevice, indices.graphicsFamily.value(), MAX_FRAMES_IN_FLIGHT,
                            limits.timestampPeriod);
                    }
                    state.resources->prepareFrame(state.frames[currentFrame], allocator, MAX_ENTITIES);
                    if (!sameSize) {
                        AuxiliaryTarget target;
                        target.presentation = presentation.get();
                        target.color = VulkanImage(allocator, device, request.width, request.height, colorFormat,
                            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
                        target.depth = VulkanImage(allocator, device, request.width, request.height, depthFormat,
                            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
                        target.nearestSampler = nearestDisplay;
                        const auto sampler = nearestDisplay ? state.resources->displaySamplerNearest
                                                            : state.resources->displaySampler;
                        target.display = presentation->RegisterTexture(sampler, target.color.view);
                        if (!target.display) throw std::runtime_error("could not register HUD texture");
                        state.retireTarget(completedSubmitSerial);
                        state.target = std::move(target);
                    }
                    state.camera = *camera;
                    state.recordSubmit = drawSerial;
                    state.warned = false;
                    state.prepareMilliseconds = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
                }
            }
        } catch (const std::exception& error) {
            if (!auxiliaryView || !std::exchange(auxiliaryView->warned, true))
                std::cerr << "[Auxiliary view] " << error.what() << '\n';
        }

        // The HUD can read even when this frame does not refresh the target.
        if (auxiliaryView && (auxiliaryView->target.rendered || auxiliaryView->recordSubmit))
            auxiliaryView->target.lastUse = drawSerial;
    }

    void RenderingServer::recordAuxiliaryView(VkCommandBuffer cmd, const AuxiliaryViewRequest& request,
        const Scene& scene, const GlobalUniforms& source, glm::dvec3 sourceCameraPosition,
        const SceneLightSources& sources) {
        if (!auxiliaryView || !auxiliaryView->recordSubmit) return;
        const auto start = Clock::now();
        auto& state = *auxiliaryView;
        auto& target = state.target;
        auto& frame = state.frames[currentFrame];
        const auto& resources = *state.resources;
        const auto extent = target.color.extent;
        const auto& camera = state.camera;
        const glm::mat4 viewProj = camera.projection * camera.view;
        const auto planes = frustumPlanes(viewProj);
        const bool hasExclusions = request.excluded && request.excludedCount;
        const auto excludedEnd = hasExclusions ? request.excluded + request.excludedCount : request.excluded;
        const auto isExcluded = [&](const CBaseEntity* entity) {
            return entity && std::find(request.excluded, excludedEnd, entity) != excludedEnd;
        };
        const auto copyLights = [&](float count, const auto& owners, const auto& copy) {
            size_t kept = 0;
            for (size_t i = 0; i < size_t(count); ++i) {
                if (!hasExclusions || !isExcluded(owners[i])) copy(kept++, i);
            }
            return float(kept);
        };

        auto& globals = *frame.mappedUniforms;
        globals.viewProj = viewProj;
        globals.cameraPos = glm::vec4(glm::vec3(request.position), 1.0f);
        globals.params = {source.params.x, source.params.y, postProcessSettings.exposure, postProcessSettings.gamma};
        const uint32_t retroEffects = retroSettings.enabled
            ? (retroSettings.orderedDither ? 1u : 0u) | (retroSettings.quantize5Bit ? 2u : 0u) : 0u;
        globals.lightingDiagnostics = glm::uvec4(0u, retroEffects, 0u, 0u);
        globals.sunDirection = source.sunDirection;
        globals.sunColor = source.sunColor;
        globals.skyColor = source.skyColor;
        globals.groundColor = source.groundColor;
        globals.fogColor = source.fogColor;
        globals.fogParams = source.fogParams;
        globals.fogOfWarParams = source.fogOfWarParams;
        // Fog-clear sources already store absolute world positions.
        std::copy_n(source.fogClearSources, int(source.fogOfWarParams.x), globals.fogClearSources);
        globals.cloudAtlas = source.cloudAtlas;
        globals.cloudAtmosphere = source.cloudAtmosphere;
        globals.cloudDeck = source.cloudDeck;
        globals.cloudUp = source.cloudUp;
        globals.cloudTangent = source.cloudTangent;
        globals.cloudBitangent = source.cloudBitangent;
        const glm::dvec3 cameraDelta = sourceCameraPosition - request.position;
        const auto relative = [&](glm::vec4 position) {
            return glm::vec4(glm::vec3(glm::dvec3(position) + cameraDelta), position.w);
        };
        // Keep the same light order while compacting excluded owners out of the packet.
        // Point lights and their spot-cone records must always share the compacted index.
        globals.pointLightParams = glm::vec4(copyLights(source.pointLightParams.x, sources.pointLights,
            [&](size_t dst, size_t src) {
                auto light = source.pointLights[src];
                light.positionAndRadius = relative(light.positionAndRadius);
                globals.pointLights[dst] = light;
                globals.spotCones[dst] = source.spotCones[src];
            }), 0.0f, 0.0f, 0.0f);
        globals.areaLightParams = glm::vec4(copyLights(source.areaLightParams.x, sources.areaLights,
            [&](size_t dst, size_t src) {
                auto light = source.areaLights[src];
                light.center = relative(light.center);
                light.center.w = 0.0f;
                globals.areaLights[dst] = light;
            }), 0.0f, 0.0f, 0.0f);
        const float probes = copyLights(source.ambientProbeParams.x, sources.ambientProbes,
            [&](size_t dst, size_t src) {
                auto probe = source.ambientProbes[src];
                probe.centerAndBlend = relative(probe.centerAndBlend);
                globals.ambientProbes[dst] = probe;
            });
        const float shelters = copyLights(source.ambientProbeParams.y, sources.weatherShelters,
            [&](size_t dst, size_t src) {
                auto shelter = source.weatherShelters[src];
                shelter.center = relative(shelter.center);
                globals.weatherShelters[dst] = shelter;
            });
        globals.ambientProbeParams = {probes, shelters, source.ambientProbeParams.z, 0.0f};
        check(vmaFlushAllocation(allocator, frame.uniforms.allocation, 0, sizeof(GlobalUniforms)), "could not flush auxiliary scene uniforms");

        state.opaque.clear();
        state.translucent.clear();
        uint32_t entityCount = 0;
        const auto collect = [&](CBaseEntity* entity) {
            if (!entity || entityCount == MAX_ENTITIES || !entity->visible || entity->projectMaterial ||
                size_t(entity->modelIndex) >= meshes.size() || entity->className == "prop_water") return;
            const auto& mesh = meshes[entity->modelIndex];
            if (!mesh.vertexBuffer.handle || !mesh.indexBuffer.handle || mesh.indexCount == 0) return;
            using AlphaMode = CBaseEntity::AlphaMode;
            const bool masked = entity->alphaMode == AlphaMode::Mask;
            if (entity->alpha <= 0.0f || (masked && entity->alpha < entity->alphaCutoff)) return;
            if (hasExclusions && isExcluded(entity)) return;

            const glm::dvec3 offset = entity->origin - request.position;
            const glm::vec3 position(offset);
            if (!finite(position) || !intersects(planes, mesh, *entity, position)) return;

            const bool depthBlend = entity->alphaMode == AlphaMode::DepthBlend;
            const bool blended = depthBlend || entity->alphaMode == AlphaMode::Blend || entity->fastGlass ||
                entity->transmission > 0.0f || (!masked && entity->alpha < 1.0f);
            const bool twoSided = entity->doubleSided && !(entity->gltfOptics && entity->thickness > 0.0f && !depthBlend);
            const auto& scale = entity->scale;
            if (scale.x == 0.0f || scale.y == 0.0f || scale.z == 0.0f) return;
            const bool mirrored = ((scale.x < 0.0f) != (scale.y < 0.0f)) != (scale.z < 0.0f);
            AuxiliaryDraw draw{uint32_t(entity->modelIndex), entityCount,
                twoSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT,
                mirrored ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE, 0.0};
            packSceneEntity(frame.mappedEntities[entityCount++], *entity, position);
            if (!blended || (depthBlend && entity->alpha >= 0.98f)) state.opaque.push_back(draw);
            if (blended) {
                draw.depth = glm::dot(offset, glm::dvec3(camera.forward));
                state.translucent.push_back(draw);
            }
        };
        for (auto* entity : scene.entities) collect(entity);
        for (auto* entity : scene.entities) {
            if (!entity || entity->className != "road_spline") continue;
            const auto* road = entity->GetComponent<RoadSplineComponent>();
            if (!road) continue;
            for (const auto& fixture : road->LightFixtures()) collect(fixture.get());
        }
        if (entityCount) check(vmaFlushAllocation(allocator, frame.entities.allocation, 0,
            sizeof(EntityData) * entityCount), "could not flush auxiliary scene entities");
        std::sort(state.translucent.begin(), state.translucent.end(), [](const auto& a, const auto& b) {
            if (a.depth != b.depth) return a.depth > b.depth;
            return a.entity < b.entity;
        });

        // Borrow the current material bank and sky bindings, not the main view's
        // buffers or intermediate images. This frame's descriptor is no longer in flight.
        const auto sourceSet = mainRenderView.frames.sceneDescriptorSets[currentFrame];
        const VkCopyDescriptorSet copies[] = {
            {VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, nullptr, sourceSet, 0, 0, frame.set, 0, 0, MAX_TEXTURES},
            {VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, nullptr, sourceSet, 1, 0, frame.set, 1, 0, 1},
            {VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, nullptr, sourceSet, 7, 0, frame.set, 7, 0, 1}
        };
        vkUpdateDescriptorSets(device, 0, nullptr, uint32_t(std::size(copies)), copies);

        const uint32_t query = currentFrame * 2;
        if (resources.queries) vkCmdResetQueryPool(cmd, resources.queries, query, 2);
        const auto colorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        const auto depthLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        const VkImageMemoryBarrier2 attachments[] = {
            // Previous HUD draws on this queue may still sample the same target.
            imageBarrier(target.color.handle, VK_IMAGE_ASPECT_COLOR_BIT,
                target.rendered ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED, colorLayout,
                target.rendered ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_2_NONE,
                target.rendered ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
            imageBarrier(target.depth.handle, VK_IMAGE_ASPECT_DEPTH_BIT,
                target.rendered ? depthLayout : VK_IMAGE_LAYOUT_UNDEFINED, depthLayout,
                target.rendered ? depthStages : VK_PIPELINE_STAGE_2_NONE,
                target.rendered ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : VK_ACCESS_2_NONE,
                depthStages, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT)
        };
        transition(cmd, uint32_t(std::size(attachments)), attachments);
        if (resources.queries) vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, resources.queries, query);

        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView = target.color.view;
        color.imageLayout = colorLayout;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        depth.imageView = target.depth.view;
        depth.imageLayout = depthLayout;
        depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth.clearValue.depthStencil = {0.0f, 0};
        VkRenderingInfo render{VK_STRUCTURE_TYPE_RENDERING_INFO};
        render.renderArea = {{0, 0}, extent};
        render.layerCount = 1;
        render.colorAttachmentCount = 1;
        render.pColorAttachments = &color;
        render.pDepthAttachment = &depth;
        vkCmdBeginRendering(cmd, &render);
        const VkViewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &render.renderArea);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, resources.layout, 0, 1, &frame.set, 0, nullptr);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, resources.sky);
        const SkyboxPushConsts sky{glm::inverse(viewProj), source.cloudAtmosphere};
        vkCmdPushConstants(cmd, resources.layout, pushStages, 0, sizeof(sky), &sky);
        vkCmdDraw(cmd, 3, 1, 0, 0);

        const MeshResource* boundMesh = nullptr;
        VkCullModeFlags cull = VK_CULL_MODE_FRONT_AND_BACK;
        VkFrontFace front = VK_FRONT_FACE_MAX_ENUM;
        const auto drawGroup = [&](const std::vector<AuxiliaryDraw>& group, VkPipeline pipeline) {
            if (group.empty()) return;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            for (const auto& draw : group) {
                if (draw.cull != cull) vkCmdSetCullMode(cmd, cull = draw.cull);
                if (draw.front != front) vkCmdSetFrontFace(cmd, front = draw.front);
                const auto& mesh = meshes[draw.mesh];
                if (&mesh != boundMesh) {
                    constexpr VkDeviceSize first = 0;
                    vkCmdBindVertexBuffers(cmd, 0, 1, &mesh.vertexBuffer.handle, &first);
                    vkCmdBindIndexBuffer(cmd, mesh.indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);
                    boundMesh = &mesh;
                }
                const PushConsts push{draw.entity};
                vkCmdPushConstants(cmd, resources.layout, pushStages, 0, sizeof(push), &push);
                vkCmdDrawIndexed(cmd, mesh.indexCount, 1, 0, 0, 0);
            }
        };
        drawGroup(state.opaque, resources.opaque);
        drawGroup(state.translucent, resources.translucent);
        vkCmdEndRendering(cmd);
        if (resources.queries) {
            vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, resources.queries, query + 1);
            frame.timingSubmit = state.recordSubmit;
        }
        const auto sampled = imageBarrier(target.color.handle, VK_IMAGE_ASPECT_COLOR_BIT, colorLayout,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transition(cmd, 1, &sampled);

        target.rendered = true;
        state.recordSubmit = 0;
        state.stats.cpuMilliseconds = state.prepareMilliseconds + std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        state.stats.drawCount = uint32_t(state.opaque.size() + state.translucent.size() + 1);
        ++state.stats.updates;
    }

    AuxiliaryViewImage RenderingServer::GetAuxiliaryViewImage() const {
        if (!auxiliaryView || !(auxiliaryView->target.rendered || auxiliaryView->recordSubmit)) return {};
        const auto& target = auxiliaryView->target;
        return {reinterpret_cast<void*>(target.display), target.color.extent.width, target.color.extent.height};
    }

    AuxiliaryViewStats RenderingServer::GetAuxiliaryViewStats() const {
        return auxiliaryView ? auxiliaryView->stats : AuxiliaryViewStats{};
    }

    void RenderingServer::destroyAuxiliaryView() { auxiliaryView.reset(); }
}

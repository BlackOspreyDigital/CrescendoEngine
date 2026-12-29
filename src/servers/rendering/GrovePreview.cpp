#ifndef __EMSCRIPTEN__
#include "servers/rendering/GrovePreview.hpp"
#include "servers/rendering/NativePresentation.hpp"
#include "servers/rendering/RenderingServer.hpp"
#include "servers/rendering/vulkan/VulkanUtils.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

namespace Crescendo {
namespace {

constexpr uint32_t previewDefaultSize = 512;
constexpr uint32_t previewMinSize = 64;
constexpr uint32_t previewMaxSize = 2048;
constexpr VkFormat previewFormat = VK_FORMAT_R8G8B8A8_SRGB;
constexpr VkFormat previewDepthFormat = VK_FORMAT_D32_SFLOAT;
constexpr uint32_t previewTextureSlots = 17; // 16 materials + white fallback or no-texture slot.

enum class PreviewPipelineKind {
    Fill,
    Wireframe,
    Grid,
};

struct GrovePreviewPush {
    glm::mat4 viewProj;
    glm::vec4 baseColor;
    glm::vec4 params;   // x texture slot, y alpha cutoff, z flags, w wind time
    glm::vec4 lightDir; // xyz normalized light direction
    glm::vec4 effects;  // x wind strength, y ambient, z/w reserved
};
static_assert(sizeof(GrovePreviewPush) == 128);

void Check(VkResult result, const char* action) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string("Grove preview: ") + action);
}

void Transition(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, VkImageLayout oldLayout,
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
    barrier.subresourceRange = {aspect, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

void CreatePipeline(GrovePreviewState& state, PreviewPipelineKind kind, VkPipeline& pipeline) {
    ShaderModule vertex(state.device, "shaders/grove_preview.vert.spv");
    ShaderModule fragment(state.device, "shaders/grove_preview.frag.spv");
    VkPipelineShaderStageCreateInfo stages[2]{
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex.module, "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragment.module, "main"},
    };
    const auto binding = Vertex::getBindingDescription();
    const auto attributes = Vertex::getAttributeDescriptions();
    VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertexInput.vertexBindingDescriptionCount = 1;
    vertexInput.pVertexBindingDescriptions = &binding;
    vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size());
    vertexInput.pVertexAttributeDescriptions = attributes.data();

    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = kind == PreviewPipelineKind::Grid ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST
                                                          : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rasterizer.polygonMode = kind == PreviewPipelineKind::Wireframe ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.lineWidth = 1.0f;
    if (kind == PreviewPipelineKind::Wireframe) {
        rasterizer.depthBiasEnable = VK_FALSE;
    }

    VkPipelineMultisampleStateCreateInfo multisampling{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = kind == PreviewPipelineKind::Grid ? VK_FALSE : VK_TRUE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                           VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo colorBlend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments = &blend;

    constexpr VkDynamicState dynamicStates[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = static_cast<uint32_t>(std::size(dynamicStates));
    dynamic.pDynamicStates = dynamicStates;

    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &previewFormat;
    rendering.depthAttachmentFormat = previewDepthFormat;

    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &rasterizer;
    info.pMultisampleState = &multisampling;
    info.pDepthStencilState = &depthStencil;
    info.pColorBlendState = &colorBlend;
    info.pDynamicState = &dynamic;
    info.layout = state.pipelineLayout;
    Check(vkCreateGraphicsPipelines(state.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline),
          "could not create tree preview pipeline");
}

void EnsurePreviewResources(GrovePreviewState& state) {
    if (state.fillPipeline != VK_NULL_HANDLE) return;
    const VkDescriptorSetLayoutBinding binding{
        0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, previewTextureSlots, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = 1;
    setInfo.pBindings = &binding;
    Check(vkCreateDescriptorSetLayout(state.device, &setInfo, nullptr, &state.setLayout),
          "could not create descriptor layout");
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &state.setLayout;
    VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GrovePreviewPush)};
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &range;
    Check(vkCreatePipelineLayout(state.device, &layoutInfo, nullptr, &state.pipelineLayout),
          "could not create pipeline layout");
    CreatePipeline(state, PreviewPipelineKind::Fill, state.fillPipeline);
    CreatePipeline(state, PreviewPipelineKind::Wireframe, state.linePipeline);
    CreatePipeline(state, PreviewPipelineKind::Grid, state.gridPipeline);

    const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                         static_cast<uint32_t>(state.frames.size()) * previewTextureSlots};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = static_cast<uint32_t>(state.frames.size());
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    Check(vkCreateDescriptorPool(state.device, &poolInfo, nullptr, &state.pool),
          "could not create preview descriptor pool");
}

void BuildGridBuffer(VmaAllocator allocator, GrovePreviewState& state) {
    if (state.gridBuilt) return;
    state.gridBuilt = true;
    constexpr int halfExtent = 20;
    std::vector<Vertex> minor;
    std::vector<Vertex> major;
    const auto addLine = [](std::vector<Vertex>& target, float x0, float y0, float x1, float y1) {
        Vertex a{};
        a.pos = {x0, y0, 0.0f};
        a.normal = {0.0f, 0.0f, 1.0f};
        Vertex b{};
        b.pos = {x1, y1, 0.0f};
        b.normal = {0.0f, 0.0f, 1.0f};
        target.push_back(a);
        target.push_back(b);
    };
    for (int i = -halfExtent; i <= halfExtent; ++i) {
        auto& target = (i % 5 == 0) ? major : minor;
        addLine(target, static_cast<float>(i), -static_cast<float>(halfExtent),
                static_cast<float>(i), static_cast<float>(halfExtent));
        addLine(target, -static_cast<float>(halfExtent), static_cast<float>(i),
                static_cast<float>(halfExtent), static_cast<float>(i));
    }
    state.gridMinorVertexCount = static_cast<uint32_t>(minor.size());
    state.gridMajorVertexStart = state.gridMinorVertexCount;
    state.gridMajorVertexCount = static_cast<uint32_t>(major.size());
    std::vector<Vertex> combined;
    combined.reserve(minor.size() + major.size());
    combined.insert(combined.end(), minor.begin(), minor.end());
    combined.insert(combined.end(), major.begin(), major.end());
    if (combined.empty()) return;
    state.gridVertices = VulkanBuffer(allocator, combined.size() * sizeof(Vertex),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    void* mapped = nullptr;
    Check(vmaMapMemory(allocator, state.gridVertices.allocation, &mapped), "could not map preview grid buffer");
    std::memcpy(mapped, combined.data(), combined.size() * sizeof(Vertex));
    Check(vmaFlushAllocation(allocator, state.gridVertices.allocation, 0, VK_WHOLE_SIZE),
          "could not flush preview grid buffer");
    vmaUnmapMemory(allocator, state.gridVertices.allocation);
}

uint32_t FindGroupName(const std::vector<std::string>& names, const std::string& name) {
    if (name.empty()) return 0xffffffffu;
    for (uint32_t i = 0; i < names.size(); ++i) {
        if (names[i] == name) return i;
    }
    return 0xffffffffu;
}

} // namespace

GrovePreviewState::GrovePreviewState(VkDevice device, NativePresentation& presentation, std::size_t frameCount)
    : device(device), presentation(presentation), frames(frameCount) {}

GrovePreviewState::~GrovePreviewState() {
    for (auto& frame : frames) {
        if (frame.displaySet != VK_NULL_HANDLE) presentation.UnregisterTexture(frame.displaySet);
    }
    for (auto& retired : retiredTargets) {
        if (retired.displaySet != VK_NULL_HANDLE) presentation.UnregisterTexture(retired.displaySet);
        retired.color.destroy();
        retired.depth.destroy();
    }
    retiredTargets.clear();
    gridVertices.destroy();
    if (fillPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, fillPipeline, nullptr);
    if (linePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, linePipeline, nullptr);
    if (gridPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, gridPipeline, nullptr);
    if (pipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
    if (pool != VK_NULL_HANDLE) vkDestroyDescriptorPool(device, pool, nullptr);
    if (setLayout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
}

VkDescriptorSet RenderingServer::requestGroveTreePreview(uint64_t contentHash, const Grove::ProceduralLodData* lod,
                                                         const std::vector<Grove::ProceduralMaterial>* materials,
                                                         float yaw, float pitch, float distance,
                                                         const glm::vec3& target, bool wireframe) {
    GrovePreviewRenderOptions options;
    options.width = previewDefaultSize;
    options.height = previewDefaultSize;
    options.wireframe = wireframe;
    options.showGrid = false;
    return requestGroveTreePreview(contentHash, lod, materials, yaw, pitch, distance, target, options);
}

VkDescriptorSet RenderingServer::requestGroveTreePreview(uint64_t contentHash, const Grove::ProceduralLodData* lod,
                                                         const std::vector<Grove::ProceduralMaterial>* materials,
                                                         float yaw, float pitch, float distance,
                                                         const glm::vec3& target,
                                                         const GrovePreviewRenderOptions& options) {
    if (!presentation || device == VK_NULL_HANDLE) return VK_NULL_HANDLE;
    if (!grovePreview) grovePreview = std::make_unique<GrovePreviewState>(device, *presentation, MAX_FRAMES_IN_FLIGHT);
    auto& state = *grovePreview;
    EnsurePreviewResources(state);

    uint32_t width = options.width == 0 ? previewDefaultSize : options.width;
    uint32_t height = options.height == 0 ? previewDefaultSize : options.height;
    width = std::max(previewMinSize, width);
    height = std::max(previewMinSize, height);
    const uint32_t largest = std::max(width, height);
    if (largest > previewMaxSize) {
        const float scale = static_cast<float>(previewMaxSize) / static_cast<float>(largest);
        width = std::max(previewMinSize, static_cast<uint32_t>(std::lround(static_cast<float>(width) * scale)));
        height = std::max(previewMinSize, static_cast<uint32_t>(std::lround(static_cast<float>(height) * scale)));
    }
    if (state.requestedWidth != width || state.requestedHeight != height) {
        state.requestedWidth = width;
        state.requestedHeight = height;
        ++state.resizeCount;
    }
    state.lastWidth = width;
    state.lastHeight = height;

    if (!state.hasData || state.contentHash != contentHash) {
        state.contentHash = contentHash;
        state.hasData = true;
        state.meshes.clear();
        state.materials.clear();
        state.textureIds.clear();
        state.groupNames.clear();
        if (lod && materials) {
            state.materials = *materials;
            state.textureIds.reserve(state.materials.size());
            for (const auto& material : state.materials) {
                int textureId = 0;
                if (!material.baseColorTexture.empty()) {
                    textureId = acquireMaterialTexture(material.baseColorTexture, MaterialTextureRole::Color);
                }
                state.textureIds.push_back(textureId);
            }
            state.meshes.reserve(lod->meshes.size());
            for (const auto& source : lod->meshes) {
                GrovePreviewState::CpuMesh mesh;
                mesh.material = source.material;
                mesh.vertices.reserve(source.vertices.size());
                for (const auto& vertex : source.vertices) {
                    Vertex converted{};
                    converted.pos = vertex.position;
                    converted.color = glm::vec3(vertex.color);
                    converted.normal = vertex.normal;
                    converted.texCoord = vertex.uv0;
                    converted.texCoord1 = vertex.uv1;
                    converted.lightmapUV = vertex.uv1;
                    converted.tangent = glm::vec3(vertex.tangent);
                    converted.bitangent = vertex.tangent.w != 0.0f
                        ? glm::cross(vertex.normal, glm::vec3(vertex.tangent)) * vertex.tangent.w
                        : glm::vec3(0.0f);
                    converted.alpha = vertex.color.a;
                    converted.windWeight = vertex.windWeight;
                    mesh.vertices.push_back(converted);
                }
                mesh.indices = source.indices;
                mesh.groupRanges = source.groupRanges;
                for (const auto& range : mesh.groupRanges) {
                    if (range.group.empty()) continue;
                    if (FindGroupName(state.groupNames, range.group) == 0xffffffffu) {
                        state.groupNames.push_back(range.group);
                    }
                }
                state.meshes.push_back(std::move(mesh));
            }
            std::sort(state.groupNames.begin(), state.groupNames.end());
        }
    }

    state.yaw = yaw;
    state.pitch = pitch;
    state.distance = std::max(distance, 0.05f);
    state.target = target;
    state.wireframe = options.wireframe;
    state.shadedWireframe = options.shadedWireframe;
    state.showGrid = options.showGrid;
    state.background = options.background;
    state.lightDirection = options.lightDirection;
    state.windTime = options.windTime;
    state.windStrength = std::max(0.0f, options.windStrength);
    state.highlightGroup = options.highlightGroup;
    state.highlightGroupIndex = static_cast<int32_t>(FindGroupName(state.groupNames, options.highlightGroup));
    state.requested = true;

    auto& frame = state.frames[currentFrame];
    if (frame.displaySet == VK_NULL_HANDLE || frame.width != width || frame.height != height) {
        if (frame.displaySet != VK_NULL_HANDLE) {
            GrovePreviewState::RetiredTarget retired;
            retired.frameIndex = currentFrame;
            retired.displaySet = frame.displaySet;
            retired.color = std::move(frame.color);
            retired.depth = std::move(frame.depth);
            state.retiredTargets.push_back(std::move(retired));
            frame.displaySet = VK_NULL_HANDLE;
        }
        frame.color.destroy();
        frame.depth.destroy();
        frame.color = VulkanImage(allocator, device, width, height, previewFormat,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        frame.depth = VulkanImage(allocator, device, width, height, previewDepthFormat,
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
        frame.width = width;
        frame.height = height;
        frame.displaySet = presentation->RegisterTexture(textureSampler, frame.color.view);
        frame.hasContent = false;
    }
    if (frame.descriptorSet == VK_NULL_HANDLE) {
        VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocation.descriptorPool = state.pool;
        allocation.descriptorSetCount = 1;
        allocation.pSetLayouts = &state.setLayout;
        Check(vkAllocateDescriptorSets(device, &allocation, &frame.descriptorSet),
              "could not allocate preview descriptor set");
    }
    return frame.displaySet;
}

void GrovePreviewState::CollectRetiredTargets(std::size_t frameIndex) {
    for (auto it = retiredTargets.begin(); it != retiredTargets.end();) {
        if (it->frameIndex != frameIndex) {
            ++it;
            continue;
        }
        if (it->displaySet != VK_NULL_HANDLE) presentation.UnregisterTexture(it->displaySet);
        it->color.destroy();
        it->depth.destroy();
        it = retiredTargets.erase(it);
    }
}

void RenderingServer::recordGroveTreePreview(VkCommandBuffer command) {
    if (!grovePreview) return;
    auto& state = *grovePreview;
    // The current frame fence has already been waited before command recording,
    // so targets retired for this frame index can now be released safely.
    state.CollectRetiredTargets(currentFrame);
    if (!state.requested) return;
    state.requested = false;
    auto& frame = state.frames[currentFrame];
    if (frame.displaySet == VK_NULL_HANDLE || frame.width == 0 || frame.height == 0) return;

    if (frame.uploadedHash != state.contentHash) {
        frame.uploadedHash = state.contentHash;
        frame.draws.clear();
        frame.vertices.destroy();
        frame.indices.destroy();
        std::vector<Vertex> combinedVertices;
        std::vector<uint32_t> combinedIndices;
        for (const auto& mesh : state.meshes) {
            if (mesh.vertices.empty() || mesh.indices.empty()) continue;
            const auto baseVertex = static_cast<uint32_t>(combinedVertices.size());
            const auto firstIndex = static_cast<uint32_t>(combinedIndices.size());
            combinedVertices.insert(combinedVertices.end(), mesh.vertices.begin(), mesh.vertices.end());
            combinedIndices.reserve(combinedIndices.size() + mesh.indices.size());
            for (const auto index : mesh.indices) combinedIndices.push_back(index);
            uint32_t materialIndex = 0;
            for (uint32_t i = 0; i < state.materials.size(); ++i) {
                if (state.materials[i].id == mesh.material) {
                    materialIndex = i;
                    break;
                }
            }
            if (!mesh.groupRanges.empty()) {
                for (const auto& range : mesh.groupRanges) {
                    if (range.indexCount == 0 || range.vertexCount == 0) continue;
                    if (range.firstIndex + range.indexCount > mesh.indices.size() ||
                        range.baseVertex + range.vertexCount > mesh.vertices.size()) continue;
                    frame.draws.push_back({firstIndex + range.firstIndex, range.indexCount,
                                           static_cast<int32_t>(baseVertex + range.baseVertex), materialIndex,
                                           FindGroupName(state.groupNames, range.group)});
                }
            } else {
                frame.draws.push_back({firstIndex, static_cast<uint32_t>(mesh.indices.size()),
                                       static_cast<int32_t>(baseVertex), materialIndex, 0xffffffffu});
            }
        }
        if (!combinedVertices.empty() && !combinedIndices.empty()) {
            frame.vertices = VulkanBuffer(allocator, combinedVertices.size() * sizeof(Vertex),
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
            void* mapped = nullptr;
            Check(vmaMapMemory(allocator, frame.vertices.allocation, &mapped), "could not map preview vertex buffer");
            std::memcpy(mapped, combinedVertices.data(), combinedVertices.size() * sizeof(Vertex));
            Check(vmaFlushAllocation(allocator, frame.vertices.allocation, 0, VK_WHOLE_SIZE), "could not flush preview vertices");
            vmaUnmapMemory(allocator, frame.vertices.allocation);

            frame.indices = VulkanBuffer(allocator, combinedIndices.size() * sizeof(uint32_t),
                VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
            Check(vmaMapMemory(allocator, frame.indices.allocation, &mapped), "could not map preview index buffer");
            std::memcpy(mapped, combinedIndices.data(), combinedIndices.size() * sizeof(uint32_t));
            Check(vmaFlushAllocation(allocator, frame.indices.allocation, 0, VK_WHOLE_SIZE), "could not flush preview indices");
            vmaUnmapMemory(allocator, frame.indices.allocation);
        }
    }

    if (!frame.bindingsValid || frame.textureIds != state.textureIds) {
        std::array<VkDescriptorImageInfo, previewTextureSlots> images{};
        for (uint32_t slot = 0; slot < previewTextureSlots; ++slot) {
            VkImageView view = textureImage.view;
            if (slot < state.textureIds.size()) {
                const int id = state.textureIds[slot];
                if (id > 0 && static_cast<std::size_t>(id) < textureBank.size() &&
                    textureBank[id].image.view != VK_NULL_HANDLE) {
                    view = textureBank[id].image.view;
                }
            }
            images[slot] = {materialSampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        }
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = frame.descriptorSet;
        write.dstBinding = 0;
        write.descriptorCount = previewTextureSlots;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = images.data();
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        frame.textureIds = state.textureIds;
        frame.bindingsValid = true;
    }

    Transition(command, frame.color.handle, VK_IMAGE_ASPECT_COLOR_BIT,
        frame.hasContent ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        frame.hasContent ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        frame.hasContent ? VK_ACCESS_SHADER_READ_BIT : 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    if (!frame.hasContent) {
        Transition(command, frame.depth.handle, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0,
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    }

    VkRenderingAttachmentInfo colorAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    colorAttachment.imageView = frame.color.view;
    colorAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.clearValue.color = {{state.background.r, state.background.g, state.background.b, 1.0f}};
    VkRenderingAttachmentInfo depthAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depthAttachment.imageView = frame.depth.view;
    depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depthAttachment.clearValue.depthStencil = {1.0f, 0};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea = {{0, 0}, {frame.width, frame.height}};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &colorAttachment;
    rendering.pDepthAttachment = &depthAttachment;

    const float pitch = std::clamp(state.pitch, -1.5f, 1.5f);
    const float cp = std::cos(pitch);
    const glm::vec3 eye = state.target + state.distance * glm::vec3(
        std::sin(state.yaw) * cp, -std::cos(state.yaw) * cp, std::sin(pitch));
    const float aspect = static_cast<float>(frame.width) / static_cast<float>(frame.height);
    auto projection = glm::perspectiveRH_ZO(glm::radians(45.0f), aspect, 0.05f,
                                            std::max(100.0f, state.distance * 20.0f));
    projection[1][1] *= -1.0f;
    const glm::mat4 viewProj = projection * glm::lookAt(eye, state.target, glm::vec3(0.0f, 0.0f, 1.0f));
    glm::vec3 light = state.lightDirection;
    if (glm::length(light) < 1e-5f) light = glm::vec3(0.45f, -0.35f, 0.82f);
    light = glm::normalize(light);

    vkCmdBeginRendering(command, &rendering);
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(frame.width), static_cast<float>(frame.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {frame.width, frame.height}};
    vkCmdSetViewport(command, 0, 1, &viewport);
    vkCmdSetScissor(command, 0, 1, &scissor);
    if (frame.descriptorSet != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, state.pipelineLayout, 0, 1,
                                &frame.descriptorSet, 0, nullptr);
    }

    if (state.showGrid) {
        BuildGridBuffer(allocator, state);
        if (state.gridVertices.handle != VK_NULL_HANDLE && state.gridMinorVertexCount + state.gridMajorVertexCount > 0) {
            vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, state.gridPipeline);
            VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(command, 0, 1, &state.gridVertices.handle, &offset);
            const auto pushGrid = [&](const glm::vec4& baseColor) {
                GrovePreviewPush push{};
                push.viewProj = viewProj;
                push.baseColor = baseColor;
                push.params = glm::vec4(16.0f, 0.0f, 4.0f, 0.0f);
                push.lightDir = glm::vec4(light, 0.0f);
                push.effects = glm::vec4(0.0f, 0.0f, 0.0f, 0.0f);
                vkCmdPushConstants(command, state.pipelineLayout,
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
            };
            if (state.gridMinorVertexCount > 0) {
                pushGrid(glm::vec4(0.24f, 0.27f, 0.31f, 1.0f));
                vkCmdDraw(command, state.gridMinorVertexCount, 1, 0, 0);
            }
            if (state.gridMajorVertexCount > 0) {
                pushGrid(glm::vec4(0.38f, 0.43f, 0.49f, 1.0f));
                vkCmdDraw(command, state.gridMajorVertexCount, 1, state.gridMajorVertexStart, 0);
            }
        }
    }

    if (!frame.draws.empty() && frame.vertices.handle != VK_NULL_HANDLE && frame.indices.handle != VK_NULL_HANDLE) {
        VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(command, 0, 1, &frame.vertices.handle, &offset);
        vkCmdBindIndexBuffer(command, frame.indices.handle, 0, VK_INDEX_TYPE_UINT32);
        const auto drawTree = [&](VkPipeline pipeline) {
            vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            for (const auto& draw : frame.draws) {
                const Grove::ProceduralMaterial* material = draw.materialIndex < state.materials.size()
                    ? &state.materials[draw.materialIndex] : nullptr;
                const bool hasTexture = draw.materialIndex < state.textureIds.size() &&
                    state.textureIds[draw.materialIndex] > 0;
                const bool highlighted = state.highlightGroupIndex >= 0 &&
                    draw.groupIndex == static_cast<uint32_t>(state.highlightGroupIndex);
                GrovePreviewPush push{};
                push.viewProj = viewProj;
                if (material) {
                    push.baseColor = material->baseColor;
                    int flags = material->alphaMasked ? 1 : 0;
                    if (highlighted) flags |= 2;
                    push.params = glm::vec4(hasTexture ? static_cast<float>(draw.materialIndex) : 16.0f,
                                            material->alphaCutoff, static_cast<float>(flags), state.windTime);
                } else {
                    push.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f);
                    push.params = glm::vec4(16.0f, 0.5f, highlighted ? 2.0f : 0.0f, state.windTime);
                }
                push.lightDir = glm::vec4(light, 0.0f);
                push.effects = glm::vec4(state.windStrength, 0.22f, 0.0f, 0.0f);
                vkCmdPushConstants(command, state.pipelineLayout,
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
                vkCmdDrawIndexed(command, draw.indexCount, 1, draw.firstIndex, draw.vertexOffset, 0);
            }
        };
        if (state.wireframe && !state.shadedWireframe) {
            drawTree(state.linePipeline);
        } else if (state.wireframe && state.shadedWireframe) {
            drawTree(state.fillPipeline);
            drawTree(state.linePipeline);
        } else {
            drawTree(state.fillPipeline);
        }
    }
    vkCmdEndRendering(command);
    Transition(command, frame.color.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT);
    frame.hasContent = true;
}

void RenderingServer::destroyGrovePreview() {
    grovePreview.reset();
}

} // namespace Crescendo
#endif

#include <cstddef>
#include <cstdint>
#include <mutex>


#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#define VMA_IMPLEMENTATION
#include "deps/vk_mem_alloc.h"

#include <array>
#include <chrono>
#include <crescendo/ProjectSession.hpp>
#include <crescendo/PlanetSurface.hpp>
#include <set>
#include "scene/Scene.hpp"
#include "scene/components/RoadSplineComponent.hpp"
#include "scene/components/TerrainComponent.hpp"
#include <cstring>
#include <algorithm>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>
#include <tuple>
#include <vector>
#include "modules/image/ImageLoader.hpp"
#include "modules/image/MaterialMipFilter.hpp"
#include "modules/ktx/KtxLoader.hpp"
#include <SDL2/SDL_vulkan.h>
#include <glm/common.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/intersect.hpp>       
#include <glm/gtx/matrix_decompose.hpp> 
#include <vulkan/vulkan_core.h>  
#include "servers/display/DisplayServer.hpp"
#include "servers/rendering/RenderingServer.hpp"
#include "servers/rendering/MaterialSphere.hpp"
#include "servers/rendering/GrovePreview.hpp"
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include "modules/gltf/AssetLoader.hpp"
#include "IO/ConfigManager.hpp"
#include "IO/VirtualFileSystem.hpp"
#include "servers/rendering/IRenderer.hpp"
#include "servers/rendering/NativePresentation.hpp"
#include "servers/rendering/ProjectShaderValidation.hpp"
#include "servers/rendering/vulkan/VulkanUtils.hpp"

namespace Crescendo {
    namespace {
        constexpr VkFormat SCENE_COLOR_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;
        constexpr VkFormat SCENE_NORMAL_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;
        constexpr VkFormat SCENE_DEPTH_FORMAT = VK_FORMAT_D32_SFLOAT;
        constexpr VkFormat CLOUD_ATLAS_FORMAT = VK_FORMAT_R8G8B8A8_UNORM;
        // Three horizontal altitude bands. Stop the mip chain before tiles become narrower than 16 texels.
        constexpr uint32_t CLOUD_ATLAS_TILE = 256;
        constexpr VkExtent2D CLOUD_ATLAS_EXTENT{3 * CLOUD_ATLAS_TILE, CLOUD_ATLAS_TILE};
        constexpr uint32_t CLOUD_ATLAS_MIPS = 5;
        constexpr unsigned PAINTED_TERRAIN = 256u; // Matches material.frag.
        constexpr unsigned WEATHER_GROUND = 512u;
        constexpr unsigned PLANET_SURFACE = 1024u; // Matches material_surface.glsl.
        constexpr VkPipelineStageFlags DEPTH_TEST_STAGES =
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        constexpr VkAccessFlags DEPTH_TEST_ACCESS =
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        constexpr uint32_t FORWARD_COLOR_COUNT = 2;
        constexpr uint32_t OPAQUE_COLOR_COUNT = 4;
        constexpr std::array<VkFormat, OPAQUE_COLOR_COUNT> SCENE_COLOR_FORMATS = {
            SCENE_COLOR_FORMAT, SCENE_NORMAL_FORMAT, SCENE_COLOR_FORMAT, SCENE_COLOR_FORMAT
        };

        constexpr VkShaderStageFlags PROJECT_DRAW_STAGES = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        static_assert(ProjectMaxTextures == ProjectTextureSlotCount);
        bool isKtxTexture(const std::string& path) {
            return path.size() >= 5 && path.compare(path.size() - 5, 5, ".ktx2") == 0;
        }

        std::string materialTextureKey(const std::string& path, MaterialTextureRole role) {
            const auto* suffix = role == MaterialTextureRole::Color ? "#srgb" :
                role == MaterialTextureRole::Normal && !isKtxTexture(path) ? "#normal" : "#linear";
            return VirtualFileSystem::Get().CacheIdentity(path, suffix);
        }
        struct ProjectDrawPush {
            glm::mat4 clipFromLocal;
            ProjectParameters parameters;
        };
        static_assert(offsetof(ProjectDrawPush, parameters) == 64 && sizeof(ProjectDrawPush) == 128);

        VkPipelineRenderingCreateInfo makeScenePipelineRenderingInfo(
            uint32_t colorCount = FORWARD_COLOR_COUNT, bool depth = true) {
            VkPipelineRenderingCreateInfo renderingInfo{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
            renderingInfo.colorAttachmentCount = colorCount;
            renderingInfo.pColorAttachmentFormats = SCENE_COLOR_FORMATS.data();
            renderingInfo.depthAttachmentFormat = depth ? SCENE_DEPTH_FORMAT : VK_FORMAT_UNDEFINED;
            return renderingInfo;
        }
    }


    
    RenderingServer::RenderingServer() = default;

    RenderingServer::RenderingServer(std::unique_ptr<NativePresentation> presentation)
        : presentation(std::move(presentation)) {}

    RenderingServer::~RenderingServer() = default;

    bool RenderingServer::initialize(DisplayServer* display) {
        this->display_ref = display;
        this->window = display->get_window(); 

        const auto configPath = VirtualFileSystem::ResolveEnginePath("engine://conf/engine_settings.toml");
        this->config = ConfigManager::loadConfig(configPath.string());
        shadowSettings = ConfigManager::loadShadowSettings(renderProjectRoot, config.shadowDistance);
        shadowAtlasResolution = static_cast<uint32_t>(shadowSettings.atlasResolution);

        // 2. Apply it to your existing states
        this->renderSettings.enableSSAO = this->config.enableSSAO;
        this->renderSettings.enableSSR = this ->config.enableSSR;
        
        // Map MSAA int back to Vulkan Enum
        if (this->config.msaaSamples == 2) this->msaaSamples = VK_SAMPLE_COUNT_2_BIT;
        else if (this->config.msaaSamples == 4) this->msaaSamples = VK_SAMPLE_COUNT_4_BIT;
        else if (this->config.msaaSamples == 8) this->msaaSamples = VK_SAMPLE_COUNT_8_BIT;
        else this->msaaSamples =VK_SAMPLE_COUNT_1_BIT;

        postProcessSettings.exposure = 1.0f;
        postProcessSettings.gamma = 1.0f;
        postProcessSettings.bloomStrength = 0.04f;
        postProcessSettings.bloomThreshold = 1.0f;
        postProcessSettings.blurRadius = 1.0f;

        std::cout << "[1/5] Initializing Core Vulkan..." << std::endl;
        if (!createInstance()) return false;
        if (!setupDebugMessenger()) return false;
        if (!createSurface()) return false;
        if (!pickPhysicalDevice()) return false;
        if (!createLogicalDevice()) return false;

        std::cout << "[Check 1] Creating VMA Allocator..." << std::endl;
        VmaVulkanFunctions vulkanFunctions = {};
        vulkanFunctions.vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
        vulkanFunctions.vkGetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)vkGetInstanceProcAddr(instance, "vkGetDeviceProcAddr");
        
        VmaAllocatorCreateInfo allocatorInfo = {};
        allocatorInfo.physicalDevice = physicalDevice;
        allocatorInfo.device = device;
        allocatorInfo.instance = instance;
        allocatorInfo.pVulkanFunctions = &vulkanFunctions;
        allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_3; 
        
        if (vmaCreateAllocator(&allocatorInfo, &allocator) != VK_SUCCESS) {
            std::cerr << "Failed to create VMA Allocator!" << std::endl;
            return false;
        }

        std::cout << "[2/5] Setting up Command Infrastructure..." << std::endl;
        if (!createSwapChain()) return false;
        if (!createImageViews()) return false;
        if (!createRenderPass()) return false;
        if (!createPostProcessRenderPasses()) return false;
        if (!createCommandPool()) return false;
        if (!createTextureSampler()) return false;
        if (!createDescriptorSetLayout()) return false;
        if (!createDescriptorPool()) return false;
        if (!createShadowResources()) return false; 
        if (!createDefaultTexture()) return false;
        // ---------------------------------------------------------
        // 1. MOVING TO MODULES ( VOXELS & TERRAIN )
        // ---------------------------------------------------------

        // Voxels are sitting in a gray area at the moment, with the SDK refactor going on ( Aug / Sep ) we are putting a pin in the voxel systems to fix up the system architecture.
        // More will be available on the feat/voxel-systems

        // ---------------------------------------------------------
        // 2. FIRE THE LASER (Bake the Cubemap so skyImage exists!)
        // ---------------------------------------------------------

        // Default HDR is a 1x1 pitch-black dummy cubemap to satisfy vulkan descriptor requirements.
        if (!installDefaultSky()) {
            std::cerr << "[Fatal] Engine could not generate dummy sky cubemap!" << std::endl;
            return false;
        }

        RenderView& renderView = mainRenderView;
        ViewRenderTargets& targets = renderView.targets;
        ViewFrameResources& frameResources = renderView.frames;
        Camera& camera = renderView.camera;
        targets.extent = viewportRenderExtent(retroSettings);
        if (!createViewportResources(targets) || !createCloudLightingResources()) return false;
        if (!createViewFrameResources(frameResources, targets)) return false;
        if (!createAuxiliaryDescriptorSets(targets)) return false;
        
        // --- UI & Viewport ---
        if (presentation) initializePresentation();

        if (!createBloomResources(targets)) return false;
        if (!createSSRResources(targets)) return false;
        if (!presentation && !createPresentResources()) return false;
        registerViewportTextures(targets);
        std::cout << "[Rendering] 3D target: " << targets.extent.width << "x" << targets.extent.height << '\n';

        // --- Graphics Pipelines ---
        if (!createGraphicsPipeline()) return false;
        if (!createWaterPipeline()) return false;       
        if (!createMaterialPipeline(true) || !createMaterialPipeline(false)) return false;
        if (!createGrovePipelines()) return false;
        if (!createGroveImpostorPipeline()) return false;
        if (!createFoliagePipelines()) return false;
        if (!createBloomPipeline()) return false;
        if (!createCompositePipeline()) return false;
        if (!createShadowPipeline()) return false;
        if (!createGroveShadowPipelines()) return false;
        if (!createGroveCullPipeline()) return false;
        if (!createGroveHiZPipeline()) return false;
        if (!createFoliageShadowPipeline()) return false;
        if (!createSSRPipeline(false) || !createSSRPipeline(true)) return false;
        if (!createComputePipelines()) return false;

        // --- Bakerline ---
        if (!createBakeRenderPass()) return false;
        if (!createBakeFramebuffer()) return false;
        if (!createBakePipeline()) return false;
        
        // The outline is only consumed by an editor presenter.
        if (presentation && !createOutlinePipeline()) return false;

        if (!createFramebuffers()) return false;

        // --- Assets ---
        std::cout << "[4/5] Loading Assets..." << std::endl;
               
        std::cout << "[5/5] Finalizing Synchronization..." << std::endl;
        if (!createSyncObjects()) return false;
        if (!createCommandBuffers()) return false;

        updateCompositeDescriptors(targets);
        updateSSRDescriptors(targets);

        camera.SetPosition(glm::vec3(0.0f, -10.0f, 5.0f));
        camera.SetRotation(glm::vec3(25.0f, 0.0f, 0.0f));

        std::cout << ">>> ENGINE READY! <<<" << std::endl;
        return true;

    }

    bool RenderingServer::createInstance() {
        VkApplicationInfo appInfo{};
        appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        appInfo.pApplicationName = "Crescendo Engine v0.7a";
        appInfo.apiVersion = VK_API_VERSION_1_3;

        uint32_t extensionCount = 0;
        SDL_Vulkan_GetInstanceExtensions(display_ref->get_window(), &extensionCount, nullptr);
        std::vector<const char*> extensions(extensionCount);
        SDL_Vulkan_GetInstanceExtensions(display_ref->get_window(), &extensionCount, extensions.data());
        
        if (enableValidationLayers) {
            extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        }

        VkInstanceCreateInfo createInfo{};
        createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        createInfo.pApplicationInfo = &appInfo;
        createInfo.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
        createInfo.ppEnabledExtensionNames = extensions.data();

        if (enableValidationLayers) {
            createInfo.enabledLayerCount = static_cast<uint32_t>(validationLayers.size());
            createInfo.ppEnabledLayerNames = validationLayers.data();
        } else {
            createInfo.enabledLayerCount = 0;
        }

        return vkCreateInstance(&createInfo, nullptr, &instance) == VK_SUCCESS;
    }

    bool RenderingServer::createSurface() {
        return display_ref->create_window_surface(instance, &surface) == VK_SUCCESS;
    }

    bool RenderingServer::createSwapChain() {
        SwapChainSupportDetails swapChainSupport = querySwapChainSupport(physicalDevice);
        VkSurfaceFormatKHR surfaceFormat = chooseSwapSurfaceFormat(swapChainSupport.formats);
        VkExtent2D extent = chooseSwapExtent(swapChainSupport.capabilities);
        
        VkPresentModeKHR presentMode = vsyncEnabled
            ? VK_PRESENT_MODE_FIFO_KHR
            : chooseSwapPresentMode(swapChainSupport.presentModes);

        uint32_t imageCount = swapChainSupport.capabilities.minImageCount + 1;
        if (swapChainSupport.capabilities.maxImageCount > 0 && imageCount > swapChainSupport.capabilities.maxImageCount) {
            imageCount = swapChainSupport.capabilities.maxImageCount;
        }

        VkSwapchainCreateInfoKHR createInfo{};
        createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        createInfo.surface = surface;
        createInfo.minImageCount = imageCount;
        createInfo.imageFormat = surfaceFormat.format;
        createInfo.imageColorSpace = surfaceFormat.colorSpace;
        createInfo.imageExtent = extent;
        createInfo.imageArrayLayers = 1;
        createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

        QueueFamilyIndices indices = findQueueFamilies(physicalDevice);
        uint32_t queueFamilyIndices[] = {indices.graphicsFamily.value(), indices.presentFamily.value()};

        if (indices.graphicsFamily != indices.presentFamily) {
            createInfo.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
            createInfo.queueFamilyIndexCount = 2;
            createInfo.pQueueFamilyIndices = queueFamilyIndices;
        } else {
            createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        }

        createInfo.preTransform = swapChainSupport.capabilities.currentTransform;
        createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        createInfo.presentMode = presentMode;
        createInfo.clipped = VK_TRUE;
        createInfo.oldSwapchain = VK_NULL_HANDLE;

        if (vkCreateSwapchainKHR(device, &createInfo, nullptr, &swapChain) != VK_SUCCESS) return false;

        vkGetSwapchainImagesKHR(device, swapChain, &imageCount, nullptr);
        swapChainImages.resize(imageCount);
        vkGetSwapchainImagesKHR(device, swapChain, &imageCount, swapChainImages.data());

        swapChainImageFormat = surfaceFormat.format;
        swapChainExtent = extent;
        return true;
    }

    bool RenderingServer::createImageViews() {
        swapChainImageViews.resize(swapChainImages.size());
        for (size_t i = 0; i < swapChainImages.size(); i++) {
            swapChainImageViews[i] = createImageView(swapChainImages[i], swapChainImageFormat, VK_IMAGE_ASPECT_COLOR_BIT);
            if (swapChainImageViews[i] == VK_NULL_HANDLE) return false;
        }
        return true;
    }

    bool RenderingServer::createPostProcessRenderPasses() {
        auto createColorRenderPass = [this](VkFormat format, VkRenderPass& outRenderPass) {
            VkAttachmentDescription colorAttachment{};
            colorAttachment.format = format;
            colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
            colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            colorAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkAttachmentReference colorReference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
            VkSubpassDescription subpass{};
            subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            subpass.colorAttachmentCount = 1;
            subpass.pColorAttachments = &colorReference;

            // Shared across frame slots: finish previous sampling before
            // writing, and make color writes visible to the next sampled read.
            const VkSubpassDependency dependencies[] = {
                {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                 VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
                {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 0}
            };
            VkRenderPassCreateInfo createInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
            createInfo.attachmentCount = 1;
            createInfo.pAttachments = &colorAttachment;
            createInfo.subpassCount = 1;
            createInfo.pSubpasses = &subpass;
            createInfo.dependencyCount = 2;
            createInfo.pDependencies = dependencies;
            return vkCreateRenderPass(device, &createInfo, nullptr, &outRenderPass) == VK_SUCCESS;
        };

        if (!createColorRenderPass(VK_FORMAT_R8G8B8A8_SRGB, bloomRenderPass) ||
            !createColorRenderPass(VK_FORMAT_R8G8B8A8_SRGB, compositeRenderPass)) {
            destroyPostProcessRenderPasses();
            return false;
        }
        return true;
    }

    void RenderingServer::destroyPostProcessRenderPasses() {
        if (compositeRenderPass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device, compositeRenderPass, nullptr);
            compositeRenderPass = VK_NULL_HANDLE;
        }
        if (bloomRenderPass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device, bloomRenderPass, nullptr);
            bloomRenderPass = VK_NULL_HANDLE;
        }
    }

    bool RenderingServer::createSSRResources(ViewRenderTargets& targets) {
        const uint32_t width = targets.extent.width;
        const uint32_t height = targets.extent.height;

        targets.ssr = VulkanImage(
            allocator, device, width, height, SCENE_COLOR_FORMAT,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT);
        transitionImageLayout(
            targets.ssr.handle,
            SCENE_COLOR_FORMAT,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

        return true;
    }

    void RenderingServer::cmdTransitionImageLayout(VkCommandBuffer cmdbuffer, VkImage image, VkFormat format, VkImageLayout oldLayout, VkImageLayout newLayout) {
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.oldLayout = oldLayout;
        barrier.newLayout = newLayout;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.baseMipLevel = 0;
        barrier.subresourceRange.levelCount = 1;
        barrier.subresourceRange.baseArrayLayer = 0;
        barrier.subresourceRange.layerCount = 1;

        VkPipelineStageFlags sourceStage;
        VkPipelineStageFlags destinationStage;

        // 1. Undefined -> attachment (Init/clear)
        if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
            barrier.srcAccessMask = 0;
            barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            sourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
            destinationStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        }
        // 2. Attachment -> Shader Read (Post-Process Reading)
        else if (oldLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            sourceStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            destinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        }
        // 3. Shader Read -> Attachment (Reset for next frame)
        else if (oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
            barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            sourceStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            destinationStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        }
        else {
            // Fallback for other cases
            barrier.srcAccessMask = 0; // simplistic fallback
            barrier.dstAccessMask = 0;
            sourceStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            destinationStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        }

        vkCmdPipelineBarrier(
            cmdbuffer,
            sourceStage, destinationStage,
            0,
            0, nullptr,
            0, nullptr,
            1, &barrier
        );
    }

    bool RenderingServer::createShadowResources() {
        // Four area shadow tiles per layer after the directional cascades.
        const uint32_t layerCount = SHADOW_CASCADES + (GlobalUniforms::maxAreaLights + 3) / 4;
        VkImageCreateInfo imageInfo{};
        imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.extent.width = shadowAtlasResolution;
        imageInfo.extent.height = shadowAtlasResolution;
        imageInfo.extent.depth = 1;
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = layerCount;
        imageInfo.format = VK_FORMAT_D32_SFLOAT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        imageInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        VmaAllocationCreateInfo allocInfo = {};
        allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
        allocInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;

        // Manually populate the RAII wrapper members
        // The wrapper will still destroy these when it goes out of scope!
        shadowImage.allocator = allocator; 
        
        if (vmaCreateImage(allocator, &imageInfo, &allocInfo, &shadowImage.handle, &shadowImage.allocation, nullptr) != VK_SUCCESS) {
            return false;
        }

        // 2. Create Global Sampler View (Array)
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = shadowImage.handle; 
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; 
        viewInfo.format = VK_FORMAT_D32_SFLOAT;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        viewInfo.subresourceRange.baseMipLevel = 0;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount = layerCount;

        if (vkCreateImageView(device, &viewInfo, nullptr, &shadowImageView) != VK_SUCCESS) return false;

        // 3. Create Individual Framebuffer Views
        shadowCascadeViews.resize(layerCount);
        for (uint32_t i = 0; i < layerCount; i++) {
            VkImageViewCreateInfo layerInfo = viewInfo;
            layerInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
            layerInfo.subresourceRange.baseArrayLayer = i;
            layerInfo.subresourceRange.layerCount = 1;
            if (vkCreateImageView(device, &layerInfo, nullptr, &shadowCascadeViews[i]) != VK_SUCCESS) return false;
        }

        // 4. Create Shadow Sampler (PCF Ready)
        VkSamplerCreateInfo samplerInfo{};
        samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        samplerInfo.magFilter = VK_FILTER_LINEAR;
        samplerInfo.minFilter = VK_FILTER_LINEAR;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        // Reversed-Z: Black (0.0) is now the infinite far plane!
        samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK; 
        samplerInfo.compareEnable = VK_TRUE; 
        samplerInfo.compareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
        
        if (vkCreateSampler(device, &samplerInfo, nullptr, &shadowSampler) != VK_SUCCESS) return false;

        // 5. Create Render Pass (Depth Only)
        VkAttachmentDescription attachment{};
        attachment.format = VK_FORMAT_D32_SFLOAT;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        attachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

        VkAttachmentReference depthRef = { 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.pDepthStencilAttachment = &depthRef;

        // All frames share the cascade array. Shadow samples are not framebuffer-local.
        std::array<VkSubpassDependency, 2> dependencies{};

        dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[0].dstSubpass = 0;
        dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | DEPTH_TEST_STAGES;
        dependencies[0].dstStageMask = DEPTH_TEST_STAGES;
        dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dependencies[0].dstAccessMask = DEPTH_TEST_ACCESS;

        dependencies[1].srcSubpass = 0;
        dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[1].srcStageMask = DEPTH_TEST_STAGES;
        dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dependencies[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        VkRenderPassCreateInfo renderPassInfo{};
        renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        renderPassInfo.attachmentCount = 1;
        renderPassInfo.pAttachments = &attachment;
        renderPassInfo.subpassCount = 1;
        renderPassInfo.pSubpasses = &subpass;
        renderPassInfo.dependencyCount = static_cast<uint32_t>(dependencies.size());
        renderPassInfo.pDependencies = dependencies.data();

        if (vkCreateRenderPass(device, &renderPassInfo, nullptr, &shadowRenderPass) != VK_SUCCESS) return false;

        // 6. Create one framebuffer per layer.
        shadowFramebuffers.resize(layerCount);
        for (uint32_t i = 0; i < layerCount; i++) {
            VkFramebufferCreateInfo fbInfo{};
            fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fbInfo.renderPass = shadowRenderPass;
            fbInfo.attachmentCount = 1;
            fbInfo.pAttachments = &shadowCascadeViews[i];
            fbInfo.width = shadowAtlasResolution;
            fbInfo.height = shadowAtlasResolution;
            fbInfo.layers = 1;

            if (vkCreateFramebuffer(device, &fbInfo, nullptr, &shadowFramebuffers[i]) != VK_SUCCESS) return false;
        }

        // The sampled view spans every layer, including the area layer in frames
        // without an opted-in light. Initialize their layouts before binding it.
        VkCommandBuffer cmd = beginSingleTimeCommands();
        VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = shadowImage.handle;
        barrier.subresourceRange = viewInfo.subresourceRange;
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(cmd, &dependency);
        endSingleTimeCommands(cmd);
        return true;
    }

    void RenderingServer::calculateCascades(Camera& camera, float aspectRatio, GlobalUniforms& globalData,
        const glm::vec3& lightViewUp) {
        

        // 1. Read the exact distances from our TOML Config
        float nearClip = camera.nearClip;
        float farClip = this->config.shadowDistance; 
        float clipRange = farClip - nearClip;
        
        float lambda = this->config.cascadeSplitLambda; 
        
        // 2. Mathematically generate split distances
        std::array<float, 5> cascadeLevels;
        for (uint32_t i = 0; i < 5; i++) {
            float p = (float)i / 4.0f; // 4 is SHADOW_CASCADES
            float logSplit = nearClip * std::pow(farClip / nearClip, p);
            float uniformSplit = nearClip + clipRange * p;
            cascadeLevels[i] = lambda * logSplit + (1.0f - lambda) * uniformSplit;
        }

        // Pass splits to GPU (for shader selection)
        globalData.cascadeSplits = glm::vec4(cascadeLevels[1], cascadeLevels[2], cascadeLevels[3], cascadeLevels[4]);

        const glm::vec3 lightDir = glm::length(glm::vec3(globalData.sunDirection)) > 1e-6f
            ? glm::normalize(glm::vec3(globalData.sunDirection)) : glm::vec3(0.0f, 0.0f, -1.0f);

        for (uint32_t i = 0; i < 4; i++) {
            float nearPlane = cascadeLevels[i];
            float farPlane  = cascadeLevels[i + 1];

            glm::mat4 proj = glm::perspective(glm::radians(camera.fov), aspectRatio, nearPlane, farPlane);
            glm::mat4 view = camera.GetViewMatrix();
            glm::mat4 invCam = glm::inverse(proj * view);

            std::vector<glm::vec3> frustumCorners;
            for (int x = 0; x < 2; ++x) {
                for (int y = 0; y < 2; ++y) {
                    for (int z = 0; z < 2; ++z) {
                        glm::vec4 pt = invCam * glm::vec4(2.0f * x - 1.0f, 2.0f * y - 1.0f, 2.0f * z - 1.0f, 1.0f);
                        frustumCorners.push_back(glm::vec3(pt) / pt.w);
                    }
                }
            }

            glm::vec3 center = glm::vec3(0.0f);
            for (const auto& v : frustumCorners) {
                center += v;
            }
            center /= frustumCorners.size();

            // 1. Orient the shadow frustum around the local planet up when available.
            glm::vec3 up = lightViewUp;
            const float upLength = glm::length(up);
            up = upLength > 1e-6f ? up / upLength : glm::vec3(0.0f, 0.0f, 1.0f);
            if (std::abs(glm::dot(lightDir, up)) > 0.999f) {
                up = glm::vec3(0.0f, 1.0f, 0.0f);
                if (std::abs(glm::dot(lightDir, up)) > 0.999f) up = glm::vec3(1.0f, 0.0f, 0.0f);
            }

            // 2. Position the camera ON THE SUNLIT SIDE looking towards the center
            glm::mat4 lightView = glm::lookAt(center - lightDir, center, up);

            // 3. Calculate Bounding Sphere Radius for the Frustum
            float sphereRadius = 0.0f;
            for (const auto& v : frustumCorners) {
                float distance = glm::length(v - center);
                sphereRadius = std::max(sphereRadius, distance);
            }

            // Snap the radius to 16.0f increments to completely eliminate floating-point 
            // interpolation jitter when the camera translates
            sphereRadius = std::ceil(sphereRadius * 16.0f) / 16.0f;

            // 4. Set the Orthographic Projection bounds perfectly square using the radius
            float minX = -sphereRadius;
            float maxX =  sphereRadius;
            float minY = -sphereRadius;
            float maxY =  sphereRadius;

            // 5. Z-bounds (Tightened for precision, relying on Depth Clamp for far objects)
            float minZ = -sphereRadius;
            float maxZ =  sphereRadius;

            // 6. Texel snapping
            float worldUnitsPerTexel = (sphereRadius * 2.0f) / (float)shadowAtlasResolution;

            // Continue with existing matrix construction...
            // 1. Generate the standard projection
            glm::mat4 lightProj = glm::ortho(minX, maxX, minY, maxY, minZ, maxZ);
            glm::mat4 shadowMatrix = lightProj * lightView;

            // --- Sub-Texel CSM Snapping ---
            // 1. Find the exact sub-texel offset of the projection in screen space
            glm::vec4 shadowOrigin = shadowMatrix * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
            shadowOrigin = shadowOrigin * ((float)shadowAtlasResolution / 2.0f); 

            // 2. Calculate the difference between the floating position and the snapped pixel
            glm::vec4 roundedOrigin = glm::round(shadowOrigin);
            glm::vec4 roundOffset = roundedOrigin - shadowOrigin;
            
            // 3. Convert that pixel offset back into clip space
            roundOffset = roundOffset * (2.0f / (float)shadowAtlasResolution); 

            // 4. Shift the projection matrix by the exact offset to lock the texels
            lightProj[2][2] = -lightProj[2][2];
            lightProj[3][2] = 1.0f - lightProj[3][2];

            globalData.lightSpaceMatrices[i] = lightProj * lightView;
        }
    }

    VulkanImage RenderingServer::UploadTexture(void* pixels, int width, int height, VkFormat format) {
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1};
        return uploadTextureLevels(pixels, VkDeviceSize(width) * height * 4,
            width, height, format, &region, 1);
    }

    VulkanImage RenderingServer::uploadMaterialTexture(const uint8_t* pixels, uint32_t width, uint32_t height,
        MaterialTextureRole role, uint8_t minAlpha) {
        const VkFormat format = role == MaterialTextureRole::Color ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
        std::array<VkBufferImageCopy, 32> regions{};
        VkDeviceSize size = 0;
        uint32_t count = 0;
        for (uint32_t w = width, h = height;; w = std::max(1u, w / 2), h = std::max(1u, h / 2)) {
            auto& region = regions[count];
            region.bufferOffset = size;
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, count, 0, 1};
            region.imageExtent = {w, h, 1};
            size += VkDeviceSize(w) * h * 4;
            ++count;
            if (w == 1 && h == 1) break;
        }
        if (count == 1) return uploadTextureLevels(pixels, size, width, height, format, regions.data(), count);

        VulkanBuffer staging(allocator, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                   VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
        const auto baseSize = regions[1].bufferOffset;
        {
            // Generate the tail in CPU memory; reading from upload memory can be uncached.
            const std::unique_ptr<uint8_t[]> tail(new uint8_t[size - baseSize]);
            const uint8_t* source = pixels;
            for (uint32_t i = 1; i < count; ++i) {
                const auto extent = regions[i - 1].imageExtent;
                auto* next = tail.get() + (regions[i].bufferOffset - baseSize);
                filterMaterialMip(source, extent.width, extent.height, next, role);
                source = next;
            }
            // Correct the finished chain, not the input to the next downsample.
            if (minAlpha != 0) {
                const double coverage = materialAlphaCoverage(pixels, baseSize / 4, minAlpha);
                for (uint32_t i = 1; i < count; ++i) {
                    const auto& region = regions[i];
                    preserveMaterialAlphaCoverage(tail.get() + (region.bufferOffset - baseSize),
                        std::size_t(region.imageExtent.width) * region.imageExtent.height, minAlpha, coverage);
                }
            }
            if (vmaCopyMemoryToAllocation(allocator, pixels, staging.allocation, 0, baseSize) != VK_SUCCESS ||
                vmaCopyMemoryToAllocation(allocator, tail.get(), staging.allocation, baseSize, size - baseSize) != VK_SUCCESS) {
                throw std::runtime_error("Failed to fill material mip staging buffer");
            }
        }
        return uploadStagedTexture(staging.handle, width, height, format, regions.data(), count);
    }

    VulkanImage RenderingServer::uploadTextureLevels(const void* pixels, VkDeviceSize size,
        uint32_t width, uint32_t height, VkFormat format, const VkBufferImageCopy* regions,
        uint32_t mipLevels) {
        VulkanBuffer stagingBuffer(allocator, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                   VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
        if (vmaCopyMemoryToAllocation(allocator, pixels, stagingBuffer.allocation, 0, size) != VK_SUCCESS) {
            throw std::runtime_error("Failed to fill texture staging buffer");
        }
        return uploadStagedTexture(stagingBuffer.handle, width, height, format, regions, mipLevels);
    }

    VulkanImage RenderingServer::uploadStagedTexture(VkBuffer staging, uint32_t width, uint32_t height,
        VkFormat format, const VkBufferImageCopy* regions, uint32_t mipLevels) {
        VulkanImage image(allocator, device, width, height, format,
            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT, VK_SAMPLE_COUNT_1_BIT, mipLevels);
        VkCommandBuffer cmd = beginSingleTimeCommands();
        transitionImageLayout(cmd, image.handle, format, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mipLevels, 1);
        vkCmdCopyBufferToImage(cmd, staging, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mipLevels, regions);
        transitionImageLayout(cmd, image.handle, format, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, mipLevels, 1);
        endSingleTimeCommands(cmd);
        return image;
    }
    
    bool RenderingServer::createDefaultTexture() {
        uint8_t pixel[] = {255, 255, 255, 255};
        textureImage = UploadTexture(pixel, 1, 1, VK_FORMAT_R8G8B8A8_SRGB);
        if (textureImage.view == VK_NULL_HANDLE) return false;
        textureBank.resize(MAX_TEXTURES);
        return true;
    }

    bool RenderingServer::createHDRImage(const std::string& path, VulkanImage& outImage) {
        RawImageData imgData = ImageLoader::loadHDRTexture(path);
        if (!imgData.hdrPixels) return false;

        VkDeviceSize imageSize = imgData.width * imgData.height * 4 * sizeof(float);
        
        // 1. Staging Buffer (RAII)
        VulkanBuffer staging(allocator, imageSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 
                             VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);

        void* mappedData;
        vmaMapMemory(allocator, staging.allocation, &mappedData);
        memcpy(mappedData, imgData.hdrPixels, static_cast<size_t>(imageSize));
        vmaFlushAllocation(allocator, staging.allocation, 0, imageSize);
        vmaUnmapMemory(allocator, staging.allocation);

        // Tell the module to free the CPU RAM
        imgData.free();

        // 2. Create Image (RAII)
        outImage = VulkanImage(allocator, device, imgData.width, imgData.height, VK_FORMAT_R32G32B32A32_SFLOAT, 
                               VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, 
                               VK_IMAGE_ASPECT_COLOR_BIT);

        // Upload for the equirectangular-to-cubemap compute dispatch.
        VkCommandBuffer cmd = beginSingleTimeCommands();
        transitionSceneImage(cmd, outImage.handle, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {static_cast<uint32_t>(imgData.width), static_cast<uint32_t>(imgData.height), 1};
        vkCmdCopyBufferToImage(cmd, staging.handle, outImage.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        transitionSceneImage(cmd, outImage.handle, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        endSingleTimeCommands(cmd);
        
        return true;
    }

    void RenderingServer::loadSkybox(const std::string& path, Scene* scene) {
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            vkDeviceWaitIdle(device); 
        }
        
        TextureResource newSky = generateCubemapFromHDR(path);
        
        if (newSky.image.handle != VK_NULL_HANDLE) {
            VulkanImage previousSky = std::move(skyImage);
            skyImage = std::move(newSky.image);
            skyIsDefault = false;
            updateSkyDescriptors();
            previousSky.destroy();
           
            std::cout << "[Engine] Successfully generated and loaded new HDR Cubemap: " << path << std::endl;

            // Activate image-based lighting only after the cubemap was replaced successfully.
            if (scene) {
                scene->environment.skyType = SkyType::HDRMap;
                glm::vec3 sunDir, sunColor;
                float sunInt;
                
                if (ImageLoader::extractHDRSunParams(path, sunDir, sunColor, sunInt)) {
                    sunInt = std::clamp(sunInt, 1.0f, 10.0f); 

                    scene->environment.sunDirection = sunDir;
                    scene->environment.sunColor = sunColor;
                    scene->environment.sunIntensity = sunInt;

                    // Update UI Entity
                    for (auto* ent : scene->entities) {
                        if (ent && ent->className == "env_sky") {
                            ent->albedoColor = sunColor;
                            ent->emission = sunInt; 
                            float pitch = std::asin(sunDir.z);
                            float yaw = std::atan2(sunDir.y, sunDir.x);
                            ent->angles = glm::degrees(glm::vec3(pitch, 0.0f, yaw));
                            break;
                        }
                    }
                    std::cout << "[Engine] HDR Sun Extracted -> Intensity: " << sunInt << std::endl;
                }
            }
        }
    }
    
    VkSamplerCreateInfo RenderingServer::textureSamplerInfo() const {
        VkSamplerCreateInfo samplerInfo{};
        samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        samplerInfo.magFilter = VK_FILTER_LINEAR;
        samplerInfo.minFilter = VK_FILTER_LINEAR;
        samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        samplerInfo.anisotropyEnable = VK_TRUE;
        
        // Check limits
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physicalDevice, &properties);
        samplerInfo.maxAnisotropy = properties.limits.maxSamplerAnisotropy;
        
        samplerInfo.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
        samplerInfo.unnormalizedCoordinates = VK_FALSE;
        samplerInfo.compareEnable = VK_FALSE;
        samplerInfo.compareOp = VK_COMPARE_OP_ALWAYS;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        samplerInfo.mipLodBias = 0.0f;
        samplerInfo.minLod = 0.0f;
        samplerInfo.maxLod = VK_LOD_CLAMP_NONE;
        return samplerInfo;
    }

    bool RenderingServer::createTextureSampler() {
        auto samplerInfo = textureSamplerInfo();
        if (vkCreateSampler(device, &samplerInfo, nullptr, &textureSampler) != VK_SUCCESS) {
            return false;
        }

        samplerInfo.maxLod = 0.0f;
        VkSamplerCreateInfo nearest{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        nearest.magFilter = VK_FILTER_NEAREST;
        nearest.minFilter = VK_FILTER_NEAREST;
        nearest.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        nearest.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        nearest.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        nearest.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        return vkCreateSampler(device, &samplerInfo, nullptr, &skySampler) == VK_SUCCESS
            && vkCreateSampler(device, &nearest, nullptr, &nearestPresentationSampler) == VK_SUCCESS
            && createMaterialSampler(materialTextureFiltering, materialSampler);
    }

    bool RenderingServer::createMaterialSampler(TextureFiltering filtering, VkSampler& sampler) const {
        auto samplerInfo = textureSamplerInfo();
        if (filtering.texture == TextureFilter::Nearest) {
            samplerInfo.minFilter = VK_FILTER_NEAREST;
            samplerInfo.magFilter = VK_FILTER_NEAREST;
        }
        if (filtering.mip == TextureFilter::Nearest) {
            samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        }
        // Keep legacy anisotropy for Linear/Linear. Otherwise it can override the requested nearest filter.
        samplerInfo.anisotropyEnable = filtering.texture == TextureFilter::Linear
            && filtering.mip == TextureFilter::Linear;
        return vkCreateSampler(device, &samplerInfo, nullptr, &sampler) == VK_SUCCESS;
    }

    bool RenderingServer::SetMaterialTextureFiltering(TextureFiltering filtering) {
        if (filtering.texture == materialTextureFiltering.texture && filtering.mip == materialTextureFiltering.mip) {
            return true;
        }
        if (device != VK_NULL_HANDLE) {
            VkSampler replacement = VK_NULL_HANDLE;
            if (!createMaterialSampler(filtering, replacement)) return false;

            // Called during editor preparation, before recording. Both frame sets may still be in use.
            std::lock_guard<std::mutex> lock(queueMutex);
            if (vkDeviceWaitIdle(device) != VK_SUCCESS) {
                vkDestroySampler(device, replacement, nullptr);
                return false;
            }
            const VkSampler previous = materialSampler;
            materialSampler = replacement;
            finishProjectSubmissions();
            updateMaterialTextureDescriptors(mainRenderView.frames.sceneDescriptorSets);
            updateProjectMaterialDescriptors();
            invalidateMaterialSphere();
            vkDestroySampler(device, previous, nullptr);
        }
        materialTextureFiltering = filtering;
        return true;
    }

    bool RenderingServer::createDescriptorSetLayout() {
        // =========================================================
        // 1. MAIN SCENE LAYOUT (Set 0)
        // =========================================================

        // Binding 0: Material textures
        VkDescriptorSetLayoutBinding samplerLayoutBinding{};
        samplerLayoutBinding.binding = 0;
        samplerLayoutBinding.descriptorCount = MAX_TEXTURES;
        samplerLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        samplerLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        // Binding 1: Skybox
        VkDescriptorSetLayoutBinding skyLayoutBinding{};
        skyLayoutBinding.binding = 1;
        skyLayoutBinding.descriptorCount = 1; 
        skyLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        skyLayoutBinding.pImmutableSamplers = nullptr;
        skyLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        // Binding 2: SSBO (Entity Data)
        VkDescriptorSetLayoutBinding ssboBinding{};
        ssboBinding.binding = 2;
        ssboBinding.descriptorCount = 1;
        ssboBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        ssboBinding.pImmutableSamplers = nullptr;
        ssboBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        // Binding 3: Global Uniforms
        VkDescriptorSetLayoutBinding globalBinding{};
        globalBinding.binding = 3;
        globalBinding.descriptorCount = 1;
        globalBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        globalBinding.pImmutableSamplers = nullptr;

        // Binding 4: Shadow Map (Array)
        VkDescriptorSetLayoutBinding shadowBinding{};
        shadowBinding.binding = 4;
        shadowBinding.descriptorCount = 1;
        shadowBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        shadowBinding.pImmutableSamplers = nullptr;
        shadowBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        // Binding 5: Refraction Map
        VkDescriptorSetLayoutBinding refractionBinding{};
        refractionBinding.binding = 5;
        refractionBinding.descriptorCount = 1;
        refractionBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        refractionBinding.pImmutableSamplers = nullptr;
        refractionBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        // Binding 6: Irradiance Map (Ambient Diffuse)
        VkDescriptorSetLayoutBinding irradianceBinding{};
        irradianceBinding.binding = 6;
        irradianceBinding.descriptorCount = 1;
        irradianceBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        irradianceBinding.pImmutableSamplers = nullptr;
        irradianceBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        // Binding 7: Prefilter Map (Ambient Specular)
        VkDescriptorSetLayoutBinding prefilterBinding{};
        prefilterBinding.binding = 7;
        prefilterBinding.descriptorCount = 1;
        prefilterBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        prefilterBinding.pImmutableSamplers = nullptr;
        prefilterBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        // Binding 8: BRDF LUT (Fresnel Look-Up Table)
        VkDescriptorSetLayoutBinding brdfBinding;
        brdfBinding.binding = 8;
        brdfBinding.descriptorCount = 1;
        brdfBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        brdfBinding.pImmutableSamplers = nullptr;
        brdfBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        // Binding 9: Scene Depth Map
        VkDescriptorSetLayoutBinding depthBinding{};
        depthBinding.binding = 9;
        depthBinding.descriptorCount = 1;
        depthBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        depthBinding.pImmutableSamplers = nullptr;
        depthBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;


        globalBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;

        // Binding 10: Instanced Foliage SSBO
        VkDescriptorSetLayoutBinding foliageBinding{};
        foliageBinding.binding = 10;
        foliageBinding.descriptorCount = 1;
        foliageBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        foliageBinding.pImmutableSamplers = nullptr;
        foliageBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        const VkDescriptorSetLayoutBinding cloudAtlasBinding{
            11, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr
        };
        const VkDescriptorSetLayoutBinding groveColorInputBinding{
            12, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr
        };
        const VkDescriptorSetLayoutBinding groveShadowInputBinding{
            13, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr
        };
        const VkDescriptorSetLayoutBinding groveCulledOutputBinding{
            14, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr
        };
        const VkDescriptorSetLayoutBinding groveIndirectBinding{
            15, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr
        };
        const VkDescriptorSetLayoutBinding groveResidentInputBinding{
            16, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr
        };
        const VkDescriptorSetLayoutBinding groveResidentSelectionBinding{
            17, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr
        };
        const VkDescriptorSetLayoutBinding groveResidentMetadataBinding{
            18, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr
        };
        const VkDescriptorSetLayoutBinding groveResidentActiveBinding{
            19, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr
        };
        const VkDescriptorSetLayoutBinding groveBatchParamsBinding{
            20, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr
        };
        const VkDescriptorSetLayoutBinding groveHiZSamplerBinding{
            21, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr
        };
        const VkDescriptorSetLayoutBinding groveHiZCounterBinding{
            22, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr
        };
        std::array<VkDescriptorSetLayoutBinding, 23> bindings = {
            samplerLayoutBinding, skyLayoutBinding, ssboBinding, globalBinding,
            shadowBinding, refractionBinding, irradianceBinding, prefilterBinding, brdfBinding, depthBinding,
            foliageBinding, cloudAtlasBinding, groveColorInputBinding, groveShadowInputBinding,
            groveCulledOutputBinding, groveIndirectBinding, groveResidentInputBinding,
            groveResidentSelectionBinding, groveResidentMetadataBinding, groveResidentActiveBinding,
            groveBatchParamsBinding, groveHiZSamplerBinding, groveHiZCounterBinding
        };

        VkDescriptorSetLayoutCreateInfo layoutInfo{};
        layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
        layoutInfo.pBindings = bindings.data();

        if (vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &descriptorSetLayout) != VK_SUCCESS) {
            return false;
        }

        const VkDescriptorSetLayoutBinding hiZSourceBinding{
            0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr
        };
        const VkDescriptorSetLayoutBinding hiZDestBinding{
            1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr
        };
        const std::array<VkDescriptorSetLayoutBinding, 2> hiZBindings{hiZSourceBinding, hiZDestBinding};
        VkDescriptorSetLayoutCreateInfo hiZLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        hiZLayoutInfo.bindingCount = static_cast<uint32_t>(hiZBindings.size());
        hiZLayoutInfo.pBindings = hiZBindings.data();
        if (vkCreateDescriptorSetLayout(device, &hiZLayoutInfo, nullptr, &groveHiZDescriptorSetLayout) != VK_SUCCESS)
            return false;

        // =========================================================
        // 2. POST-PROCESS LAYOUT (Set 1)
        // =========================================================
        
        VkDescriptorSetLayoutBinding postBinding0{};
        postBinding0.binding = 0;
        postBinding0.descriptorCount = 1;
        postBinding0.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        postBinding0.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutBinding postBinding1{};
        postBinding1.binding = 1;
        postBinding1.descriptorCount = 1;
        postBinding1.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        postBinding1.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        
        std::array<VkDescriptorSetLayoutBinding, 2> postBindings = { postBinding0, postBinding1 };

        VkDescriptorSetLayoutCreateInfo postLayoutInfo{};
        postLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        postLayoutInfo.bindingCount = static_cast<uint32_t>(postBindings.size());
        postLayoutInfo.pBindings = postBindings.data();

        if (vkCreateDescriptorSetLayout(device, &postLayoutInfo, nullptr, &postProcessLayout) != VK_SUCCESS) {
            return false;
        }

        // =========================================================
        // 3. SSR LAYOUT (Set 2)
        // =========================================================

        // Opaque color, normal, depth, receiver response, environment contribution, and trace.
        std::array<VkDescriptorSetLayoutBinding, 6> ssrBindings{};
        for (uint32_t i = 0; i < ssrBindings.size(); ++i) {
            ssrBindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        }

        VkDescriptorSetLayoutCreateInfo ssrLayoutInfo{};
        ssrLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ssrLayoutInfo.bindingCount = static_cast<uint32_t>(ssrBindings.size());
        ssrLayoutInfo.pBindings = ssrBindings.data();

        if (vkCreateDescriptorSetLayout(device, &ssrLayoutInfo, nullptr, &ssrDescriptorLayout) != VK_SUCCESS) {
            return false;
        }

        // =========================================================
        // 4. PROJECT MATERIAL LAYOUT (Set 0)
        // =========================================================
        std::array<VkDescriptorSetLayoutBinding, ProjectMaxTextures> projectBindings{};
        for (uint32_t i = 0; i < projectBindings.size(); ++i) {
            projectBindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, PROJECT_DRAW_STAGES, nullptr};
        }
        VkDescriptorSetLayoutCreateInfo projectLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        projectLayoutInfo.bindingCount = static_cast<uint32_t>(projectBindings.size());
        projectLayoutInfo.pBindings = projectBindings.data();
        if (vkCreateDescriptorSetLayout(device, &projectLayoutInfo, nullptr, &projectDescriptorSetLayout) != VK_SUCCESS) {
            return false;
        }

        return true;
    }

    bool RenderingServer::createDescriptorPool() {
       // UPGRADED to 4 to include Compute Storage Images
       std::array<VkDescriptorPoolSize, 4> poolSizes{}; 
       
       // 1. Uniform Buffers (Global UBOs)
       poolSizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
       poolSizes[0].descriptorCount = static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT * 10);

       // 2. Combined Image Samplers (Engine textures)
       poolSizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
       poolSizes[1].descriptorCount = static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT * (MAX_TEXTURES + 10) + 100);

       // 3. Storage Buffers (Entity Data, foliage and Grove GPU culling)
       poolSizes[2].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
       poolSizes[2].descriptorCount = static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT * 16);

       // 4. STORAGE IMAGES (Compute Shader IBL Bakers)
       poolSizes[3].type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
       poolSizes[3].descriptorCount = 10; 

       VkDescriptorPoolCreateInfo poolInfo{};
       poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
       poolInfo.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
       poolInfo.pPoolSizes = poolSizes.data();
       poolInfo.maxSets = static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT * 5 + 50);
       poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;

       if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &descriptorPool) != VK_SUCCESS) {
           return false;
       }

       // One live set per material plus at most one old set per submitted
       // frame that referenced it. Project allocation cannot starve engine sets.
       constexpr uint32_t projectSets = MAX_PROJECT_MATERIALS * (MAX_FRAMES_IN_FLIGHT + 1);
       constexpr VkDescriptorPoolSize projectSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
           projectSets * static_cast<uint32_t>(ProjectMaxTextures)};
       poolInfo.maxSets = projectSets;
       poolInfo.poolSizeCount = 1;
       poolInfo.pPoolSizes = &projectSize;
       return vkCreateDescriptorPool(device, &poolInfo, nullptr, &projectDescriptorPool) == VK_SUCCESS;
    }

    class RenderingServer::BillboardCollector final : public BillboardSink {
    public:
        BillboardCollector(RenderingServer& renderer, glm::dvec3 camera)
            : renderer(renderer), camera(camera), stats(renderer.billboardStats) {}

        void Submit(const Billboard* sprites, std::size_t count) override {
            const auto start = std::chrono::steady_clock::now();
            Pack(sprites, count);
            stats.preparationMicroseconds += std::chrono::duration<double, std::micro>(
                std::chrono::steady_clock::now() - start).count();
        }

        void GroupInto(void* mapped) const {
            if (stats.accepted == 0) return;
            auto* destination = static_cast<char*>(mapped);
            if (std::find(counts.begin(), counts.end(), stats.accepted) != counts.end()) {
                std::memcpy(destination, renderer.billboardScratch.data(), stats.accepted * sizeof(BillboardInstance));
                return;
            }
            // Stable counting partition. Quota is applied before regrouping.
            std::array<uint32_t, MAX_BILLBOARD_MATERIALS + 1> offsets{};
            for (std::size_t i = 1; i < counts.size(); ++i) offsets[i] = offsets[i - 1] + counts[i - 1];
            for (std::size_t i = 0; i < stats.accepted; ++i) {
                const auto offset = offsets[renderer.billboardBuckets[i]]++;
                std::memcpy(destination + offset * sizeof(BillboardInstance),
                            &renderer.billboardScratch[i], sizeof(BillboardInstance));
            }
        }

        std::array<uint32_t, MAX_BILLBOARD_MATERIALS + 1> counts{};

    private:
        void Pack(const Billboard* sprites, std::size_t count) {
            stats.submitted += count;
            if (!sprites) {
                stats.invalid += count;
                return;
            }
            for (std::size_t i = 0; i < count; ++i) {
                const auto& sprite = sprites[i];
                const auto relative = sprite.center - camera;
                const auto bucket = sprite.material == 0 ? 0 : 1 + sprite.material % MAX_BILLBOARD_MATERIALS;
                const auto& uv = sprite.uvRect;
                if ((bucket && renderer.billboardMaterials[bucket - 1].id != sprite.material) ||
                    !(std::abs(relative.x) <= std::numeric_limits<float>::max() &&
                      std::abs(relative.y) <= std::numeric_limits<float>::max() &&
                      std::abs(relative.z) <= std::numeric_limits<float>::max() &&
                      std::isfinite(sprite.size.x) && sprite.size.x > 0.0f &&
                      std::isfinite(sprite.size.y) && sprite.size.y > 0.0f &&
                      std::isfinite(sprite.roll) &&
                      std::isfinite(sprite.color.r) && std::isfinite(sprite.color.g) &&
                      std::isfinite(sprite.color.b) && std::isfinite(sprite.color.a) &&
                      uv.x >= 0.0f && uv.y >= 0.0f && uv.z <= 1.0f && uv.w <= 1.0f &&
                      uv.x < uv.z && uv.y < uv.w)) {
                    ++stats.invalid;
                } else if (stats.accepted == BillboardCapacity) {
                    ++stats.overflow;
                } else {
                    renderer.billboardScratch[stats.accepted] = {
                        {float(relative.x), float(relative.y), float(relative.z), sprite.roll},
                        {sprite.size.x * 0.5f, sprite.size.y * 0.5f},
                        {sprite.color.r, sprite.color.g, sprite.color.b, sprite.color.a},
                        {uv.x, uv.y, uv.z, uv.w}};
                    renderer.billboardBuckets[stats.accepted++] = static_cast<uint8_t>(bucket);
                    ++counts[bucket];
                }
            }
        }

        RenderingServer& renderer;
        glm::dvec3 camera;
        BillboardStats& stats;
    };

    bool RenderingServer::createViewFrameResources(
        ViewFrameResources& frameResources,
        const ViewRenderTargets& targets) {
        auto createMappedBuffers = [this](std::vector<VulkanBuffer>& buffers,
                                          std::vector<void*>& mapped,
                                          VkDeviceSize size,
                                          VkBufferUsageFlags usage) {
            buffers.resize(MAX_FRAMES_IN_FLIGHT);
            mapped.assign(MAX_FRAMES_IN_FLIGHT, nullptr);
            for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
                buffers[i] = VulkanBuffer(
                    allocator,
                    size,
                    usage,
                    VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
                if (vmaMapMemory(allocator, buffers[i].allocation, &mapped[i]) != VK_SUCCESS) {
                    return false;
                }
            }
            return true;
        };

        if (!createMappedBuffers(
                frameResources.globalUniformBuffers,
                frameResources.globalUniformBuffersMapped,
                sizeof(GlobalUniforms),
                VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) ||
            !createMappedBuffers(
                frameResources.entityStorageBuffers,
                frameResources.entityStorageBuffersMapped,
                sizeof(EntityData) * MAX_ENTITIES,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
            !createMappedBuffers(
                frameResources.foliageStorageBuffers,
                frameResources.foliageStorageBuffersMapped,
                sizeof(FoliageGPUInstance) * MAX_FOLIAGE_INSTANCES,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
            !createMappedBuffers(
                frameResources.groveInstanceBuffers,
                frameResources.groveInstanceBuffersMapped,
                sizeof(GroveGPUInstance) * MAX_GROVE_INSTANCES,
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
            !createMappedBuffers(
                frameResources.groveShadowInstanceBuffers,
                frameResources.groveShadowInstanceBuffersMapped,
                sizeof(GroveGPUInstance) * MAX_GROVE_INSTANCES,
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
            !createMappedBuffers(
                frameResources.groveCulledInstanceBuffers,
                frameResources.groveCulledInstanceBuffersMapped,
                sizeof(GroveGPUInstance) * MAX_GROVE_INSTANCES,
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
            !createMappedBuffers(
                frameResources.groveIndirectBuffers,
                frameResources.groveIndirectBuffersMapped,
                sizeof(VkDrawIndexedIndirectCommand) * MAX_GROVE_INDIRECT_COMMANDS,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT) ||
            !createMappedBuffers(
                frameResources.groveImpostorInstanceBuffers,
                frameResources.groveImpostorInstanceBuffersMapped,
                sizeof(GroveImpostorGPUInstance) * MAX_GROVE_INSTANCES,
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
            !createMappedBuffers(
                frameResources.groveHiZCounterBuffers,
                frameResources.groveHiZCounterBuffersMapped,
                2 * sizeof(uint32_t),
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT) ||
            !createMappedBuffers(
                frameResources.cloudSpriteBuffers,
                frameResources.cloudSpriteBuffersMapped,
                2 * sizeof(AtmosphericCloudSprite) * AtmosphericCloudField::maxSprites,
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
            !createMappedBuffers(
                frameResources.billboardBuffers,
                frameResources.billboardBuffersMapped,
                BillboardCapacity * sizeof(BillboardInstance),
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) {
            destroyViewFrameResources(frameResources);
            return false;
        }
        frameResources.planetBatchVertexBuffers.resize(MAX_FRAMES_IN_FLIGHT);
        frameResources.planetBatchIndexBuffers.resize(MAX_FRAMES_IN_FLIGHT);
        frameResources.planetBatchVertexBuffersMapped.assign(MAX_FRAMES_IN_FLIGHT, nullptr);
        frameResources.planetBatchIndexBuffersMapped.assign(MAX_FRAMES_IN_FLIGHT, nullptr);
        frameResources.planetBatchVertexCapacities.assign(MAX_FRAMES_IN_FLIGHT, 0);
        frameResources.planetBatchIndexCapacities.assign(MAX_FRAMES_IN_FLIGHT, 0);
        billboardScratch.resize(BillboardCapacity);
        groveResident.Initialize(allocator, MAX_FRAMES_IN_FLIGHT);
        if (groveTimestampPool != VK_NULL_HANDLE) {
            vkDestroyQueryPool(device, groveTimestampPool, nullptr);
            groveTimestampPool = VK_NULL_HANDLE;
        }
        groveTimestampSupported = false;
        groveTimestampValidBits = 0;
        groveTimestampPeriod = 0.0f;
        const auto queueFamilies = findQueueFamilies(physicalDevice);
        if (queueFamilies.graphicsFamily.has_value()) {
            uint32_t familyCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &familyCount, nullptr);
            std::vector<VkQueueFamilyProperties> queueProperties(familyCount);
            vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &familyCount, queueProperties.data());
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties(physicalDevice, &properties);
            const uint32_t family = *queueFamilies.graphicsFamily;
            if (family < queueProperties.size() && queueProperties[family].timestampValidBits > 0 &&
                properties.limits.timestampPeriod > 0.0f) {
                groveTimestampValidBits = queueProperties[family].timestampValidBits;
                groveTimestampPeriod = properties.limits.timestampPeriod;
                VkQueryPoolCreateInfo queryInfo{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
                queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
                queryInfo.queryCount = MAX_FRAMES_IN_FLIGHT * GROVE_TIMESTAMP_COUNT;
                if (vkCreateQueryPool(device, &queryInfo, nullptr, &groveTimestampPool) == VK_SUCCESS) {
                    groveTimestampSupported = true;
                } else {
                    groveTimestampPool = VK_NULL_HANDLE;
                }
            }
        }
        groveTimestampSubmitSerials.fill(0);
        groveTimingRecorded.fill(0);
        groveTimingShadowPasses.fill(0);
        // 1. Allocate Main Scene Sets (One per frame in flight)
        std::vector<VkDescriptorSetLayout> layouts(MAX_FRAMES_IN_FLIGHT, descriptorSetLayout);
        VkDescriptorSetAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocInfo.descriptorPool = descriptorPool;
        allocInfo.descriptorSetCount = static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT);
        allocInfo.pSetLayouts = layouts.data();

        frameResources.sceneDescriptorSets.resize(MAX_FRAMES_IN_FLIGHT);
        if (vkAllocateDescriptorSets(
                device,
                &allocInfo,
                frameResources.sceneDescriptorSets.data()) != VK_SUCCESS) {
            frameResources.sceneDescriptorSets.clear();
            destroyViewFrameResources(frameResources);
            return false;
        }

        updateMaterialTextureDescriptors(frameResources.sceneDescriptorSets);
        for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
            VkDescriptorImageInfo skyImageInfo{};
            skyImageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            skyImageInfo.imageView = skyImage.view; 
            skyImageInfo.sampler = skySampler;

            VkWriteDescriptorSet skyWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            skyWrite.dstSet = frameResources.sceneDescriptorSets[i];
            skyWrite.dstBinding = 1;
            skyWrite.dstArrayElement = 0;
            skyWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            skyWrite.descriptorCount = 1;
            skyWrite.pImageInfo = &skyImageInfo;

            // [CRITICAL] Bind this frame's specific SSBO!
            VkDescriptorBufferInfo ssboInfo{};
            ssboInfo.buffer = frameResources.entityStorageBuffers[i].handle;
            ssboInfo.offset = 0;
            ssboInfo.range = sizeof(EntityData) * MAX_ENTITIES;

            VkWriteDescriptorSet ssboWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            ssboWrite.dstSet = frameResources.sceneDescriptorSets[i];
            ssboWrite.dstBinding = 2;
            ssboWrite.dstArrayElement = 0;
            ssboWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            ssboWrite.descriptorCount = 1;
            ssboWrite.pBufferInfo = &ssboInfo;

            // [CRITICAL] Bind this frame's specific UBO!
            VkDescriptorBufferInfo globalInfo{};
            globalInfo.buffer = frameResources.globalUniformBuffers[i].handle;
            globalInfo.offset = 0;
            globalInfo.range = sizeof(GlobalUniforms);

            VkWriteDescriptorSet globalWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            globalWrite.dstSet = frameResources.sceneDescriptorSets[i];
            globalWrite.dstBinding = 3;
            globalWrite.dstArrayElement = 0;
            globalWrite.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            globalWrite.descriptorCount = 1;
            globalWrite.pBufferInfo = &globalInfo;

            VkDescriptorImageInfo shadowInfo{};
            shadowInfo.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
            shadowInfo.imageView = shadowImageView;
            shadowInfo.sampler = shadowSampler;

            VkWriteDescriptorSet shadowWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            shadowWrite.dstSet = frameResources.sceneDescriptorSets[i];
            shadowWrite.dstBinding = 4;
            shadowWrite.dstArrayElement = 0;
            shadowWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            shadowWrite.descriptorCount = 1;
            shadowWrite.pImageInfo = &shadowInfo;

            VkDescriptorImageInfo refInfo{};
            refInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            refInfo.imageView = targets.refractionView;
            refInfo.sampler = targets.refractionSampler;

            VkWriteDescriptorSet refWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            refWrite.dstSet = frameResources.sceneDescriptorSets[i];
            refWrite.dstBinding = 5;
            refWrite.dstArrayElement = 0;
            refWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            refWrite.descriptorCount = 1;
            refWrite.pImageInfo = &refInfo;

            // Binding 6 is an irradiance placeholder.
            VkWriteDescriptorSet irradianceWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            irradianceWrite.dstSet = frameResources.sceneDescriptorSets[i];
            irradianceWrite.dstBinding = 6;
            irradianceWrite.dstArrayElement = 0;
            irradianceWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            irradianceWrite.descriptorCount = 1;
            irradianceWrite.pImageInfo = &skyImageInfo; // placeholder

            VkDescriptorImageInfo reflectionInfo = skyImageInfo;
            reflectionInfo.sampler = textureSampler;
            VkWriteDescriptorSet prefilterWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            prefilterWrite.dstSet = frameResources.sceneDescriptorSets[i];
            prefilterWrite.dstBinding = 7;
            prefilterWrite.dstArrayElement = 0;
            prefilterWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            prefilterWrite.descriptorCount = 1;
            prefilterWrite.pImageInfo = &reflectionInfo;
            
            // Stub 8
            VkDescriptorImageInfo brdfInfo{};
            brdfInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            brdfInfo.imageView = textureImage.view; // Default texture fallback
            brdfInfo.sampler = textureSampler;

            VkWriteDescriptorSet brdfWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            brdfWrite.dstSet = frameResources.sceneDescriptorSets[i];
            brdfWrite.dstBinding = 8;
            brdfWrite.dstArrayElement = 0;
            brdfWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            brdfWrite.descriptorCount = 1;
            brdfWrite.pImageInfo = &brdfInfo;

            // 9 Depth map
            VkDescriptorImageInfo depthInfo{};
            depthInfo.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
            depthInfo.imageView = targets.sceneDepth.view;
            depthInfo.sampler = targets.sampler;

            VkWriteDescriptorSet depthWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            depthWrite.dstSet = frameResources.sceneDescriptorSets[i];
            depthWrite.dstBinding = 9;
            depthWrite.dstArrayElement = 0;
            depthWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            depthWrite.descriptorCount = 1;
            depthWrite.pImageInfo = &depthInfo;

            VkDescriptorBufferInfo foliageInfo{};
            foliageInfo.buffer = frameResources.foliageStorageBuffers[i].handle;
            foliageInfo.offset = 0;
            foliageInfo.range = sizeof(FoliageGPUInstance) * MAX_FOLIAGE_INSTANCES;

            VkWriteDescriptorSet foliageWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            foliageWrite.dstSet = frameResources.sceneDescriptorSets[i];
            foliageWrite.dstBinding = 10;
            foliageWrite.dstArrayElement = 0;
            foliageWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            foliageWrite.descriptorCount = 1;
            foliageWrite.pBufferInfo = &foliageInfo;

            const VkDescriptorImageInfo cloudAtlasInfo{
                cloudAtlasSampler, cloudLightingAtlas.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
            };
            VkWriteDescriptorSet cloudAtlasWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            cloudAtlasWrite.dstSet = frameResources.sceneDescriptorSets[i];
            cloudAtlasWrite.dstBinding = 11;
            cloudAtlasWrite.descriptorCount = 1;
            cloudAtlasWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            cloudAtlasWrite.pImageInfo = &cloudAtlasInfo;

            VkDescriptorBufferInfo groveColorInputInfo{};
            groveColorInputInfo.buffer = frameResources.groveInstanceBuffers[i].handle;
            groveColorInputInfo.offset = 0;
            groveColorInputInfo.range = sizeof(GroveGPUInstance) * MAX_GROVE_INSTANCES;
            VkWriteDescriptorSet groveColorInputWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            groveColorInputWrite.dstSet = frameResources.sceneDescriptorSets[i];
            groveColorInputWrite.dstBinding = 12;
            groveColorInputWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            groveColorInputWrite.descriptorCount = 1;
            groveColorInputWrite.pBufferInfo = &groveColorInputInfo;

            VkDescriptorBufferInfo groveShadowInputInfo{};
            groveShadowInputInfo.buffer = frameResources.groveShadowInstanceBuffers[i].handle;
            groveShadowInputInfo.offset = 0;
            groveShadowInputInfo.range = sizeof(GroveGPUInstance) * MAX_GROVE_INSTANCES;
            VkWriteDescriptorSet groveShadowInputWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            groveShadowInputWrite.dstSet = frameResources.sceneDescriptorSets[i];
            groveShadowInputWrite.dstBinding = 13;
            groveShadowInputWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            groveShadowInputWrite.descriptorCount = 1;
            groveShadowInputWrite.pBufferInfo = &groveShadowInputInfo;

            VkDescriptorBufferInfo groveCulledOutputInfo{};
            groveCulledOutputInfo.buffer = frameResources.groveCulledInstanceBuffers[i].handle;
            groveCulledOutputInfo.offset = 0;
            groveCulledOutputInfo.range = sizeof(GroveGPUInstance) * MAX_GROVE_INSTANCES;
            VkWriteDescriptorSet groveCulledOutputWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            groveCulledOutputWrite.dstSet = frameResources.sceneDescriptorSets[i];
            groveCulledOutputWrite.dstBinding = 14;
            groveCulledOutputWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            groveCulledOutputWrite.descriptorCount = 1;
            groveCulledOutputWrite.pBufferInfo = &groveCulledOutputInfo;

            VkDescriptorBufferInfo groveIndirectInfo{};
            groveIndirectInfo.buffer = frameResources.groveIndirectBuffers[i].handle;
            groveIndirectInfo.offset = 0;
            groveIndirectInfo.range = sizeof(VkDrawIndexedIndirectCommand) * MAX_GROVE_INDIRECT_COMMANDS;
            VkWriteDescriptorSet groveIndirectWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            groveIndirectWrite.dstSet = frameResources.sceneDescriptorSets[i];
            groveIndirectWrite.dstBinding = 15;
            groveIndirectWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            groveIndirectWrite.descriptorCount = 1;
            groveIndirectWrite.pBufferInfo = &groveIndirectInfo;

            VkDescriptorBufferInfo groveResidentInputInfo{};
            groveResidentInputInfo.buffer = groveResident.ResidentBuffer();
            groveResidentInputInfo.offset = 0;
            groveResidentInputInfo.range = sizeof(GroveResidentGPUInstance) * MAX_GROVE_INSTANCES;
            VkWriteDescriptorSet groveResidentInputWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            groveResidentInputWrite.dstSet = frameResources.sceneDescriptorSets[i];
            groveResidentInputWrite.dstBinding = 16;
            groveResidentInputWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            groveResidentInputWrite.descriptorCount = 1;
            groveResidentInputWrite.pBufferInfo = &groveResidentInputInfo;

            VkDescriptorBufferInfo groveResidentSelectionInfo{};
            groveResidentSelectionInfo.buffer = groveResident.SelectionBuffer(static_cast<uint32_t>(i));
            groveResidentSelectionInfo.offset = 0;
            groveResidentSelectionInfo.range = sizeof(GroveResidentSelection) * GroveResidentStorage::ResidentSelectionCapacity;
            VkWriteDescriptorSet groveResidentSelectionWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            groveResidentSelectionWrite.dstSet = frameResources.sceneDescriptorSets[i];
            groveResidentSelectionWrite.dstBinding = 17;
            groveResidentSelectionWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            groveResidentSelectionWrite.descriptorCount = 1;
            groveResidentSelectionWrite.pBufferInfo = &groveResidentSelectionInfo;

            VkDescriptorBufferInfo groveResidentMetadataInfo{};
            groveResidentMetadataInfo.buffer = groveResident.MetadataBuffer();
            groveResidentMetadataInfo.offset = 0;
            groveResidentMetadataInfo.range = sizeof(GroveResidentMetadata) * GroveResidentStorage::MaxInstances;
            VkWriteDescriptorSet groveResidentMetadataWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            groveResidentMetadataWrite.dstSet = frameResources.sceneDescriptorSets[i];
            groveResidentMetadataWrite.dstBinding = 18;
            groveResidentMetadataWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            groveResidentMetadataWrite.descriptorCount = 1;
            groveResidentMetadataWrite.pBufferInfo = &groveResidentMetadataInfo;

            VkDescriptorBufferInfo groveResidentActiveInfo{};
            groveResidentActiveInfo.buffer = groveResident.ActiveSlotsBuffer(static_cast<uint32_t>(i));
            groveResidentActiveInfo.offset = 0;
            groveResidentActiveInfo.range = sizeof(uint32_t) * GroveResidentStorage::MaxInstances;
            VkWriteDescriptorSet groveResidentActiveWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            groveResidentActiveWrite.dstSet = frameResources.sceneDescriptorSets[i];
            groveResidentActiveWrite.dstBinding = 19;
            groveResidentActiveWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            groveResidentActiveWrite.descriptorCount = 1;
            groveResidentActiveWrite.pBufferInfo = &groveResidentActiveInfo;

            VkDescriptorBufferInfo groveBatchParamsInfo{};
            groveBatchParamsInfo.buffer = groveResident.BatchParamsBuffer(static_cast<uint32_t>(i));
            groveBatchParamsInfo.offset = 0;
            groveBatchParamsInfo.range = sizeof(GroveGpuBatchParams) * GroveResidentStorage::MaxGpuBatchParams;
            VkWriteDescriptorSet groveBatchParamsWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            groveBatchParamsWrite.dstSet = frameResources.sceneDescriptorSets[i];
            groveBatchParamsWrite.dstBinding = 20;
            groveBatchParamsWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            groveBatchParamsWrite.descriptorCount = 1;
            groveBatchParamsWrite.pBufferInfo = &groveBatchParamsInfo;

            VkDescriptorImageInfo groveHiZInfo{};
            groveHiZInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            groveHiZInfo.imageView = targets.hiZDepth.view;
            groveHiZInfo.sampler = targets.sampler;
            VkWriteDescriptorSet groveHiZWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            groveHiZWrite.dstSet = frameResources.sceneDescriptorSets[i];
            groveHiZWrite.dstBinding = 21;
            groveHiZWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            groveHiZWrite.descriptorCount = 1;
            groveHiZWrite.pImageInfo = &groveHiZInfo;

            VkDescriptorBufferInfo groveHiZCounterInfo{};
            groveHiZCounterInfo.buffer = frameResources.groveHiZCounterBuffers[i].handle;
            groveHiZCounterInfo.offset = 0;
            groveHiZCounterInfo.range = 2 * sizeof(uint32_t);
            VkWriteDescriptorSet groveHiZCounterWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            groveHiZCounterWrite.dstSet = frameResources.sceneDescriptorSets[i];
            groveHiZCounterWrite.dstBinding = 22;
            groveHiZCounterWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            groveHiZCounterWrite.descriptorCount = 1;
            groveHiZCounterWrite.pBufferInfo = &groveHiZCounterInfo;

            std::array<VkWriteDescriptorSet, 22> writes = {
                skyWrite, ssboWrite, globalWrite, shadowWrite, refWrite,
                irradianceWrite, prefilterWrite, brdfWrite, depthWrite, foliageWrite, cloudAtlasWrite,
                groveColorInputWrite, groveShadowInputWrite, groveCulledOutputWrite, groveIndirectWrite,
                groveResidentInputWrite, groveResidentSelectionWrite, groveResidentMetadataWrite,
                groveResidentActiveWrite, groveBatchParamsWrite, groveHiZWrite, groveHiZCounterWrite
            };
            vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
        } // End of the frames-in-flight loop
        return true;
    }

    void RenderingServer::updateMaterialTextureDescriptors(const std::vector<VkDescriptorSet>& sets) {
        std::array<VkDescriptorImageInfo, MAX_TEXTURES> images;
        for (size_t i = 0; i < images.size(); ++i) {
            VkImageView view = i < textureBank.size() ? textureBank[i].image.view : VK_NULL_HANDLE;
            images[i] = {materialSampler, view != VK_NULL_HANDLE ? view : textureImage.view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        }

        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstBinding = 0;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.descriptorCount = MAX_TEXTURES;
        write.pImageInfo = images.data();
        for (VkDescriptorSet set : sets) {
            write.dstSet = set;
            vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }
    }

    bool RenderingServer::createAuxiliaryDescriptorSets(ViewRenderTargets& targets) {

        // -----------------------------------------------------------
        // UPDATE SET 1 (Post Process)
        // -----------------------------------------------------------
        VkDescriptorSetAllocateInfo postAlloc{};
        postAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        postAlloc.descriptorPool = descriptorPool;
        postAlloc.descriptorSetCount = 1;
        postAlloc.pSetLayouts = &postProcessLayout;

        if (vkAllocateDescriptorSets(device, &postAlloc, &targets.compositeDescriptorSet) != VK_SUCCESS) return false;

        // -----------------------------------------------------------
        // SSR ALLOCATE (Set 2) --- MOVED HERE!
        // -----------------------------------------------------------
        VkDescriptorSetAllocateInfo ssrAlloc{};
        ssrAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ssrAlloc.descriptorPool = descriptorPool;
        ssrAlloc.descriptorSetCount = 1;
        ssrAlloc.pSetLayouts = &ssrDescriptorLayout;

        if (vkAllocateDescriptorSets(device, &ssrAlloc, &targets.ssrDescriptorSet) != VK_SUCCESS) return false;

        return true;
    }

    int RenderingServer::acquireMesh(const std::string& path, const std::string& name, const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) {
        const bool procedural = path == "PROCEDURAL";
        const std::string key = procedural ? std::string{} : VirtualFileSystem::Get().CacheIdentity(path, "mesh");
        if (!procedural && key.empty()) return 0;

        // 1. Check cache first (unless it's a dynamic procedural mesh)
        if (!procedural) {
            const auto cached = cache.meshes.find(key);
            if (cached != cache.meshes.end()) return cached->second;
        }

        MeshResource newMesh = createMesh(vertices, indices);
        newMesh.name = name;
        const int meshID = addMesh(std::move(newMesh));

        // Cache it so we don't upload the same file twice
        if (!procedural) {
            cache.meshes[key] = meshID;
            meshMap[key] = meshID;
        }

        return meshID;
    }
    namespace {
        void updateMeshBounds(MeshResource& mesh, const std::vector<Vertex>& vertices) {
            if (vertices.empty()) {
                mesh.boundsHalfExtent = glm::vec3(-1.0f);
                return;
            }
            glm::vec3 lower = vertices.front().pos;
            glm::vec3 upper = lower;
            for (const auto& vertex : vertices) {
                lower = glm::min(lower, vertex.pos);
                upper = glm::max(upper, vertex.pos);
            }
            mesh.boundsHalfExtent = (upper - lower) * .5f;
            mesh.boundsCenter = lower + mesh.boundsHalfExtent;
        }
    }

    bool RenderingServer::updateMesh(int meshID, const std::vector<Vertex>& vertices) {
        if (meshID < 0 || meshID >= static_cast<int>(meshes.size())) return false;

        auto vertexBuffer = createVertexBuffer(vertices);
        std::lock_guard<std::mutex> lock(queueMutex);
        vkDeviceWaitIdle(device);
        meshes[meshID].vertexBuffer = std::move(vertexBuffer);
        updateMeshBounds(meshes[meshID], vertices);
        return true;
    }

    int RenderingServer::setProceduralMesh(int meshID, const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) {
        const bool release = vertices.empty() || indices.empty();
        if (meshID == -1) {
            if (release) return -1;
        } else if (meshID < 0 || static_cast<size_t>(meshID) >= meshes.size() ||
                   meshes[meshID].vertexBuffer.handle == VK_NULL_HANDLE) {
            return -1;
        }

        // Staging submissions take queueMutex themselves and wait on their fences.
        MeshResource mesh = release ? MeshResource{} : createMesh(vertices, indices);
        std::lock_guard<std::mutex> lock(queueMutex);
        if (meshID != -1) {
            vkDeviceWaitIdle(device);
            meshes[meshID] = std::move(mesh);
            if (release) {
                freeProceduralMeshSlots[freeProceduralMeshCount++] = meshID;
                return -1;
            }
            return meshID;
        }

        if (freeProceduralMeshCount != 0) {
            meshID = freeProceduralMeshSlots[--freeProceduralMeshCount];
            meshes[meshID] = std::move(mesh);
            return meshID;
        }

        freeProceduralMeshSlots.emplace_back();
        meshID = static_cast<int>(meshes.size());
        meshes.push_back(std::move(mesh));
        return meshID;
    }


    PlanetStreamingStats RenderingServer::GetPlanetStreamingStats(PlanetId planetId) const {
        const auto it = planetChunkStreamers.find(planetId);
        return it == planetChunkStreamers.end() ? PlanetStreamingStats{} : it->second.lastStats;
    }

    void RenderingServer::SetPlanetChunkCollisionSinkFactory(PlanetCollisionSinkFactory factory) {
        planetCollisionSinkFactory = std::move(factory);
        for (auto& [planetId, runtime] : planetChunkStreamers) {
            (void)planetId;
            if (!runtime.collisionSink) continue;
            if (runtime.streamer) runtime.streamer->SetCollisionSink(nullptr);
            runtime.collisionSink.reset();
        }
    }

    void RenderingServer::SetPlanetChunkResidencyCallback(PlanetChunkResidencyCallback callback) {
        planetResidencyCallback = std::move(callback);
        for (auto& [planetId, runtime] : planetChunkStreamers) {
            (void)planetId;
            if (!runtime.streamer) continue;
            if (!planetResidencyCallback) {
                runtime.streamer->SetResidencyCallback({});
                continue;
            }
            runtime.streamer->SetResidencyCallback([this](const PlanetChunkResidencyEvent& event) {
                if (planetResidencyCallback) planetResidencyCallback(event);
            });
        }
    }

    bool RenderingServer::GetPlanetChunkResidencySnapshot(
        PlanetId planetId, std::vector<PlanetChunkKey>& keys, uint64_t& streamRevision) const {
        keys.clear();
        streamRevision = 0;
        const auto it = planetChunkStreamers.find(planetId);
        if (it == planetChunkStreamers.end() || !it->second.streamer) return false;
        keys = it->second.streamer->ResidentKeys();
        streamRevision = it->second.streamer->Stats().revision;
        return true;
    }

    uint64_t RenderingServer::acquirePlanetChunkMesh(const PlanetChunkKey& key, uint64_t revision,
                                                     const std::vector<Vertex>& vertices,
                                                     const std::vector<uint32_t>& indices) {
        if (vertices.empty() || indices.empty()) return 0;
        glm::dvec3 minimum(vertices.front().pos);
        glm::dvec3 maximum = minimum;
        for (const Vertex& vertex : vertices) {
            const glm::dvec3 position(vertex.pos);
            minimum = glm::min(minimum, position);
            maximum = glm::max(maximum, position);
        }
        const glm::dvec3 localCenter = (minimum + maximum) * 0.5;
        std::vector<Vertex> localVertices = vertices;
        float localRadius = 0.0f;
        for (Vertex& vertex : localVertices) {
            const glm::dvec3 relative = glm::dvec3(vertex.pos) - localCenter;
            localRadius = std::max(localRadius, static_cast<float>(glm::length(relative)));
            vertex.pos = glm::vec3(relative);
        }
        if (planetChunkNextHandle == 0) planetChunkNextHandle = 1;
        const uint64_t handle = planetChunkNextHandle++;
        PlanetChunkRenderEntry entry;
        entry.key = key;
        entry.revision = revision;
        entry.handle = handle;
        entry.meshId = -1;
        entry.localCenter = localCenter;
        entry.localRadius = localRadius;
        entry.bytes = static_cast<uint64_t>(localVertices.size()) * sizeof(Vertex) +
            static_cast<uint64_t>(indices.size()) * sizeof(uint32_t);
        entry.localVertices = std::move(localVertices);
        entry.indices = indices;
        planetChunkResources[handle] = std::move(entry);
        return handle;
    }

    void RenderingServer::destroyPlanetChunkMeshSlot(int meshID) {
        if (meshID < 0 || static_cast<size_t>(meshID) >= meshes.size()) return;
        std::lock_guard<std::mutex> lock(queueMutex);
        meshes[meshID] = MeshResource{};
        if (static_cast<size_t>(freeProceduralMeshCount) >= freeProceduralMeshSlots.size())
            freeProceduralMeshSlots.emplace_back();
        freeProceduralMeshSlots[freeProceduralMeshCount++] = meshID;
    }

    void RenderingServer::collectRetiredPlanetChunkMeshes() {
        const auto end = std::remove_if(planetChunkRetirements.begin(), planetChunkRetirements.end(),
            [&](const PlanetChunkRetirement& retirement) {
                if (retirement.afterSerial > completedSubmitSerial) return false;
                destroyPlanetChunkMeshSlot(retirement.meshId);
                return true;
            });
        planetChunkRetirements.erase(end, planetChunkRetirements.end());
    }

    void RenderingServer::releasePlanetChunkMesh(uint64_t handle) {
        if (handle == 0) return;
        planetChunkResources.erase(handle);
    }

    void RenderingServer::setPlanetChunkDrawn(uint64_t handle, bool drawn) {
        const auto entry = planetChunkResources.find(handle);
        if (entry != planetChunkResources.end()) entry->second.drawn = drawn;
    }

    void RenderingServer::setPlanetReferenceFrame(PlanetId id, const PlanetReferenceFrame& frame, float radius) {
        if (id == InvalidPlanetId) return;
        planetFrameOverrides[id] = {frame, radius};
    }

    void RenderingServer::setActivePlanet(PlanetId planetId) {
        activePlanetOverride = planetId;
    }

    int RenderingServer::boundBaseColorTexture(const CBaseEntity& material) const {
        if (material.textureID > 0 || material.materialTextureSource) return material.textureID;
        const auto mesh = static_cast<size_t>(material.modelIndex);
        return mesh < meshes.size() ? static_cast<int>(meshes[mesh].textureID) : 0;
    }

    int RenderingServer::acquireTexture(const std::string& path) {
        if (path.empty()) return 0;
        auto& vfs = VirtualFileSystem::Get();
        const auto key = vfs.CacheIdentity(path, "#srgb");
        if (key.empty()) return 0;
        const auto cached = cache.textures.find(key);
        if (cached != cache.textures.end()) return cached->second;

        if (textureMap.size() + 1 >= MAX_TEXTURES) return 0;

        const auto bytes = vfs.ReadFile(path);
        if (bytes.empty()) return 0;
        if (path.size() >= 5 && path.compare(path.size() - 5, 5, ".ktx2") == 0)
            return acquireKtxTexture(key, bytes.data(), bytes.size());

        RawImageData data = ImageLoader::decodeStandardTexture(bytes.data(), bytes.size());
        if (!data.pixels) return 0;
        auto image = UploadTexture(data.pixels, data.width, data.height, VK_FORMAT_R8G8B8A8_SRGB);
        data.free();
        return registerTexture(key, std::move(image));
    }

    bool RenderingServer::materialTextureIsSrgb(int id) const {
        if (id <= 0 || static_cast<size_t>(id) >= textureBank.size()) return false;
        const auto format = textureBank[id].image.format;
        return format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_BC7_SRGB_BLOCK;
    }

    int RenderingServer::acquireMaterialTexture(const std::string& path, MaterialTextureRole role) {
        const auto key = materialTextureKey(path, role);
        if (key.empty()) return 0;
        if (const auto cached = cache.textures.find(key); cached != cache.textures.end()) return cached->second;
        if (textureMap.size() + 1 >= MAX_TEXTURES) return 0;
        return registerTexture(key, loadMaterialTexture(path, role, nullptr));
    }

    VulkanImage RenderingServer::loadMaterialTexture(const std::string& path, MaterialTextureRole role, std::string* error) {
        const auto bytes = VirtualFileSystem::Get().ReadFile(path);
        if (bytes.empty()) {
            if (error) *error = "Texture not found or empty";
            return {};
        }
        if (isKtxTexture(path))
            return KtxLoader::loadTexture(*this, path, bytes.data(), bytes.size(), role == MaterialTextureRole::Color, error);

        RawImageData data = ImageLoader::decodeStandardTexture(bytes.data(), bytes.size());
        if (!data.pixels) {
            if (error) *error = "Could not decode texture image";
            return {};
        }
        const auto releasePixels = [&data](RawImageData*) { data.free(); };
        const std::unique_ptr<RawImageData, decltype(releasePixels)> pixels(&data, releasePixels);
        return uploadMaterialTexture(data.pixels, data.width, data.height, role);
    }

    int RenderingServer::acquireKtxTexture(const std::string& key, const void* bytes, size_t size) {
        const auto cached = cache.textures.find(key);
        if (cached != cache.textures.end()) return cached->second;
        if (!size || textureMap.size() + 1 >= MAX_TEXTURES) return 0;
        return registerTexture(key, KtxLoader::loadTexture(*this, key, bytes, size));
    }

    int RenderingServer::registerTexture(const std::string& key, VulkanImage&& image) {
        if (image.view == VK_NULL_HANDLE) return 0;
        const int newID = static_cast<int>(textureMap.size()) + 1;
        textureBank[newID].image = std::move(image);
        cache.textures[key] = newID;
        textureMap[key] = newID;

        // The upload fence also retires earlier draws on the graphics queue.
        // Acquisition runs on the render thread before the next scene recording.
        VkDescriptorImageInfo imageInfo{};
        imageInfo.sampler = materialSampler;
        imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        imageInfo.imageView = textureBank[newID].image.view;

        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstBinding = 0;
        write.dstArrayElement = newID;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.descriptorCount = 1;
        write.pImageInfo = &imageInfo;
        for (VkDescriptorSet set : mainRenderView.frames.sceneDescriptorSets) {
            write.dstSet = set;
            vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }

        return newID;
    }

    void* RenderingServer::getImGuiTextureID(const std::string& path) {
        if (!presentation) return nullptr;
        const auto key = VirtualFileSystem::Get().CacheIdentity(path, "imgui");
        if (key.empty()) return nullptr;
        const auto it = imGuiTextureCache.find(key);
        if (it != imGuiTextureCache.end()) return (void*)it->second;

        int id = acquireTexture(path);
        // Ensure the texture was loaded and exists in the bank
        if (id > 0 && id < textureBank.size() && textureBank[id].image.view != VK_NULL_HANDLE) {
            VkDescriptorSet ds = presentation->RegisterTexture(textureSampler, textureBank[id].image.view);
            imGuiTextureCache[key] = ds;
            return (void*)ds;
        }
        return nullptr;
    }

    //===============================================
    // PIPELINE LOGIC
    //===============================================

    bool RenderingServer::createGraphicsPipeline() {
        auto vertShaderCode = ReadShaderCode("shaders/shader.vert.spv");
        auto fragShaderCode = ReadShaderCode("shaders/shader.frag.spv");

        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);

        VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
        vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
        vertShaderStageInfo.module = vertShaderModule;
        vertShaderStageInfo.pName = "main";

        VkPipelineShaderStageCreateInfo fragShaderStageInfo{};
        fragShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        fragShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        fragShaderStageInfo.module = fragShaderModule;
        fragShaderStageInfo.pName = "main";

        VkPipelineShaderStageCreateInfo shaderStages[] = {vertShaderStageInfo, fragShaderStageInfo};
        
        auto bindingDescription = Vertex::getBindingDescription();
        auto attributeDescriptions = Vertex::getAttributeDescriptions();

        VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        
        vertexInputInfo.vertexBindingDescriptionCount = 1;
        vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
        vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
        vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

        VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
        inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        inputAssembly.primitiveRestartEnable = VK_FALSE;

        VkViewport viewport{};
        viewport.x = 0.0f; viewport.y = 0.0f;
        viewport.width = (float) swapChainExtent.width;
        viewport.height = (float) swapChainExtent.height;
        viewport.minDepth = 0.0f; viewport.maxDepth = 1.0f;

        VkRect2D scissor{};
        scissor.offset = {0, 0};
        scissor.extent = swapChainExtent;

        VkPipelineViewportStateCreateInfo viewportState{};
        viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewportState.viewportCount = 1;
        viewportState.pViewports = &viewport;
        viewportState.scissorCount = 1;
        viewportState.pScissors = &scissor;

        VkPipelineRasterizationStateCreateInfo rasterizer{};
        rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rasterizer.depthClampEnable = VK_FALSE;
        rasterizer.rasterizerDiscardEnable = VK_FALSE;
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.lineWidth = 1.0f;
        
        // This ensures the model draws even if the winding order is inverted.
        rasterizer.cullMode = VK_CULL_MODE_NONE; 
        
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

        VkPipelineMultisampleStateCreateInfo multisampling{};
        multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisampling.sampleShadingEnable = VK_FALSE;
        multisampling.rasterizationSamples = msaaSamples;

        VkPipelineDepthStencilStateCreateInfo depthStencil{};
        depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depthStencil.depthTestEnable = VK_TRUE; 
        depthStencil.depthWriteEnable = VK_FALSE; 
        depthStencil.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL; // Was LESS_OR_EQUAL

        // Infinity sky trick
        depthStencil.depthBoundsTestEnable = VK_FALSE;
        depthStencil.stencilTestEnable = VK_FALSE;

        VkPipelineColorBlendAttachmentState colorBlendAttachments[OPAQUE_COLOR_COUNT]{};
        
        // Attachment 0: Scene Color
        colorBlendAttachments[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        colorBlendAttachments[0].blendEnable = VK_TRUE;
        colorBlendAttachments[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        colorBlendAttachments[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        colorBlendAttachments[0].colorBlendOp = VK_BLEND_OP_ADD;
        colorBlendAttachments[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        colorBlendAttachments[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        colorBlendAttachments[0].alphaBlendOp = VK_BLEND_OP_ADD;

        // Attachment 1: Normal G-Buffer (Clone Attachment 0 to bypass the independentBlend rule!)
        colorBlendAttachments[1] = colorBlendAttachments[0]; 

        VkPipelineColorBlendStateCreateInfo colorBlending{};
        colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        colorBlending.attachmentCount = 2; 
        colorBlending.pAttachments = colorBlendAttachments;

        std::vector<VkDynamicState> dynamicStates = {
            VK_DYNAMIC_STATE_VIEWPORT,
            VK_DYNAMIC_STATE_SCISSOR
        };

        VkPipelineDynamicStateCreateInfo dynamicState{};
        dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
        dynamicState.pDynamicStates = dynamicStates.data();

        VkPushConstantRange pushConstant{};
        pushConstant.offset = 0;
        
        // The material and sky pipelines share this layout.
        pushConstant.size = sizeof(SkyboxPushConsts);
        
        pushConstant.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        
        VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
        pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pipelineLayoutInfo.setLayoutCount = 1;
        pipelineLayoutInfo.pSetLayouts = &descriptorSetLayout; 
        pipelineLayoutInfo.pushConstantRangeCount = 1;
        pipelineLayoutInfo.pPushConstantRanges = &pushConstant;
        
        if (pipelineLayout == VK_NULL_HANDLE) {
            if (vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &pipelineLayout) != VK_SUCCESS) return false;
        }

        VkGraphicsPipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = shaderStages;
        pipelineInfo.pVertexInputState = &vertexInputInfo;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlending;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = pipelineLayout;
        VkPipelineRenderingCreateInfo renderingInfo = makeScenePipelineRenderingInfo();
        pipelineInfo.pNext = &renderingInfo;

        if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &graphicsPipeline) != VK_SUCCESS) return false;

        auto skyVertCode = ReadShaderCode("shaders/sky.vert.spv");
        auto skyFragCode = ReadShaderCode("shaders/sky.frag.spv");
        VkShaderModule skyVertShaderModule = createShaderModule(skyVertCode);
        VkShaderModule skyFragShaderModule = createShaderModule(skyFragCode);
        
        VkPipelineShaderStageCreateInfo skyVertStageInfo{};
        skyVertStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        skyVertStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
        skyVertStageInfo.module = skyVertShaderModule;
        skyVertStageInfo.pName = "main";

        VkPipelineShaderStageCreateInfo skyFragStageInfo{};
        skyFragStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        skyFragStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        skyFragStageInfo.module = skyFragShaderModule;
        skyFragStageInfo.pName = "main";

        VkPipelineShaderStageCreateInfo skyShaderStages[] = {skyVertStageInfo, skyFragStageInfo};

        rasterizer.cullMode = VK_CULL_MODE_NONE;
        depthStencil.depthWriteEnable = VK_TRUE;
        depthStencil.depthTestEnable = VK_FALSE; 
        VkPipelineVertexInputStateCreateInfo emptyInputState{};
        emptyInputState.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = skyShaderStages;
        pipelineInfo.pVertexInputState = &emptyInputState; 
        pipelineInfo.layout = pipelineLayout;
        pipelineInfo.subpass = 0;
        pipelineInfo.basePipelineHandle = VK_NULL_HANDLE;
        renderingInfo = makeScenePipelineRenderingInfo(OPAQUE_COLOR_COUNT);
        colorBlending.attachmentCount = OPAQUE_COLOR_COUNT;
        colorBlendAttachments[1].colorWriteMask = 0;

        if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &skyPipeline) != VK_SUCCESS) {
            throw std::runtime_error("failed to create sky pipeline");
        }
        vkDestroyShaderModule(device, skyVertShaderModule, nullptr);
        vkDestroyShaderModule(device, skyFragShaderModule, nullptr);

        // Both weather sprite draws depth-test against opaque geometry. Only HDR color changes.
        depthStencil.depthTestEnable = VK_TRUE;
        depthStencil.depthWriteEnable = VK_FALSE;
        colorBlendAttachments[0].colorWriteMask &= ~VK_COLOR_COMPONENT_A_BIT;
        renderingInfo = makeScenePipelineRenderingInfo();
        colorBlending.attachmentCount = FORWARD_COLOR_COUNT;

        const VkVertexInputBindingDescription spriteBinding{0, sizeof(AtmosphericCloudSprite), VK_VERTEX_INPUT_RATE_INSTANCE};
        const VkVertexInputAttributeDescription spriteAttrs[] = {
            {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(AtmosphericCloudSprite, centerAndRoll)},
            {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(AtmosphericCloudSprite, halfSizeSeedDepth)},
            {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(AtmosphericCloudSprite, tintAndOpacity)}
        };
        VkPipelineVertexInputStateCreateInfo spriteInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        spriteInput.vertexBindingDescriptionCount = 1;
        spriteInput.pVertexBindingDescriptions = &spriteBinding;
        spriteInput.vertexAttributeDescriptionCount = std::size(spriteAttrs);
        spriteInput.pVertexAttributeDescriptions = spriteAttrs;

        const auto createWeatherSpritePipeline = [&](const char* vert, const char* frag,
                                                      const VkPipelineVertexInputStateCreateInfo& input,
                                                      VkBlendFactor dst, VkPipeline& pipeline) {
            skyShaderStages[0].module = createShaderModule(ReadShaderCode(vert));
            skyShaderStages[1].module = createShaderModule(ReadShaderCode(frag));
            pipelineInfo.pVertexInputState = &input;
            colorBlendAttachments[0].dstColorBlendFactor = dst;
            const auto result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
            vkDestroyShaderModule(device, skyShaderStages[0].module, nullptr);
            vkDestroyShaderModule(device, skyShaderStages[1].module, nullptr);
            return result == VK_SUCCESS;
        };
        const VkVertexInputBindingDescription billboardBinding{0, sizeof(BillboardInstance), VK_VERTEX_INPUT_RATE_INSTANCE};
        const VkVertexInputAttributeDescription billboardAttrs[] = {
            {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(BillboardInstance, centerAndRoll)},
            {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(BillboardInstance, halfSize)},
            {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(BillboardInstance, color)},
            {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(BillboardInstance, uvRect)}
        };
        auto billboardInput = spriteInput;
        billboardInput.vertexAttributeDescriptionCount = std::size(billboardAttrs);
        billboardInput.pVertexBindingDescriptions = &billboardBinding;
        billboardInput.pVertexAttributeDescriptions = billboardAttrs;

        bool weatherPipelinesCreated =
            createWeatherSpritePipeline("shaders/rain.vert.spv", "shaders/rain.frag.spv",
                emptyInputState, VK_BLEND_FACTOR_ONE, rainPipeline) &&
            createWeatherSpritePipeline("shaders/cloud.vert.spv", "shaders/cloud.frag.spv",
                spriteInput, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, cloudPipeline) &&
            createWeatherSpritePipeline("shaders/billboard.vert.spv", "shaders/billboard.frag.spv",
                billboardInput, VK_BLEND_FACTOR_ONE, billboardPipeline);
        if (weatherPipelinesCreated && cloudAtlasPipeline == VK_NULL_HANDLE) {
            // The lighting atlas is independent of viewport size and MSAA.
            renderingInfo = makeScenePipelineRenderingInfo(1, false);
            renderingInfo.pColorAttachmentFormats = &CLOUD_ATLAS_FORMAT;
            multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            depthStencil.depthTestEnable = VK_FALSE;
            colorBlending.attachmentCount = 1;
            colorBlendAttachments[0].colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
            colorBlendAttachments[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            weatherPipelinesCreated = createWeatherSpritePipeline("shaders/cloud_atlas.vert.spv", "shaders/cloud_atlas.frag.spv",
                spriteInput, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, cloudAtlasPipeline);
        }

        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);

        return weatherPipelinesCreated;
    }

    bool RenderingServer::createMaterialPipeline(bool translucent) {
        auto vertShaderCode = ReadShaderCode("shaders/shader.vert.spv");
        auto fragShaderCode = ReadShaderCode(translucent ? "shaders/material_transparent.frag.spv" : "shaders/material.frag.spv");
        
        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);

        VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
        vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
        vertShaderStageInfo.module = vertShaderModule;
        vertShaderStageInfo.pName = "main";

        VkPipelineShaderStageCreateInfo fragShaderStageInfo{};
        fragShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        fragShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        fragShaderStageInfo.module = fragShaderModule;
        fragShaderStageInfo.pName = "main";
        const VkBool32 blendMaterial = VK_TRUE;
        const VkSpecializationMapEntry entry{0, 0, sizeof(blendMaterial)};
        const VkSpecializationInfo specialization{1, &entry, sizeof(blendMaterial), &blendMaterial};
        fragShaderStageInfo.pSpecializationInfo = translucent ? &specialization : nullptr;

        VkPipelineShaderStageCreateInfo shaderStages[] = {vertShaderStageInfo, fragShaderStageInfo};

        // --- 2. VERTEX INPUT ---
        auto bindingDescription = Vertex::getBindingDescription();
        auto attributeDescriptions = Vertex::getAttributeDescriptions();

        VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertexInputInfo.vertexBindingDescriptionCount = 1;
        vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
        vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
        vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

        VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        inputAssembly.primitiveRestartEnable = VK_FALSE;

        VkViewport viewport{0.0f, 0.0f, (float)swapChainExtent.width, (float)swapChainExtent.height, 0.0f, 1.0f};
        VkRect2D scissor{{0, 0}, swapChainExtent};

        VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewportState.viewportCount = 1;
        viewportState.pViewports = &viewport;
        viewportState.scissorCount = 1;
        viewportState.pScissors = &scissor;

        // --- 3. RASTERIZER ---
        VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterizer.depthClampEnable = VK_FALSE;
        rasterizer.rasterizerDiscardEnable = VK_FALSE;
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.lineWidth = 1.0f;
        rasterizer.cullMode = VK_CULL_MODE_BACK_BIT; 
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

        // --- 4. MULTISAMPLING & DEPTH ---
        VkPipelineMultisampleStateCreateInfo multisampling{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisampling.sampleShadingEnable = VK_FALSE;
        multisampling.rasterizationSamples = msaaSamples;

        VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depthStencil.depthTestEnable = VK_TRUE;
        depthStencil.depthWriteEnable = !translucent;
        depthStencil.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;

        VkPipelineColorBlendAttachmentState colorBlendAttachments[OPAQUE_COLOR_COUNT]{};
        constexpr VkColorComponentFlags rgba = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        colorBlendAttachments[0].colorWriteMask = rgba;
        colorBlendAttachments[0].blendEnable = translucent;
        colorBlendAttachments[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        colorBlendAttachments[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        colorBlendAttachments[0].colorBlendOp = VK_BLEND_OP_ADD;
        colorBlendAttachments[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        colorBlendAttachments[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        colorBlendAttachments[0].alphaBlendOp = VK_BLEND_OP_ADD;
        // Preserve the opaque surface's normal and roughness for SSR.
        colorBlendAttachments[1].colorWriteMask = translucent ? 0 : rgba;
        colorBlendAttachments[2].colorWriteMask = rgba;
        colorBlendAttachments[3].colorWriteMask = rgba;

        VkPipelineColorBlendStateCreateInfo colorBlending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        colorBlending.logicOpEnable = VK_FALSE;
        colorBlending.attachmentCount = translucent ? FORWARD_COLOR_COUNT : OPAQUE_COLOR_COUNT;
        colorBlending.pAttachments = colorBlendAttachments;

        const std::array dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
            VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE};
        VkPipelineDynamicStateCreateInfo dynamicState{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
        dynamicState.pDynamicStates = dynamicStates.data();

        // --- 6. PIPELINE CREATION ---
        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = shaderStages;
        pipelineInfo.pVertexInputState = &vertexInputInfo;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlending;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = pipelineLayout; 
        VkPipelineRenderingCreateInfo renderingInfo = makeScenePipelineRenderingInfo(colorBlending.attachmentCount);
        pipelineInfo.pNext = &renderingInfo;

        auto& pipeline = translucent ? transparentPipeline : opaquePipeline;
        const VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
        return result == VK_SUCCESS;
    }

    bool RenderingServer::ProjectShaderKey::operator<(const ProjectShaderKey& other) const {
        if (vertexShader != other.vertexShader) return vertexShader < other.vertexShader;
        if (fragmentShader != other.fragmentShader) return fragmentShader < other.fragmentShader;
        if (blend != other.blend) return blend < other.blend;
        if (cull != other.cull) return cull < other.cull;
        if (depthTest != other.depthTest) return depthTest < other.depthTest;
        return depthWrite < other.depthWrite;
    }

    bool RenderingServer::ProjectShaderKey::operator==(const ProjectShaderKey& other) const {
        return vertexShader == other.vertexShader && fragmentShader == other.fragmentShader &&
            blend == other.blend && cull == other.cull && depthTest == other.depthTest &&
            depthWrite == other.depthWrite;
    }

    std::string RenderingServer::loadProjectShader(const std::string& path, std::vector<uint32_t>& code) {
        constexpr std::size_t maxShaderBytes = 256 * 1024;
        auto& vfs = VirtualFileSystem::Get();
        const auto size = vfs.FileSize(path);
        if (!size) return "Project shader not found: " + path;
        if (*size < 5 * sizeof(uint32_t) || *size > maxShaderBytes || *size % sizeof(uint32_t))
            return "Invalid SPIR-V byte size: " + path;
        const auto bytes = vfs.ReadFile(path);
        if (bytes.size() != *size) return "Could not read complete project shader: " + path;
        code.resize(bytes.size() / sizeof(uint32_t));
        std::memcpy(code.data(), bytes.data(), bytes.size());
        return {};
    }

    bool RenderingServer::canonicalizeProjectTextures(std::array<ProjectTextureConfig, ProjectMaxTextures>& textures,
        std::string& error) {
        auto& vfs = VirtualFileSystem::Get();
        for (std::size_t i = 0; i < textures.size(); ++i) {
            auto& texture = textures[i];
            if (texture.path.empty()) {
                texture.role = MaterialTextureRole::Color;
                continue;
            }
            if (texture.role != MaterialTextureRole::Color && texture.role != MaterialTextureRole::Data &&
                texture.role != MaterialTextureRole::Normal) {
                error = "Texture binding " + std::to_string(i) + " has an unknown texture role";
                return false;
            }
            if (std::filesystem::path(texture.path).is_absolute()) {
                error = "Texture binding " + std::to_string(i) + " requires a project-relative path: " + texture.path;
                return false;
            }
            std::string referenceError;
            auto canonical = vfs.CanonicalProjectReference(texture.path, &referenceError);
            if (canonical.empty()) {
                error = "Texture binding " + std::to_string(i) + " '" + texture.path + "': " + referenceError;
                return false;
            }
            texture.path = std::move(canonical);
        }
        return true;
    }

    bool RenderingServer::acquireProjectTextures(
        const std::array<ProjectTextureConfig, ProjectMaxTextures>& textures,
        std::array<int, ProjectMaxTextures>& ids, std::string& error) {
        // Stage only uncached images. A failed binding must not consume texture
        // bank slots or change the cache identities of any earlier bindings.
        struct PendingTexture {
            std::string key;
            VulkanImage image;
        };
        std::array<PendingTexture, ProjectMaxTextures> pending;
        std::size_t pendingCount = 0;
        const auto firstNewId = textureMap.size() + 1;
        for (std::size_t i = 0; i < textures.size(); ++i) {
            const auto& texture = textures[i];
            if (texture.path.empty()) continue;
            auto fail = [&](const std::string& reason) {
                error = "Texture binding " + std::to_string(i) + " '" + texture.path + "': " + reason;
                return false;
            };
            auto key = materialTextureKey(texture.path, texture.role);
            if (key.empty()) return fail("Not a valid project resource");
            if (const auto cached = cache.textures.find(key); cached != cache.textures.end()) {
                ids[i] = cached->second;
                continue;
            }
            const auto end = pending.begin() + pendingCount;
            const auto staged = std::find_if(pending.begin(), end, [&](const auto& entry) { return entry.key == key; });
            if (staged != end) {
                ids[i] = static_cast<int>(firstNewId + (staged - pending.begin()));
                continue;
            }
            if (firstNewId + pendingCount >= MAX_TEXTURES)
                return fail("Texture bank is full (" + std::to_string(MAX_TEXTURES - 1) + " asset slots)");
            std::string diagnostic;
            VulkanImage image;
            try {
                image = loadMaterialTexture(texture.path, texture.role, &diagnostic);
            } catch (const std::runtime_error& e) {
                return fail(e.what());
            }
            if (image.view == VK_NULL_HANDLE)
                return fail(diagnostic.empty() ? "Could not upload texture image" : diagnostic);
            ids[i] = static_cast<int>(firstNewId + pendingCount);
            pending[pendingCount++] = {std::move(key), std::move(image)};
        }
        for (std::size_t i = 0; i < pendingCount; ++i)
            registerTexture(pending[i].key, std::move(pending[i].image));
        return true;
    }

    BillboardMaterialResult RenderingServer::loadBillboardMaterial(BillboardMaterial& material, BillboardMaterialId id,
        const BillboardMaterialDesc& desc) {
        if (desc.texture.path.empty()) return {0, "A textured billboard material requires a texture path"};
        if (desc.texture.role != MaterialTextureRole::Color && desc.texture.role != MaterialTextureRole::Data)
            return {0, "Billboard textures require the Color or Data role"};
        if (!std::isfinite(desc.emissiveIntensity) || desc.emissiveIntensity < 0.0f)
            return {0, "Billboard emissive intensity must be finite and nonnegative"};

        std::array<ProjectTextureConfig, ProjectMaxTextures> textures{};
        textures.front() = desc.texture;
        std::array<int, ProjectMaxTextures> ids{};
        std::string error;
        if (!canonicalizeProjectTextures(textures, error) || !acquireProjectTextures(textures, ids, error))
            return {0, std::move(error)};
        material.id = id;
        material.texture = static_cast<uint32_t>(ids.front());
        material.intensity = desc.emissiveIntensity;
        material.texturePath = textures.front().path;
        material.role = desc.texture.role;
        return {id, {}};
    }

    BillboardMaterialResult RenderingServer::RegisterBillboardMaterial(const BillboardMaterialDesc& desc) {
        if (device == VK_NULL_HANDLE) return {0, "Renderer not initialized"};
        std::string canonicalPath;
        if (!desc.texture.path.empty()) {
            std::string referenceError;
            canonicalPath = VirtualFileSystem::Get().CanonicalProjectReference(desc.texture.path, &referenceError);
        }
        if (!canonicalPath.empty()) {
            const auto existing = std::find_if(billboardMaterials.begin(), billboardMaterials.end(),
                [&](const auto& material) {
                    return material.id != 0 && material.references != 0 &&
                           material.texturePath == canonicalPath && material.role == desc.texture.role &&
                           material.intensity == desc.emissiveIntensity;
                });
            if (existing != billboardMaterials.end()) {
                ++existing->references;
                return {existing->id, {}};
            }
        }
        const auto slot = std::find_if(billboardMaterials.begin(), billboardMaterials.end(),
                                      [](const auto& material) { return material.id == 0; });
        if (slot == billboardMaterials.end()) return {0, "Billboard material limit reached"};
        const auto id = nextBillboardMaterial++ * MAX_BILLBOARD_MATERIALS + (slot - billboardMaterials.begin());
        auto result = loadBillboardMaterial(*slot, id, desc);
        if (result) slot->references = 1;
        return result;
    }

    BillboardMaterialResult RenderingServer::UpdateBillboardMaterial(BillboardMaterialId id, const BillboardMaterialDesc& desc) {
        auto& slot = billboardMaterials[id % MAX_BILLBOARD_MATERIALS];
        if (!id || slot.id != id) return {0, "Unknown billboard material"};
        std::string canonicalPath;
        if (!desc.texture.path.empty()) {
            std::string referenceError;
            canonicalPath = VirtualFileSystem::Get().CanonicalProjectReference(desc.texture.path, &referenceError);
        }
        if (!canonicalPath.empty() && slot.texturePath == canonicalPath && slot.role == desc.texture.role &&
            slot.intensity == desc.emissiveIntensity)
            return {slot.id, {}};
        if (slot.references > 1) {
            if (!canonicalPath.empty()) {
                const auto matching = std::find_if(billboardMaterials.begin(), billboardMaterials.end(),
                    [&](const auto& material) {
                        return &material != &slot && material.id != 0 && material.references != 0 &&
                               material.texturePath == canonicalPath && material.role == desc.texture.role &&
                               material.intensity == desc.emissiveIntensity;
                    });
                if (matching != billboardMaterials.end()) {
                    ++matching->references;
                    --slot.references;
                    return {matching->id, {}};
                }
            }
            const auto replacement = std::find_if(billboardMaterials.begin(), billboardMaterials.end(),
                [](const auto& material) { return material.id == 0; });
            if (replacement == billboardMaterials.end()) return {0, "Billboard material limit reached"};
            const auto newId = nextBillboardMaterial++ * MAX_BILLBOARD_MATERIALS +
                (replacement - billboardMaterials.begin());
            auto result = loadBillboardMaterial(*replacement, newId, desc);
            if (!result) return result;
            replacement->references = 1;
            --slot.references;
            return result;
        }
        // Old image/sampler references live in the scene descriptor set. This
        // edits CPU metadata only; pending draws already captured their index.
        return loadBillboardMaterial(slot, id, desc);
    }

    bool RenderingServer::ReleaseBillboardMaterial(BillboardMaterialId id) {
        auto& slot = billboardMaterials[id % MAX_BILLBOARD_MATERIALS];
        if (!id || slot.id != id) return false;
        if (slot.references > 1) {
            --slot.references;
            return true;
        }
        slot = {};
        return true;
    }

    void RenderingServer::writeProjectDescriptorSet(VkDescriptorSet set,
        const std::array<int, ProjectMaxTextures>& ids) {
        if (set == VK_NULL_HANDLE) return;
        std::array<VkDescriptorImageInfo, ProjectMaxTextures> images{};
        std::array<VkWriteDescriptorSet, ProjectMaxTextures> writes{};
        for (std::size_t i = 0; i < ProjectMaxTextures; ++i) {
            const int id = ids[i];
            const VkImageView view = id > 0 && static_cast<std::size_t>(id) < textureBank.size() &&
                textureBank[id].image.view != VK_NULL_HANDLE ? textureBank[id].image.view : textureImage.view;
            images[i] = {materialSampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = set;
            writes[i].dstBinding = static_cast<uint32_t>(i);
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].descriptorCount = 1;
            writes[i].pImageInfo = &images[i];
        }
        vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
    }

    VkDescriptorSet RenderingServer::allocateProjectDescriptorSet(std::string& error) {
        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = projectDescriptorPool;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &projectDescriptorSetLayout;
        VkDescriptorSet set = VK_NULL_HANDLE;
        const VkResult result = vkAllocateDescriptorSets(device, &alloc, &set);
        if (result != VK_SUCCESS) {
            error = "Could not allocate project material descriptor set (VkResult " + std::to_string(result) + ")";
            return VK_NULL_HANDLE;
        }
        return set;
    }

    void RenderingServer::updateProjectMaterialDescriptors() {
        for (auto& [id, material] : projectMaterials)
            writeProjectDescriptorSet(material.descriptorSet, material.textureIds);
    }

    void RenderingServer::destroyRetiredProjectResource(const ProjectRetirement& retirement) {
        if (retirement.pipeline != VK_NULL_HANDLE)
            vkDestroyPipeline(device, retirement.pipeline, nullptr);
        if (retirement.descriptorSet != VK_NULL_HANDLE)
            vkFreeDescriptorSets(device, projectDescriptorPool, 1, &retirement.descriptorSet);
    }

    void RenderingServer::retireProjectResource(const ProjectRetirement& retirement) {
        if (retirement.afterSerial <= completedSubmitSerial)
            destroyRetiredProjectResource(retirement);
        else
            projectRetirements.push_back(retirement);
    }

    void RenderingServer::collectRetiredProjectResources() {
        const auto end = std::remove_if(projectRetirements.begin(), projectRetirements.end(), [&](const auto& entry) {
            if (entry.afterSerial > completedSubmitSerial) return false;
            destroyRetiredProjectResource(entry);
            return true;
        });
        projectRetirements.erase(end, projectRetirements.end());
    }

    void RenderingServer::finishProjectSubmissions() {
        completedSubmitSerial = lastSubmitSerial;
        collectRetiredProjectResources();
    }

    ProjectMaterialResult RenderingServer::RegisterProjectMaterial(const ProjectMaterialDesc& desc) {
        if (device == VK_NULL_HANDLE) return {0, "Renderer not initialized"};
        if (projectDescriptorPool == VK_NULL_HANDLE)
            return {0, "Project texture descriptor pool is not initialized"};
        if (desc.blend != ProjectBlend::Opaque && desc.blend != ProjectBlend::Alpha && desc.blend != ProjectBlend::Additive)
            return {0, "Unknown project material blend state"};
        if (desc.cull != ProjectCull::None && desc.cull != ProjectCull::Front && desc.cull != ProjectCull::Back)
            return {0, "Unknown project material cull state"};
        if (desc.depthWrite && (!desc.depthTest || desc.blend != ProjectBlend::Opaque))
            return {0, "Depth writes require an opaque material with depth testing enabled"};

        auto& vfs = VirtualFileSystem::Get();
        ProjectMaterialDesc canonical = desc;
        std::string error;
        for (auto* path : {&canonical.vertexShader, &canonical.fragmentShader}) {
            if (std::filesystem::path(*path).is_absolute())
                return {0, "Project graphics stages require project-relative paths: " + *path};
            auto reference = vfs.CanonicalProjectReference(*path, &error);
            if (reference.empty()) return {0, "Shader '" + *path + "': " + error};
            *path = std::move(reference);
        }
        if (!canonicalizeProjectTextures(canonical.textures, error)) return {0, error};

        const auto sameMaterial = [](const ProjectMaterialDesc& a, const ProjectMaterialDesc& b) {
            if (a.vertexShader != b.vertexShader || a.fragmentShader != b.fragmentShader ||
                a.blend != b.blend || a.cull != b.cull || a.depthTest != b.depthTest || a.depthWrite != b.depthWrite)
                return false;
            for (std::size_t i = 0; i < a.textures.size(); ++i) {
                if (a.textures[i].path != b.textures[i].path || a.textures[i].role != b.textures[i].role)
                    return false;
            }
            return true;
        };
        ProjectMaterialId match = 0;
        for (const auto& [id, registered] : projectMaterials) {
            if (sameMaterial(registered.desc, canonical) && (!match || id < match))
                match = id;
        }
        if (match) {
            if (!projectMaterials.at(match).program->pipelines.count(msaaSamples))
                return {0, "Registered shader has no compatible pipeline for the current sample count"};
            return {match, {}};
        }
        if (projectMaterials.size() >= MAX_PROJECT_MATERIALS)
            return {0, "Project material limit reached (" + std::to_string(MAX_PROJECT_MATERIALS) + ")"};

        ProjectShaderKey key;
        key.vertexShader = canonical.vertexShader;
        key.fragmentShader = canonical.fragmentShader;
        key.blend = canonical.blend;
        key.cull = canonical.cull;
        key.depthTest = canonical.depthTest;
        key.depthWrite = canonical.depthWrite;

        auto programIt = projectPrograms.find(key);
        const bool insertedProgram = programIt == projectPrograms.end();
        if (insertedProgram) {
            ProjectProgram program;
            program.key = key;
            if (auto diagnostic = loadProjectShader(key.vertexShader, program.vertex); !diagnostic.empty())
                return {0, std::move(diagnostic)};
            if (auto diagnostic = loadProjectShader(key.fragmentShader, program.fragment); !diagnostic.empty())
                return {0, std::move(diagnostic)};
            ProjectGraphicsInterface interface;
            if (auto diagnostic = ValidateProjectGraphics(program.vertex, program.fragment, &interface); !diagnostic.empty())
                return {0, key.vertexShader + " + " + key.fragmentShader + ": " + diagnostic};
            program.usesUV = interface.usesUV;
            program.textureBindings = interface.textureBindings;
            programIt = projectPrograms.emplace(key, std::move(program)).first;
        }

        auto ensureLayout = [&]() -> std::string {
            if (projectMaterialLayout != VK_NULL_HANDLE) return {};
            const VkPushConstantRange range{PROJECT_DRAW_STAGES, 0, sizeof(ProjectDrawPush)};
            const VkDescriptorSetLayout setLayouts[] = { projectDescriptorSetLayout };
            VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            layout.setLayoutCount = 1;
            layout.pSetLayouts = setLayouts;
            layout.pushConstantRangeCount = 1;
            layout.pPushConstantRanges = &range;
            const auto result = vkCreatePipelineLayout(device, &layout, nullptr, &projectMaterialLayout);
            if (result != VK_SUCCESS)
                return "Could not create project shader layout (VkResult " + std::to_string(result) + ")";
            return {};
        };
        auto discardUnusedProgram = [&]() {
            if (!insertedProgram || projectPrograms.find(key) == projectPrograms.end()) return;
            for (const auto& [samples, pipeline] : projectPrograms.at(key).pipelines)
                vkDestroyPipeline(device, pipeline, nullptr);
            projectPrograms.erase(key);
        };
        if (auto diagnostic = ensureLayout(); !diagnostic.empty()) {
            discardUnusedProgram();
            return {0, std::move(diagnostic)};
        }
        auto& program = programIt->second;
        if (!program.pipelines.count(msaaSamples)) {
            VkPipeline pipeline = VK_NULL_HANDLE;
            const auto result = createProjectPipelineVariant(program, msaaSamples, pipeline);
            if (result != VK_SUCCESS) {
                discardUnusedProgram();
                return {0, "Could not create project shader pipeline (VkResult " + std::to_string(result) + "): " +
                    key.vertexShader + " + " + key.fragmentShader};
            }
            program.pipelines.emplace(msaaSamples, pipeline);
        }

        const VkDescriptorSet descriptorSet = allocateProjectDescriptorSet(error);
        if (descriptorSet == VK_NULL_HANDLE) {
            discardUnusedProgram();
            return {0, std::move(error)};
        }
        std::array<int, ProjectMaxTextures> textureIds{};
        if (!acquireProjectTextures(canonical.textures, textureIds, error)) {
            vkFreeDescriptorSets(device, projectDescriptorPool, 1, &descriptorSet);
            discardUnusedProgram();
            return {0, std::move(error)};
        }
        writeProjectDescriptorSet(descriptorSet, textureIds);

        ProjectMaterial material;
        material.desc = std::move(canonical);
        material.textureIds = textureIds;
        material.descriptorSet = descriptorSet;
        material.program = &program;
        const ProjectMaterialId id = nextProjectMaterial++;
        projectMaterials.emplace(id, std::move(material));
        return {id, {}};
    }

    VkResult RenderingServer::createProjectPipelineVariant(const ProjectProgram& program,
        VkSampleCountFlagBits samples, VkPipeline& pipeline) {
        pipeline = VK_NULL_HANDLE;
        if (projectMaterialLayout == VK_NULL_HANDLE) return VK_ERROR_INITIALIZATION_FAILED;
        const bool opaque = program.key.blend == ProjectBlend::Opaque;
        const auto vertex = createShaderModule(program.vertex);
        if (vertex == VK_NULL_HANDLE) return VK_ERROR_INITIALIZATION_FAILED;
        const auto fragment = createShaderModule(program.fragment);
        if (fragment == VK_NULL_HANDLE) {
            vkDestroyShaderModule(device, vertex, nullptr);
            return VK_ERROR_INITIALIZATION_FAILED;
        }
        const VkPipelineShaderStageCreateInfo stages[] = {
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex, "main"},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragment, "main"}
        };

        const auto binding = Vertex::getBindingDescription();
        const auto engineAttributes = Vertex::getAttributeDescriptions();
        const VkVertexInputAttributeDescription attributes[] = {engineAttributes[0], engineAttributes[3]};
        VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertexInput.vertexBindingDescriptionCount = 1;
        vertexInput.pVertexBindingDescriptions = &binding;
        vertexInput.vertexAttributeDescriptionCount = program.usesUV ? 2u : 1u;
        vertexInput.pVertexAttributeDescriptions = attributes;

        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = program.key.cull == ProjectCull::Back ? VK_CULL_MODE_BACK_BIT :
            program.key.cull == ProjectCull::Front ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;
        raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = samples;
        VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depth.depthTestEnable = program.key.depthTest;
        depth.depthWriteEnable = program.key.depthWrite;
        depth.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;

        VkPipelineColorBlendAttachmentState attachments[OPAQUE_COLOR_COUNT]{};
        auto& color = attachments[0]; // Custom shaders never write stock PBR outputs.
        color.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        color.blendEnable = !opaque;
        color.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        const bool additive = program.key.blend == ProjectBlend::Additive;
        color.dstColorBlendFactor = additive ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        color.colorBlendOp = VK_BLEND_OP_ADD;
        color.srcAlphaBlendFactor = additive ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE;
        color.dstAlphaBlendFactor = additive ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        color.alphaBlendOp = VK_BLEND_OP_ADD;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount = opaque ? OPAQUE_COLOR_COUNT : FORWARD_COLOR_COUNT;
        blend.pAttachments = attachments;
        const std::array dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_FRONT_FACE};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
        dynamic.pDynamicStates = dynamicStates.data();

        auto renderingInfo = makeScenePipelineRenderingInfo(blend.attachmentCount);
        VkGraphicsPipelineCreateInfo createInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        createInfo.pNext = &renderingInfo;
        createInfo.stageCount = static_cast<uint32_t>(std::size(stages));
        createInfo.pStages = stages;
        createInfo.pVertexInputState = &vertexInput;
        createInfo.pInputAssemblyState = &assembly;
        createInfo.pViewportState = &viewport;
        createInfo.pRasterizationState = &raster;
        createInfo.pMultisampleState = &multisample;
        createInfo.pDepthStencilState = &depth;
        createInfo.pColorBlendState = &blend;
        createInfo.pDynamicState = &dynamic;
        createInfo.layout = projectMaterialLayout;

        VkPipeline handle = VK_NULL_HANDLE;
        const auto result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &createInfo, nullptr, &handle);
        vkDestroyShaderModule(device, fragment, nullptr);
        vkDestroyShaderModule(device, vertex, nullptr);
        if (result == VK_SUCCESS)
            pipeline = handle;
        else if (handle != VK_NULL_HANDLE)
            vkDestroyPipeline(device, handle, nullptr);
        return result;
    }

    ProjectShaderReloadResult RenderingServer::ReloadProjectMaterials() {
        ProjectShaderReloadResult result;
        if (device == VK_NULL_HANDLE) {
            result.error = "Renderer not initialized";
            return result;
        }
        if (projectPrograms.empty()) {
            result.error = "No project materials are registered";
            return result;
        }
        if (projectMaterialLayout == VK_NULL_HANDLE) {
            result.error = "Project shader layout is not initialized";
            return result;
        }
        for (auto& [key, program] : projectPrograms) {
            ProjectProgram replacement;
            replacement.key = key;
            std::string diagnostic = loadProjectShader(key.vertexShader, replacement.vertex);
            if (diagnostic.empty())
                diagnostic = loadProjectShader(key.fragmentShader, replacement.fragment);
            if (diagnostic.empty()) {
                ProjectGraphicsInterface interface;
                diagnostic = ValidateProjectGraphics(replacement.vertex, replacement.fragment, &interface);
                if (diagnostic.empty()) {
                    replacement.usesUV = interface.usesUV;
                    replacement.textureBindings = interface.textureBindings;
                }
            }
            std::map<VkSampleCountFlagBits, VkPipeline> variants;
            if (diagnostic.empty()) {
                std::set<VkSampleCountFlagBits> sampleCounts;
                for (const auto& [samples, pipeline] : program.pipelines)
                    sampleCounts.insert(samples);
                sampleCounts.insert(msaaSamples);
                for (const auto samples : sampleCounts) {
                    VkPipeline pipeline = VK_NULL_HANDLE;
                    const auto created = createProjectPipelineVariant(replacement, samples, pipeline);
                    if (created != VK_SUCCESS) {
                        diagnostic = "Could not create " + std::to_string(static_cast<unsigned>(samples)) +
                            "x MSAA pipeline (VkResult " + std::to_string(created) + ")";
                        break;
                    }
                    variants.emplace(samples, pipeline);
                }
            }
            if (!diagnostic.empty()) {
                for (const auto& [samples, pipeline] : variants)
                    vkDestroyPipeline(device, pipeline, nullptr);
                result.failed++;
                if (!result.error.empty()) result.error += "; ";
                result.error += key.fragmentShader + ": " + diagnostic;
                continue;
            }
            for (const auto& [samples, pipeline] : program.pipelines)
                retireProjectResource({program.lastUsedSerial, pipeline, VK_NULL_HANDLE});
            program.lastUsedSerial = 0;
            program.vertex = std::move(replacement.vertex);
            program.fragment = std::move(replacement.fragment);
            program.usesUV = replacement.usesUV;
            program.textureBindings = replacement.textureBindings;
            program.pipelines = std::move(variants);
            result.reloaded++;
        }
        if (result.reloaded == 0 && result.failed == 0)
            result.error = "No project materials were reloaded";
        return result;
    }

    ProjectMaterialResult RenderingServer::UpdateProjectMaterialTextures(ProjectMaterialId materialId,
        const std::array<ProjectTextureConfig, ProjectMaxTextures>& textures) {
        if (device == VK_NULL_HANDLE) return {0, "Renderer not initialized"};
        const auto it = projectMaterials.find(materialId);
        if (it == projectMaterials.end())
            return {0, "Unknown project material " + std::to_string(materialId)};
        auto canonical = textures;
        std::string error;
        if (!canonicalizeProjectTextures(canonical, error)) return {0, std::move(error)};
        bool unchanged = true;
        for (std::size_t i = 0; i < canonical.size(); ++i) {
            if (it->second.desc.textures[i].path != canonical[i].path ||
                it->second.desc.textures[i].role != canonical[i].role) {
                unchanged = false;
                break;
            }
        }
        if (unchanged) return {materialId, {}};

        auto& material = it->second;
        const bool inFlight = material.descriptorLastUsedSerial > completedSubmitSerial;
        const VkDescriptorSet descriptorSet = inFlight ? allocateProjectDescriptorSet(error) : material.descriptorSet;
        if (descriptorSet == VK_NULL_HANDLE) return {0, std::move(error)};

        std::array<int, ProjectMaxTextures> textureIds{};
        if (!acquireProjectTextures(canonical, textureIds, error)) {
            if (inFlight) vkFreeDescriptorSets(device, projectDescriptorPool, 1, &descriptorSet);
            return {0, std::move(error)};
        }

        writeProjectDescriptorSet(descriptorSet, textureIds);
        if (inFlight)
            retireProjectResource({material.descriptorLastUsedSerial, VK_NULL_HANDLE, material.descriptorSet});
        material.desc.textures = std::move(canonical);
        material.textureIds = textureIds;
        material.descriptorSet = descriptorSet;
        material.descriptorLastUsedSerial = 0;
        return {materialId, {}};
    }

    void RenderingServer::destroyProjectMaterials() {
        finishProjectSubmissions();
        if (projectDescriptorPool != VK_NULL_HANDLE)
            vkResetDescriptorPool(device, projectDescriptorPool, 0);
        projectMaterials.clear();
        for (const auto& [key, program] : projectPrograms) {
            for (const auto& [samples, pipeline] : program.pipelines)
                vkDestroyPipeline(device, pipeline, nullptr);
        }
        projectPrograms.clear();
        projectOpaqueDraws.clear();
        if (projectMaterialLayout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device, projectMaterialLayout, nullptr);
            projectMaterialLayout = VK_NULL_HANDLE;
        }
    }

    bool RenderingServer::createFoliagePipelines() {
        auto vertShaderCode = ReadShaderCode("shaders/foliage.vert.spv");
        auto fragShaderCode = ReadShaderCode("shaders/foliage.frag.spv");

        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);

        VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
        vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
        vertShaderStageInfo.module = vertShaderModule;
        vertShaderStageInfo.pName = "main";

        VkPipelineShaderStageCreateInfo fragShaderStageInfo{};
        fragShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        fragShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        fragShaderStageInfo.module = fragShaderModule;
        fragShaderStageInfo.pName = "main";

        VkPipelineShaderStageCreateInfo shaderStages[] = { vertShaderStageInfo, fragShaderStageInfo };

        auto bindingDescription = Vertex::getBindingDescription();
        auto attributeDescriptions = Vertex::getAttributeDescriptions();

        VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertexInputInfo.vertexBindingDescriptionCount = 1;
        vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
        vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
        vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

        VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        inputAssembly.primitiveRestartEnable = VK_FALSE;

        VkViewport viewport{0.0f, 0.0f, (float)swapChainExtent.width, (float)swapChainExtent.height, 0.0f, 1.0f};
        VkRect2D scissor{{0, 0}, swapChainExtent};
        VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewportState.viewportCount = 1;
        viewportState.pViewports = &viewport;
        viewportState.scissorCount = 1;
        viewportState.pScissors = &scissor;

        VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterizer.depthClampEnable = VK_FALSE;
        rasterizer.rasterizerDiscardEnable = VK_FALSE;
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.lineWidth = 1.0f;
        rasterizer.cullMode = VK_CULL_MODE_NONE; // Double-sided foliage cards
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

        VkPipelineMultisampleStateCreateInfo multisampling{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisampling.sampleShadingEnable = VK_FALSE;
        multisampling.rasterizationSamples = msaaSamples;
        multisampling.alphaToCoverageEnable = (msaaSamples != VK_SAMPLE_COUNT_1_BIT) ? VK_TRUE : VK_FALSE;

        VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depthStencil.depthTestEnable = VK_TRUE;
        depthStencil.depthWriteEnable = VK_TRUE;
        depthStencil.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;

        VkPipelineColorBlendAttachmentState colorBlendAttachments[OPAQUE_COLOR_COUNT]{};
        colorBlendAttachments[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        std::fill_n(colorBlendAttachments + 1, OPAQUE_COLOR_COUNT - 1, colorBlendAttachments[0]);

        VkPipelineColorBlendStateCreateInfo colorBlending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        colorBlending.logicOpEnable = VK_FALSE;
        colorBlending.attachmentCount = OPAQUE_COLOR_COUNT;
        colorBlending.pAttachments = colorBlendAttachments;

        std::vector<VkDynamicState> dynamicStates = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamicState{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
        dynamicState.pDynamicStates = dynamicStates.data();

        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = shaderStages;
        pipelineInfo.pVertexInputState = &vertexInputInfo;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlending;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = pipelineLayout;
        VkPipelineRenderingCreateInfo renderingInfo = makeScenePipelineRenderingInfo(OPAQUE_COLOR_COUNT);
        pipelineInfo.pNext = &renderingInfo;

        if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &foliagePipeline) != VK_SUCCESS) {
            vkDestroyShaderModule(device, fragShaderModule, nullptr);
            vkDestroyShaderModule(device, vertShaderModule, nullptr);
            return false;
        }

        // Single-sided variant for solid tree trunks/branches
        rasterizer.cullMode = VK_CULL_MODE_BACK_BIT;
        multisampling.alphaToCoverageEnable = VK_FALSE;
        if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &foliageCulledPipeline) != VK_SUCCESS) {
            vkDestroyShaderModule(device, fragShaderModule, nullptr);
            vkDestroyShaderModule(device, vertShaderModule, nullptr);
            return false;
        }

        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
        return true;
    }

    VkVertexInputBindingDescription RenderingServer::groveInstanceBinding() {
        return {1, sizeof(GroveGPUInstance), VK_VERTEX_INPUT_RATE_INSTANCE};
    }

    std::array<VkVertexInputAttributeDescription, 7> RenderingServer::groveInstanceAttributes() {
        return {{
            {8, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveGPUInstance, model) + 0},
            {9, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveGPUInstance, model) + 16},
            {10, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveGPUInstance, model) + 32},
            {11, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveGPUInstance, model) + 48},
            {12, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveGPUInstance, tint)},
            {13, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveGPUInstance, wind)},
            {16, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveGPUInstance, planet)}
        }};
    }

    bool RenderingServer::createGrovePipelines() {
        if (grovePipeline != VK_NULL_HANDLE) return true;
        auto vertShaderCode = ReadShaderCode("shaders/grove.vert.spv");
        auto fragShaderCode = ReadShaderCode("shaders/grove.frag.spv");
        if (vertShaderCode.empty() || fragShaderCode.empty()) {
            std::cerr << "[Grove] Missing instanced vegetation shader\n";
            return false;
        }
        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);
        if (vertShaderModule == VK_NULL_HANDLE || fragShaderModule == VK_NULL_HANDLE) {
            if (vertShaderModule != VK_NULL_HANDLE) vkDestroyShaderModule(device, vertShaderModule, nullptr);
            if (fragShaderModule != VK_NULL_HANDLE) vkDestroyShaderModule(device, fragShaderModule, nullptr);
            return false;
        }
        VkPipelineShaderStageCreateInfo stages[] = {
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT,
                vertShaderModule, "main", nullptr},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT,
                fragShaderModule, "main", nullptr}
        };

        const auto vertexAttributes = Vertex::getAttributeDescriptions();
        const auto instanceAttributes = groveInstanceAttributes();
        std::array<VkVertexInputAttributeDescription, 17> attributes{};
        std::copy(vertexAttributes.begin(), vertexAttributes.end(), attributes.begin());
        std::copy(instanceAttributes.begin(), instanceAttributes.end(),
            attributes.begin() + static_cast<std::ptrdiff_t>(vertexAttributes.size()));
        const auto vertexBinding = Vertex::getBindingDescription();
        const auto instanceBinding = groveInstanceBinding();
        std::array<VkVertexInputBindingDescription, 2> bindings{vertexBinding, instanceBinding};

        VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertexInputInfo.vertexBindingDescriptionCount = static_cast<uint32_t>(bindings.size());
        vertexInputInfo.pVertexBindingDescriptions = bindings.data();
        vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size());
        vertexInputInfo.pVertexAttributeDescriptions = attributes.data();

        VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        inputAssembly.primitiveRestartEnable = VK_FALSE;

        VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterizer.depthClampEnable = VK_FALSE;
        rasterizer.rasterizerDiscardEnable = VK_FALSE;
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.lineWidth = 1.0f;
        rasterizer.cullMode = VK_CULL_MODE_NONE;
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

        VkPipelineMultisampleStateCreateInfo multisampling{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisampling.sampleShadingEnable = VK_FALSE;
        multisampling.rasterizationSamples = msaaSamples;

        VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depthStencil.depthTestEnable = VK_TRUE;
        depthStencil.depthWriteEnable = VK_TRUE;
        depthStencil.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;

        VkPipelineColorBlendAttachmentState colorBlendAttachments[OPAQUE_COLOR_COUNT]{};
        constexpr VkColorComponentFlags rgba = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        for (auto& attachment : colorBlendAttachments) {
            attachment.colorWriteMask = rgba;
            attachment.blendEnable = VK_FALSE;
        }
        VkPipelineColorBlendStateCreateInfo colorBlending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        colorBlending.logicOpEnable = VK_FALSE;
        colorBlending.attachmentCount = OPAQUE_COLOR_COUNT;
        colorBlending.pAttachments = colorBlendAttachments;

        const std::array dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
            VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE};
        VkPipelineDynamicStateCreateInfo dynamicState{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
        dynamicState.pDynamicStates = dynamicStates.data();

        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInputInfo;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlending;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = pipelineLayout;
        VkPipelineRenderingCreateInfo renderingInfo = makeScenePipelineRenderingInfo(OPAQUE_COLOR_COUNT);
        pipelineInfo.pNext = &renderingInfo;

        const VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &grovePipeline);
        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
        if (result != VK_SUCCESS) {
            grovePipeline = VK_NULL_HANDLE;
            std::cerr << "[Grove] Could not create instanced vegetation pipeline (VkResult " << result << ")\n";
            return false;
        }
        return true;
    }

    bool RenderingServer::createGroveImpostorPipeline() {
        if (groveImpostorPipeline != VK_NULL_HANDLE) return true;
        auto vertShaderCode = ReadShaderCode("shaders/grove_impostor.vert.spv");
        auto fragShaderCode = ReadShaderCode("shaders/grove_impostor.frag.spv");
        if (vertShaderCode.empty() || fragShaderCode.empty()) {
            std::cerr << "[Grove] Missing impostor shader\n";
            return false;
        }
        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);
        if (vertShaderModule == VK_NULL_HANDLE || fragShaderModule == VK_NULL_HANDLE) {
            if (vertShaderModule != VK_NULL_HANDLE) vkDestroyShaderModule(device, vertShaderModule, nullptr);
            if (fragShaderModule != VK_NULL_HANDLE) vkDestroyShaderModule(device, fragShaderModule, nullptr);
            return false;
        }
        VkPipelineShaderStageCreateInfo stages[] = {
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT,
                vertShaderModule, "main", nullptr},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT,
                fragShaderModule, "main", nullptr}
        };
        const VkVertexInputBindingDescription binding{0, sizeof(GroveImpostorGPUInstance), VK_VERTEX_INPUT_RATE_INSTANCE};
        std::array<VkVertexInputAttributeDescription, 8> attributes{{
            {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveImpostorGPUInstance, model) + 0},
            {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveImpostorGPUInstance, model) + 16},
            {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveImpostorGPUInstance, model) + 32},
            {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveImpostorGPUInstance, model) + 48},
            {4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveImpostorGPUInstance, atlas)},
            {5, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveImpostorGPUInstance, frame)},
            {6, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveImpostorGPUInstance, tint)},
            {7, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GroveImpostorGPUInstance, planet)}
        }};
        VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertexInputInfo.vertexBindingDescriptionCount = 1;
        vertexInputInfo.pVertexBindingDescriptions = &binding;
        vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size());
        vertexInputInfo.pVertexAttributeDescriptions = attributes.data();
        VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.lineWidth = 1.0f;
        rasterizer.cullMode = VK_CULL_MODE_NONE;
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        VkPipelineMultisampleStateCreateInfo multisampling{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisampling.rasterizationSamples = msaaSamples;
        VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depthStencil.depthTestEnable = VK_TRUE;
        depthStencil.depthWriteEnable = VK_TRUE;
        depthStencil.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
        VkPipelineColorBlendAttachmentState colorBlendAttachments[OPAQUE_COLOR_COUNT]{};
        constexpr VkColorComponentFlags rgba = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        for (auto& attachment : colorBlendAttachments) {
            attachment.colorWriteMask = rgba;
            attachment.blendEnable = VK_FALSE;
        }
        VkPipelineColorBlendStateCreateInfo colorBlending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        colorBlending.attachmentCount = OPAQUE_COLOR_COUNT;
        colorBlending.pAttachments = colorBlendAttachments;
        const std::array dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamicState{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
        dynamicState.pDynamicStates = dynamicStates.data();
        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInputInfo;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlending;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = pipelineLayout;
        VkPipelineRenderingCreateInfo renderingInfo = makeScenePipelineRenderingInfo(OPAQUE_COLOR_COUNT);
        pipelineInfo.pNext = &renderingInfo;
        const VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &groveImpostorPipeline);
        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
        if (result != VK_SUCCESS) {
            groveImpostorPipeline = VK_NULL_HANDLE;
            std::cerr << "[Grove] Could not create impostor pipeline (VkResult " << result << ")\n";
            return false;
        }
        return true;
    }

    bool RenderingServer::createGroveCullPipeline() {
        if (groveCullPipeline != VK_NULL_HANDLE) return true;
        auto shaderCode = ReadShaderCode("shaders/grove_cull.comp.spv");
        if (shaderCode.empty()) {
            std::cerr << "[Grove] Missing GPU culling compute shader\n";
            return false;
        }
        VkShaderModule shaderModule = createShaderModule(shaderCode);
        if (shaderModule == VK_NULL_HANDLE) return false;

        VkPushConstantRange pushConstant{};
        pushConstant.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        pushConstant.offset = 0;
        pushConstant.size = sizeof(GroveCullPushConsts);
        if (pushConstant.size > 128) {
            vkDestroyShaderModule(device, shaderModule, nullptr);
            return false;
        }
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &descriptorSetLayout;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &pushConstant;
        if (vkCreatePipelineLayout(device, &layoutInfo, nullptr, &groveCullPipelineLayout) != VK_SUCCESS) {
            vkDestroyShaderModule(device, shaderModule, nullptr);
            return false;
        }

        VkComputePipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipelineInfo.layout = groveCullPipelineLayout;
        pipelineInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipelineInfo.stage.module = shaderModule;
        pipelineInfo.stage.pName = "main";
        const VkResult result = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &groveCullPipeline);
        vkDestroyShaderModule(device, shaderModule, nullptr);
        if (result != VK_SUCCESS) {
            std::cerr << "[Grove] Could not create GPU culling pipeline (VkResult " << result << ")\n";
            vkDestroyPipelineLayout(device, groveCullPipelineLayout, nullptr);
            groveCullPipelineLayout = VK_NULL_HANDLE;
            groveCullPipeline = VK_NULL_HANDLE;
            return false;
        }
        return true;
    }

    bool RenderingServer::createGroveHiZPipeline() {
        if (groveHiZPipeline != VK_NULL_HANDLE) return true;
        auto shaderCode = ReadShaderCode("shaders/grove_hiz.comp.spv");
        if (shaderCode.empty()) {
            std::cerr << "[Grove] Missing Hi-Z pyramid compute shader\n";
            return false;
        }
        VkShaderModule shaderModule = createShaderModule(shaderCode);
        if (shaderModule == VK_NULL_HANDLE) return false;
        struct GroveHiZPushConsts {
            int32_t sourceWidth = 0;
            int32_t sourceHeight = 0;
            int32_t destWidth = 0;
            int32_t destHeight = 0;
        };
        VkPushConstantRange pushConstant{};
        pushConstant.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        pushConstant.offset = 0;
        pushConstant.size = sizeof(GroveHiZPushConsts);
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &groveHiZDescriptorSetLayout;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &pushConstant;
        if (vkCreatePipelineLayout(device, &layoutInfo, nullptr, &groveHiZPipelineLayout) != VK_SUCCESS) {
            vkDestroyShaderModule(device, shaderModule, nullptr);
            return false;
        }
        VkComputePipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipelineInfo.layout = groveHiZPipelineLayout;
        pipelineInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipelineInfo.stage.module = shaderModule;
        pipelineInfo.stage.pName = "main";
        const VkResult result = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &groveHiZPipeline);
        vkDestroyShaderModule(device, shaderModule, nullptr);
        if (result != VK_SUCCESS) {
            std::cerr << "[Grove] Could not create Hi-Z parent pipeline (VkResult " << result << ")\n";
            vkDestroyPipelineLayout(device, groveHiZPipelineLayout, nullptr);
            groveHiZPipelineLayout = VK_NULL_HANDLE;
            groveHiZPipeline = VK_NULL_HANDLE;
            return false;
        }
        return true;
    }

    bool RenderingServer::createGroveShadowPipelines() {
        if (groveShadowPipeline != VK_NULL_HANDLE && groveAreaShadowPipeline != VK_NULL_HANDLE &&
            groveShadowMaskPipeline != VK_NULL_HANDLE && groveAreaShadowMaskPipeline != VK_NULL_HANDLE) return true;
        if (shadowPipelineLayout == VK_NULL_HANDLE || shadowRenderPass == VK_NULL_HANDLE) return false;
        auto vertShaderCode = ReadShaderCode("shaders/grove_shadow.vert.spv");
        if (vertShaderCode.empty()) {
            std::cerr << "[Grove] Missing instanced vegetation shadow shader\n";
            return false;
        }
        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        if (vertShaderModule == VK_NULL_HANDLE) return false;
        VkPipelineShaderStageCreateInfo stages[2] = {};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT,
            vertShaderModule, "main", nullptr};

        const auto vertexAttributes = Vertex::getAttributeDescriptions();
        const auto instanceAttributes = groveInstanceAttributes();
        std::array<VkVertexInputAttributeDescription, 17> attributes{};
        std::copy(vertexAttributes.begin(), vertexAttributes.end(), attributes.begin());
        std::copy(instanceAttributes.begin(), instanceAttributes.end(),
            attributes.begin() + static_cast<std::ptrdiff_t>(vertexAttributes.size()));
        const auto vertexBinding = Vertex::getBindingDescription();
        const auto instanceBinding = groveInstanceBinding();
        std::array<VkVertexInputBindingDescription, 2> bindings{vertexBinding, instanceBinding};
        VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertexInputInfo.vertexBindingDescriptionCount = static_cast<uint32_t>(bindings.size());
        vertexInputInfo.pVertexBindingDescriptions = bindings.data();
        vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size());
        vertexInputInfo.pVertexAttributeDescriptions = attributes.data();

        VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        inputAssembly.primitiveRestartEnable = VK_FALSE;
        VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterizer.depthClampEnable = VK_FALSE;
        rasterizer.rasterizerDiscardEnable = VK_FALSE;
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.lineWidth = 1.0f;
        rasterizer.cullMode = VK_CULL_MODE_NONE;
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rasterizer.depthBiasEnable = VK_TRUE;
        rasterizer.depthBiasConstantFactor = 1.25f;
        rasterizer.depthBiasSlopeFactor = 1.75f;
        VkPipelineMultisampleStateCreateInfo multisampling{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depthStencil.depthTestEnable = VK_TRUE;
        depthStencil.depthWriteEnable = VK_TRUE;
        depthStencil.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
        const std::array dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS};
        VkPipelineDynamicStateCreateInfo dynamicState{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
        dynamicState.pDynamicStates = dynamicStates.data();

        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.stageCount = 1;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInputInfo;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = nullptr;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = shadowPipelineLayout;
        pipelineInfo.renderPass = shadowRenderPass;
        pipelineInfo.subpass = 0;

        auto createPair = [&](VkPipeline& cascade, VkPipeline& area) {
            rasterizer.depthClampEnable = VK_TRUE;
            if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &cascade) != VK_SUCCESS) return false;
            rasterizer.depthClampEnable = VK_FALSE;
            return vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &area) == VK_SUCCESS;
        };
        // Every Grove shadow tier uses the dither-aware fragment so opaque and masked LOD crossfades match.
        bool success = false;
        {
            auto fragShaderCode = ReadShaderCode("shaders/grove_shadow_mask.frag.spv");
            VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);
            if (fragShaderModule == VK_NULL_HANDLE) {
                success = false;
            } else {
                stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                    VK_SHADER_STAGE_FRAGMENT_BIT, fragShaderModule, "main", nullptr};
                pipelineInfo.stageCount = 2;
                success = createPair(groveShadowPipeline, groveAreaShadowPipeline) &&
                          createPair(groveShadowMaskPipeline, groveAreaShadowMaskPipeline);
                vkDestroyShaderModule(device, fragShaderModule, nullptr);
            }
        }
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
        if (!success) {
            if (groveShadowPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, groveShadowPipeline, nullptr);
            if (groveAreaShadowPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, groveAreaShadowPipeline, nullptr);
            if (groveShadowMaskPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, groveShadowMaskPipeline, nullptr);
            if (groveAreaShadowMaskPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, groveAreaShadowMaskPipeline, nullptr);
            groveShadowPipeline = groveAreaShadowPipeline = groveShadowMaskPipeline = groveAreaShadowMaskPipeline = VK_NULL_HANDLE;
        }
        return success;
    }

    void RenderingServer::collectGroveGpuTimings(uint32_t frameIndex, uint64_t completedSubmitSerial) {
        if (!groveTimestampSupported || groveTimestampPool == VK_NULL_HANDLE || frameIndex >= MAX_FRAMES_IN_FLIGHT) return;
        const uint64_t serial = groveTimestampSubmitSerials[frameIndex];
        if (serial == 0 || serial > completedSubmitSerial || !groveTimingRecorded[frameIndex]) return;
        std::array<uint64_t, GROVE_TIMESTAMP_COUNT> values{};
        const uint32_t frameBase = frameIndex * GROVE_TIMESTAMP_COUNT;
        const uint32_t passes = std::min<uint32_t>(groveTimingShadowPasses[frameIndex],
                                                    MAX_GROVE_TIMESTAMP_SHADOW_PASSES);
        const uint32_t colorBase = 2u + MAX_GROVE_TIMESTAMP_SHADOW_PASSES * 5u;
        const uint32_t frameStartSlot = colorBase + GROVE_COLOR_TIMESTAMP_SLOTS;
        const uint32_t frameEndSlot = frameStartSlot + 1u;
        const uint32_t prefixCount = 2u + passes * 5u;
        const VkResult prefixResult = vkGetQueryPoolResults(device, groveTimestampPool,
            frameBase, prefixCount, sizeof(uint64_t) * prefixCount, values.data(), sizeof(uint64_t),
            VK_QUERY_RESULT_64_BIT);
        const VkResult colorResult = vkGetQueryPoolResults(device, groveTimestampPool,
            frameBase + colorBase, GROVE_TIMESTAMP_COUNT - colorBase,
            sizeof(uint64_t) * (GROVE_TIMESTAMP_COUNT - colorBase), values.data() + colorBase,
            sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
        groveTimestampSubmitSerials[frameIndex] = 0;
        groveTimingRecorded[frameIndex] = 0;
        if (prefixResult != VK_SUCCESS || colorResult != VK_SUCCESS) return;
        const uint64_t mask = groveTimestampValidBits >= 64
            ? std::numeric_limits<uint64_t>::max()
            : ((uint64_t(1) << groveTimestampValidBits) - 1ULL);
        const auto deltaMs = [&](uint32_t first, uint32_t second) {
            const uint64_t elapsed = (values[second] - values[first]) & mask;
            return static_cast<double>(elapsed) * static_cast<double>(groveTimestampPeriod) * 1e-6;
        };
        groveStats.gpuTimingAvailable = true;
        groveStats.gpuUploadMs = deltaMs(0, 1);
        double shadowCull = 0.0;
        double shadowFinalize = 0.0;
        double shadowRender = 0.0;
        for (uint32_t pass = 0; pass < passes; ++pass) {
            const uint32_t base = 2 + pass * 5;
            shadowCull += deltaMs(base, base + 1);
            shadowFinalize += deltaMs(base + 1, base + 2);
            shadowRender += deltaMs(base + 3, base + 4);
        }
        groveStats.gpuShadowCullMs = shadowCull;
        groveStats.gpuShadowFinalizeMs = shadowFinalize;
        groveStats.gpuShadowRenderMs = shadowRender;
        groveStats.gpuColorCullMs = deltaMs(colorBase, colorBase + 1);
        groveStats.gpuColorFinalizeMs = deltaMs(colorBase + 1, colorBase + 2);
        groveStats.gpuColorRenderMs = deltaMs(colorBase + 3, colorBase + 4);
        groveStats.gpuOpaqueMs = deltaMs(colorBase + 7, colorBase + 8);
        groveStats.gpuHiZBuildMs = deltaMs(colorBase + 8, colorBase + 9);
        groveStats.gpuImpostorMs = deltaMs(colorBase + 5, colorBase + 6);
        groveStats.gpuFrameMs = deltaMs(frameStartSlot, frameEndSlot);
        groveStats.gpuTotalMs = groveStats.gpuUploadMs + shadowCull + shadowFinalize + shadowRender +
            groveStats.gpuColorCullMs + groveStats.gpuColorFinalizeMs + groveStats.gpuColorRenderMs +
            groveStats.gpuImpostorMs;
    }

    Grove::RenderStats RenderingServer::GetGroveStats() const {
        return groveStats;
    }

    bool RenderingServer::createWaterPipeline() {
        auto vertShaderCode = ReadShaderCode("shaders/water.vert.spv");
        auto fragShaderCode = ReadShaderCode("shaders/water.frag.spv");

        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);

        VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
        vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
        vertShaderStageInfo.module = vertShaderModule;
        vertShaderStageInfo.pName = "main";

        VkPipelineShaderStageCreateInfo fragShaderStageInfo{};
        fragShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        fragShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        fragShaderStageInfo.module = fragShaderModule;
        fragShaderStageInfo.pName = "main";

        VkPipelineShaderStageCreateInfo shaderStages[] = {vertShaderStageInfo, fragShaderStageInfo};

        auto bindingDescription = Vertex::getBindingDescription();
        auto attributeDescriptions = Vertex::getAttributeDescriptions();
        
        VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertexInputInfo.vertexBindingDescriptionCount = 1;
        vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
        vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
        vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

        VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
        inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        inputAssembly.primitiveRestartEnable = VK_FALSE;

        VkViewport viewport{};
        viewport.x = 0.0f; viewport.y = 0.0f;
        viewport.width = (float)swapChainExtent.width;
        viewport.height = (float)swapChainExtent.height;
        viewport.minDepth = 0.0f; viewport.maxDepth = 1.0f;

        VkRect2D scissor{};
        scissor.offset = {0, 0};
        scissor.extent = swapChainExtent;

        VkPipelineViewportStateCreateInfo viewportState{};
        viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewportState.viewportCount = 1;
        viewportState.pViewports = &viewport;
        viewportState.scissorCount = 1;
        viewportState.pScissors = &scissor;

        VkPipelineRasterizationStateCreateInfo rasterizer{};
        rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rasterizer.depthClampEnable = VK_FALSE;
        rasterizer.rasterizerDiscardEnable = VK_FALSE;
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.lineWidth = 1.0f;
        rasterizer.cullMode = VK_CULL_MODE_NONE; 
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

        VkPipelineMultisampleStateCreateInfo multisampling{};
        multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisampling.sampleShadingEnable = VK_FALSE;
        multisampling.rasterizationSamples = msaaSamples;

        VkPipelineDepthStencilStateCreateInfo depthStencil{};
        depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depthStencil.depthTestEnable = VK_TRUE; 
        depthStencil.depthWriteEnable = VK_FALSE; 
        depthStencil.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;

        VkPipelineColorBlendAttachmentState colorBlendAttachments[2] = {};
        
        // Attachment 0: Scene Color
        colorBlendAttachments[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        colorBlendAttachments[0].blendEnable = VK_TRUE;
        colorBlendAttachments[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        colorBlendAttachments[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        colorBlendAttachments[0].colorBlendOp = VK_BLEND_OP_ADD;
        colorBlendAttachments[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        colorBlendAttachments[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        colorBlendAttachments[0].alphaBlendOp = VK_BLEND_OP_ADD;

        // Attachment 1: Normal G-Buffer (Clone Attachment 0 to bypass the independentBlend rule!)
        colorBlendAttachments[1] = colorBlendAttachments[0]; 

        VkPipelineColorBlendStateCreateInfo colorBlending{};
        colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        colorBlending.attachmentCount = 2; 
        colorBlending.pAttachments = colorBlendAttachments;

        VkGraphicsPipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = shaderStages;
        pipelineInfo.pVertexInputState = &vertexInputInfo;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlending;
        pipelineInfo.layout = pipelineLayout;
        VkPipelineRenderingCreateInfo renderingInfo = makeScenePipelineRenderingInfo();
        pipelineInfo.pNext = &renderingInfo;

        if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &waterPipeline) != VK_SUCCESS) {
             return false;
        }

        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);

        return true;
    }

    bool RenderingServer::createCompositePipeline() {
        auto vertShaderCode = ReadShaderCode("shaders/fullscreen_vert.vert.spv");
        auto fragShaderCode = ReadShaderCode("shaders/bloom_composite.frag.spv");
        
        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);
        
        VkPipelineShaderStageCreateInfo stages[2] = {};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertShaderModule, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragShaderModule, "main", nullptr};
        
        VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE};
        VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, nullptr, 1, nullptr};
        VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, nullptr, 0, VK_FALSE, VK_FALSE, VK_POLYGON_MODE_FILL, VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE, VK_FALSE, 0, 0, 0, 1.0f};
        VkPipelineMultisampleStateCreateInfo multisampling{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, nullptr, 0, VK_SAMPLE_COUNT_1_BIT};
        
        VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depthStencil.depthTestEnable = VK_FALSE;
        depthStencil.depthWriteEnable = VK_FALSE;
        
        VkPipelineColorBlendAttachmentState colorBlendAttachment{};
        colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        colorBlendAttachment.blendEnable = VK_FALSE; 

        VkPipelineColorBlendStateCreateInfo colorBlending{};
        colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        colorBlending.attachmentCount = 1;
        colorBlending.pAttachments = &colorBlendAttachment;
        
        std::vector<VkDynamicState> dynamicStates = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamicState{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, (uint32_t)dynamicStates.size(), dynamicStates.data()};
        
        if (compositePipelineLayout == VK_NULL_HANDLE) {
            VkPushConstantRange pushConstantRange{};
            pushConstantRange.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
            pushConstantRange.offset = 0;
            pushConstantRange.size = sizeof(PostProcessPushConstants);

            VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            layoutInfo.setLayoutCount = 1;
            layoutInfo.pSetLayouts = &postProcessLayout;
            layoutInfo.pushConstantRangeCount = 1;
            layoutInfo.pPushConstantRanges = &pushConstantRange;

            if (vkCreatePipelineLayout(device, &layoutInfo, nullptr, &compositePipelineLayout) != VK_SUCCESS) {
                return false;
            }
        }
    
        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInputInfo;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlending;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = compositePipelineLayout;
        pipelineInfo.renderPass = compositeRenderPass; 
        pipelineInfo.subpass = 0;
    
        VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &compositePipeline);
        
        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
    
        return result == VK_SUCCESS;
    }

    bool RenderingServer::createShadowPipeline() {
        auto vertShaderCode = ReadShaderCode("shaders/shadow.vert.spv");
        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        
        VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
        vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
        vertShaderStageInfo.module = vertShaderModule;
        vertShaderStageInfo.pName = "main";
        
        VkPipelineShaderStageCreateInfo shaderStages[] = {vertShaderStageInfo,
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
        
        // Vertex Input (We only need Position for shadows to save bandwidth)
        auto bindingDescription = Vertex::getBindingDescription();
        auto attributeDescriptions = Vertex::getAttributeDescriptions();
        
        // Use only Position (Location 0) for shadows if possible, but reusing standard layout is easier
        VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertexInputInfo.vertexBindingDescriptionCount = 1;
        vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
        vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
        vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();
        
        VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
        inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        inputAssembly.primitiveRestartEnable = VK_FALSE;
        
        // Viewport & Scissor (Dynamic)
        VkPipelineViewportStateCreateInfo viewportState{};
        viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;
        
        // Rasterizer (Depth Bias is CRITICAL for Shadows)
        VkPipelineRasterizationStateCreateInfo rasterizer{};
        rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rasterizer.depthClampEnable = VK_TRUE; // This is the critical change
        rasterizer.rasterizerDiscardEnable = VK_FALSE;
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.lineWidth = 1.0f;
        rasterizer.cullMode = VK_CULL_MODE_NONE; // Standard for shadow maps
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rasterizer.depthBiasEnable = VK_TRUE; // Assuming you are using depth bias
        rasterizer.depthBiasConstantFactor = 1.25f; // Tweak these if you see acne
        rasterizer.depthBiasSlopeFactor = 1.75f;
        
        VkPipelineMultisampleStateCreateInfo multisampling{};
        multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        
        // Depth Stencil
        VkPipelineDepthStencilStateCreateInfo depthStencil{};
        depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depthStencil.depthTestEnable = VK_TRUE;
        depthStencil.depthWriteEnable = VK_TRUE;
        depthStencil.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
        
        std::vector<VkDynamicState> dynamicStates = {
            VK_DYNAMIC_STATE_VIEWPORT,
            VK_DYNAMIC_STATE_SCISSOR,
            VK_DYNAMIC_STATE_DEPTH_BIAS // Allow dynamic bias tweaking
        };
    
        VkPipelineDynamicStateCreateInfo dynamicState{};
        dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
        dynamicState.pDynamicStates = dynamicStates.data();
    
        // Push Constants for LightVP and Entity ID
        VkPushConstantRange pushConstant{};
        pushConstant.stageFlags = VK_SHADER_STAGE_VERTEX_BIT; // Only Vertex needed
        pushConstant.offset = 0;
        pushConstant.size = sizeof(ShadowPushConsts); // 64 (mat4) + 4 (uint)
    
        VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
        pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pipelineLayoutInfo.setLayoutCount = 1;
        pipelineLayoutInfo.pSetLayouts = &descriptorSetLayout;
        pipelineLayoutInfo.pushConstantRangeCount = 1;
        pipelineLayoutInfo.pPushConstantRanges = &pushConstant;
    
        if (vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &shadowPipelineLayout) != VK_SUCCESS) {
            vkDestroyShaderModule(device, vertShaderModule, nullptr);
            return false;
        }
    
        VkGraphicsPipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pipelineInfo.stageCount = 1; // Only Vertex Stage!
        pipelineInfo.pStages = shaderStages;
        pipelineInfo.pVertexInputState = &vertexInputInfo;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = nullptr; // No color attachment
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = shadowPipelineLayout;
        pipelineInfo.renderPass = shadowRenderPass;
        pipelineInfo.subpass = 0;
    
        const auto createShadowPair = [&](VkPipeline& cascade, VkPipeline& area) {
            rasterizer.depthClampEnable = VK_TRUE;
            if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &cascade) != VK_SUCCESS) {
                return false;
            }
            // Perspective shadows must clip at the near plane. Depth clamping
            // can drop casters that straddle the emitter plane.
            rasterizer.depthClampEnable = VK_FALSE;
            return vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &area) == VK_SUCCESS;
        };
        bool success = createShadowPair(shadowPipeline, areaShadowPipeline);
        if (success) {
            auto fragShader = createShaderModule(ReadShaderCode("shaders/shadow_mask.frag.spv"));
            shaderStages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            shaderStages[1].module = fragShader;
            shaderStages[1].pName = "main";
            pipelineInfo.stageCount = 2;
            success = createShadowPair(shadowMaskPipeline, areaShadowMaskPipeline);
            vkDestroyShaderModule(device, fragShader, nullptr);
        }
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
        return success;
    }

    bool RenderingServer::createFoliageShadowPipeline() {
        auto vertShaderCode = ReadShaderCode("shaders/shadow_foliage.vert.spv");
        auto fragShaderCode = ReadShaderCode("shaders/shadow_foliage.frag.spv");
        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);

        VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
        vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
        vertShaderStageInfo.module = vertShaderModule;
        vertShaderStageInfo.pName = "main";

        VkPipelineShaderStageCreateInfo fragShaderStageInfo{};
        fragShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        fragShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        fragShaderStageInfo.module = fragShaderModule;
        fragShaderStageInfo.pName = "main";

        VkPipelineShaderStageCreateInfo shaderStages[] = { vertShaderStageInfo, fragShaderStageInfo };

        auto bindingDescription = Vertex::getBindingDescription();
        auto attributeDescriptions = Vertex::getAttributeDescriptions();
        VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertexInputInfo.vertexBindingDescriptionCount = 1;
        vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
        vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
        vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

        VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
        inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        inputAssembly.primitiveRestartEnable = VK_FALSE;

        VkPipelineViewportStateCreateInfo viewportState{};
        viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rasterizer{};
        rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rasterizer.depthClampEnable = VK_TRUE;
        rasterizer.rasterizerDiscardEnable = VK_FALSE;
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.lineWidth = 1.0f;
        rasterizer.cullMode = VK_CULL_MODE_NONE;
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rasterizer.depthBiasEnable = VK_TRUE;
        rasterizer.depthBiasConstantFactor = 1.25f;
        rasterizer.depthBiasSlopeFactor = 1.75f;

        VkPipelineMultisampleStateCreateInfo multisampling{};
        multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo depthStencil{};
        depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depthStencil.depthTestEnable = VK_TRUE;
        depthStencil.depthWriteEnable = VK_TRUE;
        depthStencil.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;

        std::vector<VkDynamicState> dynamicStates = {
            VK_DYNAMIC_STATE_VIEWPORT,
            VK_DYNAMIC_STATE_SCISSOR,
            VK_DYNAMIC_STATE_DEPTH_BIAS
        };
        VkPipelineDynamicStateCreateInfo dynamicState{};
        dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
        dynamicState.pDynamicStates = dynamicStates.data();

        VkPushConstantRange pushConstant{};
        pushConstant.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        pushConstant.offset = 0;
        pushConstant.size = sizeof(FoliageShadowPushConsts);

        VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
        pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pipelineLayoutInfo.setLayoutCount = 1;
        pipelineLayoutInfo.pSetLayouts = &descriptorSetLayout;
        pipelineLayoutInfo.pushConstantRangeCount = 1;
        pipelineLayoutInfo.pPushConstantRanges = &pushConstant;

        if (foliageShadowPipelineLayout == VK_NULL_HANDLE) {
            if (vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &foliageShadowPipelineLayout) != VK_SUCCESS) {
                vkDestroyShaderModule(device, fragShaderModule, nullptr);
                vkDestroyShaderModule(device, vertShaderModule, nullptr);
                return false;
            }
        }

        VkGraphicsPipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = shaderStages;
        pipelineInfo.pVertexInputState = &vertexInputInfo;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = nullptr;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = foliageShadowPipelineLayout;
        pipelineInfo.renderPass = shadowRenderPass;
        pipelineInfo.subpass = 0;

        auto result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &foliageShadowPipeline);
        if (result == VK_SUCCESS) {
            rasterizer.depthClampEnable = VK_FALSE;
            result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &areaFoliageShadowPipeline);
        }

        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
        return result == VK_SUCCESS;
    }

    bool RenderingServer::createSSRPipeline(bool resolve) {
        if (ssrPipelineLayout == VK_NULL_HANDLE) {
            VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SSRPushConstants)};
            VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            layoutInfo.setLayoutCount = 1;
            layoutInfo.pSetLayouts = &ssrDescriptorLayout;
            layoutInfo.pushConstantRangeCount = 1;
            layoutInfo.pPushConstantRanges = &range;
            if (vkCreatePipelineLayout(device, &layoutInfo, nullptr, &ssrPipelineLayout) != VK_SUCCESS) return false;
        }
        auto vertShaderCode = ReadShaderCode("shaders/fullscreen_vert.vert.spv");
        auto fragShaderCode = ReadShaderCode(resolve ? "shaders/ssr_resolve.frag.spv" : "shaders/ssr.frag.spv");

        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);

        VkPipelineShaderStageCreateInfo stages[2] = {};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertShaderModule, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragShaderModule, "main", nullptr};

        VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE};
        VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, nullptr, 1, nullptr};
        
        VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.lineWidth = 1.0f;
        rasterizer.cullMode = VK_CULL_MODE_NONE;

        VkPipelineMultisampleStateCreateInfo multisampling{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisampling.rasterizationSamples = resolve ? msaaSamples : VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};

        VkPipelineColorBlendAttachmentState colorBlendAttachment{};
        colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
        if (resolve) {
            // Apply the signed change to opaque lighting rather than adding a second specular lobe.
            colorBlendAttachment.blendEnable = VK_TRUE;
            colorBlendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            colorBlendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            colorBlendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
        } else {
            colorBlendAttachment.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
        }

        VkPipelineColorBlendStateCreateInfo colorBlending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        colorBlending.attachmentCount = 1;
        colorBlending.pAttachments = &colorBlendAttachment;

        std::vector<VkDynamicState> dynamicStates = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamicState{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, (uint32_t)dynamicStates.size(), dynamicStates.data()};

        const auto renderingInfo = makeScenePipelineRenderingInfo(1, false);
        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.pNext = &renderingInfo;
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInputInfo;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlending;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = ssrPipelineLayout;

        auto& pipeline = resolve ? ssrResolvePipeline : ssrPipeline;
        VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);

        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);

        return result == VK_SUCCESS;
    }

    bool RenderingServer::createBloomPipeline() {
        auto vertShaderCode = ReadShaderCode("shaders/fullscreen_vert.vert.spv");
        auto fragShaderCode = ReadShaderCode("shaders/bloom_bright.frag.spv");

        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);

        VkPipelineShaderStageCreateInfo stages[2] = {};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertShaderModule, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragShaderModule, "main", nullptr};

        VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE};
        VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, nullptr, 1, nullptr};
        
        VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterizer.depthClampEnable = VK_FALSE;
        rasterizer.rasterizerDiscardEnable = VK_FALSE;
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.lineWidth = 1.0f;
        rasterizer.cullMode = VK_CULL_MODE_NONE;
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

        VkPipelineMultisampleStateCreateInfo multisampling{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, nullptr, 0, VK_SAMPLE_COUNT_1_BIT};
        VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};

        VkPipelineColorBlendAttachmentState colorBlendAttachment{};
        colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        colorBlendAttachment.blendEnable = VK_FALSE;

        VkPipelineColorBlendStateCreateInfo colorBlending{};
        colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        colorBlending.logicOpEnable = VK_FALSE;
        colorBlending.logicOp = VK_LOGIC_OP_COPY;
        colorBlending.attachmentCount = 1;
        colorBlending.pAttachments = &colorBlendAttachment;
        colorBlending.blendConstants[0] = 0.0f;

        std::vector<VkDynamicState> dynamicStates = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamicState{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, (uint32_t)dynamicStates.size(), dynamicStates.data()};

        if (compositePipelineLayout == VK_NULL_HANDLE) {
            VkPushConstantRange pushConstantRange{};
            pushConstantRange.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
            pushConstantRange.offset = 0;
            pushConstantRange.size = sizeof(PostProcessPushConstants);

            VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            layoutInfo.setLayoutCount = 1;
            layoutInfo.pSetLayouts = &postProcessLayout;
            layoutInfo.pushConstantRangeCount = 1; 
            layoutInfo.pPushConstantRanges = &pushConstantRange;

            if (vkCreatePipelineLayout(device, &layoutInfo, nullptr, &compositePipelineLayout) != VK_SUCCESS) {
                return false;
            }
        }

        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInputInfo;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlending;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = compositePipelineLayout;
        pipelineInfo.renderPass = bloomRenderPass;
        pipelineInfo.subpass = 0;

        VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &bloomPipeline);

        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);

        return result == VK_SUCCESS;
    }

    bool RenderingServer::createBakePipeline() {
        //1. Load the compiled SPIR-V shaders
        auto vertShaderCode = ReadShaderCode("shaders/bake.vert.spv");
        auto fragShaderCode = ReadShaderCode("shaders/bake.frag.spv");

        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);

        VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
        vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
        vertShaderStageInfo.module = vertShaderModule;
        vertShaderStageInfo.pName = "main";

        VkPipelineShaderStageCreateInfo fragShaderStageInfo{};
        fragShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        fragShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        fragShaderStageInfo.module = fragShaderModule;
        fragShaderStageInfo.pName = "main";

        VkPipelineShaderStageCreateInfo shaderStages[] = {vertShaderStageInfo, fragShaderStageInfo};

        // 2. Vertex Input ( Must match vertex struct)
        auto bindingDescription = Vertex::getBindingDescription();
        auto attributeDescriptions = Vertex::getAttributeDescriptions();

        VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
        vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vertexInputInfo.vertexBindingDescriptionCount = 1;
        vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
        vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
        vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

        VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
        inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        inputAssembly.primitiveRestartEnable = VK_FALSE;

        // 3. Viewport and Scissor (Locked to our Lightmap Size)
        VkViewport viewport{};
        viewport.x = 0.0f;
        viewport.y = 0.0f;
        viewport.width = (float)LIGHTMAP_SIZE;
        viewport.height = (float)LIGHTMAP_SIZE;
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;

        VkRect2D scissor{};
        scissor.offset = {0, 0};
        scissor.extent = {LIGHTMAP_SIZE, LIGHTMAP_SIZE};

        VkPipelineViewportStateCreateInfo viewportState{};
        viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewportState.viewportCount = 1;
        viewportState.pViewports = &viewport;
        viewportState.scissorCount = 1;
        viewportState.pScissors = &scissor;

        // 4. Rasterizer (CRITICAL: Disable culling for baking!)
        VkPipelineRasterizationStateCreateInfo rasterizer{};
        rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rasterizer.depthClampEnable = VK_FALSE;
        rasterizer.rasterizerDiscardEnable = VK_FALSE;
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.lineWidth = 1.0f;
        rasterizer.cullMode = VK_CULL_MODE_NONE; // Capture everything
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rasterizer.depthBiasEnable = VK_FALSE;

        VkPipelineMultisampleStateCreateInfo multisampling{};
        multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisampling.sampleShadingEnable = VK_FALSE;
        multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        // 5. Dual Color Blending (One for Position, One for Normal)
        // We disable blending completely because we just want to overwrite the pixels with raw data.
        VkPipelineColorBlendAttachmentState colorBlendAttachment{};
        colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        colorBlendAttachment.blendEnable = VK_FALSE;

        // We have TWO attachments in our bake render pass
        VkPipelineColorBlendAttachmentState blendAttachments[] = { colorBlendAttachment, colorBlendAttachment };

        VkPipelineColorBlendStateCreateInfo colorBlending{};
        colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        colorBlending.logicOpEnable = VK_FALSE;
        colorBlending.attachmentCount = 2;
        colorBlending.pAttachments = blendAttachments;

        // 6. Push Constants (To pass the modelMatrix)
        VkPushConstantRange pushConstantRange{};
        pushConstantRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
        pushConstantRange.offset = 0;
        pushConstantRange.size = sizeof(glm::mat4);

        VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
        pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pipelineLayoutInfo.setLayoutCount = 0; // No textures/descriptors needed for the bake pass!
        pipelineLayoutInfo.pushConstantRangeCount = 1;
        pipelineLayoutInfo.pPushConstantRanges = &pushConstantRange;

        if (vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &bakePipelineLayout) != VK_SUCCESS) {
            std::cerr << "Failed to create bake pipeline layout!" << std::endl;
            return false;
        }

        // 7. Depth Testing Disabled
        VkPipelineDepthStencilStateCreateInfo depthStencil{};
        depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depthStencil.depthTestEnable = VK_FALSE; 
        depthStencil.depthWriteEnable = VK_FALSE;

        // 8. Build the actual Pipeline
        VkGraphicsPipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = shaderStages;
        pipelineInfo.pVertexInputState = &vertexInputInfo;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlending;
        pipelineInfo.layout = bakePipelineLayout;
        pipelineInfo.renderPass = bakeRenderPass;
        pipelineInfo.subpass = 0;

        if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &bakePipeline) != VK_SUCCESS) {
            std::cerr << "Failed to create bake graphics pipeline!" << std::endl;
            return false;
        }

        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);

        return true;
    }

    bool RenderingServer::createComputePipelines() {
        // 1. Create the Descriptor Set Layout
        // Binding 0: Sampler2D (Input)
        VkDescriptorSetLayoutBinding inputBinding{};
        inputBinding.binding = 0;
        inputBinding.descriptorCount = 1;
        inputBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        inputBinding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

        // Binding 1: ImageCube (Output/Storage)
        VkDescriptorSetLayoutBinding outputBinding{};
        outputBinding.binding = 1;
        outputBinding.descriptorCount = 1;
        outputBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        outputBinding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

        std::array<VkDescriptorSetLayoutBinding, 2> bindings = { inputBinding, outputBinding };

        VkDescriptorSetLayoutCreateInfo layoutInfo{};
        layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
        layoutInfo.pBindings = bindings.data();

        if (vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &computeDescriptorLayout) != VK_SUCCESS) return false;

        // 2. Create the Pipeline Layout
        VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
        pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pipelineLayoutInfo.setLayoutCount = 1;
        pipelineLayoutInfo.pSetLayouts = &computeDescriptorLayout;

        if (vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &computePipelineLayout) != VK_SUCCESS) return false;

        // 3. Load the Shader & Build the Pipeline
        auto compShaderCode = ReadShaderCode("shaders/equirect2cube.comp.spv");
        VkShaderModule compShaderModule = createShaderModule(compShaderCode);

        VkComputePipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        pipelineInfo.layout = computePipelineLayout;
        pipelineInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipelineInfo.stage.module = compShaderModule;
        pipelineInfo.stage.pName = "main";

        if (vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &equirectToCubePipeline) != VK_SUCCESS) {
            std::cerr << "Failed to create Compute Pipeline!" << std::endl;
            return false;
        }

        vkDestroyShaderModule(device, compShaderModule, nullptr);
        return true;
    }

    bool RenderingServer::createOutlinePipeline() {
        auto vertShaderCode = ReadShaderCode("shaders/shader.vert.spv"); 
        auto fragShaderCode = ReadShaderCode("shaders/outline.frag.spv"); 
        
        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);

        VkPipelineShaderStageCreateInfo shaderStages[] = {
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertShaderModule, "main", nullptr},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragShaderModule, "main", nullptr}
        };

        auto bindingDescription = Vertex::getBindingDescription();
        auto attributeDescriptions = Vertex::getAttributeDescriptions();

        VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertexInputInfo.vertexBindingDescriptionCount = 1;
        vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
        vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
        vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

        VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        inputAssembly.primitiveRestartEnable = VK_FALSE;

        VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterizer.depthClampEnable = VK_FALSE;
        rasterizer.rasterizerDiscardEnable = VK_FALSE;
        rasterizer.polygonMode = VK_POLYGON_MODE_LINE; // Force Wireframe
        rasterizer.lineWidth = 1.0f; 
        rasterizer.cullMode = VK_CULL_MODE_NONE;       // Draw backfaces too for a technical look
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        
        rasterizer.depthBiasEnable = VK_TRUE;          // Pull the wireframe toward the camera
        rasterizer.depthBiasConstantFactor = -2.0f;
        rasterizer.depthBiasSlopeFactor = -2.0f;

        VkPipelineMultisampleStateCreateInfo multisampling{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisampling.sampleShadingEnable = VK_FALSE;
        multisampling.rasterizationSamples = msaaSamples;

        VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depthStencil.depthTestEnable = VK_FALSE; 
        depthStencil.depthWriteEnable = VK_FALSE; // No need to write depth for lines
        depthStencil.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL; // Was LESS_OR_EQUAL

        VkPipelineColorBlendAttachmentState colorBlendAttachments[2] = {};
        colorBlendAttachments[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        colorBlendAttachments[0].blendEnable = VK_FALSE; 
        colorBlendAttachments[1] = colorBlendAttachments[0]; 

        VkPipelineColorBlendStateCreateInfo colorBlending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        colorBlending.attachmentCount = 2;
        colorBlending.pAttachments = colorBlendAttachments;

        std::vector<VkDynamicState> dynamicStates = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamicState{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, (uint32_t)dynamicStates.size(), dynamicStates.data()};

        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = shaderStages;
        pipelineInfo.pVertexInputState = &vertexInputInfo;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlending;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = pipelineLayout; 
        VkPipelineRenderingCreateInfo renderingInfo = makeScenePipelineRenderingInfo();
        pipelineInfo.pNext = &renderingInfo;

        if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &outlinePipeline) != VK_SUCCESS) {
            return false;
        }

        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
        
        return true;
    }

    bool RenderingServer::createSkyPipeline() {
        auto vertShaderCode = ReadShaderCode("shaders/sky.vert.spv");
        auto fragShaderCode = ReadShaderCode("shaders/sky.frag.spv");
            
        // The Skybox MUST have an empty vertex input!
        VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        // (No binding descriptions here!)
        return true;
    }

    
    //===============================================
    // RENDER STAGING
    //===============================================

    bool RenderingServer::createRenderPass() {
        VkAttachmentDescription colorAttachment{};
        colorAttachment.format = swapChainImageFormat;
        colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
        colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        colorAttachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

        VkAttachmentReference colorAttachmentRef{};
        colorAttachmentRef.attachment = 0;
        colorAttachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        // Scene depth lives offscreen; this pass presents the finished color image.
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorAttachmentRef;

        VkSubpassDependency dependency{};
        dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        dependency.dstSubpass = 0;
        dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        VkRenderPassCreateInfo renderPassInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        renderPassInfo.attachmentCount = 1;
        renderPassInfo.pAttachments = &colorAttachment;
        renderPassInfo.subpassCount = 1;
        renderPassInfo.pSubpasses = &subpass;
        renderPassInfo.dependencyCount = 1;
        renderPassInfo.pDependencies = &dependency;
        
        return vkCreateRenderPass(device, &renderPassInfo, nullptr, &renderPass) == VK_SUCCESS;
    }

    bool RenderingServer::createFramebuffers() {
        swapChainFramebuffers.resize(swapChainImageViews.size());

        for (size_t i = 0; i < swapChainImageViews.size(); i++) {
            VkFramebufferCreateInfo framebufferInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            framebufferInfo.renderPass = renderPass;
            framebufferInfo.attachmentCount = 1;
            framebufferInfo.pAttachments = &swapChainImageViews[i];
            framebufferInfo.width = swapChainExtent.width;
            framebufferInfo.height = swapChainExtent.height;
            framebufferInfo.layers = 1;

            if (vkCreateFramebuffer(device, &framebufferInfo, nullptr, &swapChainFramebuffers[i]) != VK_SUCCESS) {
                return false;
            }
        }
        return true;
    }

    bool RenderingServer::createCommandPool() {
        QueueFamilyIndices indices = findQueueFamilies(physicalDevice);

        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.queueFamilyIndex = indices.graphicsFamily.value();
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;

        if (vkCreateCommandPool(device, &poolInfo, nullptr, &commandPool) != VK_SUCCESS) {
            return false;
        }

        VkCommandPoolCreateInfo asyncPoolInfo{};
        asyncPoolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        asyncPoolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        asyncPoolInfo.queueFamilyIndex = indices.graphicsFamily.value();

        if (vkCreateCommandPool(device, &asyncPoolInfo, nullptr, &asyncCommandPool) != VK_SUCCESS) {
            return false;
        }

        return true;
    }

    bool RenderingServer::createCommandBuffers() {
        commandBuffers.resize(MAX_FRAMES_IN_FLIGHT);

        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;        
        allocInfo.commandPool = commandPool;    
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;    
        allocInfo.commandBufferCount = (uint32_t)commandBuffers.size();
        
        return vkAllocateCommandBuffers(device, &allocInfo, commandBuffers.data()) == VK_SUCCESS;
    }

    bool RenderingServer::createSyncObjects() {
        inFlightFences.resize(MAX_FRAMES_IN_FLIGHT);
        imageAvailableSemaphores.resize(MAX_FRAMES_IN_FLIGHT);

        VkSemaphoreCreateInfo semaphoreInfo{};
        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

        for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
            if (vkCreateFence(device, &fenceInfo, nullptr, &inFlightFences[i]) != VK_SUCCESS ||
                vkCreateSemaphore(device, &semaphoreInfo, nullptr, &imageAvailableSemaphores[i]) != VK_SUCCESS) return false;
        }
        return createRenderFinishedSemaphores();
    }

    bool RenderingServer::createRenderFinishedSemaphores() {
        for (const auto semaphore : renderFinishedSemaphores) vkDestroySemaphore(device, semaphore, nullptr);
        renderFinishedSemaphores.assign(swapChainImages.size(), VK_NULL_HANDLE);
        VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        for (auto& semaphore : renderFinishedSemaphores) {
            if (vkCreateSemaphore(device, &info, nullptr, &semaphore) != VK_SUCCESS) return false;
        }
        return true;
    }
    
    void RenderingServer::copyBuffer(VkBuffer srcBuffer, VkBuffer dstBuffer, VkDeviceSize size, VkAccessFlags dstAccess) {
        VkCommandBuffer commandBuffer = beginSingleTimeCommands();

        VkBufferCopy copyRegion{};
        copyRegion.size = size;
        vkCmdCopyBuffer(commandBuffer, srcBuffer, dstBuffer, 1, &copyRegion);

        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = dstAccess;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = dstBuffer;
        barrier.size = size;
        vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
            0, 0, nullptr, 1, &barrier, 0, nullptr);

        endSingleTimeCommands(commandBuffer);
    }

    void RenderingServer::copyBufferAsync(VkBuffer srcBuffer, VkBuffer dstBuffer, VkDeviceSize size) {
        // Create a local pool specifically for this memory copy
        VkCommandPool localPool;
        VkCommandBuffer commandBuffer = beginAsyncCommands(localPool);

        VkBufferCopy copyRegion{};
        copyRegion.size = size;
        vkCmdCopyBuffer(commandBuffer, srcBuffer, dstBuffer, 1, &copyRegion);

        // Queue mutex to safely submit, then it destroys the local pool!
        endAsyncCommands(commandBuffer, localPool);
    }

    MeshResource RenderingServer::createMesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) {
        MeshResource mesh{};
        mesh.vertexBuffer = createVertexBuffer(vertices);
        mesh.indexBuffer = createIndexBuffer(indices);
        mesh.indexCount = static_cast<uint32_t>(indices.size());
        updateMeshBounds(mesh, vertices);
        return mesh;
    }

    VulkanBuffer RenderingServer::createVertexBuffer(const std::vector<Vertex>& vertices) {
        VkDeviceSize bufferSize = sizeof(Vertex) * vertices.size();
        
        // Staging (RAII)
        VulkanBuffer staging(allocator, bufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 
                             VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
        
        if (vmaCopyMemoryToAllocation(allocator, vertices.data(), staging.allocation, 0, bufferSize) != VK_SUCCESS) {
            throw std::runtime_error("Failed to fill vertex staging buffer");
        }

        // GPU Buffer (RAII)
        VulkanBuffer buffer(allocator, bufferSize, 
                            VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, 
                            0);

        copyBuffer(staging.handle, buffer.handle, bufferSize, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT);
        return buffer;
    }

    VulkanBuffer RenderingServer::createIndexBuffer(const std::vector<uint32_t>& indices) {
        VkDeviceSize bufferSize = sizeof(uint32_t) * indices.size();
        
        VulkanBuffer staging(allocator, bufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 
                             VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
        
        if (vmaCopyMemoryToAllocation(allocator, indices.data(), staging.allocation, 0, bufferSize) != VK_SUCCESS) {
            throw std::runtime_error("Failed to fill index staging buffer");
        }

        VulkanBuffer buffer(allocator, bufferSize, 
                            VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, 
                            0);

        copyBuffer(staging.handle, buffer.handle, bufferSize, VK_ACCESS_INDEX_READ_BIT);
        return buffer;
    }

    void RenderingServer::destroyViewFrameResources(ViewFrameResources& frameResources) {
        if (descriptorPool != VK_NULL_HANDLE && !frameResources.sceneDescriptorSets.empty()) {
            vkFreeDescriptorSets(
                device,
                descriptorPool,
                static_cast<uint32_t>(frameResources.sceneDescriptorSets.size()),
                frameResources.sceneDescriptorSets.data());
        }
        frameResources.sceneDescriptorSets.clear();

        auto destroyMappedBuffers = [this](std::vector<VulkanBuffer>& buffers,
                                           std::vector<void*>& mapped) {
            for (size_t i = 0; i < mapped.size(); ++i) {
                if (mapped[i] != nullptr &&
                    i < buffers.size() &&
                    buffers[i].allocation != VK_NULL_HANDLE) {
                    vmaUnmapMemory(allocator, buffers[i].allocation);
                }
            }
            mapped.clear();

            for (auto& buffer : buffers) {
                buffer.destroy();
            }
            buffers.clear();
        };

        if (groveTimestampPool != VK_NULL_HANDLE) {
            vkDestroyQueryPool(device, groveTimestampPool, nullptr);
            groveTimestampPool = VK_NULL_HANDLE;
        }
        groveTimestampSupported = false;
        groveResident.Destroy();
        destroyMappedBuffers(
            frameResources.globalUniformBuffers,
            frameResources.globalUniformBuffersMapped);
        destroyMappedBuffers(
            frameResources.entityStorageBuffers,
            frameResources.entityStorageBuffersMapped);
        destroyMappedBuffers(
            frameResources.foliageStorageBuffers,
            frameResources.foliageStorageBuffersMapped);
        destroyMappedBuffers(
            frameResources.groveInstanceBuffers,
            frameResources.groveInstanceBuffersMapped);
        destroyMappedBuffers(
            frameResources.groveShadowInstanceBuffers,
            frameResources.groveShadowInstanceBuffersMapped);
        destroyMappedBuffers(
            frameResources.groveCulledInstanceBuffers,
            frameResources.groveCulledInstanceBuffersMapped);
        destroyMappedBuffers(
            frameResources.groveIndirectBuffers,
            frameResources.groveIndirectBuffersMapped);
        destroyMappedBuffers(
            frameResources.groveImpostorInstanceBuffers,
            frameResources.groveImpostorInstanceBuffersMapped);
        destroyMappedBuffers(
            frameResources.groveHiZCounterBuffers,
            frameResources.groveHiZCounterBuffersMapped);
        destroyMappedBuffers(
            frameResources.cloudSpriteBuffers,
            frameResources.cloudSpriteBuffersMapped);
        destroyMappedBuffers(
            frameResources.billboardBuffers,
            frameResources.billboardBuffersMapped);
        destroyMappedBuffers(
            frameResources.planetBatchVertexBuffers,
            frameResources.planetBatchVertexBuffersMapped);
        destroyMappedBuffers(
            frameResources.planetBatchIndexBuffers,
            frameResources.planetBatchIndexBuffersMapped);
    }

    // --------------------------------------------------------------------
    // TOOLING (OFFSCREEN)
    // --------------------------------------------------------------------

    bool RenderingServer::createBakeRenderPass() {
        VkAttachmentDescription attachments[2] = {};

        // Attachment 0: World Position (32-bit floats)
        attachments[0].format = VK_FORMAT_R32G32B32A32_SFLOAT;
        attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        // Attachment 1: World Normal (32-bit floats)
        attachments[1].format = VK_FORMAT_R32G32B32A32_SFLOAT;
        attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[1].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkAttachmentReference posRef{};
        posRef.attachment = 0;
        posRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        VkAttachmentReference normRef{};
        normRef.attachment = 1;
        normRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        VkAttachmentReference colorReferences[2] = { posRef, normRef };

        VkSubpassDescription subpass = {};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 2;
        subpass.pColorAttachments = colorReferences;

        VkSubpassDependency dependency = {};
        dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        dependency.dstSubpass = 0;
        dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.srcAccessMask = 0;
        dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        VkRenderPassCreateInfo renderPassInfo = {};
        renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        renderPassInfo.attachmentCount = 2;
        renderPassInfo.pAttachments = attachments;
        renderPassInfo.subpassCount = 1;
        renderPassInfo.pSubpasses = &subpass;
        renderPassInfo.dependencyCount = 1;
        renderPassInfo.pDependencies = &dependency;

        if (vkCreateRenderPass(device, &renderPassInfo, nullptr, &bakeRenderPass) != VK_SUCCESS) {
            std::cerr << "Failed to create bake render pass!" << std::endl;
            return false;
        }
        return true;
    }

    bool RenderingServer::createBakeFramebuffer() {
    
        // 1. The usage flags: Render to it (Attachment) and Read from it later (Sampled)
        VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

        // 2. Allocate Images and Views in ONE line using your custom RAII constructor!
        positionBakeImage = VulkanImage(allocator, device, LIGHTMAP_SIZE, LIGHTMAP_SIZE, 
                                        VK_FORMAT_R32G32B32A32_SFLOAT, usage, VK_IMAGE_ASPECT_COLOR_BIT);

        normalBakeImage = VulkanImage(allocator, device, LIGHTMAP_SIZE, LIGHTMAP_SIZE, 
                                      VK_FORMAT_R32G32B32A32_SFLOAT, usage, VK_IMAGE_ASPECT_COLOR_BIT);

        // 3. Tie them together into the Framebuffer
        // Notice we access the view using the `.view` property of your wrapper
        VkImageView attachments[2] = { positionBakeImage.view, normalBakeImage.view };

        VkFramebufferCreateInfo fbInfo = {};
        fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbInfo.renderPass = bakeRenderPass;
        fbInfo.attachmentCount = 2;
        fbInfo.pAttachments = attachments; 
        fbInfo.width = LIGHTMAP_SIZE;
        fbInfo.height = LIGHTMAP_SIZE;
        fbInfo.layers = 1;

        if (vkCreateFramebuffer(device, &fbInfo, nullptr, &bakeFramebuffer) != VK_SUCCESS) {
            std::cerr << "Failed to create Bake Framebuffer!" << std::endl;
            return false;
        }

        return true;
    }

    VkCommandBuffer RenderingServer::beginAsyncCommands(VkCommandPool& outLocalPool) {
        // 1. Create a dedicated pool JUST for this specific background thread
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT; 
        
        // Grab the queue family index dynamically so it doesn't crash!
        QueueFamilyIndices indices = findQueueFamilies(physicalDevice);
        poolInfo.queueFamilyIndex = indices.graphicsFamily.value();

        vkCreateCommandPool(device, &poolInfo, nullptr, &outLocalPool);

        // 2. Allocate the buffer from the new local pool
        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandPool = outLocalPool;
        allocInfo.commandBufferCount = 1;

        VkCommandBuffer commandBuffer;
        vkAllocateCommandBuffers(device, &allocInfo, &commandBuffer);

        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

        vkBeginCommandBuffer(commandBuffer, &beginInfo);
        return commandBuffer;
    }

    void RenderingServer::endAsyncCommands(VkCommandBuffer commandBuffer, VkCommandPool pool) {
        vkEndCommandBuffer(commandBuffer);

        VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &commandBuffer;

        // 1. Create a temporary fence
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkFence fence;
        vkCreateFence(device, &fenceInfo, nullptr, &fence);

        {
            // 2. Lock ONLY for the split-second submission
            std::lock_guard<std::mutex> lock(queueMutex);
            vkQueueSubmit(graphicsQueue, 1, &submitInfo, fence); // Pass the fence here
        }

        // 3. Wait on the fence OUTSIDE the lock! 
        // The main thread can keep rendering at 60+ FPS while we wait here.
        vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
        vkDestroyFence(device, fence, nullptr);

        vkFreeCommandBuffers(device, pool, 1, &commandBuffer);
        vkDestroyCommandPool(device, pool, nullptr);
    }


    void RenderingServer::transitionSceneImage(
        VkCommandBuffer commandBuffer,
        VkImage image,
        VkImageAspectFlags aspectMask,
        VkImageLayout oldLayout,
        VkImageLayout newLayout,
        VkPipelineStageFlags2 srcStageMask,
        VkAccessFlags2 srcAccessMask,
        VkPipelineStageFlags2 dstStageMask,
        VkAccessFlags2 dstAccessMask,
        uint32_t baseMip,
        uint32_t mipCount) {
        VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        barrier.srcStageMask = srcStageMask;
        barrier.srcAccessMask = srcAccessMask;
        barrier.dstStageMask = dstStageMask;
        barrier.dstAccessMask = dstAccessMask;
        barrier.oldLayout = oldLayout;
        barrier.newLayout = newLayout;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = {aspectMask, baseMip, mipCount, 0, 1};

        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(commandBuffer, &dependency);
    }

    bool RenderingServer::createCloudLightingResources() {
        cachedCloudAtlas.reset();
        cloudCardIndices = createIndexBuffer({0, 1, 2, 2, 1, 3, 4, 5, 6, 6, 5, 7, 8, 9, 10, 10, 9, 11});
        cloudLightingAtlas = VulkanImage(allocator, device, CLOUD_ATLAS_EXTENT.width, CLOUD_ATLAS_EXTENT.height,
            CLOUD_ATLAS_FORMAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT, VK_SAMPLE_COUNT_1_BIT, CLOUD_ATLAS_MIPS);

        VkImageViewCreateInfo attachment{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        attachment.image = cloudLightingAtlas.handle;
        attachment.viewType = VK_IMAGE_VIEW_TYPE_2D;
        attachment.format = CLOUD_ATLAS_FORMAT;
        attachment.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(device, &attachment, nullptr, &cloudAtlasAttachment) != VK_SUCCESS) return false;

        VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sampler.magFilter = VK_FILTER_LINEAR;
        sampler.minFilter = VK_FILTER_LINEAR;
        sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler.maxLod = static_cast<float>(CLOUD_ATLAS_MIPS - 1);
        if (vkCreateSampler(device, &sampler, nullptr, &cloudAtlasSampler) != VK_SUCCESS) return false;

        const auto cmd = beginSingleTimeCommands();
        transitionSceneImage(cmd, cloudLightingAtlas.handle, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, 0, CLOUD_ATLAS_MIPS);
        endSingleTimeCommands(cmd);
        return true;
    }

    void RenderingServer::recordCloudLightingAtlas(VkCommandBuffer cmd, VkDescriptorSet sceneSet,
        VkBuffer sprites, VkDeviceSize spriteOffset, uint32_t count, uint32_t layerMask) {
        // Reflection sampling never reads an inactive tile. Restrict the clear and mip work
        // to the span of active bands without changing the atlas coordinate system.
        uint32_t firstLayer = 0;
        while ((layerMask & (1u << firstLayer)) == 0) ++firstLayer;
        uint32_t lastLayer = CLOUD_ATLAS_EXTENT.width / CLOUD_ATLAS_TILE - 1;
        while ((layerMask & (1u << lastLayer)) == 0) --lastLayer;
        const uint32_t startX = firstLayer * CLOUD_ATLAS_TILE;
        const uint32_t endX = (lastLayer + 1) * CLOUD_ATLAS_TILE;
        const auto image = cloudLightingAtlas.handle;
        constexpr auto color = VK_IMAGE_ASPECT_COLOR_BIT;
        constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        constexpr auto attachment = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        constexpr auto transferSrc = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        constexpr auto transferDst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        constexpr auto fragment = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        constexpr auto colorOutput = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        constexpr auto blit = VK_PIPELINE_STAGE_2_BLIT_BIT;
        constexpr auto sampleRead = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        constexpr auto colorWrite = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        constexpr auto transferRead = VK_ACCESS_2_TRANSFER_READ_BIT;
        constexpr auto transferWrite = VK_ACCESS_2_TRANSFER_WRITE_BIT;

        // The fixed atlas is shared by submissions; wait for its previous readers before overwriting it.
        transitionSceneImage(cmd, image, color, sampled, attachment,
            fragment | blit | colorOutput, sampleRead | transferRead | colorWrite, colorOutput, colorWrite);
        VkRenderingAttachmentInfo target{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        target.imageView = cloudAtlasAttachment;
        target.imageLayout = attachment;
        target.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        target.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea = {{int32_t(startX), 0}, {endX - startX, CLOUD_ATLAS_EXTENT.height}};
        rendering.layerCount = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &target;
        const VkViewport viewport{0, 0, float(CLOUD_ATLAS_EXTENT.width), float(CLOUD_ATLAS_EXTENT.height), 0, 1};
        vkCmdBeginRendering(cmd, &rendering);
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &rendering.renderArea);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, cloudAtlasPipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &sceneSet, 0, nullptr);
        vkCmdBindVertexBuffers(cmd, 0, 1, &sprites, &spriteOffset);
        vkCmdDraw(cmd, 6, count, 0, 0);
        vkCmdEndRendering(cmd);

        transitionSceneImage(cmd, image, color, attachment, transferSrc, colorOutput, colorWrite, blit, transferRead);
        transitionSceneImage(cmd, image, color, sampled, transferDst,
            fragment | blit, sampleRead | transferRead | transferWrite, blit, transferWrite, 1, CLOUD_ATLAS_MIPS - 1);

        for (uint32_t mip = 1; mip < CLOUD_ATLAS_MIPS; ++mip) {
            VkImageBlit region{};
            region.srcSubresource = {color, mip - 1, 0, 1};
            region.dstSubresource = {color, mip, 0, 1};
            region.srcOffsets[0].x = int32_t(startX >> (mip - 1));
            region.srcOffsets[1] = {int32_t(endX >> (mip - 1)),
                                    int32_t(CLOUD_ATLAS_EXTENT.height >> (mip - 1)), 1};
            region.dstOffsets[0].x = int32_t(startX >> mip);
            region.dstOffsets[1] = {int32_t(endX >> mip),
                                    int32_t(CLOUD_ATLAS_EXTENT.height >> mip), 1};
            // Tile boundaries are powers of two and align at every generated level.
            vkCmdBlitImage(cmd, image, transferSrc, image, transferDst, 1, &region, VK_FILTER_LINEAR);
            if (mip + 1 < CLOUD_ATLAS_MIPS) {
                transitionSceneImage(cmd, image, color, transferDst, transferSrc,
                    blit, transferWrite, blit, transferRead, mip);
            }
        }
        transitionSceneImage(cmd, image, color, transferSrc, sampled, colorOutput | blit,
            colorWrite | transferRead | transferWrite, fragment, sampleRead, 0, CLOUD_ATLAS_MIPS - 1);
        transitionSceneImage(cmd, image, color, transferDst, sampled,
            blit, transferWrite, fragment, sampleRead, CLOUD_ATLAS_MIPS - 1);
    }

    void RenderingServer::beginViewportRendering(
        VkCommandBuffer commandBuffer,
        ViewRenderTargets& targets,
        VkAttachmentLoadOp loadOp,
        bool writeDepth,
        bool colorOnly,
        bool conservativeDepthResolve) {
        const bool useMSAA = msaaSamples != VK_SAMPLE_COUNT_1_BIT;
        const VkAccessFlags2 colorAccess = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
            | (loadOp == VK_ATTACHMENT_LOAD_OP_LOAD ? VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT : 0);

        std::array<VkRenderingAttachmentInfo, OPAQUE_COLOR_COUNT> colorAttachments{};
        uint32_t colorCount = 0;
        auto addColor = [&](const VulkanImage& image, const VulkanImage& msaa, bool sceneColor = false) {
            transitionSceneImage(
                commandBuffer, image.handle, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
                    (sceneColor ? VK_PIPELINE_STAGE_2_TRANSFER_BIT : 0),
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
                    (sceneColor ? VK_ACCESS_2_TRANSFER_READ_BIT : 0),
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, colorAccess);
            if (useMSAA) {
                transitionSceneImage(
                    commandBuffer, msaa.handle, VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, colorAccess);
            }
            auto& attachment = colorAttachments[colorCount++];
            attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            attachment.imageView = useMSAA ? msaa.view : image.view;
            attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachment.resolveMode = useMSAA ? VK_RESOLVE_MODE_AVERAGE_BIT : VK_RESOLVE_MODE_NONE;
            attachment.resolveImageView = useMSAA ? image.view : VK_NULL_HANDLE;
            attachment.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachment.loadOp = loadOp;
            attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            attachment.clearValue.color.float32[3] = sceneColor ? 1.0f : 0.0f;
        };
        addColor(targets.sceneColor, targets.sceneColorMSAA, true);
        if (!colorOnly) addColor(targets.sceneNormal, targets.sceneNormalMSAA);
        if (writeDepth) {
            for (size_t i = 0; i < targets.reflectionTerms.size(); ++i) {
                addColor(targets.reflectionTerms[i], targets.reflectionTermsMSAA[i]);
            }
            // A fixed-function resolve uses color-attachment access even for depth.
            const VkPipelineStageFlags2 singleSampleStages = useMSAA
                ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : DEPTH_TEST_STAGES;
            const VkAccessFlags2 singleSampleAccess = useMSAA
                ? VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : DEPTH_TEST_ACCESS;
            transitionSceneImage(
                commandBuffer, targets.sceneDepth.handle, VK_IMAGE_ASPECT_DEPTH_BIT,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | singleSampleStages,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | singleSampleAccess,
                singleSampleStages, singleSampleAccess);

            if (useMSAA) {
                constexpr VkPipelineStageFlags2 stages = DEPTH_TEST_STAGES | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                constexpr VkAccessFlags2 accesses = DEPTH_TEST_ACCESS | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
                transitionSceneImage(
                    commandBuffer, targets.sceneDepthMSAA.handle, VK_IMAGE_ASPECT_DEPTH_BIT,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                    stages, accesses, stages, accesses);
            }
        }

        VkRenderingAttachmentInfo depthAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        depthAttachment.imageView = useMSAA ? targets.sceneDepthMSAA.view : targets.sceneDepth.view;
        depthAttachment.imageLayout = writeDepth
            ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
            : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        depthAttachment.resolveMode = useMSAA && writeDepth
            ? ((conservativeDepthResolve && depthMinResolveSupported)
                ? VK_RESOLVE_MODE_MIN_BIT : VK_RESOLVE_MODE_SAMPLE_ZERO_BIT)
            : VK_RESOLVE_MODE_NONE;
        depthAttachment.resolveImageView = useMSAA && writeDepth ? targets.sceneDepth.view : VK_NULL_HANDLE;
        depthAttachment.resolveImageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depthAttachment.loadOp = loadOp;
        depthAttachment.storeOp = writeDepth ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_NONE;
        depthAttachment.clearValue.depthStencil = {0.0f, 0};

        VkRenderingInfo renderingInfo{VK_STRUCTURE_TYPE_RENDERING_INFO};
        renderingInfo.renderArea = {{0, 0}, targets.extent};
        renderingInfo.layerCount = 1;
        renderingInfo.colorAttachmentCount = colorCount;
        renderingInfo.pColorAttachments = colorAttachments.data();
        renderingInfo.pDepthAttachment = colorOnly ? nullptr : &depthAttachment;
        vkCmdBeginRendering(commandBuffer, &renderingInfo);
    }

    void RenderingServer::endViewportRendering(
        VkCommandBuffer commandBuffer,
        ViewRenderTargets& targets,
        bool wroteDepth,
        bool colorOnly) {
        vkCmdEndRendering(commandBuffer);

        transitionSceneImage(
            commandBuffer, targets.sceneColor.handle, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
        auto exposeColor = [&](const VulkanImage& image) {
            transitionSceneImage(
                commandBuffer, image.handle, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        };
        if (!colorOnly) exposeColor(targets.sceneNormal);

        if (wroteDepth) {
            for (const auto& image : targets.reflectionTerms) exposeColor(image);
            const bool useMSAA = msaaSamples != VK_SAMPLE_COUNT_1_BIT;
            if (useMSAA) {
                // Wait for depth tests and the resolve's source read before changing layout.
                transitionSceneImage(
                    commandBuffer, targets.sceneDepthMSAA.handle, VK_IMAGE_ASPECT_DEPTH_BIT,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                    DEPTH_TEST_STAGES | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT,
                    DEPTH_TEST_STAGES, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
            }

            // SSR samples this image. At 1x, overlays also use it for depth testing.
            transitionSceneImage(
                commandBuffer, targets.sceneDepth.handle, VK_IMAGE_ASPECT_DEPTH_BIT,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                useMSAA ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : DEPTH_TEST_STAGES,
                useMSAA ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | (useMSAA ? VK_PIPELINE_STAGE_2_NONE : DEPTH_TEST_STAGES),
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | (useMSAA ? VK_ACCESS_2_NONE : VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT));
        }
    }

    
    // --------------------------------------------------------------------
    // Render() / THE RENDER LOOP
    // --------------------------------------------------------------------

    void RenderingServer::ensureGroveResources(Scene& scene) {
        const auto speciesKey = [](const Grove::Vegetation::Species& species) {
            std::string key = species.path + "#" + std::to_string(species.contentHash);
            if (species.impostor) {
                key += "#impostor:" + species.impostorMetadataPath + ":" +
                    std::to_string(species.impostor->atlasHash);
            }
            return key;
        };
        bool needsUpload = false;
        for (const auto& species : scene.vegetation.SpeciesList()) {
            const std::string key = speciesKey(species);
            if (groveSpeciesCache.find(key) == groveSpeciesCache.end()) {
                needsUpload = true;
                break;
            }
        }
        if (!needsUpload) return;
        {
            // New textures/meshes and descriptor writes must not race a previous frame in flight.
            std::lock_guard<std::mutex> lock(queueMutex);
            if (device != VK_NULL_HANDLE && vkDeviceWaitIdle(device) != VK_SUCCESS)
                throw std::runtime_error("Failed to wait for Vulkan before uploading Grove vegetation");
        }
        for (const auto& species : scene.vegetation.SpeciesList()) {
            const std::string key = speciesKey(species);
            if (groveSpeciesCache.find(key) != groveSpeciesCache.end()) continue;

            GroveSpeciesGPU gpu;
            gpu.key = key;
            gpu.windStiffness = species.prepared.windStiffness;
            gpu.materials.resize(species.prepared.sources.size());
            for (std::size_t i = 0; i < species.prepared.sources.size(); ++i) {
                const auto& reference = species.prepared.sources[i];
                CBaseEntity sourceMaterial;
                std::string materialError;
                const bool loaded = AssetLoader::loadPrimitiveMaterial(this, reference.modelPath,
                    reference.mesh, reference.primitive, sourceMaterial, &materialError);
                GroveMaterialGPU material;
                if (!loaded) {
                    std::cerr << "[Grove] " << species.path << " source " << i << ": "
                              << (materialError.empty() ? "material load failed" : materialError) << '\n';
                    sourceMaterial.alphaMode = CBaseEntity::AlphaMode::Opaque;
                    sourceMaterial.gltfOptics = true;
                }
                packMaterialData(material.data, sourceMaterial);
                material.data.alphaParams.w = static_cast<float>(sourceMaterial.materialUV1);
                material.doubleSided = sourceMaterial.doubleSided;
                material.masked = sourceMaterial.alphaMode == CBaseEntity::AlphaMode::Mask;
                material.supported = loaded && (sourceMaterial.alphaMode == CBaseEntity::AlphaMode::Opaque ||
                                                sourceMaterial.alphaMode == CBaseEntity::AlphaMode::Mask);
                if (loaded && !material.supported) {
                    std::cerr << "[Grove] " << species.path << " source " << i
                              << ": only Opaque and MASK materials are supported by native instancing\n";
                }
                gpu.materials[i] = material;
            }

            if (species.impostor) {
                CBaseEntity impostorMaterial;
                impostorMaterial.textureID = acquireMaterialTexture(species.impostor->atlasPath, MaterialTextureRole::Color);
                impostorMaterial.alphaMode = CBaseEntity::AlphaMode::Mask;
                impostorMaterial.alphaCutoff = species.impostor->alphaCutoff;
                impostorMaterial.roughness = 1.0f;
                impostorMaterial.metallic = 0.0f;
                impostorMaterial.gltfOptics = true;
                if (impostorMaterial.textureID > 0) {
                    packMaterialData(gpu.impostorMaterial, impostorMaterial);
                    gpu.impostorSupported = true;
                } else {
                    std::cerr << "[Grove] " << species.path << ": could not load impostor atlas "
                              << species.impostor->atlasPath << '\n';
                }
                gpu.impostor = *species.impostor;
            }

            gpu.variants.resize(species.prepared.variants.size());
            for (std::size_t v = 0; v < species.prepared.variants.size(); ++v) {
                const auto& variant = species.prepared.variants[v];
                gpu.variants[v].lods.resize(variant.lods.size());
                for (std::size_t l = 0; l < variant.lods.size(); ++l) {
                    const auto& lod = variant.lods[l];
                    auto& target = gpu.variants[v].lods[l];
                    target.boundsRadius = glm::length(glm::max(glm::abs(lod.bounds.min), glm::abs(lod.bounds.max)));
                    target.draws.reserve(lod.meshes.size());
                    for (const auto& preparedMesh : lod.meshes) {
                        if (preparedMesh.vertices.size() > std::numeric_limits<uint32_t>::max() ||
                            preparedMesh.indices.size() > std::numeric_limits<uint32_t>::max()) continue;
                        std::vector<Vertex> vertices;
                        vertices.reserve(preparedMesh.vertices.size());
                        for (const auto& source : preparedMesh.vertices) {
                            Vertex vertex{};
                            vertex.pos = source.position;
                            vertex.color = glm::vec3(source.color);
                            vertex.normal = source.normal;
                            vertex.texCoord = source.uv0;
                            vertex.texCoord1 = source.uv1;
                            vertex.lightmapUV = source.uv1;
                            vertex.tangent = glm::vec3(source.tangent);
                        vertex.bitangent = source.tangent.w != 0.0f
                            ? glm::cross(glm::vec3(source.normal), glm::vec3(source.tangent)) * source.tangent.w
                            : glm::vec3(0.0f);
                        vertex.alpha = source.color.a;
                        vertex.windWeight = source.windWeight;
                            vertices.push_back(vertex);
                        }
                        MeshResource mesh = createMesh(vertices, preparedMesh.indices);
                        mesh.name = species.path + ":" + std::to_string(v) + ":" + std::to_string(l) +
                            ":" + std::to_string(target.draws.size());
                        target.draws.push_back({static_cast<uint32_t>(gpu.meshes.size()),
                            static_cast<uint32_t>(preparedMesh.materialSource)});
                        gpu.meshes.push_back(std::move(mesh));
                    }
                }
            }
            groveSpeciesCache.emplace(key, std::move(gpu));
        }
    }

    void RenderingServer::packSceneEntity(EntityData& data, CBaseEntity& entity, glm::vec3 renderPosition) const {
        data.pos = glm::vec4(renderPosition, 1.0f);
        data.rot = glm::vec4(glm::radians(entity.angles), 0.0f);
        packMaterialData(data, entity);
        data.scale = glm::vec4(entity.scale, 1.0f);
        const auto* road = entity.className == "road_spline" ? entity.GetComponent<RoadSplineComponent>() : nullptr;
        if (road) {
            data.pos.w = road->Settings().metersPerTile;
            data.scale.w = static_cast<float>(road->FinishPaintLength());
        }
        const auto* terrain = entity.className == "landscape_terrain" ? entity.GetComponent<TerrainComponent>() : nullptr;
        const bool paintedTerrain = terrain && terrain->HasPaintedSurface();
        float planetRadius = 0.0f;
        if (const auto* planet = entity.GetComponent<Crescendo::Voxel::VoxelPlanetComponent>()) {
            planetRadius = planet->settings.radius;
            const double seed = static_cast<double>(planet->settings.seed % 1000003ULL);
            data.planetCenter = glm::vec4(renderPosition,
                static_cast<float>(std::fmod(seed * 0.6180339887498949, 1.0)));
            data.volumeColor = glm::vec4(planet->rayleigh * planet->atmosphereIntensity, data.volumeColor.w);
        }
        if (paintedTerrain) {
            const auto& layers = terrain->LayerTextureIDs();
            const auto& field = terrain->Data();
            data.sphereBounds = glm::vec4(static_cast<float>(layers[0]),
                static_cast<float>(layers[1]), field.grassTileMeters, planetRadius);
            data.pos.w = field.dirtTileMeters;
        } else {
            data.sphereBounds = glm::vec4(0.0f, 0.0f, 0.0f, planetRadius);
        }
        // Painted terrain uses UV1 for weights instead of material texture UVs.
        const unsigned textureFlags = (paintedTerrain ? 0u : entity.materialUV1) | (road ? 128u : 0u) |
            (paintedTerrain ? PAINTED_TERRAIN : 0u) | (entity.roadTerrain ? WEATHER_GROUND : 0u);
        data.alphaParams.w = static_cast<float>(textureFlags);
    }

    void RenderingServer::render(Scene* scene, SceneManager*, EngineState& engineState, const ProjectFrame& projectFrame) {
        billboardStats = {};
        groveStats = {};
        planetStats = {};
        planetRecordedChunkKeys.clear();
        if (!scene || !mainRenderView.enabled || (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)) return;
        const auto completeFrameStart = std::chrono::steady_clock::now();
        for (auto* ent : scene->entities) {
            if (!ent || ent->className != "road_spline") continue;
            if (auto* road = ent->GetComponent<RoadSplineComponent>()) road->SyncLighting(scene->environment);
        }
        RenderView& renderView = mainRenderView;
        renderView.scene = scene;
        ViewRenderTargets& targets = renderView.targets;
        ViewFrameResources& frameResources = renderView.frames;
        Camera& camera = renderView.camera;
        VkDescriptorSet sceneDescriptorSet = frameResources.sceneDescriptorSets[currentFrame];


        // --- SAFELY REBUILD PIPELINES BEFORE THE FRAME STARTS ---
        if (msaaNeedsRebuild) {
            SetMSAASamples(pendingMsaaSamples);
            msaaNeedsRebuild = false;
        }

        // Use the last measured viewport; rebuild before ImGui records a
        // reference to the final image and before resetting a frame fence.
        const auto retro = retroSettings;
        const auto extent = viewportRenderExtent(retro);
        if (extent.width != targets.extent.width || extent.height != targets.extent.height) {
            {
                std::lock_guard<std::mutex> lock(queueMutex);
                if (vkDeviceWaitIdle(device) != VK_SUCCESS)
                    throw std::runtime_error("Failed to wait for Vulkan before resizing the viewport");
                finishProjectSubmissions();
            }
            if (!rebuildViewportTargets(extent)) {
                throw std::runtime_error("Failed to resize the 3D viewport");
            }
        }

        const uint64_t previousSubmit = frameSubmitSerials[currentFrame];
        if (previousSubmit > completedSubmitSerial) {
            if (vkWaitForFences(device, 1, &inFlightFences[currentFrame], VK_TRUE, UINT64_MAX) != VK_SUCCESS)
                throw std::runtime_error("Failed to wait for the current frame fence");
            // The fence's signal scope covers prior submissions on this graphics queue.
            completedSubmitSerial = previousSubmit;
            collectRetiredProjectResources();
        }
        collectRetiredPlanetChunkMeshes();
        if (previousSubmit > 0 && currentFrame < frameResources.groveHiZCounterBuffersMapped.size() &&
            frameResources.groveHiZCounterBuffersMapped[currentFrame] != nullptr &&
            currentFrame < frameResources.groveHiZCounterBuffers.size()) {
            vmaInvalidateAllocation(allocator, frameResources.groveHiZCounterBuffers[currentFrame].allocation,
                0, sizeof(uint32_t));
            groveStats.hiZCulledCandidates =
                *static_cast<uint32_t*>(frameResources.groveHiZCounterBuffersMapped[currentFrame]);
        }
        collectGroveGpuTimings(currentFrame, completedSubmitSerial);
        const uint64_t drawSerial = lastSubmitSerial + 1;
        if (scene->vegetation.settings.streaming.enabled) {
            std::string streamingError;
            if (!scene->vegetation.UpdateStreaming(*scene, renderView.camera.Position, nullptr, &streamingError) &&
                !streamingError.empty()) {
                std::cerr << "[Grove] Streaming update failed: " << streamingError << '\n';
            }
        }
        if (groveCullScene != scene) {
            groveCullState = {};
            groveCullScene = scene;
            if (groveResidentScene != scene) {
                groveResident.InvalidateAll();
                groveResidentScene = scene;
                groveResidentRevision = 0;
            }
        }
        const bool groveResidentRequested = scene->vegetation.settings.gpuResident.enabled &&
            scene->vegetation.settings.cull.gpuCulling;
        if (groveResident.Ready()) {
            if (groveResidentRequested) {
                groveResident.SetBudget(scene->vegetation.settings.gpuResident.maxResidentInstances,
                    scene->vegetation.settings.gpuResident.maxResidentBytes);
            }
            groveResident.BeginFrame(currentFrame, completedSubmitSerial, drawSerial);
            if (groveResidentRequested && groveResidentRevision != scene->vegetation.Revision()) {
                groveResident.SyncPlacements(scene->vegetation.Placements());
                groveResidentRevision = scene->vegetation.Revision();
            }
        }
        ensureGroveResources(*scene);

        uint32_t imageIndex;
        VkResult result = vkAcquireNextImageKHR(device, swapChain, UINT64_MAX, imageAvailableSemaphores[currentFrame], VK_NULL_HANDLE, &imageIndex);

        if (result == VK_ERROR_OUT_OF_DATE_KHR) { recreateSwapChain(window); return; }
        if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
            throw std::runtime_error("Failed to acquire a swapchain image");
        }
        const bool nearest = retro.enabled && retro.nearestUpscaling;
        const auto auxiliaryRequest = presentation && projectFrame.project && projectFrame.policy &&
            engineState == EngineState::Playing ? projectFrame.project->RequestAuxiliaryView() : AuxiliaryViewRequest{};
        prepareAuxiliaryView(auxiliaryRequest, drawSerial);
        if (presentation) {
            presentation->Prepare(scene, camera, nearest ? targets.imguiNearestDescriptorSet : targets.imguiDescriptorSet,
                                  engineState, projectFrame);
        }

        const auto debugView = renderSettings.lightingDebugView;
        const bool lightingDebug = debugView != LightingDebugView::Off;
        const bool useSSR = !lightingDebug && renderSettings.enableSSR;
        if (vkResetCommandBuffer(commandBuffers[currentFrame], 0) != VK_SUCCESS)
            throw std::runtime_error("Failed to reset the current frame command buffer");
        const bool groveTiming = groveTimestampSupported && groveTimestampPool != VK_NULL_HANDLE;
        const uint32_t groveQueryBase = currentFrame * GROVE_TIMESTAMP_COUNT;
        groveTimingRecorded[currentFrame] = 0;
        groveTimingShadowPasses[currentFrame] = 0;
        const auto groveStamp = [&](uint32_t slot, VkPipelineStageFlags2 stage) {
            if (!groveTiming || slot >= GROVE_TIMESTAMP_COUNT) return;
            vkCmdWriteTimestamp2(commandBuffers[currentFrame], stage, groveTimestampPool, groveQueryBase + slot);
            groveTimingRecorded[currentFrame] = 1;
        };

        // =========================================================================
        // PHASE 0: MODULAR SYSTEM UPDATES & SSBO UPLOAD
        // =========================================================================
        EntityData* gpuData = static_cast<EntityData*>(
            frameResources.entityStorageBuffersMapped[currentFrame]);
        int entityCount = 0;
        size_t pointLightCount = 0;
        size_t areaLightCount = 0;
        size_t ambientProbeCount = 0;
        size_t shelterCount = 0;
        const auto& environment = scene->environment;
        const bool proceduralClouds = environment.skyType == SkyType::Procedural && environment.enableSkyClouds;
        const auto& cloudControls = environment.skyCloudControls;
        const float cloudDeckAmount = std::min(cloudControls.coverage, 1.0f) * cloudControls.opacity;
        const bool stormWeather = proceduralClouds && environment.skyCloudType == SkyCloudType::Storm;
        const float rainIntensity = stormWeather ? std::clamp(environment.rainIntensity, 0.0f, 1.0f) : 0.0f;
        uint32_t areaShadowCount = 0;
        GlobalUniforms globalData{};
        const bool collectLightSources = auxiliaryRequest.excludedCount != 0;
        SceneLightSources lightSources;
        std::map<CBaseEntity*, uint32_t> entityGPUIndices;
        const glm::dvec3 cameraWorldPos = camera.Position;
        BillboardCollector billboardCollector(*this, cameraWorldPos);
        if (!lightingDebug) {
            if (projectFrame.sceneVfx)
                projectFrame.sceneVfx->GatherSceneBillboards(billboardCollector);
            if (projectFrame.project && projectFrame.policy &&
                (engineState == EngineState::Playing || engineState == EngineState::Paused)) {
                projectFrame.project->GatherBillboards(billboardCollector);
            } else if (engineState == EngineState::Editor && presentation) {
                presentation->GatherBillboards(billboardCollector);
            }
        }
        if (billboardStats.accepted != 0) {
            const auto start = std::chrono::steady_clock::now();
            billboardCollector.GroupInto(frameResources.billboardBuffersMapped[currentFrame]);
            billboardStats.uploadedBytes = billboardStats.accepted * sizeof(BillboardInstance);
            // VMA widens the written prefix to nonCoherentAtomSize when required.
            if (vmaFlushAllocation(allocator, frameResources.billboardBuffers[currentFrame].allocation,
                                   0, billboardStats.uploadedBytes) != VK_SUCCESS)
                throw std::runtime_error("Failed to flush billboard instances");
            billboardStats.preparationMicroseconds += std::chrono::duration<double, std::micro>(
                std::chrono::steady_clock::now() - start).count();
        }
        const glm::dvec3 viewDirection(camera.Front);
        std::vector<CBaseEntity*> opaqueList;
        projectOpaqueDraws.clear();
        std::vector<std::pair<double, CBaseEntity*>> transparentList;

        struct PlanetFrameInfo {
            PlanetReferenceFrame frame;
            float radius = 0.0f;
            float baseRadius = 0.0f;
            float amplitude = 0.0f;
            PlanetSurfaceAppearance appearance;
            glm::vec3 atmosphereColor{0.0f};
            float atmosphereCeiling = 1.0f;
            float atmosphereFloor = 0.0f;
            float atmosphereIntensity = 0.0f;
            float atmosphereMie = 0.0f;
            glm::vec3 atmosphereRayleigh{0.0f};
            float seedPhase = 0.0f;
            CBaseEntity* materialEntity = nullptr;
        };
        struct PlanetChunkStaged {
            const PlanetChunkRenderEntry* entry = nullptr;
            uint32_t dataSlot = 0;
            glm::dvec3 worldCenter{0.0};
            glm::vec3 renderCenter{0.0f};
            float renderRadius = 0.0f;
            glm::dvec3 planetCenter{0.0};
            double planetRadius = 0.0;
        };
        std::map<PlanetId, PlanetFrameInfo> planetFrames;
        for (const auto& [id, override] : planetFrameOverrides) {
            PlanetFrameInfo info;
            info.frame = override.frame;
            info.radius = std::max(override.radius, 0.0f);
            info.baseRadius = info.radius;
            info.atmosphereColor = glm::vec3(0.015f, 0.035f, 0.075f) * 15.0f;
            planetFrames[id] = info;
        }
        for (auto* ent : scene->entities) {
            if (!ent) continue;
            if (const auto* planet = ent->GetComponent<Crescendo::Voxel::VoxelPlanetComponent>()) {
                if (planet->settings.id == InvalidPlanetId) continue;
                PlanetFrameInfo& info = planetFrames[planet->settings.id];
                info.frame = PlanetReferenceFrame::FromEntity(*ent);
                info.baseRadius = std::max(planet->settings.radius, 0.0f);
                info.amplitude = std::max(planet->settings.amplitude, 0.0f);
                info.radius = info.baseRadius + info.amplitude +
                    std::max(0.0f, planet->settings.caveAmplitude);
                info.appearance = planet->appearance;
                info.atmosphereColor = planet->rayleigh * std::max(0.0f, planet->atmosphereIntensity);
                info.atmosphereCeiling = planet->atmosphereCeiling;
                info.atmosphereFloor = planet->atmosphereFloor;
                info.atmosphereIntensity = std::max(0.0f, planet->atmosphereIntensity);
                info.atmosphereMie = std::max(0.0f, planet->mie);
                info.atmosphereRayleigh = planet->rayleigh;
                const double seed = static_cast<double>(planet->settings.seed % 1000003ULL);
                info.seedPhase = static_cast<float>(std::fmod(seed * 0.6180339887498949, 1.0));
                info.materialEntity = ent;
            }
        }
        struct PlanetChunkBatch {
            uint32_t dataSlot = 0;
            uint32_t indexFirst = 0;
            uint32_t indexCount = 0;
            uint32_t chunkCount = 0;
        };
        std::vector<PlanetChunkStaged> planetStagedChunks;
        std::vector<PlanetChunkStaged> planetVisibleChunks;
        std::vector<PlanetChunkBatch> planetChunkBatches;
        {
            std::set<PlanetId> activeStreamingPlanets;
            for (auto* ent : scene->entities) {
                if (!ent) continue;
                const auto* component = ent->GetComponent<Voxel::VoxelPlanetComponent>();
                if (!component || !component->streaming.enabled ||
                    component->settings.id == InvalidPlanetId) continue;
                const PlanetId planetId = component->settings.id;
                activeStreamingPlanets.insert(planetId);
                auto& runtime = planetChunkStreamers[planetId];
                const auto& nextDefinition = component->settings;
                const bool definitionChanged = !runtime.streamer ||
                    runtime.definition.id != nextDefinition.id ||
                    runtime.definition.seed != nextDefinition.seed ||
                    runtime.definition.revision != nextDefinition.revision ||
                    runtime.definition.radius != nextDefinition.radius ||
                    runtime.definition.amplitude != nextDefinition.amplitude ||
                    runtime.definition.frequency != nextDefinition.frequency ||
                    runtime.definition.octaves != nextDefinition.octaves ||
                    runtime.definition.maxLOD != nextDefinition.maxLOD ||
                    runtime.definition.splitThreshold != nextDefinition.splitThreshold ||
                    runtime.definition.caveAmplitude != nextDefinition.caveAmplitude ||
                    runtime.definition.caveFrequency != nextDefinition.caveFrequency ||
                    runtime.definition.caveOctaves != nextDefinition.caveOctaves;
                const bool hierarchyChanged = !runtime.streamer ||
                    runtime.hierarchy.cellsPerChunk != component->streamingHierarchy.cellsPerChunk ||
                    runtime.hierarchy.maxLevel != component->streamingHierarchy.maxLevel ||
                    runtime.hierarchy.radialBandCount != component->streamingHierarchy.radialBandCount;
                const bool workersChanged = !runtime.streamer ||
                    runtime.workerThreads != component->streaming.workerThreads;
                const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(*ent);
                if (definitionChanged || hierarchyChanged || workersChanged) {
                    if (runtime.streamer) runtime.streamer.reset();
                    if (runtime.collisionSink) runtime.collisionSink.reset();
                    if (runtime.sink) runtime.sink.reset();
                    runtime.sink = std::make_unique<RendererPlanetChunkSink>(*this);
                    if (planetCollisionSinkFactory && component->streaming.generateCollision) {
                        runtime.collisionSink = planetCollisionSinkFactory(
                            component->settings, frame);
                    }
                    runtime.streamer = std::make_unique<PlanetChunkStreamer>(
                        component->settings, component->streamingHierarchy,
                        component->streamingSelection, component->streaming,
                        runtime.sink.get(), runtime.collisionSink.get());
                    if (planetResidencyCallback) {
                        runtime.streamer->SetResidencyCallback([this](const PlanetChunkResidencyEvent& event) {
                            if (planetResidencyCallback) planetResidencyCallback(event);
                        });
                    }
                    runtime.definition = component->settings;
                    runtime.hierarchy = component->streamingHierarchy;
                    runtime.workerThreads = component->streaming.workerThreads;
                }
                const bool wantCollision = component->streaming.generateCollision &&
                    static_cast<bool>(planetCollisionSinkFactory);
                if (runtime.collisionSink && !wantCollision) {
                    runtime.streamer->SetCollisionSink(nullptr);
                    runtime.collisionSink.reset();
                } else if (!runtime.collisionSink && wantCollision) {
                    auto nextCollisionSink = planetCollisionSinkFactory(component->settings, frame);
                    if (nextCollisionSink) {
                        runtime.streamer->SetCollisionSink(nextCollisionSink.get());
                        runtime.collisionSink = std::move(nextCollisionSink);
                    }
                }
                if (runtime.collisionSink) runtime.collisionSink->SetReferenceFrame(frame);
                PlanetChunkSelectionSettings selection = ResolvePlanetChunkSelectionPolicy(
                    component->streamingSelection, targets.extent.height, camera.fov);
                selection.cameraLocalPosition = frame.ToLocal(cameraWorldPos);
                runtime.streamer->SetSelectionSettings(selection);
                runtime.streamer->SetStreamingSettings(component->streaming);
                runtime.streamer->Update(selection.cameraLocalPosition);
                runtime.lastStats = runtime.streamer->Stats();
                runtime.lastStats.collisionChunks = runtime.collisionSink
                    ? static_cast<uint32_t>(runtime.collisionSink->ColliderCount()) : 0;
            }
            for (auto it = planetChunkStreamers.begin(); it != planetChunkStreamers.end();) {
                if (activeStreamingPlanets.find(it->first) == activeStreamingPlanets.end()) {
                    if (it->second.streamer) it->second.streamer.reset();
                    it->second.collisionSink.reset();
                    it = planetChunkStreamers.erase(it);
                } else {
                    ++it;
                }
            }
        }
        planetStats.enabled = !planetChunkResources.empty();
        planetStats.residentChunks = static_cast<uint32_t>(planetChunkResources.size());
        planetStats.residentBytes = 0;
        for (const auto& [handle, entry] : planetChunkResources) {
            (void)handle;
            planetStats.residentBytes += entry.bytes;
        }

        const auto collectEntity = [&](CBaseEntity* ent) {
            if (!ent) return;
            if (const auto* planet = ent->GetComponent<Voxel::VoxelPlanetComponent>();
                planet && planet->streaming.enabled) return;
            if (ent->projectMaterial) {
                if (lightingDebug || !ent->visible || ent->alpha <= 0.0f ||
                    static_cast<size_t>(ent->modelIndex) >= meshes.size()) return;
                const auto material = projectMaterials.find(ent->projectMaterial->material);
                if (material == projectMaterials.end() || !material->second.program ||
                    !material->second.program->pipelines.count(msaaSamples)) return;
                if (material->second.desc.blend == ProjectBlend::Opaque)
                    projectOpaqueDraws.push_back(ent);
                else
                    transparentList.emplace_back(glm::dot(ent->origin - cameraWorldPos, viewDirection), ent);
                return;
            }

            // Light collection is independent of the draw list and the mesh SSBO limit.
            if (ent->className == "light_probe") {
                const auto& settings = ent->ambientProbe;
                const glm::vec3 halfSize = glm::abs(ent->scale) * 0.5f;
                const bool light = settings.enabled && ambientProbeCount < std::size(globalData.ambientProbes);
                const bool shelter = rainIntensity > 0.0f && settings.weatherShelter &&
                    shelterCount < std::size(globalData.weatherShelters);
                if ((light || shelter) && glm::all(glm::greaterThan(halfSize, glm::vec3(0.0f)))) {
                    const glm::vec3 center(ent->origin - cameraWorldPos);
                    const auto q = glm::conjugate(ent->Rotation());
                    const glm::vec4 rotation(q.x, q.y, q.z, q.w);
                    if (light) {
                        const float blend = std::min({settings.blendDistance, halfSize.x, halfSize.y, halfSize.z});
                        if (collectLightSources) lightSources.ambientProbes[ambientProbeCount] = ent;
                        globalData.ambientProbes[ambientProbeCount++] = {
                            glm::vec4(center, blend), glm::vec4(halfSize, settings.skyReflection),
                            glm::vec4(ent->albedoColor, settings.intensity), rotation
                        };
                    }
                    if (shelter) {
                        if (collectLightSources) lightSources.weatherShelters[shelterCount] = ent;
                        globalData.weatherShelters[shelterCount++] = {
                            glm::vec4(center, 0.0f), glm::vec4(halfSize, 0.0f), rotation
                        };
                    }
                }
                return; // A probe is never a drawable, caster or direct light.
            }
            if (pointLightCount < std::size(globalData.pointLights) && ent->emission > 0.0f) {
                const bool isSpot = ent->className == "light_spot";
                const float radius = isSpot ? ent->spotLight.range : ent->scale.x;
                if ((isSpot || ent->className == "light_point") && radius > 0.0f) {
                    const size_t slot = pointLightCount++;
                    if (collectLightSources) lightSources.pointLights[slot] = ent;
                    PointLight& light = globalData.pointLights[slot];
                    light.positionAndRadius = glm::vec4(glm::vec3(ent->origin - cameraWorldPos), radius);
                    light.colorAndIntensity = glm::vec4(ent->albedoColor, ent->emission);
                    if (isSpot) {
                        const auto& spot = ent->spotLight;
                        globalData.spotCones[slot] = {
                            glm::vec4(ent->SpotDirection(), glm::cos(glm::radians(spot.innerCone))),
                            glm::cos(glm::radians(spot.outerCone))
                        };
                    }
                }
            }
            if (areaLightCount < std::size(globalData.areaLights) && ent->emission > 0.0f &&
                ent->className == "light_area_rect" && ent->scale.x > 0.0f && ent->scale.y > 0.0f) {
                const glm::quat orientation = ent->Rotation();
                const glm::vec3 center(ent->origin - cameraWorldPos);
                const glm::vec3 right = orientation * glm::vec3(1, 0, 0);
                const glm::vec3 up = orientation * glm::vec3(0, 1, 0);
                uint32_t shadowTile = 0; // Zero is reserved for unshadowed lights.
                if (ent->areaLightCastsShadow) {
                    shadowTile = ++areaShadowCount;
                    // A single wide, reversed-Z projection from the center of the emitter.
                    const float range = ent->areaLightRange;
                    const float farPlane = range > 0.0f ? range + 0.02f : shadowSettings.rectangleDistance;
                    const float nearPlane = range > 0.0f ? std::min(0.1f, range * 0.01f) : 0.1f;
                    auto projection = glm::perspective(glm::radians(170.0f), 1.0f, farPlane, nearPlane);
                    projection[1][1] *= -1.0f;
                    globalData.areaShadowMatrices[shadowTile - 1] =
                        projection * glm::lookAt(center, center + glm::cross(up, right), up);
                }
                if (collectLightSources) lightSources.areaLights[areaLightCount] = ent;
                globalData.areaLights[areaLightCount++] = {
                    glm::vec4(center, static_cast<float>(shadowTile)),
                    glm::vec4(right, ent->scale.x * 0.5f),
                    glm::vec4(up, ent->scale.y * 0.5f),
                    glm::vec4(ent->albedoColor, ent->emission),
                    glm::vec4(ent->areaLightRange, 0.0f, 0.0f, 0.0f)
                };
            }
            if (entityCount >= MAX_ENTITIES || (ent->index < 0 && ent->modelIndex < 0)) return;

            const glm::dvec3 relativePos = ent->origin - cameraWorldPos;
            packSceneEntity(gpuData[entityCount], *ent, glm::vec3(relativePos));

            entityGPUIndices[ent] = entityCount;
            entityCount++;

            using AlphaMode = CBaseEntity::AlphaMode;
            const bool masked = ent->alphaMode == AlphaMode::Mask;
            if (static_cast<size_t>(ent->modelIndex) >= meshes.size() || ent->className == "prop_water" ||
                std::abs(ent->scale.x) <= 0.001f || ent->origin.z <= -900.0 ||
                (masked ? ent->alpha < ent->alphaCutoff : ent->alpha <= 0.0f)) return;
            const bool depthBlend = ent->alphaMode == AlphaMode::DepthBlend;
            const bool blended = depthBlend || ent->fastGlass || ent->transmission > 0.0f ||
                ent->alphaMode == AlphaMode::Blend || (!masked && ent->alpha < 1.0f);
            if (blended && !lightingDebug) transparentList.emplace_back(glm::dot(relativePos, viewDirection), ent);
            if (!blended || (depthBlend && ent->alpha >= 0.98f)) opaqueList.push_back(ent);
        };
        for (auto* ent : scene->entities) collectEntity(ent);

        // Road fixtures share imported GPU meshes. Authored lights keep priority;
        // choose the nearest road emitters when a long circuit exceeds the remaining slots.
        const size_t roadLightSlots = std::size(globalData.pointLights) - pointLightCount;
        std::vector<std::pair<double, CBaseEntity*>> roadEmitters;
        for (auto* ent : scene->entities) {
            if (!ent || ent->className != "road_spline") continue;
            const auto* road = ent->GetComponent<RoadSplineComponent>();
            if (!road) continue;
            for (const auto& fixture : road->LightFixtures()) {
                if (fixture->modelIndex >= 0) {
                    collectEntity(fixture.get());
                } else if (roadLightSlots > 0) {
                    const auto offset = fixture->origin - cameraWorldPos;
                    roadEmitters.emplace_back(glm::dot(offset, offset), fixture.get());
                }
            }
        }
        if (roadEmitters.size() > roadLightSlots) {
            const auto end = roadEmitters.begin() + roadLightSlots;
            std::partial_sort(roadEmitters.begin(), end, roadEmitters.end(),
                [](const auto& a, const auto& b) { return a.first < b.first; });
            roadEmitters.erase(end, roadEmitters.end());
        }
        for (const auto& emitter : roadEmitters) collectEntity(emitter.second);

        // Stage only the active cover, never staged replacements or retired fallbacks.
        // Active chunks of one planet share a material/planet data slot; each vertex
        // carries its planet-local chunk origin for dedicated GPU batching.
        std::map<PlanetId, uint32_t> planetDataSlots;
        for (const auto& [handle, entry] : planetChunkResources) {
            (void)handle;
            if (!entry.drawn) continue;
            const auto frameIt = planetFrames.find(entry.key.planetId);
            if (frameIt == planetFrames.end()) {
                ++planetStats.skippedNoFrame;
                continue;
            }
            const PlanetFrameInfo& info = frameIt->second;
            uint32_t dataSlot = 0;
            const auto slotIt = planetDataSlots.find(entry.key.planetId);
            if (slotIt == planetDataSlots.end()) {
                if (entityCount >= static_cast<int>(MAX_ENTITIES)) break;
                dataSlot = static_cast<uint32_t>(entityCount);
                EntityData data{};
                if (info.materialEntity) {
                    packMaterialData(data, *info.materialEntity);
                } else {
                    data.pbrParams = glm::vec4(info.appearance.roughness, 0.0f, 0.0f, 0.0f);
                    data.alphaParams = glm::vec4(1.0f,
                        static_cast<float>(CBaseEntity::AlphaMode::Opaque), 0.5f, 0.0f);
                }
                data.albedoTint = glm::vec4(info.appearance.lowlandColor, data.albedoTint.w);
                data.pbrParams.x = info.appearance.roughness;
                data.pbrParams.y = 0.0f;
                data.volumeColor = glm::vec4(info.atmosphereColor, data.volumeColor.w);
                data.pos = glm::vec4(glm::vec3(info.frame.origin - cameraWorldPos), 1.0f);
                data.rot = glm::vec4(glm::eulerAngles(info.frame.orientation), data.rot.w);
                data.scale = glm::vec4(glm::vec3(info.frame.scale), 1.0f);
                const double atmosphereScale = std::max({std::abs(info.frame.scale.x),
                    std::abs(info.frame.scale.y), std::abs(info.frame.scale.z)});
                const double atmosphereOuter = static_cast<double>(info.radius) *
                    info.atmosphereCeiling * atmosphereScale;
                const double atmosphereInner = std::max(0.0, static_cast<double>(info.baseRadius) +
                    static_cast<double>(info.atmosphereFloor)) * atmosphereScale;
                const bool cameraInsideAtmosphere = info.atmosphereIntensity > 0.0f &&
                    atmosphereOuter > atmosphereInner &&
                    glm::length(info.frame.origin - cameraWorldPos) < atmosphereOuter;
                // Inside the shell, the sky shader supplies the atmosphere; avoid
                // painting a second Fresnel haze onto the terrain below it.
                data.sphereBounds = glm::vec4(info.amplitude, info.appearance.detailStrength,
                    cameraInsideAtmosphere ? 0.0f : info.appearance.atmosphereRimStrength, info.baseRadius);
                data.planetCenter = glm::vec4(glm::vec3(info.frame.origin - cameraWorldPos), info.seedPhase);
                data.planetLocal = glm::vec4(0.0f);
                data.planetRockColor = glm::vec4(info.appearance.rockColor, 0.0f);
                data.planetHighColor = glm::vec4(info.appearance.highlandColor, 0.0f);
                data.alphaParams.w = static_cast<float>(
                    static_cast<unsigned>(data.alphaParams.w) | PLANET_SURFACE);
                gpuData[entityCount++] = data;
                planetDataSlots.emplace(entry.key.planetId, dataSlot);
            } else {
                dataSlot = slotIt->second;
            }
            const glm::dvec3 worldCenter = info.frame.ToWorld(entry.localCenter);
            const double maxScale = std::max({std::abs(info.frame.scale.x),
                std::abs(info.frame.scale.y), std::abs(info.frame.scale.z)});
            PlanetChunkStaged staged;
            staged.entry = &entry;
            staged.worldCenter = worldCenter;
            staged.renderCenter = glm::vec3(worldCenter - cameraWorldPos);
            staged.renderRadius = entry.localRadius * static_cast<float>(maxScale);
            staged.planetCenter = info.frame.origin;
            staged.planetRadius = info.radius;
            staged.dataSlot = dataSlot;
            planetStagedChunks.push_back(staged);
        }

        // Resolve Grove roots onto the active stitched terrain. Canonical
        // placements remain untouched; this cache changes only when the
        // submitted terrain cover or the vegetation placement set changes.
        {
            const auto& groveVegetation = scene->vegetation;
            const auto& canonicalPlacements = groveVegetation.Placements();
            const bool groveActive = groveVegetation.settings.enabled &&
                !groveVegetation.SpeciesList().empty() && !canonicalPlacements.empty();
            if (!groveActive) {
                groveTerrainPlacements = {};
                groveTerrainPlacements.scene = scene;
                groveTerrainPlacements.vegetationRevision = groveVegetation.Revision();
                groveTerrainPlacements.terrainSignature = UINT64_MAX;
            } else {
                std::string prepareError;
                const bool prepared = groveVegetation.PrepareSelectionData(&prepareError);
                const auto& canonicalBounds = groveVegetation.PlacementBounds();
                const bool boundsValid = prepared && canonicalBounds.size() == canonicalPlacements.size();

                uint64_t terrainSignature = 14695981039346656037ULL;
                const auto mixBytes = [&](const void* data, std::size_t size) {
                    const auto* bytes = static_cast<const unsigned char*>(data);
                    for (std::size_t i = 0; i < size; ++i) {
                        terrainSignature ^= bytes[i];
                        terrainSignature *= 1099511628211ULL;
                    }
                };
                const auto mixValue = [&](const auto& value) { mixBytes(&value, sizeof(value)); };
                const auto mixVec3 = [&](const glm::dvec3& value) {
                    mixValue(value.x);
                    mixValue(value.y);
                    mixValue(value.z);
                };
                for (const auto& [id, info] : planetFrames) {
                    mixValue(id);
                    mixVec3(info.frame.origin);
                    mixVec3(info.frame.scale);
                    mixValue(info.frame.orientation.x);
                    mixValue(info.frame.orientation.y);
                    mixValue(info.frame.orientation.z);
                    mixValue(info.frame.orientation.w);
                }
                for (const auto& [handle, entry] : planetChunkResources) {
                    if (!entry.drawn || planetFrames.find(entry.key.planetId) == planetFrames.end()) continue;
                    mixValue(entry.key.planetId);
                    mixValue(static_cast<int>(entry.key.face));
                    mixValue(entry.key.level);
                    mixValue(entry.key.x);
                    mixValue(entry.key.y);
                    mixValue(entry.key.radialBand);
                    mixValue(entry.revision);
                    mixValue(entry.handle);
                    (void)handle;
                }
                mixValue(static_cast<uint8_t>(boundsValid ? 1 : 0));

                const uint64_t vegetationRevision = groveVegetation.Revision();
                const bool rebuild = groveTerrainPlacements.scene != scene ||
                    groveTerrainPlacements.vegetationRevision != vegetationRevision ||
                    groveTerrainPlacements.terrainSignature != terrainSignature ||
                    groveTerrainPlacements.placements.size() != canonicalPlacements.size() ||
                    groveTerrainPlacements.overrides.size() != canonicalPlacements.size();
                if (rebuild) {
                    groveTerrainPlacements = {};
                    groveTerrainPlacements.scene = scene;
                    groveTerrainPlacements.vegetationRevision = vegetationRevision;
                    groveTerrainPlacements.terrainSignature = terrainSignature;
                    groveTerrainPlacements.placements = canonicalPlacements;
                    groveTerrainPlacements.drawable.assign(canonicalPlacements.size(), boundsValid ? 1u : 0u);
                    if (boundsValid) {
                        std::map<PlanetId, std::vector<const PlanetChunkRenderEntry*>> activeChunks;
                        for (const auto& [handle, entry] : planetChunkResources) {
                            (void)handle;
                            if (!entry.drawn || planetFrames.find(entry.key.planetId) == planetFrames.end()) continue;
                            activeChunks[entry.key.planetId].push_back(&entry);
                        }
                        for (std::size_t i = 0; i < canonicalPlacements.size(); ++i) {
                            const auto& placement = canonicalPlacements[i];
                            if (placement.planetId == 0) continue;
                            const auto frameIt = planetFrames.find(placement.planetId);
                            if (frameIt == planetFrames.end()) continue;
                            const auto chunksIt = activeChunks.find(placement.planetId);
                            bool supported = false;
                            if (chunksIt != activeChunks.end()) {
                                const PlanetReferenceFrame& frame = frameIt->second.frame;
                                const glm::dvec3 local = frame.ToLocal(placement.position);
                                const double localLength = glm::length(local);
                                if (std::isfinite(localLength) && localLength > 1e-9) {
                                    const glm::dvec3 direction = local / localLength;
                                    double bestT = -1.0;
                                    constexpr double baryTolerance = 1e-7;
                                    for (const PlanetChunkRenderEntry* entry : chunksIt->second) {
                                        const glm::dvec3 center = entry->localCenter;
                                        const double radius = static_cast<double>(entry->localRadius) + 1e-3;
                                        const double centerProjection = glm::dot(center, direction);
                                        if (centerProjection + radius < 0.0) continue;
                                        const double perpendicularSq = glm::dot(center, center) -
                                            centerProjection * centerProjection;
                                        if (perpendicularSq > radius * radius) continue;
                                        const glm::vec3 chunkOrigin(entry->localCenter);
                                        const auto& vertices = entry->localVertices;
                                        const auto& indices = entry->indices;
                                        for (std::size_t k = 0; k + 2 < indices.size(); k += 3) {
                                            if (indices[k] >= vertices.size() ||
                                                indices[k + 1] >= vertices.size() ||
                                                indices[k + 2] >= vertices.size()) continue;
                                            const glm::dvec3 a(vertices[indices[k]].pos + chunkOrigin);
                                            const glm::dvec3 b(vertices[indices[k + 1]].pos + chunkOrigin);
                                            const glm::dvec3 c(vertices[indices[k + 2]].pos + chunkOrigin);
                                            const glm::dvec3 e1 = b - a;
                                            const glm::dvec3 e2 = c - a;
                                            const glm::dvec3 p = glm::cross(direction, e2);
                                            const double det = glm::dot(e1, p);
                                            if (std::abs(det) < 1e-12) continue;
                                            const double invDet = 1.0 / det;
                                            const glm::dvec3 tvec = -a;
                                            const double u = glm::dot(tvec, p) * invDet;
                                            if (u < -baryTolerance || u > 1.0 + baryTolerance) continue;
                                            const glm::dvec3 q = glm::cross(tvec, e1);
                                            const double v = glm::dot(direction, q) * invDet;
                                            if (v < -baryTolerance || u + v > 1.0 + baryTolerance) continue;
                                            const double t = glm::dot(e2, q) * invDet;
                                            if (t > 0.0 && t > bestT) bestT = t;
                                        }
                                    }
                                    if (bestT > 0.0) {
                                        groveTerrainPlacements.placements[i].position =
                                            frame.ToWorld(direction * bestT);
                                        supported = true;
                                    }
                                }
                            }
                            if (supported) {
                                ++groveTerrainPlacements.projected;
                            } else {
                                groveTerrainPlacements.drawable[i] = 0;
                                ++groveTerrainPlacements.deferred;
                            }
                        }
                    } else {
                        groveTerrainPlacements.deferred = static_cast<uint32_t>(canonicalPlacements.size());
                    }
                    groveTerrainPlacements.overrides.resize(canonicalPlacements.size());
                }

                for (std::size_t i = 0; i < canonicalPlacements.size(); ++i) {
                    auto& override = groveTerrainPlacements.overrides[i];
                    override.position = groveTerrainPlacements.placements[i].position;
                    override.drawable = groveTerrainPlacements.drawable[i] != 0;
                    if (boundsValid) {
                        const glm::dvec3 delta = override.position - canonicalPlacements[i].position;
                        override.bounds.min = canonicalBounds[i].min + delta;
                        override.bounds.max = canonicalBounds[i].max + delta;
                    } else {
                        override.bounds = {};
                    }
                    if (!override.drawable && groveResident.Ready())
                        groveResident.RetirePlacement(static_cast<uint32_t>(i), canonicalPlacements[i].id);
                }
                groveStats.planetTerrainProjected = groveTerrainPlacements.projected;
                groveStats.planetTerrainDeferred = groveTerrainPlacements.deferred;
            }
        }

        // ---------------------------------------------------------
        // RENDER COMMANDS
        // ---------------------------------------------------------
        VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        if (vkBeginCommandBuffer(commandBuffers[currentFrame], &beginInfo) != VK_SUCCESS)
            throw std::runtime_error("Failed to begin the current frame command buffer");
        if (groveTiming) {
            vkCmdResetQueryPool(commandBuffers[currentFrame], groveTimestampPool, groveQueryBase, GROVE_TIMESTAMP_COUNT);
            groveStamp(GROVE_TIMESTAMP_COUNT - 2u, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT);
        }
        vkCmdFillBuffer(commandBuffers[currentFrame],
            frameResources.groveHiZCounterBuffers[currentFrame].handle, 0, 2 * sizeof(uint32_t), 0);
        {
            VkBufferMemoryBarrier counterBarrier{};
            counterBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            counterBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            counterBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            counterBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            counterBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            counterBarrier.buffer = frameResources.groveHiZCounterBuffers[currentFrame].handle;
            counterBarrier.offset = 0;
            counterBarrier.size = 2 * sizeof(uint32_t);
            vkCmdPipelineBarrier(commandBuffers[currentFrame], VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 1, &counterBarrier, 0, nullptr);
        }

        float aspectRatio = 1.0f;
        const glm::vec2 viewportSize = presentation ? presentation->GetViewportSize()
                                                    : glm::vec2(swapChainExtent.width, swapChainExtent.height);
        if (retro.enabled) aspectRatio = static_cast<float>(targets.extent.width) / targets.extent.height;
        else if (viewportSize.x > 0 && viewportSize.y > 0) aspectRatio = viewportSize.x / viewportSize.y;

        glm::mat4 view = camera.GetViewMatrix();
        glm::mat4 viewNoTranslation = glm::mat4(glm::mat3(view));
        glm::mat4 proj = glm::perspective(glm::radians(camera.fov), aspectRatio, camera.farClip, camera.nearClip);
        proj[1][1] *= -1.0f;
        glm::mat4 vp = proj * viewNoTranslation; 

        glm::vec3 sunDirection = glm::normalize(scene->environment.sunDirection);
        glm::vec3 sunColor = scene->environment.sunColor;
        float sunIntensity = scene->environment.sunIntensity;

        for (auto* ent : scene->entities) {
            if (ent && ent->className == "env_sky") {
                scene->environment.skyColor = ent->albedoColor; 
                scene->environment.groundColor = ent->attenuationColor; 
                break;
            }
        }

        for (auto* ent : scene->entities) {
            if (ent && ent->className == "light_directional") {
                sunColor = ent->albedoColor;
                sunIntensity = ent->emission;
                float pitch = glm::radians(-ent->angles.x); 
                float yaw   = glm::radians(ent->angles.y);

                glm::vec3 lightDir;
                lightDir.x = cos(yaw) * cos(pitch);
                lightDir.y = sin(yaw) * cos(pitch);
                lightDir.z = sin(pitch); 
                sunDirection = glm::normalize(lightDir);

                scene->environment.sunDirection = sunDirection;
                scene->environment.sunColor = sunColor;
                scene->environment.sunIntensity = sunIntensity;
                break;
            }
        }

        const PlanetFrameInfo* primaryPlanet = nullptr;
        const PlanetId requestedPlanet = activePlanetOverride != InvalidPlanetId
            ? activePlanetOverride : scene->environment.primaryPlanetId;
        if (requestedPlanet != InvalidPlanetId) {
            const auto explicitPlanet = planetFrames.find(requestedPlanet);
            if (explicitPlanet != planetFrames.end()) primaryPlanet = &explicitPlanet->second;
        }
        if (!primaryPlanet && activePlanetOverride != InvalidPlanetId &&
            scene->environment.primaryPlanetId != InvalidPlanetId) {
            const auto scenePlanet = planetFrames.find(scene->environment.primaryPlanetId);
            if (scenePlanet != planetFrames.end()) primaryPlanet = &scenePlanet->second;
        }
        if (!primaryPlanet) {
            double primaryPlanetDistanceSq = std::numeric_limits<double>::infinity();
            for (const auto& [id, info] : planetFrames) {
                (void)id;
                const glm::dvec3 offset = info.frame.origin - cameraWorldPos;
                const double distanceSq = glm::dot(offset, offset);
                if (distanceSq < primaryPlanetDistanceSq) {
                    primaryPlanetDistanceSq = distanceSq;
                    primaryPlanet = &info;
                }
            }
        }
        AtmosphericCloudFrame cloudFrame = MakePlanarCloudFrame(cameraWorldPos);
        if (primaryPlanet && MakePlanetCloudFrame(primaryPlanet->frame, cameraWorldPos,
                primaryPlanet->baseRadius, cloudFrame)) {
            // cloudFrame.planet is set by MakePlanetCloudFrame.
            if (proceduralClouds && primaryPlanet->materialEntity) {
                if (const auto* planet = primaryPlanet->materialEntity->GetComponent<Voxel::VoxelPlanetComponent>()) {
                    const double scale = std::max({std::abs(primaryPlanet->frame.scale.x),
                        std::abs(primaryPlanet->frame.scale.y), std::abs(primaryPlanet->frame.scale.z)});
                    const double baseWorldRadius = std::max(0.0, static_cast<double>(primaryPlanet->baseRadius)) * scale;
                    // Smooth the floor over a local cloud-cell footprint so a single peak
                    // beneath the camera does not step the whole deck abruptly.
                    constexpr double footprintMeters = 640.0;
                    double floorSum = 0.0;
                    int floorSamples = 0;
                    for (int gy = -1; gy <= 1; ++gy) {
                        for (int gx = -1; gx <= 1; ++gx) {
                            SurfaceQuery query;
                            query.position = cameraWorldPos +
                                cloudFrame.tangent * (static_cast<double>(gx) * footprintMeters) +
                                cloudFrame.bitangent * (static_cast<double>(gy) * footprintMeters);
                            query.up = glm::vec3(cloudFrame.up);
                            SurfaceSample surface;
                            if (!SamplePlanetSurface(planet->settings, primaryPlanet->frame, query, surface)) continue;
                            floorSum += glm::length(glm::dvec3(surface.position) - primaryPlanet->frame.origin) -
                                baseWorldRadius;
                            ++floorSamples;
                        }
                    }
                    if (floorSamples > 0) cloudFrame.floorAltitude = floorSum / static_cast<double>(floorSamples);
                }
            }
        }

        glm::vec3 zenith = scene->environment.skyColor;
        glm::vec3 horizon = scene->environment.groundColor;
        glm::vec4 fog = scene->environment.fogColor;
        float twilight = 0.0f;
        float daylight = -1.0f;
        if (scene->environment.skyType == SkyType::Procedural && scene->environment.enableTimeOfDay) {
            const float hourAngle = glm::radians((scene->environment.timeOfDayHours - 12.0f) * 15.0f);
            const float noonAxis = std::cos(hourAngle);
            // The sun sets toward local -Y. The noon axis is tilted so it clears the local zenith.
            const glm::vec3 toSunLocal(0.436f * noonAxis, -std::sin(hourAngle), 0.9f * noonAxis);
            const glm::vec3 normalizedToSunLocal = glm::normalize(toSunLocal);
            glm::vec3 toSun = normalizedToSunLocal;
            if (primaryPlanet) {
                const glm::dquat orientation = glm::normalize(primaryPlanet->frame.orientation);
                toSun = glm::normalize(glm::mat3_cast(orientation) * normalizedToSunLocal);
            }
            sunDirection = -toSun;
            const float elevation = normalizedToSunLocal.z;
            daylight = glm::smoothstep(-0.19f, 0.18f, elevation);
            twilight = 1.0f - glm::smoothstep(0.02f, 0.43f, std::abs(elevation));
            sunColor = glm::mix(sunColor, glm::vec3(1.0f, 0.43f, 0.17f), twilight);
            sunIntensity *= glm::smoothstep(0.0f, 0.22f, elevation);
            zenith = glm::mix(glm::vec3(0.009f, 0.013f, 0.043f), zenith, daylight);
            zenith = glm::mix(zenith, glm::vec3(0.17f, 0.095f, 0.22f), twilight);
            horizon = glm::mix(glm::vec3(0.026f, 0.021f, 0.058f), horizon, daylight);
            horizon = glm::mix(horizon, glm::vec3(0.72f, 0.24f, 0.085f), twilight);
            const auto fogTint = glm::mix(glm::vec3(0.023f, 0.022f, 0.048f), glm::vec3(fog), daylight);
            fog = glm::vec4(glm::mix(fogTint, glm::vec3(0.37f, 0.15f, 0.125f), twilight * 0.88f), fog.w);
        }

        float sunShadowRadius = 1.0f;
        if (proceduralClouds) {
            const auto cloud = environment.skyCloudType;
            if (cloud == SkyCloudType::Overcast || cloud == SkyCloudType::Storm) {
                const bool storm = cloud == SkyCloudType::Storm;
                // A dense cloud deck scatters sunlight, reducing the contrast of directional shadows.
                sunIntensity *= glm::mix(1.0f, storm ? 0.20f : 0.45f, cloudDeckAmount);
                zenith *= glm::mix(1.0f, storm ? 0.48f : 0.77f, cloudDeckAmount);
                horizon *= glm::mix(1.0f, storm ? 0.55f : 0.82f, cloudDeckAmount);
                sunShadowRadius = glm::mix(1.0f, storm ? 2.5f : 1.8f, cloudDeckAmount);
            }
        }

        // UPDATE GLOBAL UNIFORMS (GUB)
        globalData.viewProj = vp;
        globalData.view = view;
        globalData.proj = proj;
        globalData.cameraPos = glm::vec4(glm::vec3(camera.Position), 1.0f);
        GroveResidentStorage::SplitCameraOrigin(camera.Position,
            globalData.groveCameraOriginHigh, globalData.groveCameraOriginLow);
        globalData.sunDirection = glm::vec4(sunDirection, sunIntensity);
        globalData.sunColor = glm::vec4(sunColor, 1.0f);
        globalData.params = glm::vec4(
            scene->environment.ambientIntensity,
            static_cast<float>(scene->environment.skyType), 
            static_cast<float>(targets.extent.width),
            static_cast<float>(targets.extent.height)
        );

        globalData.fogColor = fog;
        if (!scene->environment.enableFog) globalData.fogColor.w = 0.0f;
        globalData.fogParams   = scene->environment.fogParams;
        static const auto s_foliageStartClock = std::chrono::steady_clock::now();
        const float elapsedSec = simulationTimeOverride >= 0.0
            ? static_cast<float>(simulationTimeOverride)
            : std::chrono::duration<float>(std::chrono::steady_clock::now() - s_foliageStartClock).count();
        globalData.skyColor    = glm::vec4(zenith, elapsedSec);
        globalData.groundColor = glm::vec4(horizon, sunShadowRadius);
        const auto& groveWind = scene->vegetation.settings.wind;
        glm::vec2 groveWindDirection = groveWind.direction;
        if (!std::isfinite(groveWindDirection.x) || !std::isfinite(groveWindDirection.y) ||
            glm::length(groveWindDirection) < 1e-6f) {
            groveWindDirection = {1.0f, 0.0f};
        } else {
            groveWindDirection = glm::normalize(groveWindDirection);
        }
        globalData.groveWind = glm::vec4(groveWindDirection, groveWind.strength, groveWind.gustStrength);
        globalData.groveWindParams = glm::vec4(groveWind.frequency, groveWind.flutterFrequency,
            groveWind.flutterAmplitude, groveWind.enabled ? 1.0f : 0.0f);
        globalData.pointLightParams = glm::vec4(static_cast<float>(pointLightCount), 0.0f, 0.0f, 0.0f);
        globalData.areaLightParams = glm::vec4(static_cast<float>(areaLightCount),
            static_cast<float>(SHADOW_CASCADES), shadowSettings.rectangleEdgeBlend, 0.0f);
        globalData.ambientProbeParams = glm::vec4(static_cast<float>(ambientProbeCount), static_cast<float>(shelterCount),
            rainIntensity, useSSR ? 1.0f : 0.0f);
        globalData.lightingDiagnostics = glm::uvec4(static_cast<uint32_t>(debugView), 0, 0, 0);

        const size_t clearCount = std::min(scene->environment.fogClearSources.size(),
            std::size(globalData.fogClearSources));
        globalData.fogOfWarParams = glm::vec4(
            static_cast<float>(clearCount),
            scene->environment.fogOfWarCenter.x,
            scene->environment.fogOfWarCenter.y,
            scene->environment.enableFog ? scene->environment.fogOfWarRadius : 0.0f
        );
        for (size_t i = 0; i < clearCount; ++i) {
            const auto& source = scene->environment.fogClearSources[i];
            globalData.fogClearSources[i] = glm::vec4(source.position, source.radius);
        }

        glm::vec3 shadowUp(0.0f, 0.0f, 1.0f);
        if (primaryPlanet) shadowUp = glm::vec3(primaryPlanet->frame.WorldUpAt(cameraWorldPos));
        calculateCascades(camera, aspectRatio, globalData, shadowUp);

        // Camera-relative frustum shared by foliage, clouds and planet chunks (reversed Z).
        const bool hasFoliage = !scene->foliageBatches.empty() && !frameResources.foliageStorageBuffersMapped.empty();
        const bool hasPlanetChunks = !planetStagedChunks.empty();
        std::array<glm::vec4, 6> frustumPlanes{};
        if (proceduralClouds || hasFoliage || hasPlanetChunks) {
            glm::vec4 row0(vp[0][0], vp[1][0], vp[2][0], vp[3][0]);
            glm::vec4 row1(vp[0][1], vp[1][1], vp[2][1], vp[3][1]);
            glm::vec4 row2(vp[0][2], vp[1][2], vp[2][2], vp[3][2]);
            glm::vec4 row3(vp[0][3], vp[1][3], vp[2][3], vp[3][3]);
            frustumPlanes = {
                row3 + row0, // Left
                row3 - row0, // Right
                row3 + row1, // Bottom
                row3 - row1, // Top
                row2,        // Far (reversed-Z: z_clip >= 0)
                row3 - row2  // Near (reversed-Z: w_clip - z_clip >= 0)
            };
            for (auto& plane : frustumPlanes) {
                const float len = glm::length(glm::vec3(plane));
                if (len > 1e-6f) plane /= len;
            }
        }

        if (hasPlanetChunks) {
            for (const PlanetChunkStaged& chunk : planetStagedChunks) {
                if (!PlanetChunkSphereInFrustum(frustumPlanes, chunk.renderCenter, chunk.renderRadius)) {
                    ++planetStats.frustumCulled;
                    continue;
                }
                if (!PlanetChunkVisibleAboveHorizon(cameraWorldPos, chunk.planetCenter, chunk.planetRadius,
                        chunk.worldCenter, static_cast<double>(chunk.renderRadius))) {
                    ++planetStats.horizonCulled;
                    continue;
                }
                planetVisibleChunks.push_back(chunk);
            }
            planetStats.visibleChunks = static_cast<uint32_t>(planetVisibleChunks.size());
        }
        if (!planetVisibleChunks.empty()) {
            size_t vertexCount = 0;
            size_t indexCount = 0;
            for (const auto& chunk : planetVisibleChunks) {
                vertexCount += chunk.entry->localVertices.size();
                indexCount += chunk.entry->indices.size();
            }
            if (vertexCount > std::numeric_limits<uint32_t>::max() ||
                indexCount > std::numeric_limits<uint32_t>::max())
                throw std::runtime_error("Planet batch exceeds the Vulkan 32-bit index range");

            // This frame slot's previous submission has completed. Grow its mapped
            // buffers rather than truncating an atomically selected cover.
            const auto reserve = [&](VulkanBuffer& buffer, void*& mapped, VkDeviceSize& capacity,
                                     VkDeviceSize required, VkBufferUsageFlags usage) {
                if (required <= capacity) return;
                const VkDeviceSize next = std::max(required, capacity + capacity / 2);
                VulkanBuffer replacement(allocator, next, usage,
                    VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
                void* replacementMapped = nullptr;
                if (vmaMapMemory(allocator, replacement.allocation, &replacementMapped) != VK_SUCCESS)
                    throw std::runtime_error("Failed to map grown planet batch buffer");
                buffer = std::move(replacement);
                mapped = replacementMapped;
                capacity = next;
            };
            reserve(frameResources.planetBatchVertexBuffers[currentFrame],
                frameResources.planetBatchVertexBuffersMapped[currentFrame],
                frameResources.planetBatchVertexCapacities[currentFrame],
                sizeof(Vertex) * vertexCount, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
            reserve(frameResources.planetBatchIndexBuffers[currentFrame],
                frameResources.planetBatchIndexBuffersMapped[currentFrame],
                frameResources.planetBatchIndexCapacities[currentFrame],
                sizeof(uint32_t) * indexCount, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
            auto* batchVertices = static_cast<Vertex*>(
                frameResources.planetBatchVertexBuffersMapped[currentFrame]);
            auto* batchIndices = static_cast<uint32_t*>(
                frameResources.planetBatchIndexBuffersMapped[currentFrame]);
            std::map<uint32_t, std::vector<const PlanetChunkStaged*>> byPlanet;
            for (const PlanetChunkStaged& chunk : planetVisibleChunks)
                byPlanet[chunk.dataSlot].push_back(&chunk);
            uint32_t vertexUsed = 0;
            uint32_t indexUsed = 0;
            for (const auto& [dataSlot, chunks] : byPlanet) {
                PlanetChunkBatch batch;
                batch.dataSlot = dataSlot;
                batch.indexFirst = indexUsed;
                for (const PlanetChunkStaged* staged : chunks) {
                    const PlanetChunkRenderEntry& entry = *staged->entry;
                    planetRecordedChunkKeys.push_back(entry.key);
                    const uint32_t baseVertex = vertexUsed;
                    const glm::vec3 origin(entry.localCenter);
                    for (const Vertex& source : entry.localVertices) {
                        Vertex vertex = source;
                        vertex.chunkOrigin = origin;
                        batchVertices[vertexUsed++] = vertex;
                    }
                    for (const uint32_t index : entry.indices)
                        batchIndices[indexUsed++] = baseVertex + index;
                    batch.indexCount += static_cast<uint32_t>(entry.indices.size());
                    ++batch.chunkCount;
                }
                planetChunkBatches.push_back(batch);
            }
            if (vertexUsed > 0 &&
                vmaFlushAllocation(allocator,
                    frameResources.planetBatchVertexBuffers[currentFrame].allocation, 0,
                    VkDeviceSize(vertexUsed) * sizeof(Vertex)) != VK_SUCCESS)
                throw std::runtime_error("Failed to flush planet chunk batch vertices");
            if (indexUsed > 0 &&
                vmaFlushAllocation(allocator,
                    frameResources.planetBatchIndexBuffers[currentFrame].allocation, 0,
                    VkDeviceSize(indexUsed) * sizeof(uint32_t)) != VK_SUCCESS)
                throw std::runtime_error("Failed to flush planet chunk batch indices");
            for (const PlanetChunkBatch& batch : planetChunkBatches) {
                planetStats.batchedChunks += batch.chunkCount;
                ++planetStats.batchDraws;
            }
        }

        const auto bindPlanetChunkBatchGeometry = [&] {
            const VkBuffer vertexBuffer = frameResources.planetBatchVertexBuffers[currentFrame].handle;
            constexpr VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(commandBuffers[currentFrame], 0, 1, &vertexBuffer, &offset);
            vkCmdBindIndexBuffer(commandBuffers[currentFrame],
                frameResources.planetBatchIndexBuffers[currentFrame].handle, 0, VK_INDEX_TYPE_UINT32);
        };
        const auto drawPlanetChunkBatch = [&](const PlanetChunkBatch& batch) {
            const PushConsts push{batch.dataSlot};
            vkCmdPushConstants(commandBuffers[currentFrame], pipelineLayout,
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
            vkCmdDrawIndexed(commandBuffers[currentFrame], batch.indexCount, 1, batch.indexFirst, 0, 0);
        };

        globalData.cloudUp = glm::vec4(glm::vec3(cloudFrame.up), cloudFrame.planet ? 2.0f : 0.0f);
        globalData.cloudTangent = glm::vec4(glm::vec3(cloudFrame.tangent), 0.0f);
        globalData.cloudBitangent = glm::vec4(glm::vec3(cloudFrame.bitangent), 0.0f);
        const uint32_t cloudCount = cloudField.Update(proceduralClouds, environment.skyCloudType,
            environment.skyCloudSpeed, cloudControls, elapsedSec, cloudFrame, camera.Front, frustumPlanes);
        const uint32_t layerMask = cloudField.LightingMask();
        const auto& heights = AtmosphericCloudField::lightingLayerHeights;
        const double cloudAltitudeShift = CloudAltitudeShift(cloudFrame, cloudControls);
        const double cloudHeightOrigin = cloudFrame.cameraChart.z - cloudAltitudeShift;
        globalData.cloudAtlas = glm::vec4(
            float(heights[0] - cloudHeightOrigin), float(heights[1] - cloudHeightOrigin), float(heights[2] - cloudHeightOrigin),
            static_cast<float>(layerMask));
        constexpr double cloudCellMeters = 960.0; // Noise in cloud_overcast.glsl repeats after 8 X and 32 Y units.
        const auto& wind = cloudField.WindMeters();
        globalData.cloudAtmosphere = glm::vec4(
            static_cast<float>(std::fmod(wind.x / cloudCellMeters, 8.0)),
            proceduralClouds ? static_cast<float>(environment.skyCloudType) : -1.0f, twilight, daylight);
        globalData.cloudDeck = glm::vec4(static_cast<float>(std::fmod(wind.y / cloudCellMeters, 32.0)),
            cloudControls.size, cloudDeckAmount, static_cast<float>((heights[0] + cloudAltitudeShift) / heights[0]));
        {
            std::vector<std::pair<double, const PlanetFrameInfo*>> atmospherePlanets;
            atmospherePlanets.reserve(planetFrames.size());
            for (const auto& [id, info] : planetFrames) {
                (void)id;
                if (info.atmosphereCeiling <= 0.0f) continue;
                const double maxScale = std::max({std::abs(info.frame.scale.x),
                    std::abs(info.frame.scale.y), std::abs(info.frame.scale.z)});
                if (maxScale <= 1e-6) continue;
                const double outerRadius = static_cast<double>(info.radius) * info.atmosphereCeiling * maxScale;
                const double innerRadius = std::max(0.0, static_cast<double>(info.baseRadius) +
                    static_cast<double>(info.atmosphereFloor)) * maxScale;
                if (!(outerRadius > innerRadius)) continue;
                const glm::dvec3 center = info.frame.origin - cameraWorldPos;
                atmospherePlanets.push_back({glm::length(center), &info});
            }
            std::sort(atmospherePlanets.begin(), atmospherePlanets.end(),
                [](const auto& a, const auto& b) {
                    if (a.first != b.first) return a.first < b.first;
                    return a.second < b.second;
                });
            const uint32_t atmosphereCount = static_cast<uint32_t>(
                std::min<std::size_t>(atmospherePlanets.size(), GlobalUniforms::maxAtmospherePlanets));
            for (uint32_t i = 0; i < atmosphereCount; ++i) {
                const PlanetFrameInfo& info = *atmospherePlanets[i].second;
                const double maxScale = std::max({std::abs(info.frame.scale.x),
                    std::abs(info.frame.scale.y), std::abs(info.frame.scale.z)});
                const double outerRadius = static_cast<double>(info.radius) * info.atmosphereCeiling * maxScale;
                const double innerRadius = std::max(0.0, static_cast<double>(info.baseRadius) +
                    static_cast<double>(info.atmosphereFloor)) * maxScale;
                const glm::dvec3 center = info.frame.origin - cameraWorldPos;
                globalData.planetAtmosphereCenter[i] = glm::vec4(glm::vec3(center), static_cast<float>(outerRadius));
                globalData.planetAtmosphereParams[i] = glm::vec4(static_cast<float>(innerRadius),
                    info.atmosphereIntensity, info.atmosphereMie, 0.0f);
                globalData.planetAtmosphereRayleigh[i] = glm::vec4(info.atmosphereRayleigh, 0.0f);
            }
            globalData.skyStarMap = glm::vec4(
                environment.skyType == SkyType::Procedural && environment.enableStarMap ? 1.0f : 0.0f,
                std::clamp(environment.starMapIntensity, 0.0f, 5.0f),
                static_cast<float>(atmosphereCount), 0.0f);
        }
        memcpy(frameResources.globalUniformBuffersMapped[currentFrame], &globalData, sizeof(GlobalUniforms));
        if (vmaFlushAllocation(allocator, frameResources.globalUniformBuffers[currentFrame].allocation, 0, sizeof(GlobalUniforms)) != VK_SUCCESS)
            throw std::runtime_error("Failed to flush scene uniforms");

        // The atlas projects the cloud field in XY. Camera rotation and altitude
        // affect the view and ray origin, not the stored coverage or radiance.
        const CloudAtlasKey atlasKey{glm::dvec2(cloudFrame.cameraChart), wind, environment.skyCloudType,
            {cloudControls.coverage, cloudControls.opacity, cloudControls.size},
            globalData.sunDirection, glm::vec3(globalData.sunColor), {twilight, daylight},
            glm::vec3(cloudFrame.up), glm::vec3(cloudFrame.tangent), glm::vec3(cloudFrame.bitangent)};
        const bool refreshAtlas = layerMask != 0 && (!cachedCloudAtlas || !(*cachedCloudAtlas == atlasKey));
        const uint32_t lightingCount = refreshAtlas ? cloudField.LightingCount() : 0;
        if (cloudCount > 0 || lightingCount > 0) {
            const auto visibleBytes = cloudCount * sizeof(AtmosphericCloudSprite);
            const auto lightingBytes = lightingCount * sizeof(AtmosphericCloudSprite);
            auto* mapped = static_cast<char*>(frameResources.cloudSpriteBuffersMapped[currentFrame]);
            const auto& buffer = frameResources.cloudSpriteBuffers[currentFrame];
            if (visibleBytes > 0) memcpy(mapped, cloudField.Data(), visibleBytes);
            if (lightingBytes > 0) memcpy(mapped + visibleBytes, cloudField.LightingData(), lightingBytes);
            if (vmaFlushAllocation(allocator, buffer.allocation, 0, visibleBytes + lightingBytes) != VK_SUCCESS)
                throw std::runtime_error("Failed to flush cloud sprite data");
            if (lightingCount > 0) {
                recordCloudLightingAtlas(commandBuffers[currentFrame], sceneDescriptorSet,
                    buffer.handle, visibleBytes, lightingCount, layerMask);
                cachedCloudAtlas = atlasKey;
            }
        }

        struct GroveBatchKey {
            uint32_t species = 0;
            uint32_t variant = 0;
            uint32_t lod = 0;
            bool operator<(const GroveBatchKey& other) const {
                if (species != other.species) return species < other.species;
                if (variant != other.variant) return variant < other.variant;
                return lod < other.lod;
            }
        };
        struct GroveBatchPlan {
            GroveBatchKey key;
            uint32_t visibleFirst = 0;
            uint32_t visibleCount = 0;
            uint32_t shadowFirst = 0;
            uint32_t shadowCount = 0;
            uint32_t visibleOutputFirst = 0;
            uint32_t shadowOutputFirst = 0;
            uint32_t visibleSelectionFirst = 0;
            uint32_t shadowSelectionFirst = 0;
            bool visibleResident = false;
            bool shadowResident = false;
            float visibleRadius = 0.0f;
            float shadowRadius = 0.0f;
            uint32_t visibleGpuParam = UINT32_MAX;
            uint32_t shadowGpuParam = UINT32_MAX;
        };
        struct GroveImpostorPlan {
            uint32_t species = 0;
            uint32_t materialIndex = 0;
            uint32_t first = 0;
            uint32_t count = 0;
        };
        std::vector<GroveBatchPlan> groveDrawPlans;
        std::vector<GroveImpostorPlan> groveImpostorDrawPlans;
        std::vector<uint32_t> groveMaterialBase;
        std::vector<GroveSpeciesGPU*> groveSpeciesGPU;
        bool groveGpuCulling = false;
        bool groveGpuCullFallback = false;
        bool groveResidentFallback = (scene->vegetation.settings.gpuResident.enabled && !groveResidentRequested) ||
            (groveResidentRequested && (!groveResident.Ready() || groveResident.Capacity() == 0));
        bool allowGroveResident = false;
        uint32_t groveNextCommand = 0;
        VkDrawIndexedIndirectCommand* groveIndirectMapped = nullptr;
        groveStats.enabled = scene->vegetation.settings.enabled && !scene->vegetation.SpeciesList().empty();
        if (groveStats.enabled) {
            const auto& vegetation = scene->vegetation;
            const auto& speciesList = vegetation.SpeciesList();
            groveSpeciesGPU.assign(speciesList.size(), nullptr);
            for (std::size_t i = 0; i < speciesList.size(); ++i) {
                const auto& species = speciesList[i];
                std::string key = species.path + "#" + std::to_string(species.contentHash);
                if (species.impostor) {
                    key += "#impostor:" + species.impostorMetadataPath + ":" +
                        std::to_string(species.impostor->atlasHash);
                }
                const auto found = groveSpeciesCache.find(key);
                if (found != groveSpeciesCache.end()) groveSpeciesGPU[i] = &found->second;
            }
            groveMaterialBase.assign(speciesList.size(), std::numeric_limits<uint32_t>::max());

            const glm::dmat4 cameraShift = glm::translate(glm::dmat4(1.0), -cameraWorldPos);
            Grove::SelectionView view;
            view.cameraPosition = cameraWorldPos;
            view.frustum = Grove::Frustum::FromViewProjection(glm::dmat4(vp) * cameraShift);
            for (uint32_t i = 0; i < SHADOW_CASCADES; ++i) {
                view.shadowFrusta[i] = Grove::Frustum::FromViewProjection(
                    glm::dmat4(globalData.lightSpaceMatrices[i]) * cameraShift);
            }
            view.shadowFrustumCount = SHADOW_CASCADES;

            Grove::CullSettings cull = vegetation.settings.cull;
            cull.maxVisibleInstances = std::min<uint32_t>(cull.maxVisibleInstances, MAX_GROVE_INSTANCES);
            cull.maxShadowInstances = std::min<uint32_t>(cull.maxShadowInstances, MAX_GROVE_INSTANCES);
            cull.shadowDistance = std::min(cull.shadowDistance, static_cast<double>(config.shadowDistance));
            const auto groveSelectionStart = std::chrono::steady_clock::now();

            struct GroveGpuDrivenPlacementInfo {
                uint32_t placementIndex = 0;
                uint32_t species = 0;
                uint32_t variant = 0;
                uint32_t slot = UINT32_MAX;
                GroveResidentMetadataInput metadata;
            };
            struct GroveGpuDrivenGroup {
                uint32_t species = 0;
                uint32_t variant = 0;
                uint32_t lodCount = 0;
                uint32_t count = 0;
                bool castShadows = false;
            };
            std::vector<GroveGpuDrivenPlacementInfo> gpuDrivenPlacements;
            std::map<std::pair<uint32_t, uint32_t>, GroveGpuDrivenGroup> gpuDrivenGroups;
            bool gpuDrivenActive = false;
            bool gpuDrivenFallback = false;
            uint32_t gpuDrivenBatchCount = 0;
            uint32_t gpuDrivenRegionBudgetDrops = 0;
            const bool gpuDrivenRequested = groveResidentRequested &&
                vegetation.settings.gpuResident.gpuDrivenSelection;
            if (gpuDrivenRequested) {
                bool eligible = vegetation.settings.enabled && vegetation.settings.cull.gpuCulling &&
                    vegetation.settings.impostorDistance <= 0.0 &&
                    groveCullPipeline != VK_NULL_HANDLE && groveCullPipelineLayout != VK_NULL_HANDLE &&
                    !frameResources.groveIndirectBuffersMapped.empty() &&
                    !frameResources.groveCulledInstanceBuffersMapped.empty() &&
                    groveResident.Ready() && groveResident.Capacity() > 0;
                std::string prepError;
                if (eligible && !vegetation.PrepareSelectionData(&prepError)) eligible = false;
                int materialUse = entityCount;
                for (const auto* gpu : groveSpeciesGPU) {
                    if (!gpu) continue;
                    materialUse += static_cast<int>(gpu->materials.size());
                }
                if (materialUse > static_cast<int>(MAX_ENTITIES)) eligible = false;
                const auto& placements = groveTerrainPlacements.placements;
                const auto& renderOverrides = groveTerrainPlacements.overrides;
                if (eligible && renderOverrides.size() != placements.size()) eligible = false;
                const uint32_t residentRegionLimit =
                    vegetation.settings.gpuResident.maxResidentInstancesPerRegion;
                std::vector<bool> regionRejected(placements.size(), false);
                if (eligible && !placements.empty() && residentRegionLimit > 0) {
                    std::map<uint64_t, std::vector<std::pair<double, uint32_t>>> byRegion;
                    for (std::size_t i = 0; i < placements.size(); ++i) {
                        if (!renderOverrides[i].drawable) continue;
                        const auto& placement = placements[i];
                        if (placement.regionId == 0) continue;
                        const std::size_t speciesIndex = vegetation.FindSpeciesIndex(placement.species);
                        if (speciesIndex >= speciesList.size()) continue;
                        const auto* gpu = groveSpeciesGPU[speciesIndex];
                        if (!gpu || placement.variant >= gpu->variants.size()) continue;
                        if (gpu->variants[placement.variant].lods.empty()) continue;
                        const glm::dvec3 center = (renderOverrides[i].bounds.min + renderOverrides[i].bounds.max) * 0.5;
                        byRegion[placement.regionId].push_back(
                            {glm::length(center - cameraWorldPos), static_cast<uint32_t>(i)});
                    }
                    for (auto& [region, entries] : byRegion) {
                        (void)region;
                        if (entries.size() <= residentRegionLimit) continue;
                        std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
                            if (a.first != b.first) return a.first < b.first;
                            return a.second < b.second;
                        });
                        for (std::size_t i = residentRegionLimit; i < entries.size(); ++i) {
                            regionRejected[entries[i].second] = true;
                            ++gpuDrivenRegionBudgetDrops;
                        }
                    }
                }
                if (eligible && !placements.empty()) {
                    for (std::size_t i = 0; i < placements.size(); ++i) {
                        if (regionRejected[i] || !renderOverrides[i].drawable) continue;
                        const auto& placement = placements[i];
                        const std::size_t speciesIndex = vegetation.FindSpeciesIndex(placement.species);
                        if (speciesIndex >= speciesList.size()) continue;
                        const auto* gpu = groveSpeciesGPU[speciesIndex];
                        if (!gpu || placement.variant >= gpu->variants.size()) continue;
                        const uint32_t lodCount = static_cast<uint32_t>(gpu->variants[placement.variant].lods.size());
                        if (lodCount == 0) continue;
                        GroveGpuDrivenPlacementInfo info;
                        info.placementIndex = static_cast<uint32_t>(i);
                        info.species = static_cast<uint32_t>(speciesIndex);
                        info.variant = placement.variant;
                        info.metadata.bounds = renderOverrides[i].bounds;
                        info.metadata.species = info.species;
                        info.metadata.variant = info.variant;
                        info.metadata.lodCount = lodCount;
                        const bool castShadows = cull.castShadows && speciesList[speciesIndex].prepared.castShadows;
                        info.metadata.flags = castShadows ? GroveResidentMetadataCastShadows : 0u;
                        if (speciesList[speciesIndex].impostor.has_value())
                            info.metadata.flags |= GroveResidentMetadataHasImpostor;
                        gpuDrivenPlacements.push_back(info);
                        auto& group = gpuDrivenGroups[{info.species, info.variant}];
                        group.species = info.species;
                        group.variant = info.variant;
                        group.lodCount = lodCount;
                        group.castShadows = castShadows;
                        ++group.count;
                    }
                    if (gpuDrivenPlacements.empty()) {
                        eligible = false;
                    } else {
                        if (gpuDrivenPlacements.size() > cull.maxVisibleInstances ||
                            (cull.castShadows && gpuDrivenPlacements.size() > cull.maxShadowInstances))
                            eligible = false;
                        if (gpuDrivenPlacements.size() > groveResident.Capacity())
                            eligible = false;
                        uint64_t requiredCommandEstimate = 0;
                        for (const auto& [key, group] : gpuDrivenGroups) {
                            (void)key;
                            const auto* gpu = groveSpeciesGPU[group.species];
                            const uint32_t copies = group.castShadows ? 2u : 1u;
                            gpuDrivenBatchCount += group.lodCount * copies;
                            if (gpu) {
                                for (uint32_t lod = 0; lod < group.lodCount; ++lod) {
                                    const uint64_t draws = gpu->variants[group.variant].lods[lod].draws.size();
                                    requiredCommandEstimate += draws;
                                    if (group.castShadows)
                                        requiredCommandEstimate += draws * size_t(SHADOW_CASCADES + areaShadowCount);
                                }
                            }
                        }
                        if (gpuDrivenBatchCount > GroveResidentStorage::MaxGpuBatchParams ||
                            requiredCommandEstimate > MAX_GROVE_INDIRECT_COMMANDS)
                            eligible = false;
                    }
                } else if (eligible) {
                    eligible = false; // nothing to classify; leave the normal empty path
                }
                if (eligible) {
                    const uint32_t stagedStart = groveResident.StagedRecordCount();
                    bool allResident = true;
                    for (auto& info : gpuDrivenPlacements) {
                        const auto& placement = placements[info.placementIndex];
                        const auto* gpu = groveSpeciesGPU[info.species];
                        if (!gpu || !groveResident.Acquire(currentFrame, info.placementIndex, placement,
                                gpu->windStiffness, info.metadata, info.slot)) {
                            allResident = false;
                            break;
                        }
                    }
                    if (!allResident) {
                        groveResident.RollbackAcquisitions(stagedStart);
                        eligible = false;
                    }
                }
                if (eligible) {
                    gpuDrivenActive = true;
                } else if (!placements.empty()) {
                    gpuDrivenFallback = true;
                }
            }

            Grove::Selection selection;
            if (!gpuDrivenActive) {
                if (groveTerrainPlacements.overrides.size() == vegetation.Placements().size()) {
                    selection = vegetation.Select(view, cull, &groveCullState,
                        groveTerrainPlacements.overrides);
                } else {
                    selection = vegetation.Select(view, cull, &groveCullState);
                }
            }
            groveStats.lastSelectionMs =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - groveSelectionStart).count();
            groveStats.enabled = true;
            groveStats.speciesCount = static_cast<uint32_t>(speciesList.size());
            groveStats.gpuDrivenSelection = gpuDrivenActive;
            groveStats.gpuDrivenFallback = gpuDrivenFallback;
            groveStats.gpuDrivenCandidates = gpuDrivenActive ?
                static_cast<uint32_t>(gpuDrivenPlacements.size()) : 0;
            groveStats.gpuDrivenBatches = gpuDrivenActive ? gpuDrivenBatchCount : 0;
            if (gpuDrivenActive) {
                groveStats.culling.placements = static_cast<uint32_t>(groveTerrainPlacements.placements.size());
                groveStats.culling.candidates = static_cast<uint32_t>(gpuDrivenPlacements.size());
                groveStats.culling.regionBudgetDroppedResident = gpuDrivenRegionBudgetDrops;
            } else {
                groveStats.culling = selection.stats;
            }
            groveStats.windEnabled = vegetation.settings.wind.enabled;
            groveStats.visibleCrossfade = selection.stats.visibleCrossfade;
            groveStats.shadowCrossfade = selection.stats.shadowCrossfade;
            const auto grovePrepStart = std::chrono::steady_clock::now();

            if (gpuDrivenActive || !selection.visible.empty() || !selection.shadow.empty()) {
                for (std::size_t i = 0; i < groveSpeciesGPU.size(); ++i) {
                    auto* gpu = groveSpeciesGPU[i];
                    if (!gpu) continue;
                    if (entityCount + static_cast<int>(gpu->materials.size()) > static_cast<int>(MAX_ENTITIES)) {
                        groveStats.materialOverflow = true;
                        continue;
                    }
                    groveMaterialBase[i] = static_cast<uint32_t>(entityCount);
                    for (const auto& material : gpu->materials) gpuData[entityCount++] = material.data;
                    groveStats.materialCount += static_cast<uint32_t>(gpu->materials.size());
                }

                std::vector<std::vector<uint32_t>> impostorPlacements(speciesList.size());
                for (const auto& ref : selection.visible) {
                    if (!ref.impostor || ref.species >= groveSpeciesGPU.size()) continue;
                    const auto* gpu = groveSpeciesGPU[ref.species];
                    if (!gpu || !gpu->impostor || !gpu->impostorSupported) continue;
                    impostorPlacements[ref.species].push_back(ref.placement);
                }
                std::vector<uint32_t> impostorMaterialBase(speciesList.size(), std::numeric_limits<uint32_t>::max());
                for (std::size_t i = 0; i < impostorPlacements.size(); ++i) {
                    if (impostorPlacements[i].empty()) continue;
                    auto* gpu = groveSpeciesGPU[i];
                    if (!gpu || entityCount >= static_cast<int>(MAX_ENTITIES)) {
                        groveStats.materialOverflow = true;
                        continue;
                    }
                    impostorMaterialBase[i] = static_cast<uint32_t>(entityCount);
                    gpuData[entityCount++] = gpu->impostorMaterial;
                    ++groveStats.materialCount;
                }

                const auto placementPlanet = [&](const Grove::Placement& placement) {
                    GroveResidentPlanetInfo planet;
                    if (placement.planetId != 0) {
                        const auto planetIt = planetFrames.find(placement.planetId);
                        if (planetIt != planetFrames.end() && planetIt->second.baseRadius > 0.0f) {
                            planet.center = planetIt->second.frame.origin;
                            planet.radius = planetIt->second.baseRadius;
                        }
                    }
                    return planet;
                };
                const auto planetPayload = [&](const Grove::Placement& placement) {
                    const GroveResidentPlanetInfo planet = placementPlanet(placement);
                    if (planet.radius <= 0.0f) return glm::vec4(0.0f);
                    return glm::vec4(glm::vec3(planet.center - cameraWorldPos), planet.radius);
                };
                uint32_t visibleCursor = 0;
                uint32_t shadowCursor = 0;
                uint32_t visibleSelectionCursor = 0;
                uint32_t shadowSelectionCursor = 0;
                if (gpuDrivenActive) {
                    allowGroveResident = true;
                    auto* batchParams = groveResident.BatchParamsMapped(currentFrame);
                    if (!batchParams) throw std::runtime_error("Missing Grove GPU-driven batch parameter buffer");
                    uint32_t paramCursor = 0;
                    const float threshold0 = cull.lodDistances.empty() ? 0.0f : static_cast<float>(cull.lodDistances[0]);
                    const float threshold1 = cull.lodDistances.size() > 1
                        ? static_cast<float>(cull.lodDistances[1])
                        : (cull.lodDistances.empty() ? 0.0f : static_cast<float>(cull.lodDistances.back()));
                    const float threshold2 = cull.lodDistances.empty()
                        ? 0.0f : static_cast<float>(cull.lodDistances.back());
                    for (const auto& [key, group] : gpuDrivenGroups) {
                        (void)key;
                        const auto* gpu = groveSpeciesGPU[group.species];
                        if (!gpu || group.lodCount == 0) continue;
                        for (uint32_t lod = 0; lod < group.lodCount; ++lod) {
                            if (paramCursor + 1 > GroveResidentStorage::MaxGpuBatchParams) break;
                            GroveBatchPlan plan{};
                            plan.key = {group.species, group.variant, lod};
                            GroveGpuBatchParams visibleParams;
                            visibleParams.lodDistances = glm::vec4(threshold0, threshold1, threshold2,
                                static_cast<float>(std::max(0.0, cull.crossfadeMeters)));
                            visibleParams.distances = glm::vec4(
                                static_cast<float>(std::max(0.0, cull.maxDistance)),
                                static_cast<float>(cull.screenSpaceReferenceHeight), 0.0f, 0.0f);
                            visibleParams.species = group.species;
                            visibleParams.variant = group.variant;
                            visibleParams.lod = lod;
                            visibleParams.flags = cull.screenSpaceLod ? 1u : 0u;
                            batchParams[paramCursor] = visibleParams;
                            plan.visibleGpuParam = paramCursor++;
                            plan.visibleOutputFirst = 0;
                            plan.visibleCount = group.count;
                            plan.visibleResident = true;
                            if (group.castShadows) {
                                if (paramCursor + 1 > GroveResidentStorage::MaxGpuBatchParams) break;
                                GroveGpuBatchParams shadowParams = visibleParams;
                                shadowParams.distances.x = static_cast<float>(std::max(0.0, cull.shadowDistance));
                                batchParams[paramCursor] = shadowParams;
                                plan.shadowGpuParam = paramCursor++;
                                plan.shadowOutputFirst = 0;
                                plan.shadowCount = group.count;
                                plan.shadowResident = true;
                            }
                            if (plan.visibleCount == 0 && plan.shadowCount == 0) continue;
                            groveDrawPlans.push_back(plan);
                        }
                    }
                    groveResident.MarkBatchParamsFlush(currentFrame, paramCursor);
                    groveStats.uploadedGpuBatchParamsBytes =
                        paramCursor * static_cast<uint32_t>(sizeof(GroveGpuBatchParams));
                } else {
                struct GroveInstanceUpload {
                    uint32_t placement = 0;
                    float fade = 1.0f; // positive = normal dither, negative = complementary phase
                    float radius = 0.0f;
                    float stiffness = 1.0f;
                };
                struct GroveBatchData {
                    std::vector<GroveInstanceUpload> visible;
                    std::vector<GroveInstanceUpload> shadow;
                };
                std::map<GroveBatchKey, GroveBatchData> batches;
                const auto addRefs = [&](const std::vector<Grove::InstanceRef>& refs, bool shadow) {
                    for (const auto& ref : refs) {
                        if (ref.impostor || ref.species >= groveSpeciesGPU.size()) continue;
                        const auto* gpu = groveSpeciesGPU[ref.species];
                        if (!gpu || groveMaterialBase[ref.species] == std::numeric_limits<uint32_t>::max() ||
                            ref.variant >= gpu->variants.size() ||
                            ref.lod >= gpu->variants[ref.variant].lods.size()) continue;
                        const auto add = [&](uint32_t lod, float fade) {
                            if (fade == 0.0f || lod >= gpu->variants[ref.variant].lods.size()) return;
                            auto& batch = batches[{ref.species, ref.variant, lod}];
                            const float radius = gpu->variants[ref.variant].lods[lod].boundsRadius;
                            const float stiffness = gpu->windStiffness;
                            if (shadow) batch.shadow.push_back({ref.placement, fade, radius, stiffness});
                            else batch.visible.push_back({ref.placement, fade, radius, stiffness});
                        };
                        const bool crossfade = ref.lodBlend > 0.0f && ref.lodNext != ref.lod &&
                            ref.lodNext < gpu->variants[ref.variant].lods.size();
                        if (crossfade) {
                            const float blend = std::clamp(ref.lodBlend, 0.0f, 1.0f);
                            if (blend < 1.0f) add(ref.lod, 1.0f - blend);
                            if (blend > 0.0f) add(ref.lodNext, -blend);
                        } else {
                            add(ref.lod, 1.0f);
                        }
                    }
                };
                addRefs(selection.visible, false);
                addRefs(selection.shadow, true);
                uint64_t requiredCommandEstimate = 0;
                for (const auto& [key, batch] : batches) {
                    if (batch.visible.empty() && batch.shadow.empty()) continue;
                    if (key.species >= groveSpeciesGPU.size()) continue;
                    const auto* gpu = groveSpeciesGPU[key.species];
                    if (!gpu || key.variant >= gpu->variants.size() ||
                        key.lod >= gpu->variants[key.variant].lods.size()) continue;
                    const uint64_t draws = gpu->variants[key.variant].lods[key.lod].draws.size();
                    if (!batch.visible.empty()) requiredCommandEstimate += draws;
                    if (!batch.shadow.empty()) requiredCommandEstimate += draws * size_t(SHADOW_CASCADES + areaShadowCount);
                }
                allowGroveResident = groveResidentRequested && groveResident.Ready() &&
                    groveResident.Capacity() > 0 && groveCullPipeline != VK_NULL_HANDLE &&
                    groveCullPipelineLayout != VK_NULL_HANDLE &&
                    !frameResources.groveIndirectBuffersMapped.empty() &&
                    !frameResources.groveCulledInstanceBuffersMapped.empty() &&
                    requiredCommandEstimate <= MAX_GROVE_INDIRECT_COMMANDS;
                if (groveResidentRequested && !allowGroveResident) groveResidentFallback = true;

                auto* visibleGPU = static_cast<GroveGPUInstance*>(
                    frameResources.groveInstanceBuffersMapped[currentFrame]);
                auto* shadowGPU = static_cast<GroveGPUInstance*>(
                    frameResources.groveShadowInstanceBuffersMapped[currentFrame]);
                uint32_t visibleOutputCursor = 0;
                uint32_t shadowOutputCursor = 0;
                const auto& placements = groveTerrainPlacements.placements;
                const auto placementPhase = [](const Grove::Placement& placement) {
                    uint32_t hash = 2166136261u;
                    for (const unsigned char ch : placement.id) {
                        hash ^= ch;
                        hash *= 16777619u;
                    }
                    return placement.windPhase + (static_cast<float>(hash % 10000u) / 10000.0f) * 6.28318530718f;
                };
                const auto writeSpan = [&](const std::vector<GroveInstanceUpload>& uploads, bool shadow,
                                           GroveGPUInstance* legacyTarget, uint32_t& legacyCursor,
                                           uint32_t& selectionCursor, uint32_t& outputCursor,
                                           uint32_t& outLegacyFirst, uint32_t& outSelectionFirst,
                                           uint32_t& outOutputFirst, uint32_t& outCount,
                                           bool& outResident, float& outRadius) {
                    outLegacyFirst = 0;
                    outSelectionFirst = 0;
                    outOutputFirst = outputCursor;
                    outCount = 0;
                    outResident = false;
                    outRadius = 0.0f;
                    if (uploads.empty()) return;

                    std::vector<const GroveInstanceUpload*> valid;
                    valid.reserve(uploads.size());
                    for (const auto& upload : uploads) {
                        if (upload.placement < placements.size()) valid.push_back(&upload);
                    }
                    if (valid.empty()) return;
                    const uint32_t outputRoom = static_cast<uint32_t>(MAX_GROVE_INSTANCES) - outputCursor;
                    if (valid.size() > outputRoom) valid.resize(outputRoom);
                    if (valid.empty()) return;

                    auto computeRadius = [&]() {
                        float radius = 0.0f;
                        for (const auto* upload : valid) {
                            radius = std::max(radius, upload->radius * placements[upload->placement].scale);
                        }
                        outRadius = radius;
                    };

                    if (allowGroveResident &&
                        valid.size() <= static_cast<uint32_t>(MAX_GROVE_INSTANCES) - selectionCursor) {
                        std::vector<uint32_t> slots(valid.size(), UINT32_MAX);
                        const uint32_t stagedStart = groveResident.StagedRecordCount();
                        bool allResident = true;
                        for (size_t i = 0; i < valid.size(); ++i) {
                            const auto* upload = valid[i];
                            if (!groveResident.Acquire(currentFrame, upload->placement, placements[upload->placement],
                                                       upload->stiffness, slots[i],
                                                       placementPlanet(placements[upload->placement]))) {
                                allResident = false;
                                break;
                            }
                        }
                        if (allResident) {
                            auto* selection = groveResident.SelectionMapped(currentFrame);
                            if (selection) {
                                const uint32_t base = shadow
                                    ? static_cast<uint32_t>(MAX_GROVE_INSTANCES) + selectionCursor : selectionCursor;
                                for (size_t i = 0; i < valid.size(); ++i) {
                                    selection[base + i] = {slots[i], valid[i]->fade};
                                }
                                outLegacyFirst = 0;
                                outSelectionFirst = selectionCursor;
                                outOutputFirst = outputCursor;
                                outCount = static_cast<uint32_t>(valid.size());
                                outResident = true;
                                selectionCursor += outCount;
                                outputCursor += outCount;
                                computeRadius();
                                return;
                            }
                        }
                        groveResident.RollbackAcquisitions(stagedStart);
                    }

                    if (groveResidentRequested) groveResidentFallback = true;
                    if (!legacyTarget) return;
                    const uint32_t legacyRoom = static_cast<uint32_t>(MAX_GROVE_INSTANCES) - legacyCursor;
                    if (valid.size() > legacyRoom) valid.resize(legacyRoom);
                    if (valid.empty()) return;
                    outLegacyFirst = legacyCursor;
                    outOutputFirst = outputCursor;
                    for (const auto* upload : valid) {
                        const auto& placement = placements[upload->placement];
                        const glm::dmat4 local = Grove::PlacementModelMatrix(placement, cameraWorldPos);
                        glm::vec4 tint = placement.tint;
                        tint.a = upload->fade;
                        legacyTarget[legacyCursor++] = {glm::mat4(local), tint,
                            glm::vec4(placementPhase(placement), upload->stiffness, 0.0f, 0.0f),
                            planetPayload(placement)};
                    }
                    outCount = static_cast<uint32_t>(valid.size());
                    outputCursor += outCount;
                    computeRadius();
                };
                for (const auto& [key, batch] : batches) {
                    GroveBatchPlan plan{};
                    plan.key = key;
                    writeSpan(batch.visible, false, visibleGPU, visibleCursor, visibleSelectionCursor,
                        visibleOutputCursor, plan.visibleFirst, plan.visibleSelectionFirst,
                        plan.visibleOutputFirst, plan.visibleCount, plan.visibleResident, plan.visibleRadius);
                    writeSpan(batch.shadow, true, shadowGPU, shadowCursor, shadowSelectionCursor,
                        shadowOutputCursor, plan.shadowFirst, plan.shadowSelectionFirst,
                        plan.shadowOutputFirst, plan.shadowCount, plan.shadowResident, plan.shadowRadius);
                    if (plan.visibleCount == 0 && plan.shadowCount == 0) continue;
                    groveDrawPlans.push_back(plan);
                    groveStats.visibleInstances += plan.visibleCount;
                    groveStats.shadowInstances += plan.shadowCount;
                }
                }
                const VkDeviceSize visibleBytes = VkDeviceSize(visibleCursor) * sizeof(GroveGPUInstance);
                const VkDeviceSize shadowBytes = VkDeviceSize(shadowCursor) * sizeof(GroveGPUInstance);
                if (visibleBytes > 0 && vmaFlushAllocation(allocator,
                        frameResources.groveInstanceBuffers[currentFrame].allocation, 0, visibleBytes) != VK_SUCCESS)
                    throw std::runtime_error("Failed to flush Grove instance data");
                if (shadowBytes > 0 && vmaFlushAllocation(allocator,
                        frameResources.groveShadowInstanceBuffers[currentFrame].allocation, 0, shadowBytes) != VK_SUCCESS)
                    throw std::runtime_error("Failed to flush Grove shadow instance data");
                groveStats.uploadedVisibleBytes = static_cast<uint32_t>(visibleBytes);
                groveStats.uploadedShadowBytes = static_cast<uint32_t>(shadowBytes);
                groveStats.uploadedSelectionBytes = static_cast<uint32_t>(
                    (VkDeviceSize(visibleSelectionCursor) + VkDeviceSize(shadowSelectionCursor)) *
                    sizeof(GroveResidentSelection));
                groveResident.MarkSelectionFlush(currentFrame, visibleSelectionCursor, shadowSelectionCursor);
                groveStats.lastPreparationMs = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - grovePrepStart).count();

                auto* impostorGPU = static_cast<GroveImpostorGPUInstance*>(
                    frameResources.groveImpostorInstanceBuffersMapped[currentFrame]);
                uint32_t impostorCursor = 0;
                const auto& resolvedPlacements = groveTerrainPlacements.placements;
                for (std::size_t i = 0; i < impostorPlacements.size(); ++i) {
                    if (impostorPlacements[i].empty() || impostorMaterialBase[i] == std::numeric_limits<uint32_t>::max()) continue;
                    auto* gpu = groveSpeciesGPU[i];
                    if (!gpu || !gpu->impostor || !impostorGPU) continue;
                    const auto& metadata = *gpu->impostor;
                    const uint32_t first = impostorCursor;
                    for (const uint32_t index : impostorPlacements[i]) {
                        if (index >= resolvedPlacements.size() || impostorCursor >= MAX_GROVE_INSTANCES) continue;
                        const auto& placement = resolvedPlacements[index];
                        const glm::dmat4 local = Grove::PlacementModelMatrix(placement, cameraWorldPos);
                        impostorGPU[impostorCursor++] = {
                            glm::mat4(local),
                            glm::vec4(static_cast<float>(metadata.columns), static_cast<float>(metadata.rows),
                                      static_cast<float>(metadata.azimuthCount), 0.0f),
                            glm::vec4(metadata.frameCenter, metadata.frameSize),
                            placement.tint,
                            planetPayload(placement)};
                    }
                    const uint32_t count = impostorCursor - first;
                    if (count > 0) {
                        groveImpostorDrawPlans.push_back({static_cast<uint32_t>(i), impostorMaterialBase[i], first, count});
                        groveStats.impostorInstances += count;
                    }
                }
                const VkDeviceSize impostorBytes = VkDeviceSize(impostorCursor) * sizeof(GroveImpostorGPUInstance);
                if (impostorBytes > 0 && vmaFlushAllocation(allocator,
                        frameResources.groveImpostorInstanceBuffers[currentFrame].allocation, 0, impostorBytes) != VK_SUCCESS)
                    throw std::runtime_error("Failed to flush Grove impostor instance data");
                groveStats.uploadedImpostorBytes = static_cast<uint32_t>(impostorBytes);
            }
        }

        uint32_t residentUploadBytes = 0;
        uint32_t residentUploadRanges = 0;
        groveStamp(0, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT);
        if (groveResident.Ready()) {
            if (!groveResident.RecordUploads(commandBuffers[currentFrame], currentFrame,
                                             residentUploadBytes, residentUploadRanges))
                throw std::runtime_error("Failed to record Grove resident instance uploads");
        }
        groveStamp(1, VK_PIPELINE_STAGE_2_TRANSFER_BIT);
        groveStats.uploadedResidentBytes = residentUploadBytes;
        groveStats.residentUploadRanges = residentUploadRanges;
        groveStats.gpuResident = groveResidentRequested && groveResident.Ready() && groveResident.Capacity() > 0;
        groveStats.gpuResidentFallback = groveResidentFallback;
        groveStats.residentInstances = groveResident.ActiveCount();
        groveStats.residentCapacity = groveResident.Capacity();
        groveStats.residentOverflow = groveResident.OverflowCount();
        groveStats.residentEvictions = groveResident.EvictionCount();
        groveStats.residentPendingRetirees = groveResident.PendingRetireCount();
        groveStats.residentBytes = groveResident.ResidentBytes();
        groveStats.residentBackingBytes = groveResident.BackingBytes();
        groveStats.residentStagingBytes = groveResident.StagingBytes();
        groveStats.residentSelectionBytes = groveResident.SelectionBytes();
        groveStats.residentMetadataBytes = groveResident.MetadataBytes() + groveResident.ActiveSlotBytes();
        groveStats.residentBatchParamBytes = groveResident.BatchParamBytes();

        const uint32_t groveShadowPassCount = SHADOW_CASCADES + areaShadowCount;
        if (!groveDrawPlans.empty() && scene->vegetation.settings.cull.gpuCulling) {
            uint64_t requiredCommands = 0;
            for (const auto& plan : groveDrawPlans) {
                if (plan.key.species >= groveSpeciesGPU.size()) continue;
                const auto* gpu = groveSpeciesGPU[plan.key.species];
                if (!gpu || plan.key.variant >= gpu->variants.size() ||
                    plan.key.lod >= gpu->variants[plan.key.variant].lods.size()) continue;
                const uint64_t draws = gpu->variants[plan.key.variant].lods[plan.key.lod].draws.size();
                if (plan.visibleCount != 0) requiredCommands += draws;
                if (plan.shadowCount != 0) requiredCommands += draws * groveShadowPassCount;
            }
            if (groveCullPipeline == VK_NULL_HANDLE || groveCullPipelineLayout == VK_NULL_HANDLE ||
                frameResources.groveIndirectBuffersMapped.empty() ||
                frameResources.groveCulledInstanceBuffersMapped.empty() ||
                requiredCommands > MAX_GROVE_INDIRECT_COMMANDS) {
                groveGpuCullFallback = true;
            } else {
                groveGpuCulling = true;
                groveIndirectMapped = static_cast<VkDrawIndexedIndirectCommand*>(
                    frameResources.groveIndirectBuffersMapped[currentFrame]);
            }
        }
        groveStats.gpuCulling = groveGpuCulling;
        groveStats.gpuCullFallback = groveGpuCullFallback;

        const auto groveCullReadBarrier = [&]() {
            if (!groveGpuCulling) return;
            VkBufferMemoryBarrier barriers[2]{};
            barriers[0].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            barriers[0].srcAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
            barriers[0].dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            barriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barriers[0].buffer = frameResources.groveCulledInstanceBuffers[currentFrame].handle;
            barriers[0].offset = 0;
            barriers[0].size = VK_WHOLE_SIZE;
            barriers[1].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            barriers[1].srcAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
            barriers[1].dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            barriers[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barriers[1].buffer = frameResources.groveIndirectBuffers[currentFrame].handle;
            barriers[1].offset = 0;
            barriers[1].size = VK_WHOLE_SIZE;
            vkCmdPipelineBarrier(commandBuffers[currentFrame],
                VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 2, barriers, 0, nullptr);
        };
        const auto groveCullBarrier = [&]() {
            if (!groveGpuCulling) return;
            VkBufferMemoryBarrier barriers[2]{};
            barriers[0].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            barriers[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            barriers[0].dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
            barriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barriers[0].buffer = frameResources.groveCulledInstanceBuffers[currentFrame].handle;
            barriers[0].offset = 0;
            barriers[0].size = VK_WHOLE_SIZE;
            barriers[1].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            barriers[1].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            barriers[1].dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
            barriers[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barriers[1].buffer = frameResources.groveIndirectBuffers[currentFrame].handle;
            barriers[1].offset = 0;
            barriers[1].size = VK_WHOLE_SIZE;
            vkCmdPipelineBarrier(commandBuffers[currentFrame], VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                0, 0, nullptr, 2, barriers, 0, nullptr);
        };
        const auto groveAllocateCommand = [&](uint32_t indexCount, bool dynamicShared) -> uint32_t {
            if (!groveGpuCulling || !groveIndirectMapped || groveNextCommand >= MAX_GROVE_INDIRECT_COMMANDS)
                return std::numeric_limits<uint32_t>::max();
            const uint32_t command = groveNextCommand++;
            groveIndirectMapped[command] = {
                indexCount, 0, 0, 0, dynamicShared ? std::numeric_limits<uint32_t>::max() : 0u};
            return command;
        };
        const auto groveResetSharedOutputCursor = [&]() {
            if (!groveGpuCulling || !groveStats.gpuDrivenSelection) return;
            const VkBuffer counterBuffer = frameResources.groveHiZCounterBuffers[currentFrame].handle;
            VkBufferMemoryBarrier pre{};
            pre.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            pre.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT |
                VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
            pre.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            pre.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            pre.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            pre.buffer = counterBuffer;
            pre.offset = sizeof(uint32_t);
            pre.size = sizeof(uint32_t);
            vkCmdPipelineBarrier(commandBuffers[currentFrame],
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
                    VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &pre, 0, nullptr);
            vkCmdFillBuffer(commandBuffers[currentFrame], counterBuffer,
                sizeof(uint32_t), sizeof(uint32_t), 0);
            VkBufferMemoryBarrier post{};
            post.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            post.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            post.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            post.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            post.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            post.buffer = counterBuffer;
            post.offset = sizeof(uint32_t);
            post.size = sizeof(uint32_t);
            vkCmdPipelineBarrier(commandBuffers[currentFrame], VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 1, &post, 0, nullptr);
        };
        const auto groveDynamicCullBarrier = [&]() {
            if (!groveGpuCulling) return;
            VkBufferMemoryBarrier barriers[3]{};
            for (VkBufferMemoryBarrier& barrier : barriers) {
                barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
                barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
                barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            }
            barriers[0].buffer = frameResources.groveIndirectBuffers[currentFrame].handle;
            barriers[0].offset = 0;
            barriers[0].size = VK_WHOLE_SIZE;
            barriers[1].buffer = frameResources.groveCulledInstanceBuffers[currentFrame].handle;
            barriers[1].offset = 0;
            barriers[1].size = VK_WHOLE_SIZE;
            barriers[2].buffer = frameResources.groveHiZCounterBuffers[currentFrame].handle;
            barriers[2].offset = sizeof(uint32_t);
            barriers[2].size = sizeof(uint32_t);
            vkCmdPipelineBarrier(commandBuffers[currentFrame], VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 3, barriers, 0, nullptr);
        };
        const auto groveCullCountBarrier = [&]() {
            if (!groveGpuCulling) return;
            VkBufferMemoryBarrier barrier{};
            barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.buffer = frameResources.groveIndirectBuffers[currentFrame].handle;
            barrier.offset = 0;
            barrier.size = VK_WHOLE_SIZE;
            vkCmdPipelineBarrier(commandBuffers[currentFrame], VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 1, &barrier, 0, nullptr);
        };
        bool groveHiZEnabledForCull = false;
        uint32_t groveHiZLevelsForCull = 0;
        const auto groveRecordCull = [&](uint32_t inputKind, uint32_t inputFirst, uint32_t inputCount,
                                         uint32_t outputFirst, uint32_t commandIndex, float radius,
                                         const std::array<glm::dvec4, 6>& planes, uint32_t outputCapacity) {
            if (!groveGpuCulling || !groveIndirectMapped || inputCount == 0 ||
                commandIndex >= MAX_GROVE_INDIRECT_COMMANDS) return;
            GroveCullPushConsts push{};
            for (std::size_t plane = 0; plane < planes.size(); ++plane) push.planes[plane] = glm::vec4(planes[plane]);
            push.inputOffset = inputFirst;
            push.inputCount = inputCount;
            push.outputOffset = outputFirst;
            push.commandIndex = commandIndex;
            push.indexCount = (groveHiZEnabledForCull && inputKind == 5u) ? groveHiZLevelsForCull : 0u;
            push.boundingRadius = radius;
            push.inputKind = inputKind;
            push.outputCapacity = outputCapacity;
            vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_COMPUTE, groveCullPipeline);
            vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_COMPUTE,
                groveCullPipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);
            vkCmdPushConstants(commandBuffers[currentFrame], groveCullPipelineLayout,
                VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(GroveCullPushConsts), &push);
            vkCmdDispatch(commandBuffers[currentFrame], (inputCount + 63u) / 64u, 1, 1);
            ++groveStats.gpuCullDispatches;
        };
        const auto groveRecordFinalize = [&](uint32_t canonicalCommand, uint32_t firstTargetCommand,
                                             uint32_t targetCount, uint32_t maxCount,
                                             bool dynamicShared) {
            if (!groveGpuCulling || !groveIndirectMapped || targetCount == 0 ||
                canonicalCommand >= MAX_GROVE_INDIRECT_COMMANDS ||
                firstTargetCommand + targetCount > MAX_GROVE_INDIRECT_COMMANDS) return;
            GroveCullPushConsts push{};
            push.inputOffset = canonicalCommand;
            push.inputCount = targetCount;
            push.outputOffset = firstTargetCommand;
            push.inputKind = dynamicShared ? 9u : 2u;
            push.outputCapacity = maxCount;
            vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_COMPUTE, groveCullPipeline);
            vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_COMPUTE,
                groveCullPipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);
            vkCmdPushConstants(commandBuffers[currentFrame], groveCullPipelineLayout,
                VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(GroveCullPushConsts), &push);
            vkCmdDispatch(commandBuffers[currentFrame], 1, 1, 1);
            ++groveStats.gpuCullFinalizeDispatches;
        };

        struct FoliageBatchDrawPlan {
            size_t batchIdx = 0;
            uint32_t shadowFirst = 0;
            uint32_t shadowCount = 0;
            uint32_t lod0First = 0;
            uint32_t lod0Count = 0;
            uint32_t lod1First = 0;
            uint32_t lod1Count = 0;
        };
        std::vector<FoliageBatchDrawPlan> foliageDrawPlans;
        if (hasFoliage) {
            auto* foliageGPU = static_cast<FoliageGPUInstance*>(
                frameResources.foliageStorageBuffersMapped[currentFrame]);
            uint32_t gpuWriteCursor = 0;
            foliageDrawPlans.reserve(scene->foliageBatches.size());

            for (size_t bIdx = 0; bIdx < scene->foliageBatches.size(); ++bIdx) {
                const auto& batch = scene->foliageBatches[bIdx];
                if (batch.instances.empty() || batch.parts.empty()) continue;

                bool hasLod1 = false;
                bool anyShadow = false;
                for (const auto& part : batch.parts) {
                    if (part.lod1MeshID >= 0 && static_cast<size_t>(part.lod1MeshID) < meshes.size()) hasLod1 = true;
                    if (part.castShadows) anyShadow = true;
                }

                m_foliageScratchShadow.clear();
                m_foliageScratchLOD0.clear();
                m_foliageScratchLOD1.clear();

                float maxDrawSq = batch.maxDrawDist * batch.maxDrawDist;
                float lodSwitchSq = batch.lodSwitchDist * batch.lodSwitchDist;
                float shadowMaxDist = config.shadowDistance + batch.boundingRadius;
                float shadowMaxSq = shadowMaxDist * shadowMaxDist;

                for (const auto& inst : batch.instances) {
                    glm::vec3 relPos = glm::vec3(glm::dvec3(inst.position) - cameraWorldPos);
                    float distSq = glm::dot(relPos, relPos);
                    float maxScale = std::max(inst.scale.x, std::max(inst.scale.y, inst.scale.z));
                    float radius = batch.boundingRadius * maxScale;

                    FoliageGPUInstance gpuInst{};
                    gpuInst.posAndYaw = glm::vec4(relPos, inst.yawRadians);
                    gpuInst.scaleAndPhase = glm::vec4(inst.scale, inst.windPhase);
                    gpuInst.tintAndParams = inst.tint;

                    if (anyShadow && distSq <= shadowMaxSq) {
                        m_foliageScratchShadow.push_back(gpuInst);
                    }

                    if (distSq <= maxDrawSq) {
                        bool inFrustum = true;
                        for (int p = 0; p < 6; ++p) {
                            if (glm::dot(glm::vec3(frustumPlanes[p]), relPos) + frustumPlanes[p].w < -radius) {
                                inFrustum = false;
                                break;
                            }
                        }
                        if (inFrustum) {
                            if (hasLod1 && distSq >= lodSwitchSq) {
                                m_foliageScratchLOD1.push_back(gpuInst);
                            } else {
                                m_foliageScratchLOD0.push_back(gpuInst);
                            }
                        }
                    }
                }

                FoliageBatchDrawPlan plan{};
                plan.batchIdx = bIdx;

                auto appendSpan = [&](const std::vector<FoliageGPUInstance>& src, uint32_t& outFirst, uint32_t& outCount) {
                    if (src.empty() || gpuWriteCursor >= MAX_FOLIAGE_INSTANCES) {
                        outFirst = 0;
                        outCount = 0;
                        return;
                    }
                    uint32_t avail = static_cast<uint32_t>(MAX_FOLIAGE_INSTANCES) - gpuWriteCursor;
                    uint32_t copyCount = std::min(avail, static_cast<uint32_t>(src.size()));
                    memcpy(foliageGPU + gpuWriteCursor, src.data(), copyCount * sizeof(FoliageGPUInstance));
                    outFirst = gpuWriteCursor;
                    outCount = copyCount;
                    gpuWriteCursor += copyCount;
                };

                appendSpan(m_foliageScratchShadow, plan.shadowFirst, plan.shadowCount);
                appendSpan(m_foliageScratchLOD0, plan.lod0First, plan.lod0Count);
                appendSpan(m_foliageScratchLOD1, plan.lod1First, plan.lod1Count);

                if (plan.shadowCount > 0 || plan.lod0Count > 0 || plan.lod1Count > 0) {
                    foliageDrawPlans.push_back(plan);
                }
            }
        }
        std::sort(transparentList.begin(), transparentList.end(), [](const auto& a, const auto& b) {
            if (a.first != b.first) return a.first > b.first;
            return a.second->index < b.second->index;
        });

        // =========================================================
        // PASS 0: DIRECTIONAL CASCADES AND OPTED-IN RECTANGULAR LIGHTS
        // =========================================================
        struct PendingCullFinalize {
            uint32_t canonicalCommand = 0;
            uint32_t firstTargetCommand = 0;
            uint32_t targetCount = 0;
            uint32_t maxCount = 0;
            bool dynamicShared = false;
        };
        const uint32_t shadowPassCount = SHADOW_CASCADES + areaShadowCount;
        const uint32_t groveColorTimingBase = 2u + MAX_GROVE_TIMESTAMP_SHADOW_PASSES * 5u;
        if (groveTiming) {
            groveTimingShadowPasses[currentFrame] =
                std::min<uint32_t>(shadowPassCount, MAX_GROVE_TIMESTAMP_SHADOW_PASSES);
        }
        for (uint32_t i = 0; i < shadowPassCount; i++) {
            const bool isArea = i >= SHADOW_CASCADES;
            const uint32_t shadowTimingBase = 2u + std::min<uint32_t>(i, MAX_GROVE_TIMESTAMP_SHADOW_PASSES - 1u) * 5u;
            groveStamp(shadowTimingBase + 0u, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT);
            const uint32_t tile = isArea ? i - SHADOW_CASCADES : 0;
            const auto& lightMatrix = isArea ? globalData.areaShadowMatrices[tile] : globalData.lightSpaceMatrices[i];
            const uint32_t dim = isArea ? shadowAtlasResolution / 2 : shadowAtlasResolution;
            const VkOffset2D origin{static_cast<int32_t>((tile % 2) * dim), static_cast<int32_t>(((tile / 2) % 2) * dim)};
            VkRenderPassBeginInfo shadowPassInfo{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            shadowPassInfo.renderPass = shadowRenderPass;
            shadowPassInfo.framebuffer = shadowFramebuffers[isArea ? SHADOW_CASCADES + tile / 4 : i];
            shadowPassInfo.renderArea = {origin, {dim, dim}};

            VkClearValue clearDepth;
            clearDepth.depthStencil = {0.0f};
            shadowPassInfo.clearValueCount = 1;
            shadowPassInfo.pClearValues = &clearDepth;

            std::vector<std::vector<uint32_t>> shadowCommands;
            if (groveGpuCulling && !groveDrawPlans.empty()) {
                groveCullReadBarrier();
                groveResetSharedOutputCursor();
                shadowCommands.resize(groveDrawPlans.size());
                const auto cullPlanes = Grove::Frustum::FromViewProjection(glm::dmat4(lightMatrix)).planes;
                bool anyDispatch = false;
                std::vector<PendingCullFinalize> pendingFinalizes;
                for (std::size_t planIndex = 0; planIndex < groveDrawPlans.size(); ++planIndex) {
                    const auto& plan = groveDrawPlans[planIndex];
                    if (plan.shadowCount == 0 || plan.key.species >= groveSpeciesGPU.size()) continue;
                    const auto* gpu = groveSpeciesGPU[plan.key.species];
                    const uint32_t materialBase = groveMaterialBase[plan.key.species];
                    if (!gpu || materialBase == std::numeric_limits<uint32_t>::max() ||
                        plan.key.variant >= gpu->variants.size() ||
                        plan.key.lod >= gpu->variants[plan.key.variant].lods.size()) continue;
                    const auto& draws = gpu->variants[plan.key.variant].lods[plan.key.lod].draws;
                    const bool gpuDriven = plan.shadowGpuParam != UINT32_MAX;
                    uint32_t firstCommand = std::numeric_limits<uint32_t>::max();
                    uint32_t drawCommands = 0;
                    for (const auto& draw : draws) {
                        if (draw.meshIndex >= gpu->meshes.size() || draw.materialIndex >= gpu->materials.size()) continue;
                        const auto& material = gpu->materials[draw.materialIndex];
                        if (!material.supported) continue;
                        const auto& mesh = gpu->meshes[draw.meshIndex];
                        if (mesh.vertexBuffer.handle == VK_NULL_HANDLE) continue;
                        const VkPipeline pipeline = material.masked
                            ? (isArea ? groveAreaShadowMaskPipeline : groveShadowMaskPipeline)
                            : (isArea ? groveAreaShadowPipeline : groveShadowPipeline);
                        if (pipeline == VK_NULL_HANDLE) continue;
                        const uint32_t command = groveAllocateCommand(mesh.indexCount, gpuDriven);
                        shadowCommands[planIndex].push_back(command);
                        if (command != std::numeric_limits<uint32_t>::max()) {
                            if (firstCommand == std::numeric_limits<uint32_t>::max()) firstCommand = command;
                            ++drawCommands;
                        }
                    }
                if (firstCommand != std::numeric_limits<uint32_t>::max() && drawCommands > 0) {
                    const uint32_t inputKind = gpuDriven ? 6u : (plan.shadowResident ? 4u : 1u);
                    const uint32_t inputOffset = gpuDriven ? plan.shadowGpuParam :
                        (plan.shadowResident ? plan.shadowSelectionFirst : plan.shadowFirst);
                    const uint32_t inputCount = gpuDriven ? groveResident.ActiveSlotCount() : plan.shadowCount;
                    const uint32_t outputCapacity = gpuDriven
                        ? static_cast<uint32_t>(MAX_GROVE_INSTANCES)
                        : static_cast<uint32_t>(MAX_GROVE_INSTANCES);
                    groveRecordCull(inputKind, inputOffset, inputCount, plan.shadowOutputFirst,
                        firstCommand, plan.shadowRadius, cullPlanes, outputCapacity);
                    if (gpuDriven) groveDynamicCullBarrier();
                        pendingFinalizes.push_back({firstCommand, firstCommand, drawCommands,
                            plan.shadowCount, gpuDriven});
                        anyDispatch = true;
                    }
                }
                groveStamp(shadowTimingBase + 1u, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
                if (!pendingFinalizes.empty()) {
                    groveCullCountBarrier();
                    for (const auto& pending : pendingFinalizes) {
                        groveRecordFinalize(pending.canonicalCommand, pending.firstTargetCommand,
                            pending.targetCount, pending.maxCount, pending.dynamicShared);
                    }
                }
                if (anyDispatch) groveCullBarrier();
            } else {
                groveStamp(shadowTimingBase + 1u, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
            }
            groveStamp(shadowTimingBase + 2u, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);

            vkCmdBeginRenderPass(commandBuffers[currentFrame], &shadowPassInfo, VK_SUBPASS_CONTENTS_INLINE);

            VkViewport viewport{static_cast<float>(origin.x), static_cast<float>(origin.y),
                static_cast<float>(dim), static_cast<float>(dim), 0.0f, 1.0f};
            vkCmdSetViewport(commandBuffers[currentFrame], 0, 1, &viewport);
            vkCmdSetScissor(commandBuffers[currentFrame], 0, 1, &shadowPassInfo.renderArea);

            const float constantBias = isArea ? 1.0f : scene->environment.shadowBiasConstant * 100.0f;
            const float slopeBias = isArea ? 1.0f : scene->environment.shadowBiasSlope;
            vkCmdSetDepthBias(commandBuffers[currentFrame], -constantBias, 0.0f, -slopeBias);

            vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS,
                shadowPipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);
            VkPipeline boundShadow = VK_NULL_HANDLE;
            const VkPipeline solidShadow = isArea ? areaShadowPipeline : shadowPipeline;
            const VkPipeline maskedShadow = isArea ? areaShadowMaskPipeline : shadowMaskPipeline;
            for (auto* ent : opaqueList) {
                MeshResource& mesh = meshes[ent->modelIndex];
                if (mesh.vertexBuffer.handle == VK_NULL_HANDLE) continue;
                using AlphaMode = CBaseEntity::AlphaMode;
                const bool cutout = ent->alphaMode == AlphaMode::Mask || ent->alphaMode == AlphaMode::DepthBlend;
                const auto pipeline = cutout ? maskedShadow : solidShadow;
                if (pipeline != boundShadow) {
                    vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                    boundShadow = pipeline;
                }

                VkBuffer vBuffers[] = { mesh.vertexBuffer.handle };
                VkDeviceSize offsets[] = {0};
                vkCmdBindVertexBuffers(commandBuffers[currentFrame], 0, 1, vBuffers, offsets);
                vkCmdBindIndexBuffer(commandBuffers[currentFrame], mesh.indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);

                ShadowPushConsts push{ lightMatrix, entityGPUIndices[ent] };
                vkCmdPushConstants(commandBuffers[currentFrame], shadowPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(ShadowPushConsts), &push);
                vkCmdDrawIndexed(commandBuffers[currentFrame], mesh.indexCount, 1, 0, 0, 0);
            }
            if (!planetChunkBatches.empty()) {
                if (solidShadow != boundShadow) {
                    vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, solidShadow);
                    boundShadow = solidShadow;
                }
                VkBuffer vBuffers[] = {frameResources.planetBatchVertexBuffers[currentFrame].handle};
                VkDeviceSize offsets[] = {0};
                vkCmdBindVertexBuffers(commandBuffers[currentFrame], 0, 1, vBuffers, offsets);
                vkCmdBindIndexBuffer(commandBuffers[currentFrame],
                    frameResources.planetBatchIndexBuffers[currentFrame].handle, 0, VK_INDEX_TYPE_UINT32);
                for (const PlanetChunkBatch& batch : planetChunkBatches) {
                    if (batch.indexCount == 0) continue;
                    ShadowPushConsts push{lightMatrix, batch.dataSlot};
                    vkCmdPushConstants(commandBuffers[currentFrame], shadowPipelineLayout,
                        VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(ShadowPushConsts), &push);
                    vkCmdDrawIndexed(commandBuffers[currentFrame], batch.indexCount, 1, batch.indexFirst, 0, 0);
                    ++planetStats.shadowDraws;
                }
            }

            groveStamp(shadowTimingBase + 3u, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT);
            if (!groveDrawPlans.empty()) {
                VkPipeline boundGroveShadow = VK_NULL_HANDLE;
                vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS,
                    shadowPipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);
                for (std::size_t planIndex = 0; planIndex < groveDrawPlans.size(); ++planIndex) {
                    const auto& plan = groveDrawPlans[planIndex];
                    if (plan.shadowCount == 0 || plan.key.species >= groveSpeciesGPU.size()) continue;
                    const auto* gpu = groveSpeciesGPU[plan.key.species];
                    const uint32_t materialBase = groveMaterialBase[plan.key.species];
                    if (!gpu || materialBase == std::numeric_limits<uint32_t>::max() ||
                        plan.key.variant >= gpu->variants.size() ||
                        plan.key.lod >= gpu->variants[plan.key.variant].lods.size()) continue;
                    const auto& draws = gpu->variants[plan.key.variant].lods[plan.key.lod].draws;
                    std::size_t drawCursor = 0;
                    for (const auto& draw : draws) {
                        if (draw.meshIndex >= gpu->meshes.size() || draw.materialIndex >= gpu->materials.size()) continue;
                        const auto& material = gpu->materials[draw.materialIndex];
                        if (!material.supported) continue;
                        const auto& mesh = gpu->meshes[draw.meshIndex];
                        if (mesh.vertexBuffer.handle == VK_NULL_HANDLE) continue;
                        const VkPipeline pipeline = material.masked
                            ? (isArea ? groveAreaShadowMaskPipeline : groveShadowMaskPipeline)
                            : (isArea ? groveAreaShadowPipeline : groveShadowPipeline);
                        if (pipeline == VK_NULL_HANDLE) continue;
                        if (pipeline != boundGroveShadow) {
                            vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                            boundGroveShadow = pipeline;
                        }
                        uint32_t command = std::numeric_limits<uint32_t>::max();
                        if (groveGpuCulling && planIndex < shadowCommands.size() && drawCursor < shadowCommands[planIndex].size())
                            command = shadowCommands[planIndex][drawCursor];
                        ++drawCursor;
                        const bool indirect = groveGpuCulling && command != std::numeric_limits<uint32_t>::max();
                        const bool dynamicShared = indirect && plan.shadowGpuParam != UINT32_MAX;
                        VkBuffer buffers[] = {mesh.vertexBuffer.handle,
                            indirect ? frameResources.groveCulledInstanceBuffers[currentFrame].handle
                                     : frameResources.groveShadowInstanceBuffers[currentFrame].handle};
                        VkDeviceSize offsets[] = {0, VkDeviceSize(indirect
                            ? (dynamicShared ? 0u : plan.shadowOutputFirst) : plan.shadowFirst) *
                            sizeof(GroveGPUInstance)};
                        vkCmdBindVertexBuffers(commandBuffers[currentFrame], 0, 2, buffers, offsets);
                        vkCmdBindIndexBuffer(commandBuffers[currentFrame], mesh.indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);
                        const ShadowPushConsts push{lightMatrix, materialBase + draw.materialIndex};
                        vkCmdPushConstants(commandBuffers[currentFrame], shadowPipelineLayout,
                            VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(ShadowPushConsts), &push);
                        if (indirect) {
                            vkCmdDrawIndexedIndirect(commandBuffers[currentFrame],
                                frameResources.groveIndirectBuffers[currentFrame].handle,
                                VkDeviceSize(command) * sizeof(VkDrawIndexedIndirectCommand), 1,
                                sizeof(VkDrawIndexedIndirectCommand));
                            ++groveStats.gpuCullDraws;
                        } else {
                            vkCmdDrawIndexed(commandBuffers[currentFrame], mesh.indexCount, plan.shadowCount, 0, 0, 0);
                        }
                        ++groveStats.shadowDraws;
                    }
                }
            }
            groveStamp(shadowTimingBase + 4u, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT);

            // 2. Draw instanced foliage (with wind + alpha cutout).
            const VkPipeline instancedShadow = isArea ? areaFoliageShadowPipeline : foliageShadowPipeline;
            if (!foliageDrawPlans.empty() && instancedShadow != VK_NULL_HANDLE) {
                vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, instancedShadow);
                vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, foliageShadowPipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);
                for (const auto& plan : foliageDrawPlans) {
                    if (plan.shadowCount == 0) continue;
                    const auto& batch = scene->foliageBatches[plan.batchIdx];
                    for (const auto& part : batch.parts) {
                        if (!part.castShadows) continue;
                        int meshID = (!isArea && i >= 2 && part.lod1MeshID >= 0) ? part.lod1MeshID : part.lod0MeshID;
                        if (meshID < 0 || static_cast<size_t>(meshID) >= meshes.size()) continue;
                        MeshResource& mesh = meshes[meshID];
                        if (mesh.vertexBuffer.handle == VK_NULL_HANDLE) continue;

                        VkBuffer vBuffers[] = { mesh.vertexBuffer.handle };
                        VkDeviceSize offsets[] = { 0 };
                        vkCmdBindVertexBuffers(commandBuffers[currentFrame], 0, 1, vBuffers, offsets);
                        vkCmdBindIndexBuffer(commandBuffers[currentFrame], mesh.indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);

                        FoliageShadowPushConsts fPush{};
                        fPush.lightSpaceMatrix = lightMatrix;
                        fPush.firstInstance = plan.shadowFirst;
                        fPush.texID = part.textureID;
                        fPush.alphaCutoff = part.alphaCutoff;
                        fPush.windStrength = batch.windStrength;
                        fPush.windFrequency = batch.windFrequency;
                        vkCmdPushConstants(commandBuffers[currentFrame], foliageShadowPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(FoliageShadowPushConsts), &fPush);
                        vkCmdDrawIndexed(commandBuffers[currentFrame], mesh.indexCount, plan.shadowCount, 0, 0, 0);
                    }
                }
            }

            vkCmdEndRenderPass(commandBuffers[currentFrame]);
        }

        const bool groveHiZRequested = scene->vegetation.settings.cull.hiZOcclusion;
        const bool useMSAAForHiZ = msaaSamples != VK_SAMPLE_COUNT_1_BIT;
        const bool groveHiZCapable =
            groveHiZPipeline != VK_NULL_HANDLE && groveHiZPipelineLayout != VK_NULL_HANDLE &&
            targets.hiZDepth.handle != VK_NULL_HANDLE && !targets.hiZDescriptorSets.empty() &&
            (!useMSAAForHiZ || depthMinResolveSupported);
        const bool groveHiZHasWork = !groveDrawPlans.empty();
        const bool groveHiZActive = groveHiZRequested && groveHiZCapable &&
            groveStats.gpuDrivenSelection && !lightingDebug && groveHiZHasWork;
        if (groveHiZRequested && groveHiZHasWork &&
            (!groveHiZCapable || !groveStats.gpuDrivenSelection || lightingDebug))
            groveStats.hiZOcclusionFallback = true;
        groveStats.hiZOcclusion = false;
        groveStats.hiZPyramidLevels = 0;
        groveStats.hiZBuildDispatches = 0;

        std::vector<std::vector<uint32_t>> groveColorCommands;
        const auto recordGroveColorCull = [&]() {
            groveStamp(groveColorTimingBase + 0u, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT);
            if (groveGpuCulling && !groveDrawPlans.empty()) {
                groveCullReadBarrier();
                groveResetSharedOutputCursor();
                groveColorCommands.resize(groveDrawPlans.size());
                const auto cullPlanes = Grove::Frustum::FromViewProjection(glm::dmat4(vp)).planes;
                bool anyDispatch = false;
                std::vector<PendingCullFinalize> pendingFinalizes;
                for (std::size_t planIndex = 0; planIndex < groveDrawPlans.size(); ++planIndex) {
                    const auto& plan = groveDrawPlans[planIndex];
                    if (plan.visibleCount == 0 || plan.key.species >= groveSpeciesGPU.size()) continue;
                    const auto* gpu = groveSpeciesGPU[plan.key.species];
                    const uint32_t materialBase = groveMaterialBase[plan.key.species];
                    if (!gpu || materialBase == std::numeric_limits<uint32_t>::max() ||
                        plan.key.variant >= gpu->variants.size() ||
                        plan.key.lod >= gpu->variants[plan.key.variant].lods.size()) continue;
                    const auto& draws = gpu->variants[plan.key.variant].lods[plan.key.lod].draws;
                    const bool gpuDriven = plan.visibleGpuParam != UINT32_MAX;
                    uint32_t firstCommand = std::numeric_limits<uint32_t>::max();
                    uint32_t drawCommands = 0;
                    for (const auto& draw : draws) {
                        if (draw.meshIndex >= gpu->meshes.size() || draw.materialIndex >= gpu->materials.size()) continue;
                        const auto& material = gpu->materials[draw.materialIndex];
                        if (!material.supported) continue;
                        const auto& mesh = gpu->meshes[draw.meshIndex];
                        if (mesh.vertexBuffer.handle == VK_NULL_HANDLE) continue;
                        const uint32_t command = groveAllocateCommand(mesh.indexCount, gpuDriven);
                        groveColorCommands[planIndex].push_back(command);
                        if (command != std::numeric_limits<uint32_t>::max()) {
                            if (firstCommand == std::numeric_limits<uint32_t>::max()) firstCommand = command;
                            ++drawCommands;
                        }
                    }
                    if (firstCommand != std::numeric_limits<uint32_t>::max() && drawCommands > 0) {
                        const uint32_t inputKind = gpuDriven ? 5u : (plan.visibleResident ? 3u : 0u);
                        const uint32_t inputOffset = gpuDriven ? plan.visibleGpuParam :
                            (plan.visibleResident ? plan.visibleSelectionFirst : plan.visibleFirst);
                        const uint32_t inputCount = gpuDriven ? groveResident.ActiveSlotCount() : plan.visibleCount;
                        const uint32_t outputCapacity = static_cast<uint32_t>(MAX_GROVE_INSTANCES);
                        groveRecordCull(inputKind, inputOffset, inputCount, plan.visibleOutputFirst,
                            firstCommand, plan.visibleRadius, cullPlanes, outputCapacity);
                        if (gpuDriven) groveDynamicCullBarrier();
                        pendingFinalizes.push_back({firstCommand, firstCommand, drawCommands,
                            plan.visibleCount, gpuDriven});
                        anyDispatch = true;
                    }
                }
                groveStamp(groveColorTimingBase + 1u, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
                if (!pendingFinalizes.empty()) {
                    groveCullCountBarrier();
                    for (const auto& pending : pendingFinalizes) {
                        groveRecordFinalize(pending.canonicalCommand, pending.firstTargetCommand,
                            pending.targetCount, pending.maxCount, pending.dynamicShared);
                    }
                }
                if (anyDispatch) groveCullBarrier();
            } else {
                groveStamp(groveColorTimingBase + 1u, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
            }
            groveStamp(groveColorTimingBase + 2u, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
        };
        if (!groveHiZActive) recordGroveColorCull();

        // =========================================================
        // PASS 1: OFFSCREEN SCENE (HDR), dynamically rendered
        // =========================================================
        beginViewportRendering(
            commandBuffers[currentFrame],
            targets,
            VK_ATTACHMENT_LOAD_OP_CLEAR,
            true,
            false,
            groveHiZActive);

            VkViewport viewport{0.0f, 0.0f, (float)targets.extent.width, (float)targets.extent.height, 0.0f, 1.0f};
            vkCmdSetViewport(commandBuffers[currentFrame], 0, 1, &viewport);
            VkRect2D scissor{{0, 0}, targets.extent};
            vkCmdSetScissor(commandBuffers[currentFrame], 0, 1, &scissor);
            groveStamp(groveColorTimingBase + 7u, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT);

            // -----------------------------------------------------------------
            // DRAW SKYBOX [WORLD SPACE]
            // -----------------------------------------------------------------
            const SkyboxPushConsts skyPush{glm::inverse(vp), globalData.cloudAtmosphere};
            // Diagnostic colors are written only by the opaque material shader.
            if (!lightingDebug) {
                vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, skyPipeline);
                vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);
                vkCmdPushConstants(commandBuffers[currentFrame], pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0, sizeof(skyPush), &skyPush);
                vkCmdDraw(commandBuffers[currentFrame], 3, 1, 0, 0);
            }

            auto drawEntity = [&](CBaseEntity* ent, bool materialPass = true) {
                const auto& mesh = meshes[ent->modelIndex];
                if (mesh.vertexBuffer.handle == VK_NULL_HANDLE) return;
                if (materialPass) {
                    const bool hasVolume = ent->alphaMode != CBaseEntity::AlphaMode::DepthBlend &&
                        ent->gltfOptics && ent->thickness > 0.0f;
                    const bool twoSided = ent->doubleSided && !hasVolume;
                    const bool mirrored = ent->scale.x * ent->scale.y * ent->scale.z < 0.0f;
                    vkCmdSetCullMode(commandBuffers[currentFrame], twoSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT);
                    vkCmdSetFrontFace(commandBuffers[currentFrame], mirrored ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE);
                }

                VkBuffer buffers[] = {mesh.vertexBuffer.handle};
                VkDeviceSize offsets[] = {0};
                vkCmdBindVertexBuffers(commandBuffers[currentFrame], 0, 1, buffers, offsets);
                vkCmdBindIndexBuffer(commandBuffers[currentFrame], mesh.indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);

                PushConsts push{entityGPUIndices[ent]};
                vkCmdPushConstants(commandBuffers[currentFrame], pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConsts), &push);
                vkCmdDrawIndexed(commandBuffers[currentFrame], mesh.indexCount, 1, 0, 0, 0);
            };

            VkPipeline boundProjectPipeline = VK_NULL_HANDLE;
            const auto drawProject = [&](const CBaseEntity& ent) {
                const auto& mesh = meshes[ent.modelIndex];
                if (mesh.vertexBuffer.handle == VK_NULL_HANDLE) return;
                const auto& binding = *ent.projectMaterial;
                auto& material = projectMaterials.at(binding.material);
                const auto pipeline = material.program->pipelines.at(msaaSamples);
                material.descriptorLastUsedSerial = drawSerial;
                material.program->lastUsedSerial = drawSerial;
                const auto cmd = commandBuffers[currentFrame];
                if (pipeline != boundProjectPipeline) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                    boundProjectPipeline = pipeline;
                }
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, projectMaterialLayout,
                    0, 1, &material.descriptorSet, 0, nullptr);
                const bool mirrored = ent.scale.x * ent.scale.y * ent.scale.z < 0.0f;
                vkCmdSetFrontFace(cmd, mirrored ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE);
                constexpr VkDeviceSize offset = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &mesh.vertexBuffer.handle, &offset);
                vkCmdBindIndexBuffer(cmd, mesh.indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);
                glm::mat4 model = glm::mat4_cast(ent.Rotation());
                for (int i = 0; i < 3; ++i) model[i] *= ent.scale[i];
                model[3] = glm::vec4(glm::vec3(ent.origin - cameraWorldPos), 1.0f);
                const ProjectDrawPush push{vp * model, binding.parameters};
                vkCmdPushConstants(cmd, projectMaterialLayout, PROJECT_DRAW_STAGES, 0, sizeof(push), &push);
                vkCmdDrawIndexed(cmd, mesh.indexCount, 1, 0, 0, 0);
            };

            // Custom opaque shaders write color/depth first. Stock materials
            // behind them must not populate the auxiliary PBR attachments.
            for (const auto* ent : projectOpaqueDraws) drawProject(*ent);

            // -----------------------------------------------------------------
            // 1. DRAW OPAQUE & VOXEL TERRAIN
            // -----------------------------------------------------------------
            vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, opaquePipeline);
            vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);

            for (auto* ent : opaqueList) drawEntity(ent);
            if (!planetChunkBatches.empty()) {
                vkCmdSetCullMode(commandBuffers[currentFrame], VK_CULL_MODE_BACK_BIT);
                vkCmdSetFrontFace(commandBuffers[currentFrame], VK_FRONT_FACE_COUNTER_CLOCKWISE);
                vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, opaquePipeline);
                vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS,
                    pipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);
                bindPlanetChunkBatchGeometry();
                for (const PlanetChunkBatch& batch : planetChunkBatches) {
                    drawPlanetChunkBatch(batch);
                    ++planetStats.drawCalls;
                    planetStats.submittedTriangles += batch.indexCount / 3;
                }
            }
            groveStamp(groveColorTimingBase + 8u, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT);
            if (groveHiZActive) {
                const VkCommandBuffer hizCmd = commandBuffers[currentFrame];
                endViewportRendering(hizCmd, targets, true, false);
                // endViewportRendering exposes depth to fragment/overlay sampling.
                // Add the compute read dependency before pyramid construction.
                transitionSceneImage(
                    hizCmd, targets.sceneDepth.handle, VK_IMAGE_ASPECT_DEPTH_BIT,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                    DEPTH_TEST_STAGES | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
                uint32_t previousWidth = targets.extent.width;
                uint32_t previousHeight = targets.extent.height;
                for (uint32_t level = 0; level < targets.hiZMipLevels; ++level) {
                    const uint32_t sourceWidth = level == 0 ? targets.extent.width : previousWidth;
                    const uint32_t sourceHeight = level == 0 ? targets.extent.height : previousHeight;
                    const uint32_t destWidth = level == 0 ? sourceWidth : std::max(1u, previousWidth / 2u);
                    const uint32_t destHeight = level == 0 ? sourceHeight : std::max(1u, previousHeight / 2u);
                    const int32_t push[4] = {static_cast<int32_t>(sourceWidth), static_cast<int32_t>(sourceHeight),
                        static_cast<int32_t>(destWidth), static_cast<int32_t>(destHeight)};
                    vkCmdBindPipeline(hizCmd, VK_PIPELINE_BIND_POINT_COMPUTE, groveHiZPipeline);
                    vkCmdBindDescriptorSets(hizCmd, VK_PIPELINE_BIND_POINT_COMPUTE, groveHiZPipelineLayout,
                        0, 1, &targets.hiZDescriptorSets[level], 0, nullptr);
                    vkCmdPushConstants(hizCmd, groveHiZPipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT,
                        0, sizeof(push), push);
                    vkCmdDispatch(hizCmd, (destWidth + 7u) / 8u, (destHeight + 7u) / 8u, 1u);
                    transitionSceneImage(hizCmd, targets.hiZDepth.handle, VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT,
                        level, 1);
                    previousWidth = destWidth;
                    previousHeight = destHeight;
                    ++groveStats.hiZBuildDispatches;
                }
                transitionSceneImage(hizCmd, targets.hiZDepth.handle, VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT,
                    0, targets.hiZMipLevels);
                groveStamp(groveColorTimingBase + 9u, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
                groveHiZEnabledForCull = true;
                groveHiZLevelsForCull = targets.hiZMipLevels;
                recordGroveColorCull();
                groveHiZEnabledForCull = false;
                beginViewportRendering(hizCmd, targets, VK_ATTACHMENT_LOAD_OP_LOAD, true, false, true);
                vkCmdSetViewport(hizCmd, 0, 1, &viewport);
                vkCmdSetScissor(hizCmd, 0, 1, &scissor);
                groveStats.hiZOcclusion = true;
                groveStats.hiZPyramidLevels = targets.hiZMipLevels;
            } else {
                groveStamp(groveColorTimingBase + 9u, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT);
            }
            groveStamp(groveColorTimingBase + 3u, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT);

            if (!lightingDebug && !groveDrawPlans.empty() && grovePipeline != VK_NULL_HANDLE) {
                VkPipeline boundGrove = VK_NULL_HANDLE;
                for (std::size_t planIndex = 0; planIndex < groveDrawPlans.size(); ++planIndex) {
                    const auto& plan = groveDrawPlans[planIndex];
                    if (plan.visibleCount == 0 || plan.key.species >= groveSpeciesGPU.size()) continue;
                    const auto* gpu = groveSpeciesGPU[plan.key.species];
                    const uint32_t materialBase = groveMaterialBase[plan.key.species];
                    if (!gpu || materialBase == std::numeric_limits<uint32_t>::max() ||
                        plan.key.variant >= gpu->variants.size() ||
                        plan.key.lod >= gpu->variants[plan.key.variant].lods.size()) continue;
                    const auto& draws = gpu->variants[plan.key.variant].lods[plan.key.lod].draws;
                    std::size_t drawCursor = 0;
                    for (const auto& draw : draws) {
                        if (draw.meshIndex >= gpu->meshes.size() || draw.materialIndex >= gpu->materials.size()) continue;
                        const auto& material = gpu->materials[draw.materialIndex];
                        if (!material.supported) continue;
                        const auto& mesh = gpu->meshes[draw.meshIndex];
                        if (mesh.vertexBuffer.handle == VK_NULL_HANDLE) continue;
                        if (grovePipeline != boundGrove) {
                            vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, grovePipeline);
                            vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                pipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);
                            boundGrove = grovePipeline;
                        }
                        vkCmdSetCullMode(commandBuffers[currentFrame],
                            material.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT);
                        vkCmdSetFrontFace(commandBuffers[currentFrame], VK_FRONT_FACE_COUNTER_CLOCKWISE);
                        uint32_t command = std::numeric_limits<uint32_t>::max();
                        if (groveGpuCulling && planIndex < groveColorCommands.size() &&
                            drawCursor < groveColorCommands[planIndex].size())
                            command = groveColorCommands[planIndex][drawCursor];
                        ++drawCursor;
                        const bool indirect = groveGpuCulling && command != std::numeric_limits<uint32_t>::max();
                        const bool dynamicShared = indirect && plan.visibleGpuParam != UINT32_MAX;
                        VkBuffer buffers[] = {mesh.vertexBuffer.handle,
                            indirect ? frameResources.groveCulledInstanceBuffers[currentFrame].handle
                                     : frameResources.groveInstanceBuffers[currentFrame].handle};
                        VkDeviceSize offsets[] = {0, VkDeviceSize(indirect
                            ? (dynamicShared ? 0u : plan.visibleOutputFirst) : plan.visibleFirst) *
                            sizeof(GroveGPUInstance)};
                        vkCmdBindVertexBuffers(commandBuffers[currentFrame], 0, 2, buffers, offsets);
                        vkCmdBindIndexBuffer(commandBuffers[currentFrame], mesh.indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);
                        const PushConsts push{materialBase + draw.materialIndex};
                        vkCmdPushConstants(commandBuffers[currentFrame], pipelineLayout,
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConsts), &push);
                        if (indirect) {
                            vkCmdDrawIndexedIndirect(commandBuffers[currentFrame],
                                frameResources.groveIndirectBuffers[currentFrame].handle,
                                VkDeviceSize(command) * sizeof(VkDrawIndexedIndirectCommand), 1,
                                sizeof(VkDrawIndexedIndirectCommand));
                            ++groveStats.gpuCullDraws;
                        } else {
                            vkCmdDrawIndexed(commandBuffers[currentFrame], mesh.indexCount, plan.visibleCount, 0, 0, 0);
                        }
                        ++groveStats.visibleDraws;
                    }
                }
            }
            groveStamp(groveColorTimingBase + 4u, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT);
            groveStamp(groveColorTimingBase + 5u, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT);

            if (!lightingDebug && !groveImpostorDrawPlans.empty() && groveImpostorPipeline != VK_NULL_HANDLE) {
                VkPipeline boundImpostor = VK_NULL_HANDLE;
                for (const auto& plan : groveImpostorDrawPlans) {
                    if (plan.count == 0 || plan.species >= groveSpeciesGPU.size()) continue;
                    const auto* gpu = groveSpeciesGPU[plan.species];
                    if (!gpu || !gpu->impostor) continue;
                    if (groveImpostorPipeline != boundImpostor) {
                        vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, groveImpostorPipeline);
                        vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);
                        boundImpostor = groveImpostorPipeline;
                    }
                    VkBuffer buffer = frameResources.groveImpostorInstanceBuffers[currentFrame].handle;
                    const VkDeviceSize offset = VkDeviceSize(plan.first) * sizeof(GroveImpostorGPUInstance);
                    vkCmdBindVertexBuffers(commandBuffers[currentFrame], 0, 1, &buffer, &offset);
                    const PushConsts push{plan.materialIndex};
                    vkCmdPushConstants(commandBuffers[currentFrame], pipelineLayout,
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConsts), &push);
                    vkCmdDraw(commandBuffers[currentFrame], 6, plan.count, 0, 0);
                    ++groveStats.impostorDraws;
                }
            }
            groveStamp(groveColorTimingBase + 6u, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT);

            // -----------------------------------------------------------------
            // 1B. DRAW INSTANCED FOLIAGE (LOD0 + LOD1, Double-Sided & Culled)
            // -----------------------------------------------------------------
            if (!lightingDebug && !foliageDrawPlans.empty() && foliagePipeline != VK_NULL_HANDLE) {
                auto drawFoliageTier = [&](const FoliageBatch& batch, const FoliageMeshPart& part, int meshID, uint32_t firstInst, uint32_t count) {
                    if (count == 0 || meshID < 0 || static_cast<size_t>(meshID) >= meshes.size()) return;
                    MeshResource& mesh = meshes[meshID];
                    if (mesh.vertexBuffer.handle == VK_NULL_HANDLE) return;

                    VkPipeline targetPipe = (part.doubleSided || foliageCulledPipeline == VK_NULL_HANDLE) ? foliagePipeline : foliageCulledPipeline;
                    vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, targetPipe);
                    vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);

                    VkBuffer vBuffers[] = { mesh.vertexBuffer.handle };
                    VkDeviceSize offsets[] = { 0 };
                    vkCmdBindVertexBuffers(commandBuffers[currentFrame], 0, 1, vBuffers, offsets);
                    vkCmdBindIndexBuffer(commandBuffers[currentFrame], mesh.indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);

                    FoliagePushConsts push{};
                    push.firstInstance = firstInst;
                    push.texID = part.textureID;
                    push.normalTexID = part.normalTextureID;
                    push.roughness = part.roughness;
                    push.subsurface = part.subsurface;
                    push.alphaCutoff = part.alphaCutoff;
                    push.windStrength = batch.windStrength;
                    push.windFrequency = batch.windFrequency;
                    vkCmdPushConstants(commandBuffers[currentFrame], pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(FoliagePushConsts), &push);
                    vkCmdDrawIndexed(commandBuffers[currentFrame], mesh.indexCount, count, 0, 0, 0);
                };

                for (const auto& plan : foliageDrawPlans) {
                    const auto& batch = scene->foliageBatches[plan.batchIdx];
                    for (const auto& part : batch.parts) {
                        drawFoliageTier(batch, part, part.lod0MeshID, plan.lod0First, plan.lod0Count);
                        if (plan.lod1Count > 0) {
                            int lod1ID = (part.lod1MeshID >= 0) ? part.lod1MeshID : part.lod0MeshID;
                            drawFoliageTier(batch, part, lod1ID, plan.lod1First, plan.lod1Count);
                        }
                    }
                }
            }

            endViewportRendering(commandBuffers[currentFrame], targets, true);

            // Trace and resolve only the opaque lighting. Every subsequent forward
            // draw (including refraction snapshots) sees the resolved backdrop.
            if (useSSR) {
                const auto cmd = commandBuffers[currentFrame];
                const VkExtent2D traceExtent = renderSettings.halfResSSR
                    ? VkExtent2D{std::max(1u, targets.extent.width / 2), std::max(1u, targets.extent.height / 2)}
                    : targets.extent;
                const VkRect2D traceArea{{0, 0}, traceExtent};
                const VkViewport traceViewport{0, 0, float(traceExtent.width), float(traceExtent.height), 0, 1};

                transitionSceneImage(
                    cmd, targets.ssr.handle, VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
                VkRenderingAttachmentInfo traceColor{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
                traceColor.imageView = targets.ssr.view;
                traceColor.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                traceColor.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                traceColor.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                VkRenderingInfo traceInfo{VK_STRUCTURE_TYPE_RENDERING_INFO};
                traceInfo.renderArea = traceArea;
                traceInfo.layerCount = 1;
                traceInfo.colorAttachmentCount = 1;
                traceInfo.pColorAttachments = &traceColor;
                vkCmdBeginRendering(cmd, &traceInfo);
                vkCmdSetViewport(cmd, 0, 1, &traceViewport);
                vkCmdSetScissor(cmd, 0, 1, &traceArea);
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ssrPipeline);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ssrPipelineLayout,
                    0, 1, &targets.ssrDescriptorSet, 0, nullptr);
                const SSRPushConstants tracePush{proj, view, glm::inverse(proj), glm::inverse(view)};
                vkCmdPushConstants(cmd, ssrPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(tracePush), &tracePush);
                vkCmdDraw(cmd, 3, 1, 0, 0);
                vkCmdEndRendering(cmd);

                transitionSceneImage(
                    cmd, targets.ssr.handle, VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
                beginViewportRendering(cmd, targets, VK_ATTACHMENT_LOAD_OP_LOAD, false, true);
                vkCmdSetViewport(cmd, 0, 1, &viewport);
                vkCmdSetScissor(cmd, 0, 1, &scissor);
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ssrResolvePipeline);
                vkCmdPushConstants(cmd, ssrPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(traceExtent), &traceExtent);
                vkCmdDraw(cmd, 3, 1, 0, 0);
                endViewportRendering(cmd, targets, false, true);
            }

            // -----------------------------------------------------------------
            // 3. ITERATIVE REFRACTION (TRANSPARENT PASS)
            // -----------------------------------------------------------------
            auto UpdateRefractionTexture = [&](uint32_t mipCount) {
                VkImageMemoryBarrier barriers[3] = {};
                barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                barriers[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                barriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                barriers[0].image = targets.sceneColor.handle;
                barriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barriers[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                barriers[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
                barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

                barriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                barriers[1].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                barriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barriers[1].image = targets.refraction.handle;
                barriers[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barriers[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipCount, 0, 1};
                barriers[1].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
                barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

                vkCmdPipelineBarrier(commandBuffers[currentFrame],
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, barriers);

                VkImageCopy copy{};
                copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                copy.dstSubresource = copy.srcSubresource;
                copy.extent = {targets.extent.width, targets.extent.height, 1};
                vkCmdCopyImage(commandBuffers[currentFrame], targets.sceneColor.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    targets.refraction.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

                int32_t mipWidth = targets.extent.width;
                int32_t mipHeight = targets.extent.height;
                VkImageMemoryBarrier mipBarrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                mipBarrier.image = targets.refraction.handle;
                mipBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                mipBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                mipBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                mipBarrier.subresourceRange.layerCount = 1;
                mipBarrier.subresourceRange.levelCount = 1;

                for (uint32_t i = 1; i < mipCount; i++) {
                    mipBarrier.subresourceRange.baseMipLevel = i - 1;
                    mipBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                    mipBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                    mipBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    mipBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                    vkCmdPipelineBarrier(commandBuffers[currentFrame], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &mipBarrier);

                    VkImageBlit mipBlit{};
                    mipBlit.srcOffsets[1] = {mipWidth, mipHeight, 1};
                    mipBlit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i - 1, 0, 1};
                    mipBlit.dstOffsets[1] = { mipWidth > 1 ? mipWidth / 2 : 1, mipHeight > 1 ? mipHeight / 2 : 1, 1 };
                    mipBlit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1};
                    vkCmdBlitImage(commandBuffers[currentFrame], targets.refraction.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, targets.refraction.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &mipBlit, VK_FILTER_LINEAR);

                    mipWidth = mipBlit.dstOffsets[1].x;
                    mipHeight = mipBlit.dstOffsets[1].y;
                }

                // Expose the whole updated prefix at once. Higher levels were
                // not accessed and keep their shader-read-only layout.
                barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                barriers[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                barriers[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                barriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barriers[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                barriers[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                barriers[1].subresourceRange.baseMipLevel = mipCount - 1;
                barriers[1].subresourceRange.levelCount = 1;
                if (mipCount > 1) {
                    barriers[2] = barriers[1];
                    barriers[2].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                    barriers[2].srcAccessMask |= VK_ACCESS_TRANSFER_READ_BIT;
                    barriers[2].subresourceRange.baseMipLevel = 0;
                    barriers[2].subresourceRange.levelCount = mipCount - 1;
                }
                vkCmdPipelineBarrier(commandBuffers[currentFrame], VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, mipCount > 1 ? 3 : 2, barriers);
            };

            // Cloud cards are the transparent backdrop; exclude them from opaque SSR
            // and include them in snapshots seen through glass and water.
            const auto cmd = commandBuffers[currentFrame];
            auto beginTransparent = [&] {
                beginViewportRendering(cmd, targets, VK_ATTACHMENT_LOAD_OP_LOAD, false);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout,
                    0, 1, &sceneDescriptorSet, 0, nullptr);
            };
            bool transparentPassOpen = !lightingDebug && cloudCount > 0;
            bool materialPipelineBound = false;
            boundProjectPipeline = VK_NULL_HANDLE;
            if (transparentPassOpen) {
                beginTransparent();
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, cloudPipeline);
                vkCmdPushConstants(cmd, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0, sizeof(skyPush), &skyPush);
                const auto& sprites = frameResources.cloudSpriteBuffers[currentFrame];
                constexpr VkDeviceSize offset = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &sprites.handle, &offset);
                vkCmdBindIndexBuffer(cmd, cloudCardIndices.handle, 0, VK_INDEX_TYPE_UINT32);
                const bool cirrusOnly = environment.skyCloudType == SkyCloudType::Cirrus;
                vkCmdDrawIndexed(cmd, cirrusOnly ? 6 : 18, cloudCount, 0, 0, 0);
            }

            // Keep foreground alpha blends and glass in the same back-to-front stream.
            for (const auto& entry : transparentList) {
                auto* ent = entry.second;
                if (ent->projectMaterial) {
                    if (!transparentPassOpen) {
                        beginTransparent();
                        transparentPassOpen = true;
                    }
                    drawProject(*ent);
                    materialPipelineBound = false;
                    continue;
                }
                if (ent->alphaMode != CBaseEntity::AlphaMode::DepthBlend && !ent->fastGlass && ent->transmission > 0.0f) {
                    if (transparentPassOpen) {
                        endViewportRendering(cmd, targets, false);
                        transparentPassOpen = false;
                        materialPipelineBound = false;
                    }
                    // ORM can only reduce base roughness, but painted terrain can
                    // blend it toward rougher grass or dirt. Wetness is opaque-only.
                    const auto* terrain = ent->className == "landscape_terrain"
                        ? ent->GetComponent<TerrainComponent>() : nullptr;
                    const float baseRoughness = std::clamp(ent->roughness, 0.0f, 1.0f);
                    const float maxRoughness = terrain && terrain->HasPaintedSurface()
                        ? std::max(baseRoughness, 0.92f) : baseRoughness;
                    // Include the sharp fallback and the upper trilinear level.
                    const float maxLod = maxRoughness
                        * std::clamp(2.0f * (ent->ior - 1.0f), 0.0f, 1.0f)
                        * static_cast<float>(targets.refractionMipLevels - 1);
                    const float maxSampleLod = std::max(std::min(maxLod, 1.0f), maxLod - 3.0f);
                    UpdateRefractionTexture(1 + static_cast<uint32_t>(std::ceil(maxSampleLod)));
                }
                if (!transparentPassOpen) {
                    beginTransparent();
                    transparentPassOpen = true;
                }
                if (!materialPipelineBound) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, transparentPipeline);
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout,
                        0, 1, &sceneDescriptorSet, 0, nullptr);
                    boundProjectPipeline = VK_NULL_HANDLE;
                    materialPipelineBound = true;
                }
                drawEntity(ent);
            }
            if (transparentPassOpen) endViewportRendering(cmd, targets, false);

            // 4. WATER OBJECTS
            std::vector<CBaseEntity*> waterList;
            if (!lightingDebug) {
                for (auto* ent : scene->entities) {
                    if (ent && !ent->projectMaterial && ent->className == "prop_water") waterList.push_back(ent);
                }
            }

            if (!waterList.empty()) {
                UpdateRefractionTexture(1); // water.frag samples mip 0 explicitly.

                beginViewportRendering(
                    commandBuffers[currentFrame],
                    targets,
                    VK_ATTACHMENT_LOAD_OP_LOAD,
                    false);
                vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, waterPipeline);
                vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);

                for (auto* ent : waterList) drawEntity(ent, false);
                endViewportRendering(commandBuffers[currentFrame], targets, false);
            }

        // 5. EDITOR OVERLAYS & OUTLINES
        beginViewportRendering(
            commandBuffers[currentFrame],
            targets,
            VK_ATTACHMENT_LOAD_OP_LOAD,
            false);
        VkViewport overlayViewport{0.0f, 0.0f, (float)targets.extent.width, (float)targets.extent.height, 0.0f, 1.0f};
        vkCmdSetViewport(commandBuffers[currentFrame], 0, 1, &overlayViewport);
        VkRect2D overlayScissor{{0, 0}, targets.extent};
        vkCmdSetScissor(commandBuffers[currentFrame], 0, 1, &overlayScissor);

        if (billboardStats.accepted != 0) {
            const auto cmd = commandBuffers[currentFrame];
            const auto buffer = frameResources.billboardBuffers[currentFrame].handle;
            constexpr VkDeviceSize offset = 0;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, billboardPipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout,
                0, 1, &sceneDescriptorSet, 0, nullptr);
            vkCmdBindVertexBuffers(cmd, 0, 1, &buffer, &offset);
            uint32_t firstInstance = 0;
            for (std::size_t bucket = 0; bucket < billboardCollector.counts.size(); ++bucket) {
                const auto count = billboardCollector.counts[bucket];
                if (!count) continue;
                const BillboardMaterial empty{};
                const auto& material = bucket ? billboardMaterials[bucket - 1] : empty;
                const struct {
                    uint32_t texture;
                    float intensity;
                } push{material.texture, material.intensity};
                vkCmdPushConstants(cmd, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof(push), &push);
                vkCmdDraw(cmd, 6, count, 0, firstInstance);
                firstInstance += count;
                ++billboardStats.drawCalls;
            }
        }

        if (!lightingDebug && stormWeather && rainIntensity > 0.0f) {
            constexpr uint32_t rainDrops = 24 * 24 * 3; // The grid in rain.vert.
            const uint32_t visibleDrops = std::max(1u,
                static_cast<uint32_t>(std::ceil(rainDrops * rainIntensity)));
            vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, rainPipeline);
            vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout,
                0, 1, &sceneDescriptorSet, 0, nullptr);
            vkCmdDraw(commandBuffers[currentFrame], 6, visibleDrops, 0, 0);
        }

        const int selectedIndex = !lightingDebug && presentation ? presentation->GetOutlinedEntityIndex() : -1;
        if (selectedIndex >= 0 && static_cast<size_t>(selectedIndex) < scene->entities.size() && scene->entities[selectedIndex] != nullptr) {
            vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, outlinePipeline);
            vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);

            auto drawOutline = [&](auto& self, CBaseEntity* ent) -> void {
                if (!ent) return;
                if (const auto* planet = ent->GetComponent<Voxel::VoxelPlanetComponent>();
                    planet && planet->streaming.enabled) {
                    const auto slot = planetDataSlots.find(planet->settings.id);
                    if (slot != planetDataSlots.end()) {
                        const auto batch = std::find_if(planetChunkBatches.begin(), planetChunkBatches.end(),
                            [&](const PlanetChunkBatch& candidate) { return candidate.dataSlot == slot->second; });
                        if (batch != planetChunkBatches.end()) {
                            bindPlanetChunkBatchGeometry();
                            drawPlanetChunkBatch(*batch);
                        }
                    }
                } else if (const auto slot = entityGPUIndices.find(ent);
                           slot != entityGPUIndices.end() && !ent->projectMaterial &&
                           static_cast<size_t>(ent->modelIndex) < meshes.size()) {
                    const MeshResource& mesh = meshes[ent->modelIndex];
                    if (mesh.vertexBuffer.handle != VK_NULL_HANDLE) {
                        VkBuffer vBuffers[] = { mesh.vertexBuffer.handle };
                        VkDeviceSize offsets[] = {0};
                        vkCmdBindVertexBuffers(commandBuffers[currentFrame], 0, 1, vBuffers, offsets);
                        vkCmdBindIndexBuffer(commandBuffers[currentFrame], mesh.indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);

                        const PushConsts push{slot->second};
                        vkCmdPushConstants(commandBuffers[currentFrame], pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
                        vkCmdDrawIndexed(commandBuffers[currentFrame], mesh.indexCount, 1, 0, 0, 0);
                    }
                }
                for (CBaseEntity* child : ent->children) {
                    if (child != nullptr) self(self, child);
                }
            };

            drawOutline(drawOutline, scene->entities[selectedIndex]);
        }

        endViewportRendering(commandBuffers[currentFrame], targets, false);

        // =========================================================
        // BLOOM (DOWNSAMPLE & UPSAMPLE)
        // =========================================================
        {
            VkRenderPassBeginInfo bloomPassInfo{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            bloomPassInfo.renderPass = bloomRenderPass;
            bloomPassInfo.framebuffer = targets.bloomFramebuffer;
            bloomPassInfo.renderArea.extent.width = targets.extent.width / 4;
            bloomPassInfo.renderArea.extent.height = targets.extent.height / 4;
            VkClearValue bloomClear = {{{0.0f, 0.0f, 0.0f, 1.0f}}};
            bloomPassInfo.clearValueCount = 1;
            bloomPassInfo.pClearValues = &bloomClear;

            vkCmdBeginRenderPass(commandBuffers[currentFrame], &bloomPassInfo, VK_SUBPASS_CONTENTS_INLINE);
            VkViewport bloomViewport{0.0f, 0.0f, (float)targets.extent.width / 4.0f, (float)targets.extent.height / 4.0f, 0.0f, 1.0f};
            vkCmdSetViewport(commandBuffers[currentFrame], 0, 1, &bloomViewport);
            VkRect2D bloomScissor{{0, 0}, {targets.extent.width / 4, targets.extent.height / 4}};
            vkCmdSetScissor(commandBuffers[currentFrame], 0, 1, &bloomScissor);
            vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, bloomPipeline);
            vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, compositePipelineLayout, 0, 1, &targets.compositeDescriptorSet, 0, nullptr);
            vkCmdDraw(commandBuffers[currentFrame], 3, 1, 0, 0);
            vkCmdEndRenderPass(commandBuffers[currentFrame]);
        }

        // ---------------------------------------------------------
        // POST-PROCESS COMPOSITE PASS (HDR -> LDR)
        // ---------------------------------------------------------
        VkRenderPassBeginInfo compositePassInfo{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        compositePassInfo.renderPass = compositeRenderPass;  
        compositePassInfo.framebuffer = targets.finalFramebuffer;
        compositePassInfo.renderArea.extent = targets.extent;
        VkClearValue compositeClear{};
        compositeClear.color = {{0.0f, 0.0f, 0.0f, 1.0f}};
        compositePassInfo.clearValueCount = 1;
        compositePassInfo.pClearValues = &compositeClear;

        vkCmdBeginRenderPass(commandBuffers[currentFrame], &compositePassInfo, VK_SUBPASS_CONTENTS_INLINE);
            VkViewport compositeViewport{0.0f, 0.0f, (float)targets.extent.width, (float)targets.extent.height, 0.0f, 1.0f};
            vkCmdSetViewport(commandBuffers[currentFrame], 0, 1, &compositeViewport);
            vkCmdSetScissor(commandBuffers[currentFrame], 0, 1, &scissor);
            vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, compositePipeline);
            vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, compositePipelineLayout, 0, 1, &targets.compositeDescriptorSet, 0, nullptr);

            postProcessSettings.lightingDebug = lightingDebug ? 1u : 0u;
            postProcessSettings.ssaoUVScale = renderSettings.halfResSSAO ? 0.5f : 1.0f;
            postProcessSettings.retroEffects = retro.enabled
                ? (retro.orderedDither ? 1u : 0u) | (retro.quantize5Bit ? 2u : 0u) : 0u;

            vkCmdPushConstants(commandBuffers[currentFrame], compositePipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PostProcessPushConstants), &postProcessSettings);
            vkCmdDraw(commandBuffers[currentFrame], 3, 1, 0, 0);
        vkCmdEndRenderPass(commandBuffers[currentFrame]);

        recordAuxiliaryView(commandBuffers[currentFrame], auxiliaryRequest, *scene, globalData, cameraWorldPos, lightSources);
        recordMaterialSphere(commandBuffers[currentFrame]);
        recordGroveTreePreview(commandBuffers[currentFrame]);
        recordMaterialTexturePreviews(commandBuffers[currentFrame]);

        // ---------------------------------------------------------
        // UI & SWAPCHAIN
        // ---------------------------------------------------------
        VkRenderPassBeginInfo swapChainPassInfo{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        swapChainPassInfo.renderPass = renderPass; 
        swapChainPassInfo.framebuffer = swapChainFramebuffers[imageIndex]; 
        swapChainPassInfo.renderArea.extent = swapChainExtent;
        
        const VkClearValue swapChainClear{{{0.0f, 0.0f, 0.0f, 1.0f}}};
        swapChainPassInfo.clearValueCount = 1;
        swapChainPassInfo.pClearValues = &swapChainClear;
            
        vkCmdBeginRenderPass(commandBuffers[currentFrame], &swapChainPassInfo, VK_SUBPASS_CONTENTS_INLINE);

        if (presentation) presentation->Render(commandBuffers[currentFrame]);
        else recordPresent(commandBuffers[currentFrame], nearest);

        vkCmdEndRenderPass(commandBuffers[currentFrame]);
            
        // ---------------------------------------------------------
        // COMMAND BUFFER SUBMISSION & PRESENTATION
        // ---------------------------------------------------------
        if (groveGpuCulling && groveNextCommand > 0 &&
            vmaFlushAllocation(allocator, frameResources.groveIndirectBuffers[currentFrame].allocation, 0,
                VkDeviceSize(groveNextCommand) * sizeof(VkDrawIndexedIndirectCommand)) != VK_SUCCESS) {
            throw std::runtime_error("Failed to flush Grove indirect commands");
        }
        if (groveTiming) {
            groveStamp(GROVE_TIMESTAMP_COUNT - 1u, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT);
        }
        if (vkEndCommandBuffer(commandBuffers[currentFrame]) != VK_SUCCESS) {
            throw std::runtime_error("failed to record command buffer!");
        }
    
        VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        VkSemaphore waitSemaphores[] = {imageAvailableSemaphores[currentFrame]};
        VkPipelineStageFlags waitStages[] = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
        submitInfo.waitSemaphoreCount = 1;
        submitInfo.pWaitSemaphores = waitSemaphores;
        submitInfo.pWaitDstStageMask = waitStages;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &commandBuffers[currentFrame];
        VkSemaphore signalSemaphores[] = {renderFinishedSemaphores[imageIndex]};
        submitInfo.signalSemaphoreCount = 1;
        submitInfo.pSignalSemaphores = signalSemaphores;

        { 
            std::lock_guard<std::mutex> lock(queueMutex);
            if (vkResetFences(device, 1, &inFlightFences[currentFrame]) != VK_SUCCESS)
                throw std::runtime_error("Failed to reset the current frame fence");
            if (vkQueueSubmit(graphicsQueue, 1, &submitInfo, inFlightFences[currentFrame]) != VK_SUCCESS)
                throw std::runtime_error("Failed to submit draw command buffer");
            lastSubmitSerial = drawSerial;
            frameSubmitSerials[currentFrame] = drawSerial;
            groveTimestampSubmitSerials[currentFrame] = groveTimingRecorded[currentFrame] ? drawSerial : 0;
        
            VkPresentInfoKHR presentInfo{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
            presentInfo.waitSemaphoreCount = 1;
            presentInfo.pWaitSemaphores = signalSemaphores;
            presentInfo.swapchainCount = 1;
            presentInfo.pSwapchains = &swapChain;
            presentInfo.pImageIndices = &imageIndex;
        
            result = vkQueuePresentKHR(presentQueue, &presentInfo);
        }
        planetSubmittedChunkKeys.swap(planetRecordedChunkKeys);
    
        if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
            recreateSwapChain(window);
        } else if (result != VK_SUCCESS) {
            throw std::runtime_error("Failed to present the current frame");
        }
        groveStats.completeFrameMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - completeFrameStart).count();
        currentFrame = (currentFrame + 1) % MAX_FRAMES_IN_FLIGHT;
    }

    VkCommandBuffer RenderingServer::beginSingleTimeCommands() {
        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandPool = commandPool;
        allocInfo.commandBufferCount = 1;

        VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
        if (vkAllocateCommandBuffers(device, &allocInfo, &commandBuffer) != VK_SUCCESS)
            throw std::runtime_error("Failed to allocate a one-time command buffer");

        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

        if (vkBeginCommandBuffer(commandBuffer, &beginInfo) != VK_SUCCESS) {
            vkFreeCommandBuffers(device, commandPool, 1, &commandBuffer);
            throw std::runtime_error("Failed to begin a one-time command buffer");
        }
        return commandBuffer;
    }

    void RenderingServer::endSingleTimeCommands(VkCommandBuffer commandBuffer) {
        if (vkEndCommandBuffer(commandBuffer) != VK_SUCCESS) {
            vkFreeCommandBuffers(device, commandPool, 1, &commandBuffer);
            throw std::runtime_error("Failed to record a one-time command buffer");
        }

        VkSubmitInfo submitInfo{};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &commandBuffer;

        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkFence fence = VK_NULL_HANDLE;
        if (vkCreateFence(device, &fenceInfo, nullptr, &fence) != VK_SUCCESS) {
            vkFreeCommandBuffers(device, commandPool, 1, &commandBuffer);
            throw std::runtime_error("Failed to create a one-time submission fence");
        }

        VkResult submitted;
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            submitted = vkQueueSubmit(graphicsQueue, 1, &submitInfo, fence);
        }
        // Never wait on a fence for a submission that was not queued.
        const VkResult completed = submitted == VK_SUCCESS ?
            vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX) : submitted;
        vkDestroyFence(device, fence, nullptr);
        vkFreeCommandBuffers(device, commandPool, 1, &commandBuffer);
        if (completed != VK_SUCCESS)
            throw std::runtime_error("One-time Vulkan command failed (VkResult " + std::to_string(completed) + ")");
    }

    void RenderingServer::transitionImageLayout(VkCommandBuffer cmd, VkImage image, VkFormat format, VkImageLayout oldLayout, VkImageLayout newLayout, uint32_t mipLevels, uint32_t layerCount) {
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.oldLayout = oldLayout;
        barrier.newLayout = newLayout;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.baseMipLevel = 0;
        barrier.subresourceRange.levelCount = mipLevels;
        barrier.subresourceRange.baseArrayLayer = 0;
        barrier.subresourceRange.layerCount = layerCount;

        VkPipelineStageFlags sourceStage;
        VkPipelineStageFlags destinationStage;

        if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
            barrier.srcAccessMask = 0;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            sourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
            destinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        
        } else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            sourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            destinationStage = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;

        } else if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_GENERAL) {
            barrier.srcAccessMask = 0;
            barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            sourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
            destinationStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        } else if (oldLayout == VK_IMAGE_LAYOUT_GENERAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            sourceStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
            destinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        } else if (oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
            barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            sourceStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            destinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        } else if (oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
            barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            sourceStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            destinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        } else if (oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
            barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            sourceStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            destinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        }
        // ------------------------------------------------------
        else {
            std::cerr << "[Error] Unsupported Layout Transition: " << oldLayout << " -> " << newLayout << std::endl;
            throw std::invalid_argument("unsupported layout transition!");
        }

        vkCmdPipelineBarrier(cmd, sourceStage, destinationStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }

    TextureResource RenderingServer::UploadCubemap(void* pixels, size_t totalSize, uint32_t width, uint32_t height, uint32_t mipLevels) {
        TextureResource resource{};

        // Assign parents so RAII konws how to destroy
        resource.image.allocator = allocator;
        resource.image.device = device;

        VkFormat format = VK_FORMAT_R16G16B16A16_SFLOAT;

        // 1. Staging Buffer
        VulkanBuffer stagingBuffer(allocator, totalSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);

        void* data;
        vmaMapMemory(allocator, stagingBuffer.allocation, &data);
        memcpy(data, pixels, totalSize);
        vmaUnmapMemory(allocator, stagingBuffer.allocation);

        // 2. Create the Image (6 Array Layers)
        VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = format;
        imageInfo.extent = {width, height, 1};
        imageInfo.mipLevels = mipLevels;
        imageInfo.arrayLayers = 6;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        imageInfo.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;

        VmaAllocationCreateInfo allocInfo = {};
        allocInfo.usage = VMA_MEMORY_USAGE_AUTO;

        if (vmaCreateImage(allocator, &imageInfo, &allocInfo, &resource.image.handle, &resource.image.allocation, nullptr) != VK_SUCCESS) {
            std::cerr << "[Vulkan Error] Failed to allocate Cubemap Image!" << std::endl;
            return resource;
        }

        // 3. Mathematically calculate the mipmap copy regions (No GLI needed)
        std::vector<VkBufferImageCopy> bufferCopyRegions;
        size_t offset = 0;

        for(uint32_t face = 0; face < 6; face++) {
            for (uint32_t level = 0; level < mipLevels; level++) {

                // Halve the resolution for each mip level
                uint32_t mipWidth = std::max(1u, width >> level);
                uint32_t mipHeight = std::max(1u, height >> level);

                VkBufferImageCopy region{};
                region.bufferOffset = offset;
                region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                region.imageSubresource.mipLevel = level;
                region.imageSubresource.baseArrayLayer = face;
                region.imageSubresource.layerCount = 1;
                region.imageExtent.width = mipWidth;
                region.imageExtent.height = mipHeight;
                region.imageExtent.depth = 1;

                bufferCopyRegions.push_back(region);

                // Advance the offset (R16G16B16_SFLOAT is 8 bytes per pixel)
                offset += (mipWidth * mipHeight * 8);
            }
        }

        // 4. GPU Copy
        VkCommandBuffer commandBuffer = beginSingleTimeCommands();
        transitionImageLayout(commandBuffer, resource.image.handle, format, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mipLevels, 6);
        vkCmdCopyBufferToImage(commandBuffer, stagingBuffer.handle, resource.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, static_cast<uint32_t>(bufferCopyRegions.size()), bufferCopyRegions.data());
        transitionImageLayout(commandBuffer, resource.image.handle, format, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, mipLevels, 6);
        endSingleTimeCommands(commandBuffer);

        // 5. Create Image View
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = resource.image.handle;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
        viewInfo.format = format;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.baseMipLevel = 0;
        viewInfo.subresourceRange.levelCount = mipLevels;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount = 6;

        vkCreateImageView(device, &viewInfo, nullptr, &resource.image.view);

        return resource;
    }

    TextureResource RenderingServer::generateCubemapFromHDR(const std::string& hdrPath) {
        TextureResource resource{};
        if (equirectToCubePipeline == VK_NULL_HANDLE || computeDescriptorLayout == VK_NULL_HANDLE || computePipelineLayout == VK_NULL_HANDLE) {
            std::cerr << "[Compute Error] Compute pipeline not initialized for HDR cubemap baking!" << std::endl;
            return resource;
        }
        uint32_t cubeSize = 1024; // 1024x1024 pixels per face for a crisp skybox

        // 1. Load the flat HDR using your existing function
        VulkanImage flatHDR;
        if (!createHDRImage(hdrPath, flatHDR)) {
            std::cerr << "[Compute] Failed to load HDR for IBL: " << hdrPath << std::endl;
            return resource;
        }

        // 2. Create the target Cubemap (Must have STORAGE_BIT for compute writing)
        VkFormat format = VK_FORMAT_R16G16B16A16_SFLOAT;
        
        VkImageCreateInfo imageInfo{};
        imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = format;
        imageInfo.extent = {cubeSize, cubeSize, 1};
        VkFormatProperties formatProps{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice, format, &formatProps);
        constexpr VkFormatFeatureFlags filteredBlit = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        const uint32_t mipCount = (formatProps.optimalTilingFeatures & filteredBlit) == filteredBlit
            ? 1 + static_cast<uint32_t>(std::log2(cubeSize)) : 1;
        imageInfo.mipLevels = mipCount;
        imageInfo.arrayLayers = 6; // 6 faces!
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (mipCount > 1) imageInfo.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        imageInfo.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;

        VmaAllocationCreateInfo allocInfo = {};
        allocInfo.usage = VMA_MEMORY_USAGE_AUTO;

        if (vmaCreateImage(allocator, &imageInfo, &allocInfo, &resource.image.handle, &resource.image.allocation, nullptr) != VK_SUCCESS) {
            return resource;
        }
        resource.image.allocator = allocator;
        resource.image.device = device;

        // Create the Cubemap View
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = resource.image.handle;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
        viewInfo.format = format;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.baseMipLevel = 0;
        viewInfo.subresourceRange.levelCount = mipCount;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount = 6;
        if (vkCreateImageView(device, &viewInfo, nullptr, &resource.image.view) != VK_SUCCESS) {
            resource.image.destroy();
            return resource;
        }
        VkImageView storageView = VK_NULL_HANDLE;
        viewInfo.subresourceRange.levelCount = 1;
        if (vkCreateImageView(device, &viewInfo, nullptr, &storageView) != VK_SUCCESS) {
            resource.image.destroy();
            return resource;
        }

        // 3. Map memory via Descriptor Set
        VkDescriptorSetAllocateInfo allocSetInfo{};
        allocSetInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocSetInfo.descriptorPool = descriptorPool;
        allocSetInfo.descriptorSetCount = 1;
        allocSetInfo.pSetLayouts = &computeDescriptorLayout;
        
        VkDescriptorSet computeSet = VK_NULL_HANDLE;
        if (vkAllocateDescriptorSets(device, &allocSetInfo, &computeSet) != VK_SUCCESS) {
            std::cerr << "[Compute Error] Failed to allocate compute descriptor set!" << std::endl;
            vkDestroyImageView(device, storageView, nullptr);
            resource.image.destroy();
            return resource;
        }

        VkDescriptorImageInfo inputInfo{};
        inputInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        inputInfo.imageView = flatHDR.view;
        inputInfo.sampler = skySampler; 

        VkDescriptorImageInfo outputInfo{};
        outputInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL; // Compute writing layout
        outputInfo.imageView = storageView;

        std::array<VkWriteDescriptorSet, 2> writes{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = computeSet;
        writes[0].dstBinding = 0;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].pImageInfo = &inputInfo;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = computeSet;
        writes[1].dstBinding = 1;
        writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[1].pImageInfo = &outputInfo;

        vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);

        // 4. FIRE THE LASER
        VkCommandBuffer cmd = beginSingleTimeCommands();

        // Transition target to GENERAL for writing
        transitionImageLayout(cmd, resource.image.handle, format, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 1, 6);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, equirectToCubePipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, computePipelineLayout, 0, 1, &computeSet, 0, nullptr);

        // Spawn 64x64 grids of 16x16 worker blocks across 6 faces!
        vkCmdDispatch(cmd, cubeSize / 16, cubeSize / 16, 6);

        if (mipCount == 1) {
            transitionImageLayout(cmd, resource.image.handle, format, VK_IMAGE_LAYOUT_GENERAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 6);
        } else {
            const auto transitionMips = [&](uint32_t base, uint32_t count, VkImageLayout from, VkImageLayout to,
                                            VkPipelineStageFlags2 sourceStage, VkAccessFlags2 sourceAccess,
                                            VkPipelineStageFlags2 targetStage, VkAccessFlags2 targetAccess) {
                VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
                barrier.srcStageMask = sourceStage;
                barrier.srcAccessMask = sourceAccess;
                barrier.dstStageMask = targetStage;
                barrier.dstAccessMask = targetAccess;
                barrier.oldLayout = from;
                barrier.newLayout = to;
                barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.image = resource.image.handle;
                barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, base, count, 0, 6};
                VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                dependency.imageMemoryBarrierCount = 1;
                dependency.pImageMemoryBarriers = &barrier;
                vkCmdPipelineBarrier2(cmd, &dependency);
            };
            constexpr auto transfer = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            constexpr auto transferRead = VK_ACCESS_2_TRANSFER_READ_BIT;
            constexpr auto transferWrite = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            transitionMips(0, 1, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, transfer, transferRead);
            transitionMips(1, mipCount - 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_NONE, 0, transfer, transferWrite);
            int size = static_cast<int>(cubeSize);
            for (uint32_t mip = 1; mip < mipCount; ++mip) {
                const int next = std::max(size / 2, 1);
                VkImageBlit blit{};
                blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip - 1, 0, 6};
                blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 6};
                blit.srcOffsets[1] = {size, size, 1};
                blit.dstOffsets[1] = {next, next, 1};
                vkCmdBlitImage(cmd, resource.image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    resource.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
                if (mip + 1 < mipCount) {
                    transitionMips(mip, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        transfer, transferWrite, transfer, transferRead);
                }
                size = next;
            }
            constexpr auto fragment = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            constexpr auto sampled = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            transitionMips(0, mipCount - 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                transfer | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                transferRead | transferWrite | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, fragment, sampled);
            transitionMips(mipCount - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                transfer, transferWrite, fragment, sampled);
        }

        endSingleTimeCommands(cmd);

        vkFreeDescriptorSets(device, descriptorPool, 1, &computeSet);
        vkDestroyImageView(device, storageView, nullptr);

        std::cout << "[Compute] HDR successfully baked to Cubemap: " << hdrPath << std::endl;
        return resource;
    }

    void RenderingServer::transitionImageLayout(VkImage image, VkFormat format, VkImageLayout oldLayout, VkImageLayout newLayout) {
        VkCommandBuffer commandBuffer = beginSingleTimeCommands();

        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.oldLayout = oldLayout;
        barrier.newLayout = newLayout;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.baseMipLevel = 0;
        barrier.subresourceRange.levelCount = 1;
        barrier.subresourceRange.baseArrayLayer = 0;
        barrier.subresourceRange.layerCount = 1;

        VkPipelineStageFlags sourceStage;
        VkPipelineStageFlags destinationStage;

        if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
            barrier.srcAccessMask = 0;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            sourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
            destinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        } 
        else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            sourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            destinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        } 
        else if (oldLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            sourceStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            destinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        }
        else if (oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            sourceStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            destinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        }
        else if (oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
                barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
                barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                sourceStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
                destinationStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        }
        else if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
                barrier.srcAccessMask = 0;
                barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                sourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
                destinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        }
        else if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
            barrier.srcAccessMask = 0;
            barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            sourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
            destinationStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        }
        // --- ADDED THIS MISSING BLOCK ---
        else if (oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
            barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            sourceStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            destinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        }
        // --------------------------------
        else {
            std::cerr << "[Error] Unsupported Layout Transition: " << oldLayout << " -> " << newLayout << std::endl;
            throw std::invalid_argument("unsupported layout transition!");
        }

        vkCmdPipelineBarrier(commandBuffer, sourceStage, destinationStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        endSingleTimeCommands(commandBuffer);
    }

    void RenderingServer::copyBufferToImage(VkBuffer buffer, VkImage image, uint32_t width, uint32_t height) {
        VkCommandBuffer commandBuffer = beginSingleTimeCommands();

        VkBufferImageCopy region{};
        region.bufferOffset = 0;
        region.bufferRowLength = 0;
        region.bufferImageHeight = 0;
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel = 0;
        region.imageSubresource.baseArrayLayer = 0;
        region.imageSubresource.layerCount = 1;
        region.imageOffset = {0, 0, 0};
        region.imageExtent = {width, height, 1};

        vkCmdCopyBufferToImage(commandBuffer, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        endSingleTimeCommands(commandBuffer);
    }

    VkImageView RenderingServer::createImageView(VkImage image, VkFormat format, VkImageAspectFlags aspectFlags) {
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = format;
        viewInfo.subresourceRange.aspectMask = aspectFlags;
        viewInfo.subresourceRange.baseMipLevel = 0;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount = 1;

        VkImageView imageView;
        if (vkCreateImageView(device, &viewInfo, nullptr, &imageView) != VK_SUCCESS) {
            throw std::runtime_error("failed to create texture image view!");
        }
        return imageView;
    }

    uint32_t RenderingServer::findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties) {
        VkPhysicalDeviceMemoryProperties memProperties;
        vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memProperties);

        for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++) {
            if ((typeFilter & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags & properties) == properties) {
                return i;
            }
        }
        throw std::runtime_error("failed to find suitable memory type!");
    }

    bool RenderingServer::pickPhysicalDevice() {
        uint32_t deviceCount = 0;
        vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr);
        if (deviceCount == 0) return false;

        std::vector<VkPhysicalDevice> devices(deviceCount);
        vkEnumeratePhysicalDevices(instance, &deviceCount, devices.data());

        for (const auto& device : devices) {
            if (isDeviceSuitable(device)) {
                physicalDevice = device;
                break;
            }
        }
        return (physicalDevice != VK_NULL_HANDLE);
    }
    
    bool RenderingServer::createLogicalDevice() {
        QueueFamilyIndices indices = findQueueFamilies(physicalDevice);
        std::vector<VkDeviceQueueCreateInfo> queueCreateInfos;
        std::set<uint32_t> uniqueQueueFamilies = {indices.graphicsFamily.value(), indices.presentFamily.value()};

        float queuePriority = 1.0f;
        for (uint32_t queueFamily : uniqueQueueFamilies) {
            VkDeviceQueueCreateInfo queueCreateInfo{};
            queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            queueCreateInfo.queueFamilyIndex = queueFamily;
            queueCreateInfo.queueCount = 1;
            queueCreateInfo.pQueuePriorities = &queuePriority;
            queueCreateInfos.push_back(queueCreateInfo);
        }

        VkPhysicalDeviceFeatures supportedFeatures{};
        vkGetPhysicalDeviceFeatures(physicalDevice, &supportedFeatures);
        textureCompressionBC = supportedFeatures.textureCompressionBC;

        VkPhysicalDeviceFeatures deviceFeatures{};
        deviceFeatures.textureCompressionBC = textureCompressionBC;
        deviceFeatures.samplerAnisotropy = VK_TRUE;
        deviceFeatures.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
        deviceFeatures.depthClamp = VK_TRUE;

        deviceFeatures.fillModeNonSolid = VK_TRUE;

        deviceFeatures.independentBlend = VK_TRUE;
        
        // [CRITICAL] Enable this so shaders can use "texSampler[textureID]"
        deviceFeatures.shaderSampledImageArrayDynamicIndexing = VK_TRUE; 

        VkPhysicalDeviceVulkan13Features vulkan13Features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        vulkan13Features.dynamicRendering = VK_TRUE;
        vulkan13Features.synchronization2 = VK_TRUE;

        VkPhysicalDeviceFeatures2 enabledFeatures{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        enabledFeatures.pNext = &vulkan13Features;
        enabledFeatures.features = deviceFeatures;

        VkDeviceCreateInfo createInfo{};
        createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        createInfo.queueCreateInfoCount = static_cast<uint32_t>(queueCreateInfos.size());
        createInfo.pQueueCreateInfos = queueCreateInfos.data();
        createInfo.pNext = &enabledFeatures;
        createInfo.pEnabledFeatures = nullptr;

        const std::vector<const char*> deviceExtensions = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
        createInfo.enabledExtensionCount = static_cast<uint32_t>(deviceExtensions.size());
        createInfo.ppEnabledExtensionNames = deviceExtensions.data();

        createInfo.enabledLayerCount = 0;
        createInfo.ppEnabledLayerNames = nullptr;

        if (vkCreateDevice(physicalDevice, &createInfo, nullptr, &device) != VK_SUCCESS) return false;

        vkGetDeviceQueue(device, indices.graphicsFamily.value(), 0, &graphicsQueue);
        vkGetDeviceQueue(device, indices.presentFamily.value(), 0, &presentQueue);
        return true;
    }

    QueueFamilyIndices RenderingServer::findQueueFamilies(VkPhysicalDevice device) {
        QueueFamilyIndices indices;
        uint32_t queueFamilyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, nullptr);
        std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, queueFamilies.data());

        int i = 0;
        for (const auto& queueFamily : queueFamilies) {
            if (queueFamily.queueFlags & VK_QUEUE_GRAPHICS_BIT) indices.graphicsFamily = i;
            VkBool32 presentSupport = false;
            vkGetPhysicalDeviceSurfaceSupportKHR(device, i, surface, &presentSupport);
            if (presentSupport) indices.presentFamily = i;
            if (indices.isComplete()) break;
            i++;
        }
        return indices;
    }

    bool RenderingServer::isDeviceSuitable(VkPhysicalDevice candidate) {
        QueueFamilyIndices indices = findQueueFamilies(candidate);
        if (!indices.isComplete()) return false;

        VkPhysicalDeviceVulkan13Features vulkan13Features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &vulkan13Features;
        vkGetPhysicalDeviceFeatures2(candidate, &features);

        return features.features.samplerAnisotropy
            && features.features.shaderSampledImageArrayDynamicIndexing
            && features.features.depthClamp
            && features.features.fillModeNonSolid
            && features.features.independentBlend
            && vulkan13Features.dynamicRendering
            && vulkan13Features.synchronization2;
    }

    bool RenderingServer::setupDebugMessenger() {
        if (!enableValidationLayers) return true;
        return true;
    }

    SwapChainSupportDetails RenderingServer::querySwapChainSupport(VkPhysicalDevice device) {
        SwapChainSupportDetails details;
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device, surface, &details.capabilities);
        uint32_t formatCount;
        vkGetPhysicalDeviceSurfaceFormatsKHR(device, surface, &formatCount, nullptr);
        if (formatCount != 0) {
            details.formats.resize(formatCount);
            vkGetPhysicalDeviceSurfaceFormatsKHR(device, surface, &formatCount, details.formats.data());
        }
        uint32_t presentModeCount;
        vkGetPhysicalDeviceSurfacePresentModesKHR(device, surface, &presentModeCount, nullptr);
        if (presentModeCount != 0) {
            details.presentModes.resize(presentModeCount);
            vkGetPhysicalDeviceSurfacePresentModesKHR(device, surface, &presentModeCount, details.presentModes.data());
        }
        return details;
    }

    VkSurfaceFormatKHR RenderingServer::chooseSwapSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& availableFormats) {
        for (const auto& availableFormat : availableFormats) {
            if (availableFormat.format == VK_FORMAT_B8G8R8A8_SRGB && availableFormat.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                return availableFormat;
            }
        }
        return availableFormats[0];
    }

    VkPresentModeKHR RenderingServer::chooseSwapPresentMode(const std::vector<VkPresentModeKHR>& availablePresentModes) {
        for (const auto mode : {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR}) {
            if (std::find(availablePresentModes.begin(), availablePresentModes.end(), mode) != availablePresentModes.end())
                return mode;
        }
        return VK_PRESENT_MODE_FIFO_KHR;
    }

    VkExtent2D RenderingServer::chooseSwapExtent(const VkSurfaceCapabilitiesKHR& capabilities) {
        if (capabilities.currentExtent.width != UINT32_MAX) return capabilities.currentExtent;
        int width, height;
        display_ref->get_window_size(&width, &height);
        VkExtent2D actualExtent = { static_cast<uint32_t>(width), static_cast<uint32_t>(height) };
        actualExtent.width = std::clamp(actualExtent.width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
        actualExtent.height = std::clamp(actualExtent.height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
        return actualExtent;
    }

    VkShaderModule RenderingServer::createShaderModule(const std::vector<uint32_t>& code) {
        return CreateShaderModule(device, code);
    }

    bool RenderingServer::createViewportResources(ViewRenderTargets& targets) {
        const uint32_t width = targets.extent.width;
        const uint32_t height = targets.extent.height;
        targets.refractionMipLevels = static_cast<uint32_t>(std::floor(std::log2(std::max(width, height)))) + 1;


        const bool useMSAA = msaaSamples != VK_SAMPLE_COUNT_1_BIT;
        {
            VkPhysicalDeviceDepthStencilResolveProperties resolveProperties{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES
            };
            VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            properties.pNext = &resolveProperties;
            vkGetPhysicalDeviceProperties2(physicalDevice, &properties);
            depthMinResolveSupported =
                (resolveProperties.supportedDepthResolveModes & VK_RESOLVE_MODE_MIN_BIT) != 0;
            if (useMSAA &&
                (resolveProperties.supportedDepthResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT) == 0) {
                std::cerr << "[Vulkan] VK_RESOLVE_MODE_SAMPLE_ZERO_BIT is required for MSAA depth resolve." << std::endl;
                return false;
            }
        }


        if (useMSAA) {
            targets.sceneColorMSAA = VulkanImage(
                allocator, device, width, height, SCENE_COLOR_FORMAT,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT, msaaSamples);
            targets.sceneNormalMSAA = VulkanImage(
                allocator, device, width, height, SCENE_NORMAL_FORMAT,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT, msaaSamples);
            targets.sceneDepthMSAA = VulkanImage(
                allocator, device, width, height, SCENE_DEPTH_FORMAT,
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, msaaSamples);
        }

        targets.sceneColor = VulkanImage(
            allocator, device, width, height, SCENE_COLOR_FORMAT,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT);
        targets.sceneNormal = VulkanImage(
            allocator, device, width, height, SCENE_NORMAL_FORMAT,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT);

        for (size_t i = 0; i < targets.reflectionTerms.size(); ++i) {
            targets.reflectionTerms[i] = VulkanImage(
                allocator, device, width, height, SCENE_COLOR_FORMAT,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
            if (useMSAA) {
                targets.reflectionTermsMSAA[i] = VulkanImage(
                    allocator, device, width, height, SCENE_COLOR_FORMAT,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT, msaaSamples);
            }
        }

        VkImageCreateInfo refInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        refInfo.imageType = VK_IMAGE_TYPE_2D;
        refInfo.extent = {width, height, 1};
        refInfo.mipLevels = targets.refractionMipLevels;
        refInfo.arrayLayers = 1;
        refInfo.format = SCENE_COLOR_FORMAT;
        refInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        refInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        refInfo.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        refInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        refInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        VmaAllocationCreateInfo allocInfo{};
        allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
        targets.refraction.allocator = allocator;
        targets.refraction.device = device;
        if (vmaCreateImage(
                allocator,
                &refInfo,
                &allocInfo,
                &targets.refraction.handle,
                &targets.refraction.allocation,
                nullptr) != VK_SUCCESS) {
            return false;
        }

        VkCommandBuffer refractionInitCmd = beginSingleTimeCommands();
        transitionImageLayout(
            refractionInitCmd,
            targets.refraction.handle,
            refInfo.format,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            targets.refractionMipLevels,
            1);
        VkClearColorValue clearColor{};
        VkImageSubresourceRange refractionRange{
            VK_IMAGE_ASPECT_COLOR_BIT, 0, targets.refractionMipLevels, 0, 1
        };
        vkCmdClearColorImage(
            refractionInitCmd,
            targets.refraction.handle,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            &clearColor,
            1,
            &refractionRange);
        transitionImageLayout(
            refractionInitCmd,
            targets.refraction.handle,
            refInfo.format,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            targets.refractionMipLevels,
            1);
        endSingleTimeCommands(refractionInitCmd);

        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = targets.refraction.handle;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = SCENE_COLOR_FORMAT;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.baseMipLevel = 0;
        viewInfo.subresourceRange.levelCount = targets.refractionMipLevels;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount = 1;
        if (vkCreateImageView(device, &viewInfo, nullptr, &targets.refractionView) != VK_SUCCESS) return false;

        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = VK_FILTER_LINEAR;
        samplerInfo.minFilter = VK_FILTER_LINEAR;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.maxLod = static_cast<float>(targets.refractionMipLevels);
        if (vkCreateSampler(device, &samplerInfo, nullptr, &targets.refractionSampler) != VK_SUCCESS) return false;

        targets.finalColor = VulkanImage(
            allocator, device, width, height, VK_FORMAT_R8G8B8A8_SRGB,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT);
        transitionImageLayout(
            targets.finalColor.handle,
            VK_FORMAT_R8G8B8A8_SRGB,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

        targets.sceneDepth = VulkanImage(
            allocator, device, width, height, SCENE_DEPTH_FORMAT,
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_IMAGE_ASPECT_DEPTH_BIT);

        // Phase 11G Hi-Z pyramid: full-resolution minimum-depth chain (reversed Z).
        targets.hiZMipLevels = static_cast<uint32_t>(std::floor(std::log2(std::max(1u, std::max(width, height))))) + 1u;
        targets.hiZDepth = VulkanImage(
            allocator, device, width, height, VK_FORMAT_R32_SFLOAT,
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT, VK_SAMPLE_COUNT_1_BIT, targets.hiZMipLevels);
        targets.hiZStorageViews.assign(targets.hiZMipLevels, VK_NULL_HANDLE);
        for (uint32_t level = 0; level < targets.hiZMipLevels; ++level) {
            VkImageViewCreateInfo mipView{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            mipView.image = targets.hiZDepth.handle;
            mipView.viewType = VK_IMAGE_VIEW_TYPE_2D;
            mipView.format = VK_FORMAT_R32_SFLOAT;
            mipView.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            mipView.subresourceRange.baseMipLevel = level;
            mipView.subresourceRange.levelCount = 1;
            mipView.subresourceRange.baseArrayLayer = 0;
            mipView.subresourceRange.layerCount = 1;
            if (vkCreateImageView(device, &mipView, nullptr, &targets.hiZStorageViews[level]) != VK_SUCCESS)
                return false;
        }
        const VkDescriptorPoolSize hiZPoolSizes[2] = {
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, targets.hiZMipLevels},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, targets.hiZMipLevels}
        };
        VkDescriptorPoolCreateInfo hiZPoolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        hiZPoolInfo.maxSets = targets.hiZMipLevels;
        hiZPoolInfo.poolSizeCount = 2;
        hiZPoolInfo.pPoolSizes = hiZPoolSizes;
        if (vkCreateDescriptorPool(device, &hiZPoolInfo, nullptr, &targets.hiZDescriptorPool) != VK_SUCCESS)
            return false;
        targets.hiZDescriptorSets.resize(targets.hiZMipLevels, VK_NULL_HANDLE);
        std::vector<VkDescriptorSetLayout> hiZLayouts(targets.hiZMipLevels, groveHiZDescriptorSetLayout);
        VkDescriptorSetAllocateInfo hiZAlloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        hiZAlloc.descriptorPool = targets.hiZDescriptorPool;
        hiZAlloc.descriptorSetCount = targets.hiZMipLevels;
        hiZAlloc.pSetLayouts = hiZLayouts.data();
        if (vkAllocateDescriptorSets(device, &hiZAlloc, targets.hiZDescriptorSets.data()) != VK_SUCCESS)
            return false;
        for (uint32_t level = 0; level < targets.hiZMipLevels; ++level) {
            VkDescriptorImageInfo sourceInfo{};
            sourceInfo.imageLayout = level == 0
                ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL;
            sourceInfo.imageView = level == 0 ? targets.sceneDepth.view : targets.hiZStorageViews[level - 1];
            sourceInfo.sampler = textureSampler;
            VkDescriptorImageInfo destInfo{};
            destInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            destInfo.imageView = targets.hiZStorageViews[level];
            const VkWriteDescriptorSet writes[2] = {
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, targets.hiZDescriptorSets[level], 0, 0, 1,
                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &sourceInfo, nullptr, nullptr},
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, targets.hiZDescriptorSets[level], 1, 0, 1,
                    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &destInfo, nullptr, nullptr}
            };
            vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
        }

        VkCommandBuffer sceneInitCmd = beginSingleTimeCommands();
        for (size_t i = 0; i < targets.reflectionTerms.size(); ++i) {
            transitionSceneImage(
                sceneInitCmd, targets.reflectionTerms[i].handle, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            if (useMSAA) {
                transitionSceneImage(
                    sceneInitCmd, targets.reflectionTermsMSAA[i].handle, VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            }
        }
        transitionSceneImage(
            sceneInitCmd, targets.sceneColor.handle, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transitionSceneImage(
            sceneInitCmd, targets.sceneNormal.handle, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transitionSceneImage(
            sceneInitCmd, targets.sceneDepth.handle, VK_IMAGE_ASPECT_DEPTH_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transitionSceneImage(
            sceneInitCmd, targets.hiZDepth.handle, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
            0, targets.hiZMipLevels);

        if (useMSAA) {
            transitionSceneImage(
                sceneInitCmd, targets.sceneColorMSAA.handle, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            transitionSceneImage(
                sceneInitCmd, targets.sceneNormalMSAA.handle, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            transitionSceneImage(
                sceneInitCmd, targets.sceneDepthMSAA.handle, VK_IMAGE_ASPECT_DEPTH_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                DEPTH_TEST_STAGES, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
        }
        endSingleTimeCommands(sceneInitCmd);

        VkFramebufferCreateInfo compositeFbInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        compositeFbInfo.renderPass = compositeRenderPass;
        compositeFbInfo.attachmentCount = 1;
        compositeFbInfo.pAttachments = &targets.finalColor.view;
        compositeFbInfo.width = width;
        compositeFbInfo.height = height;
        compositeFbInfo.layers = 1;
        if (vkCreateFramebuffer(device, &compositeFbInfo, nullptr, &targets.finalFramebuffer) != VK_SUCCESS) return false;

        VkSamplerCreateInfo viewportSamplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        viewportSamplerInfo.magFilter = VK_FILTER_LINEAR;
        viewportSamplerInfo.minFilter = VK_FILTER_LINEAR;
        viewportSamplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        viewportSamplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        viewportSamplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        viewportSamplerInfo.anisotropyEnable = VK_FALSE;
        viewportSamplerInfo.maxAnisotropy = 1.0f;
        viewportSamplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        return vkCreateSampler(device, &viewportSamplerInfo, nullptr, &targets.sampler) == VK_SUCCESS;
    }

    void RenderingServer::updateCompositeDescriptors(ViewRenderTargets& targets) {
        if (targets.sceneColor.view == VK_NULL_HANDLE || targets.bloom.view == VK_NULL_HANDLE) {
            return;
        }

        std::array<VkDescriptorImageInfo, 2> compositeInfos{};
        compositeInfos[0] = {
            targets.sampler,
            targets.sceneColor.view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
        };
        compositeInfos[1] = {
            targets.sampler,
            targets.bloom.view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
        };
        VkWriteDescriptorSet postWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        postWrite.dstSet = targets.compositeDescriptorSet;
        postWrite.dstBinding = 0;
        postWrite.dstArrayElement = 0;
        postWrite.descriptorCount = static_cast<uint32_t>(compositeInfos.size());
        postWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        postWrite.pImageInfo = compositeInfos.data();
        vkUpdateDescriptorSets(device, 1, &postWrite, 0, nullptr);
    }

    void RenderingServer::updateSSRDescriptors(ViewRenderTargets& targets) {
        if (targets.sceneColor.view == VK_NULL_HANDLE ||
            targets.sceneNormal.view == VK_NULL_HANDLE ||
            targets.sceneDepth.view == VK_NULL_HANDLE) {
            return;
        }

        const auto readOnly = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        const VkDescriptorImageInfo ssrInfos[] = {
            {targets.sampler, targets.sceneColor.view, readOnly},
            {targets.sampler, targets.sceneNormal.view, readOnly},
            {targets.sampler, targets.sceneDepth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
            {targets.sampler, targets.reflectionTerms[0].view, readOnly},
            {targets.sampler, targets.reflectionTerms[1].view, readOnly},
            {targets.sampler, targets.ssr.view, readOnly}
        };
        std::array<VkWriteDescriptorSet, std::size(ssrInfos)> writes{};
        for (uint32_t i = 0; i < writes.size(); ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = targets.ssrDescriptorSet;
            writes[i].dstBinding = i;
            writes[i].dstArrayElement = 0;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].pImageInfo = &ssrInfos[i];
        }

        vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
    }

    bool RenderingServer::createBloomResources(ViewRenderTargets& targets) {
        const uint32_t width = targets.extent.width / 4;
        const uint32_t height = targets.extent.height / 4;

        targets.bloom = VulkanImage(
            allocator, device, width, height, VK_FORMAT_R8G8B8A8_SRGB,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT);
        transitionImageLayout(
            targets.bloom.handle,
            VK_FORMAT_R8G8B8A8_SRGB,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);


        VkFramebufferCreateInfo framebufferInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        framebufferInfo.renderPass = bloomRenderPass;
        framebufferInfo.attachmentCount = 1;
        framebufferInfo.pAttachments = &targets.bloom.view;
        framebufferInfo.width = width;
        framebufferInfo.height = height;
        framebufferInfo.layers = 1;
        return vkCreateFramebuffer(device, &framebufferInfo, nullptr, &targets.bloomFramebuffer) == VK_SUCCESS;
    }
    void RenderingServer::destroyViewRenderTargets(ViewRenderTargets& targets) {
        unregisterViewportTextures(targets);
        if (targets.bloomFramebuffer != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(device, targets.bloomFramebuffer, nullptr);
            targets.bloomFramebuffer = VK_NULL_HANDLE;
        }
        if (targets.finalFramebuffer != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(device, targets.finalFramebuffer, nullptr);
            targets.finalFramebuffer = VK_NULL_HANDLE;
        }

        if (targets.refractionView != VK_NULL_HANDLE) {
            vkDestroyImageView(device, targets.refractionView, nullptr);
            targets.refractionView = VK_NULL_HANDLE;
        }
        if (targets.refractionSampler != VK_NULL_HANDLE) {
            vkDestroySampler(device, targets.refractionSampler, nullptr);
            targets.refractionSampler = VK_NULL_HANDLE;
        }
        if (targets.sampler != VK_NULL_HANDLE) {
            vkDestroySampler(device, targets.sampler, nullptr);
            targets.sampler = VK_NULL_HANDLE;
        }
        for (VkImageView view : targets.hiZStorageViews) {
            if (view != VK_NULL_HANDLE) vkDestroyImageView(device, view, nullptr);
        }
        targets.hiZStorageViews.clear();
        targets.hiZDescriptorSets.clear();
        if (targets.hiZDescriptorPool != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device, targets.hiZDescriptorPool, nullptr);
            targets.hiZDescriptorPool = VK_NULL_HANDLE;
        }
        targets.hiZDepth.destroy();
        targets.hiZMipLevels = 1;

        targets.refraction.destroy();
        targets.sceneColor.destroy();
        targets.sceneNormal.destroy();
        targets.sceneDepth.destroy();
        targets.sceneColorMSAA.destroy();
        targets.sceneNormalMSAA.destroy();
        targets.sceneDepthMSAA.destroy();
        for (auto& image : targets.reflectionTerms) image.destroy();
        for (auto& image : targets.reflectionTermsMSAA) image.destroy();
        targets.bloom.destroy();
        targets.finalColor.destroy();
        targets.ssr.destroy();

        targets.extent = {};
        targets.refractionMipLevels = 1;
    }

    void RenderingServer::SetTagEditorConfig(bool isTagEditor, const std::string& projectRoot) {
        if (presentation) presentation->SetTagEditorMode(isTagEditor);
        SetProjectConfig(projectRoot);
    }

    void RenderingServer::SetProjectConfig(const std::string& projectRoot) {
        const std::string activeRoot = VirtualFileSystem::Get().GetProjectRoot();
        if (!projectRoot.empty() && projectRoot != activeRoot) {
            std::cerr << "[Rendering] Ignoring mismatched project root '" << projectRoot
                      << "'; using active VFS project root.\n";
        }
        const std::string& root = activeRoot;
        if (presentation) presentation->SetProjectRoot(root);
        renderProjectRoot = root;
        retroSettings = ConfigManager::loadRetroRendering(root);
        shadowSettings = root.empty() ? ShadowSettings{} : ConfigManager::loadShadowSettings(root, config.shadowDistance);
        if (root.empty()) shadowSettings.rectangleDistance = config.shadowDistance;
        if (!SetMaterialTextureFiltering(root.empty() ? TextureFiltering{} : ConfigManager::loadTextureFiltering(root))) {
            std::cerr << "[Rendering] Failed to apply project texture filtering\n";
        }
    }

    void RenderingServer::PrepareProjectChange() {
        if (presentation) presentation->PrepareProjectChange();
    }

    void RenderingServer::WaitForGpuIdle() {
        if (device == VK_NULL_HANDLE) return;
        std::lock_guard<std::mutex> lock(queueMutex);
        if (vkDeviceWaitIdle(device) == VK_SUCCESS)
            finishProjectSubmissions();
    }

    void RenderingServer::clearImGuiTextureCache() {
        for (const auto& entry : imGuiTextureCache) {
            if (entry.second != VK_NULL_HANDLE) presentation->UnregisterTexture(entry.second);
        }
        imGuiTextureCache.clear();
    }

    void RenderingServer::updateSkyDescriptors() {
        if (skyImage.view == VK_NULL_HANDLE) return;
        for (VkDescriptorSet set : mainRenderView.frames.sceneDescriptorSets) {
            VkDescriptorImageInfo skyInfo{};
            skyInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            skyInfo.imageView = skyImage.view;
            skyInfo.sampler = skySampler;

            VkWriteDescriptorSet skyWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            skyWrite.dstSet = set;
            skyWrite.dstBinding = 1;
            skyWrite.dstArrayElement = 0;
            skyWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            skyWrite.descriptorCount = 1;
            skyWrite.pImageInfo = &skyInfo;

            VkWriteDescriptorSet irradianceWrite = skyWrite;
            irradianceWrite.dstBinding = 6;
            irradianceWrite.pImageInfo = &skyInfo;

            VkDescriptorImageInfo reflectionInfo = skyInfo;
            reflectionInfo.sampler = textureSampler;
            VkWriteDescriptorSet reflectionWrite = skyWrite;
            reflectionWrite.dstBinding = 7;
            reflectionWrite.pImageInfo = &reflectionInfo;

            const VkWriteDescriptorSet writes[] = {skyWrite, irradianceWrite, reflectionWrite};
            vkUpdateDescriptorSets(device, 3, writes, 0, nullptr);
        }
    }

    bool RenderingServer::installDefaultSky() {
        uint8_t dummyPixels[48] = {0};
        TextureResource skyCubemap = UploadCubemap(dummyPixels, sizeof(dummyPixels), 1, 1, 1);
        if (skyCubemap.image.handle == VK_NULL_HANDLE || skyCubemap.image.view == VK_NULL_HANDLE) {
            std::cerr << "[Fatal] Engine could not generate dummy sky cubemap!" << std::endl;
            return false;
        }
        VulkanImage previousSky = std::move(skyImage);
        skyImage = std::move(skyCubemap.image);
        skyIsDefault = true;
        updateSkyDescriptors();
        previousSky.destroy();
        return true;
    }

    RenderingServer::ProjectResourceStats RenderingServer::GetProjectResourceStats() const {
        ProjectResourceStats stats{};
        for (const auto& texture : textureBank) {
            if (texture.image.handle != VK_NULL_HANDLE || texture.image.view != VK_NULL_HANDLE) ++stats.textureBankEntries;
        }
        stats.textureMapEntries = textureMap.size();
        stats.textureCacheEntries = cache.textures.size();
        stats.meshCacheEntries = cache.meshes.size();
        stats.meshMapEntries = meshMap.size();
        stats.meshEntries = meshes.size();
        stats.externalMaterialTextureEntries = cache.externalMaterialTextures.size();
        stats.imguiTextureEntries = imGuiTextureCache.size();
        stats.projectMaterials = projectMaterials.size();
        stats.projectPrograms = projectPrograms.size();
        for (const auto& [key, program] : projectPrograms)
            stats.projectPipelines += program.pipelines.size();
        stats.retiredProjectResources = projectRetirements.size();
        stats.groveSpecies = groveSpeciesCache.size();
        for (const auto& [key, species] : groveSpeciesCache) stats.groveMeshes += species.meshes.size();
        if (grovePreview) {
            stats.grovePreview = true;
            stats.grovePreviewWidth = grovePreview->requestedWidth;
            stats.grovePreviewHeight = grovePreview->requestedHeight;
            stats.grovePreviewResizes = grovePreview->resizeCount;
        }
        stats.materialSphere = materialSphere != nullptr;
        stats.materialTexturePreview = materialTexturePreview != nullptr;
        stats.skyDefault = skyIsDefault;
        return stats;
    }

    void RenderingServer::ReleaseProjectResources() {
        if (device == VK_NULL_HANDLE) return;
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            vkDeviceWaitIdle(device);
        }

        billboardMaterials.fill({});
        destroyProjectMaterials();
        destroyAuxiliaryView();

        if (presentation) presentation->ReleaseProjectResources();
        clearImGuiTextureCache();
        destroyMaterialSphere();
        destroyGrovePreview();
        destroyMaterialTexturePreviews();

        std::vector<TextureResource> oldTextures;
        oldTextures.swap(textureBank);
        textureBank.resize(MAX_TEXTURES);
        textureMap.clear();
        cache.textures.clear();
        groveSpeciesCache.clear();
        groveCullState = {};
        groveCullScene = nullptr;
        groveStats = {};
        planetChunkStreamers.clear();
        planetChunkResources.clear();
        planetFrameOverrides.clear();
        activePlanetOverride = InvalidPlanetId;
        planetChunkRetirements.clear();
        planetStats = {};
        cache.meshes.clear();
        cache.externalMaterialTextures.clear();
        meshMap.clear();
        meshes.clear();
        freeProceduralMeshSlots.clear();
        freeProceduralMeshCount = 0;
        materialBank.clear();
        materialMap.clear();
        waterTextureID = 0;

        // Restore valid default bindings before destroying the old image views.
        updateMaterialTextureDescriptors(mainRenderView.frames.sceneDescriptorSets);
        for (auto& texture : oldTextures) texture.image.destroy();
        oldTextures.clear();

        installDefaultSky();
        renderProjectRoot.clear();
    }
    

    // --------------------------------------------------------------------
    // SERVER JANITOR LOOP
    // --------------------------------------------------------------------

    void RenderingServer::initializePresentation() {
        const auto indices = findQueueFamilies(physicalDevice);
        presentation->Initialize(this, window, instance, physicalDevice, device, graphicsQueue,
                                 indices.graphicsFamily.value(), renderPass, static_cast<uint32_t>(swapChainImages.size()));
        presentationInitialized = true;
    }

    void RenderingServer::recreateSwapChain(SDL_Window* window) {
        int width = 0;
        int height = 0;
        SDL_Vulkan_GetDrawableSize(window, &width, &height);
        if (width == 0 || height == 0) return;

        {
            std::lock_guard<std::mutex> lock(queueMutex);
            if (vkDeviceWaitIdle(device) != VK_SUCCESS)
                throw std::runtime_error("Failed to wait for Vulkan before recreating the swapchain");
            finishProjectSubmissions();
        }
        const VkFormat oldFormat = swapChainImageFormat;
        const size_t oldCount = swapChainImages.size();
        cleanupSwapChain();

        if (!createSwapChain() || !createImageViews()) throw std::runtime_error("Failed to recreate the swapchain");
        const bool formatChanged = oldFormat != swapChainImageFormat;
        const bool countChanged = oldCount != swapChainImages.size();
        if (presentation && (formatChanged || countChanged)) {
            presentation->PrepareProjectChange();
            destroyAuxiliaryView();
            clearImGuiTextureCache();
            destroyMaterialSphere();
            destroyGrovePreview();
            destroyMaterialTexturePreviews();
            presentation->Shutdown(device);
            presentationInitialized = false;
        }
        if (formatChanged) {
            vkDestroyPipeline(device, presentPipeline, nullptr);
            presentPipeline = VK_NULL_HANDLE;
            vkDestroyRenderPass(device, renderPass, nullptr);
            renderPass = VK_NULL_HANDLE;
            if (!createRenderPass() || (!presentation && !createPresentPipeline())) {
                throw std::runtime_error("Failed to rebuild the swapchain presentation pipeline");
            }
        }
        if (!createRenderFinishedSemaphores()) {
            throw std::runtime_error("Failed to rebuild image-indexed presentation semaphores");
        }
        if (presentation && !presentationInitialized) initializePresentation();
        if (!createFramebuffers() || !rebuildViewportTargets(viewportRenderExtent(retroSettings))) {
            throw std::runtime_error("Failed to rebuild the 3D viewport after swapchain resize");
        }
    }

    int RenderingServer::GetRetroRenderHeight() const {
        if (!retroSettings.enabled) return 0;
        const auto height = mainRenderView.targets.extent.height;
        return static_cast<int>(height ? height : retroSettings.renderHeight);
    }

    VkExtent2D RenderingServer::viewportRenderExtent(const RetroRenderingSettings& settings) const {
        if (!settings.enabled) return swapChainExtent;
        const glm::vec2 viewport = presentation ? presentation->GetViewportSize() : glm::vec2(0.0f);
        const float aspect = viewport.x > 0 && viewport.y > 0 ? viewport.x / viewport.y
            : static_cast<float>(swapChainExtent.width) / swapChainExtent.height;
        const float height = std::min({static_cast<float>(settings.renderHeight),
            static_cast<float>(swapChainExtent.height), swapChainExtent.width / aspect});
        // Bloom is quarter-resolution and must retain at least one pixel.
        return {std::max(4u, static_cast<uint32_t>(std::lround(height * aspect))),
            std::max(4u, static_cast<uint32_t>(std::lround(height)))};
    }

    void RenderingServer::registerViewportTextures(ViewRenderTargets& targets) {
        if (presentation) {
            targets.imguiDescriptorSet = presentation->RegisterTexture(targets.sampler, targets.finalColor.view);
            targets.imguiNearestDescriptorSet = presentation->RegisterTexture(nearestPresentationSampler, targets.finalColor.view);
            return;
        }
        const VkDescriptorImageInfo images[] = {
            {targets.sampler, targets.finalColor.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {nearestPresentationSampler, targets.finalColor.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
        };
        const VkWriteDescriptorSet writes[] = {
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, presentSets[0], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &images[0], nullptr, nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, presentSets[1], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &images[1], nullptr, nullptr}
        };
        vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
    }

    void RenderingServer::unregisterViewportTextures(ViewRenderTargets& targets) {
        for (auto* set : {&targets.imguiDescriptorSet, &targets.imguiNearestDescriptorSet}) {
            if (*set != VK_NULL_HANDLE) {
                presentation->UnregisterTexture(*set);
                *set = VK_NULL_HANDLE;
            }
        }
    }

    bool RenderingServer::rebuildViewportTargets(VkExtent2D extent) {
        auto& targets = mainRenderView.targets;
        destroyViewRenderTargets(targets);
        targets.extent = extent;
        if (!createViewportResources(targets) || !createSSRResources(targets) || !createBloomResources(targets)) {
            return false;
        }
        updateSSRDescriptors(targets);
        updateCompositeDescriptors(targets);
        updateSceneTargetDescriptors(mainRenderView.frames, targets);
        registerViewportTextures(targets);
        std::cout << "[Rendering] 3D target: " << extent.width << "x" << extent.height << '\n';
        return true;
    }

    void RenderingServer::updateSceneTargetDescriptors(const ViewFrameResources& frameResources,
                                                        const ViewRenderTargets& targets) {
        for (VkDescriptorSet set : frameResources.sceneDescriptorSets) {
            VkDescriptorImageInfo refractionInfo{};
            refractionInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            refractionInfo.imageView = targets.refractionView;
            refractionInfo.sampler = targets.refractionSampler;

            VkWriteDescriptorSet refractionWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            refractionWrite.dstSet = set;
            refractionWrite.dstBinding = 5;
            refractionWrite.dstArrayElement = 0;
            refractionWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            refractionWrite.descriptorCount = 1;
            refractionWrite.pImageInfo = &refractionInfo;

            VkDescriptorImageInfo depthInfo{};
            depthInfo.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
            depthInfo.imageView = targets.sceneDepth.view;
            depthInfo.sampler = targets.sampler;

            VkWriteDescriptorSet depthWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            depthWrite.dstSet = set;
            depthWrite.dstBinding = 9;
            depthWrite.dstArrayElement = 0;
            depthWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            depthWrite.descriptorCount = 1;
            depthWrite.pImageInfo = &depthInfo;

            VkDescriptorImageInfo hiZInfo{};
            hiZInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            hiZInfo.imageView = targets.hiZDepth.view;
            hiZInfo.sampler = targets.sampler;
            VkWriteDescriptorSet hiZWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            hiZWrite.dstSet = set;
            hiZWrite.dstBinding = 21;
            hiZWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            hiZWrite.descriptorCount = 1;
            hiZWrite.pImageInfo = &hiZInfo;

            const VkWriteDescriptorSet recreatedImageWrites[] = {refractionWrite, depthWrite, hiZWrite};
            vkUpdateDescriptorSets(device, 3, recreatedImageWrites, 0, nullptr);
        }
    }

    void RenderingServer::cleanupSwapChain() {
        destroyViewRenderTargets(mainRenderView.targets);

        for (auto framebuffer : swapChainFramebuffers) {
            vkDestroyFramebuffer(device, framebuffer, nullptr);
        }
        swapChainFramebuffers.clear();

        for (auto imageView : swapChainImageViews) {
            vkDestroyImageView(device, imageView, nullptr);
        }
        swapChainImageViews.clear();
        if (swapChain != VK_NULL_HANDLE) {
            vkDestroySwapchainKHR(device, swapChain, nullptr);
            swapChain = VK_NULL_HANDLE;
        }

    }

    void RenderingServer::SetVSyncEnabled(bool enabled) {
        if (vsyncEnabled == enabled) return;
        vsyncEnabled = enabled;
        if (device != VK_NULL_HANDLE && swapChain != VK_NULL_HANDLE && window != nullptr) {
            recreateSwapChain(window);
        }
    }

    void RenderingServer::SetMSAASamples(VkSampleCountFlagBits newSamples) {

        if (msaaSamples == newSamples) return;

        {
            std::lock_guard<std::mutex> lock(queueMutex);
            if (vkDeviceWaitIdle(device) != VK_SUCCESS)
                throw std::runtime_error("Failed to wait for Vulkan before rebuilding MSAA pipelines");
            finishProjectSubmissions();
        }

        msaaSamples = newSamples;

        if (graphicsPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, graphicsPipeline,nullptr); graphicsPipeline = VK_NULL_HANDLE; }
        if (skyPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, skyPipeline, nullptr); skyPipeline = VK_NULL_HANDLE; }
        if (rainPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, rainPipeline, nullptr); rainPipeline = VK_NULL_HANDLE; }
        if (cloudPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, cloudPipeline, nullptr); cloudPipeline = VK_NULL_HANDLE; }
        if (billboardPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, billboardPipeline, nullptr); billboardPipeline = VK_NULL_HANDLE; }
        if (opaquePipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, opaquePipeline, nullptr);opaquePipeline = VK_NULL_HANDLE; }
        if (foliagePipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, foliagePipeline, nullptr); foliagePipeline = VK_NULL_HANDLE; }
        if (foliageCulledPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, foliageCulledPipeline, nullptr); foliageCulledPipeline = VK_NULL_HANDLE; }
        if (grovePipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, grovePipeline, nullptr); grovePipeline = VK_NULL_HANDLE; }
        if (groveImpostorPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, groveImpostorPipeline, nullptr); groveImpostorPipeline = VK_NULL_HANDLE; }
        if (transparentPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, transparentPipeline, nullptr); transparentPipeline = VK_NULL_HANDLE; }
        if (waterPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, waterPipeline, nullptr); waterPipeline = VK_NULL_HANDLE; }
        if (outlinePipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, outlinePipeline, nullptr); outlinePipeline = VK_NULL_HANDLE; }
        vkDestroyPipeline(device, ssrResolvePipeline, nullptr);
        ssrResolvePipeline = VK_NULL_HANDLE;

        if (!rebuildViewportTargets(viewportRenderExtent(retroSettings)))
            throw std::runtime_error("Failed to rebuild offscreen MSAA targets");
        if (!createSSRPipeline(true)) throw std::runtime_error("Failed to rebuild the MSAA SSR resolve pipeline");
        if (!createGraphicsPipeline()) throw std::runtime_error("Failed to rebuild the MSAA scene pipelines");
        createMaterialPipeline(false);
        createGrovePipelines();
        createGroveImpostorPipeline();
        createFoliagePipelines();
        createMaterialPipeline(true);
        createWaterPipeline();
        if (presentation) createOutlinePipeline();
        for (auto& entry : projectPrograms) {
            auto& program = entry.second;
            if (program.pipelines.count(newSamples)) continue;
            VkPipeline pipeline = VK_NULL_HANDLE;
            const auto result = createProjectPipelineVariant(program, newSamples, pipeline);
            if (result == VK_SUCCESS)
                program.pipelines.emplace(newSamples, pipeline);
            else
                std::cerr << "[Project shaders] Could not build " << newSamples << "x MSAA pipeline for "
                          << program.key.fragmentShader << " (VkResult " << result << ")\n";
        }

        std::cout << "[Engine] MSAA successfully changed to " << newSamples << " samples." << std::endl;
    }

    void RenderingServer::shutdown() {
                
        if (device != VK_NULL_HANDLE) {
            
            // Lock the queue so background threads can't submit while Vulkan is spinning down.
            {
                std::lock_guard<std::mutex> lock(queueMutex);
                vkDeviceWaitIdle(device);
            planetChunkStreamers.clear();
            planetChunkResources.clear();
            planetFrameOverrides.clear();
            activePlanetOverride = InvalidPlanetId;
            planetChunkRetirements.clear();
            planetStats = {};
            meshes.clear();
            freeProceduralMeshSlots.clear();
            freeProceduralMeshCount = 0;
            groveSpeciesCache.clear();
            groveCullState = {};
            groveCullScene = nullptr;
            groveStats = {};
            }


            destroyGrovePreview();
            destroyProjectMaterials();

            destroyAuxiliaryView();
            destroyPresentResources();
            clearImGuiTextureCache();
            unregisterViewportTextures(mainRenderView.targets);
            destroyMaterialSphere();
            destroyMaterialTexturePreviews();

            // 1. DESTROY TOP LEVEL
            if (presentationInitialized) {
                presentation->Shutdown(device);
                presentationInitialized = false;
            }
            destroyViewFrameResources(mainRenderView.frames);
            billboardMaterials.fill({});
                    
            // 2. DESTROY PIPELINES (With Null Checks!)
            if (skyPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, skyPipeline, nullptr);
            if (rainPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, rainPipeline, nullptr);
            if (cloudPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, cloudPipeline, nullptr);
            if (billboardPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, billboardPipeline, nullptr);
            if (cloudAtlasPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, cloudAtlasPipeline, nullptr);
            if (graphicsPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, graphicsPipeline, nullptr);
            if (transparentPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, transparentPipeline, nullptr);
            if (opaquePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, opaquePipeline, nullptr);
            if (grovePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, grovePipeline, nullptr);
            if (groveImpostorPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, groveImpostorPipeline, nullptr);
            if (groveShadowPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, groveShadowPipeline, nullptr);
            if (groveAreaShadowPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, groveAreaShadowPipeline, nullptr);
            if (groveShadowMaskPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, groveShadowMaskPipeline, nullptr);
            if (groveAreaShadowMaskPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, groveAreaShadowMaskPipeline, nullptr);
            if (groveCullPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, groveCullPipeline, nullptr);
            if (groveHiZPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, groveHiZPipeline, nullptr);
            if (foliagePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, foliagePipeline, nullptr);
            if (foliageCulledPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, foliageCulledPipeline, nullptr);
            if (foliageShadowPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, foliageShadowPipeline, nullptr);
            if (waterPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, waterPipeline, nullptr);
            if (bloomPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, bloomPipeline, nullptr);
            if (compositePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, compositePipeline, nullptr);
            if (shadowPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, shadowPipeline, nullptr);
            if (shadowMaskPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, shadowMaskPipeline, nullptr);
            if (areaShadowPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, areaShadowPipeline, nullptr);
            if (areaShadowMaskPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, areaShadowMaskPipeline, nullptr);
            if (areaFoliageShadowPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, areaFoliageShadowPipeline, nullptr);
            if (ssrPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, ssrPipeline, nullptr);
            if (ssrResolvePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, ssrResolvePipeline, nullptr);
            if (equirectToCubePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, equirectToCubePipeline, nullptr);
            if (outlinePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, outlinePipeline, nullptr);
            if (pipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
            if (compositePipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, compositePipelineLayout, nullptr);
            if (shadowPipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, shadowPipelineLayout, nullptr);
            if (foliageShadowPipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, foliageShadowPipelineLayout, nullptr);
            if (ssrPipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, ssrPipelineLayout, nullptr);
            if (computePipelineLayout != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device, computePipelineLayout, nullptr); computePipelineLayout = VK_NULL_HANDLE; }
            if (groveCullPipelineLayout != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device, groveCullPipelineLayout, nullptr); groveCullPipelineLayout = VK_NULL_HANDLE; }
            if (groveHiZPipelineLayout != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device, groveHiZPipelineLayout, nullptr); groveHiZPipelineLayout = VK_NULL_HANDLE; }
            if (postProcessLayout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, postProcessLayout, nullptr);
            if (ssrDescriptorLayout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, ssrDescriptorLayout, nullptr);
            if (projectDescriptorSetLayout != VK_NULL_HANDLE) {
                vkDestroyDescriptorSetLayout(device, projectDescriptorSetLayout, nullptr);
                projectDescriptorSetLayout = VK_NULL_HANDLE;
            }
            if (computeDescriptorLayout != VK_NULL_HANDLE) { vkDestroyDescriptorSetLayout(device, computeDescriptorLayout, nullptr); computeDescriptorLayout = VK_NULL_HANDLE; }
            if (descriptorSetLayout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, descriptorSetLayout, nullptr);
            if (groveHiZDescriptorSetLayout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, groveHiZDescriptorSetLayout, nullptr);
            // 3. DESTROY SHADOWS
            for (auto fb : shadowFramebuffers) {
                if (fb != VK_NULL_HANDLE) vkDestroyFramebuffer(device, fb, nullptr);
            }
            shadowFramebuffers.clear();
            if (shadowRenderPass != VK_NULL_HANDLE) vkDestroyRenderPass(device, shadowRenderPass, nullptr);
            for (auto view : shadowCascadeViews) {
                if (view != VK_NULL_HANDLE) vkDestroyImageView(device, view, nullptr);
            }
            shadowCascadeViews.clear();
            if (shadowImageView != VK_NULL_HANDLE) vkDestroyImageView(device, shadowImageView, nullptr);
            if (shadowSampler != VK_NULL_HANDLE) vkDestroySampler(device, shadowSampler, nullptr);
            shadowImage.destroy();
            
            // 4. DESTROY EVERY SINGLE IMAGE
            skyImage.destroy();
            if (cloudAtlasAttachment != VK_NULL_HANDLE) vkDestroyImageView(device, cloudAtlasAttachment, nullptr);
            if (cloudAtlasSampler != VK_NULL_HANDLE) vkDestroySampler(device, cloudAtlasSampler, nullptr);
            cloudLightingAtlas.destroy();
            mtsdfAtlasImage.destroy(); // Automatically destroys mtsdfAtlasView for you!
            if (mtsdfAtlasSampler != VK_NULL_HANDLE) vkDestroySampler(device, mtsdfAtlasSampler, nullptr);
            textureImage.destroy(); 
            positionBakeImage.destroy(); 
            normalBakeImage.destroy(); 
                    
            // 5. DESTROY BUFFERS
            cloudCardIndices.destroy();
            counterBuffer.destroy();
            stagingVertBuffer.destroy();
            stagingIndexBuffer.destroy();
        
            for (auto& tex : textureBank) tex.image.destroy();
            textureBank.clear();
            textureMap.clear();
            cache.textures.clear();
            cache.meshes.clear();
            cache.externalMaterialTextures.clear();
            meshMap.clear();
            materialBank.clear();
            materialMap.clear();
        
            if (bakePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, bakePipeline, nullptr);
            if (bakePipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, bakePipelineLayout, nullptr);
            if (bakeFramebuffer != VK_NULL_HANDLE) vkDestroyFramebuffer(device, bakeFramebuffer, nullptr);
            if (bakeRenderPass != VK_NULL_HANDLE) vkDestroyRenderPass(device, bakeRenderPass, nullptr);
            if (textureSampler != VK_NULL_HANDLE) vkDestroySampler(device, textureSampler, nullptr);
            if (materialSampler != VK_NULL_HANDLE) vkDestroySampler(device, materialSampler, nullptr);
            if (nearestPresentationSampler != VK_NULL_HANDLE) vkDestroySampler(device, nearestPresentationSampler, nullptr);
            if (skySampler != VK_NULL_HANDLE) vkDestroySampler(device, skySampler, nullptr);
            if (descriptorPool != VK_NULL_HANDLE) vkDestroyDescriptorPool(device, descriptorPool, nullptr);
            if (projectDescriptorPool != VK_NULL_HANDLE) {
                vkDestroyDescriptorPool(device, projectDescriptorPool, nullptr);
                projectDescriptorPool = VK_NULL_HANDLE;
            }
            

        
            cleanupSwapChain();
            if (renderPass != VK_NULL_HANDLE) vkDestroyRenderPass(device, renderPass, nullptr);
            destroyPostProcessRenderPasses();
            
            for (const auto semaphore : renderFinishedSemaphores) vkDestroySemaphore(device, semaphore, nullptr);
            for (const auto semaphore : imageAvailableSemaphores) vkDestroySemaphore(device, semaphore, nullptr);
            for (size_t i = 0; i < inFlightFences.size(); i++) {
                if (inFlightFences[i] != VK_NULL_HANDLE) vkDestroyFence(device, inFlightFences[i], nullptr);
            }
            
            if (asyncCommandPool != VK_NULL_HANDLE) vkDestroyCommandPool(device, asyncCommandPool, nullptr);
            if (commandPool != VK_NULL_HANDLE) vkDestroyCommandPool(device, commandPool, nullptr);
        
            if (allocator != nullptr) {
                vmaDestroyAllocator(allocator);
                allocator = nullptr;
            }
        
            vkDestroyDevice(device, nullptr);
            device = VK_NULL_HANDLE;
        }
    
        // 6. THESE MUST ALWAYS RUN IF INSTANCE EXISTS
        if (instance != VK_NULL_HANDLE) {
            if (surface != VK_NULL_HANDLE) {
                vkDestroySurfaceKHR(instance, surface, nullptr);
                surface = VK_NULL_HANDLE;
            }
            
            if (debugMessenger != VK_NULL_HANDLE) {
                auto func = (PFN_vkDestroyDebugUtilsMessengerEXT) vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
                if (func != nullptr) func(instance, debugMessenger, nullptr);
                debugMessenger = VK_NULL_HANDLE;
            }
            
            vkDestroyInstance(instance, nullptr); 
            instance = VK_NULL_HANDLE;
        }
        
        std::cout << "[RenderingServer] Shutdown Complete." << std::endl;
    }
}

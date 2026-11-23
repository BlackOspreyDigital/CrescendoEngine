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
#include <set>
#include "scene/Scene.hpp"
#include <cstring>
#include <fstream>
#include <algorithm>
#include <iostream>
#include <string>
#include <vector>
#include "modules/image/ImageLoader.hpp"
#include <SDL2/SDL_vulkan.h>
#include <glm/common.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/intersect.hpp>       
#include <glm/gtx/matrix_decompose.hpp> 
#include "backends/imgui_impl_vulkan.h"
#include <vulkan/vulkan_core.h>  
#include "servers/display/DisplayServer.hpp"
#include "servers/rendering/RenderingServer.hpp"
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include "IO/ConfigManager.hpp"
#include "servers/rendering/IRenderer.hpp"
#include "servers/interface/CanvasRenderer.hpp"
#include "core/EnginePaths.hpp"

namespace Crescendo {
    namespace {
        constexpr VkFormat SCENE_COLOR_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;
        constexpr VkFormat SCENE_NORMAL_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;
        constexpr VkFormat SCENE_DEPTH_FORMAT = VK_FORMAT_D32_SFLOAT;
        constexpr std::array<VkFormat, 2> SCENE_COLOR_FORMATS = {
            SCENE_COLOR_FORMAT,
            SCENE_NORMAL_FORMAT
        };

        VkPipelineRenderingCreateInfo makeScenePipelineRenderingInfo() {
            VkPipelineRenderingCreateInfo renderingInfo{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
            renderingInfo.colorAttachmentCount = static_cast<uint32_t>(SCENE_COLOR_FORMATS.size());
            renderingInfo.pColorAttachmentFormats = SCENE_COLOR_FORMATS.data();
            renderingInfo.depthAttachmentFormat = SCENE_DEPTH_FORMAT;
            return renderingInfo;
        }
    }


    
    static std::vector<char> readFile(const std::string& filename) {
        std::ifstream file(filename, std::ios::ate | std::ios::binary);
        if (!file.is_open()) throw std::runtime_error("failed to open file: " + filename);
        size_t fileSize = (size_t) file.tellg();
        std::vector<char> buffer(fileSize);
        file.seekg(0);
        file.read(buffer.data(), fileSize);
        file.close();
        return buffer;
    }

    RenderingServer::RenderingServer() {
        // Empty! 
    }

    RenderingServer::~RenderingServer() {
        // Empty! The std::unique_ptr will automatically safely destroy the CanvasRenderer here 
        // because this file has the full #include "CanvasRenderer.hpp"! 
    }

    bool RenderingServer::initialize(DisplayServer* display) {
        this->display_ref = display;
        this->window = display->get_window(); 

        // 1. Load configuration from the conf folder!
        this->config = ConfigManager::loadConfig("conf/engine_settings.toml");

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
        if (!createDepthResources()) return false;
        if (!createTextureSampler()) return false;
        if (!createDescriptorSetLayout()) return false;
        if (!createDescriptorPool()) return false;
        createStorageBuffers(); 
        createFoliageStorageBuffers();
        if (!createShadowResources()) return false; 
        if (!createTextureImage()) return false; 
        createTextureImage("assets/textures/speakersymbol.png", speakerTexture);
        // ---------------------------------------------------------
        // 1. MOVING TO MODULES ( VOXELS & TERRAIN )
        // ---------------------------------------------------------

        // Voxels are sitting in a gray area at the moment, with the SDK refactor going on ( Aug / Sep ) we are putting a pin in the voxel systems to fix up the system architecture.
        // More will be available on the feat/voxel-systems

        // ---------------------------------------------------------
        // 2. FIRE THE LASER (Bake the Cubemap so skyImage exists!)
        // ---------------------------------------------------------

        // Default HDR is a 1x1 pitch-black dummy cubemap to satisfy vulkan descriptor requirements
        // 6 faces * 1 pixel per face * 4 channels (R16G16B16A16) = 48 bytes ( low impact on vram compared to heavy HDR )
        uint8_t dummyPixels[48] = {0}; 
        TextureResource skyCubemap = UploadCubemap(dummyPixels, sizeof(dummyPixels), 1, 1, 1);
        
        if (skyCubemap.image.handle != VK_NULL_HANDLE) {
             skyImage = std::move(skyCubemap.image);
        } else {
             std::cerr << "[Fatal] Engine could not generate dummy sky cubemap!" << std::endl;
             return false;
        }

        mainViewTargets.extent = swapChainExtent;
        if (!createViewportResources(mainViewTargets)) return false;
        if (!createViewFrameResources(mainViewFrameResources, mainViewTargets)) return false;
        if (!createAuxiliaryDescriptorSets(mainViewTargets)) return false;
        
        // --- UI & Viewport ---
        QueueFamilyIndices indices = findQueueFamilies(physicalDevice);
        editorUI.Initialize(this, this->window, instance, physicalDevice, device, graphicsQueue, indices.graphicsFamily.value(), renderPass, static_cast<uint32_t>(swapChainImages.size()));

        if (!createBloomResources(mainViewTargets)) return false;
        if (!createSSRResources(mainViewTargets)) return false;
        mainViewTargets.imguiDescriptorSet = ImGui_ImplVulkan_AddTexture(
            mainViewTargets.sampler,
            mainViewTargets.finalColor.view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

        // --- Graphics Pipelines ---
        if (!symbolServer.Initialize(
                device,
                SCENE_COLOR_FORMAT,
                SCENE_NORMAL_FORMAT,
                SCENE_DEPTH_FORMAT,
                msaaSamples,
                descriptorSetLayout,
                symbolTextureLayout)) {
            return false;
        }
        if (!createGraphicsPipeline()) return false;
        if (!createWaterPipeline()) return false;       
        if (!createTransparentPipeline()) return false;
        if (!createOpaquePipeline()) return false;
        if (!createFoliagePipelines()) return false;
        if (!createBloomPipeline()) return false;
        if (!createCompositePipeline()) return false;
        if (!createShadowPipeline()) return false;
        if (!createFoliageShadowPipeline()) return false;
        if (!createSSRPipeline()) return false;
        if (!createComputePipelines()) return false;

        // --- Bakerline ---
        if (!createBakeRenderPass()) return false;
        if (!createBakeFramebuffer()) return false;
        if (!createBakePipeline()) return false;
        
        // --- wireframe view ---
        if (!createOutlinePipeline()) return false;
        // if (!createBillboardPipeline()) return false;

        if (!createFramebuffers()) return false;

        // --- Assets ---
        std::cout << "[4/5] Loading Assets..." << std::endl;
               
        std::cout << "[5/5] Finalizing Synchronization..." << std::endl;
        if (!createSyncObjects()) return false;
        if (!createCommandBuffers()) return false;

        updateCompositeDescriptors(mainViewTargets);
        updateSSRDescriptors(mainViewTargets);

        mainCamera.SetPosition(glm::vec3(0.0f, -10.0f, 5.0f)); 
        mainCamera.SetRotation(glm::vec3(25.0f, 0.0f, 0.0f)); 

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
        
        // FORCE WAYLAND-SAFE V-SYNC ---
        // VkPresentModeKHR presentMode = chooseSwapPresentMode(swapChainSupport.presentModes);
        VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR; // Guaranteed safe fallback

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

    bool RenderingServer::createDepthResources() {
        VkFormat depthFormat = VK_FORMAT_D32_SFLOAT;
        
        // 1. Create the Image (RAII wrapper handles allocation and view)
        // Note: VK_IMAGE_ASPECT_DEPTH_BIT ensures the wrapper creates a depth view automatically.
        depthImage = VulkanImage(allocator, device, swapChainExtent.width, swapChainExtent.height, 
                                 depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);

        // We no longer need a separate 'depthImageView' variable. 
        // We will access 'depthImage.view' directly in createFramebuffers.
        return true;
    }

    bool RenderingServer::createPostProcessRenderPasses() {
        auto createColorRenderPass = [this](VkFormat format,
                                            VkRenderPass& outRenderPass,
                                            const VkSubpassDependency* dependency) {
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

            VkRenderPassCreateInfo createInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
            createInfo.attachmentCount = 1;
            createInfo.pAttachments = &colorAttachment;
            createInfo.subpassCount = 1;
            createInfo.pSubpasses = &subpass;
            createInfo.dependencyCount = dependency != nullptr ? 1u : 0u;
            createInfo.pDependencies = dependency;
            return vkCreateRenderPass(device, &createInfo, nullptr, &outRenderPass) == VK_SUCCESS;
        };

        VkSubpassDependency compositeDependency{};
        compositeDependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        compositeDependency.dstSubpass = 0;
        compositeDependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        compositeDependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        compositeDependency.srcAccessMask = 0;
        compositeDependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        if (!createColorRenderPass(SCENE_COLOR_FORMAT, ssrRenderPass, nullptr) ||
            !createColorRenderPass(VK_FORMAT_R8G8B8A8_SRGB, bloomRenderPass, nullptr) ||
            !createColorRenderPass(
                VK_FORMAT_R8G8B8A8_SRGB,
                compositeRenderPass,
                &compositeDependency)) {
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
        if (ssrRenderPass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device, ssrRenderPass, nullptr);
            ssrRenderPass = VK_NULL_HANDLE;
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

        // The render pass is shared; only the framebuffer belongs to this view.
        VkFramebufferCreateInfo fbInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fbInfo.renderPass = ssrRenderPass;
        fbInfo.attachmentCount = 1;
        fbInfo.pAttachments = &targets.ssr.view;
        fbInfo.width = width;
        fbInfo.height = height;
        fbInfo.layers = 1;

        return vkCreateFramebuffer(device, &fbInfo, nullptr, &targets.ssrFramebuffer) == VK_SUCCESS;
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
        // 1. Create Depth Image Array (4 Layers)
        VkImageCreateInfo imageInfo{};
        imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.extent.width = SHADOW_DIM;
        imageInfo.extent.height = SHADOW_DIM;
        imageInfo.extent.depth = 1;
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = SHADOW_CASCADES; // [CRITICAL] 4 Layers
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
        viewInfo.subresourceRange.layerCount = SHADOW_CASCADES;

        if (vkCreateImageView(device, &viewInfo, nullptr, &shadowImageView) != VK_SUCCESS) return false;

        // 3. Create Individual Framebuffer Views
        shadowCascadeViews.resize(SHADOW_CASCADES);
        for (uint32_t i = 0; i < SHADOW_CASCADES; i++) {
            VkImageViewCreateInfo layerInfo = viewInfo;
            layerInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
            layerInfo.subresourceRange.baseArrayLayer = i;
            layerInfo.subresourceRange.layerCount = 1;
            vkCreateImageView(device, &layerInfo, nullptr, &shadowCascadeViews[i]);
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
        
        vkCreateSampler(device, &samplerInfo, nullptr, &shadowSampler);

        // 5. Create Render Pass (Depth Only)
        VkAttachmentDescription attachment{};
        attachment.format = VK_FORMAT_D32_SFLOAT;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

        VkAttachmentReference depthRef = { 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.pDepthStencilAttachment = &depthRef;

        // Synchronization Dependencies
        std::array<VkSubpassDependency, 2> dependencies = {};

        dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[0].dstSubpass = 0;
        dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[0].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

        dependencies[1].srcSubpass = 0;
        dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        dependencies[1].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

        VkRenderPassCreateInfo renderPassInfo{};
        renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        renderPassInfo.attachmentCount = 1;
        renderPassInfo.pAttachments = &attachment;
        renderPassInfo.subpassCount = 1;
        renderPassInfo.pSubpasses = &subpass;
        renderPassInfo.dependencyCount = static_cast<uint32_t>(dependencies.size());
        renderPassInfo.pDependencies = dependencies.data();

        vkCreateRenderPass(device, &renderPassInfo, nullptr, &shadowRenderPass);

        // 6. Create Framebuffers (One per Cascade)
        shadowFramebuffers.resize(SHADOW_CASCADES);
        for (size_t i = 0; i < SHADOW_CASCADES; i++) {
            VkFramebufferCreateInfo fbInfo{};
            fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fbInfo.renderPass = shadowRenderPass;
            fbInfo.attachmentCount = 1;
            fbInfo.pAttachments = &shadowCascadeViews[i];
            fbInfo.width = SHADOW_DIM;
            fbInfo.height = SHADOW_DIM;
            fbInfo.layers = 1;

            vkCreateFramebuffer(device, &fbInfo, nullptr, &shadowFramebuffers[i]);
        }
        
        return true;
        }

    void RenderingServer::calculateCascades(Scene* scene, Camera& camera, float aspectRatio, GlobalUniforms& globalData) {
        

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

        glm::vec3 lightDir = glm::normalize(glm::vec3(scene->environment.sunDirection));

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

            // 1. Provide a safe "Up" vector to prevent gimbal lock
            glm::vec3 up = glm::vec3(0.0f, 0.0f, 1.0f);
            if (std::abs(lightDir.z) > 0.999f) {
                up = glm::vec3(0.0f, 1.0f, 0.0f); 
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
            float worldUnitsPerTexel = (sphereRadius * 2.0f) / (float)SHADOW_DIM;

            // Continue with existing matrix construction...
            // 1. Generate the standard projection
            glm::mat4 lightProj = glm::ortho(minX, maxX, minY, maxY, minZ, maxZ);
            glm::mat4 shadowMatrix = lightProj * lightView;

            // --- Sub-Texel CSM Snapping ---
            // 1. Find the exact sub-texel offset of the projection in screen space
            glm::vec4 shadowOrigin = shadowMatrix * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
            shadowOrigin = shadowOrigin * ((float)SHADOW_DIM / 2.0f); 

            // 2. Calculate the difference between the floating position and the snapped pixel
            glm::vec4 roundedOrigin = glm::round(shadowOrigin);
            glm::vec4 roundOffset = roundedOrigin - shadowOrigin;
            
            // 3. Convert that pixel offset back into clip space
            roundOffset = roundOffset * (2.0f / (float)SHADOW_DIM); 

            // 4. Shift the projection matrix by the exact offset to lock the texels
            lightProj[2][2] = -lightProj[2][2];
            lightProj[3][2] = 1.0f - lightProj[3][2];

            globalData.lightSpaceMatrices[i] = lightProj * lightView;
        }
    }

    VulkanImage RenderingServer::UploadTexture(void* pixels, int width, int height, VkFormat format) {
        VkDeviceSize imageSize = width * height * 4;

        // 1. Create Staging Buffer (RAII handles create & destroy)
        VulkanBuffer stagingBuffer(allocator, imageSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 
                                   VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);

        // 2. Map & Copy
        void* data;
        vmaMapMemory(allocator, stagingBuffer.allocation, &data);
        memcpy(data, pixels, (size_t)imageSize);
        vmaUnmapMemory(allocator, stagingBuffer.allocation);

        // 3. Create Target Image (RAII handles Image & View creation)
        VulkanImage newImage(allocator, device, width, height, format, 
                             VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, 
                             VK_IMAGE_ASPECT_COLOR_BIT);

        // 4. Copy (Transitions & Blit)
        transitionImageLayout(newImage.handle, format, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        copyBufferToImage(stagingBuffer.handle, newImage.handle, width, height);
        transitionImageLayout(newImage.handle, format, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

        return newImage; // Transfers ownership to caller
    }
    
    bool RenderingServer::createTextureImage() {
        RawImageData imgData = ImageLoader::loadStandardTexture("assets/textures/default.png");
        
        // Fallback if file missing
        unsigned char fallback[4] = { 255, 0, 255, 255 }; // Magenta
        bool usedFallback = false;

        if (!imgData.pixels) {
            std::cout << "[Warning] Default texture missing. Using fallback." << std::endl;
            imgData.width = 1; 
            imgData.height = 1; 
            imgData.pixels = fallback;
            usedFallback = true;
        }

        // Send to VRAM!
        textureImage = UploadTexture(imgData.pixels, imgData.width, imgData.height, VK_FORMAT_R8G8B8A8_SRGB);

        // Only free if we actually allocated memory
        if (!usedFallback) imgData.free();

        // [CRITICAL] Resize the Bank!
        if (textureBank.size() < MAX_TEXTURES) {
            textureBank.resize(MAX_TEXTURES);
        }

        return true;
    }

    bool RenderingServer::createTextureImage(const std::string& path, VulkanImage& outImage) {
        RawImageData imgData = ImageLoader::loadStandardTexture(path);
        if (!imgData.pixels) return false;

        outImage = UploadTexture(imgData.pixels, imgData.width, imgData.height, VK_FORMAT_R8G8B8A8_UNORM);
        
        imgData.free();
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
        vmaUnmapMemory(allocator, staging.allocation);

        // Tell the module to free the CPU RAM
        imgData.free();

        // 2. Create Image (RAII)
        outImage = VulkanImage(allocator, device, imgData.width, imgData.height, VK_FORMAT_R32G32B32A32_SFLOAT, 
                               VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, 
                               VK_IMAGE_ASPECT_COLOR_BIT);

        // 3. Copy
        transitionImageLayout(outImage.handle, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        copyBufferToImage(staging.handle, outImage.handle, imgData.width, imgData.height);
        transitionImageLayout(outImage.handle, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        
        return true;
    }

    void RenderingServer::loadSkybox(const std::string& path, Scene* scene) {
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            vkDeviceWaitIdle(device); 
        }
        
        TextureResource newSky = generateCubemapFromHDR(path);
        
        if (newSky.image.handle != VK_NULL_HANDLE) {
            skyImage.destroy(); 
            skyImage = std::move(newSky.image);

           
            for (size_t i = 0; i < mainViewFrameResources.sceneDescriptorSets.size(); ++i) {
                VkDescriptorImageInfo skyInfo{};
                skyInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                skyInfo.imageView = skyImage.view;
                skyInfo.sampler = skySampler;

                VkWriteDescriptorSet skyWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                skyWrite.dstSet = mainViewFrameResources.sceneDescriptorSets[i];
                skyWrite.dstBinding = 1;
                skyWrite.dstArrayElement = 0;
                skyWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                skyWrite.descriptorCount = 1;
                skyWrite.pImageInfo = &skyInfo;

                vkUpdateDescriptorSets(device, 1, &skyWrite, 0, nullptr);
            }
           
            
            std::cout << "[Engine] Successfully generated and loaded new HDR Cubemap: " << path << std::endl;

            // --- CPU SUN EXTRACTION ---
            if (scene) {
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
    
    bool RenderingServer::createTextureSampler() {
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
        samplerInfo.maxLod = 0.0f;

        if (vkCreateSampler(device, &samplerInfo, nullptr, &textureSampler) != VK_SUCCESS) {
            return false;
        }

        // Also create the Sky Sampler while we are here (it's often the same)
        return vkCreateSampler(device, &samplerInfo, nullptr, &skySampler) == VK_SUCCESS;
    }

    bool RenderingServer::createDescriptorSetLayout() {
        // =========================================================
        // 1. MAIN SCENE LAYOUT (Set 0)
        // =========================================================
        
        // Create a vector of the SAME sampler repeated 100 times
        std::vector<VkSampler> immutableSamplers(MAX_TEXTURES, textureSampler);

        // Binding 0: Textures
        VkDescriptorSetLayoutBinding samplerLayoutBinding{};
        samplerLayoutBinding.binding = 0;
        samplerLayoutBinding.descriptorCount = MAX_TEXTURES; // 100
        samplerLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        samplerLayoutBinding.pImmutableSamplers = immutableSamplers.data(); 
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


        globalBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        // Binding 10: Instanced Foliage SSBO
        VkDescriptorSetLayoutBinding foliageBinding{};
        foliageBinding.binding = 10;
        foliageBinding.descriptorCount = 1;
        foliageBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        foliageBinding.pImmutableSamplers = nullptr;
        foliageBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        std::array<VkDescriptorSetLayoutBinding, 11> bindings = {
            samplerLayoutBinding, skyLayoutBinding, ssboBinding, globalBinding,
            shadowBinding, refractionBinding, irradianceBinding, prefilterBinding, brdfBinding, depthBinding,
            foliageBinding
        };

        VkDescriptorSetLayoutCreateInfo layoutInfo{};
        layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
        layoutInfo.pBindings = bindings.data();

        if (vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &descriptorSetLayout) != VK_SUCCESS) {
            return false;
        }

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
        
        VkDescriptorSetLayoutBinding postBinding2{};
        postBinding2.binding = 2;
        postBinding2.descriptorCount = 1;
        postBinding2.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        postBinding2.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        // Make sure all 3 are in the array!
        std::array<VkDescriptorSetLayoutBinding, 3> postBindings = { postBinding0, postBinding1, postBinding2 };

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

        std::array<VkDescriptorSetLayoutBinding, 3> ssrBindings{};

        // Binding 0: Scene Color
        ssrBindings[0].binding = 0;
        ssrBindings[0].descriptorCount = 1;
        ssrBindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        ssrBindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        // Binding 1: Normal + Roughness
        ssrBindings[1].binding = 1;
        ssrBindings[1].descriptorCount =1;
        ssrBindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        ssrBindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        // Binding 2: Depth Buffer
        ssrBindings[2].binding = 2;
        ssrBindings[2].descriptorCount =1;
        ssrBindings[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        ssrBindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo ssrLayoutInfo{};
        ssrLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ssrLayoutInfo.bindingCount = static_cast<uint32_t>(ssrBindings.size());
        ssrLayoutInfo.pBindings = ssrBindings.data();

        // --- SYMBOL TEXTURE LAYOUT ---
        VkDescriptorSetLayoutBinding symbolBinding{};
        symbolBinding.binding = 0;
        symbolBinding.descriptorCount = 1;
        symbolBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        symbolBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo symbolLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        symbolLayoutInfo.bindingCount = 1;
        symbolLayoutInfo.pBindings = &symbolBinding;
        vkCreateDescriptorSetLayout(device, &symbolLayoutInfo, nullptr, &symbolTextureLayout);
        
        if (vkCreateDescriptorSetLayout(device, &ssrLayoutInfo, nullptr, &ssrDescriptorLayout) != VK_SUCCESS) {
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

       // 2. Combined Image Samplers (Textures)
       poolSizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
       poolSizes[1].descriptorCount = static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT * (MAX_TEXTURES + 10) + 100); 

       // 3. Storage Buffers (Entity Data)
       poolSizes[2].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
       poolSizes[2].descriptorCount = static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT * 5);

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
       return true;
    }

    bool RenderingServer::createViewFrameResources(
        ViewFrameResources& frameResources,
        const ViewRenderTargets& targets) {
        const VkDeviceSize globalBufferSize = sizeof(GlobalUniforms);
        frameResources.globalUniformBuffers.resize(MAX_FRAMES_IN_FLIGHT);
        frameResources.globalUniformBuffersMapped.resize(MAX_FRAMES_IN_FLIGHT);
        for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
            frameResources.globalUniformBuffers[i] = VulkanBuffer(
                allocator,
                globalBufferSize,
                VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
            if (vmaMapMemory(
                    allocator,
                    frameResources.globalUniformBuffers[i].allocation,
                    &frameResources.globalUniformBuffersMapped[i]) != VK_SUCCESS) {
                destroyViewFrameResources(frameResources);
                return false;
            }
        }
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

        // -----------------------------------------------------------
        // PREPARE DESCRIPTOR WRITES FOR EVERY FRAME
        // -----------------------------------------------------------
        for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
            std::vector<VkDescriptorImageInfo> imageInfos(MAX_TEXTURES);
            for (int j = 0; j < MAX_TEXTURES; j++) {
                imageInfos[j].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                imageInfos[j].sampler = VK_NULL_HANDLE;
                if (j < textureBank.size() && textureBank[j].image.handle != VK_NULL_HANDLE) {
                    imageInfos[j].imageView = textureBank[j].image.view; 
                } else {
                    imageInfos[j].imageView = textureImage.view; 
                }
            }

            VkWriteDescriptorSet descriptorWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            descriptorWrite.dstSet = frameResources.sceneDescriptorSets[i];
            descriptorWrite.dstBinding = 0;
            descriptorWrite.dstArrayElement = 0;
            descriptorWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            descriptorWrite.descriptorCount = static_cast<uint32_t>(MAX_TEXTURES);
            descriptorWrite.pImageInfo = imageInfos.data();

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
            ssboInfo.buffer = entityStorageBuffers[i].handle;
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

            // STUB 6 & 7
            VkWriteDescriptorSet irradianceWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            irradianceWrite.dstSet = frameResources.sceneDescriptorSets[i];
            irradianceWrite.dstBinding = 6;
            irradianceWrite.dstArrayElement = 0;
            irradianceWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            irradianceWrite.descriptorCount = 1;
            irradianceWrite.pImageInfo = &skyImageInfo; // placeholder

            VkWriteDescriptorSet prefilterWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            prefilterWrite.dstSet = frameResources.sceneDescriptorSets[i];
            prefilterWrite.dstBinding = 7;
            prefilterWrite.dstArrayElement = 0;
            prefilterWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            prefilterWrite.descriptorCount = 1;
            prefilterWrite.pImageInfo = &skyImageInfo; // placeholder
            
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
            foliageInfo.buffer = foliageStorageBuffers[i].handle;
            foliageInfo.offset = 0;
            foliageInfo.range = sizeof(FoliageGPUInstance) * MAX_FOLIAGE_INSTANCES;

            VkWriteDescriptorSet foliageWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            foliageWrite.dstSet = frameResources.sceneDescriptorSets[i];
            foliageWrite.dstBinding = 10;
            foliageWrite.dstArrayElement = 0;
            foliageWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            foliageWrite.descriptorCount = 1;
            foliageWrite.pBufferInfo = &foliageInfo;

            // Update the array size to 11 and add foliageWrite to the end
            std::array<VkWriteDescriptorSet, 11> writes = {
                descriptorWrite, skyWrite, ssboWrite, globalWrite, shadowWrite, refWrite,
                irradianceWrite, prefilterWrite, brdfWrite, depthWrite, foliageWrite
            };
            vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
        } // End of the frames-in-flight loop
        return true;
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

        // --- SYMBOL DESCRIPTOR SET ---
        VkDescriptorSetAllocateInfo symbolAlloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        symbolAlloc.descriptorPool = descriptorPool;
        symbolAlloc.descriptorSetCount = 1;
        symbolAlloc.pSetLayouts = &symbolTextureLayout;
        vkAllocateDescriptorSets(device, &symbolAlloc, &symbolTextureSet);

        VkDescriptorImageInfo symbolInfo{};
        symbolInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        symbolInfo.imageView = speakerTexture.view;
        symbolInfo.sampler = textureSampler;

        VkWriteDescriptorSet symbolWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        symbolWrite.dstSet = symbolTextureSet;
        symbolWrite.dstBinding = 0;
        symbolWrite.dstArrayElement = 0;
        symbolWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        symbolWrite.descriptorCount = 1;
        symbolWrite.pImageInfo = &symbolInfo;
        vkUpdateDescriptorSets(device, 1, &symbolWrite, 0, nullptr);


        return true;
    }

    int RenderingServer::acquireMesh(const std::string& path, const std::string& name, const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) {
        // 1. Check cache first (unless it's a dynamic procedural mesh)
        if (path != "PROCEDURAL" && cache.meshes.find(path) != cache.meshes.end()) {
            return cache.meshes[path];
        }

        // 2. Create the new MeshResource
        MeshResource newMesh;
        newMesh.name = name;
        newMesh.indexCount = static_cast<uint32_t>(indices.size());
        
        // 3. Send the raw vertices/indices to the Vulkan GPU buffers
        newMesh.vertexBuffer = createVertexBuffer(vertices);
        newMesh.indexBuffer = createIndexBuffer(indices);
        newMesh.textureID = 0; // Default white texture

        // 4. Store it in the engine's master list
        int meshID = static_cast<int>(meshes.size());
        meshes.push_back(std::move(newMesh));
        
        // 5. Cache it so we don't upload the same file twice
        if (path != "PROCEDURAL") {
            cache.meshes[path] = meshID;
            meshMap[path] = meshID;
        }

        return meshID;
    }
    bool RenderingServer::updateMesh(int meshID, const std::vector<Vertex>& vertices) {
        if (meshID < 0 || meshID >= static_cast<int>(meshes.size())) return false;
        vkDeviceWaitIdle(device);
        meshes[meshID].vertexBuffer.destroy();
        meshes[meshID].vertexBuffer = createVertexBuffer(vertices);
        return true;
    }


    int RenderingServer::acquireTexture(const std::string& path) {
        if (cache.textures.find(path) != cache.textures.end()) {
            return cache.textures[path];
        }

        int newID = static_cast<int>(textureMap.size()) + 1;
        if (newID >= MAX_TEXTURES) return 0;

        // 1. DELEGATED TO MODULE: The server doesn't know what a PNG is.
        // It just asks the ImageLoader for a struct of raw pixels.
        RawImageData imgData = ImageLoader::loadStandardTexture(path);
        if (!imgData.pixels) return 0;

        // 2. HARDWARE UPLOAD: Push the raw bytes to VRAM
        TextureResource newTex;
        newTex.image = UploadTexture(imgData.pixels, imgData.width, imgData.height, VK_FORMAT_R8G8B8A8_SRGB);
        
        // 3. CLEANUP: Tell the module to free the CPU RAM now that the GPU has it
        imgData.free();

        // 4. SERVER CACHING & DESCRIPTORS (Remains exactly the same!)
        if (newID < textureBank.size()) {
            textureBank[newID] = std::move(newTex);
        }

        cache.textures[path] = newID;
        textureMap[path] = newID;

        // Immediate Descriptor Update
        if (!mainViewFrameResources.sceneDescriptorSets.empty()) {
            for (size_t i = 0; i < mainViewFrameResources.sceneDescriptorSets.size(); ++i) {
                VkDescriptorImageInfo imageInfo{};
                imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                imageInfo.imageView = textureBank[newID].image.view;
                imageInfo.sampler = textureSampler;

                VkWriteDescriptorSet descriptorWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                descriptorWrite.dstSet = mainViewFrameResources.sceneDescriptorSets[i];
                descriptorWrite.dstBinding = 0;
                descriptorWrite.dstArrayElement = newID;
                descriptorWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                descriptorWrite.descriptorCount = 1;
                descriptorWrite.pImageInfo = &imageInfo;

                vkUpdateDescriptorSets(device, 1, &descriptorWrite, 0, nullptr);
            }
        }

        return newID;
    }

    void* RenderingServer::getImGuiTextureID(const std::string& path) {
        static std::unordered_map<std::string, VkDescriptorSet> imGuiTextureCache;
        auto it = imGuiTextureCache.find(path);
        if (it != imGuiTextureCache.end()) return (void*)it->second;

        int id = acquireTexture(path);
        // Ensure the texture was loaded and exists in the bank
        if (id > 0 && id < textureBank.size() && textureBank[id].image.view != VK_NULL_HANDLE) {
            VkDescriptorSet ds = ImGui_ImplVulkan_AddTexture(textureSampler, textureBank[id].image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            imGuiTextureCache[path] = ds;
            return (void*)ds;
        }
        return nullptr;
    }

    //===============================================
    // PIPELINE LOGIC
    //===============================================

    bool RenderingServer::createGraphicsPipeline() {
        auto vertShaderCode = readFile("shaders/shader.vert.spv");
        auto fragShaderCode = readFile("shaders/shader.frag.spv");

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
        
        // Change this from sizeof(PushConsts) to 128.
        // The Skybox uses this same layout and needs 64 bytes.
        // If this is too small, the Skybox crashes and the Entity ID gets corrupted.
        pushConstant.size = 128; 
        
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

        auto skyVertCode = readFile("shaders/sky.vert.spv");
        auto skyFragCode = readFile("shaders/sky.frag.spv");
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

        if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &skyPipeline) != VK_SUCCESS) {
            throw std::runtime_error("failed to create sky pipeline");
        }
        vkDestroyShaderModule(device, skyVertShaderModule, nullptr);
        vkDestroyShaderModule(device, skyFragShaderModule, nullptr);

        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);

        return true;
    }

    bool RenderingServer::createTransparentPipeline() {
        auto vertShaderCode = readFile("shaders/shader.vert.spv");
        auto fragShaderCode = readFile("shaders/transparent.frag.spv");

        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);

        // ... (Shader Stages Setup remains the same) ...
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

        // ... (Vertex Input Setup) ...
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
        rasterizer.cullMode = VK_CULL_MODE_BACK_BIT; 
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

        // Attachment 1: Normal G-Buffer (Disable writes so transparent pass preserves opaque scene normals)
        colorBlendAttachments[1].colorWriteMask = 0;
        colorBlendAttachments[1].blendEnable = VK_FALSE;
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
        pipelineInfo.layout = pipelineLayout; // Uses the main layout
        VkPipelineRenderingCreateInfo renderingInfo = makeScenePipelineRenderingInfo();
        pipelineInfo.pNext = &renderingInfo;

        if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &transparentPipeline) != VK_SUCCESS) {
            return false;
        }

        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);

        return true;
    }

    bool RenderingServer::createOpaquePipeline() {
        // --- 1. SHADER MODULES ---
        auto vertShaderCode = readFile("shaders/shader.vert.spv");
        auto fragShaderCode = readFile("shaders/opaque.frag.spv"); 
        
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
        depthStencil.depthWriteEnable = VK_TRUE; 
        depthStencil.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL; // Was LESS_OR_EQUAL

        // --- 5. COLOR BLENDING ---
        VkPipelineColorBlendAttachmentState colorBlendAttachments[2] = {};
        colorBlendAttachments[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        colorBlendAttachments[0].blendEnable = VK_FALSE; 

        colorBlendAttachments[1] = colorBlendAttachments[0]; // Normal G-Buffer

        VkPipelineColorBlendStateCreateInfo colorBlending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        colorBlending.logicOpEnable = VK_FALSE;
        colorBlending.attachmentCount = 2;
        colorBlending.pAttachments = colorBlendAttachments;

        std::vector<VkDynamicState> dynamicStates = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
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
        VkPipelineRenderingCreateInfo renderingInfo = makeScenePipelineRenderingInfo();
        pipelineInfo.pNext = &renderingInfo;

        if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &opaquePipeline) != VK_SUCCESS) {
            return false;
        }

        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
        
        return true;
    }

    bool RenderingServer::createFoliagePipelines() {
        auto vertShaderCode = readFile("shaders/foliage.vert.spv");
        auto fragShaderCode = readFile("shaders/foliage.frag.spv");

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

        VkPipelineColorBlendAttachmentState colorBlendAttachments[2] = {};
        colorBlendAttachments[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        colorBlendAttachments[0].blendEnable = VK_FALSE;
        colorBlendAttachments[1] = colorBlendAttachments[0];

        VkPipelineColorBlendStateCreateInfo colorBlending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        colorBlending.logicOpEnable = VK_FALSE;
        colorBlending.attachmentCount = 2;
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
        VkPipelineRenderingCreateInfo renderingInfo = makeScenePipelineRenderingInfo();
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

    bool RenderingServer::createWaterPipeline() {
        auto vertShaderCode = readFile("shaders/water.vert.spv");
        auto fragShaderCode = readFile("shaders/water.frag.spv");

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
        auto vertShaderCode = readFile("shaders/fullscreen_vert.vert.spv");
        auto fragShaderCode = readFile("shaders/bloom_composite.frag.spv");
        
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
        auto vertShaderCode = readFile("shaders/shadow.vert.spv");
        VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
        
        VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
        vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
        vertShaderStageInfo.module = vertShaderModule;
        vertShaderStageInfo.pName = "main";
        
        // No Fragment Shader needed for Depth-Only pass!
        VkPipelineShaderStageCreateInfo shaderStages[] = { vertShaderStageInfo };
        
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
    
        if (vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &shadowPipelineLayout) != VK_SUCCESS) return false;
    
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
    
        if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &shadowPipeline) != VK_SUCCESS) return false;
    
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
        return true;
    }

    bool RenderingServer::createFoliageShadowPipeline() {
        auto vertShaderCode = readFile("shaders/shadow_foliage.vert.spv");
        auto fragShaderCode = readFile("shaders/shadow_foliage.frag.spv");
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

        if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &foliageShadowPipeline) != VK_SUCCESS) {
            vkDestroyShaderModule(device, fragShaderModule, nullptr);
            vkDestroyShaderModule(device, vertShaderModule, nullptr);
            return false;
        }

        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
        return true;
    }

    bool RenderingServer::createSSRPipeline() {
        auto vertShaderCode = readFile("shaders/fullscreen_vert.vert.spv");
        auto fragShaderCode = readFile("shaders/ssr.frag.spv");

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

        VkPipelineMultisampleStateCreateInfo multisampling{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, nullptr, 0, VK_SAMPLE_COUNT_1_BIT};
        VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};

        VkPipelineColorBlendAttachmentState colorBlendAttachment{};
        colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        colorBlendAttachment.blendEnable = VK_FALSE;

        VkPipelineColorBlendStateCreateInfo colorBlending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        colorBlending.attachmentCount = 1;
        colorBlending.pAttachments = &colorBlendAttachment;

        std::vector<VkDynamicState> dynamicStates = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamicState{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, (uint32_t)dynamicStates.size(), dynamicStates.data()};

        // Layout & Push Constants
        VkPushConstantRange pushConstantRange{};
        pushConstantRange.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        pushConstantRange.offset = 0;
        pushConstantRange.size = sizeof(SSRPushConstants);

        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &ssrDescriptorLayout;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &pushConstantRange;

        vkCreatePipelineLayout(device, &layoutInfo, nullptr, &ssrPipelineLayout);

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
        pipelineInfo.layout = ssrPipelineLayout;
        pipelineInfo.renderPass = ssrRenderPass;
        pipelineInfo.subpass = 0;

        VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &ssrPipeline);

        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);

        return result == VK_SUCCESS;
    }

    bool RenderingServer::createBloomPipeline() {
        auto vertShaderCode = readFile("shaders/fullscreen_vert.vert.spv");
        auto fragShaderCode = readFile("shaders/bloom_bright.frag.spv");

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
        auto vertShaderCode = readFile("shaders/bake.vert.spv");
        auto fragShaderCode = readFile("shaders/bake.frag.spv");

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
        auto compShaderCode = readFile("shaders/equirect2cube.comp.spv");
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
        auto vertShaderCode = readFile("shaders/shader.vert.spv"); 
        auto fragShaderCode = readFile("shaders/outline.frag.spv"); 
        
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
        auto vertShaderCode = readFile("shaders/sky.vert.spv");
        auto fragShaderCode = readFile("shaders/sky.frag.spv");
            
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

        VkAttachmentDescription depthAttachment{};
        depthAttachment.format = VK_FORMAT_D32_SFLOAT;
        depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
        depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depthAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        depthAttachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkAttachmentReference depthAttachmentRef{};
        depthAttachmentRef.attachment = 1;
        depthAttachmentRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorAttachmentRef;
        subpass.pDepthStencilAttachment = &depthAttachmentRef;

        VkSubpassDependency dependency{};
        dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        dependency.dstSubpass = 0;
        dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        dependency.srcAccessMask = 0;
        dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        
        std::array<VkAttachmentDescription, 2> attachments = {colorAttachment, depthAttachment};

        VkRenderPassCreateInfo renderPassInfo{};
        renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        renderPassInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
        renderPassInfo.pAttachments = attachments.data();
        renderPassInfo.subpassCount = 1;
        renderPassInfo.pSubpasses = &subpass;
        renderPassInfo.dependencyCount = 1;
        renderPassInfo.pDependencies = &dependency;
        
        return vkCreateRenderPass(device, &renderPassInfo, nullptr, &renderPass) == VK_SUCCESS;
    }

    bool RenderingServer::createFramebuffers() {
        swapChainFramebuffers.resize(swapChainImageViews.size());

        for (size_t i = 0; i < swapChainImageViews.size(); i++) {
            std::array<VkImageView, 2> attachments = {
                swapChainImageViews[i],
                depthImage.view
            };

            VkFramebufferCreateInfo framebufferInfo{};
            framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            framebufferInfo.renderPass = renderPass;
            framebufferInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
            framebufferInfo.pAttachments = attachments.data();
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
        commandBuffers.resize(swapChainFramebuffers.size());

        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;        
        allocInfo.commandPool = commandPool;    
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;    
        allocInfo.commandBufferCount = (uint32_t)commandBuffers.size();
        
        return vkAllocateCommandBuffers(device, &allocInfo, commandBuffers.data()) == VK_SUCCESS;
    }

    bool RenderingServer::createSyncObjects() {
        uint32_t imageCount = static_cast<uint32_t>(swapChainImages.size());

        inFlightFences.resize(MAX_FRAMES_IN_FLIGHT);
        
        imageAvailableSemaphores.resize(imageCount);
        renderFinishedSemaphores.resize(imageCount);

        VkSemaphoreCreateInfo semaphoreInfo{};
        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

        for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
            if (vkCreateFence(device, &fenceInfo, nullptr, &inFlightFences[i]) != VK_SUCCESS) return false;
        }

        for (size_t i = 0; i < imageCount; i++) {
            if (vkCreateSemaphore(device, &semaphoreInfo, nullptr, &imageAvailableSemaphores[i]) != VK_SUCCESS ||
                vkCreateSemaphore(device, &semaphoreInfo, nullptr, &renderFinishedSemaphores[i]) != VK_SUCCESS) {
                return false;
            }
        }
        return true;
    }
    
    void RenderingServer::copyBuffer(VkBuffer srcBuffer, VkBuffer dstBuffer, VkDeviceSize size) {
        VkCommandBuffer commandBuffer = beginSingleTimeCommands();

        VkBufferCopy copyRegion{};
        copyRegion.size = size;
        vkCmdCopyBuffer(commandBuffer, srcBuffer, dstBuffer, 1, &copyRegion);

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

    VulkanBuffer RenderingServer::createVertexBuffer(const std::vector<Vertex>& vertices) {
        VkDeviceSize bufferSize = sizeof(Vertex) * vertices.size();
        
        // Staging (RAII)
        VulkanBuffer staging(allocator, bufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 
                             VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
        
        void* data;
        vmaMapMemory(allocator, staging.allocation, &data);
        memcpy(data, vertices.data(), (size_t)bufferSize);
        vmaUnmapMemory(allocator, staging.allocation);

        // GPU Buffer (RAII)
        VulkanBuffer buffer(allocator, bufferSize, 
                            VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, 
                            0);

        copyBuffer(staging.handle, buffer.handle, bufferSize);
        return buffer;
    }

    VulkanBuffer RenderingServer::createIndexBuffer(const std::vector<uint32_t>& indices) {
        VkDeviceSize bufferSize = sizeof(uint32_t) * indices.size();
        
        VulkanBuffer staging(allocator, bufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 
                             VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
        
        void* data;
        vmaMapMemory(allocator, staging.allocation, &data);
        memcpy(data, indices.data(), (size_t)bufferSize);
        vmaUnmapMemory(allocator, staging.allocation);

        VulkanBuffer buffer(allocator, bufferSize, 
                            VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, 
                            0);

        copyBuffer(staging.handle, buffer.handle, bufferSize);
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

        for (size_t i = 0; i < frameResources.globalUniformBuffersMapped.size(); ++i) {
            if (frameResources.globalUniformBuffersMapped[i] != nullptr &&
                i < frameResources.globalUniformBuffers.size() &&
                frameResources.globalUniformBuffers[i].allocation != VK_NULL_HANDLE) {
                vmaUnmapMemory(allocator, frameResources.globalUniformBuffers[i].allocation);
            }
        }
        frameResources.globalUniformBuffersMapped.clear();

        for (auto& buffer : frameResources.globalUniformBuffers) {
            buffer.destroy();
        }
        frameResources.globalUniformBuffers.clear();
    }

    void RenderingServer::createStorageBuffers() {
        VkDeviceSize bufferSize = sizeof(EntityData) * MAX_ENTITIES;
        entityStorageBuffers.resize(MAX_FRAMES_IN_FLIGHT);
        entityStorageBuffersMapped.resize(MAX_FRAMES_IN_FLIGHT);

        for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
            entityStorageBuffers[i] = VulkanBuffer(allocator, bufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
            if (vmaMapMemory(allocator, entityStorageBuffers[i].allocation, &entityStorageBuffersMapped[i]) != VK_SUCCESS) {
                throw std::runtime_error("Failed to map Entity Storage Buffer memory!");
            }
        }
    }

    void RenderingServer::createFoliageStorageBuffers() {
        VkDeviceSize bufferSize = sizeof(FoliageGPUInstance) * MAX_FOLIAGE_INSTANCES;
        foliageStorageBuffers.resize(MAX_FRAMES_IN_FLIGHT);
        foliageStorageBuffersMapped.resize(MAX_FRAMES_IN_FLIGHT);

        for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
            foliageStorageBuffers[i] = VulkanBuffer(allocator, bufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
            if (vmaMapMemory(allocator, foliageStorageBuffers[i].allocation, &foliageStorageBuffersMapped[i]) != VK_SUCCESS) {
                throw std::runtime_error("Failed to map Foliage Storage Buffer memory!");
            }
        }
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
        VkAccessFlags2 dstAccessMask) {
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
        barrier.subresourceRange = {aspectMask, 0, 1, 0, 1};

        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(commandBuffer, &dependency);
    }

    void RenderingServer::beginViewportRendering(
        VkCommandBuffer commandBuffer,
        ViewRenderTargets& targets,
        VkAttachmentLoadOp loadOp,
        bool resolveDepth) {
        const bool useMSAA = msaaSamples != VK_SAMPLE_COUNT_1_BIT;
        const VkAccessFlags2 colorAccess = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
            | (loadOp == VK_ATTACHMENT_LOAD_OP_LOAD ? VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT : 0);

        transitionSceneImage(
            commandBuffer, targets.sceneColor.handle, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        transitionSceneImage(
            commandBuffer, targets.sceneNormal.handle, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

        if (useMSAA) {
            transitionSceneImage(
                commandBuffer, targets.sceneColorMSAA.handle, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, colorAccess);
            transitionSceneImage(
                commandBuffer, targets.sceneNormalMSAA.handle, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, colorAccess);
        }

        if (resolveDepth) {
            transitionSceneImage(
                commandBuffer, targets.sceneDepth.handle, VK_IMAGE_ASPECT_DEPTH_BIT,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
                    | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
                    | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
        }

        if (useMSAA) {
            const VkAccessFlags2 depthAccess = resolveDepth
                ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
                : VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
            transitionSceneImage(
                commandBuffer, targets.sceneDepthMSAA.handle, VK_IMAGE_ASPECT_DEPTH_BIT,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                depthAccess);
        }

        std::array<VkRenderingAttachmentInfo, 2> colorAttachments{};
        colorAttachments[0].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colorAttachments[0].imageView = useMSAA ? targets.sceneColorMSAA.view : targets.sceneColor.view;
        colorAttachments[0].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorAttachments[0].resolveMode = useMSAA ? VK_RESOLVE_MODE_AVERAGE_BIT : VK_RESOLVE_MODE_NONE;
        colorAttachments[0].resolveImageView = useMSAA ? targets.sceneColor.view : VK_NULL_HANDLE;
        colorAttachments[0].resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorAttachments[0].loadOp = loadOp;
        colorAttachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        colorAttachments[0].clearValue.color = {{0.0f, 0.0f, 0.0f, 1.0f}};

        colorAttachments[1] = colorAttachments[0];
        colorAttachments[1].imageView = useMSAA ? targets.sceneNormalMSAA.view : targets.sceneNormal.view;
        colorAttachments[1].resolveImageView = useMSAA ? targets.sceneNormal.view : VK_NULL_HANDLE;
        colorAttachments[1].clearValue.color = {{0.0f, 0.0f, 0.0f, 0.0f}};

        VkRenderingAttachmentInfo depthAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        depthAttachment.imageView = useMSAA ? targets.sceneDepthMSAA.view : targets.sceneDepth.view;
        depthAttachment.imageLayout = (resolveDepth || useMSAA)
            ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
            : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        depthAttachment.resolveMode = useMSAA && resolveDepth
            ? VK_RESOLVE_MODE_SAMPLE_ZERO_BIT
            : VK_RESOLVE_MODE_NONE;
        depthAttachment.resolveImageView = useMSAA && resolveDepth
            ? targets.sceneDepth.view
            : VK_NULL_HANDLE;
        depthAttachment.resolveImageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depthAttachment.loadOp = loadOp;
        depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depthAttachment.clearValue.depthStencil = {0.0f, 0};

        VkRenderingInfo renderingInfo{VK_STRUCTURE_TYPE_RENDERING_INFO};
        renderingInfo.renderArea = {{0, 0}, targets.extent};
        renderingInfo.layerCount = 1;
        renderingInfo.colorAttachmentCount = static_cast<uint32_t>(colorAttachments.size());
        renderingInfo.pColorAttachments = colorAttachments.data();
        renderingInfo.pDepthAttachment = &depthAttachment;
        vkCmdBeginRendering(commandBuffer, &renderingInfo);
    }

    void RenderingServer::endViewportRendering(
        VkCommandBuffer commandBuffer,
        ViewRenderTargets& targets,
        bool resolvedDepth) {
        vkCmdEndRendering(commandBuffer);

        transitionSceneImage(
            commandBuffer, targets.sceneColor.handle, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transitionSceneImage(
            commandBuffer, targets.sceneNormal.handle, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        if (resolvedDepth) {
            transitionSceneImage(
                commandBuffer, targets.sceneDepth.handle, VK_IMAGE_ASPECT_DEPTH_BIT,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
                    | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
                    | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
        }
    }

    
    // --------------------------------------------------------------------
    // Render() / THE RENDER LOOP
    // --------------------------------------------------------------------

    void RenderingServer::render(Scene* scene, SceneManager* sceneManager, EngineState& engineState) {
        if (!scene) return;
        ViewRenderTargets& targets = mainViewTargets;
        ViewFrameResources& frameResources = mainViewFrameResources;
        VkDescriptorSet sceneDescriptorSet = frameResources.sceneDescriptorSets[currentFrame];


        // --- SAFELY REBUILD PIPELINES BEFORE THE FRAME STARTS ---
        if (msaaNeedsRebuild) {
            SetMSAASamples(pendingMsaaSamples);
            msaaNeedsRebuild = false;
        }

        vkWaitForFences(device, 1, &inFlightFences[currentFrame], VK_TRUE, UINT64_MAX);

        uint32_t imageIndex;
        VkResult result = vkAcquireNextImageKHR(device, swapChain, UINT64_MAX, imageAvailableSemaphores[currentFrame], VK_NULL_HANDLE, &imageIndex);

        if (result == VK_ERROR_OUT_OF_DATE_KHR) { recreateSwapChain(window); return; }
        editorUI.Prepare(scene, sceneManager, mainCamera, mainViewTargets.imguiDescriptorSet, engineState);

        vkResetFences(device, 1, &inFlightFences[currentFrame]);
        vkResetCommandBuffer(commandBuffers[currentFrame], 0);

        // =========================================================================
        // PHASE 0: MODULAR SYSTEM UPDATES & SSBO UPLOAD
        // =========================================================================
        EntityData* gpuData = (EntityData*)entityStorageBuffersMapped[currentFrame];
        int entityCount = 0;
        std::map<CBaseEntity*, uint32_t> entityGPUIndices;
        glm::dvec3 cameraWorldPos = mainCamera.Position;

        for (auto* ent : scene->entities) {
            if (!ent || entityCount >= MAX_ENTITIES) continue;

            EntityData& data = gpuData[entityCount];

            glm::dvec3 entityWorldPos = ent->origin;
            glm::dvec3 relativePos = entityWorldPos - cameraWorldPos;
            glm::vec3 renderPos = glm::vec3(relativePos);

            data.pos = glm::vec4(renderPos, 1.0f);
            data.rot = glm::vec4(glm::radians(ent->angles), 0.0f);
            data.scale = glm::vec4(ent->scale, 1.0f);

            int texID = (ent->textureID > 0) ? ent->textureID : 0;
            if (texID == 0 && ent->modelIndex < meshes.size() && meshes[ent->modelIndex].textureID > 0) {
                texID = meshes[ent->modelIndex].textureID;
            }
        
            data.albedoTint = glm::vec4(ent->albedoColor, (float)texID);
            float pRadius = 0.0f;
            glm::vec3 atmoTint = glm::vec3(0.5f, 0.7f, 1.0f);
            if (ent->HasComponent<Crescendo::Voxel::VoxelPlanetComponent>()) {
                auto planetComp = ent->GetComponent<Crescendo::Voxel::VoxelPlanetComponent>();
                pRadius = planetComp->settings.radius;
                atmoTint = planetComp->rayleigh * planetComp->atmosphereIntensity;
            }
            data.sphereBounds = glm::vec4(0.0f, 0.0f, 0.0f, pRadius);

            data.pbrParams = glm::vec4(ent->roughness, ent->metallic, ent->emission, ent->normalStrength);
            data.volumeParams = glm::vec4(ent->transmission, ent->thickness, ent->attenuationDistance, ent->ior);
            glm::vec3 volTint = ent->HasComponent<Crescendo::Voxel::VoxelPlanetComponent>() ? atmoTint : ent->attenuationColor;
            data.volumeColor  = glm::vec4(volTint, (float)ent->normalTextureID); 
            data.extendedPbr = glm::vec4(ent->subsurface, ent->specular, ent->specularTint, ent->anisotropic);
            data.padding1 = glm::vec4(ent->alpha, 0.0f, 0.0f, 0.0f);
            data.padding2 = glm::vec4(0.0f);

            entityGPUIndices[ent] = entityCount;
            entityCount++;
        }

        // ---------------------------------------------------------
        // RENDER COMMANDS
        // ---------------------------------------------------------
        VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        vkBeginCommandBuffer(commandBuffers[currentFrame], &beginInfo);

        float aspectRatio = 1.0f;
        glm::vec2 viewportSize = editorUI.GetViewportSize();
        if (viewportSize.x > 0 && viewportSize.y > 0) aspectRatio = viewportSize.x / viewportSize.y;

        glm::mat4 view = mainCamera.GetViewMatrix();
        glm::mat4 viewNoTranslation = glm::mat4(glm::mat3(view)); 
        glm::mat4 proj = glm::perspective(glm::radians(mainCamera.fov), aspectRatio, mainCamera.farClip, mainCamera.nearClip);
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

        // UPDATE GLOBAL UNIFORMS (GUB)
        GlobalUniforms globalData{};
        globalData.viewProj = vp;
        globalData.view = view;
        globalData.proj = proj;
        globalData.cameraPos = glm::vec4(glm::vec3(mainCamera.Position), 1.0f);
        globalData.sunDirection = glm::vec4(sunDirection, sunIntensity);
        globalData.sunColor = glm::vec4(sunColor, 1.0f);
        globalData.params = glm::vec4(
            scene->environment.ambientIntensity,
            static_cast<float>(scene->environment.skyType), 
            static_cast<float>(targets.extent.width),
            static_cast<float>(targets.extent.height)
        );

        globalData.fogColor = scene->environment.fogColor;
        if (!scene->environment.enableFog) globalData.fogColor.w = 0.0f;
        globalData.fogParams   = scene->environment.fogParams;
        static const auto s_foliageStartClock = std::chrono::steady_clock::now();
        float elapsedSec = std::chrono::duration<float>(std::chrono::steady_clock::now() - s_foliageStartClock).count();
        globalData.skyColor    = glm::vec4(scene->environment.skyColor, elapsedSec);
        globalData.groundColor = glm::vec4(scene->environment.groundColor, 1.0f);
        int clearCount = std::min((int)scene->environment.fogClearSources.size(), 64);
        globalData.pointLightParams = glm::vec4(
            (float)clearCount,
            scene->environment.fogOfWarCenter.x,
            scene->environment.fogOfWarCenter.y,
            scene->environment.enableFog ? scene->environment.fogOfWarRadius : 0.0f
        );
        for (int i = 0; i < 64; ++i) {
            if (i < clearCount) {
                globalData.pointLights[i].positionAndRadius = glm::vec4(
                    scene->environment.fogClearSources[i].position,
                    scene->environment.fogClearSources[i].radius
                );
                globalData.pointLights[i].colorAndIntensity = glm::vec4(0.0f);
            } else {
                globalData.pointLights[i].positionAndRadius = glm::vec4(0.0f);
                globalData.pointLights[i].colorAndIntensity = glm::vec4(0.0f);
            }
        }

        calculateCascades(scene, mainCamera, aspectRatio, globalData);
        memcpy(frameResources.globalUniformBuffersMapped[currentFrame], &globalData, sizeof(GlobalUniforms));


        // Extract normalized Gribb-Hartmann frustum planes from camera-relative vp (Vulkan reversed-Z [0,1])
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
        if (!scene->foliageBatches.empty() && !foliageStorageBuffersMapped.empty()) {
            glm::vec4 row0(vp[0][0], vp[1][0], vp[2][0], vp[3][0]);
            glm::vec4 row1(vp[0][1], vp[1][1], vp[2][1], vp[3][1]);
            glm::vec4 row2(vp[0][2], vp[1][2], vp[2][2], vp[3][2]);
            glm::vec4 row3(vp[0][3], vp[1][3], vp[2][3], vp[3][3]);
            glm::vec4 frustumPlanes[6] = {
                row3 + row0, // Left
                row3 - row0, // Right
                row3 + row1, // Bottom
                row3 - row1, // Top
                row2,        // Far (reversed-Z: z_clip >= 0)
                row3 - row2  // Near (reversed-Z: w_clip - z_clip >= 0)
            };
            for (int p = 0; p < 6; ++p) {
                float len = glm::length(glm::vec3(frustumPlanes[p]));
                if (len > 1e-6f) frustumPlanes[p] /= len;
            }

            auto* foliageGPU = static_cast<FoliageGPUInstance*>(foliageStorageBuffersMapped[currentFrame]);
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
        std::vector<CBaseEntity*> opaqueList;
        std::vector<std::pair<float, CBaseEntity*>> transPairs;
        glm::vec3 camPos = glm::vec3(mainCamera.Position);

        for (auto* ent : scene->entities) {
            if (!ent || ent->modelIndex >= meshes.size() || ent->className == "prop_water" || ent->scale.x <= 0.001f || ent->origin.z <= -900.0) continue;
            if (ent->transmission > 0.0f || ent->alpha < 0.999f) {
                glm::vec3 entPosFloat = glm::vec3(ent->origin);
                float distSq = glm::dot(entPosFloat - camPos, entPosFloat - camPos);
                transPairs.push_back({distSq, ent});
            } else {
                opaqueList.push_back(ent);
            }
        }
        std::sort(transPairs.begin(), transPairs.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        std::vector<CBaseEntity*> transparentList;
        for (auto& p : transPairs) transparentList.push_back(p.second);

        // =========================================================
        // PASS 0: CASCADED SHADOW MAPS (Depth Only)
        // =========================================================
        vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, shadowPipeline);
        vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, shadowPipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);

        for (uint32_t i = 0; i < SHADOW_CASCADES; i++) {
            VkRenderPassBeginInfo shadowPassInfo{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            shadowPassInfo.renderPass = shadowRenderPass;
            shadowPassInfo.framebuffer = shadowFramebuffers[i];
            shadowPassInfo.renderArea.extent = {SHADOW_DIM, SHADOW_DIM};

            VkClearValue clearDepth;
            clearDepth.depthStencil = {0.0f};
            shadowPassInfo.clearValueCount = 1;
            shadowPassInfo.pClearValues = &clearDepth;

            vkCmdBeginRenderPass(commandBuffers[currentFrame], &shadowPassInfo, VK_SUBPASS_CONTENTS_INLINE);

            VkViewport viewport{0.0f, 0.0f, (float)SHADOW_DIM, (float)SHADOW_DIM, 0.0f, 1.0f};
            vkCmdSetViewport(commandBuffers[currentFrame], 0, 1, &viewport);
            VkRect2D scissor{{0, 0}, {SHADOW_DIM, SHADOW_DIM}};
            vkCmdSetScissor(commandBuffers[currentFrame], 0, 1, &scissor);

            float scaledConstantBias = scene->environment.shadowBiasConstant * 100.0f;
            vkCmdSetDepthBias(commandBuffers[currentFrame], -scaledConstantBias, 0.0f, -scene->environment.shadowBiasSlope);

            // 1. Draw all STANDARD OPAQUE entities into the shadow map
            for (auto* ent : opaqueList) {
                MeshResource& mesh = meshes[ent->modelIndex];
                if (mesh.vertexBuffer.handle == VK_NULL_HANDLE) continue;

                VkBuffer vBuffers[] = { mesh.vertexBuffer.handle };
                VkDeviceSize offsets[] = {0};
                vkCmdBindVertexBuffers(commandBuffers[currentFrame], 0, 1, vBuffers, offsets);
                vkCmdBindIndexBuffer(commandBuffers[currentFrame], mesh.indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);

                ShadowPushConsts push{ globalData.lightSpaceMatrices[i], entityGPUIndices[ent] };
                vkCmdPushConstants(commandBuffers[currentFrame], shadowPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(ShadowPushConsts), &push);
                vkCmdDrawIndexed(commandBuffers[currentFrame], mesh.indexCount, 1, 0, 0, 0);
            }

            // 2. Draw instanced foliage into this shadow cascade (with wind + alpha cutout)
            if (!foliageDrawPlans.empty() && foliageShadowPipeline != VK_NULL_HANDLE) {
                vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, foliageShadowPipeline);
                vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, foliageShadowPipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);
                for (const auto& plan : foliageDrawPlans) {
                    if (plan.shadowCount == 0) continue;
                    const auto& batch = scene->foliageBatches[plan.batchIdx];
                    for (const auto& part : batch.parts) {
                        if (!part.castShadows) continue;
                        int meshID = (i >= 2 && part.lod1MeshID >= 0) ? part.lod1MeshID : part.lod0MeshID;
                        if (meshID < 0 || static_cast<size_t>(meshID) >= meshes.size()) continue;
                        MeshResource& mesh = meshes[meshID];
                        if (mesh.vertexBuffer.handle == VK_NULL_HANDLE) continue;

                        VkBuffer vBuffers[] = { mesh.vertexBuffer.handle };
                        VkDeviceSize offsets[] = { 0 };
                        vkCmdBindVertexBuffers(commandBuffers[currentFrame], 0, 1, vBuffers, offsets);
                        vkCmdBindIndexBuffer(commandBuffers[currentFrame], mesh.indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);

                        FoliageShadowPushConsts fPush{};
                        fPush.lightSpaceMatrix = globalData.lightSpaceMatrices[i];
                        fPush.firstInstance = plan.shadowFirst;
                        fPush.texID = part.textureID;
                        fPush.alphaCutoff = part.alphaCutoff;
                        fPush.windStrength = batch.windStrength;
                        fPush.windFrequency = batch.windFrequency;
                        vkCmdPushConstants(commandBuffers[currentFrame], foliageShadowPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(FoliageShadowPushConsts), &fPush);
                        vkCmdDrawIndexed(commandBuffers[currentFrame], mesh.indexCount, plan.shadowCount, 0, 0, 0);
                    }
                }
                // Restore standard shadow pipeline for next cascade iteration
                if (i + 1 < SHADOW_CASCADES) {
                    vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, shadowPipeline);
                    vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, shadowPipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);
                }
            }

            vkCmdEndRenderPass(commandBuffers[currentFrame]);
        }

        // =========================================================
        // PASS 1: OFFSCREEN SCENE (HDR), dynamically rendered
        // =========================================================
        beginViewportRendering(
            commandBuffers[currentFrame],
            targets,
            VK_ATTACHMENT_LOAD_OP_CLEAR,
            true);

            VkViewport viewport{0.0f, 0.0f, (float)targets.extent.width, (float)targets.extent.height, 0.0f, 1.0f};
            vkCmdSetViewport(commandBuffers[currentFrame], 0, 1, &viewport);
            VkRect2D scissor{{0, 0}, targets.extent};
            vkCmdSetScissor(commandBuffers[currentFrame], 0, 1, &scissor);

            // -----------------------------------------------------------------
            // DRAW SKYBOX [WORLD SPACE]
            // -----------------------------------------------------------------
            vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, skyPipeline);
            vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);
            {
                struct SkyboxPush {
                    glm::mat4 invViewProj;  
                    glm::vec4 sunDirection; 
                    glm::vec4 zenithColor;  
                    glm::vec4 horizonColor; 
                } skyPush;

                glm::mat4 viewNoTrans = glm::mat4(glm::mat3(view));
                skyPush.invViewProj = glm::inverse(proj * viewNoTrans);
                skyPush.sunDirection = glm::vec4(scene->environment.sunDirection, scene->environment.sunIntensity);
                skyPush.zenithColor = glm::vec4(glm::vec3(0.0f), static_cast<float>(scene->environment.skyType));
                skyPush.horizonColor = scene->environment.enableFog ? scene->environment.fogColor : glm::vec4(0.0f, 0.0f, 0.005f, 0.0f);

                vkCmdPushConstants(commandBuffers[currentFrame], pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SkyboxPush), &skyPush);
                vkCmdDraw(commandBuffers[currentFrame], 3, 1, 0, 0);
            }

            // Generic Draw Helper
            auto DrawList = [&](const std::vector<CBaseEntity*>& list) {
                for (auto* ent : list) {
                    MeshResource& mesh = meshes[ent->modelIndex];
                    if (mesh.vertexBuffer.handle == VK_NULL_HANDLE) continue;

                    VkBuffer vBuffers[] = { mesh.vertexBuffer.handle };
                    VkDeviceSize offsets[] = {0};
                    vkCmdBindVertexBuffers(commandBuffers[currentFrame], 0, 1, vBuffers, offsets);
                    vkCmdBindIndexBuffer(commandBuffers[currentFrame], mesh.indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);

                    PushConsts push{ entityGPUIndices[ent] };
                    vkCmdPushConstants(commandBuffers[currentFrame], pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConsts), &push);
                    vkCmdDrawIndexed(commandBuffers[currentFrame], mesh.indexCount, 1, 0, 0, 0);
                }
            };

            // -----------------------------------------------------------------
            // 1. DRAW OPAQUE & VOXEL TERRAIN
            // -----------------------------------------------------------------
            vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, opaquePipeline);
            vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);

            DrawList(opaqueList);

            // -----------------------------------------------------------------
            // 1B. DRAW INSTANCED FOLIAGE (LOD0 + LOD1, Double-Sided & Culled)
            // -----------------------------------------------------------------
            if (!foliageDrawPlans.empty() && foliagePipeline != VK_NULL_HANDLE) {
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

            // -----------------------------------------------------------------
            // 2. --- MODULAR ATMOSPHERE HOOK: Draw Atmosphere (Transparent Pass) ---
            // -----------------------------------------------------------------
            m_atmosphereModule.RecordCommands(
                commandBuffers[currentFrame], 
                pipelineLayout, 
                scene, 
                mainCamera, 
                proj, 
                view, 
                targets.extent
            );

            // -----------------------------------------------------------------
            // 3. ITERATIVE REFRACTION (TRANSPARENT PASS)
            // -----------------------------------------------------------------
            auto UpdateRefractionTexture = [&]() {
                VkImageMemoryBarrier barriers[2] = {};
                barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                barriers[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                barriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                barriers[0].image = targets.sceneColor.handle;
                barriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barriers[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                barriers[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
                barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

                barriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                barriers[1].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                barriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barriers[1].image = targets.refraction.handle;
                barriers[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barriers[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, targets.refractionMipLevels, 0, 1};
                barriers[1].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
                barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

                vkCmdPipelineBarrier(commandBuffers[currentFrame], VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, barriers);

                VkImageBlit blit{};
                blit.srcOffsets[1] = {(int32_t)targets.extent.width, (int32_t)targets.extent.height, 1};
                blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                blit.dstOffsets[1] = {(int32_t)targets.extent.width, (int32_t)targets.extent.height, 1};
                blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};

                vkCmdBlitImage(commandBuffers[currentFrame], targets.sceneColor.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, targets.refraction.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

                barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                barriers[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                barriers[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                vkCmdPipelineBarrier(commandBuffers[currentFrame], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barriers[0]);

                int32_t mipWidth = targets.extent.width;
                int32_t mipHeight = targets.extent.height;
                VkImageMemoryBarrier mipBarrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                mipBarrier.image = targets.refraction.handle;
                mipBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                mipBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                mipBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                mipBarrier.subresourceRange.layerCount = 1;
                mipBarrier.subresourceRange.levelCount = 1;

                for (uint32_t i = 1; i < targets.refractionMipLevels; i++) {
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

                    mipBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                    mipBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    mipBarrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                    mipBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                    vkCmdPipelineBarrier(commandBuffers[currentFrame], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &mipBarrier);

                    if (mipWidth > 1) mipWidth /= 2;
                    if (mipHeight > 1) mipHeight /= 2;
                }

                mipBarrier.subresourceRange.baseMipLevel = targets.refractionMipLevels - 1;
                mipBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                mipBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                mipBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                mipBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                vkCmdPipelineBarrier(commandBuffers[currentFrame], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &mipBarrier);
            };

            std::vector<CBaseEntity*> pureAlphaList;
            for (auto* transEnt : transparentList) {
                if (transEnt->transmission > 0.001f) {
                    UpdateRefractionTexture();

                    beginViewportRendering(
                        commandBuffers[currentFrame],
                        targets,
                        VK_ATTACHMENT_LOAD_OP_LOAD,
                        false);
                    vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, transparentPipeline);
                    vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);

                    std::vector<CBaseEntity*> singleList = { transEnt };
                    DrawList(singleList);

                    endViewportRendering(commandBuffers[currentFrame], targets, false);
                } else {
                    pureAlphaList.push_back(transEnt);
                }
            }

            if (!pureAlphaList.empty()) {
                beginViewportRendering(
                    commandBuffers[currentFrame],
                    targets,
                    VK_ATTACHMENT_LOAD_OP_LOAD,
                    false);
                vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, transparentPipeline);
                vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);

                DrawList(pureAlphaList);

                endViewportRendering(commandBuffers[currentFrame], targets, false);
            }
            // 4. WATER OBJECTS
            bool hasWater = false;
            std::vector<CBaseEntity*> waterList;
            for (auto* ent : scene->entities) {
                if (ent && ent->className == "prop_water") {
                    waterList.push_back(ent);
                    hasWater = true;
                }
            }

            if (hasWater) {
                UpdateRefractionTexture();

                beginViewportRendering(
                    commandBuffers[currentFrame],
                    targets,
                    VK_ATTACHMENT_LOAD_OP_LOAD,
                    false);
                vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, waterPipeline);
                vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);

                DrawList(waterList);
                endViewportRendering(commandBuffers[currentFrame], targets, false);
            }

        // 5. EDITOR SYMBOLS & OUTLINES
        beginViewportRendering(
            commandBuffers[currentFrame],
            targets,
            VK_ATTACHMENT_LOAD_OP_LOAD,
            false);
        VkViewport symbolViewport{0.0f, 0.0f, (float)targets.extent.width, (float)targets.extent.height, 0.0f, 1.0f};
        vkCmdSetViewport(commandBuffers[currentFrame], 0, 1, &symbolViewport);
        VkRect2D symbolScissor{{0, 0}, targets.extent};
        vkCmdSetScissor(commandBuffers[currentFrame], 0, 1, &symbolScissor);

        int selectedIndex = editorUI.GetSelectedObjectIndex();
        if (editorUI.GetShowSelectionOutline() && selectedIndex >= 0 && selectedIndex < scene->entities.size() && scene->entities[selectedIndex] != nullptr) {
            vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, outlinePipeline);
            vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &sceneDescriptorSet, 0, nullptr);

            auto drawOutline = [&](auto& self, CBaseEntity* ent) -> void {
                if (!ent) return; 
                if (ent->modelIndex >= 0 && ent->modelIndex < meshes.size()) {
                    MeshResource& mesh = meshes[ent->modelIndex];
                    if (mesh.vertexBuffer.handle != VK_NULL_HANDLE) {
                        VkBuffer vBuffers[] = { mesh.vertexBuffer.handle };
                        VkDeviceSize offsets[] = {0};
                        vkCmdBindVertexBuffers(commandBuffers[currentFrame], 0, 1, vBuffers, offsets);
                        vkCmdBindIndexBuffer(commandBuffers[currentFrame], mesh.indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);

                        PushConsts push{ entityGPUIndices[ent] };
                        vkCmdPushConstants(commandBuffers[currentFrame], pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConsts), &push);
                        vkCmdDrawIndexed(commandBuffers[currentFrame], mesh.indexCount, 1, 0, 0, 0);
                    }
                }
                for (CBaseEntity* child : ent->children) {
                    if (child != nullptr) self(self, child);
                }
            };

            drawOutline(drawOutline, scene->entities[selectedIndex]);
        }

        symbolServer.DrawSymbols(commandBuffers[currentFrame], mainCamera.Right, mainCamera.Up, sceneDescriptorSet, symbolTextureSet);
        endViewportRendering(commandBuffers[currentFrame], targets, false);

        // =========================================================
        // PASS 2: SCREEN SPACE REFLECTIONS (SSR)
        // =========================================================
        {
            VkRenderPassBeginInfo ssrPassInfo{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            ssrPassInfo.renderPass = ssrRenderPass;
            ssrPassInfo.framebuffer = targets.ssrFramebuffer;
            ssrPassInfo.renderArea.extent = targets.extent;

            VkClearValue ssrClear = {{{0.0f, 0.0f, 0.0f, 0.0f}}};
            ssrPassInfo.clearValueCount = 1;
            ssrPassInfo.pClearValues = &ssrClear;

            vkCmdBeginRenderPass(commandBuffers[currentFrame], &ssrPassInfo, VK_SUBPASS_CONTENTS_INLINE);

            if (renderSettings.enableSSR) {
                float scale = renderSettings.halfResSSR ? 0.5f : 1.0f;
                uint32_t currentWidth = static_cast<uint32_t>(targets.extent.width * scale);
                uint32_t currentHeight = static_cast<uint32_t>(targets.extent.height * scale);

                VkViewport ssrViewport{0.0f, 0.0f, (float)currentWidth, (float)currentHeight, 0.0f, 1.0f};
                vkCmdSetViewport(commandBuffers[currentFrame], 0, 1, &ssrViewport);
                VkRect2D ssrScissor{{0, 0}, {currentWidth, currentHeight}};
                vkCmdSetScissor(commandBuffers[currentFrame], 0, 1, &ssrScissor);

                vkCmdBindPipeline(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, ssrPipeline);
                vkCmdBindDescriptorSets(commandBuffers[currentFrame], VK_PIPELINE_BIND_POINT_GRAPHICS, ssrPipelineLayout, 0, 1, &targets.ssrDescriptorSet, 0, nullptr);

                SSRPushConstants ssrPush{ proj, view, glm::inverse(proj), glm::inverse(view) };
                vkCmdPushConstants(commandBuffers[currentFrame], ssrPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SSRPushConstants), &ssrPush);
                vkCmdDraw(commandBuffers[currentFrame], 3, 1, 0, 0);
            }
            vkCmdEndRenderPass(commandBuffers[currentFrame]);
        }        

        // =========================================================
        // PASS 3: BLOOM (DOWNSAMPLE & UPSAMPLE)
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

            postProcessSettings.ssaoUVScale = renderSettings.halfResSSAO ? 0.5f : 1.0f;
            postProcessSettings.ssrUVScale = renderSettings.halfResSSR ? 0.5f : 1.0f;

            vkCmdPushConstants(commandBuffers[currentFrame], compositePipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PostProcessPushConstants), &postProcessSettings);
            vkCmdDraw(commandBuffers[currentFrame], 3, 1, 0, 0);
        vkCmdEndRenderPass(commandBuffers[currentFrame]);

        // ---------------------------------------------------------
        // UI & SWAPCHAIN
        // ---------------------------------------------------------
        VkRenderPassBeginInfo swapChainPassInfo{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        swapChainPassInfo.renderPass = renderPass; 
        swapChainPassInfo.framebuffer = swapChainFramebuffers[imageIndex]; 
        swapChainPassInfo.renderArea.extent = swapChainExtent;
        
        // [FIX 1] EXPLICITLY CLEAR SWAPCHAIN DEPTH TO 1.0f (Far Plane)
        VkClearValue swapChainClears[2];
        swapChainClears[0].color = {{0.0f, 0.0f, 0.0f, 1.0f}}; // Black Background
        swapChainClears[1].depthStencil = {1.0f, 0};           // 1.0 Depth allows our UI to draw

        swapChainPassInfo.clearValueCount = 2; 
        swapChainPassInfo.pClearValues = swapChainClears;
            
        vkCmdBeginRenderPass(commandBuffers[currentFrame], &swapChainPassInfo, VK_SUBPASS_CONTENTS_INLINE);

        // =========================================================
        // ALWAYS RENDER THE MAIN WORKSPACE (ImGui Dockspace + Viewport)
        // =========================================================
        editorUI.Render(commandBuffers[currentFrame]); // ditching Imgui as soon as I can refactor the interface server.

        vkCmdEndRenderPass(commandBuffers[currentFrame]);
            
        // ---------------------------------------------------------
        // COMMAND BUFFER SUBMISSION & PRESENTATION
        // ---------------------------------------------------------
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
            if (vkQueueSubmit(graphicsQueue, 1, &submitInfo, inFlightFences[currentFrame]) != VK_SUCCESS) {
                throw std::runtime_error("failed to submit draw command buffer!");
            } 
        
            VkPresentInfoKHR presentInfo{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
            presentInfo.waitSemaphoreCount = 1;
            presentInfo.pWaitSemaphores = signalSemaphores;
            presentInfo.swapchainCount = 1;
            presentInfo.pSwapchains = &swapChain;
            presentInfo.pImageIndices = &imageIndex;
        
            result = vkQueuePresentKHR(presentQueue, &presentInfo);
        }
    
        if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
            recreateSwapChain(window);
        }
        symbolServer.ClearSymbols();
        currentFrame = (currentFrame + 1) % MAX_FRAMES_IN_FLIGHT;
    }

    VkCommandBuffer RenderingServer::beginSingleTimeCommands() {
        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandPool = commandPool;
        allocInfo.commandBufferCount = 1;

        VkCommandBuffer commandBuffer;
        vkAllocateCommandBuffers(device, &allocInfo, &commandBuffer);

        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

        vkBeginCommandBuffer(commandBuffer, &beginInfo);
        return commandBuffer;
    }

    void RenderingServer::endSingleTimeCommands(VkCommandBuffer commandBuffer) {
        vkEndCommandBuffer(commandBuffer);

        VkSubmitInfo submitInfo{};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &commandBuffer;

        // 1. Create a fence to track this specific submission
        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        VkFence fence;
        vkCreateFence(device, &fenceInfo, nullptr, &fence);

        {
            // 2. Lock the mutex ONLY for the split-second queue submission
            std::lock_guard<std::mutex> lock(queueMutex);
            vkQueueSubmit(graphicsQueue, 1, &submitInfo, fence);
        }

        // 3. Wait on the fence (Does not block the queue, only blocks this thread)
        vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);

        // 4. Cleanup
        vkDestroyFence(device, fence, nullptr);
        vkFreeCommandBuffers(device, commandPool, 1, &commandBuffer);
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
            destinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;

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
        imageInfo.mipLevels = 1; 
        imageInfo.arrayLayers = 6; // 6 faces!
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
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
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount = 6;
        vkCreateImageView(device, &viewInfo, nullptr, &resource.image.view);

        // 3. Map memory via Descriptor Set
        VkDescriptorSetAllocateInfo allocSetInfo{};
        allocSetInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocSetInfo.descriptorPool = descriptorPool;
        allocSetInfo.descriptorSetCount = 1;
        allocSetInfo.pSetLayouts = &computeDescriptorLayout;
        
        VkDescriptorSet computeSet = VK_NULL_HANDLE;
        if (vkAllocateDescriptorSets(device, &allocSetInfo, &computeSet) != VK_SUCCESS) {
            std::cerr << "[Compute Error] Failed to allocate compute descriptor set!" << std::endl;
            flatHDR.destroy();
            resource.image.destroy();
            return resource;
        }

        VkDescriptorImageInfo inputInfo{};
        inputInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        inputInfo.imageView = flatHDR.view;
        inputInfo.sampler = skySampler; 

        VkDescriptorImageInfo outputInfo{};
        outputInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL; // Compute writing layout
        outputInfo.imageView = resource.image.view;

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

        // Transition target to SHADER_READ_ONLY for the main render pass to sample
        transitionImageLayout(cmd, resource.image.handle, format, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 6);

        endSingleTimeCommands(cmd);

        // 5. Cleanup
        flatHDR.destroy();
        vkFreeDescriptorSets(device, descriptorPool, 1, &computeSet);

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

        VkPhysicalDeviceFeatures deviceFeatures{};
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

    VkShaderModule RenderingServer::createShaderModule(const std::vector<char>& code) {
        VkShaderModuleCreateInfo createInfo{};
        createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        createInfo.codeSize = code.size();
        createInfo.pCode = reinterpret_cast<const uint32_t*>(code.data());
        VkShaderModule shaderModule;
        if (vkCreateShaderModule(device, &createInfo, nullptr, &shaderModule) != VK_SUCCESS) return VK_NULL_HANDLE;
        return shaderModule;
    }

    bool RenderingServer::createViewportResources(ViewRenderTargets& targets) {
        const uint32_t width = targets.extent.width;
        const uint32_t height = targets.extent.height;
        targets.refractionMipLevels = static_cast<uint32_t>(std::floor(std::log2(std::max(width, height)))) + 1;


        const bool useMSAA = msaaSamples != VK_SAMPLE_COUNT_1_BIT;
        if (useMSAA) {
            VkPhysicalDeviceDepthStencilResolveProperties resolveProperties{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES
            };
            VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            properties.pNext = &resolveProperties;
            vkGetPhysicalDeviceProperties2(physicalDevice, &properties);
            if ((resolveProperties.supportedDepthResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT) == 0) {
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

        VkCommandBuffer sceneInitCmd = beginSingleTimeCommands();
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
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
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
        if (targets.sceneColor.view == VK_NULL_HANDLE ||
            targets.bloom.view == VK_NULL_HANDLE ||
            targets.ssr.view == VK_NULL_HANDLE) {
            return;
        }

        std::array<VkDescriptorImageInfo, 3> compositeInfos{};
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
        compositeInfos[2] = {
            targets.sampler,
            targets.ssr.view,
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

        std::array<VkDescriptorImageInfo, 3> ssrInfos{};
        ssrInfos[0] = {
            targets.sampler,
            targets.sceneColor.view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
        };
        ssrInfos[1] = {
            targets.sampler,
            targets.sceneNormal.view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
        };
        ssrInfos[2] = {
            targets.sampler,
            targets.sceneDepth.view,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
        };

        std::array<VkWriteDescriptorSet, 3> writes{};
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
        if (targets.bloomFramebuffer != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(device, targets.bloomFramebuffer, nullptr);
            targets.bloomFramebuffer = VK_NULL_HANDLE;
        }
        if (targets.finalFramebuffer != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(device, targets.finalFramebuffer, nullptr);
            targets.finalFramebuffer = VK_NULL_HANDLE;
        }
        if (targets.ssrFramebuffer != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(device, targets.ssrFramebuffer, nullptr);
            targets.ssrFramebuffer = VK_NULL_HANDLE;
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

        targets.refraction.destroy();
        targets.sceneColor.destroy();
        targets.sceneNormal.destroy();
        targets.sceneDepth.destroy();
        targets.sceneColorMSAA.destroy();
        targets.sceneNormalMSAA.destroy();
        targets.sceneDepthMSAA.destroy();
        targets.bloom.destroy();
        targets.finalColor.destroy();
        targets.ssr.destroy();

        targets.extent = {};
        targets.refractionMipLevels = 1;
    }

    void RenderingServer::SetTagEditorConfig(bool isTagEditor, const std::string& projectRoot) {
        editorUI.SetTagEditorMode(isTagEditor);
        editorUI.SetProjectRoot(projectRoot);
    }
    

    // --------------------------------------------------------------------
    // SERVER JANITOR LOOP
    // --------------------------------------------------------------------

    void RenderingServer::recreateSwapChain(SDL_Window* window) {
        int width = 0;
        int height = 0;
        SDL_Vulkan_GetDrawableSize(window, &width, &height);

        while (width == 0 || height == 0) {
            SDL_Vulkan_GetDrawableSize(window, &width, &height);
            SDL_WaitEvent(nullptr);
        }

        {
            std::lock_guard<std::mutex> lock(queueMutex);
            vkDeviceWaitIdle(device);
        }
        if (mainViewTargets.imguiDescriptorSet != VK_NULL_HANDLE) {
            ImGui_ImplVulkan_RemoveTexture(mainViewTargets.imguiDescriptorSet);
            mainViewTargets.imguiDescriptorSet = VK_NULL_HANDLE;
        }

        cleanupSwapChain();

        createSwapChain();
        createImageViews();
        createDepthResources();
        createFramebuffers();

        mainViewTargets.extent = swapChainExtent;
        createViewportResources(mainViewTargets);
        createSSRResources(mainViewTargets);
        createBloomResources(mainViewTargets);
        updateSSRDescriptors(mainViewTargets);
        updateCompositeDescriptors(mainViewTargets);

        if (mainViewTargets.finalColor.view != VK_NULL_HANDLE) {
            mainViewTargets.imguiDescriptorSet = ImGui_ImplVulkan_AddTexture(
                mainViewTargets.sampler,
                mainViewTargets.finalColor.view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }

        for (size_t i = 0; i < mainViewFrameResources.sceneDescriptorSets.size(); ++i) {
            VkDescriptorImageInfo refractionInfo{};
            refractionInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            refractionInfo.imageView = mainViewTargets.refractionView;
            refractionInfo.sampler = mainViewTargets.refractionSampler;

            VkWriteDescriptorSet refractionWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            refractionWrite.dstSet = mainViewFrameResources.sceneDescriptorSets[i];
            refractionWrite.dstBinding = 5;
            refractionWrite.dstArrayElement = 0;
            refractionWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            refractionWrite.descriptorCount = 1;
            refractionWrite.pImageInfo = &refractionInfo;

            VkDescriptorImageInfo depthInfo{};
            depthInfo.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
            depthInfo.imageView = mainViewTargets.sceneDepth.view;
            depthInfo.sampler = mainViewTargets.sampler;

            VkWriteDescriptorSet depthWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            depthWrite.dstSet = mainViewFrameResources.sceneDescriptorSets[i];
            depthWrite.dstBinding = 9;
            depthWrite.dstArrayElement = 0;
            depthWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            depthWrite.descriptorCount = 1;
            depthWrite.pImageInfo = &depthInfo;

            const VkWriteDescriptorSet recreatedImageWrites[] = {refractionWrite, depthWrite};
            vkUpdateDescriptorSets(device, 2, recreatedImageWrites, 0, nullptr);
        }
    }

    void RenderingServer::cleanupSwapChain() {
        destroyViewRenderTargets(mainViewTargets);

        for (auto framebuffer : swapChainFramebuffers) {
            vkDestroyFramebuffer(device, framebuffer, nullptr);
        }
        swapChainFramebuffers.clear();
        depthImage.destroy();

        for (auto imageView : swapChainImageViews) {
            vkDestroyImageView(device, imageView, nullptr);
        }
        swapChainImageViews.clear();
        if (swapChain != VK_NULL_HANDLE) {
            vkDestroySwapchainKHR(device, swapChain, nullptr);
            swapChain = VK_NULL_HANDLE;
        }

    }

    void RenderingServer::SetMSAASamples(VkSampleCountFlagBits newSamples) {

        if (msaaSamples == newSamples) return;

        {
            std::lock_guard<std::mutex> lock(queueMutex);
            vkDeviceWaitIdle(device); // now protected  
        }

        msaaSamples = newSamples;

        if (graphicsPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, graphicsPipeline,nullptr); graphicsPipeline = VK_NULL_HANDLE; }
        if (skyPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, skyPipeline, nullptr); skyPipeline = VK_NULL_HANDLE; }
        if (opaquePipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, opaquePipeline, nullptr);opaquePipeline = VK_NULL_HANDLE; }
        if (foliagePipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, foliagePipeline, nullptr); foliagePipeline = VK_NULL_HANDLE; }
        if (foliageCulledPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, foliageCulledPipeline, nullptr); foliageCulledPipeline = VK_NULL_HANDLE; }
        if (transparentPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, transparentPipeline, nullptr); transparentPipeline = VK_NULL_HANDLE; }
        if (waterPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, waterPipeline, nullptr); waterPipeline = VK_NULL_HANDLE; }
        if (outlinePipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, outlinePipeline, nullptr); outlinePipeline = VK_NULL_HANDLE; }
        symbolServer.Cleanup(device);

        recreateSwapChain(window);

        createGraphicsPipeline();
        createOpaquePipeline();
        createFoliagePipelines();
        createTransparentPipeline();
        createWaterPipeline();
        createOutlinePipeline();
        symbolServer.Initialize(
            device,
            SCENE_COLOR_FORMAT,
            SCENE_NORMAL_FORMAT,
            SCENE_DEPTH_FORMAT,
            msaaSamples,
            descriptorSetLayout,
            symbolTextureLayout);

        std::cout << "[Engine] MSAA successfully changed to " << newSamples << " samples." << std::endl;
    }

    void RenderingServer::shutdown() {
                
        if (device != VK_NULL_HANDLE) {
            
            // Lock the queue so background threads can't submit while Vulkan is spinning down.
            {
                std::lock_guard<std::mutex> lock(queueMutex);
                vkDeviceWaitIdle(device);
            }


            if (mainViewTargets.imguiDescriptorSet != VK_NULL_HANDLE) {
                ImGui_ImplVulkan_RemoveTexture(mainViewTargets.imguiDescriptorSet);
                mainViewTargets.imguiDescriptorSet = VK_NULL_HANDLE;
            }

            // 1. DESTROY TOP LEVEL
            symbolServer.Cleanup(device);
            editorUI.Shutdown(device);
            destroyViewFrameResources(mainViewFrameResources);
                    
            // 2. DESTROY PIPELINES (With Null Checks!)
            if (skyPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, skyPipeline, nullptr);
            if (graphicsPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, graphicsPipeline, nullptr);
            if (transparentPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, transparentPipeline, nullptr);
            if (opaquePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, opaquePipeline, nullptr);
            if (foliagePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, foliagePipeline, nullptr);
            if (foliageCulledPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, foliageCulledPipeline, nullptr);
            if (foliageShadowPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, foliageShadowPipeline, nullptr);
            if (waterPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, waterPipeline, nullptr);
            if (bloomPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, bloomPipeline, nullptr);
            if (compositePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, compositePipeline, nullptr);
            if (shadowPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, shadowPipeline, nullptr);
            if (ssrPipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, ssrPipeline, nullptr);
            if (equirectToCubePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, equirectToCubePipeline, nullptr);
            if (outlinePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, outlinePipeline, nullptr);
            if (pipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
            if (compositePipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, compositePipelineLayout, nullptr);
            if (shadowPipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, shadowPipelineLayout, nullptr);
            if (foliageShadowPipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, foliageShadowPipelineLayout, nullptr);
            if (ssrPipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, ssrPipelineLayout, nullptr);
            if (computePipelineLayout != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device, computePipelineLayout, nullptr); computePipelineLayout = VK_NULL_HANDLE; }
            if (symbolTextureLayout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, symbolTextureLayout, nullptr);
            if (postProcessLayout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, postProcessLayout, nullptr);
            if (ssrDescriptorLayout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, ssrDescriptorLayout, nullptr);
            if (computeDescriptorLayout != VK_NULL_HANDLE) { vkDestroyDescriptorSetLayout(device, computeDescriptorLayout, nullptr); computeDescriptorLayout = VK_NULL_HANDLE; }
            if (descriptorSetLayout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, descriptorSetLayout, nullptr);
            if (renderPass != VK_NULL_HANDLE) vkDestroyRenderPass(device, renderPass, nullptr);
            if (shadowRenderPass != VK_NULL_HANDLE) vkDestroyRenderPass(device, shadowRenderPass, nullptr);
        
            // 3. DESTROY SHADOWS
            for (auto fb : shadowFramebuffers) {
                if (fb != VK_NULL_HANDLE) vkDestroyFramebuffer(device, fb, nullptr);
            }
            shadowFramebuffers.clear();
            for (auto view : shadowCascadeViews) {
                if (view != VK_NULL_HANDLE) vkDestroyImageView(device, view, nullptr);
            }
            shadowCascadeViews.clear();
            if (shadowImageView != VK_NULL_HANDLE) vkDestroyImageView(device, shadowImageView, nullptr);
            if (shadowSampler != VK_NULL_HANDLE) vkDestroySampler(device, shadowSampler, nullptr);
            shadowImage.destroy();
            
            // 4. DESTROY EVERY SINGLE IMAGE
            speakerTexture.destroy(); 
            skyImage.destroy(); 
            mtsdfAtlasImage.destroy(); // Automatically destroys mtsdfAtlasView for you!
            if (mtsdfAtlasSampler != VK_NULL_HANDLE) vkDestroySampler(device, mtsdfAtlasSampler, nullptr);
            textureImage.destroy(); 
            positionBakeImage.destroy(); 
            normalBakeImage.destroy(); 
                    
            // 5. DESTROY BUFFERS
            counterBuffer.destroy();
            stagingVertBuffer.destroy();
            stagingIndexBuffer.destroy();
        
            // Explicitly destroy the RAII buffers using the correct '.handle' property!
            for (auto& mesh : meshes) {
                if (mesh.vertexBuffer.handle != VK_NULL_HANDLE) mesh.vertexBuffer.destroy();
                if (mesh.indexBuffer.handle != VK_NULL_HANDLE) mesh.indexBuffer.destroy();
            }
            meshes.clear(); 

            for (auto& tex : textureBank) tex.image.destroy();
            textureBank.clear();
            textureMap.clear();
        
            if (bakePipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, bakePipeline, nullptr);
            if (bakePipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, bakePipelineLayout, nullptr);
            if (bakeFramebuffer != VK_NULL_HANDLE) vkDestroyFramebuffer(device, bakeFramebuffer, nullptr);
            if (bakeRenderPass != VK_NULL_HANDLE) vkDestroyRenderPass(device, bakeRenderPass, nullptr);
            if (textureSampler != VK_NULL_HANDLE) vkDestroySampler(device, textureSampler, nullptr);
            if (skySampler != VK_NULL_HANDLE) vkDestroySampler(device, skySampler, nullptr);
            if (descriptorPool != VK_NULL_HANDLE) vkDestroyDescriptorPool(device, descriptorPool, nullptr);
            
            for (auto& buf : entityStorageBuffers) buf.destroy();
            entityStorageBuffers.clear();
            for (auto& buf : foliageStorageBuffers) buf.destroy();
            foliageStorageBuffers.clear();

        
            cleanupSwapChain();
            destroyPostProcessRenderPasses();
            
            for (size_t i = 0; i < imageAvailableSemaphores.size(); i++) { 
                if (renderFinishedSemaphores[i] != VK_NULL_HANDLE) vkDestroySemaphore(device, renderFinishedSemaphores[i], nullptr);
                if (imageAvailableSemaphores[i] != VK_NULL_HANDLE) vkDestroySemaphore(device, imageAvailableSemaphores[i], nullptr);
            }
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

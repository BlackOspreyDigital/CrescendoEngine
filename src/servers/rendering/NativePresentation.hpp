#pragma once

#include <cstdint>
#include <string>
#include <glm/vec2.hpp>
#include <vulkan/vulkan.h>

struct SDL_Window;

namespace Crescendo {
    class Camera;
    class RenderingServer;
    class BillboardSink;
    class Scene;
    enum class EngineState;
    struct ProjectFrame;

    // The host supplies the presentation implementation. RenderingServer keeps
    // ownership of the frame, swapchain, submission and GPU idle boundaries.
    class NativePresentation {
    public:
        virtual ~NativePresentation() = default;
        virtual void Initialize(RenderingServer* renderer, SDL_Window* window, VkInstance instance,
                                VkPhysicalDevice physicalDevice, VkDevice device, VkQueue graphicsQueue,
                                uint32_t queueFamilyIndex, VkRenderPass renderPass, uint32_t imageCount) = 0;
        virtual void Shutdown(VkDevice device) = 0;
        virtual void Prepare(Scene* scene, Camera& camera, VkDescriptorSet viewportDescriptor,
                             EngineState& engineState, const ProjectFrame& projectFrame) = 0;
        virtual void Render(VkCommandBuffer command) = 0;
        // Presentation-owned editor billboards; called only in Editor state
        // before frame command recording and before HDR bloom.
        virtual void GatherBillboards(BillboardSink&) {}

        // The image is sampled in VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL.
        // Release its registration before destroying the view or shutting down the host.
        virtual VkDescriptorSet RegisterTexture(VkSampler sampler, VkImageView view) = 0;
        virtual void UnregisterTexture(VkDescriptorSet descriptor) = 0;

        virtual glm::vec2 GetViewportSize() const = 0;
        virtual int GetOutlinedEntityIndex() const = 0;
        virtual void SetTagEditorMode(bool enabled) = 0;
        virtual void SetProjectRoot(const std::string& root) = 0;
        // Invalidate CPU references before scene teardown, then release any
        // project-owned presentation resources after GPU work is idle.
        virtual void PrepareProjectChange() = 0;
        virtual void ReleaseProjectResources() = 0;
    };
}

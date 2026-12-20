#pragma once

#include <cstddef>
#include <cstdint>
#include <vulkan/vulkan.h>

namespace Crescendo {
    enum class MaterialTextureChannel : uint32_t { RGB, R, G, B, A };

    struct MaterialTexturePreview {
        VkDescriptorSet texture = VK_NULL_HANDLE;
        VkExtent2D sourceExtent{};
        uint32_t mipLevels = 0;
        float u0 = 0.0f;
        float v0 = 0.0f;
        float u1 = 1.0f;
        float v1 = 1.0f;
    };

    struct MaterialTexturePreviewState;
    struct MaterialTexturePreviewStateDeleter {
        void operator()(MaterialTexturePreviewState* state) const;
    };
}

#include "KtxLoader.hpp"
#include "servers/rendering/RenderingServer.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <vector>
#include <deps/gli/gli/gli.hpp>
#include <ktx.h>

namespace Crescendo {
    namespace {
        bool supportsTextureFormat(VkPhysicalDevice device, VkFormat format, const ktxTexture2& texture) {
            VkFormatProperties formatProperties{};
            vkGetPhysicalDeviceFormatProperties(device, format, &formatProperties);
            constexpr VkFormatFeatureFlags required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
            if ((formatProperties.optimalTilingFeatures & required) != required) return false;

            VkImageFormatProperties imageProperties{};
            return vkGetPhysicalDeviceImageFormatProperties(device, format, VK_IMAGE_TYPE_2D,
                VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                0, &imageProperties) == VK_SUCCESS &&
                texture.baseWidth <= imageProperties.maxExtent.width &&
                texture.baseHeight <= imageProperties.maxExtent.height &&
                texture.numLevels <= imageProperties.maxMipLevels;
        }
    }

    VulkanImage KtxLoader::loadTexture(RenderingServer& renderer, const std::string& name,
        const void* bytes, size_t size, std::optional<bool> expectedSrgb, std::string* error) {
        auto fail = [&](const char* reason) -> VulkanImage {
            if (error) *error = reason;
            else std::cerr << "[KtxLoader] " << name << ": " << reason << '\n';
            return {};
        };

        ktxTexture2* raw = nullptr;
        const auto result = ktxTexture2_CreateFromMemory(static_cast<const ktx_uint8_t*>(bytes),
            size, KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &raw);
        if (result != KTX_SUCCESS) return fail(ktxErrorString(result));
        auto destroy = [](ktxTexture2* texture) { ktxTexture_Destroy(ktxTexture(texture)); };
        const std::unique_ptr<ktxTexture2, decltype(destroy)> texture(raw, destroy);
        if (texture->numDimensions != 2 || texture->isArray || texture->isCubemap || texture->generateMipmaps) {
            return fail("expected a standalone 2D texture without runtime mip generation");
        }
        if (texture->orientation.x != KTX_ORIENT_X_RIGHT || texture->orientation.y != KTX_ORIENT_Y_DOWN) {
            return fail("expected top-left texture orientation");
        }
        unsigned int swizzleLength;
        void* swizzle;
        if (ktxHashList_FindValue(&texture->kvDataHead, KTX_SWIZZLE_KEY, &swizzleLength, &swizzle) == KTX_SUCCESS &&
            (swizzleLength != sizeof("rgba") || std::memcmp(swizzle, "rgba", sizeof("rgba")) != 0)) {
            return fail("non-identity channel swizzles are not supported");
        }

        const auto transfer = ktxTexture2_GetTransferFunction_e(texture.get());
        if (transfer != KHR_DF_TRANSFER_SRGB && transfer != KHR_DF_TRANSFER_LINEAR) {
            return fail("expected sRGB or linear transfer");
        }
        const bool srgb = transfer == KHR_DF_TRANSFER_SRGB;
        if (expectedSrgb && *expectedSrgb != srgb)
            return fail(*expectedSrgb ? "KTX2 transfer does not match requested sRGB role" :
                "KTX2 transfer does not match requested linear role");
        const VkFormat bc7 = srgb ? VK_FORMAT_BC7_SRGB_BLOCK : VK_FORMAT_BC7_UNORM_BLOCK;
        const VkFormat rgba8 = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
        const auto supports = [&](VkFormat format) {
            return supportsTextureFormat(renderer.physicalDevice, format, *texture);
        };

        VkFormat format = static_cast<VkFormat>(texture->vkFormat);
        if (ktxTexture2_NeedsTranscoding(texture.get())) {
            const bool useBC7 = renderer.textureCompressionBC && supports(bc7);
            format = useBC7 ? bc7 : rgba8;
            if (!useBC7 && !supports(rgba8)) return fail("RGBA8 fallback is not supported by this device");
            const auto result = ktxTexture2_TranscodeBasis(texture.get(),
                useBC7 ? KTX_TTF_BC7_RGBA : KTX_TTF_RGBA32, 0);
            if (result != KTX_SUCCESS) return fail(ktxErrorString(result));
        } else if (format == bc7) {
            if (!renderer.textureCompressionBC || !supports(bc7)) {
                return fail("native BC7 is not supported by this device; cook a Basis or RGBA8 variant");
            }
        } else if (format != rgba8 || !supports(rgba8)) {
            return fail("expected a supported BC7 or RGBA8 image matching the declared transfer");
        }

        std::vector<VkBufferImageCopy> regions(texture->numLevels);
        uint32_t width = texture->baseWidth;
        uint32_t height = texture->baseHeight;
        for (uint32_t level = 0; level < texture->numLevels; ++level) {
            ktx_size_t offset;
            const auto result = ktxTexture_GetImageOffset(ktxTexture(texture.get()), level, 0, 0, &offset);
            if (result != KTX_SUCCESS) return fail(ktxErrorString(result));

            auto& region = regions[level];
            region.bufferOffset = offset;
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
            region.imageExtent = {width, height, 1};
            width = std::max(1u, width / 2);
            height = std::max(1u, height / 2);
        }

        return renderer.uploadTextureLevels(ktxTexture_GetData(ktxTexture(texture.get())),
            ktxTexture_GetDataSize(ktxTexture(texture.get())), texture->baseWidth, texture->baseHeight,
            format, regions.data(), texture->numLevels);
    }

    void RawCubemapData::free() {
        if (internalPtr) {
            // Delete the heap-allocated GLI texture to free the RAM
            delete static_cast<gli::texture_cube*>(internalPtr);
            internalPtr = nullptr;
            pixels = nullptr;
        }
    }

    RawCubemapData KtxLoader::loadCubemap(const std::string& path) {
        RawCubemapData data;

        gli::texture rawTex = gli::load(path);
        if (rawTex.empty() || rawTex.target() != gli::TARGET_CUBE) {
            std::cerr << "[KtxLoader] Invalid or missing cubemap file: " << path << std::endl;
            return data;
        }

        // Heap allocate the texture so it doesn't get destroyed when this function returns 
        gli::texture_cube* tex = new gli::texture_cube(rawTex);

        data.internalPtr = tex;
        data.pixels      = tex->data();
        data.totalSize   = tex->size();
        data.width       = static_cast<uint32_t>(tex->extent().x);
        data.height      = static_cast<uint32_t>(tex->extent().y);
        data.mipLevels   = static_cast<uint32_t>(tex->levels());

        std::cout << "[KtxLoader] Parsed Cubemap: " << path << " (mips: " << data.mipLevels << ")" << std::endl;
        return data;
    }
}
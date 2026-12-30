#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace Crescendo {
namespace Grove {

// CPU reference helpers for the Phase 11G/11G.1 reversed-Z Hi-Z pyramid.
// The compute shaders in src/shaders/grove_hiz.comp and src/shaders/grove_cull.comp
// follow the same floor-halving dimensions, source-footprint intervals and
// conservative minimum-depth comparison documented here.

inline uint32_t HiZPyramidMipCount(uint32_t width, uint32_t height) {
    uint32_t extent = std::max(1u, std::max(width, height));
    uint32_t levels = 1u;
    while (extent > 1u) {
        extent /= 2u;
        ++levels;
    }
    return levels;
}

inline uint32_t HiZLevelSize(uint32_t size, uint32_t level) {
    uint32_t result = std::max(1u, size);
    for (uint32_t i = 0; i < level && result > 1u; ++i) result /= 2u;
    return result;
}

// Inclusive source start and exclusive source end represented by one destination
// texel. Every source texel belongs to exactly one destination texel, including
// odd trailing rows/columns.
inline void HiZSourceSpan(uint32_t sourceSize, uint32_t destSize, uint32_t index,
                          uint32_t& start, uint32_t& end) {
    const uint64_t source = std::max(1u, sourceSize);
    const uint64_t dest = std::max(1u, destSize);
    const uint64_t i = std::min<uint64_t>(index, dest - 1u);
    start = static_cast<uint32_t>((i * source) / dest);
    end = static_cast<uint32_t>(((i + 1u) * source) / dest);
    if (end <= start) end = start + 1u;
    end = std::min<uint32_t>(end, static_cast<uint32_t>(source));
}

struct HiZPyramidCPU {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mipCount = 0;
    std::vector<std::vector<float>> levels;
};

inline HiZPyramidCPU BuildHiZPyramidCPU(const std::vector<float>& sceneDepth,
                                        uint32_t width, uint32_t height) {
    HiZPyramidCPU pyramid;
    pyramid.width = width;
    pyramid.height = height;
    pyramid.mipCount = HiZPyramidMipCount(width, height);
    pyramid.levels.resize(pyramid.mipCount);
    if (width == 0 || height == 0 || sceneDepth.size() < static_cast<size_t>(width) * height)
        return pyramid;
    pyramid.levels[0] = sceneDepth;
    uint32_t sourceWidth = width;
    uint32_t sourceHeight = height;
    for (uint32_t level = 1; level < pyramid.mipCount; ++level) {
        const uint32_t destWidth = std::max(1u, sourceWidth / 2u);
        const uint32_t destHeight = std::max(1u, sourceHeight / 2u);
        auto& dest = pyramid.levels[level];
        const auto& source = pyramid.levels[level - 1];
        dest.assign(static_cast<size_t>(destWidth) * destHeight, 1.0f);
        for (uint32_t y = 0; y < destHeight; ++y) {
            uint32_t y0 = 0;
            uint32_t y1 = 0;
            HiZSourceSpan(sourceHeight, destHeight, y, y0, y1);
            for (uint32_t x = 0; x < destWidth; ++x) {
                uint32_t x0 = 0;
                uint32_t x1 = 0;
                HiZSourceSpan(sourceWidth, destWidth, x, x0, x1);
                float minimum = 1.0f;
                for (uint32_t sy = y0; sy < y1; ++sy) {
                    for (uint32_t sx = x0; sx < x1; ++sx) {
                        minimum = std::min(minimum, source[static_cast<size_t>(sy) * sourceWidth + sx]);
                    }
                }
                dest[static_cast<size_t>(y) * destWidth + x] = minimum;
            }
        }
        sourceWidth = destWidth;
        sourceHeight = destHeight;
    }
    return pyramid;
}

struct HiZProjectedBounds {
    bool valid = false;
    float minX = 0.0f;
    float maxX = 0.0f;
    float minY = 0.0f;
    float maxY = 0.0f;
    float nearestZ = 0.0f; // Reversed-Z: maximum NDC depth over the bounds.
};

// Matches the conservative projected-AABB test in grove_cull.comp. Any corner
// behind or near the eye fails open (invalid) so uncertain projections remain
// visible.
inline HiZProjectedBounds ProjectHiZBounds(const glm::mat4& viewProj,
                                           const glm::vec3& boundsMin,
                                           const glm::vec3& boundsMax) {
    HiZProjectedBounds result;
    float minX = 1e30f;
    float maxX = -1e30f;
    float minY = 1e30f;
    float maxY = -1e30f;
    float nearestZ = -1e30f;
    for (uint32_t corner = 0; corner < 8u; ++corner) {
        const glm::vec3 point((corner & 1u) != 0u ? boundsMax.x : boundsMin.x,
                              (corner & 2u) != 0u ? boundsMax.y : boundsMin.y,
                              (corner & 4u) != 0u ? boundsMax.z : boundsMin.z);
        const glm::vec4 clip = viewProj * glm::vec4(point, 1.0f);
        if (clip.w <= 1e-5f) return result;
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        minX = std::min(minX, ndc.x);
        maxX = std::max(maxX, ndc.x);
        minY = std::min(minY, ndc.y);
        maxY = std::max(maxY, ndc.y);
        nearestZ = std::max(nearestZ, ndc.z);
    }
    if (nearestZ < 0.0f || nearestZ > 1.0f) return result;
    if (maxX < -1.0f || minX > 1.0f || maxY < -1.0f || minY > 1.0f) return result;
    result.valid = true;
    result.minX = std::clamp(minX, -1.0f, 1.0f);
    result.maxX = std::clamp(maxX, -1.0f, 1.0f);
    result.minY = std::clamp(minY, -1.0f, 1.0f);
    result.maxY = std::clamp(maxY, -1.0f, 1.0f);
    result.nearestZ = nearestZ;
    return result;
}

// Returns true only when the nearest possible point of the bounds is strictly
// behind the minimum (farthest) Hi-Z surface across every covered tile by at
// least `bias` in NDC depth. Equal, nearly equal and background-depth cases
// remain visible.
inline bool IsHiZOccluded(const HiZPyramidCPU& pyramid,
                          const HiZProjectedBounds& bounds,
                          uint32_t mipLevels,
                          float bias = 1e-5f) {
    if (!bounds.valid || mipLevels == 0 || pyramid.mipCount == 0 ||
        pyramid.levels.empty() || pyramid.width == 0 || pyramid.height == 0)
        return false;
    const glm::vec2 baseSize(static_cast<float>(pyramid.width), static_cast<float>(pyramid.height));
    const glm::vec2 pixelMin((bounds.minX * 0.5f + 0.5f) * baseSize.x,
                             (bounds.minY * 0.5f + 0.5f) * baseSize.y);
    const glm::vec2 pixelMax((bounds.maxX * 0.5f + 0.5f) * baseSize.x,
                             (bounds.maxY * 0.5f + 0.5f) * baseSize.y);
    const uint32_t maxMip = std::min<uint32_t>(mipLevels - 1u, pyramid.mipCount - 1u);
    uint32_t mip = 0;
    int tileMinX = 0;
    int tileMaxX = 0;
    int tileMinY = 0;
    int tileMaxY = 0;
    for (; mip <= maxMip; ++mip) {
        const uint32_t mipWidth = HiZLevelSize(pyramid.width, mip);
        const uint32_t mipHeight = HiZLevelSize(pyramid.height, mip);
        const float scaleX = static_cast<float>(mipWidth) / baseSize.x;
        const float scaleY = static_cast<float>(mipHeight) / baseSize.y;
        tileMinX = std::clamp(static_cast<int>(std::floor(pixelMin.x * scaleX)), 0,
                              static_cast<int>(mipWidth) - 1);
        tileMaxX = std::clamp(static_cast<int>(std::floor(pixelMax.x * scaleX)), 0,
                              static_cast<int>(mipWidth) - 1);
        tileMinY = std::clamp(static_cast<int>(std::floor(pixelMin.y * scaleY)), 0,
                              static_cast<int>(mipHeight) - 1);
        tileMaxY = std::clamp(static_cast<int>(std::floor(pixelMax.y * scaleY)), 0,
                              static_cast<int>(mipHeight) - 1);
        if (tileMaxX - tileMinX <= 1 && tileMaxY - tileMinY <= 1) break;
    }
    if (mip > maxMip) return false;
    const uint32_t mipWidth = HiZLevelSize(pyramid.width, mip);
    const auto& level = pyramid.levels[mip];
    float tileDepth = 1.0f;
    for (int y = tileMinY; y <= tileMaxY; ++y) {
        for (int x = tileMinX; x <= tileMaxX; ++x) {
            tileDepth = std::min(tileDepth,
                level[static_cast<size_t>(y) * mipWidth + static_cast<size_t>(x)]);
        }
    }
    return bounds.nearestZ + bias < tileDepth;
}

} // namespace Grove
} // namespace Crescendo

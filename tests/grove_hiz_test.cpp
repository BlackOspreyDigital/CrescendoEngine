#include <crescendo/GroveHiZ.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace Crescendo::Grove;

namespace {
void Expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void TestDimensionsAndSpans() {
    const std::vector<std::pair<uint32_t, uint32_t>> sizes = {
        {1, 1}, {1, 7}, {7, 1}, {3, 3}, {5, 3}, {7, 5}, {17, 9},
        {641, 479}, {1279, 719}, {1366, 768}, {1920, 1080},
        {2560, 1440}, {3440, 1440}, {3840, 2160}
    };
    for (const auto& [width, height] : sizes) {
        const uint32_t mips = HiZPyramidMipCount(width, height);
        for (uint32_t level = 0; level < mips; ++level) {
            const uint32_t mipW = HiZLevelSize(width, level);
            const uint32_t mipH = HiZLevelSize(height, level);
            Expect(mipW == std::max(1u, width / (1u << level)) ||
                   level >= 31, "Hi-Z level width does not match Vulkan floor halving");
            Expect(mipH == std::max(1u, height / (1u << level)) ||
                   level >= 31, "Hi-Z level height does not match Vulkan floor halving");
            uint32_t expectedStart = 0;
            for (uint32_t x = 0; x < mipW; ++x) {
                uint32_t start = 0;
                uint32_t end = 0;
                HiZSourceSpan(width, mipW, x, start, end);
                Expect(start == expectedStart && end > start && end <= width,
                       "Hi-Z x source spans are not contiguous or omit texels");
                expectedStart = end;
            }
            Expect(expectedStart == width, "Hi-Z x source spans omitted trailing columns");
            expectedStart = 0;
            for (uint32_t y = 0; y < mipH; ++y) {
                uint32_t start = 0;
                uint32_t end = 0;
                HiZSourceSpan(height, mipH, y, start, end);
                Expect(start == expectedStart && end > start && end <= height,
                       "Hi-Z y source spans are not contiguous or omit texels");
                expectedStart = end;
            }
            Expect(expectedStart == height, "Hi-Z y source spans omitted trailing rows");
        }
    }
    Expect(HiZPyramidMipCount(1, 1) == 1 && HiZPyramidMipCount(7, 5) == 3 &&
           HiZPyramidMipCount(641, 479) == 10 && HiZPyramidMipCount(3840, 2160) == 12,
           "Hi-Z mip count does not match Vulkan dimensions");
}

void TestConservativeReduction() {
    const std::vector<std::pair<uint32_t, uint32_t>> sizes = {
        {1, 1}, {1, 7}, {7, 1}, {3, 3}, {5, 3}, {7, 5}, {17, 9},
        {641, 479}, {1279, 719}, {1366, 768}, {1920, 1080},
        {2560, 1440}, {3440, 1440}, {3840, 2160}
    };
    for (const auto& [width, height] : sizes) {
        std::vector<float> depth(static_cast<size_t>(width) * height, 0.75f);
        // Put the farthest (reversed-Z background) samples on the final row,
        // final column and all four corners.
        for (uint32_t x = 0; x < width; ++x) depth[static_cast<size_t>(height - 1u) * width + x] = 0.0f;
        for (uint32_t y = 0; y < height; ++y) depth[static_cast<size_t>(y) * width + (width - 1u)] = 0.0f;
        depth[0] = 0.0f;
        const HiZPyramidCPU pyramid = BuildHiZPyramidCPU(depth, width, height);
        Expect(pyramid.mipCount == HiZPyramidMipCount(width, height),
               "CPU pyramid mip count differs from dimensions");
        Expect(pyramid.levels[0].size() == depth.size(),
               "CPU pyramid level 0 does not preserve full-resolution depth");
        // Every level must propagate the trailing-row/column background value.
        for (uint32_t level = 0; level < pyramid.mipCount; ++level) {
            const auto& values = pyramid.levels[level];
            Expect(!values.empty(), "CPU pyramid level is empty");
            const float minimum = *std::min_element(values.begin(), values.end());
            Expect(minimum == 0.0f,
                   "Hi-Z reduction omitted a trailing row/column or corner sample");
        }
        // The top level must remain the farthest (minimum) depth in reversed Z.
        Expect(pyramid.levels.back().front() == 0.0f,
               "Hi-Z pyramid root is not the conservative minimum depth");
    }
}

glm::mat4 ReversedOrtho() {
    // World x/y in [-1,1], camera looking down -Z from the origin; distance 1
    // maps to NDC depth 0.99 (near) and distance 100 to 0.0 (far).
    glm::mat4 vp(0.0f);
    vp[0][0] = 1.0f;
    vp[1][1] = 1.0f;
    vp[2][2] = 0.01f; // NDC z = 1 + 0.01 * z (reversed Z, w = 1)
    vp[3][2] = 1.0f;
    vp[3][3] = 1.0f;
    return vp;
}

void TestComparisonCases() {
    const uint32_t size = 8;
    std::vector<float> full(size * size, 0.5f);
    const auto fullPyramid = BuildHiZPyramidCPU(full, size, size);
    const glm::mat4 vp = ReversedOrtho();
    const glm::vec2 center(0.0f);
    const glm::vec3 half(0.2f, 0.2f, 0.0f);

    const auto boundsAtZ = [&](float zMin, float zMax) {
        return ProjectHiZBounds(vp, glm::vec3(center.x - half.x, center.y - half.y, zMin),
                                glm::vec3(center.x + half.x, center.y + half.y, zMax));
    };

    const auto fullyOccluded = boundsAtZ(-90.0f, -70.0f); // NDC 0.1..0.3
    Expect(fullyOccluded.valid && std::abs(fullyOccluded.nearestZ - 0.3f) < 1e-5f,
           "projected depth did not use the nearest reversed-Z corner");
    Expect(IsHiZOccluded(fullPyramid, fullyOccluded, fullPyramid.mipCount),
           "fully occluded bounds were not rejected");

    const auto fullyVisible = boundsAtZ(-20.0f, -10.0f);
    Expect(fullyVisible.valid && !IsHiZOccluded(fullPyramid, fullyVisible, fullPyramid.mipCount),
           "fully visible bounds were rejected");

    const auto inFront = boundsAtZ(-30.0f, -40.0f);
    Expect(inFront.valid && !IsHiZOccluded(fullPyramid, inFront, fullPyramid.mipCount),
           "bounds in front of an occluder were rejected");

    const auto intersecting = boundsAtZ(-70.0f, -40.0f);
    Expect(intersecting.valid && !IsHiZOccluded(fullPyramid, intersecting, fullPyramid.mipCount),
           "bounds intersecting an occluder were rejected");

    const auto equalDepth = boundsAtZ(-50.0f, -50.0f);
    Expect(equalDepth.valid && !IsHiZOccluded(fullPyramid, equalDepth, fullPyramid.mipCount),
           "equal-depth bounds were rejected");

    const auto nearlyEqual = boundsAtZ(-50.0005f, -50.0005f);
    Expect(nearlyEqual.valid && !IsHiZOccluded(fullPyramid, nearlyEqual, fullPyramid.mipCount),
           "nearly equal depths inside the bias were rejected");

    std::vector<float> background(size * size, 0.0f);
    const auto backgroundPyramid = BuildHiZPyramidCPU(background, size, size);
    Expect(!IsHiZOccluded(backgroundPyramid, fullyOccluded, backgroundPyramid.mipCount),
           "background depth incorrectly occluded bounds");

    // A foreground object covering only part of the bounds must fail open when
    // any covered tile contains background depth.
    std::vector<float> partial(size * size, 0.5f);
    for (uint32_t y = 0; y < size; ++y) {
        for (uint32_t x = 0; x < size / 2; ++x) partial[y * size + x] = 0.0f;
    }
    const auto partialPyramid = BuildHiZPyramidCPU(partial, size, size);
    const auto spanning = ProjectHiZBounds(vp, glm::vec3(-0.8f, -0.8f, -90.0f),
                                           glm::vec3(0.8f, 0.8f, -70.0f));
    Expect(spanning.valid && !IsHiZOccluded(partialPyramid, spanning, partialPyramid.mipCount),
           "partially covered bounds were rejected despite background coverage");

    // Near-plane crossing and offscreen bounds fail open.
    const auto crossingNear = ProjectHiZBounds(vp, glm::vec3(-0.2f, -0.2f, -20.0f),
                                               glm::vec3(0.2f, 0.2f, 5.0f));
    Expect(!crossingNear.valid, "near-plane-crossing bounds did not fail open");
    const auto offscreen = ProjectHiZBounds(vp, glm::vec3(2.0f, 2.0f, -90.0f),
                                            glm::vec3(3.0f, 3.0f, -70.0f));
    Expect(!offscreen.valid, "offscreen bounds did not fail open");

    // Edge-clamped bounds must conservatively test all covered mip texels.
    const auto edgeBounds = ProjectHiZBounds(vp, glm::vec3(-1.5f, -0.5f, -90.0f),
                                             glm::vec3(0.5f, 1.5f, -70.0f));
    Expect(edgeBounds.valid && edgeBounds.minX == -1.0f && edgeBounds.maxX == 0.5f &&
           edgeBounds.minY == -0.5f && edgeBounds.maxY == 1.0f,
           "partially offscreen bounds were not clamped to the Hi-Z screen rectangle");
    // A perspective camera inside or crossing the bounds must fail open, as
    // corners behind the eye have non-positive clip W.
    glm::mat4 perspective = glm::perspective(glm::radians(70.0f), 1.0f, 100.0f, 0.3f);
    perspective[1][1] *= -1.0f;
    const auto surrounding = ProjectHiZBounds(perspective, glm::vec3(-1.0f, -1.0f, -1.0f),
                                              glm::vec3(1.0f, 1.0f, 1.0f));
    Expect(!surrounding.valid, "bounds surrounding the camera did not fail open");
    const auto inFrontPerspective = ProjectHiZBounds(perspective, glm::vec3(-0.2f, -0.2f, -90.0f),
                                                      glm::vec3(0.2f, 0.2f, -70.0f));
    Expect(inFrontPerspective.valid, "bounds in front of a perspective camera were rejected");
}
} // namespace

int main() {
    try {
        TestDimensionsAndSpans();
        TestConservativeReduction();
        TestComparisonCases();
    } catch (const std::exception& error) {
        std::cerr << "Hi-Z correctness test failed: " << error.what() << '\n';
        return 1;
    }
    std::cout << "Hi-Z conservative reduction, dimensions and projection passed\n";
    return 0;
}

#include "MaterialMipFilter.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace Crescendo {
    namespace {
        struct ColorTransfer {
            std::array<float, 256> linear;
            std::array<uint8_t, 4097> srgb;

            ColorTransfer() {
                for (std::size_t i = 0; i < linear.size(); ++i) {
                    const float v = static_cast<float>(i) / 255.0f;
                    linear[i] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
                }
                for (std::size_t i = 0; i < srgb.size(); ++i) {
                    const float v = static_cast<float>(i) / (srgb.size() - 1);
                    const float encoded = v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
                    srgb[i] = static_cast<uint8_t>(encoded * 255.0f + 0.5f);
                }
            }
        };

        struct Footprint {
            uint64_t begin, end;
            uint32_t scale;

            uint32_t first() const { return static_cast<uint32_t>(begin / scale); }
            uint32_t last() const { return static_cast<uint32_t>((end - 1) / scale); }
            uint64_t weight(uint32_t i) const {
                return std::min(end, (uint64_t(i) + 1) * scale) - std::max(begin, uint64_t(i) * scale);
            }
        };

        uint8_t byte(float value) { return static_cast<uint8_t>(std::clamp(value, 0.0f, 255.0f) + 0.5f); }
    }

    void filterMaterialMip(const uint8_t* source, uint32_t width, uint32_t height, uint8_t* output, MaterialTextureRole role) {
        static const ColorTransfer transfer;
        const bool color = role == MaterialTextureRole::Color;
        const uint32_t dstWidth = std::max(1u, width / 2), dstHeight = std::max(1u, height / 2);
        const float invArea = 1.0f / (static_cast<float>(width) * height);
        // Integer footprints include partial edge texels on odd-sized images.
        for (uint32_t y = 0; y < dstHeight; ++y) {
            const Footprint rows{uint64_t(y) * height, (uint64_t(y) + 1) * height, dstHeight};
            for (uint32_t x = 0; x < dstWidth; ++x, output += 4) {
                const Footprint cols{uint64_t(x) * width, (uint64_t(x) + 1) * width, dstWidth};
                float sum[4]{};
                for (uint32_t sy = rows.first(); sy <= rows.last(); ++sy) {
                    const auto wy = rows.weight(sy);
                    const auto* pixel = source + (std::size_t(sy) * width + cols.first()) * 4;
                    for (uint32_t sx = cols.first(); sx <= cols.last(); ++sx, pixel += 4) {
                        const float weight = static_cast<float>(wy * cols.weight(sx));
                        for (int c = 0; c < 3; ++c) sum[c] += weight * (color ? transfer.linear[pixel[c]] : pixel[c]);
                        sum[3] += weight * pixel[3];
                    }
                }
                if (role == MaterialTextureRole::Normal) {
                    for (int c = 0; c < 3; ++c) sum[c] = sum[c] * (invArea / 127.5f) - 1.0f;
                    const float squareLength = sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2];
                    if (squareLength > 0.0001f) {
                        const float scale = 127.5f / std::sqrt(squareLength);
                        for (int c = 0; c < 3; ++c) output[c] = byte(sum[c] * scale + 127.5f);
                    } else {
                        // Opposing normals cancel. Use the flat tangent-space normal rather than amplifying byte noise.
                        output[0] = output[1] = 128;
                        output[2] = 255;
                    }
                } else if (color) {
                    for (int c = 0; c < 3; ++c) {
                        const float v = std::clamp(sum[c] * invArea, 0.0f, 1.0f);
                        output[c] = transfer.srgb[static_cast<std::size_t>(v * (transfer.srgb.size() - 1) + 0.5f)];
                    }
                } else {
                    for (int c = 0; c < 3; ++c) output[c] = byte(sum[c] * invArea);
                }
                output[3] = byte(sum[3] * invArea);
            }
        }
    }
}

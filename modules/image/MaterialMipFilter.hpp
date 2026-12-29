#pragma once

#include "scene/MaterialTextureRole.hpp"
#include <cstddef>
#include <cstdint>

namespace Crescendo {
    // RGBA8 in and out. Output dimensions are max(1, width / 2) by max(1, height / 2).
    void filterMaterialMip(const uint8_t* source, uint32_t width, uint32_t height, uint8_t* output, MaterialTextureRole role);

    // minAlpha is the first byte that passes the material's alpha test (nonzero).
    double materialAlphaCoverage(const uint8_t* rgba, std::size_t texels, uint8_t minAlpha);
    void preserveMaterialAlphaCoverage(uint8_t* rgba, std::size_t texels, uint8_t minAlpha, double coverage);
}

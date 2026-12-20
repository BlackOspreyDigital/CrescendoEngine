#pragma once

#include "scene/MaterialTextureRole.hpp"
#include <cstdint>

namespace Crescendo {
    // RGBA8 in and out. Output dimensions are max(1, width / 2) by max(1, height / 2).
    void filterMaterialMip(const uint8_t* source, uint32_t width, uint32_t height, uint8_t* output, MaterialTextureRole role);
}

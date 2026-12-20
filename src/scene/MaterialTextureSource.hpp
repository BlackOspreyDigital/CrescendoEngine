#pragma once

#include <array>
#include <cstddef>
#include <string>

namespace Crescendo {
    struct MaterialTextureSource {
        static constexpr std::size_t slotCount = 7;
        using TextureIDs = std::array<int, slotCount>;

        std::string modelPath;
        int mesh = -1;
        int primitive = -1;
        unsigned slots = 0;
    };
}

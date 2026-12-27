#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace Crescendo {
    // Must match Crescendo::ProjectMaxTextures in the public SDK header.
    inline constexpr uint32_t ProjectTextureSlotCount = 4;

    struct ProjectGraphicsInterface {
        bool usesUV = false;
        // Bit N is set when either stage declares combined sampler2D set 0 binding N.
        uint32_t textureBindings = 0;
    };

    // Empty on success; a stage-specific SPIR-V or Project Graphics ABI v1 diagnostic otherwise.
    // If supplied, it is written only on success.
    std::string ValidateProjectGraphics(const std::vector<uint32_t>& vertex,
                                        const std::vector<uint32_t>& fragment,
                                        ProjectGraphicsInterface* interface = nullptr);
}

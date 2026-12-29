#pragma once

#include <glm/vec3.hpp>
#include <cstddef>
#include <cstdint>

namespace Crescendo {
    class CBaseEntity;

    // One optional lightweight scene view for the active project. It draws the
    // current scene, not another simulation. Zero width or height disables it.
    struct AuxiliaryViewRequest {
        glm::dvec3 position{};
        glm::vec3 forward{0, 1, 0};
        glm::vec3 up{0, 0, 1};
        float horizontalFovDegrees = 90.0f;
        float nearClip = .15f;
        float farClip = 500.0f;
        uint32_t width = 0;
        uint32_t height = 0;
        // False reuses the last output. First activation and a new size still render.
        bool refresh = true;
        // Borrowed through this frame's render only. Exclusions affect this view,
        // not the scene or main camera. Supply children explicitly when needed.
        const CBaseEntity* const* excluded = nullptr;
        std::size_t excludedCount = 0;
    };

    struct AuxiliaryViewImage {
        // Opaque presentation texture ID. Use during the current HUD draw only;
        // the next frame may return another texture or no image.
        void* texture = nullptr;
        uint32_t width = 0;
        uint32_t height = 0;
        explicit operator bool() const { return texture != nullptr; }
    };

    struct AuxiliaryViewStats {
        // Latest update. GPU timing is delayed until its frame fence and may be
        // unavailable (-1). CPU timing measures view preparation/recording only.
        double cpuMilliseconds = -1.0;
        double gpuMilliseconds = -1.0;
        uint32_t drawCount = 0; // Includes sky.
        uint64_t updates = 0;
    };
}

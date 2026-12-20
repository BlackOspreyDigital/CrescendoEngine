#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include <glm/glm.hpp>

namespace Crescendo {

    enum class SkyCloudType;
    struct SkyCloudControls;

    struct alignas(16) AtmosphericCloudSprite {
        glm::vec4 centerAndRoll;     // Camera-relative center (m), roll (rad).
        glm::vec4 halfSizeSeedDepth; // Cloud card half extent (m), seed [0, 1), view depth (m) or lighting layer index.
        glm::vec4 tintAndOpacity;    // Linear daylight RGB, signed opacity (negative for a cirrus sheet).
    };

    static_assert(sizeof(AtmosphericCloudSprite) == 48);
    static_assert(offsetof(AtmosphericCloudSprite, halfSizeSeedDepth) == 16);
    static_assert(offsetof(AtmosphericCloudSprite, tintAndOpacity) == 32);

    class AtmosphericCloudField {
    public:
        static constexpr std::size_t maxSprites = 405;
        static constexpr std::array<float,3> lightingLayerHeights{245.0f,310.0f,640.0f};

        // Unit frustum normals face inward in camera-relative space; direction is unit camera forward.
        // Call while disabled too, to pause and resume wind without accumulating a hidden interval.
        std::uint32_t Update(bool enabled, SkyCloudType type, float speed, const SkyCloudControls& controls, double elapsedSeconds,
                             const glm::dvec3& camera, const glm::vec3& direction,
                             const std::array<glm::vec4, 6>& planes);
        const AtmosphericCloudSprite* Data() const { return m_sprites.data(); }
        const AtmosphericCloudSprite* LightingData() const { return m_lightingSprites.data(); }
        std::uint32_t LightingCount() const { return m_lightingCount; }
        std::uint32_t LightingMask() const { return m_lightingMask; }
        const glm::dvec2& WindMeters() const { return m_windMeters; }

    private:
        std::array<AtmosphericCloudSprite, maxSprites> m_sprites;
        std::array<AtmosphericCloudSprite, maxSprites> m_lightingSprites;
        std::uint32_t m_lightingCount = 0;
        std::uint32_t m_lightingMask = 0;
        std::optional<double> m_lastElapsedSeconds;
        glm::dvec2 m_windMeters{0.0};
    };
}

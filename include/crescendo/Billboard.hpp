#pragma once

#include <cstddef>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace Crescendo {

inline constexpr std::size_t BillboardCapacity = 8192;

// World-space center, full width/height in meters, roll in radians, linear HDR tint.
struct Billboard {
    glm::dvec3 center{0.0};
    glm::vec2 size{1.0f};
    float roll = 0.0f;
    glm::vec4 color{1.0f};
};

class BillboardSink {
public:
    virtual ~BillboardSink() = default;
    // Submit copies valid entries immediately, in submission order, until capacity.
    // Neither the input array nor the sink is retained across the gather call.
    virtual void Submit(const Billboard* sprites, std::size_t count) = 0;
};

struct BillboardStats {
    std::size_t submitted = 0;
    std::size_t accepted = 0;
    std::size_t invalid = 0;
    std::size_t overflow = 0;
    std::size_t drawCalls = 0;
    std::size_t uploadedBytes = 0;
    double preparationMicroseconds = 0.0;
};

} // namespace Crescendo

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <crescendo/MaterialTextureRole.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace Crescendo {

enum class ProjectBlend { Opaque, Alpha, Additive };
enum class ProjectCull { None, Back, Front };
using ProjectMaterialId = std::uint64_t;

// Project Graphics ABI: set 0 bindings 0..3 are optional combined sampler2D
// descriptors. An empty path binds the engine's white fallback view. Color
// textures use sRGB; Data and Normal textures use linear UNORM.
inline constexpr std::size_t ProjectMaxTextures = 4;

struct ProjectTextureConfig {
    std::string path;
    MaterialTextureRole role = MaterialTextureRole::Color;
};

struct ProjectMaterialDesc {
    std::string vertexShader;
    std::string fragmentShader;
    ProjectBlend blend = ProjectBlend::Opaque;
    ProjectCull cull = ProjectCull::Back;
    bool depthTest = true;
    bool depthWrite = true;
    std::array<ProjectTextureConfig, ProjectMaxTextures> textures{};
};

struct ProjectMaterialResult {
    ProjectMaterialId id = 0;
    std::string error;
    explicit operator bool() const { return id != 0; }
};

struct ProjectShaderReloadResult {
    std::size_t reloaded = 0;
    std::size_t failed = 0;
    std::string error;
    explicit operator bool() const { return failed == 0 && error.empty(); }
};

// Project Graphics ABI v1. A slot is one 32-bit word. Vectors fill successive
// slots; the shader reads raw uints, signed ints, or uintBitsToFloat as needed.
struct ProjectParameters {
    std::array<std::uint32_t, 16> words{};

    bool Set(std::size_t slot, std::uint32_t value) {
        if (slot >= words.size()) return false;
        words[slot] = value;
        return true;
    }
    bool Set(std::size_t slot, std::int32_t value) { return Set(slot, static_cast<std::uint32_t>(value)); }
    bool Set(std::size_t slot, float value) {
        static_assert(sizeof(float) == sizeof(std::uint32_t));
        std::uint32_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        return Set(slot, bits);
    }
    bool Set(std::size_t slot, glm::vec2 value) { return setVector(slot, value); }
    bool Set(std::size_t slot, glm::vec3 value) { return setVector(slot, value); }
    bool Set(std::size_t slot, glm::vec4 value) { return setVector(slot, value); }

private:
    template<class Vector>
    bool setVector(std::size_t slot, const Vector& value) {
        if (slot > words.size() - Vector::length()) return false;
        for (glm::length_t i = 0; i < Vector::length(); ++i) Set(slot + i, value[i]);
        return true;
    }
};

struct ProjectMaterialBinding {
    ProjectMaterialId material = 0;
    ProjectParameters parameters;
};

} // namespace Crescendo

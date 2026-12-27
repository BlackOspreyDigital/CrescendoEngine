#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <crescendo/ProjectMaterial.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace Crescendo {

class CBaseEntity;

inline constexpr std::size_t BillboardCapacity = 8192;
using BillboardMaterialId = std::uint64_t;

struct BillboardMaterialDesc {
    ProjectTextureConfig texture;
    float emissiveIntensity = 1.0f;
};

struct BillboardMaterialResult {
    BillboardMaterialId id = 0;
    std::string error;
    explicit operator bool() const { return id != 0; }
};

// World-space center, full width/height in meters, roll in radians, linear HDR tint.
struct Billboard {
    glm::dvec3 center{0.0};
    glm::vec2 size{1.0f};
    float roll = 0.0f;
    glm::vec4 color{1.0f};
    BillboardMaterialId material = 0; // The default procedural soft sprite.
    glm::vec4 uvRect{0.0f, 0.0f, 1.0f, 1.0f}; // uMin, vMin, uMax, vMax; top-left origin.
};

class BillboardSink {
public:
    virtual ~BillboardSink() = default;
    // Submit copies valid entries immediately, in submission order, until capacity.
    // Neither the input array nor the sink is retained across the gather call.
    virtual void Submit(const Billboard* sprites, std::size_t count) = 0;
};

// Renderer-neutral source for engine-owned scene effect billboards.
// Renderers call GatherSceneBillboards before project-session and editor billboards.
class SceneBillboardSource {
public:
    virtual ~SceneBillboardSource() = default;
    virtual void GatherSceneBillboards(BillboardSink& sink) = 0;
    // Optional editor coordination hooks. Custom sources can leave these as no-ops.
    virtual void SetWorkspacePreviewEntity(const CBaseEntity*) {}
    virtual bool ReloadAsset(std::string_view, std::string* error = nullptr) {
        if (error) error->clear();
        return true;
    }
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

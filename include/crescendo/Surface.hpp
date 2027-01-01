#pragma once

#include <crescendo/Heightfield.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Crescendo {

// Landscape layers are addressed by stable identifiers derived from their canonical
// names, never by texture filenames, colour values or renderer slot indices.
using SurfaceLayerId = uint64_t;
inline constexpr std::uint32_t MaxSurfaceLayers = 8;

inline constexpr std::string_view SurfaceBaseLayerName = "base";
inline constexpr std::string_view SurfaceGrassLayerName = "grass";
inline constexpr std::string_view SurfaceDirtLayerName = "dirt";
inline constexpr std::string_view SurfacePlanetLayerName = "planet";

uint64_t SurfaceLayerIdOf(std::string_view name);

struct SurfaceLayerWeight {
    SurfaceLayerId id = 0;
    float weight = 0.0f;
};

// One deterministic surface evaluation. `normal` and `up` are world-space unit vectors;
// `up` is the local surface normal axis (world +Z for heightfields, but arbitrary for
// future voxel planetary surfaces). `revision` changes whenever the sampled surface data
// changes so async consumers can invalidate stale results.
struct SurfaceSample {
    bool valid = false;
    glm::dvec3 position{0.0};
    glm::vec3 normal{0.0f, 0.0f, 1.0f};
    glm::vec3 up{0.0f, 0.0f, 1.0f};
    uint64_t revision = 0;
    std::uint32_t layerCount = 0;
    std::array<SurfaceLayerWeight, MaxSurfaceLayers> layers{};

    bool HasLayer(SurfaceLayerId id) const;
    float Weight(SurfaceLayerId id) const;
    float BaseWeight() const { return Weight(SurfaceLayerIdOf(SurfaceBaseLayerName)); }
    float TotalWeight() const;
};

// World-space sample request. Heightfields project the query onto their local surface
// plane; voxel/planet samplers may use `up` to choose a local frame.
struct SurfaceQuery {
    glm::dvec3 position{0.0};
    glm::dvec3 up{0.0, 0.0, 1.0};
};

class SurfaceSampler {
public:
    virtual ~SurfaceSampler() = default;
    virtual bool Sample(const SurfaceQuery& query, SurfaceSample& out) const = 0;
    virtual uint64_t Revision() const = 0;
    virtual void LayerNames(std::vector<std::string>& out) const = 0;
    virtual bool HasLayer(std::string_view name) const;
};

// Rigid-plus-scale placement for a locally Z-up surface (terrain tile entity transform).
struct SurfaceTransform {
    glm::dvec3 origin{0.0};
    glm::dquat rotation{1.0, 0.0, 0.0, 0.0};
    glm::dvec3 scale{1.0, 1.0, 1.0};

    static SurfaceTransform FromEntity(glm::dvec3 origin, glm::vec3 anglesDegrees, glm::vec3 scale);
    glm::dvec3 ToWorld(glm::dvec3 local) const;
    glm::dvec3 ToLocal(glm::dvec3 world) const;
    glm::dvec3 ToWorldNormal(glm::dvec3 local) const;
    glm::vec3 ToWorldDirection(glm::dvec3 local) const;
};

// Bilinear sample matching the landscape render mesh diagonal (a-b-c / b-d-c) and the
// shader blend weights: base = max(0, 1 - grass - dirt), grass, dirt.
bool SampleHeightfieldSurface(const Heightfield& field, const SurfaceTransform& transform,
                              uint64_t revision, const SurfaceQuery& query, SurfaceSample& out);
void HeightfieldSurfaceLayerNames(std::vector<std::string>& out);

class HeightfieldSurfaceSampler final : public SurfaceSampler {
public:
    HeightfieldSurfaceSampler(const Heightfield& field, SurfaceTransform transform = {},
                              uint64_t revision = 0)
        : field_(&field), transform_(transform), revision_(revision) {}

    bool Sample(const SurfaceQuery& query, SurfaceSample& out) const override {
        return SampleHeightfieldSurface(*field_, transform_, revision_, query, out);
    }
    uint64_t Revision() const override { return revision_; }
    void LayerNames(std::vector<std::string>& out) const override {
        HeightfieldSurfaceLayerNames(out);
    }
    bool HasLayer(std::string_view name) const override;

private:
    const Heightfield* field_ = nullptr;
    SurfaceTransform transform_;
    uint64_t revision_ = 0;
};

// Ordered composition for mixed landscapes (multiple tiles now, arbitrary surface
// providers such as voxel terrain or planets later). The first valid sample wins.
class CompositeSurfaceSampler final : public SurfaceSampler {
public:
    void AddSampler(std::shared_ptr<SurfaceSampler> sampler);
    void Clear() { samplers_.clear(); }

    bool Sample(const SurfaceQuery& query, SurfaceSample& out) const override;
    uint64_t Revision() const override;
    void LayerNames(std::vector<std::string>& out) const override;
    bool HasLayer(std::string_view name) const override;

private:
    std::vector<std::shared_ptr<SurfaceSampler>> samplers_;
};

} // namespace Crescendo

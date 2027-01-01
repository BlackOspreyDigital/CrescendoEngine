#pragma once
#include <crescendo/Planet.hpp>
#include <crescendo/PlanetDensity.hpp>
#include <crescendo/Surface.hpp>

#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Crescendo {

    // Stable revision covering both the procedural planet definition and its
    // world placement. Consumers can use this to invalidate cached samples.
    uint64_t PlanetSurfaceRevision(const PlanetDefinition& definition,
                                   const PlanetReferenceFrame& frame);

    // Samples the topmost planetary terrain surface along the radial direction
    // of `query.position`. The returned sample carries the world position,
    // terrain normal, radial `up`, planet revision and the stable "planet"
    // surface layer. Caves do not change the outer surface query.
    bool SamplePlanetSurface(const PlanetDefinition& definition,
                             const PlanetReferenceFrame& frame,
                             const SurfaceQuery& query,
                             SurfaceSample& out,
                             uint64_t revision = 0);

    class PlanetSurfaceSampler final : public SurfaceSampler {
    public:
        PlanetSurfaceSampler(const PlanetDefinition& definition,
                             const PlanetReferenceFrame& frame = {},
                             uint64_t revision = 0)
            : field_(definition), frame_(frame),
              revision_(revision != 0 ? revision : PlanetSurfaceRevision(definition, frame)) {}

        bool Sample(const SurfaceQuery& query, SurfaceSample& out) const override {
            return SamplePlanetSurface(field_.Definition(), frame_, query, out, revision_);
        }
        uint64_t Revision() const override { return revision_; }
        void LayerNames(std::vector<std::string>& out) const override;
        bool HasLayer(std::string_view name) const override {
            return name == SurfacePlanetLayerName;
        }

        const PlanetDefinition& Definition() const { return field_.Definition(); }
        const PlanetReferenceFrame& Frame() const { return frame_; }

    private:
        PlanetDensityField field_;
        PlanetReferenceFrame frame_;
        uint64_t revision_ = 0;
    };

    // Inverse-square gravity toward the planet center, clamped to the surface
    // magnitude inside the body. Returns zero for invalid/zero-radius queries.
    glm::dvec3 PlanetGravityAt(const PlanetDefinition& definition,
                               const PlanetReferenceFrame& frame,
                               glm::dvec3 worldPosition,
                               float surfaceGravity = 9.81f);

} // namespace Crescendo

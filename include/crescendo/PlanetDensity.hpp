#pragma once
#include <crescendo/Planet.hpp>
#include <glm/glm.hpp>

namespace Crescendo {

    // Deterministic signed-density field shared by mesh extraction, collision
    // queries and future streaming. Coordinates are planet-local (centered at
    // the reference frame origin); density is positive outside the surface and
    // negative inside. The field always supports full 3D isosurfaces; cave
    // carving is enabled by a nonzero caveAmplitude.
    class PlanetDensityField {
    public:
        explicit PlanetDensityField(const PlanetDefinition& definition = {});

        const PlanetDefinition& Definition() const { return definition_; }
        void SetDefinition(const PlanetDefinition& definition) { definition_ = definition; }

        float Evaluate(glm::dvec3 localPosition) const;
        glm::dvec3 EvaluateGradient(glm::dvec3 localPosition, double step = 0.0) const;
        float TerrainDisplacement(glm::dvec3 localDirection) const;
        float SurfaceRadiusAt(glm::dvec3 localDirection) const;
        bool HasCaves() const { return definition_.caveAmplitude > 0.0f; }

    private:
        PlanetDefinition definition_;
    };

} // namespace Crescendo

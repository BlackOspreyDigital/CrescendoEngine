#include "VoxelPlanetComponent.hpp"
#include <crescendo/BaseEntity.hpp>
#include <cmath>

namespace Crescendo::Voxel {
    namespace {
        bool Fail(std::string* error, const std::string& message) {
            if (error) *error = message;
            return false;
        }

        bool Finite(float value) {
            return std::isfinite(value);
        }
    }

    PlanetReferenceFrame VoxelPlanetComponent::ReferenceFrame() const {
        if (!owner) return {};
        return PlanetReferenceFrame::FromEntity(*owner);
    }

    bool VoxelPlanetComponent::Validate(std::string* error) const {
        std::string definitionError;
        if (!settings.Validate(&definitionError)) return Fail(error, definitionError);
        if (previewResolution < 8 || previewResolution > 256)
            return Fail(error, "PreviewResolution must be in [8, 256]");
        if (!Finite(atmosphereCeiling) || !Finite(atmosphereFloor) || !Finite(atmosphereIntensity) ||
            !Finite(mie) || atmosphereIntensity < 0.0f || mie < 0.0f)
            return Fail(error, "Atmosphere values must be finite and intensity/Mie non-negative");
        if (!Finite(rayleigh.x) || !Finite(rayleigh.y) || !Finite(rayleigh.z) ||
            rayleigh.x < 0.0f || rayleigh.y < 0.0f || rayleigh.z < 0.0f)
            return Fail(error, "Rayleigh coefficients must be finite and non-negative");
        std::string appearanceError;
        if (!appearance.Validate(&appearanceError)) return Fail(error, appearanceError);
        if (error) error->clear();
        return true;
    }
}

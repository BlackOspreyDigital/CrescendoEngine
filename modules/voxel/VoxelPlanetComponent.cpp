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
        if (streamingHierarchy.cellsPerChunk < 1 || streamingHierarchy.cellsPerChunk > 16 ||
            streamingHierarchy.maxLevel < 0 || streamingHierarchy.maxLevel > 10 ||
            streamingHierarchy.radialBandCount < 1 || streamingHierarchy.radialBandCount > 4)
            return Fail(error, "Streaming hierarchy settings are out of range");
        if (streamingSelection.minLevel < 0 ||
            streamingSelection.maxLevel < streamingSelection.minLevel ||
            streamingSelection.maxLevel > 10 || streamingSelection.maxChunks < 1 ||
            !Finite(streamingSelection.splitThreshold) || streamingSelection.splitThreshold <= 0.0f ||
            !Finite(streamingSelection.hysteresis) ||
            streamingSelection.hysteresis < 0.0f || streamingSelection.hysteresis > 1.0f)
            return Fail(error, "Streaming selection settings are out of range");
        if (streaming.workerThreads < 1 || streaming.workerThreads > 8 ||
            streaming.maxPendingJobs < 1 || streaming.maxPendingJobs > 64 ||
            streaming.maxResidentChunks < 1 || streaming.maxResidentBytes == 0 ||
            streaming.maxReadyBytes == 0 || streaming.maxUploadsPerUpdate < 1 ||
            streaming.maxUploadBytesPerUpdate == 0 || streaming.retirementDelayFrames < 0 ||
            !Finite(streaming.teleportDistance) || streaming.teleportDistance < 0.0f)
            return Fail(error, "Streaming budget settings are out of range");
        if (error) error->clear();
        return true;
    }
}

#include "VoxelPlanetComponent.hpp"
#include <crescendo/BaseEntity.hpp>
#include <crescendo/PlanetBiome.hpp>
#include <crescendo/VirtualFileSystem.hpp>
#include <cmath>
#include <filesystem>

namespace Crescendo::Voxel {
    namespace {
        bool Fail(std::string* error, const std::string& message) {
            if (error) *error = message;
            return false;
        }

        bool Finite(float value) {
            return std::isfinite(value);
        }

        uint64_t HashBytes(const std::vector<char>& bytes) {
            uint64_t hash = 14695981039346656037ULL;
            for (const unsigned char byte : bytes) {
                hash ^= byte;
                hash *= 1099511628211ULL;
            }
            return hash;
        }
    }

    bool VoxelPlanetComponent::LoadBiomeAsset(const std::string& uri, std::string* error) {
        if (uri.empty()) {
            if (error) *error = "biome asset path must not be empty";
            return false;
        }
        std::string pathError;
        const std::string canonical = VirtualFileSystem::Get().CanonicalProjectReference(uri, &pathError);
        if (canonical.empty()) {
            if (error) *error = pathError.empty() ? "invalid biome asset path" : pathError;
            return false;
        }
        const std::vector<char> bytes = VirtualFileSystem::Get().ReadFile(canonical);
        if (bytes.empty()) {
            if (error) *error = "biome asset could not be read: " + canonical;
            return false;
        }
        PlanetBiomeAsset asset;
        if (!ParsePlanetBiomeAssetJson(std::string_view(bytes.data(), bytes.size()), asset, error))
            return false;
        if (!ApplyPlanetBiomeAsset(asset, settings, appearance, error)) return false;
        biomeAssetPath = canonical;
        biomeAssetHash = HashBytes(bytes);
        if (error) error->clear();
        return true;
    }

    bool VoxelPlanetComponent::SaveBiomeAsset(std::string* error) {
        if (biomeAssetPath.empty()) {
            if (error) *error = "biome asset path must not be empty";
            return false;
        }
        PlanetBiomeAsset asset;
        asset.id = std::filesystem::path(biomeAssetPath).stem().string();
        if (asset.id.empty()) asset.id = "planet_biome";
        asset.biome = settings.biome;
        asset.appearance = appearance;
        if (!SavePlanetBiomeAsset(biomeAssetPath, asset, error)) {
            if (error && error->empty()) *error = "biome asset could not be written: " + biomeAssetPath;
            return false;
        }
        const std::vector<char> bytes = VirtualFileSystem::Get().ReadFile(biomeAssetPath);
        biomeAssetHash = bytes.empty() ? 0 : HashBytes(bytes);
        if (error) error->clear();
        return true;
    }

    bool VoxelPlanetComponent::RefreshBiomeAsset(bool force, std::string* error) {
        if (biomeAssetPath.empty()) {
            if (error) error->clear();
            return true;
        }
        const std::vector<char> bytes = VirtualFileSystem::Get().ReadFile(biomeAssetPath);
        if (bytes.empty()) {
            if (error) *error = "biome asset could not be read: " + biomeAssetPath;
            return false;
        }
        const uint64_t hash = HashBytes(bytes);
        if (!force && hash == biomeAssetHash) {
            if (error) error->clear();
            return true;
        }
        PlanetBiomeAsset asset;
        if (!ParsePlanetBiomeAssetJson(std::string_view(bytes.data(), bytes.size()), asset, error))
            return false;
        if (!ApplyPlanetBiomeAsset(asset, settings, appearance, error)) return false;
        biomeAssetHash = hash;
        if (error) error->clear();
        return true;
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

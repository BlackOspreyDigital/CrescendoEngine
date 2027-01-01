#pragma once
#include <crescendo/Planet.hpp>
#include <crescendo/Surface.hpp>

#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Crescendo {

    inline constexpr std::string_view SurfacePlanetLowlandLayerName = "planet_lowland";
    inline constexpr std::string_view SurfacePlanetRockLayerName = "planet_rock";
    inline constexpr std::string_view SurfacePlanetHighlandLayerName = "planet_highland";

    enum class PlanetBiomeKind : uint8_t {
        Lowland = 0,
        Rock = 1,
        Highland = 2
    };

    inline constexpr uint32_t PlanetBiomeAssetSchemaVersion = 1;

    // Authored biome asset combining classification controls and the planetary
    // surface palette. Assets are JSON documents loadable through the project
    // VFS and can be applied to a PlanetDefinition + PlanetSurfaceAppearance.
    struct PlanetBiomeAsset {
        uint32_t schemaVersion = PlanetBiomeAssetSchemaVersion;
        std::string id;
        PlanetBiomeSettings biome;
        PlanetSurfaceAppearance appearance;

        bool Validate(std::string* error = nullptr) const;
    };

    bool ParsePlanetBiomeAssetJson(std::string_view text, PlanetBiomeAsset& out,
                                   std::string* error = nullptr);
    std::string SerializePlanetBiomeAssetJson(const PlanetBiomeAsset& asset);
    bool LoadPlanetBiomeAsset(const std::string& uri, PlanetBiomeAsset& out,
                              std::string* error = nullptr);
    bool SavePlanetBiomeAsset(const std::string& uri, const PlanetBiomeAsset& asset,
                              std::string* error = nullptr);
    bool ApplyPlanetBiomeAsset(const PlanetBiomeAsset& asset, PlanetDefinition& definition,
                               PlanetSurfaceAppearance& appearance,
                               std::string* error = nullptr);

    // Captures current planet biome and appearance values into a validated,
    // serializable biome asset with the requested identifier.
    PlanetBiomeAsset MakePlanetBiomeAsset(const std::string& id,
                                          const PlanetDefinition& definition,
                                          const PlanetSurfaceAppearance& appearance);

    // Deterministic biome classification matching the procedural surface
    // material direction. Weights are normalized to sum to one so the layers
    // can be consumed directly by Grove/landscape surface filters.
    struct PlanetBiomeSample {
        bool valid = false;
        glm::dvec3 position{0.0};
        glm::vec3 normal{0.0f, 0.0f, 1.0f};
        glm::vec3 up{0.0f, 0.0f, 1.0f};
        uint64_t revision = 0;
        float lowlandWeight = 0.0f;
        float rockWeight = 0.0f;
        float highlandWeight = 0.0f;
        float altitude = 0.0f; // normalized terrain altitude
        float slope = 0.0f;    // 0 flat .. 1 steep, radial-frame slope
        // Deterministic normalized climate drivers in [0, 1].
        float temperature = 0.0f;
        float moisture = 0.0f;
        PlanetBiomeKind dominant = PlanetBiomeKind::Lowland;
    };

    // Samples deterministic biome weights at the radial terrain surface under
    // `worldPosition`. Invalid frames/definitions or a planet-center query
    // return an invalid sample.
    PlanetBiomeSample SamplePlanetBiome(const PlanetDefinition& definition,
                                        const PlanetReferenceFrame& frame,
                                        glm::dvec3 worldPosition,
                                        uint64_t revision = 0);

    void PlanetBiomeLayerNames(std::vector<std::string>& out);

    // SurfaceSampler adapter exposing the three stable biome layer names and
    // normalized weights. Use this for planetary scatter/vegetation readiness
    // without coupling the planet generator to Grove.
    class PlanetBiomeSurfaceSampler final : public SurfaceSampler {
    public:
        PlanetBiomeSurfaceSampler(const PlanetDefinition& definition,
                                  const PlanetReferenceFrame& frame = {},
                                  uint64_t revision = 0)
            : definition_(definition), frame_(frame), revision_(revision) {}

        bool Sample(const SurfaceQuery& query, SurfaceSample& out) const override;
        uint64_t Revision() const override;
        void LayerNames(std::vector<std::string>& out) const override;
        bool HasLayer(std::string_view name) const override;

    private:
        PlanetDefinition definition_;
        PlanetReferenceFrame frame_;
        uint64_t revision_ = 0;
    };

} // namespace Crescendo

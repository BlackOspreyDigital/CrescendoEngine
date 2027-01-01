#include <crescendo/GroveVegetation.hpp>
#include <crescendo/PlanetBiome.hpp>
#include <crescendo/PlanetSurface.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace Crescendo;
using namespace Crescendo::Grove;

namespace {
void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

PlanetDefinition TestPlanet(uint64_t seed = 77) {
    PlanetDefinition definition;
    definition.id = PlanetAllocateId();
    definition.seed = seed;
    definition.radius = 25000.0f;
    definition.amplitude = 1800.0f;
    definition.frequency = 0.00005f;
    definition.octaves = 4;
    definition.maxLOD = 4;
    definition.splitThreshold = 1.25f;
    return definition;
}

void CheckBiomeWeightsAndDeterminism() {
    const PlanetDefinition definition = TestPlanet();
    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {6000000.5, -1200000.25, 400000.75}, {12.0f, -18.0f, 41.0f},
        {1.0f, 1.0f, 1.0f});
    const glm::dvec3 direction = glm::normalize(glm::dvec3(0.4, -0.7, 0.55));
    const glm::dvec3 worldQuery = frame.ToWorld(
        direction * static_cast<double>(definition.radius + definition.amplitude));

    const PlanetBiomeSample biome = SamplePlanetBiome(definition, frame, worldQuery);
    Require(biome.valid, "planet biome sample failed");
    Require(biome.revision == PlanetSurfaceRevision(definition, frame) && biome.revision != 0,
            "planet biome revision is wrong");
    Require(biome.lowlandWeight >= 0.0f && biome.rockWeight >= 0.0f &&
            biome.highlandWeight >= 0.0f, "planet biome has negative weights");
    const float total = biome.lowlandWeight + biome.rockWeight + biome.highlandWeight;
    Require(std::abs(total - 1.0f) < 1e-4f, "planet biome weights are not normalized");
    Require(biome.altitude >= -0.35f && biome.altitude <= 1.25f,
            "planet biome altitude is outside range");
    Require(biome.slope >= 0.0f && biome.slope <= 1.0f,
            "planet biome slope is outside range");
    Require(glm::length(biome.normal) > 0.99f && glm::length(biome.normal) < 1.01f,
            "planet biome normal is not normalized");
    Require(glm::length(biome.up) > 0.99f && glm::length(biome.up) < 1.01f,
            "planet biome up is not normalized");
    const float maxWeight = std::max({biome.lowlandWeight, biome.rockWeight, biome.highlandWeight});
    if (biome.dominant == PlanetBiomeKind::Lowland)
        Require(biome.lowlandWeight == maxWeight, "biome dominant lowland mismatch");
    else if (biome.dominant == PlanetBiomeKind::Rock)
        Require(biome.rockWeight == maxWeight, "biome dominant rock mismatch");
    else
        Require(biome.highlandWeight == maxWeight, "biome dominant highland mismatch");

    const PlanetBiomeSample repeat = SamplePlanetBiome(definition, frame, worldQuery);
    Require(repeat.valid && repeat.lowlandWeight == biome.lowlandWeight &&
            repeat.rockWeight == biome.rockWeight &&
            repeat.highlandWeight == biome.highlandWeight &&
            repeat.dominant == biome.dominant, "planet biome sampling is not deterministic");

    SurfaceQuery query;
    query.position = worldQuery;
    SurfaceSample surface;
    Require(SamplePlanetSurface(definition, frame, query, surface) && surface.valid,
            "planet surface sample failed for biome comparison");
    Require(glm::length(biome.position - surface.position) < 1e-4,
            "planet biome position differs from surface sampler");
    Require(glm::length(biome.normal - surface.normal) < 1e-4f,
            "planet biome normal differs from surface sampler");

    PlanetDefinition rough = TestPlanet(77);
    rough.radius = 500.0f;
    rough.amplitude = 250.0f;
    rough.frequency = 0.012f;
    rough.octaves = 4;
    PlanetDefinition roughReseeded = rough;
    roughReseeded.seed = 12345;
    bool weightsChanged = false;
    bool surfaceChanged = false;
    for (int i = 0; i < 96 && !(weightsChanged && surfaceChanged); ++i) {
        const float fi = static_cast<float>(i);
        const glm::dvec3 dir = glm::normalize(glm::dvec3(
            std::sin(fi * 1.7f) * std::cos(fi * 0.37f),
            std::cos(fi * 0.9f),
            std::sin(fi * 2.3f + 0.5f)));
        const glm::dvec3 point = frame.ToWorld(
            dir * static_cast<double>(rough.radius));
        const PlanetBiomeSample a = SamplePlanetBiome(rough, frame, point);
        const PlanetBiomeSample b = SamplePlanetBiome(roughReseeded, frame, point);
        Require(a.valid && b.valid, "reseeded biome sample failed");
        weightsChanged = weightsChanged ||
            std::abs(a.lowlandWeight - b.lowlandWeight) > 1e-4f ||
            std::abs(a.rockWeight - b.rockWeight) > 1e-4f ||
            std::abs(a.highlandWeight - b.highlandWeight) > 1e-4f;
        surfaceChanged = surfaceChanged || glm::length(a.position - b.position) > 1e-3;
    }
    Require(surfaceChanged, "planet seed did not affect biome surface position");
    Require(weightsChanged, "planet seed did not affect biome weights");

    Require(!SamplePlanetBiome(definition, frame, frame.origin, 0).valid,
            "center biome query unexpectedly succeeded");
    PlanetDefinition invalidDefinition = definition;
    invalidDefinition.radius = -1.0f;
    Require(!SamplePlanetBiome(invalidDefinition, frame, worldQuery, 0).valid,
            "invalid planet definition unexpectedly produced a biome sample");

    PlanetDefinition authored = definition;
    authored.biome.rockSlopeStart = 0.999f;
    authored.biome.rockSlopeEnd = 1.0f;
    authored.biome.rockNoiseInfluence = 0.0f;
    authored.biome.rockHighlandReduction = 0.0f;
    authored.biome.highlandAltitudeStart = -1.0f;
    authored.biome.highlandAltitudeEnd = -0.9f;
    authored.biome.highlandNoiseInfluence = 0.0f;
    const PlanetBiomeSample authoredSample = SamplePlanetBiome(authored, frame, worldQuery);
    Require(authoredSample.valid && authoredSample.highlandWeight > 0.99f &&
            authoredSample.dominant == PlanetBiomeKind::Highland,
            "authored biome thresholds did not promote highland weights");
    Require(authoredSample.revision != biome.revision &&
            glm::length(authoredSample.position - biome.position) < 1e-6,
            "authored biome settings changed geometry or did not update revision");

    PlanetDefinition invalidBiome = definition;
    invalidBiome.biome.rockSlopeEnd = invalidBiome.biome.rockSlopeStart;
    std::string biomeError;
    Require(!invalidBiome.Validate(&biomeError) &&
            biomeError.find("Biome") != std::string::npos,
            "invalid authored biome range was accepted");
    Require(!SamplePlanetBiome(invalidBiome, frame, worldQuery).valid,
            "invalid authored biome settings produced a sample");
}

void CheckBiomeSurfaceSamplerAndGroveFilter() {
    const PlanetDefinition definition = TestPlanet();
    const PlanetReferenceFrame frame = PlanetReferenceFrame::FromEntity(
        {-2000000.0, 500000.0, 100000.0}, {0.0f, 0.0f, 20.0f}, {1.0f, 1.0f, 1.0f});
    const glm::dvec3 direction = glm::normalize(glm::dvec3(-0.2, 0.8, 0.55));
    const glm::dvec3 point = frame.ToWorld(direction * static_cast<double>(definition.radius));

    PlanetBiomeSurfaceSampler sampler(definition, frame, 4242);
    SurfaceQuery query;
    query.position = point;
    SurfaceSample sample;
    Require(sampler.Sample(query, sample) && sample.valid,
            "biome surface sampler failed");
    Require(sample.revision == 4242, "biome surface sampler revision is wrong");
    Require(sample.layerCount == 3, "biome surface sampler did not expose three layers");
    Require(std::abs(sample.TotalWeight() - 1.0f) < 1e-4f,
            "biome surface sampler weights are not normalized");
    Require(sampler.HasLayer(SurfacePlanetLowlandLayerName) &&
            sampler.HasLayer(SurfacePlanetRockLayerName) &&
            sampler.HasLayer(SurfacePlanetHighlandLayerName),
            "biome surface sampler missing a biome layer");
    Require(!sampler.HasLayer("grass"), "biome surface sampler exposed an unrelated layer");
    std::vector<std::string> names;
    sampler.LayerNames(names);
    Require(std::find(names.begin(), names.end(), "planet_lowland") != names.end() &&
            std::find(names.begin(), names.end(), "planet_rock") != names.end() &&
            std::find(names.begin(), names.end(), "planet_highland") != names.end(),
            "biome layer names are incomplete");

    // Grove surface-filter readiness: the unchanged scatter filter accepts the
    // normalized biome layers and rejects missing layers.
    ScatterSurfaceFilter allBiomes;
    allBiomes.enabled = true;
    allBiomes.allowedLayers = {"planet_lowland", "planet_rock", "planet_highland"};
    allBiomes.minAllowedWeight = 0.99;
    SurfaceFilterResult result = EvaluateScatterSurfaceFilter(allBiomes, sample);
    Require(result.state == SurfaceEligibility::Allowed,
            "Grove filter rejected the normalized biome layer set");

    ScatterSurfaceFilter missing;
    missing.enabled = true;
    missing.allowedLayers = {"grass"};
    missing.minAllowedWeight = 0.1;
    result = EvaluateScatterSurfaceFilter(missing, sample);
    Require(result.state == SurfaceEligibility::MissingData &&
            result.missingLayer == SurfaceLayerIdOf("grass"),
            "Grove filter did not report a missing non-planet layer");

    ScatterSurfaceFilter excludedAll;
    excludedAll.enabled = true;
    excludedAll.excludedLayers = {"planet_lowland", "planet_rock", "planet_highland"};
    excludedAll.excludedThreshold = 0.5;
    result = EvaluateScatterSurfaceFilter(excludedAll, sample);
    Require(result.state == SurfaceEligibility::Disallowed,
            "Grove filter did not reject an excluded normalized surface");
}

} // namespace

int main() {
    try {
        CheckBiomeWeightsAndDeterminism();
        CheckBiomeSurfaceSamplerAndGroveFilter();
        std::cout << "planet biome tests passed\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "planet biome test failed: " << exception.what() << "\n";
        return 1;
    }
}

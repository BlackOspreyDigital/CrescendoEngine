#pragma once

#include <crescendo/Component.hpp>
#include <crescendo/Vertex.hpp>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Crescendo {
    class CBaseEntity;
    class IRenderer;
    class Scene;
    struct EnvironmentSettings;

    struct RoadLightSettings {
        std::string model;
        float spacing = 45.0f;
        float setback = 2.5f;
        float height = 10.5f; // Emitter height above the model's origin.
        float modelYaw = 0.0f;
        float intensity = 4.0f;

        bool operator==(const RoadLightSettings& other) const {
            return model == other.model && spacing == other.spacing && setback == other.setback &&
                height == other.height && modelYaw == other.modelYaw && intensity == other.intensity;
        }
    };

    struct RoadSplinePoint {
        static constexpr double maxBankDegrees = 30.0;
        glm::dvec3 position;
        double bankDegrees = 0.0; // Positive raises the right edge in spline order.
    };

    struct RoadSplineSettings {
        static constexpr double terrainClearance = 0.08;
        std::vector<RoadSplinePoint> points;
        float width = 10.0f;
        float metersPerTile = 4.0f;
        std::string asphalt;
        bool edgeLines = false;
        bool cornerCurbs = false;
        bool closedLoop = false;
        bool startFinish = false;
        bool turnBarriers = false;
        float turnBarrierOffset = 0.04f; // Distance outside the paved edge, in meters.
        RoadLightSettings lights;
    };

    struct RoadSample {
        glm::dvec3 center;
        glm::dvec3 right; // Unit cross-section axis, including banking.
        size_t segment; // Control-point interval ending at this sample.
        double distance; // Arc length along the sampled centerline.
    };

    struct RoadTrackGate {
        glm::dvec3 center;
        glm::dvec2 forward;
        double halfWidth;
    };

    struct RoadTrackLayout {
        RoadTrackGate spawn;
        std::vector<RoadTrackGate> gates;
        bool circuit = false;
    };

    class RoadSplineComponent final : public Component {
    public:
        RoadSplineComponent(IRenderer& renderer, Scene& scene);
        ~RoadSplineComponent() override;
        std::string GetName() const override { return "Road Spline"; }

        const RoadSplineSettings& Settings() const { return settings; }
        const std::vector<RoadSample>& Samples() const { return samples; }
        const std::vector<std::unique_ptr<CBaseEntity>>& LightFixtures() const { return lightFixtures; }
        // Rebuild the committed driving surface, excluding vertical barriers. Vertices are local to owner.
        bool BuildGradingSurface(std::vector<Vertex>& vertices, std::vector<uint32_t>& indices) const;
        double FinishPaintLength() const; // Negative for a circuit; zero when paint is disabled.
        std::optional<RoadTrackLayout> TimingLayout() const;
        // A failed commit leaves the authored settings, mesh and collider unchanged.
        const char* Commit(RoadSplineSettings next);
        const char* FitToTerrain();
        // Keep fixture materials and spot emitters dark while a procedural
        // time-of-day scene is in daylight, like the vehicles' lamps.
        void SyncLighting(const EnvironmentSettings& environment);
        static std::optional<glm::dvec3> TerrainHit(const Scene& scene, glm::dvec3 start, glm::dvec3 displacement);

    private:
        IRenderer& renderer;
        Scene& scene;
        RoadSplineSettings settings;
        std::vector<RoadSample> samples;
        std::unique_ptr<Scene> lightModel;
        std::vector<std::unique_ptr<CBaseEntity>> lightFixtures;
        struct FixtureLightState {
            float emission = 0.0f;
            glm::vec3 emissiveRadiance{0.0f};
            int emissiveTextureID = 0;
        };
        std::vector<FixtureLightState> lightFixtureStates;
        bool lightFixturesLit = true;
        // The road owns an untracked static body; this is not an entity index.
        std::optional<uint32_t> body;
    };
}

#pragma once
#include <vector>
#include <string>
#include <algorithm>
#include <crescendo/BaseEntity.hpp>
#include <crescendo/FoliageTypes.hpp>
#include <crescendo/GroveVegetation.hpp>
#include <crescendo/Surface.hpp>

namespace Crescendo {

    enum class SkyType {
        SolidColor = 0,
        Procedural = 1,
        HDRMap = 2
    };
   
    enum class SkyCloudType { Mixed, Cumulus, Stratus, Cirrus, Overcast, Storm };

    struct SkyCloudControls {
        static constexpr float maxCoverage = 2.0f;
        static constexpr float minSize = 0.5f, maxSize = 1.5f;
        static constexpr float minCloudHeight = 20.0f, maxCloudHeight = 2000.0f;
        static constexpr float minHeightOffset = -100.0f, maxHeightOffset = 300.0f;
        static constexpr float fullTurn = 360.0f;

        float coverage = 1.0f;
        float opacity = 1.0f;
        float size = 1.0f;
        float height = 245.0f; // Base cloud layer height above the local voxel floor (m).
        float heightOffset = 0.0f;
        float windHeading = 0.0f; // Degrees toward +Y from +X.
    };

    struct FogClearSource {
        glm::vec3 position = glm::vec3(0.0f);
        float radius = 50.0f;
    };

    struct EnvironmentSettings {
        bool enableFog = false;
        SkyType skyType = SkyType::Procedural;
        bool enableSkyClouds = false;
        float skyCloudSpeed = 16.0f;
        SkyCloudType skyCloudType = SkyCloudType::Mixed;
        SkyCloudControls skyCloudControls;
        float rainIntensity = 1.0f;
        bool enableTimeOfDay = false;
        float timeOfDayHours = 12.0f;
        uint64_t primaryPlanetId = 0; // 0 selects the planet nearest the camera.
        bool enableStarMap = false;
        float starMapIntensity = 1.0f;
        
        glm::vec3 sunDirection = glm::normalize(glm::vec3(0.5f, -1.0f, -0.5f));
        glm::vec3 sunColor     = glm::vec3(1.0f, 0.95f, 0.8f);
        float     sunIntensity = 1.2f;
        
        glm::vec4 fogColor     = glm::vec4(0.5f, 0.6f, 0.7f, 0.02f); 
        glm::vec4 fogParams    = glm::vec4(0.0f, 0.0f, 0.0f, 0.0f); 
        glm::vec2 fogOfWarCenter = glm::vec2(-260.0f, 0.0f);
        float     fogOfWarRadius = 240.0f;
        std::vector<FogClearSource> fogClearSources;
        glm::vec3 skyColor     = glm::vec3(0.5f, 0.7f, 1.0f);
        glm::vec3 groundColor  = glm::vec3(0.0f, 0.0f, 0.0f);

        float ambientIntensity = 1.0f;
        float bloomIntensity = 1.0f;
        float exposure       = 1.0f;
        float gamma          = 2.2f; 
        float shadowBiasConstant = 1.25f; 
        float shadowBiasSlope = 1.75f;
    };

    class PhysicsServer;

    class Scene {
    public:
        std::vector<CBaseEntity*> entities;
        PhysicsServer* physics = nullptr;
        std::vector<FoliageBatch> foliageBatches;
        Grove::Vegetation vegetation;
        EnvironmentSettings environment; 
        std::string name = "Untitled Scene"; 

        // --- THE FAST CACHES ---
        CBaseEntity* activeSun = nullptr;
        CBaseEntity* activeSky = nullptr;
        std::vector<CBaseEntity*> planets;
        std::vector<CBaseEntity*> pointLights;

        ~Scene() { Clear(); }

        // Call this ONCE at the start of your main game loop (before rendering or physics)
        void RefreshCaches() {
            activeSun = nullptr;
            activeSky = nullptr;
            pointLights.clear();

            for (CBaseEntity* ent : entities) {
                if (!ent) continue;

                if (ent->className == "light_directional") activeSun = ent;
                else if (ent->className == "env_sky") activeSky = ent;
                else if (ent->className == "light_point") pointLights.push_back(ent);
            }
            RefreshPlanetCache();
        }
        void RefreshPlanetCache();
        CBaseEntity* CreateEntity(const std::string& className = "prop_dynamic") {
            CBaseEntity* ent = new CBaseEntity();
            ent->index = (int)entities.size();
            ent->className = className; 
            entities.push_back(ent);
            return ent;
        }

        void DeleteEntity(int index);
        // Static trunk collision bodies are untracked by entityBodyMap and owned by the scene.
        void SyncGroveCollision(PhysicsServer* physicsServer = nullptr);
        void ClearGroveCollision();
        std::size_t GroveCollisionBodyCount() const;

        // Landscape/material surface sampling. Returns the first valid provider sample;
        // heightfield terrain tiles are sampled through their entity transform.
        bool SampleSurface(const SurfaceQuery& query, SurfaceSample& out) const;
        std::vector<std::string> SurfaceLayerNames() const;
        bool HasSurfaceLayer(std::string_view name) const;
        uint64_t SurfaceRevision() const;

        void Clear(bool keepSky = false) {
            CBaseEntity* sky = nullptr;
            if (keepSky) {
                const auto it = std::find_if(entities.rbegin(), entities.rend(), [](const CBaseEntity* ent) {
                    return ent && ent->className == "env_sky";
                });
                if (it != entities.rend()) sky = *it;
            }

            for (auto* ent : entities) {
                if (ent != sky) delete ent;
            }
            entities.clear();
            if (sky) {
                sky->moveParent = nullptr;
                sky->children.clear();
                sky->index = 0;
                entities.push_back(sky);
            }
            foliageBatches.clear();
            ClearGroveCollision();
            vegetation.Clear();
            RefreshCaches(); // Clear caches to prevent dangling pointers
        }

    private:
        struct GroveCollisionEntry {
            std::string id;
            std::string species;
            glm::dvec3 position{0.0};
            float scale = 1.0f;
            uint32_t body = 0;
        };
        std::vector<GroveCollisionEntry> groveCollisionEntries;
        PhysicsServer* groveCollisionPhysics = nullptr;
        uint64_t groveCollisionRevision = 0;
        bool groveCollisionEnabled = false;
    };
}
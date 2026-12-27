#pragma once
#include <string>
#include <vector>
#include <memory>
#include <array>
#include <optional>
#include <crescendo/Component.hpp>
#include <crescendo/MaterialTextureSource.hpp>
#include <crescendo/ProjectMaterial.hpp>
#include <crescendo/Camera.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Crescendo {

class NetworkingServer;

class CBaseEntity;

struct SpotLightSettings {
    static constexpr float minRange = 0.1f;
    static constexpr float minOuterCone = 1.0f;
    static constexpr float maxOuterCone = 89.0f;

    float range = 15.0f;
    float innerCone = 20.0f; // Half-angles in degrees.
    float outerCone = 35.0f;
};

struct AmbientProbeSettings {
    static constexpr int maxActive = 8;
    static constexpr int maxShelters = 8;
    bool enabled = true;
    bool weatherShelter = false;
    float intensity = 1.0f;
    float skyReflection = 1.0f;
    float blendDistance = 1.5f;
};

class CBaseEntity {
public:
    
    int index = -1;
    std::string className;
    std::string targetName;

    std::string scriptPath = "";
    bool hasScript = false;

    void SetScript(const std::string& path) {
        scriptPath = path;
        hasScript = !path.empty();
    }

    glm::ivec3 sector = {0, 0, 0};
    glm::dvec3 origin = {0.0, 0.0, 0.0};       
    glm::vec3 angles = {0.0f, 0.0f, 0.0f};
    glm::vec3 scale  = {1.0f, 1.0f, 1.0f};

    glm::dvec3 savedOrigin = glm::dvec3(0.0);  
    glm::vec3 savedAngles = glm::vec3(0.0f);
    glm::vec3 savedScale = glm::vec3(1.0f);

    std::vector<Crescendo::Camera> cameras;
    
    int activeCameraIndex = -1; 
    // Helper to add a camera and make it active
    void AddCamera(const Crescendo::Camera& cam) {
        cameras.push_back(cam);
        if (activeCameraIndex == -1) activeCameraIndex = 0;
    }
    
    Crescendo::Camera* GetActiveCamera() {
        if (activeCameraIndex >= 0 && activeCameraIndex < static_cast<int>(cameras.size())) {
            return &cameras[activeCameraIndex];
        }
        return nullptr;
    }

    CBaseEntity* moveParent = nullptr;
    std::vector<CBaseEntity*> children;
    
    int modelIndex = -1;
    int textureID = 0;
    int normalTextureID = 0;
    int ormTextureID = 0; // Legacy packed ORM, or glTF metallic (B) / roughness (G)
    int occlusionTextureID = 0;
    float occlusionStrength = 1.0f;
    bool visible = true;
    bool roadTerrain = false;
    std::string modelPath = "";
    int modelMesh = -1;      // Source glTF mesh, not a renderer handle.
    int modelPrimitive = -1;
    std::string assetPath = "";
    // Canonical project:// reference to an attached Flux .vfx asset, if any.
    std::string vfxPath = "";

    // Runtime only. The renderer owns the material; the entity owns its parameters.
    std::unique_ptr<ProjectMaterialBinding> projectMaterial;

    // [BSDF DEFAULTS]
    float roughness = 0.0f;
    float metallic = 0.0f;
    float emission = 0.0f;
    float normalStrength = 0.0f;                                // default to 0 to assume no normal map
    enum class AlphaMode { Legacy = 0, Opaque = 1, Mask = 2, Blend = 3, DepthBlend = 4 };
    AlphaMode alphaMode = AlphaMode::Legacy;
    float alpha = 1.0f;
    float alphaCutoff = 0.5f;
    bool doubleSided = false;
    bool gltfOptics = false; // Base-color transmission tint and mesh-space thickness
    int transmissionTextureID = 0;
    int thicknessTextureID = 0;
    glm::vec3 emissiveRadiance{0.0f};
    int emissiveTextureID = 0;
    unsigned materialUV1 = 0; // Base color, transmission, thickness, normal, metallic/roughness, occlusion
    static constexpr size_t materialTextureSlotCount = MaterialTextureSource::slotCount;
    std::array<std::string, materialTextureSlotCount> materialTextureOverrides;
    // Unset inherits the draw's imported bindings; an empty model path explicitly clears them.
    std::optional<MaterialTextureSource> materialTextureSource;
    float transmission = 0.0f;                                  // 0.0 = Opaque, 1.0 = glass
    bool fastGlass = false; // Blended tint and reflection without a refraction snapshot.
    float thickness = 0.0f;                                     // average thickness
    float attenuationDistance = 1.0f;                           // World-space distance; zero means no absorption
    float ior = 1.5f;
    glm::vec3 attenuationColor = {1.0f, 1.0f, 1.0f};     // The color of the glass
    glm::vec3 albedoColor = {1.0f, 1.0f, 1.0f};   
    SpotLightSettings spotLight;
    AmbientProbeSettings ambientProbe;
    bool areaLightCastsShadow = false;
    float areaLightRange = 0.0f; // Zero preserves the unbounded rectangle.

    glm::quat Rotation() const { return glm::quat(glm::radians(angles)); }

    glm::vec3 SpotDirection() const {
        return Rotation() * glm::vec3(0.0f, 0.0f, -1.0f);
    }
    float clearcoat = 0.0f;                                     // advanced pbr sheedn and clearcoat ORM
    float clearcoatRoughness = 0.03f;
    float sheen = 0.0f;
    float specularWeight = 0.5f;
    float subsurface = 0.0f;
    float specularTint = 0.0f;
    float anisotropic = 0.0f;

    static constexpr float SECTOR_SIZE = 1024.0f;

    virtual ~CBaseEntity();
    
    // think system

    virtual void Spawn() {}
    virtual void Think(float deltaTime) {}

    // --- NETWORKING PROPERTIES ---
    // If this is a "node_network", it owns this server instance
    NetworkingServer* netServer = nullptr;

    // Connection Settings (Exposed to the Inspector)
    bool isHost = true;
    int networkPort = 7777;
    std::string networkIP = "127.0.0.1";

    // Replication
    bool syncTransform = false;
    uint32_t networkID = 0;

    // --- THE COMPONENT SYSTEM ---
    std::vector<std::unique_ptr<Component>> components;

    template<typename T, typename... Args>
    T* AddComponent(Args&&... args) {
        auto comp = std::make_unique<T>(std::forward<Args>(args)...);
        T* ptr = comp.get();
        comp->owner = this;
        components.push_back(std::move(comp));
        return ptr;
    }

    template<typename T>
    T* GetComponent() {
        for (auto& comp : components) {
            T* ptr = dynamic_cast<T*>(comp.get());
            if (ptr) return ptr;
        }
        return nullptr;
    }

    template<typename T>
    bool HasComponent() {
        return GetComponent<T>() != nullptr;
    }

    glm::vec3 GetRenderPosition(const glm::ivec3& cameraSector, const glm::dvec3& cameraOrigin) const {
        if (sector == cameraSector) {
            // Cast the 64-bit difference to a 32-bit vec3!
            return glm::vec3(origin - cameraOrigin);
        }

        glm::vec3 sectorDiff = glm::vec3(sector - cameraSector);
        
        // Cast the 64-bit difference to a 32-bit vec3 before adding it!
        return (sectorDiff * SECTOR_SIZE) + glm::vec3(origin - cameraOrigin);
    }
};
}
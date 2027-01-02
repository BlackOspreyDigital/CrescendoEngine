#pragma once
#include <crescendo/Billboard.hpp>
#include <crescendo/GroveProcedural.hpp>

#include "servers/rendering/MaterialTexturePreview.hpp"
#include "servers/rendering/GroveResidentStorage.hpp"

#include <array>
#include <cstdint>
#include <unordered_map>

#include "servers/rendering/IRenderer.hpp"
#include "servers/rendering/RenderTypes.hpp"
#include "servers/rendering/Vertex.hpp"
#include "scene/BaseEntity.hpp"
#include "Material.hpp"
#include "tiny_obj_loader.h"
#include <map>
#include <unordered_map>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_core.h>
#include <glm/glm.hpp>
#include <mutex>

#include "servers/rendering/vulkan/VulkanResources.hpp" 
#include <vector>
#include <optional>
#include <glm/glm.hpp>
#include <SDL2/SDL.h>
#include "servers/camera/Camera.hpp"
#include "core/EngineState.hpp"
#include "IO/ConfigManager.hpp"
#include "servers/rendering/vulkan/VulkanResources.hpp" 
#include "modules/atmosphere/AtmosphericClouds.hpp"
#include "servers/rendering/vulkan/VulkanResources.hpp"
#include <memory>

struct VmaAllocator_T;
typedef struct VmaAllocator_T* VmaAllocator;
struct VmaAllocation_T;
typedef struct VmaAllocation_T* VmaAllocation;
typedef uint32_t VmaAllocationCreateFlags;

namespace tinygltf { class Model; class Node; }

namespace Crescendo {
    class DisplayServer;
    class Scene;
    class CBaseEntity;
    class NativePresentation;
    struct MaterialSphereState;
    struct GrovePreviewState;

    // Editor-only Grove preview controls. Geometry uploads remain keyed by the
    // content hash; these fields only affect rendering and are never serialized
    // into runtime species assets.
    struct GrovePreviewRenderOptions {
        uint32_t width = 512;
        uint32_t height = 512;
        bool wireframe = false;
        bool shadedWireframe = false;
        bool showGrid = false;
        bool foliageOnly = false;
        bool branchesOnly = false;
        bool cardWireframe = false;
        bool showDebugMarkers = false;
        bool showCanopyEnvelope = false;
        bool showBranchSkeleton = false;
        bool showWhorlLevels = false;
        bool showAttachments = false;
        bool showGroundPlane = false;
        bool respectBackfaceCulling = false;
        std::string isolateGroup;
        glm::vec3 background{0.10f, 0.12f, 0.15f};
        glm::vec3 lightDirection{0.45f, -0.35f, 0.82f};
        float windTime = 0.0f;
        float windStrength = 0.0f;
        std::string highlightGroup;
    };
    struct AuxiliaryViewState;
    struct AuxiliaryViewStateDeleter {
        void operator()(AuxiliaryViewState*) const noexcept;
    };


    struct TextureResource {
        VulkanImage image;
        uint32_t id;
        TextureResource() = default;
        TextureResource(const TextureResource&) = delete;
        TextureResource& operator=(const TextureResource&) = delete;
        TextureResource(TextureResource&& other) noexcept = default;
        TextureResource& operator=(TextureResource&& other) noexcept = default;
    };

    struct ResourceCache {
        std::unordered_map<std::string, int32_t> textures;
        std::unordered_map<std::string, int32_t> meshes;
        std::unordered_map<std::string, MaterialTextureSource::TextureIDs> externalMaterialTextures;
    };

    struct ViewRenderTargets {
        VkExtent2D extent{};

        VulkanImage sceneColor;
        VulkanImage sceneNormal;
        VulkanImage sceneDepth;
        VulkanImage sceneColorMSAA;
        VulkanImage sceneNormalMSAA;
        VulkanImage sceneDepthMSAA;
        VulkanImage hiZDepth;
        std::vector<VkImageView> hiZStorageViews;
        VkDescriptorPool hiZDescriptorPool = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> hiZDescriptorSets;
        uint32_t hiZMipLevels = 1;
        // Receiver response and the matching environment contribution, in that order.
        std::array<VulkanImage, 2> reflectionTerms;
        std::array<VulkanImage, 2> reflectionTermsMSAA;

        VulkanImage refraction;
        VkImageView refractionView = VK_NULL_HANDLE;
        VkSampler refractionSampler = VK_NULL_HANDLE;
        uint32_t refractionMipLevels = 1;

        VulkanImage ssr;
        VkDescriptorSet ssrDescriptorSet = VK_NULL_HANDLE;

        VulkanImage bloom;
        VkFramebuffer bloomFramebuffer = VK_NULL_HANDLE;

        VulkanImage finalColor;
        VkFramebuffer finalFramebuffer = VK_NULL_HANDLE;
        VkDescriptorSet compositeDescriptorSet = VK_NULL_HANDLE;

        VkSampler sampler = VK_NULL_HANDLE;
        VkDescriptorSet imguiDescriptorSet = VK_NULL_HANDLE;
        VkDescriptorSet imguiNearestDescriptorSet = VK_NULL_HANDLE;
    };

    struct ViewFrameResources {
        std::vector<VulkanBuffer> globalUniformBuffers;
        std::vector<void*> globalUniformBuffersMapped;
        std::vector<VulkanBuffer> entityStorageBuffers;
        std::vector<void*> entityStorageBuffersMapped;
        std::vector<VulkanBuffer> foliageStorageBuffers;
        std::vector<void*> foliageStorageBuffersMapped;
        std::vector<VulkanBuffer> groveInstanceBuffers;
        std::vector<void*> groveInstanceBuffersMapped;
        std::vector<VulkanBuffer> groveShadowInstanceBuffers;
        std::vector<void*> groveShadowInstanceBuffersMapped;
        std::vector<VulkanBuffer> groveCulledInstanceBuffers;
        std::vector<void*> groveCulledInstanceBuffersMapped;
        std::vector<VulkanBuffer> groveIndirectBuffers;
        std::vector<void*> groveIndirectBuffersMapped;
        std::vector<VulkanBuffer> groveImpostorInstanceBuffers;
        std::vector<void*> groveImpostorInstanceBuffersMapped;
        std::vector<VulkanBuffer> groveHiZCounterBuffers;
        std::vector<void*> groveHiZCounterBuffersMapped;
        std::vector<VulkanBuffer> cloudSpriteBuffers;
        std::vector<void*> cloudSpriteBuffersMapped;
        std::vector<VulkanBuffer> billboardBuffers;
        std::vector<void*> billboardBuffersMapped;
        std::vector<VulkanBuffer> planetBatchVertexBuffers;
        std::vector<void*> planetBatchVertexBuffersMapped;
        std::vector<VulkanBuffer> planetBatchIndexBuffers;
        std::vector<void*> planetBatchIndexBuffersMapped;
        std::vector<VkDeviceSize> planetBatchVertexCapacities;
        std::vector<VkDeviceSize> planetBatchIndexCapacities;
        std::vector<VkDescriptorSet> sceneDescriptorSets;
    };

    struct RenderView {
        ViewRenderTargets targets;
        ViewFrameResources frames;
        Camera camera;
        Scene* scene = nullptr;
        bool enabled = true;
    };

    struct QueueFamilyIndices {
        std::optional<uint32_t> graphicsFamily;
        std::optional<uint32_t> presentFamily;
        bool isComplete() { return graphicsFamily.has_value() && presentFamily.has_value(); }
    };

    struct SwapChainSupportDetails {
       VkSurfaceCapabilitiesKHR capabilities;
       std::vector<VkSurfaceFormatKHR> formats;
       std::vector<VkPresentModeKHR> presentModes; 
    };
    
    struct EntityData {
        glm::vec4 pos;                          // .w = road asphalt or terrain dirt tile size in meters
        glm::vec4 rot;                          // .xyz = Euler Angles (Radians), .w = occlusion strength
        glm::vec4 scale;                        // .xyz = Scale, .w = signed road course length
        glm::vec4 sphereBounds;                 // .xyz = terrain grass/dirt texture IDs and grass tile size, .w = planet radius
        glm::vec4 albedoTint;
        glm::vec4 pbrParams;
        glm::vec4 volumeParams;
        glm::vec4 volumeColor;
        glm::vec4 advancedPbr;                  // x = Clearcoat, y = CoatRough, z = Sheen, w = ormTexID
        glm::vec4 extendedPbr;                  // x = Subsurface, y = Specular, z = SpecularTint, w = Anisotropic
        glm::vec4 alphaParams;                   // alpha, mode, cutoff, texture UV1 mask and surface flags
        glm::vec4 volumeTextures;                // transmission ID, thickness ID, optics flags, occlusion ID
        glm::vec4 emissive;                      // rgb = imported emissive radiance, w = texture ID
        glm::vec4 planetCenter;                  // xyz = planet center camera-relative, w = seed phase
        glm::vec4 planetLocal;                   // xyz = chunk local center (planet-local), w = amplitude
        glm::vec4 planetRockColor;               // rgb = rock palette
        glm::vec4 planetHighColor;               // rgb = highland palette
    };

    struct GroveGPUInstance {
        glm::mat4 model{1.0f};
        glm::vec4 tint{1.0f}; // rgb tint, a = signed LOD fade weight (negative = inverted dither phase)
        glm::vec4 wind{0.0f}; // x = instance wind phase in radians, y = wind stiffness
        glm::vec4 planet{0.0f}; // xyz = exact planet center camera-relative, w = base radius (0 = legacy)
    };
    static_assert(sizeof(GroveGPUInstance) == 112);

    struct GroveImpostorGPUInstance {
        glm::mat4 model{1.0f};
        glm::vec4 atlas{1.0f, 1.0f, 1.0f, 0.0f}; // columns, rows, view count
        glm::vec4 frame{0.0f};                    // local frame center xyz, frame size w
        glm::vec4 tint{1.0f};
        glm::vec4 planet{0.0f};                   // xyz = exact planet center camera-relative, w = base radius
    };
    static_assert(sizeof(GroveImpostorGPUInstance) == 128);

    struct GroveCullPushConsts {
        glm::vec4 planes[6];
        uint32_t inputOffset = 0;
        uint32_t inputCount = 0;
        uint32_t outputOffset = 0;
        uint32_t commandIndex = 0;
        uint32_t indexCount = 0;
        float boundingRadius = 0.0f;
        uint32_t inputKind = 0;
        uint32_t outputCapacity = 0;
    };
    static_assert(sizeof(GroveCullPushConsts) == 128);

    struct FoliageGPUInstance {
        glm::vec4 posAndYaw;     // xyz = camera-relative render pos, w = yaw radians
        glm::vec4 scaleAndPhase; // xyz = scale, w = wind phase
        glm::vec4 tintAndParams; // rgb = tint, w = wind/subsurface weight
    };

    struct FoliagePushConsts {
        uint32_t firstInstance;
        int32_t texID;
        int32_t normalTexID;
        float roughness;
        float subsurface;
        float alphaCutoff;
        float windStrength;
        float windFrequency;
    };

    struct FoliageShadowPushConsts {
        glm::mat4 lightSpaceMatrix;
        uint32_t firstInstance;
        int32_t texID;
        float alphaCutoff;
        float windStrength;
        float windFrequency;
        float _pad0;
        float _pad1;
        float _pad2;
    };

    struct PointLight {
        glm::vec4 positionAndRadius;
        glm::vec4 colorAndIntensity;
    };

    // std140 array stride rounds the scalar tail up to a vec4.
    struct alignas(16) SpotCone {
        glm::vec4 directionAndInnerCos;
        float outerCos = 0.0f;
    };
    static_assert(sizeof(SpotCone) == 32);

    struct AreaLight {
        glm::vec4 center;
        glm::vec4 rightAndHalfWidth;
        glm::vec4 upAndHalfHeight;
        glm::vec4 colorAndIntensity;
        glm::vec4 influence; // x = range in meters; zero is unbounded
    };
    static_assert(sizeof(AreaLight) == 80);

    struct DirectionalLight {

    };

    struct alignas(16) AmbientProbeGPU {
        glm::vec4 centerAndBlend;
        glm::vec4 halfSizeAndReflection;
        glm::vec4 tintAndIntensity;
        glm::vec4 inverseRotation;
    };
    static_assert(sizeof(AmbientProbeGPU) == 64);

    struct alignas(16) WeatherShelterGPU {
        glm::vec4 center;
        glm::vec4 halfSize;
        glm::vec4 inverseRotation;
    };
    static_assert(sizeof(WeatherShelterGPU) == 48);

    struct GlobalUniforms {
        static constexpr uint32_t maxAreaLights = 16;
        static constexpr uint32_t maxPointLights = 64;
        static constexpr uint32_t maxAtmospherePlanets = 4;
        glm::mat4 viewProj;
        glm::mat4 view;
        glm::mat4 proj;
        glm::mat4 lightSpaceMatrices[4];
        glm::vec4 cascadeSplits;
        glm::vec4 cameraPos;
        glm::vec4 sunDirection; 
        glm::vec4 sunColor;
        glm::vec4 params;
        glm::vec4 fogColor;
        glm::vec4 fogParams;
        glm::vec4 skyColor;
        glm::vec4 groundColor; // rgb = horizon color, w = sun shadow filter radius in texels
        
        glm::vec4 pointLightParams; // x = count
        PointLight pointLights[maxPointLights];
        glm::vec4 fogOfWarParams; // x = count, yz = world-space center, w = radius
        glm::vec4 fogClearSources[64]; // world-space position and radius
        SpotCone spotCones[maxPointLights]; // parallel to pointLights; outerCos == 0 for points
        glm::vec4 areaLightParams; // x = count, y = first area atlas layer, z = edge blend in texels
        AreaLight areaLights[maxAreaLights]; // center.w = shadow tile + 1, or 0 when unshadowed
        glm::mat4 areaShadowMatrices[maxAreaLights];
        glm::vec4 ambientProbeParams; // probe count, shelter count, rain intensity, SSR enabled
        AmbientProbeGPU ambientProbes[AmbientProbeSettings::maxActive];
        WeatherShelterGPU weatherShelters[AmbientProbeSettings::maxShelters];
        glm::vec4 cloudAtlas; // Three camera-relative layer heights, active layer mask
        glm::vec4 cloudAtmosphere; // Distant sheet X phase, preset (-1 off), twilight, daylight
        glm::vec4 cloudDeck; // Distant sheet Y phase, size, amount, relative height
        glm::vec4 cloudUp; // xyz = local cloud/planet up, w = planet-local frame active
        glm::vec4 cloudTangent; // xyz = cloud chart x axis
        glm::vec4 cloudBitangent; // xyz = cloud chart y axis
        glm::uvec4 lightingDiagnostics; // x = LightingDebugView
        glm::vec4 groveWind; // xy = world wind direction, z = steady bend radians, w = gust bend radians
        glm::vec4 groveWindParams; // x = gust frequency, y = flutter frequency, z = flutter amplitude, w = enabled
        glm::vec4 groveCameraOriginHigh; // power-of-two aligned world anchor base for resident instances
        glm::vec4 groveCameraOriginLow; // camera world position relative to groveCameraOriginHigh
        glm::vec4 skyStarMap; // x = enabled, y = intensity, z = planet atmosphere count
        glm::vec4 planetAtmosphereCenter[maxAtmospherePlanets]; // xyz = center camera-relative, w = outer radius
        glm::vec4 planetAtmosphereParams[maxAtmospherePlanets]; // x = inner radius, y = intensity, z = mie, w = unused
        glm::vec4 planetAtmosphereRayleigh[maxAtmospherePlanets]; // rgb = rayleigh coefficients, w = unused
    };

    struct SceneLightSources {
        std::array<const CBaseEntity*, GlobalUniforms::maxPointLights> pointLights{};
        std::array<const CBaseEntity*, GlobalUniforms::maxAreaLights> areaLights{};
        std::array<const CBaseEntity*, AmbientProbeSettings::maxActive> ambientProbes{};
        std::array<const CBaseEntity*, AmbientProbeSettings::maxShelters> weatherShelters{};
    };

    struct PushConsts {
        uint32_t entityIndex;   
    };

    struct ShadowPushConsts {
        glm::mat4 lightSpaceMatrix;
        uint32_t entityIndex;
    };

    struct SSRPushConstants {
        glm::mat4 proj;
        glm::mat4 view;
        glm::mat4 invProj;
        glm::mat4 invView;
    }; 

    struct SkyboxPushConsts {
        glm::mat4 invViewProj;
        glm::vec4 atmosphere; // cloud phase, cloud type (-1 off), twilight, daylight (-1 untimed)
    };


    struct PostProcessPushConstants {
       float exposure;
       float gamma;
       float bloomStrength;
       float bloomThreshold;
       float blurRadius;
       float ssaoUVScale;
       uint32_t retroEffects;
       uint32_t lightingDebug;
    };

    // Matches the LightingDebugView values in material_surface.glsl.
    enum class LightingDebugView : uint32_t {
        Off, ProbeWeight, ProbeDiffuse, ProbeSpecularAdded, ProbeSpecularSuppressed,
        GlobalDiffuse, GlobalSpecular, LocalDirect, RectangleShadowLoss, RectangleOutsideShadow, Count
    };

    struct RenderSettings {
        bool enableSSAO = true;
        bool halfResSSAO = false;
        bool enableSSR = true;
        bool halfResSSR = false;
        LightingDebugView lightingDebugView = LightingDebugView::Off;
    };

    
    
    class RenderingServer : public IRenderer {   
    friend class KtxLoader;
    friend class VoxelTerrainModule;
    friend class VoxelNode;
    friend class AssetLoader;

    public:
        const BillboardStats& GetBillboardStats() const { return billboardStats; }
        Grove::RenderStats GetGroveStats() const override;
        const std::vector<Grove::Placement>& GetGroveRenderPlacements() const { return groveTerrainPlacements.placements; }
        const std::vector<Grove::PlacementRenderOverride>& GetGroveRenderOverrides() const { return groveTerrainPlacements.overrides; }
        RenderingServer();
        explicit RenderingServer(std::unique_ptr<NativePresentation> presentation);
        ~RenderingServer();

        int addMesh(MeshResource&& res) {
            std::lock_guard<std::mutex> lock(queueMutex);
            int id = static_cast<int>(meshes.size());
            meshes.push_back(std::move(res));
            return id;
        }
        VulkanBuffer uploadVertexBuffer(const std::vector<Vertex>& vertices) {
            return createVertexBuffer(vertices);
        }
        VulkanBuffer uploadIndexBuffer(const std::vector<uint32_t>& indices) {
            return createIndexBuffer(indices);
        }
        std::mutex queueMutex;
        VkCommandPool asyncCommandPool = VK_NULL_HANDLE;
        VkCommandBuffer beginAsyncCommands(VkCommandPool& outLocalPool);
        void endAsyncCommands(VkCommandBuffer commandBuffer, VkCommandPool localPool);
        
        bool initialize(DisplayServer* display) override;
        bool isInitialized() const override { return true; }
        void shutdown() override;

        void render(Scene* scene, SceneManager* sceneManager, EngineState& engineState, const ProjectFrame& projectFrame) override;
        Camera* GetMainCamera() override { return &mainRenderView.camera; }
        AuxiliaryViewImage GetAuxiliaryViewImage() const override;
        AuxiliaryViewStats GetAuxiliaryViewStats() const override;
        int GetRetroRenderHeight() const override;
        void calculateCascades(Camera& camera, float aspectRatio, GlobalUniforms& globalData,
            const glm::vec3& lightViewUp = glm::vec3(0.0f, 0.0f, 1.0f));
        void SetMSAASamples(VkSampleCountFlagBits newSamples);
        void SetVSyncEnabled(bool enabled);
        // Deterministic wind/animation clock for synchronized visual validation. Negative disables.
        void SetSimulationTimeOverride(double seconds) { simulationTimeOverride = seconds; }
        TextureFiltering GetMaterialTextureFiltering() const { return materialTextureFiltering; }
        bool SetMaterialTextureFiltering(TextureFiltering filtering);
        ShadowSettings GetShadowSettings() const { return shadowSettings; }
        void SetShadowSettings(ShadowSettings settings) { shadowSettings = settings; }
        int GetActiveShadowAtlasResolution() const { return shadowAtlasResolution; }
        RetroRenderingSettings GetRetroRendering() const { return retroSettings; }
        void SetRetroRendering(const RetroRenderingSettings& settings) { retroSettings = settings; }
        void SetProjectConfig(const std::string& projectRoot) override;
        void PrepareProjectChange() override;
        void WaitForGpuIdle() override;
        void ReleaseProjectResources() override;
        ProjectMaterialResult RegisterProjectMaterial(const ProjectMaterialDesc& desc) override;
        ProjectShaderReloadResult ReloadProjectMaterials() override;
        BillboardMaterialResult RegisterBillboardMaterial(const BillboardMaterialDesc& desc) override;
        BillboardMaterialResult UpdateBillboardMaterial(BillboardMaterialId id, const BillboardMaterialDesc& desc) override;
        bool ReleaseBillboardMaterial(BillboardMaterialId id) override;
        ProjectMaterialResult UpdateProjectMaterialTextures(ProjectMaterialId material,
            const std::array<ProjectTextureConfig, ProjectMaxTextures>& textures) override;
        
        VkSampleCountFlagBits pendingMsaaSamples = VK_SAMPLE_COUNT_4_BIT;
        bool msaaNeedsRebuild = false;

        // Asset Management
        

        int acquireMesh(const std::string& path, const std::string& name, const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices)override;
        bool updateMesh(int meshID, const std::vector<Vertex>& vertices) override;
        int setProceduralMesh(int meshID, const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) override;
        uint64_t acquirePlanetChunkMesh(const PlanetChunkKey& key, uint64_t revision,
            const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) override;
        void releasePlanetChunkMesh(uint64_t handle) override;
        void setPlanetChunkDrawn(uint64_t handle, bool drawn) override;
        void setPlanetReferenceFrame(PlanetId id, const PlanetReferenceFrame& frame, float radius) override;
        void setActivePlanet(PlanetId planetId) override;
        PlanetRenderStats GetPlanetRenderStats() const override { return planetStats; }
        const std::vector<PlanetChunkKey>& GetSubmittedPlanetChunkKeys() const { return planetSubmittedChunkKeys; }
        PlanetStreamingStats GetPlanetStreamingStats(PlanetId planetId) const override;
        void SetPlanetChunkResidencyCallback(PlanetChunkResidencyCallback callback) override;
        void SetPlanetChunkCollisionSinkFactory(PlanetCollisionSinkFactory factory) override;
        bool GetPlanetChunkResidencySnapshot(PlanetId planetId,
                                             std::vector<PlanetChunkKey>& keys,
                                             uint64_t& streamRevision) const override;
        int acquireTexture(const std::string& path)override;
        int acquireMaterialTexture(const std::string& path, MaterialTextureRole role) override;
        bool materialTextureIsSrgb(int id) const;
        int boundBaseColorTexture(const CBaseEntity& material) const;
        VkDescriptorSet requestMaterialSphere(const CBaseEntity& material, float yaw, float pitch);
        // Native Spectra Grove tree editor preview. CPU data is copied only when contentHash changes.
        VkDescriptorSet requestGroveTreePreview(uint64_t contentHash, const Grove::ProceduralLodData* lod,
            const std::vector<Grove::ProceduralMaterial>* materials, float yaw, float pitch, float distance,
            const glm::vec3& target, bool wireframe);
        VkDescriptorSet requestGroveTreePreview(uint64_t contentHash, const Grove::ProceduralLodData* lod,
            const std::vector<Grove::ProceduralMaterial>* materials, float yaw, float pitch, float distance,
            const glm::vec3& target, const GrovePreviewRenderOptions& options);
        struct ProjectResourceStats {
            std::size_t textureBankEntries = 0;
            std::size_t textureMapEntries = 0;
            std::size_t textureCacheEntries = 0;
            std::size_t meshCacheEntries = 0;
            std::size_t meshMapEntries = 0;
            std::size_t meshEntries = 0;
            std::size_t externalMaterialTextureEntries = 0;
            std::size_t imguiTextureEntries = 0;
            std::size_t projectMaterials = 0;
            std::size_t projectPrograms = 0;
            std::size_t projectPipelines = 0;
            std::size_t retiredProjectResources = 0;
            std::size_t groveSpecies = 0;
            std::size_t groveMeshes = 0;
            bool grovePreview = false;
            uint32_t grovePreviewWidth = 0;
            uint32_t grovePreviewHeight = 0;
            uint64_t grovePreviewResizes = 0;
            bool materialSphere = false;
            bool materialTexturePreview = false;
            bool skyDefault = false;
        };
        ProjectResourceStats GetProjectResourceStats() const;
        static constexpr std::size_t materialThumbnailSlots = 5;
        VkDescriptorSet requestMaterialThumbnail(const CBaseEntity& material, std::size_t slot);
        uint32_t materialTextureMipLevels(int textureID) const;
        // Negative mip preserves the thumbnail's automatic sampling.
        MaterialTexturePreview requestMaterialTexturePreview(int textureID, std::size_t slot, MaterialTextureChannel channel,
            bool color, int mip = -1);
        void* getImGuiTextureID(const std::string& path) override;
       
        void loadSkybox(const std::string& path, Scene * scene) override;
        TextureResource UploadCubemap(void* pixels, size_t totalSize, uint32_t width, uint32_t height, uint32_t mipLevels);
        TextureResource loadKTXCubemap(const std::string& filePath);
        TextureResource generateCubemapFromHDR(const std::string& hdrPath);
        
        VulkanImage UploadTexture(void* pixels, int width, int height, VkFormat format);
        VulkanImage uploadMaterialTexture(const uint8_t* pixels, uint32_t width, uint32_t height,
            MaterialTextureRole role, uint8_t minAlpha = 0);
        
        VkCommandBuffer beginSingleTimeCommands();
        void endSingleTimeCommands(VkCommandBuffer commandBuffer);
        VkImageView createImageView(VkImage image, VkFormat format, VkImageAspectFlags aspectFlags);

        bool isPlayMode = false;
        
        PostProcessPushConstants postProcessSettings{ 
            0.0f,        // exposure
            2.2f,           // gamma
            1.0f,   // bloomStrength
            1.0f   // bloomThreshold
        };

        // --- MSAA CONFIG & RESOURCES ---

        VkSampleCountFlagBits msaaSamples = VK_SAMPLE_COUNT_4_BIT;


        RenderSettings renderSettings;
        EngineConfig config;
        
        std::vector<MeshResource> meshes;
        int waterTextureID = 0;
        
        AtmosphericCloudField cloudField;


        // Constants
        uint32_t shadowAtlasResolution = 2048;
        const uint32_t SHADOW_CASCADES = 4;

        // Inside RenderingServer class in RenderingServer.hpp



    private:
        VkInstance instance = VK_NULL_HANDLE;
        VkDebugUtilsMessengerEXT debugMessenger = VK_NULL_HANDLE;
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        bool textureCompressionBC = false;
        VkQueue graphicsQueue = VK_NULL_HANDLE;
        VkQueue presentQueue = VK_NULL_HANDLE;
        VkSwapchainKHR swapChain = VK_NULL_HANDLE;
        bool vsyncEnabled = true;
        double simulationTimeOverride = -1.0;

        VmaAllocator allocator = nullptr;
        static constexpr int MAX_FRAMES_IN_FLIGHT = 2;
        static constexpr uint32_t MAX_PROJECT_MATERIALS = 64;

        struct ProjectShaderKey {
            std::string vertexShader;
            std::string fragmentShader;
            ProjectBlend blend = ProjectBlend::Opaque;
            ProjectCull cull = ProjectCull::Back;
            bool depthTest = true;
            bool depthWrite = true;
            bool operator<(const ProjectShaderKey& other) const;
            bool operator==(const ProjectShaderKey& other) const;
        };
        struct ProjectProgram {
            ProjectShaderKey key;
            std::vector<uint32_t> vertex;
            std::vector<uint32_t> fragment;
            bool usesUV = false;
            uint32_t textureBindings = 0;
            std::map<VkSampleCountFlagBits, VkPipeline> pipelines;
            uint64_t lastUsedSerial = 0;
        };
        struct ProjectMaterial {
            ProjectMaterialDesc desc;
            std::array<int, ProjectMaxTextures> textureIds{};
            VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
            ProjectProgram* program = nullptr;
            uint64_t descriptorLastUsedSerial = 0;
        };
        struct ProjectRetirement {
            uint64_t afterSerial;
            VkPipeline pipeline;
            VkDescriptorSet descriptorSet;
        };
        std::map<ProjectShaderKey, ProjectProgram> projectPrograms;
        std::unordered_map<ProjectMaterialId, ProjectMaterial> projectMaterials;
        std::vector<ProjectRetirement> projectRetirements;
        std::vector<CBaseEntity*> projectOpaqueDraws;
        ProjectMaterialId nextProjectMaterial = 1;
        VkPipelineLayout projectMaterialLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout projectDescriptorSetLayout = VK_NULL_HANDLE;
        VkDescriptorPool projectDescriptorPool = VK_NULL_HANDLE;
        std::array<uint64_t, MAX_FRAMES_IN_FLIGHT> frameSubmitSerials{};
        uint64_t lastSubmitSerial = 0;
        uint64_t completedSubmitSerial = 0;

        VkResult createProjectPipelineVariant(const ProjectProgram& program, VkSampleCountFlagBits samples,
            VkPipeline& pipeline);
        std::string loadProjectShader(const std::string& path, std::vector<uint32_t>& code);
        bool canonicalizeProjectTextures(std::array<ProjectTextureConfig, ProjectMaxTextures>& textures,
            std::string& error);
        bool acquireProjectTextures(const std::array<ProjectTextureConfig, ProjectMaxTextures>& textures,
            std::array<int, ProjectMaxTextures>& ids, std::string& error);
        void writeProjectDescriptorSet(VkDescriptorSet set, const std::array<int, ProjectMaxTextures>& ids);
        VkDescriptorSet allocateProjectDescriptorSet(std::string& error);
        void updateProjectMaterialDescriptors();
        void destroyRetiredProjectResource(const ProjectRetirement& retirement);
        void retireProjectResource(const ProjectRetirement& retirement);
        void collectRetiredProjectResources();
        void collectRetiredPlanetChunkMeshes();
        void destroyPlanetChunkMeshSlot(int meshID);
        void finishProjectSubmissions();
        VulkanImage loadMaterialTexture(const std::string& path, MaterialTextureRole role, std::string* error);
        // Caller has waited for device idle.
        void destroyProjectMaterials();

        static constexpr size_t MAX_ENTITIES = 10000;
        static constexpr size_t MAX_FOLIAGE_INSTANCES = 16384;
        static constexpr size_t MAX_GROVE_INSTANCES = Grove::MaxGroveInstances;
        static constexpr size_t MAX_GROVE_INDIRECT_COMMANDS = 8192;
        static constexpr uint32_t MAX_GROVE_TIMESTAMP_SHADOW_PASSES = 20;
        static constexpr uint32_t GROVE_COLOR_TIMESTAMP_SLOTS = 10;
        static constexpr uint32_t GROVE_TIMESTAMP_COUNT =
            2 + MAX_GROVE_TIMESTAMP_SHADOW_PASSES * 5 + GROVE_COLOR_TIMESTAMP_SLOTS + 2;

        struct GroveMaterialGPU {
            EntityData data{};
            bool doubleSided = false;
            bool masked = false;
            bool supported = false;
        };
        struct GroveDrawGPU {
            uint32_t meshIndex = 0;
            uint32_t materialIndex = 0;
        };
        struct GroveLodGPU {
            std::vector<GroveDrawGPU> draws;
            float boundsRadius = 0.0f;
        };
        struct GroveVariantGPU {
            std::vector<GroveLodGPU> lods;
        };
        struct GroveSpeciesGPU {
            std::string key;
            std::vector<GroveMaterialGPU> materials;
            std::vector<MeshResource> meshes;
            std::vector<GroveVariantGPU> variants;
            std::optional<Grove::ImpostorMetadata> impostor;
            EntityData impostorMaterial{};
            bool impostorSupported = false;
            float windStiffness = 1.0f;
        };
        struct PlanetChunkRenderEntry {
            PlanetChunkKey key;
            uint64_t revision = 0;
            uint64_t handle = 0;
            int meshId = -1;
            glm::dvec3 localCenter{0.0};
            float localRadius = 0.0f;
            uint64_t bytes = 0;
            std::vector<Vertex> localVertices;
            std::vector<uint32_t> indices;
            bool drawn = true;
        };
        struct PlanetFrameOverride {
            PlanetReferenceFrame frame;
            float radius = 0.0f;
        };
        struct PlanetChunkRetirement {
            int meshId = -1;
            uint64_t afterSerial = 0;
        };
        struct PlanetChunkStreamRuntime {
            std::unique_ptr<RendererPlanetChunkSink> sink;
            std::unique_ptr<PlanetChunkCollisionSink> collisionSink;
            std::unique_ptr<PlanetChunkStreamer> streamer;
            PlanetDefinition definition;
            PlanetChunkHierarchySettings hierarchy;
            int workerThreads = 0;
            PlanetStreamingStats lastStats;
        };
        std::map<uint64_t, PlanetChunkRenderEntry> planetChunkResources;
        std::map<PlanetId, PlanetFrameOverride> planetFrameOverrides;
        PlanetId activePlanetOverride = InvalidPlanetId;
        std::map<PlanetId, PlanetChunkStreamRuntime> planetChunkStreamers;
        PlanetChunkResidencyCallback planetResidencyCallback;
        PlanetCollisionSinkFactory planetCollisionSinkFactory;
        std::vector<PlanetChunkRetirement> planetChunkRetirements;
        uint64_t planetChunkNextHandle = 1;
        PlanetRenderStats planetStats{};
        std::vector<PlanetChunkKey> planetRecordedChunkKeys;
        std::vector<PlanetChunkKey> planetSubmittedChunkKeys;
        std::map<std::string, GroveSpeciesGPU> groveSpeciesCache;
        Grove::CullState groveCullState;
        const Scene* groveCullScene = nullptr;
        Grove::RenderStats groveStats{};
        GroveResidentStorage groveResident;
        const Scene* groveResidentScene = nullptr;
        uint64_t groveResidentRevision = 0;
        struct GroveTerrainPlacementCache {
            const Scene* scene = nullptr;
            uint64_t vegetationRevision = UINT64_MAX;
            uint64_t terrainSignature = UINT64_MAX;
            std::vector<Grove::Placement> placements;
            std::vector<Grove::PlacementRenderOverride> overrides;
            std::vector<uint8_t> drawable;
            uint32_t projected = 0;
            uint32_t deferred = 0;
        };
        GroveTerrainPlacementCache groveTerrainPlacements;
        VkQueryPool groveTimestampPool = VK_NULL_HANDLE;
        bool groveTimestampSupported = false;
        bool depthMinResolveSupported = false;
        uint32_t groveTimestampValidBits = 0;
        float groveTimestampPeriod = 0.0f;
        std::array<uint64_t, MAX_FRAMES_IN_FLIGHT> groveTimestampSubmitSerials{};
        std::array<uint8_t, MAX_FRAMES_IN_FLIGHT> groveTimingRecorded{};
        std::array<uint32_t, MAX_FRAMES_IN_FLIGHT> groveTimingShadowPasses{};
        void collectGroveGpuTimings(uint32_t frameIndex, uint64_t completedSubmitSerial);
        void ensureGroveResources(Scene& scene);
        bool createGrovePipelines();
        bool createGroveImpostorPipeline();
        bool createGroveShadowPipelines();
        bool createGroveCullPipeline();
        bool createGroveHiZPipeline();
        static std::array<VkVertexInputAttributeDescription, 7> groveInstanceAttributes();
        static VkVertexInputBindingDescription groveInstanceBinding();
        std::vector<FoliageGPUInstance> m_foliageScratchShadow;
        std::vector<FoliageGPUInstance> m_foliageScratchLOD0;
        std::vector<FoliageGPUInstance> m_foliageScratchLOD1;


        // Reuse storage sized at allocation time so release does not allocate.
        std::vector<int> freeProceduralMeshSlots;
        size_t freeProceduralMeshCount = 0;

        // Helpers returning RAII objects
        MeshResource createMesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices);
        VulkanBuffer createVertexBuffer(const std::vector<Vertex>& vertices);
        VulkanBuffer createIndexBuffer(const std::vector<uint32_t>& indices);

        // Swapchain Resources (Keep Raw)
        std::vector<VkImage> swapChainImages;
        VkFormat swapChainImageFormat;
        VkExtent2D swapChainExtent;
        std::vector<VkImageView> swapChainImageViews;
        std::vector<VkFramebuffer> swapChainFramebuffers;

        // Command & Sync
        VkCommandPool commandPool = VK_NULL_HANDLE;
        std::vector<VkCommandBuffer> commandBuffers;        
        std::vector<VkSemaphore> imageAvailableSemaphores;
        std::vector<VkSemaphore> renderFinishedSemaphores;
        std::vector<VkFence> inFlightFences;
        uint32_t currentFrame = 0;

        // Descriptors
        static constexpr int MAX_TEXTURES = 100;
        VkDescriptorSetLayout descriptorSetLayout = VK_NULL_HANDLE;
        VkDescriptorPool descriptorPool = VK_NULL_HANDLE;

        // Pipelines
        VkRenderPass renderPass = VK_NULL_HANDLE;
        VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
        VkPipeline graphicsPipeline = VK_NULL_HANDLE;
        VkPipeline transparentPipeline = VK_NULL_HANDLE;
        VkPipeline opaquePipeline = VK_NULL_HANDLE;
        VkPipeline skyPipeline = VK_NULL_HANDLE;
        VkPipeline rainPipeline = VK_NULL_HANDLE;
        VkPipeline cloudPipeline = VK_NULL_HANDLE;
        VkPipeline billboardPipeline = VK_NULL_HANDLE;
        BillboardStats billboardStats{};
        static constexpr std::size_t MAX_BILLBOARD_MATERIALS = 64;
        struct BillboardMaterial {
            BillboardMaterialId id = 0;
            uint32_t texture = 0;
            float intensity = 1.0f;
            std::string texturePath;
            MaterialTextureRole role = MaterialTextureRole::Color;
            std::size_t references = 0;
        };
        struct BillboardInstance {
            float centerAndRoll[4];
            float halfSize[2];
            float color[4];
            float uvRect[4];
        };
        class BillboardCollector;
        std::array<BillboardMaterial, MAX_BILLBOARD_MATERIALS> billboardMaterials{};
        BillboardMaterialId nextBillboardMaterial = 1;
        std::vector<BillboardInstance> billboardScratch;
        std::array<uint8_t, BillboardCapacity> billboardBuckets;
        BillboardMaterialResult loadBillboardMaterial(BillboardMaterial& material, BillboardMaterialId id,
            const BillboardMaterialDesc& desc);
        VkPipeline cloudAtlasPipeline = VK_NULL_HANDLE;
        VkPipeline waterPipeline = VK_NULL_HANDLE;
        VkPipeline grovePipeline = VK_NULL_HANDLE;
        VkPipeline groveImpostorPipeline = VK_NULL_HANDLE;
        VkPipeline groveShadowPipeline = VK_NULL_HANDLE;
        VkPipeline groveAreaShadowPipeline = VK_NULL_HANDLE;
        VkPipeline groveShadowMaskPipeline = VK_NULL_HANDLE;
        VkPipeline groveAreaShadowMaskPipeline = VK_NULL_HANDLE;
        VkPipeline groveCullPipeline = VK_NULL_HANDLE;
        VkPipelineLayout groveCullPipelineLayout = VK_NULL_HANDLE;
        VkPipeline groveHiZPipeline = VK_NULL_HANDLE;
        VkPipelineLayout groveHiZPipelineLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout groveHiZDescriptorSetLayout = VK_NULL_HANDLE;
        VkPipeline foliagePipeline = VK_NULL_HANDLE;
        VkPipeline foliageCulledPipeline = VK_NULL_HANDLE;
        VkPipeline foliageShadowPipeline = VK_NULL_HANDLE;
        VkPipelineLayout foliageShadowPipelineLayout = VK_NULL_HANDLE;

        // Wireframe
        VkPipeline outlinePipeline = VK_NULL_HANDLE;
        
        // Post Process
        VkPipeline bloomPipeline = VK_NULL_HANDLE;
        VkPipeline compositePipeline = VK_NULL_HANDLE;
        VkRenderPass bloomRenderPass = VK_NULL_HANDLE;
        VkRenderPass compositeRenderPass = VK_NULL_HANDLE;
        VkDescriptorSetLayout postProcessLayout = VK_NULL_HANDLE;
        VkPipelineLayout compositePipelineLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout presentSetLayout = VK_NULL_HANDLE;
        VkDescriptorPool presentPool = VK_NULL_HANDLE;
        VkPipelineLayout presentPipelineLayout = VK_NULL_HANDLE;
        VkPipeline presentPipeline = VK_NULL_HANDLE;
        std::array<VkDescriptorSet, 2> presentSets{};

        // SSR Pipeline & Resources
        VkPipeline ssrPipeline = VK_NULL_HANDLE;
        VkPipeline ssrResolvePipeline = VK_NULL_HANDLE;
        VkPipelineLayout ssrPipelineLayout = VK_NULL_HANDLE;

        VkDescriptorSetLayout ssrDescriptorLayout = VK_NULL_HANDLE;

        // --- IMAGES / TEXTURES (RAII) ---
        VulkanImage skyImage;
        bool skyIsDefault = true;
        VkSampler skySampler = VK_NULL_HANDLE;
        VulkanImage cloudLightingAtlas;
        VulkanBuffer cloudCardIndices;
        VkImageView cloudAtlasAttachment = VK_NULL_HANDLE;
        VkSampler cloudAtlasSampler = VK_NULL_HANDLE;
        struct CloudAtlasKey {
            glm::dvec2 cameraXY;
            glm::dvec2 windMeters;
            SkyCloudType preset;
            glm::vec3 cloudShape; // Coverage, opacity and size. Height affects ray intersections, not the atlas.
            glm::vec4 sunDirection;
            glm::vec3 sunColor;
            glm::vec2 skyLighting;
            glm::vec3 cloudUp;
            glm::vec3 cloudTangent;
            glm::vec3 cloudBitangent;
            bool operator==(const CloudAtlasKey& other) const {
                return cameraXY == other.cameraXY && windMeters == other.windMeters && preset == other.preset &&
                    cloudShape == other.cloudShape && sunDirection == other.sunDirection &&
                    sunColor == other.sunColor && skyLighting == other.skyLighting &&
                    cloudUp == other.cloudUp && cloudTangent == other.cloudTangent &&
                    cloudBitangent == other.cloudBitangent;
            }
        };
        std::optional<CloudAtlasKey> cachedCloudAtlas;
        
        VulkanImage textureImage; // Default white texture
        VkSampler textureSampler = VK_NULL_HANDLE;
        VkSampler materialSampler = VK_NULL_HANDLE;
        VkSampler nearestPresentationSampler = VK_NULL_HANDLE;
        TextureFiltering materialTextureFiltering;
        ShadowSettings shadowSettings;
        RetroRenderingSettings retroSettings;
        std::string renderProjectRoot;
        
        std::vector<TextureResource> textureBank;
        std::unordered_map<std::string, int> textureMap;
        std::unordered_map<std::string, VkDescriptorSet> imGuiTextureCache;
        void clearImGuiTextureCache();
        void updateSkyDescriptors();
        bool installDefaultSky();

        VkPipelineLayout bakePipelineLayout = VK_NULL_HANDLE;
        VkPipeline bakePipeline = VK_NULL_HANDLE;

        bool createBakePipeline();
        bool createSkyPipeline();

        RenderView mainRenderView;
        std::unique_ptr<AuxiliaryViewState, AuxiliaryViewStateDeleter> auxiliaryView;
        void prepareAuxiliaryView(const AuxiliaryViewRequest& request, uint64_t drawSerial);
        void recordAuxiliaryView(VkCommandBuffer cmd, const AuxiliaryViewRequest& request, const Scene& scene,
                                 const GlobalUniforms& source, glm::dvec3 sourceCameraPosition,
                                 const SceneLightSources& sources);
        void destroyAuxiliaryView();
        void packSceneEntity(EntityData& data, CBaseEntity& entity, glm::vec3 renderPosition) const;
        std::unique_ptr<NativePresentation> presentation;
        bool presentationInitialized = false;
        std::unique_ptr<MaterialSphereState> materialSphere;
        std::unique_ptr<GrovePreviewState> grovePreview;
        std::unique_ptr<MaterialTexturePreviewState, MaterialTexturePreviewStateDeleter> materialTexturePreview;
        void recordGroveTreePreview(VkCommandBuffer command);
        void destroyGrovePreview();
        void recordMaterialTexturePreviews(VkCommandBuffer command);
        void destroyMaterialTexturePreviews();
        MaterialSphereState& ensureMaterialSphere();
        void recordMaterialSphere(VkCommandBuffer command);
        void destroyMaterialSphere();
        void invalidateMaterialSphere();
        void packMaterialData(EntityData& data, const CBaseEntity& material) const;

        // --- LIGHTMAP BAKING RESOURCES ---
        const uint32_t LIGHTMAP_SIZE = 2048; 

        // Look how much cleaner this is!
        VulkanImage positionBakeImage;
        VulkanImage normalBakeImage;

        VkRenderPass bakeRenderPass = VK_NULL_HANDLE;
        VkFramebuffer bakeFramebuffer = VK_NULL_HANDLE;
        
        bool createBakeRenderPass();
        bool createBakeFramebuffer();
        

        DisplayServer* display_ref;
        SDL_Window* window = nullptr;

        ResourceCache cache;
        std::vector<Material> materialBank;
        std::map<std::string, uint32_t> materialMap; 
        std::unordered_map<std::string, uint32_t> meshMap;
        
        const std::vector<const char*> validationLayers = { "VK_LAYER_KHRONOS_validation" };
        #ifdef NDEBUG
            const bool enableValidationLayers = false;
        #else
            const bool enableValidationLayers = true;
        #endif

        // VMA
        VulkanBuffer stagingVertBuffer;
        VulkanBuffer stagingIndexBuffer;
        VulkanBuffer counterBuffer;
        
        // Internal Helpers
        QueueFamilyIndices findQueueFamilies(VkPhysicalDevice device);
        SwapChainSupportDetails querySwapChainSupport(VkPhysicalDevice device);
        bool isDeviceSuitable(VkPhysicalDevice device);
        VkSurfaceFormatKHR chooseSwapSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& availableFormats);
        VkPresentModeKHR chooseSwapPresentMode(const std::vector<VkPresentModeKHR>& availablePresentModes);
        VkExtent2D chooseSwapExtent(const VkSurfaceCapabilitiesKHR& capabilities);
        uint32_t findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties);
        VkShaderModule createShaderModule(const std::vector<uint32_t>& code);
 
        // 3. The MTSDF Atlas Image
        VulkanImage mtsdfAtlasImage;
        VkImageView mtsdfAtlasView = VK_NULL_HANDLE;
        VkSampler mtsdfAtlasSampler = VK_NULL_HANDLE;
        VkDescriptorSet mtsdfAtlasDescriptorSet = VK_NULL_HANDLE;


        // 4. Setup Methods
        
        bool createInstance();
        bool setupDebugMessenger();
        bool createSurface();
        bool pickPhysicalDevice();
        bool createLogicalDevice();
        bool createSwapChain();
        bool createImageViews();
        bool createRenderPass();
        bool createFramebuffers();
        bool createCommandPool();
        bool createCommandBuffers();
        bool createSyncObjects();
        bool createRenderFinishedSemaphores();
        bool createDescriptorSetLayout();
        bool createDescriptorPool();
        bool createViewFrameResources(
            ViewFrameResources& frameResources,
            const ViewRenderTargets& targets);
        void destroyViewFrameResources(ViewFrameResources& frameResources);
        bool createAuxiliaryDescriptorSets(ViewRenderTargets& targets);
        bool createGraphicsPipeline();
        bool createPostProcessRenderPasses();
        void destroyPostProcessRenderPasses();
        bool createSSRResources(ViewRenderTargets& targets);
        bool createSSRPipeline(bool resolve);
        void updateSSRDescriptors(ViewRenderTargets& targets);
        bool createMaterialPipeline(bool translucent);
        bool createFoliagePipelines();
        bool createFoliageShadowPipeline();
        bool createWaterPipeline();
        bool createDefaultTexture();
        int acquireKtxTexture(const std::string& key, const void* bytes, size_t size);
        int registerTexture(const std::string& key, VulkanImage&& image);
        VulkanImage uploadStagedTexture(VkBuffer staging, uint32_t width, uint32_t height, VkFormat format,
            const VkBufferImageCopy* regions, uint32_t mipLevels);
        VulkanImage uploadTextureLevels(const void* pixels, VkDeviceSize size, uint32_t width,
            uint32_t height, VkFormat format, const VkBufferImageCopy* regions, uint32_t mipLevels);
        bool createTextureSampler();
        VkSamplerCreateInfo textureSamplerInfo() const;
        bool createMaterialSampler(TextureFiltering filtering, VkSampler& sampler) const;
        void updateMaterialTextureDescriptors(const std::vector<VkDescriptorSet>& sets);
        bool createViewportResources(ViewRenderTargets& targets);
        bool createCloudLightingResources();
        void recordCloudLightingAtlas(VkCommandBuffer cmd, VkDescriptorSet sceneSet, VkBuffer sprites,
                                      VkDeviceSize spriteOffset, uint32_t count, uint32_t layerMask);
        VkExtent2D viewportRenderExtent(const RetroRenderingSettings& settings) const;
        void registerViewportTextures(ViewRenderTargets& targets);
        void unregisterViewportTextures(ViewRenderTargets& targets);
        bool rebuildViewportTargets(VkExtent2D extent);
        void updateSceneTargetDescriptors(const ViewFrameResources& frames, const ViewRenderTargets& targets);
        bool createBloomResources(ViewRenderTargets& targets);
        void destroyViewRenderTargets(ViewRenderTargets& targets);
        void beginViewportRendering(
            VkCommandBuffer commandBuffer,
            ViewRenderTargets& targets,
            VkAttachmentLoadOp loadOp,
            bool writeDepth,
            bool colorOnly = false,
            bool conservativeDepthResolve = false);
        void endViewportRendering(
            VkCommandBuffer commandBuffer,
            ViewRenderTargets& targets,
            bool wroteDepth,
            bool colorOnly = false);
        void transitionSceneImage(
            VkCommandBuffer commandBuffer,
            VkImage image,
            VkImageAspectFlags aspectMask,
            VkImageLayout oldLayout,
            VkImageLayout newLayout,
            VkPipelineStageFlags2 srcStageMask,
            VkAccessFlags2 srcAccessMask,
            VkPipelineStageFlags2 dstStageMask,
            VkAccessFlags2 dstAccessMask,
            uint32_t baseMip = 0,
            uint32_t mipCount = 1);
        bool createBloomPipeline();
        bool createCompositePipeline();
        bool createPresentResources();
        bool createPresentPipeline();
        void destroyPresentResources();
        void recordPresent(VkCommandBuffer command, bool nearest) const;
        void initializePresentation();
        bool createOutlinePipeline();
        bool createHDRImage(const std::string& path, VulkanImage& outImage);
        void updateCompositeDescriptors(ViewRenderTargets& targets);
        void recreateSwapChain(SDL_Window* window);
        void cleanupSwapChain();
        void copyBuffer(VkBuffer srcBuffer, VkBuffer dstBuffer, VkDeviceSize size, VkAccessFlags dstAccess);
        void copyBufferAsync(VkBuffer srcBuffer, VkBuffer dstBuffer, VkDeviceSize size);
        void copyBufferToImage(VkBuffer buffer, VkImage image, uint32_t width, uint32_t height);
        void renderShadows(Scene* scene, const glm::vec3& lightDir, GlobalUniforms& globalUBO);
        void SetTagEditorConfig(bool isTagEditor, const std::string& projectRoot) override;
        // Frustum helper (Declaration only)
        std::vector<glm::vec4> getFrustumCornersWorldSpace(const glm::mat4& proj, const glm::mat4& view);
        

        // Shadow Resources
        VulkanImage shadowImage; 
        VkImageView shadowImageView = VK_NULL_HANDLE; // Array View (for sampling)
        std::vector<VkImageView> shadowCascadeViews;  // Cascade views followed by the local shadow view
        VkSampler shadowSampler = VK_NULL_HANDLE;
        
        VkRenderPass shadowRenderPass = VK_NULL_HANDLE;
        std::vector<VkFramebuffer> shadowFramebuffers; 
        VkPipeline shadowPipeline = VK_NULL_HANDLE;    
        VkPipeline shadowMaskPipeline = VK_NULL_HANDLE;
        VkPipeline areaShadowPipeline = VK_NULL_HANDLE;
        VkPipeline areaShadowMaskPipeline = VK_NULL_HANDLE;
        VkPipeline areaFoliageShadowPipeline = VK_NULL_HANDLE;
        VkPipelineLayout shadowPipelineLayout = VK_NULL_HANDLE;

        // Compute IBL
        VkDescriptorSetLayout computeDescriptorLayout = VK_NULL_HANDLE;
        VkPipelineLayout computePipelineLayout = VK_NULL_HANDLE;
        VkPipeline equirectToCubePipeline = VK_NULL_HANDLE;

        bool createComputePipelines();

        // Transitions
        void cmdTransitionImageLayout(VkCommandBuffer cmdbuffer, VkImage image, VkFormat format, VkImageLayout oldLayout, VkImageLayout newLayout);
        void transitionImageLayout(VkImage image, VkFormat format, VkImageLayout oldLayout, VkImageLayout newLayout);
        void transitionImageLayout(VkCommandBuffer cmd, VkImage image, VkFormat format, VkImageLayout oldLayout, VkImageLayout newLayout, uint32_t mipLevels, uint32_t layerCount);
        bool createShadowResources();
        bool createShadowPipeline();
        
    };
    
}
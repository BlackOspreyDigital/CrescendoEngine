#pragma once
#include <crescendo/RenderTypes.hpp>
#include <crescendo/MaterialTextureRole.hpp>
#include <crescendo/EngineState.hpp>
#include <crescendo/Vertex.hpp>
#include <crescendo/ProjectMaterial.hpp>
#include <crescendo/Billboard.hpp>
#include <crescendo/AuxiliaryView.hpp>
#include <crescendo/GroveVegetation.hpp>
#include <crescendo/PlanetChunk.hpp>
#include <crescendo/PlanetStreaming.hpp>
#include <string>

namespace Crescendo {

    class DisplayServer;
    class Scene;
    class SceneManager;
    class Camera;
    struct ProjectFrame;

    class IRenderer {
    public:
        virtual ~IRenderer() = default;

        // Signatures must exactly match your Vulkan implementation!
        virtual bool initialize(DisplayServer* display) = 0;
        virtual bool isInitialized() const = 0;
        virtual void shutdown() = 0;
        virtual void render(Scene* scene, SceneManager* sceneManager, EngineState& engineState, const ProjectFrame& projectFrame) = 0;
        virtual Camera* GetMainCamera() = 0; // Unified camera getter 
        // Native HUD-only presentation handle. Other backends return no image.
        virtual AuxiliaryViewImage GetAuxiliaryViewImage() const { return {}; }
        virtual AuxiliaryViewStats GetAuxiliaryViewStats() const { return {}; }
        virtual Grove::RenderStats GetGroveStats() const { return {}; }
        // Active main-view PSX internal height, or zero when the profile is off.
        virtual int GetRetroRenderHeight() const { return 0; }
        virtual void SetTagEditorConfig(bool isTagEditor, const std::string& projectRoot) {}
        virtual void SetProjectConfig(const std::string& projectRoot) {}
        // Called on the render thread before scene teardown so editor-side
        // references can be invalidated before project GPU resources are released.
        virtual void PrepareProjectChange() {}
        // Ensures no in-flight command buffer can reference project resources
        // before scene/component destruction or renderer resource release.
        virtual void WaitForGpuIdle() {}
        // Releases project-owned caches, descriptors, textures and meshes while
        // preserving engine-owned defaults, shaders, pipelines and shared resources.
        virtual void ReleaseProjectResources() {}
        // All project material operations run on the main/render thread before
        // command recording. IDs are scoped to the active project and remain
        // valid until ReleaseProjectResources() or renderer shutdown.
        virtual ProjectMaterialResult RegisterProjectMaterial(const ProjectMaterialDesc&) {
            return {0, "Project graphics materials are not supported by this renderer"};
        }
        // Re-reads and validates every registered shader program. Each program
        // keeps its last working pipelines on failure; other programs can reload.
        virtual ProjectShaderReloadResult ReloadProjectMaterials() {
            return {0, 0, "Project shader reload is not supported by this renderer"};
        }
        // Replaces one material's texture bindings while preserving its ID and
        // per-entity parameters. On failure the previous binding stays active.
        virtual ProjectMaterialResult UpdateProjectMaterialTextures(
            ProjectMaterialId, const std::array<ProjectTextureConfig, ProjectMaxTextures>&) {
            return {0, "Project material textures are not supported by this renderer"};
        }
        // Main/render thread before recording, outside GatherBillboards. Materials
        // are project-scoped. Register may return an existing active handle for an
        // equivalent description; every successful call must be paired with one
        // ReleaseBillboardMaterial reference. Update may return a different active
        // handle (existing or replacement) when the original is shared; callers must
        // adopt the returned handle. A failed update leaves the old material intact.
        virtual BillboardMaterialResult RegisterBillboardMaterial(const BillboardMaterialDesc&) {
            return {0, "Textured billboards are not supported by this renderer"};
        }
        virtual BillboardMaterialResult UpdateBillboardMaterial(BillboardMaterialId, const BillboardMaterialDesc&) {
            return {0, "Textured billboards are not supported by this renderer"};
        }
        virtual bool ReleaseBillboardMaterial(BillboardMaterialId) { return false; }
        virtual int acquireMesh(const std::string& path, const std::string& name, const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) = 0;
        virtual bool updateMesh(int meshID, const std::vector<Vertex>& vertices) { return false; }
        // On the render thread before draw recording, pass -1 to allocate or a live ID
        // returned by this method to replace it. Either array empty releases the ID.
        virtual int setProceduralMesh(int meshID, const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) = 0;
        // Planet chunk residency hook. The default implementation keeps the
        // existing procedural mesh path usable for backends without chunk
        // rendering; native Vulkan uploads/releases through its procedural
        // mesh storage until the Phase 12F chunk renderer consumes the handles.
        virtual uint64_t acquirePlanetChunkMesh(const PlanetChunkKey& key, uint64_t revision,
            const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) {
            (void)key; (void)revision; (void)vertices; (void)indices;
            return 0;
        }
        virtual void releasePlanetChunkMesh(uint64_t handle) { (void)handle; }
        virtual void setPlanetChunkDrawn(uint64_t, bool) {}
        // Optional planet frame for rendering streamed chunk handles. Scene
        // planets with VoxelPlanetComponent are synchronized automatically;
        // this hook supports standalone/project chunk streaming.
        virtual void setPlanetReferenceFrame(PlanetId id, const PlanetReferenceFrame& frame, float radius) {
            (void)id; (void)frame; (void)radius;
        }
        // Selects the active planet for time-of-day sun placement, shadow cascade
        // orientation, sky up and the cloud deck. InvalidPlanetId reverts to the
        // scene Environment.PrimaryPlanet selection or the nearest planet.
        virtual void setActivePlanet(PlanetId planetId) { (void)planetId; }
        virtual PlanetRenderStats GetPlanetRenderStats() const { return {}; }
        virtual PlanetStreamingStats GetPlanetStreamingStats(PlanetId planetId) const {
            (void)planetId;
            return {};
        }
        // Routes planet chunk residency changes to a single consumer such as
        // the multi-planet Grove coordinator. Existing resident chunks are not
        // replayed; query GetPlanetChunkResidencySnapshot for initial priming.
        virtual void SetPlanetChunkResidencyCallback(PlanetChunkResidencyCallback callback) {
            (void)callback;
        }
        // Installs the optional collision sink factory used by streamed planet
        // chunks when the planet enables collision generation.
        virtual void SetPlanetChunkCollisionSinkFactory(PlanetCollisionSinkFactory factory) {
            (void)factory;
        }
        virtual bool GetPlanetChunkResidencySnapshot(PlanetId planetId,
                                                     std::vector<PlanetChunkKey>& keys,
                                                     uint64_t& streamRevision) const {
            (void)planetId; (void)keys; (void)streamRevision;
            return false;
        }
        virtual int acquireTexture(const std::string& texturePath) = 0;
        virtual int acquireMaterialTexture(const std::string& texturePath, MaterialTextureRole) { return acquireTexture(texturePath); }
        virtual void loadSkybox(const std::string& path, Scene* scene) {}
        virtual void* getImGuiTextureID(const std::string& path) { return nullptr; }
    };
}

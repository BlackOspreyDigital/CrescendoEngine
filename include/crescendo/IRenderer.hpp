#pragma once
#include <crescendo/RenderTypes.hpp>
#include <crescendo/MaterialTextureRole.hpp>
#include <crescendo/EngineState.hpp>
#include <crescendo/Vertex.hpp>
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
        virtual int acquireMesh(const std::string& path, const std::string& name, const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) = 0;
        virtual bool updateMesh(int meshID, const std::vector<Vertex>& vertices) { return false; }
        // On the render thread before draw recording, pass -1 to allocate or a live ID
        // returned by this method to replace it. Either array empty releases the ID.
        virtual int setProceduralMesh(int meshID, const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) = 0;
        virtual int acquireTexture(const std::string& texturePath) = 0;
        virtual int acquireMaterialTexture(const std::string& texturePath, MaterialTextureRole) { return acquireTexture(texturePath); }
        virtual void loadSkybox(const std::string& path, Scene* scene) {}
        virtual void* getImGuiTextureID(const std::string& path) { return nullptr; }
    };
}

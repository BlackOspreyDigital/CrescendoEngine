#pragma once
#include "RenderTypes.hpp"
#include "scene/MaterialTextureRole.hpp"
#include "core/EngineState.hpp"
#include "Vertex.hpp"
#include <string>

namespace Crescendo {

    class DisplayServer;
    class Scene;
    class SceneManager;
    class Camera;
    class SymbolServer;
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
        virtual SymbolServer* GetSymbolServer() { return nullptr; }
        virtual void SetTagEditorConfig(bool isTagEditor, const std::string& projectRoot) {}
        virtual void SetProjectConfig(const std::string& projectRoot) {}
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

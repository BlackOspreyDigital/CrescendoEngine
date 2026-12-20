#pragma once
#include "scene/Scene.hpp"
#include <string>

namespace Crescendo {

    class Scene;
    class IRenderer; // Changed from RenderingServer

    class SceneSerializer {
    public:
        SceneSerializer(Scene* scene, IRenderer* renderer); // Updated
    
        bool Serialize(const std::string& filepath);
        bool Deserialize(const std::string& filepath);
        // Read-only preflight used before replacing the active project.
        static bool ValidateFile(const std::string& filepath, std::string* error = nullptr);
        // Validate scene structure and serialized project references against a
        // candidate project root without changing the active VFS context.
        static bool ValidateProjectFile(const std::string& filepath, const std::string& projectRoot,
            std::string* error = nullptr);

    private:
        Scene* m_Scene;
        IRenderer* m_Renderer; // Updated
    };
}
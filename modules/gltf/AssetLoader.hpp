#pragma once 

#include <string>
#include <vector>
#include <unordered_map>
#include <glm/glm.hpp>
#include "scene/Scene.hpp"
#include "servers/rendering/Vertex.hpp" 
#include "IO/VirtualFileSystem.hpp"

namespace tinygltf { class Model; class Node; }

namespace Crescendo {
    class IRenderer; // <-- 1. Forward declare the base interface

    // Alias to keep the function signature clean
    using RawMeshMap = std::unordered_map<std::string, std::pair<std::vector<Vertex>, std::vector<uint32_t>>>;

    class AssetLoader {
    public:
        enum class GltfOrientation { ZUp, AsAuthored };
        static void loadModel(IRenderer* renderer, const std::string& filePath, Scene* scene,
            GltfOrientation orientation = GltfOrientation::ZUp);

        // Bind saved primitives to existing entities, without instantiating the source scene.
        static bool restoreModel(IRenderer* renderer, const std::string& filePath, Scene* scene,
            const std::vector<CBaseEntity*>& entities);

        using TextureIDs = MaterialTextureSource::TextureIDs;
        static std::optional<TextureIDs> loadMaterialTextures(IRenderer* renderer, const MaterialTextureSource& source);

    private:
        struct MaterialTextures {
            int baseColor = 0;
            int normal = 0;
            int metallicRoughness = 0;
            int occlusion = 0;
            int transmission = 0;
            int thickness = 0;
            int emissive = 0;
        };

        struct MaterialRequest {
            const MaterialTextureSource& source;
            TextureIDs ids{};
        };

        static bool loadGLTF(IRenderer* renderer, const std::string& filePath, Scene* scene,
            GltfOrientation orientation, const std::vector<CBaseEntity*>* restoreEntities = nullptr,
            MaterialRequest* materialOnly = nullptr);
        static bool bindGLTFPrimitive(IRenderer* renderer, const tinygltf::Model& model,
            CBaseEntity& entity, const std::string& baseDir, const std::string& filePath, const std::string& modelKey, Scene* scene,
            const RawMeshMap& rawMeshes, const std::vector<MaterialTextures>& textures);
        
        // <-- 4. Swap RenderingServer* for IRenderer*
        static void processGLTFNode(IRenderer* renderer, tinygltf::Model& model, tinygltf::Node& node,
            CBaseEntity* parent, const std::string& baseDir, const std::string& filePath, const std::string& modelKey, Scene* scene,
            glm::mat4 parentMatrix, RawMeshMap& rawMeshes, const std::vector<MaterialTextures>& textures);
    };
}
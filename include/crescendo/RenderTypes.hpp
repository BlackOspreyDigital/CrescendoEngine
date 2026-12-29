#pragma once
#include <string>
#include <vector>
#include <crescendo/MaterialTextureSource.hpp>
#include <glm/glm.hpp>

// --- NEW PLATFORM INCLUDE BRIDGE ---
#ifdef __EMSCRIPTEN__
    #include <webgpu/webgpu_cpp.h>
#else
    #include <crescendo/VulkanResources.hpp>
#endif

namespace Crescendo {
    
    #ifdef __EMSCRIPTEN__
        // WebGPU uses objects, not raw integers!
        typedef wgpu::Buffer GPUBufferHandle;
    #else
        typedef Crescendo::VulkanBuffer GPUBufferHandle; 
    #endif

    struct MeshResource {
       
        std::string name;
        GPUBufferHandle vertexBuffer;
        GPUBufferHandle indexBuffer; 
        uint32_t indexCount;
        uint32_t textureID; // 0 default
        MaterialTextureSource::TextureIDs importedMaterialTextures{};
        glm::vec3 boundsCenter{0.0f};
        glm::vec3 boundsHalfExtent{-1.0f}; // Unknown bounds are not frustum-culled.

        MeshResource() = default;
        MeshResource(const MeshResource&) = delete;
        MeshResource& operator=(const MeshResource&) = delete;
        MeshResource(MeshResource&& other) noexcept = default;
        MeshResource& operator=(MeshResource&& other) noexcept = default;
    };

    struct ChunkBakeResult {
        MeshResource generatedMesh;
        bool hasMesh = false;
        uint32_t physicsBodyID = 0;
        std::vector<float> collisionVerts;
        std::vector<uint32_t> collisionIndices;

        ChunkBakeResult() = default;
        ChunkBakeResult(const ChunkBakeResult&) = delete;
        ChunkBakeResult& operator=(const ChunkBakeResult&) = delete;
        ChunkBakeResult(ChunkBakeResult&&) noexcept = default;
        ChunkBakeResult& operator=(ChunkBakeResult&&) noexcept = default;
    };

    struct TerrainComputePush {
        alignas(16) glm::vec3 chunkOrigin;
        alignas(4)  float chunkSize;
        alignas(16) glm::vec3 planetCenter;
        alignas(4)  float planetRadius;
        alignas(4)  float amplitude;
        alignas(4)  float frequency;
        alignas(4)  int   octaves;
        alignas(4)  int   resolution;
        alignas(4)  int   lod;
    };

}
#pragma once
#include <vulkan/vulkan_core.h>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif

#include <vulkan/vulkan.h>
#include <glm/glm.hpp>
#include <glm/gtx/hash.hpp> 
#include <array>

struct Vertex {
    glm::vec3 pos;
    glm::vec3 color;
    glm::vec3 normal;
    glm::vec2 texCoord;
    glm::vec2 texCoord1; 
    glm::vec3 tangent;
    glm::vec3 bitangent;
    glm::vec2 lightmapUV;
    float alpha = 1.0f;
    // Scalar vegetation wind weight (0 at anchored roots, 1 at flexible tips). Generic meshes default to 0.
    float windWeight = 0.0f;
    // Planet-local chunk center for batched planet chunks; zero for all other meshes.
    glm::vec3 chunkOrigin{0.0f};

    // 1. Equality Operator (Needed for deduplication) 
    bool operator ==(const Vertex& other) const {
        return pos == other.pos && color == other.color && normal == other.normal &&
            texCoord == other.texCoord && texCoord1 == other.texCoord1 &&
            tangent == other.tangent && bitangent == other.bitangent && alpha == other.alpha &&
            windWeight == other.windWeight && chunkOrigin == other.chunkOrigin;
    }

    static VkVertexInputBindingDescription getBindingDescription() {
        VkVertexInputBindingDescription bindingDescription{};
        bindingDescription.binding = 0;
        bindingDescription.stride = sizeof(Vertex);
        bindingDescription.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        return bindingDescription;
    }

    static std::array<VkVertexInputAttributeDescription, 10> getAttributeDescriptions() {
        std::array<VkVertexInputAttributeDescription, 10> attributeDescriptions{};
        
        // Position (Location 0)
        attributeDescriptions[0].binding = 0;
        attributeDescriptions[0].location = 0;
        attributeDescriptions[0].format = VK_FORMAT_R32G32B32_SFLOAT;
        attributeDescriptions[0].offset = offsetof(Vertex, pos);

        // Color (Location 1) 
        attributeDescriptions[1].binding = 0;
        attributeDescriptions[1].location = 1;
        attributeDescriptions[1].format = VK_FORMAT_R32G32B32_SFLOAT;
        attributeDescriptions[1].offset = offsetof(Vertex, color);

        // Normal (Location 2)
        attributeDescriptions[2].binding = 0;
        attributeDescriptions[2].location = 2;
        attributeDescriptions[2].format = VK_FORMAT_R32G32B32_SFLOAT;
        attributeDescriptions[2].offset = offsetof(Vertex, normal);

        // UV (Location 3)
        attributeDescriptions[3].binding = 0;
        attributeDescriptions[3].location = 3;
        attributeDescriptions[3].format = VK_FORMAT_R32G32_SFLOAT;
        attributeDescriptions[3].offset = offsetof(Vertex, texCoord);

        // Tangent (Location 4)
        attributeDescriptions[4].binding = 0;
        attributeDescriptions[4].location = 4;
        attributeDescriptions[4].format = VK_FORMAT_R32G32B32_SFLOAT;
        attributeDescriptions[4].offset = offsetof(Vertex, tangent);

        // Bitangent
        attributeDescriptions[5].binding = 0;
        attributeDescriptions[5].location = 5;
        attributeDescriptions[5].format = VK_FORMAT_R32G32B32_SFLOAT;
        attributeDescriptions[5].offset = offsetof(Vertex, bitangent);

        // UV1 (Location 6)
        attributeDescriptions[6].binding = 0;
        attributeDescriptions[6].location = 6;
        attributeDescriptions[6].format = VK_FORMAT_R32G32_SFLOAT;
        attributeDescriptions[6].offset = offsetof(Vertex, texCoord1);
        attributeDescriptions[7] = {7, 0, VK_FORMAT_R32_SFLOAT, offsetof(Vertex, alpha)};
        // Location 13 is the Grove per-instance wind vector; vertex wind weight uses 14.
        attributeDescriptions[8] = {14, 0, VK_FORMAT_R32_SFLOAT, offsetof(Vertex, windWeight)};
        attributeDescriptions[9] = {15, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, chunkOrigin)};
        
        return attributeDescriptions;
    }
};

// 2. Hash Function (Put this OUTSIDE the struct, in the std namespace)
namespace std {
    template<> struct hash<Vertex> {
        size_t operator()(Vertex const& vertex) const {
            return ((hash<glm::vec3>()(vertex.pos) ^
                   (hash<glm::vec3>()(vertex.color) << 1)) >> 1) ^
                   (hash<glm::vec3>()(vertex.normal) << 1) ^
                   (hash<glm::vec2>()(vertex.texCoord) << 1) ^
                   (hash<glm::vec2>()(vertex.texCoord1) << 1) ^
                   (hash<glm::vec3>()(vertex.tangent) << 1) ^    
                   (hash<glm::vec3>()(vertex.bitangent) << 1) ^
                   hash<float>()(vertex.alpha) ^
                   hash<float>()(vertex.windWeight) ^
                   hash<glm::vec3>()(vertex.chunkOrigin);
        }
    };
}
#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_entity.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inColor;
layout(location = 2) in vec3 inNormal;
layout(location = 3) in vec2 inTexCoord;
layout(location = 4) in vec3 inTangent;
layout(location = 5) in vec3 inBitangent;
layout(location = 6) in vec2 inTexCoord1;
layout(location = 7) in float inAlpha;
layout(location = 15) in vec3 inChunkOrigin;

layout(location = 0) out vec3 fragColor;
layout(location = 1) out vec2 fragTexCoord;
layout(location = 2) out vec3 fragNormal;
layout(location = 3) out vec3 fragPos;
layout(location = 4) out vec3 fragTangent;
layout(location = 5) out vec3 fragBitangent;
layout(location = 6) out flat int outEntityIndex;
layout(location = 7) out vec2 fragTexCoord1;
layout(location = 8) out float fragAlpha;
layout(location = 12) out vec3 fragPlanetLocal;

struct PointLight {
    vec4 positionAndRadius;
    vec4 colorAndIntensity;
};

layout(set = 0, binding = 3) uniform GlobalUniforms {
    mat4 viewProj;
    mat4 view;
    mat4 proj;
    mat4 lightSpaceMatrices[4];
    vec4 cascadeSplits;
    vec4 cameraPos;
    vec4 sunDirection;
    vec4 sunColor;
    vec4 params;
    vec4 fogColor;
    vec4 fogParams;
    vec4 skyColor;
    vec4 groundColor;
    
    // --- POINT LIGHTS ---
    vec4 pointLightParams; // x = count
    PointLight pointLights[64];
} global;

// --- TINY PUSH CONSTANT ---
layout(push_constant) uniform Constants {
    uint entityIndex;
} PushConsts;

void main() {
    uint id = PushConsts.entityIndex;
    mat4 model = entityModel(entities[id]);

    // 3. Standard Transform
    vec4 worldPos = model * vec4(inPosition + inChunkOrigin, 1.0);
    gl_Position = global.viewProj * worldPos;

    // 4. Outputs
    fragPos = worldPos.xyz;
    fragTexCoord = inTexCoord;
    fragTexCoord1 = inTexCoord1;
    fragColor = inColor;
    fragAlpha = inAlpha;
    fragPlanetLocal = entities[id].planetLocal.xyz + inPosition + inChunkOrigin;
    
    // 5. Normal Matrix (Inverse Transpose for non-uniform scaling)
    mat3 normalMatrix = transpose(inverse(mat3(model)));

    // 6. Standard Lighting Vectors
    fragNormal = normalize(normalMatrix * inNormal);
    fragTangent = mat3(model) * inTangent;
    fragBitangent = mat3(model) * inBitangent;

    // 7. Pass ID to Fragment Shader
    outEntityIndex = int(id);
}
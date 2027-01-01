#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_entity.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 3) in vec2 inUV0;
layout(location = 6) in vec2 inUV1;
layout(location = 7) in float inAlpha;
layout(location = 15) in vec3 inChunkOrigin;
layout(location = 0) out vec2 fragUV;
layout(location = 1) out float fragAlpha;
layout(location = 2) flat out uint entityIndex;

layout(push_constant) uniform Constants {
    mat4 lightVP;
    uint entityIndex;
} PushConsts;

void main() {
    entityIndex = PushConsts.entityIndex;
    EntityData ent = entities[entityIndex];
    fragUV = (int(ent.alphaParams.w) & 1) != 0 ? inUV1 : inUV0;
    fragAlpha = inAlpha;
    gl_Position = PushConsts.lightVP * entityModel(ent) * vec4(inPosition + inChunkOrigin, 1.0);
}
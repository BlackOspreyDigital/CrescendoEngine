#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_entity.glsl"

layout(location = 0) in vec2 fragUV;
layout(location = 1) in float fragAlpha;
layout(location = 2) flat in uint entityIndex;
layout(binding = 0) uniform sampler2D texSampler[100];

void main() {
    EntityData ent = entities[entityIndex];
    int texID = int(ent.albedoTint.w);
    float alpha = texID > 0 ? texture(texSampler[texID], fragUV).a : 1.0;
    float cutoff = int(ent.alphaParams.y) == ALPHA_DEPTH_BLEND ? SOLID_ALPHA : ent.alphaParams.z;
    if (alpha * fragAlpha * ent.alphaParams.x < cutoff) discard;
}

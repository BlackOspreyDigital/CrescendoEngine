#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_entity.glsl"
#include "grove_dither.glsl"

layout(location = 0) in vec2 fragUV;
layout(location = 1) in float fragAlpha;
layout(location = 2) flat in uint entityIndex;
layout(location = 3) in float fragFade;
layout(binding = 0) uniform sampler2D texSampler[100];

void main() {
    const EntityData ent = entities[entityIndex];
    const int texID = int(ent.albedoTint.w);
    const int alphaMode = int(ent.alphaParams.y);
    const float alpha = texID > 0 ? texture(texSampler[texID], fragUV).a : 1.0;
    if (alphaMode == ALPHA_MASK || alphaMode == ALPHA_DEPTH_BLEND) {
        const float cutoff = alphaMode == ALPHA_DEPTH_BLEND ? SOLID_ALPHA : ent.alphaParams.z;
        if (alpha * fragAlpha * ent.alphaParams.x < cutoff) discard;
    }
    const float fade = clamp(abs(fragFade), 0.0, 1.0);
    if (fade < 0.9999) {
        float dither = groveDitherThreshold(gl_FragCoord.xy);
        if (fragFade < 0.0) dither = 1.0 - dither;
        if (fade <= dither) discard;
    }
}

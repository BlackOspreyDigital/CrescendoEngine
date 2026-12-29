#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_entity.glsl"
#include "scene_uniforms.glsl"
#include "grove_wind.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 3) in vec2 inUV0;
layout(location = 6) in vec2 inUV1;
layout(location = 7) in float inAlpha;
layout(location = 8) in vec4 inInstanceModel0;
layout(location = 9) in vec4 inInstanceModel1;
layout(location = 10) in vec4 inInstanceModel2;
layout(location = 11) in vec4 inInstanceModel3;
layout(location = 12) in vec4 inInstanceTint;
layout(location = 13) in vec4 inInstanceWind;
layout(location = 14) in float inWindWeight;

layout(location = 0) out vec2 fragUV;
layout(location = 1) out float fragAlpha;
layout(location = 2) flat out uint entityIndex;
layout(location = 3) out float fragFade;

layout(push_constant) uniform Constants {
    mat4 lightVP;
    uint entityIndex;
} PushConsts;

void main() {
    const mat4 model = mat4(inInstanceModel0, inInstanceModel1, inInstanceModel2, inInstanceModel3);
    const EntityData ent = entities[PushConsts.entityIndex];
    const GroveWindResult wind = groveApplyWind(inPosition, inWindWeight, inInstanceWind.x,
        max(inInstanceWind.y, 0.25), model);
    entityIndex = PushConsts.entityIndex;
    fragUV = (int(ent.alphaParams.w) & 1) != 0 ? inUV1 : inUV0;
    fragAlpha = inAlpha;
    fragFade = inInstanceTint.a;
    gl_Position = PushConsts.lightVP * model * vec4(wind.position, 1.0);
}

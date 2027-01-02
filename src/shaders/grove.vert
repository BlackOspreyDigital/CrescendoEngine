#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_entity.glsl"
#include "scene_uniforms.glsl"
#include "grove_wind.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inColor;
layout(location = 2) in vec3 inNormal;
layout(location = 3) in vec2 inTexCoord;
layout(location = 4) in vec3 inTangent;
layout(location = 5) in vec3 inBitangent;
layout(location = 6) in vec2 inTexCoord1;
layout(location = 7) in float inAlpha;
layout(location = 8) in vec4 inInstanceModel0;
layout(location = 9) in vec4 inInstanceModel1;
layout(location = 10) in vec4 inInstanceModel2;
layout(location = 11) in vec4 inInstanceModel3;
layout(location = 12) in vec4 inInstanceTint;
layout(location = 13) in vec4 inInstanceWind;
layout(location = 14) in float inWindWeight;
layout(location = 16) in vec4 inInstancePlanet;

layout(location = 0) out vec3 fragColor;
layout(location = 1) out vec2 fragTexCoord;
layout(location = 2) out vec3 fragNormal;
layout(location = 3) out vec3 fragPos;
layout(location = 4) out vec3 fragTangent;
layout(location = 5) out vec3 fragBitangent;
layout(location = 6) out flat int outEntityIndex;
layout(location = 7) out vec2 fragTexCoord1;
layout(location = 8) out float fragAlpha;
layout(location = 9) out float fragFade;
layout(location = 12) out vec4 fragPlanet;

layout(push_constant) uniform Constants {
    uint entityIndex;
} PushConsts;

void main() {
    const mat4 model = mat4(inInstanceModel0, inInstanceModel1, inInstanceModel2, inInstanceModel3);
    const GroveWindResult wind = groveApplyWind(inPosition, inWindWeight, inInstanceWind.x,
        max(inInstanceWind.y, 0.25), model);
    const vec4 worldPos = model * vec4(wind.position, 1.0);
    gl_Position = global.viewProj * worldPos;

    fragPos = worldPos.xyz;
    fragTexCoord = inTexCoord;
    fragTexCoord1 = inTexCoord1;
    fragColor = inColor * inInstanceTint.rgb;
    fragAlpha = inAlpha;
    fragFade = inInstanceTint.a;
    fragPlanet = inInstancePlanet;
    outEntityIndex = int(PushConsts.entityIndex);

    const mat3 normalMatrix = transpose(inverse(mat3(model)));
    fragNormal = normalize(normalMatrix * (wind.frame * inNormal));
    fragTangent = mat3(model) * (wind.frame * inTangent);
    fragBitangent = mat3(model) * (wind.frame * inBitangent);
}

#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_entity.glsl"
#include "scene_uniforms.glsl"
#include "procedural_quad.glsl"

layout(location = 0) in vec4 inInstanceModel0;
layout(location = 1) in vec4 inInstanceModel1;
layout(location = 2) in vec4 inInstanceModel2;
layout(location = 3) in vec4 inInstanceModel3;
layout(location = 4) in vec4 inImpostorAtlas;
layout(location = 5) in vec4 inImpostorFrame;
layout(location = 6) in vec4 inImpostorTint;
layout(location = 7) in vec4 inInstancePlanet;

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
layout(location = 10) out vec2 fragImpostorTexCoordB;
layout(location = 11) out float fragImpostorBlend;
layout(location = 12) out vec4 fragPlanet;

layout(push_constant) uniform Constants {
    uint entityIndex;
} PushConsts;

void main() {
    const mat4 model = mat4(inInstanceModel0, inInstanceModel1, inInstanceModel2, inInstanceModel3);
    const vec3 center = (model * vec4(inImpostorFrame.xyz, 1.0)).xyz;
    vec3 toCam = -center;
    if (length(toCam) < 1e-5) toCam = vec3(0.0, 1.0, 0.0);
    toCam = normalize(toCam);

    const mat3 linear = mat3(model);
    // Impostor atlases are baked in placement-local space (+Z up, local XY
    // azimuth). Transform the camera direction into that basis so arbitrary
    // planet surface orientation and yaw select the correct view.
    vec3 localToCam = transpose(linear) * toCam;
    const float localLength = length(localToCam);
    if (localLength < 1e-5) localToCam = vec3(1.0, 0.0, 0.0);
    else localToCam /= localLength;
    const float tau = 6.283185307179586;
    const float camYaw = (abs(localToCam.x) + abs(localToCam.y) < 1e-5)
        ? 0.0 : atan(localToCam.y, localToCam.x);
    const float relative = mod(camYaw + tau, tau);
    const int viewCount = max(int(inImpostorAtlas.z), 1);
    const float viewPosition = relative / (tau / float(viewCount));
    const int viewA = int(floor(viewPosition)) % viewCount;
    const int viewB = (viewA + 1) % viewCount;
    const float blend = fract(viewPosition);
    const int columns = max(int(inImpostorAtlas.x), 1);
    const int rowA = viewA / columns;
    const int rowB = viewB / columns;
    const vec2 local = quadCorners[gl_VertexIndex];
    const vec2 uvA = vec2(
        (float(viewA % columns) + (local.x * 0.5 + 0.5)) / max(inImpostorAtlas.x, 1.0),
        (float(rowA) + (0.5 - local.y * 0.5)) / max(inImpostorAtlas.y, 1.0));
    const vec2 uvB = vec2(
        (float(viewB % columns) + (local.x * 0.5 + 0.5)) / max(inImpostorAtlas.x, 1.0),
        (float(rowB) + (0.5 - local.y * 0.5)) / max(inImpostorAtlas.y, 1.0));

    vec3 placementUp = linear * vec3(0.0, 0.0, 1.0);
    if (length(placementUp) < 1e-5) placementUp = vec3(0.0, 0.0, 1.0);
    else placementUp = normalize(placementUp);
    vec3 right = cross(placementUp, toCam);
    if (length(right) < 1e-5) {
        right = linear * vec3(1.0, 0.0, 0.0);
        if (length(right) < 1e-5) right = vec3(1.0, 0.0, 0.0);
        else right = normalize(right);
    } else {
        right = normalize(right);
    }
    const vec3 up = placementUp;
    const float scale = length(model[0].xyz);
    const float halfSize = inImpostorFrame.w * scale * 0.5;
    const vec3 worldPos = center + right * (local.x * halfSize) + up * (local.y * halfSize);

    gl_Position = global.viewProj * vec4(worldPos, 1.0);
    fragPos = worldPos;
    fragTexCoord = uvA;
    fragTexCoord1 = uvA;
    fragImpostorTexCoordB = uvB;
    fragImpostorBlend = blend;
    fragPlanet = inInstancePlanet;
    fragNormal = normalize(up + toCam * 0.5);
    fragTangent = right;
    fragBitangent = up;
    fragColor = inImpostorTint.rgb;
    fragAlpha = 1.0;
    fragFade = 1.0;
    outEntityIndex = int(PushConsts.entityIndex);
}

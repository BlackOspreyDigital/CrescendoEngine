#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_uniforms.glsl"
#include "procedural_quad.glsl"
#include "cloud_atlas_layout.glsl"
#include "cloud_shape.glsl"

layout(location = 0) in vec4 centerAndRoll;
layout(location = 1) in vec4 halfSizeSeedDepth;
layout(location = 2) in vec4 tintAndOpacity;

layout(location = 0) out vec2 cloudLocal;
layout(location = 1) flat out vec4 cloudTint;
layout(location = 2) flat out vec4 shapeAndLight;
layout(location = 3) flat out int atlasTile;

void main() {
    atlasTile = int(halfSizeSeedDepth.w);
    cloudLocal = quadCorners[gl_VertexIndex];
    vec2 phase = cloudLobePhase(halfSizeSeedDepth.z);
    mat2 rotation = cloudHeading(phase, centerAndRoll.w);
    float halfDepth = tintAndOpacity.a < 0.0 ? halfSizeSeedDepth.y : cloudHalfDepth(halfSizeSeedDepth.xy);
    vec2 position = centerAndRoll.xy + rotation * (cloudLocal * vec2(halfSizeSeedDepth.x, halfDepth));
    gl_Position = vec4(cloudAtlasUV(cloudTileUV(position), atlasTile) * 2.0 - 1.0, 0.0, 1.0);

    const vec3 sunLocal = vec3(dot(-global.sunDirection.xyz, global.cloudTangent.xyz),
        dot(-global.sunDirection.xyz, global.cloudBitangent.xyz), dot(-global.sunDirection.xyz, global.cloudUp.xyz));
    cloudTint = vec4(tintAndOpacity.rgb, abs(tintAndOpacity.a));
    shapeAndLight = vec4(phase, transpose(rotation) * sunLocal.xy);
}

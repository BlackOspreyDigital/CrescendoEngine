#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_uniforms.glsl"
#include "procedural_quad.glsl"
#include "cloud_shape.glsl"

layout(location = 0) in vec4 centerAndRoll;
layout(location = 1) in vec4 halfSizeSeedDepth;
layout(location = 2) in vec4 tintAndOpacity;

layout(location = 0) out vec2 cloudLocal;
layout(location = 1) out vec3 position;
layout(location = 2) flat out vec4 cloudTint;
layout(location = 3) flat out vec4 shapeAndLight;

void main() {
    int plane = gl_VertexIndex / 4;
    bool sheet = tintAndOpacity.a < 0.0;
    // Mixed presets retain one sorted stream. Their cirrus instances only use the first quad.
    if (sheet && plane != 0) {
        gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    cloudLocal = indexedQuadCorners[gl_VertexIndex % 4];
    vec2 phase = cloudLobePhase(halfSizeSeedDepth.z);
    mat2 heading = cloudHeading(phase, centerAndRoll.w);
    vec2 halfSize = halfSizeSeedDepth.xy;
    vec3 center = centerAndRoll.xyz;
    vec3 sun = -global.sunDirection.xyz;

    if (sheet) {
        // Cirrus has one thin, world-aligned footprint, shared with the lighting atlas.
        vec2 offset = heading * (cloudLocal * halfSize);
        position = center + vec3(offset, 0.0);
        gl_Position = global.viewProj * vec4(position, 1.0);
        cloudTint = vec4(tintAndOpacity.rgb, -tintAndOpacity.a);
        shapeAndLight = vec4(phase, transpose(heading) * sun.xy);
        return;
    }

    float halfDepth = cloudHalfDepth(halfSize);
    // Centers are camera-relative. Weight each plane by its squared normal alignment.
    vec2 localCenter = transpose(heading) * center.xy;
    vec3 alignment = vec3(localCenter.yx, center.z);
    vec3 weights = alignment * alignment;
    float minWeight = 0.0025 * (weights.x + weights.y + weights.z);
    weights = max(weights - minWeight, vec3(0.0));

    // Collapse nearly edge-on cards; their contribution already fades to zero.
    float weight = weights[plane];
    if (weight == 0.0) {
        gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    // Both upright cards preserve the vertical extent. The horizontal card matches the atlas.
    vec3 u = vec3(heading[plane == 1 ? 1 : 0], 0.0);
    vec3 v = plane == 2 ? vec3(heading[1], 0.0) : vec3(0.0, 0.0, 1.0);
    float halfU = plane == 1 ? halfDepth : halfSize.x;
    float halfV = plane == 2 ? halfDepth : halfSize.y;
    position = center + u * (cloudLocal.x * halfU) + v * (cloudLocal.y * halfV);
    gl_Position = global.viewProj * vec4(position, 1.0);

    cloudTint = vec4(tintAndOpacity.rgb, tintAndOpacity.a * weight / (weights.x + weights.y + weights.z));
    shapeAndLight = vec4(phase, dot(u, sun), dot(v, sun));
}

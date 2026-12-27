#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_uniforms.glsl"
#include "procedural_quad.glsl"

layout(location = 0) in vec4 centerAndRoll;
layout(location = 1) in vec2 halfSize;
layout(location = 2) in vec4 color;
layout(location = 3) in vec4 uvRect;
layout(location = 0) out vec2 local;
layout(location = 1) flat out vec4 tint;
layout(location = 2) out vec2 uv;

void main() {
    local = quadCorners[gl_VertexIndex];
    tint = color;
    uv = mix(uvRect.xy, uvRect.zw, vec2(local.x, -local.y) * 0.5 + 0.5);
    float c = cos(centerAndRoll.w), s = sin(centerAndRoll.w);
    vec2 offset = mat2(c, s, -s, c) * (local * halfSize);
    vec4 center = global.view * vec4(centerAndRoll.xyz, 1.0);
    gl_Position = global.proj * (center + vec4(offset, 0.0, 0.0));
}

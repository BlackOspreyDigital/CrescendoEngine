#version 450

layout(location = 0) in vec2 local;
layout(location = 1) flat in vec4 tint;
layout(location = 0) out vec4 hdrColor;

void main() {
    float coverage = 1.0 - smoothstep(0.0, 1.0, dot(local, local));
    hdrColor = vec4(tint.rgb, clamp(tint.a, 0.0, 1.0) * coverage);
}

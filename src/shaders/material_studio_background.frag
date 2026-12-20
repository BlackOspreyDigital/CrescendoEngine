#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_studio.glsl"

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = vec4(studioDisplay(studioBackdrop(uv, 0.0)), 1.0);
}

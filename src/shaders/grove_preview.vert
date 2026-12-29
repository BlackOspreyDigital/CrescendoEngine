#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 2) in vec3 inNormal;
layout(location = 3) in vec2 inTexCoord;

layout(push_constant) uniform Constants {
    mat4 viewProj;
    vec4 cameraPos;
    vec4 baseColor;
    vec4 params; // x = texture slot, y = alpha cutoff, z = alpha masked, w = reserved
} pc;

layout(location = 0) out vec3 fragNormal;
layout(location = 1) out vec2 fragUV;
layout(location = 2) out vec3 fragColor;

void main() {
    gl_Position = pc.viewProj * vec4(inPosition, 1.0);
    fragNormal = inNormal;
    fragUV = inTexCoord;
    fragColor = pc.baseColor.rgb;
}

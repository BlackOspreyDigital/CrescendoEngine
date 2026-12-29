#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 2) in vec3 inNormal;
layout(location = 3) in vec2 inTexCoord;
layout(location = 14) in float inWindWeight;

layout(push_constant) uniform Constants {
    mat4 viewProj;
    vec4 baseColor;
    vec4 params;    // x = texture slot, y = alpha cutoff, z = flags, w = wind time
    vec4 lightDir;  // xyz = normalized light direction
    vec4 effects;   // x = wind strength, y = ambient, z = reserved, w = reserved
} pc;

layout(location = 0) out vec3 fragNormal;
layout(location = 1) out vec2 fragUV;
layout(location = 2) out vec3 fragColor;

void main() {
    vec3 worldPos = inPosition;
    if (pc.effects.x > 0.0 && inWindWeight > 0.0) {
        float phase = pc.params.w * 1.65 + inPosition.x * 0.65 + inPosition.y * 0.45;
        float sway = sin(phase) + 0.35 * sin(phase * 2.3 + 1.7);
        worldPos.x += sway * inWindWeight * pc.effects.x * 0.18;
        worldPos.y += cos(phase * 0.8) * inWindWeight * pc.effects.x * 0.08;
    }
    gl_Position = pc.viewProj * vec4(worldPos, 1.0);
    fragNormal = inNormal;
    fragUV = inTexCoord;
    fragColor = pc.baseColor.rgb;
}

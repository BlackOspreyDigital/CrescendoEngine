#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_uniforms.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in vec2 streak;
layout(location = 2) flat in float opacity;
layout(location = 0) out vec4 outColor;

void main() {
    if (weatherSheltered(position)) discard;
    // The draw count controls density; keep individual streaks visible in light rain.
    float strength = sqrt(clamp(global.ambientProbeParams.z, 0.0, 1.0));
    float alpha = opacity * (1.0 - abs(streak.x)) * (1.0 - streak.y) * 0.48 * strength;
    vec3 tint = mix(vec3(0.45, 0.53, 0.64), global.skyColor.rgb, 0.25);
    outColor = vec4(tint, alpha);
}

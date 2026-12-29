#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_uniforms.glsl"
#include "sky_atmosphere.glsl"
#include "cloud_overcast.glsl"
#include "auxiliary_display.glsl"

layout(constant_id = 0) const bool auxiliaryView = false;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 1) uniform samplerCube skyTexture;

void main() {
    // Reconstruct 3D view direction
    vec4 target = push.invViewProj * vec4(inUV * 2.0 - 1.0, 1.0, 1.0);
    vec3 viewDir = normalize(target.xyz / target.w);
    
    int skyType = int(global.params.y);
    vec3 skyColor = global.skyColor.rgb;
    if (skyType == 2) {
        skyColor = texture(skyTexture, viewDir).rgb;
    } else if (skyType == 1) {
        vec3 toSun = -global.sunDirection.xyz;
        float sunDot = max(0.0, dot(viewDir, toSun));
        float elevation = max(viewDir.z, 0.0);
        float twilight = push.atmosphere.z;
        vec3 horizon = global.groundColor.rgb;
        horizon = mix(horizon, horizon * 0.54, twilight * (1.0 - sunDot));
        skyColor = mix(horizon, skyColor, mix(elevation, smoothstep(0.0, 0.58, elevation), twilight));

        if (push.atmosphere.w >= 0.0) {
            // Twilight survives just below the horizon even after direct lighting has faded.
            skyColor += global.sunColor.rgb * (pow(sunDot, 9.0) * 0.62 + pow(sunDot, 30.0) * 0.45) * twilight;
            skyColor += global.sunColor.rgb * pow(sunDot, 2400.0) * 5.0 * smoothstep(-0.02, 0.012, toSun.z);
        } else {
            float sunDisc = pow(sunDot, 2000.0);
            float sunHalo = pow(sunDot, 250.0) * 0.6;
            skyColor += vec3(1.0, 0.95, 0.8) * (sunDisc + sunHalo) * global.sunDirection.w;
        }
        if (push.atmosphere.y >= 4.0)
            skyColor = overcastSheet(skyColor, viewDir, sunDot, push.atmosphere, global.cloudDeck);
    }

    vec3 color = mix(skyColor, global.fogColor.rgb, skylineHaze(viewDir.z));
    if (auxiliaryView) color = auxiliaryDisplay(color, global.params.zw);
    outColor = vec4(color, 1.0);
}
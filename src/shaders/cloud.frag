#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_uniforms.glsl"
#include "sky_atmosphere.glsl"
#include "planet_atmosphere.glsl"
#include "cloud_shape.glsl"

layout(early_fragment_tests) in;
layout(location = 0) in vec2 cloudLocal;
layout(location = 1) in vec3 position;
layout(location = 2) flat in vec4 cloudTint;
layout(location = 3) flat in vec4 shapeAndLight;
layout(location = 0) out vec4 outColor;

void main() {
    CloudLobe lobe = cloudLobeShape(cloudLocal, shapeAndLight.xy);
    if (lobe.coverage == 0.0) discard;
    vec3 viewDir = normalize(position);
    float forwardLight = pow(max(dot(viewDir, -global.sunDirection.xyz), 0.0), 6.0);
    vec3 sunlight = global.sunColor.rgb * clamp(global.sunDirection.w, 0.0, 1.0);
    vec3 tint = cloudLobeColor(lobe, cloudTint.rgb, shapeAndLight.zw, sunlight, forwardLight, push.atmosphere.zw);
    tint = mix(tint, global.fogColor.rgb, skylineHaze(dot(viewDir, planetAtmosphereUp())));
    outColor = vec4(tint, cloudLobeAlpha(lobe, cloudTint.a));
}

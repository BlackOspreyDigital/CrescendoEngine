// Mirrors SkyboxPushConsts; daylight is -1 when time of day is disabled.
layout(push_constant) uniform EnvironmentData {
    mat4 invViewProj;
    vec4 atmosphere; // cloud phase, cloud type, twilight, daylight
} push;

float skylineHaze(float elevation) {
    float fogStrength = clamp(global.fogColor.a * 60.0, 0.0, 1.0);
    // Ground haze softens the transition without washing out the setting sun.
    fogStrength *= 1.0 - push.atmosphere.z * 0.65;
    return exp(-abs(elevation) * 16.0) * fogStrength;
}

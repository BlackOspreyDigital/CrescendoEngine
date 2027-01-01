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

vec3 starMapHash(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.xxy + p.yxx) * p.zyx);
}

vec3 proceduralStarMap(vec3 direction) {
    vec3 a = abs(direction);
    float face;
    vec2 uv;
    if (a.x >= a.y && a.x >= a.z) {
        face = direction.x >= 0.0 ? 0.0 : 1.0;
        uv = vec2(direction.y, direction.z) / max(a.x, 1e-5);
    } else if (a.y >= a.z) {
        face = direction.y >= 0.0 ? 2.0 : 3.0;
        uv = vec2(direction.x, direction.z) / max(a.y, 1e-5);
    } else {
        face = direction.z >= 0.0 ? 4.0 : 5.0;
        uv = vec2(direction.x, direction.y) / max(a.z, 1e-5);
    }
    const float grid = 80.0;
    vec2 gridPosition = (uv * 0.5 + 0.5) * grid;
    vec2 cell = floor(gridPosition);
    vec2 local = fract(gridPosition);
    vec3 hashValue = starMapHash(vec3(cell, face * 17.0 + 3.0));
    vec2 starPosition = 0.25 + 0.5 * hashValue.xy;
    float radius = 0.10 + 0.06 * hashValue.z;
    float core = smoothstep(radius, 0.0, length(local - starPosition));
    float star = core * core * core;
    float brightness = 0.25 + 0.75 * starMapHash(vec3(cell + vec2(11.0, 7.0), face + 41.0)).x;
    float warmth = starMapHash(vec3(cell + vec2(3.0, 19.0), face + 73.0)).y;
    vec3 tint = mix(vec3(0.72, 0.82, 1.0), vec3(1.0, 0.86, 0.68), warmth);
    return tint * star * brightness;
}

struct AtmosphereTrace {
    bool hit;
    float t0;
    float t1;
    vec3 center;
};

AtmosphereTrace tracePlanetAtmosphere(int index, vec3 direction) {
    AtmosphereTrace trace;
    trace.hit = false;
    trace.t0 = 0.0;
    trace.t1 = 0.0;
    trace.center = vec3(0.0);
    vec4 centerData = global.planetAtmosphereCenter[index];
    vec4 params = global.planetAtmosphereParams[index];
    trace.center = centerData.xyz;
    float outer = centerData.w;
    float inner = params.x;
    float intensity = params.y;
    if (!(outer > inner) || intensity <= 0.0) return trace;
    float centerDistanceSq = dot(trace.center, trace.center);
    float b = dot(trace.center, direction);
    float disc = b * b - (centerDistanceSq - outer * outer);
    if (disc <= 0.0) return trace;
    float root = sqrt(disc);
    float t0 = max(0.0, b - root);
    float t1 = b + root;
    if (t1 <= t0) return trace;
    if (centerDistanceSq > inner * inner) {
        float innerDisc = b * b - (centerDistanceSq - inner * inner);
        if (innerDisc > 0.0) {
            float innerNear = b - sqrt(innerDisc);
            if (innerNear > t0) t1 = min(t1, innerNear);
        }
    }
    if (t1 <= t0) return trace;
    trace.hit = true;
    trace.t0 = t0;
    trace.t1 = t1;
    return trace;
}

float atmosphereStarVisibility(int index, vec3 direction, vec3 toSun) {
    AtmosphereTrace trace = tracePlanetAtmosphere(index, direction);
    if (!trace.hit) return 1.0;
    vec4 params = global.planetAtmosphereParams[index];
    float outer = global.planetAtmosphereCenter[index].w;
    float inner = params.x;
    float pathRatio = (trace.t1 - trace.t0) / max(outer - inner, 1e-3);
    float density = 1.0 - exp(-max(pathRatio, 0.0) * 0.9);
    vec3 mid = direction * (0.5 * (trace.t0 + trace.t1));
    vec3 relative = mid - trace.center;
    vec3 localUp = relative / max(length(relative), 1e-4);
    float daylight = smoothstep(-0.35, 0.25, dot(localUp, toSun));
    return mix(1.0, 0.04, daylight) * exp(-density * 1.6);
}

vec3 applyPlanetAtmospheres(vec3 color, vec3 direction) {
    const int planetCount = int(global.skyStarMap.z + 0.5);
    float sunLength = length(global.sunDirection.xyz);
    vec3 toSun = sunLength > 1e-5 ? -global.sunDirection.xyz / sunLength : vec3(0.0, 0.0, 1.0);
    float sunPower = clamp(max(global.sunDirection.w, 0.0), 0.0, 2.0);
    for (int i = 0; i < planetCount; ++i) {
        AtmosphereTrace trace = tracePlanetAtmosphere(i, direction);
        if (!trace.hit) continue;
        vec4 params = global.planetAtmosphereParams[i];
        vec3 center = trace.center;
        float outer = global.planetAtmosphereCenter[i].w;
        float inner = params.x;
        float intensity = params.y;
        float mie = params.z;
        float pathRatio = (trace.t1 - trace.t0) / max(outer - inner, 1e-3);
        float density = 1.0 - exp(-max(pathRatio, 0.0) * 0.9);
        vec3 mid = direction * (0.5 * (trace.t0 + trace.t1));
        vec3 relative = mid - center;
        vec3 localUp = relative / max(length(relative), 1e-4);
        float sunElevation = dot(localUp, toSun);
        float daylight = smoothstep(-0.35, 0.25, sunElevation);
        float forward = max(dot(direction, toSun), 0.0);
        vec3 rayleigh = global.planetAtmosphereRayleigh[i].rgb * intensity;
        vec3 scatter = rayleigh * density * (0.75 + 0.25 * forward);
        scatter += global.sunColor.rgb * (mie * intensity * density *
            (pow(forward, 8.0) * 2.0 + 0.12));
        scatter *= mix(0.18, 1.0, daylight) * sunPower;
        vec3 transmittance = exp(-rayleigh * density * 0.6);
        color = color * transmittance + scatter;
    }
    return color;
}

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
        if (global.skyStarMap.x > 0.5) {
            float starVisibility = 1.0;
            const int planetCount = int(global.skyStarMap.z + 0.5);
            float sunLength = length(global.sunDirection.xyz);
            vec3 toSun = sunLength > 1e-5 ? -global.sunDirection.xyz / sunLength : vec3(0.0, 0.0, 1.0);
            for (int i = 0; i < planetCount; ++i)
                starVisibility *= atmosphereStarVisibility(i, viewDir, toSun);
            skyColor += proceduralStarMap(viewDir) * global.skyStarMap.y * starVisibility;
        }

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

    skyColor = applyPlanetAtmospheres(skyColor, viewDir);
    vec3 color = mix(skyColor, global.fogColor.rgb, skylineHaze(viewDir.z));
    if (auxiliaryView) color = auxiliaryDisplay(color, global.params.zw);
    outColor = vec4(color, 1.0);
}
struct AreaLight {
    vec4 center;
    vec4 rightAndHalfWidth;
    vec4 upAndHalfHeight;
    vec4 colorAndIntensity;
    vec4 influence;
};

#ifndef MATERIAL_STUDIO
#include "spot_cone.glsl"

struct PointLight {
    vec4 positionAndRadius;
    vec4 colorAndIntensity;
};

struct AmbientProbe {
    vec4 centerAndBlend;
    vec4 halfSizeAndReflection;
    vec4 tintAndIntensity;
    vec4 inverseRotation;
};

struct WeatherShelter {
    vec4 center;
    vec4 halfSize;
    vec4 inverseRotation;
};

layout(set = 0, binding = 3) uniform GlobalUniforms {
    mat4 viewProj;
    mat4 view;
    mat4 proj;
    mat4 lightSpaceMatrices[4];
    vec4 cascadeSplits;
    vec4 cameraPos;
    vec4 sunDirection;
    vec4 sunColor;
    vec4 params;
    vec4 fogColor;
    vec4 fogParams;
    vec4 skyColor;
    vec4 groundColor;
    vec4 pointLightParams;
    PointLight pointLights[64];
    vec4 fogOfWarParams;
    vec4 fogClearSources[64];
    SpotCone spotCones[64];
    vec4 areaLightParams;
    AreaLight areaLights[16];
    mat4 areaShadowMatrices[16];
    vec4 ambientProbeParams; // probe count, shelter count, rain intensity, native SSR
    AmbientProbe ambientProbes[8];
    WeatherShelter weatherShelters[8];
    vec4 cloudAtlas;      // camera-relative heights (low/mid/high), active layer bitmask
    vec4 cloudAtmosphere; // X wind phase, cloud type (-1 when inactive), twilight, daylight
    vec4 cloudDeck; // Y wind phase, size, amount, relative height
    vec4 cloudUp; // xyz = local cloud/planet up, w = 0 flat or 2 planet-spherical
    vec4 cloudTangent; // xyz = cloud chart x axis
    vec4 cloudBitangent; // xyz = cloud chart y axis
    uvec4 lightingDiagnostics; // x = lighting debug view, y = auxiliary PSX display effects
    vec4 groveWind; // xy = world wind direction, z = steady bend radians, w = gust bend radians
    vec4 groveWindParams; // x = gust frequency, y = flutter frequency, z = flutter amplitude, w = enabled
    vec4 groveCameraOriginHigh; // power-of-two aligned world anchor base for resident instances
    vec4 groveCameraOriginLow; // camera world position relative to groveCameraOriginHigh
    vec4 skyStarMap; // x = enabled, y = intensity, z = planet atmosphere count
    vec4 planetAtmosphereCenter[4]; // xyz = center camera-relative, w = outer radius
    vec4 planetAtmosphereParams[4]; // x = inner radius, y = intensity, z = mie, w = unused
    vec4 planetAtmosphereRayleigh[4]; // rgb = rayleigh coefficients, w = unused
} global;

vec3 volumeLocalOffset(vec3 delta, vec4 q) {
    return delta + 2.0 * cross(q.xyz, cross(q.xyz, delta) + q.w * delta);
}

float probeInset(AmbientProbe probe, vec3 position) {
    vec3 local = volumeLocalOffset(position - probe.centerAndBlend.xyz, probe.inverseRotation);
    vec3 edge = probe.halfSizeAndReflection.xyz - abs(local);
    return min(edge.x, min(edge.y, edge.z));
}

bool weatherSheltered(vec3 position) {
    for (int i = 0; i < int(global.ambientProbeParams.y); ++i) {
        WeatherShelter shelter = global.weatherShelters[i];
        vec3 local = volumeLocalOffset(position - shelter.center.xyz, shelter.inverseRotation);
        if (all(lessThanEqual(abs(local), shelter.halfSize.xyz))) return true;
    }
    return false;
}
#endif

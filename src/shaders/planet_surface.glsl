#ifndef PLANET_SURFACE_GLSL
#define PLANET_SURFACE_GLSL

float planetHash31(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return fract((p.x + p.y) * p.z);
}

float planetValueNoise(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = planetHash31(i + vec3(0.0, 0.0, 0.0));
    float n100 = planetHash31(i + vec3(1.0, 0.0, 0.0));
    float n010 = planetHash31(i + vec3(0.0, 1.0, 0.0));
    float n110 = planetHash31(i + vec3(1.0, 1.0, 0.0));
    float n001 = planetHash31(i + vec3(0.0, 0.0, 1.0));
    float n101 = planetHash31(i + vec3(1.0, 0.0, 1.0));
    float n011 = planetHash31(i + vec3(0.0, 1.0, 1.0));
    float n111 = planetHash31(i + vec3(1.0, 1.0, 1.0));
    float nx00 = mix(n000, n100, f.x);
    float nx10 = mix(n010, n110, f.x);
    float nx01 = mix(n001, n101, f.x);
    float nx11 = mix(n011, n111, f.x);
    return mix(mix(nx00, nx10, f.y), mix(nx01, nx11, f.y), f.z);
}

float planetFbm(vec3 p) {
    float sum = 0.0;
    float amplitude = 0.5;
    for (int i = 0; i < 3; ++i) {
        sum += amplitude * planetValueNoise(p);
        p = p * 2.03 + vec3(13.1, 7.7, 5.3);
        amplitude *= 0.5;
    }
    return sum / 0.875;
}

struct PlanetSurfaceSample {
    vec3 albedo;
    vec3 normal;
    float roughness;
    float rockWeight;
    float highlandWeight;
};

PlanetSurfaceSample evaluatePlanetSurface(EntityData ent, vec3 planetLocalPos,
                                          vec3 worldPos, vec3 worldNormal,
                                          vec3 baseAlbedo, float baseRoughness) {
    const float radius = max(ent.sphereBounds.w, 1.0);
    const float amplitude = max(ent.sphereBounds.x, 1.0);
    const float detail = clamp(ent.sphereBounds.y, 0.0, 2.0);
    const float seed = ent.planetCenter.w;
    const vec3 seedOffset = vec3(seed * 17.13, seed * 29.71, seed * 43.19);

    const float localRadius = length(planetLocalPos);
    vec3 localUp = localRadius > 1e-5 ? planetLocalPos / localRadius : vec3(0.0, 1.0, 0.0);
    vec3 worldUp = worldPos - ent.planetCenter.xyz;
    worldUp = dot(worldUp, worldUp) > 1e-8 ? normalize(worldUp) : vec3(0.0, 0.0, 1.0);

    const vec3 q = planetLocalPos / radius;
    const float broad = planetFbm(q * 6.0 + seedOffset);
    const float mid = planetFbm(q * 19.0 - seedOffset * 1.31);
    const float fine = planetFbm(q * 67.0 + seedOffset * 0.73);

    const float altitude = clamp((localRadius - radius) / amplitude, -0.35, 1.25);
    const float slope = clamp(1.0 - dot(normalize(worldNormal), worldUp), 0.0, 1.0);
    const float rockWeight = smoothstep(0.24, 0.60, slope + (mid - 0.5) * 0.30);
    const float highlandWeight = smoothstep(0.56, 0.86, altitude + (broad - 0.5) * 0.16)
        * (1.0 - rockWeight * 0.55);

    vec3 low = baseAlbedo * mix(0.84, 1.12, broad);
    low *= mix(0.88, 1.10, fine);
    vec3 rock = ent.planetRockColor.rgb * mix(0.78, 1.20, mid);
    vec3 high = ent.planetHighColor.rgb * mix(0.86, 1.10, fine);

    vec3 color = mix(low, rock, clamp(rockWeight * (0.35 + detail * 0.85), 0.0, 1.0));
    color = mix(color, high, clamp(highlandWeight * (0.25 + detail * 0.95), 0.0, 1.0));
    color *= mix(0.90, 1.0, smoothstep(-0.20, 0.20, altitude));

    // Procedural micro-relief from the gradient of the detail FBM. The
    // gradient is projected into the local tangent plane and rotated into
    // world space by the chunk frame's rotation.
    const vec3 detailCoord = q * 67.0 + seedOffset * 0.73;
    const float eps = 0.018;
    const float n0 = planetFbm(detailCoord);
    const vec3 gradient = vec3(
        planetFbm(detailCoord + vec3(eps, 0.0, 0.0)) - n0,
        planetFbm(detailCoord + vec3(0.0, eps, 0.0)) - n0,
        planetFbm(detailCoord + vec3(0.0, 0.0, eps)) - n0);
    vec3 localGradient = gradient - localUp * dot(gradient, localUp);
    vec3 worldGradient = entityRotation(ent.rot.xyz) * localGradient;
    vec3 normal = normalize(worldNormal + worldGradient * detail * 3.0);

    float rough = clamp(baseRoughness + rockWeight * 0.03 + (fine - 0.5) * 0.04 * detail,
        0.04, 1.0);
    return PlanetSurfaceSample(color, normal, rough, rockWeight, highlandWeight);
}

#endif

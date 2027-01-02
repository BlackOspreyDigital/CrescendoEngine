#ifndef PLANET_ATMOSPHERE_GLSL
#define PLANET_ATMOSPHERE_GLSL
// Shared analytic planet-atmosphere radiance for the procedural sky and
// material environment lighting. The planet records are camera-relative.

struct AtmosphereTrace {
    bool hit;
    float t0;
    float t1;
    vec3 center;
};

AtmosphereTrace tracePlanetAtmosphere(int index, vec3 origin, vec3 direction) {
    AtmosphereTrace trace;
    trace.hit = false;
    trace.t0 = 0.0;
    trace.t1 = 0.0;
    trace.center = vec3(0.0);
    vec4 centerData = global.planetAtmosphereCenter[index];
    vec4 params = global.planetAtmosphereParams[index];
    trace.center = centerData.xyz - origin;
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

bool planetAtmosphereActive() {
    const int planetCount = int(global.skyStarMap.z + 0.5);
    for (int i = 0; i < planetCount; ++i) {
        if (global.planetAtmosphereParams[i].y > 0.0) return true;
    }
    return false;
}

vec3 planetAtmosphereUp() {
    if (global.cloudUp.w > 0.5 && dot(global.cloudUp.xyz, global.cloudUp.xyz) > 0.25)
        return normalize(global.cloudUp.xyz);
    const int planetCount = int(global.skyStarMap.z + 0.5);
    if (planetCount > 0) {
        vec3 toOrigin = -global.planetAtmosphereCenter[0].xyz;
        float lengthSq = dot(toOrigin, toOrigin);
        if (lengthSq > 1e-8) return toOrigin * inversesqrt(lengthSq);
    }
    return vec3(0.0, 0.0, 1.0);
}

vec3 proceduralSkyBaseColor(vec3 direction, vec3 up) {
    vec3 skyColor = global.skyColor.rgb;
    vec3 horizon = global.groundColor.rgb;
    float sunLength = length(global.sunDirection.xyz);
    vec3 toSun = sunLength > 1e-5 ? -global.sunDirection.xyz / sunLength : vec3(0.0, 0.0, 1.0);
    float sunDot = max(dot(direction, toSun), 0.0);
    float elevation = max(dot(direction, up), 0.0);
    float twilight = global.cloudAtmosphere.z;
    horizon = mix(horizon, horizon * 0.54, twilight * (1.0 - sunDot));
    return mix(horizon, skyColor, mix(elevation, smoothstep(0.0, 0.58, elevation), twilight));
}

vec3 applyPlanetAtmospheres(vec3 color, vec3 origin, vec3 direction) {
    const int planetCount = int(global.skyStarMap.z + 0.5);
    float sunLength = length(global.sunDirection.xyz);
    vec3 toSun = sunLength > 1e-5 ? -global.sunDirection.xyz / sunLength : vec3(0.0, 0.0, 1.0);
    float sunPower = clamp(max(global.sunDirection.w, 0.0), 0.0, 2.0);
    for (int i = 0; i < planetCount; ++i) {
        AtmosphereTrace trace = tracePlanetAtmosphere(i, origin, direction);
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

// Environment/reflection rays below the local horizon see ground, not the
// atmosphere above the observer.
vec3 applyPlanetAtmosphereToSky(vec3 color, vec3 origin, vec3 direction, vec3 up) {
    if (!planetAtmosphereActive()) return color;
    float skyMask = smoothstep(-0.05, 0.15, dot(direction, up));
    if (skyMask <= 0.0) return color;
    return mix(color, applyPlanetAtmospheres(color, origin, direction), skyMask);
}

vec3 samplePlanetAtmosphereAmbient(vec3 origin, vec3 normal, vec3 up) {
    vec3 reference = abs(dot(normal, up)) < 0.99 ? up
        : (abs(up.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0));
    vec3 tangent = normalize(cross(reference, normal));
    vec3 bitangent = cross(normal, tangent);
    const int sampleCount = 6;
    const float goldenAngle = 2.399963229728653;
    vec3 sum = vec3(0.0);
    for (int i = 0; i < sampleCount; ++i) {
        // Cosine-weighted hemisphere quadrature: the average sky radiance is
        // the diffuse irradiance already divided by PI.
        float u = (float(i) + 0.5) / float(sampleCount);
        float radius = sqrt(u);
        float angle = float(i) * goldenAngle;
        vec3 direction = normalize(
            tangent * (radius * cos(angle)) +
            bitangent * (radius * sin(angle)) +
            normal * sqrt(max(1.0 - u, 0.0)));
        vec3 radiance = proceduralSkyBaseColor(direction, up);
        sum += applyPlanetAtmosphereToSky(radiance, origin, direction, up);
    }
    return sum / float(sampleCount);
}
#endif

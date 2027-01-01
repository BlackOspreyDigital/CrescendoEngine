struct GroveWindResult {
    vec3 position;
    mat3 frame;
};

mat3 groveRotation(vec3 axis, float angle) {
    const float c = cos(angle);
    const float s = sin(angle);
    const float t = 1.0 - c;
    return mat3(
        t * axis.x * axis.x + c,       t * axis.x * axis.y + s * axis.z, t * axis.x * axis.z - s * axis.y,
        t * axis.x * axis.y - s * axis.z, t * axis.y * axis.y + c,       t * axis.y * axis.z + s * axis.x,
        t * axis.x * axis.z + s * axis.y, t * axis.y * axis.z - s * axis.x, t * axis.z * axis.z + c);
}

float groveGustField(vec2 worldXY, float time, float frequency) {
    const float twoPi = 6.283185307179586;
    const float cycle = time * twoPi * frequency;
    // Spatial wavelengths of roughly 45-110 m keep gust fronts coherent across neighboring trees.
    const float broad = dot(worldXY, vec2(0.085, 0.062));
    const float cross = dot(worldXY, vec2(-0.137, 0.091));
    const float fine = dot(worldXY, vec2(0.23, -0.17));
    return 0.55 * sin(cycle + broad) +
        0.30 * sin(cycle * 0.61 + cross + 1.3) +
        0.15 * sin(cycle * 1.37 + fine + 2.1);
}

GroveWindResult groveApplyWind(vec3 inPosition, float windWeight, float phaseRadians, float stiffness, mat4 model) {
    GroveWindResult result;
    result.position = inPosition;
    result.frame = mat3(1.0);
    if (global.groveWindParams.w < 0.5 || windWeight <= 0.0) return result;

    vec3 worldWind = vec3(global.groveWind.xy, 0.0);
    if (dot(worldWind, worldWind) < 1e-8) return result;
    worldWind = normalize(worldWind);
    const mat3 linear = mat3(model);
    // Model local +Z is the placement up axis. Project the global wind vector
    // into the placement tangent plane so planet orientations bend across the
    // surface instead of around an implicit world-Z trunk axis. For legacy
    // Z-up placements this is identical to the previous world-XY wind.
    vec3 placementUp = linear * vec3(0.0, 0.0, 1.0);
    if (dot(placementUp, placementUp) < 1e-12) placementUp = vec3(0.0, 0.0, 1.0);
    else placementUp = normalize(placementUp);
    vec3 tangentWind = worldWind - placementUp * dot(worldWind, placementUp);
    if (dot(tangentWind, tangentWind) < 1e-8) return result;
    worldWind = normalize(tangentWind);
    vec3 localWind = inverse(linear) * worldWind;
    localWind.z = 0.0;
    if (dot(localWind, localWind) < 1e-8) return result;
    localWind = normalize(localWind);

    const vec3 up = vec3(0.0, 0.0, 1.0);
    vec3 axis = cross(up, localWind);
    const float axisLength = length(axis);
    if (axisLength < 1e-5) return result;
    axis /= axisLength;

    const float time = global.skyColor.w;
    const float stiffnessScale = 1.0 / clamp(stiffness, 0.25, 4.0);
    // Anchor the trunk at the authored tree base even if a source attr has residual weight there.
    const float anchor = smoothstep(0.0, 0.28, max(inPosition.z, 0.0));
    const float weighted = windWeight * anchor * stiffnessScale;
    if (weighted <= 1e-6) return result;

    const vec3 treeWorld = model[3].xyz + global.cameraPos.xyz;
    const float gustWave = 0.5 + 0.5 * groveGustField(treeWorld.xy + inPosition.xy * 0.08, time,
        global.groveWindParams.x);
    const float branchWeight = smoothstep(0.08, 0.65, windWeight);
    const float bendAngle = clamp(weighted * (global.groveWind.z + global.groveWind.w * gustWave), -1.2, 1.2);
    const mat3 bend = groveRotation(axis, bendAngle);
    const vec3 bentPosition = bend * inPosition;

    // Secondary branch sway follows the trunk bend but moves out of phase with leaf flutter.
    const float swayPhase = phaseRadians * 0.5 + time * 6.283185307179586 * global.groveWindParams.x * 0.83 +
        treeWorld.x * 0.035 + treeWorld.y * 0.027 + inPosition.z * 0.18;
    const float swayAmount = sin(swayPhase) * 0.12 * bendAngle * (0.35 + 0.65 * branchWeight) / stiffness;
    const mat3 sway = groveRotation(axis, swayAmount);

    const float flutterTime = time * 6.283185307179586 * global.groveWindParams.y + phaseRadians;
    const float flutterWave = sin(flutterTime + inPosition.x * 3.7 + inPosition.y * 2.9 + inPosition.z * 2.1);
    const float flutterCross = cos(flutterTime * 1.31 + inPosition.x * 2.2 - inPosition.y * 3.4);
    const float flutterAmplitude = global.groveWindParams.z * weighted * (0.35 + 0.65 * branchWeight);
    const vec3 flutterDir = localWind;
    const vec3 sideDir = cross(up, flutterDir);
    const vec3 flutterOffset = (flutterDir * flutterWave + sideDir * flutterCross * 0.35) * flutterAmplitude;
    const float flutterAngle = flutterWave * weighted * 0.18 * (0.35 + 0.65 * branchWeight);
    const mat3 flutter = groveRotation(axis, flutterAngle);

    result.frame = flutter * sway * bend;
    result.position = sway * bentPosition + flutterOffset;
    return result;
}

struct CloudLobe {
    vec2 position;
    float coverage;
    float body;
};

vec2 cloudLobePhase(float seed) {
    return fract(seed * vec2(19.37, 71.47)) * 6.283185;
}

mat2 cloudHeading(vec2 phase, float roll) {
    float angle = phase.x + roll;
    float s = sin(angle);
    float c = cos(angle);
    return mat2(c, s, -s, c);
}

float cloudHalfDepth(vec2 halfSize) {
    // A thin lobe can still cover a broad area when seen from above.
    return mix(halfSize.x, halfSize.y, 0.25);
}

CloudLobe cloudLobeShape(vec2 local, vec2 phase) {
    // Warp the interior without letting the lobe touch the rectangular sprite edges.
    vec2 warp = sin(local.yx * vec2(6.0, 7.0) + phase) * vec2(0.18, 0.16);
    vec2 p = local + warp * (1.0 - abs(local));
    vec2 a = abs(p);
    float facet = max(max(a.x, a.y), dot(a, vec2(0.7071)));
    float profile = mix(dot(p, p), facet * facet, 0.25);
    return CloudLobe(p, 1.0 - smoothstep(0.24, 0.94, profile),
                     smoothstep(-0.75, 0.65, p.y + 0.30 * warp.y));
}

float cloudLobeAlpha(CloudLobe lobe, float opacity) {
    return opacity * lobe.coverage * mix(0.78, 1.0, lobe.body);
}

vec3 cloudLobeColor(CloudLobe lobe, vec3 baseTint, vec2 lobeSun, vec3 sunlight,
                    float forwardLight, vec2 twilightDaylight) {
    float lit = smoothstep(-0.42, 0.63, dot(lobe.position, lobeSun) + lobe.position.y * 0.33);
    float rim = 4.0 * lobe.coverage * (1.0 - lobe.coverage);
    vec3 tint = baseTint * (0.57 + 0.18 * lobe.body + sunlight * (0.26 * lit + 0.14 * forwardLight * rim));
    if (twilightDaylight.y >= 0.0) {
        vec3 night = baseTint * vec3(0.039, 0.036, 0.078) * mix(0.75, 1.0, lobe.body);
        vec3 sunset = mix(vec3(0.35, 0.17, 0.24), vec3(1.03, 0.50, 0.30), forwardLight);
        tint = mix(night, tint, twilightDaylight.y);
        tint = mix(tint, baseTint * sunset * mix(0.62, 1.0, lit), twilightDaylight.x);
    }
    return tint;
}

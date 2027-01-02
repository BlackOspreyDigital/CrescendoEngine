float overcastNoise(vec2 p, float period) {
    vec2 cell = floor(p);
    vec2 f = smoothstep(vec2(0), vec2(1), fract(p));
    vec4 x = mod(cell.x + vec4(0, 1, 0, 1), period);
    vec4 y = cell.y + vec4(0, 0, 1, 1);
    vec4 shade = fract(sin(x * 127.1 + y * 311.7) * 43758.5453);
    return mix(mix(shade.x, shade.y, f.x), mix(shade.z, shade.w, f.x), f.y);
}

vec2 cloudSheetCoordinates(vec3 dir, vec3 up) {
    vec3 u = abs(up.z) > 0.999 ? vec3(1.0, 0.0, 0.0) : normalize(cross(vec3(0.0, 0.0, 1.0), up));
    vec3 v = normalize(cross(up, u));
    return vec2(dot(dir, u), dot(dir, v));
}

vec3 overcastSheet(vec3 sky, vec3 dir, float sunFacing, vec4 atmosphere, vec4 deck, vec3 up) {
    if (deck.z == 0.0) return sky;
    const float elevation = dot(dir, up);
    vec2 uv = cloudSheetCoordinates(dir, up) * ((0.42 * deck.w) / ((max(elevation, 0.0) + 0.22) * deck.y)) - vec2(atmosphere.x, deck.x);
    float density = 0.66 * overcastNoise(uv * vec2(2, 4), 16.0)
                  + 0.24 * overcastNoise(uv * vec2(4, 9), 32.0)
                  + 0.10 * overcastNoise(uv * vec2(8, 18), 64.0);
    vec3 tint = vec3(0.58, 0.65, 0.73);
    if (atmosphere.w >= 0.0) {
        tint = mix(vec3(0.019, 0.023, 0.041), tint, atmosphere.w);
        tint = mix(tint, vec3(0.34, 0.22, 0.23) * (0.8 + 0.45 * sunFacing), atmosphere.z);
    }
    bool storm = int(atmosphere.y) == 5;
    float shade = storm ? mix(0.14, 0.48, density) : mix(0.36, 0.79, density);
    return mix(sky, tint * shade, smoothstep(-0.04, 0.16, elevation) * 0.98 * deck.z);
}

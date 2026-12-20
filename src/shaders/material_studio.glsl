layout(std140, set = 0, binding = 3) uniform StudioCamera {
    mat4 viewProj;
    vec4 cameraPos; // w: reciprocal target size
} global;

const vec3 studioSky = vec3(0.48, 0.52, 0.62);
const vec3 studioGround = vec3(0.16, 0.14, 0.13);

vec3 studioBackdrop(vec2 uv, float blur) {
    vec2 offset = (uv - vec2(0.5, 0.37)) * vec2(1.05, 0.86);
    float vignette = 1.0 - smoothstep(0.0, 0.68, length(offset));
    // Soft neutral panels provide an edge that can be seen through transmissive materials.
    float panel = 1.0 - smoothstep(0.10, 0.15 + blur * 0.32, abs(uv.x - 0.44));
    return mix(vec3(0.018, 0.022, 0.028), vec3(0.060, 0.069, 0.085), vignette)
        + vec3(0.025, 0.027, 0.029) * panel * vignette * (1.0 - blur * 0.6);
}

vec3 studioDisplay(vec3 radiance) {
    // Display-referred linear RGB: the sRGB preview attachment encodes on write.
    return 1.0 - exp(-max(radiance, vec3(0.0)));
}

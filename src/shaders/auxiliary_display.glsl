vec3 auxiliaryToSrgb(vec3 color) {
    return mix(12.92 * color, 1.055 * pow(color, vec3(1.0 / 2.4)) - 0.055,
        greaterThan(color, vec3(0.0031308)));
}

vec3 auxiliaryToLinear(vec3 color) {
    return mix(color / 12.92, pow((color + 0.055) / 1.055, vec3(2.4)),
        greaterThan(color, vec3(0.04045)));
}

// The auxiliary uniform packet uses global.params.zw for exposure and gamma.
// global.lightingDiagnostics.y carries the project PSX profile's dither/5-bit flags.
vec3 auxiliaryDisplay(vec3 radiance, vec2 exposureGamma) {
    vec3 toneMapped = vec3(1.0) - exp(-max(radiance, 0.0) * exposureGamma.x);
    vec3 color = pow(toneMapped, vec3(1.0 / exposureGamma.y));
    const uint retroEffects = global.lightingDiagnostics.y;
    if (retroEffects != 0u) {
        vec3 displayColor = auxiliaryToSrgb(clamp(color, 0.0, 1.0));
        if ((retroEffects & 1u) != 0u) {
            const float bayer[16] = float[](0, 8, 2, 10, 12, 4, 14, 6,
                                           3, 11, 1, 9, 15, 7, 13, 5);
            const ivec2 pixel = ivec2(gl_FragCoord.xy) % 4;
            displayColor += ((bayer[pixel.y * 4 + pixel.x] + 0.5) / 16.0 - 0.5) / 31.0;
        }
        displayColor = clamp(displayColor, 0.0, 1.0);
        if ((retroEffects & 2u) != 0u) displayColor = floor(displayColor * 31.0 + 0.5) / 31.0;
        // The sRGB target encodes this linear value back to the quantized display color.
        color = auxiliaryToLinear(displayColor);
    }
    return color;
}

#version 450

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;

layout(binding = 0) uniform sampler2D sceneTex;
layout(binding = 1) uniform sampler2D bloomTex;

// Make sure your push constants match the C++ struct!
layout(push_constant) uniform Params {
    float exposure;
    float gamma;
    float bloomStrength;
    float bloomThreshold;
    float blurRadius;
    float ssaoUVScale; 
    uint retroEffects;
    uint lightingDebug;
} params;

vec3 toSrgb(vec3 color) {
    return mix(12.92 * color, 1.055 * pow(color, vec3(1.0 / 2.4)) - 0.055,
        greaterThan(color, vec3(0.0031308)));
}

vec3 toLinear(vec3 color) {
    return mix(color / 12.92, pow((color + 0.055) / 1.055, vec3(2.4)),
        greaterThan(color, vec3(0.04045)));
}

void main() {
    vec3 color = texture(sceneTex, fragUV).rgb;
    if (params.lightingDebug != 0u) {
        outColor = vec4(clamp(color, 0.0, 1.0), 1.0);
        return;
    }

    vec2 texelSize = 1.0 / textureSize(bloomTex, 0);
    vec3 bloom = vec3(0.0);

    // 5x5 Gaussian weights
    float weights[5] = float[](0.06136, 0.24477, 0.38774, 0.24477, 0.06136);

    for (int x = -2; x <= 2; x++) {
        for (int y = -2; y <= 2; y++) {
            vec2 offset = vec2(float(x), float (y)) * texelSize * max(params.blurRadius, 0.1);
            float weight = weights[x + 2] * weights[y + 2];
            bloom += texture(bloomTex, fragUV + offset).rgb * weight;
        }
    }
    
    // Mix the Bloom
    color += bloom * params.bloomStrength;

    // Basic Tone Mapping & Gamma Correction
    color = vec3(1.0) - exp(-max(color, 0.0) * params.exposure);
    color = pow(color, vec3(1.0 / params.gamma));

    if (params.retroEffects != 0u) {
        vec3 displayColor = toSrgb(clamp(color, 0.0, 1.0));
        if ((params.retroEffects & 1u) != 0u) {
            const float bayer[16] = float[](0, 8, 2, 10, 12, 4, 14, 6,
                                           3, 11, 1, 9, 15, 7, 13, 5);
            ivec2 pixel = ivec2(gl_FragCoord.xy) % 4;
            displayColor += ((bayer[pixel.y * 4 + pixel.x] + 0.5) / 16.0 - 0.5) / 31.0;
        }
        displayColor = clamp(displayColor, 0.0, 1.0);
        if ((params.retroEffects & 2u) != 0u) displayColor = floor(displayColor * 31.0 + 0.5) / 31.0;
        // The final attachment encodes sRGB on write.
        color = toLinear(displayColor);
    }

    outColor = vec4(color, 1.0);
}
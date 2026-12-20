#version 450

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(binding = 0) uniform sampler2D sourceTexture;
layout(push_constant) uniform Preview {
    uint channel; // 0 = RGB, 1..4 = R/G/B/A
    uint flags;   // Color RGB, sRGB source, sRGB swapchain
    int mip;      // -1 = automatic thumbnail sampling
} preview;

vec3 toSrgb(vec3 value) {
    return mix(1.055 * pow(max(value, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055,
               12.92 * value, lessThanEqual(value, vec3(0.0031308)));
}

vec3 fromSrgb(vec3 value) {
    return mix(pow((value + 0.055) / 1.055, vec3(2.4)),
               value / 12.92, lessThanEqual(value, vec3(0.04045)));
}

void main() {
    bool color = preview.channel == 0u && (preview.flags & 1u) != 0u;
    bool sourceSrgb = (preview.flags & 2u) != 0u;
    bool targetSrgb = (preview.flags & 4u) != 0u;
    vec3 result;
    if (color) {
        // Same as the material: Vulkan decodes sRGB color views, not UNORM views.
        result = preview.mip < 0 ? texture(sourceTexture, uv).rgb : textureLod(sourceTexture, uv, float(preview.mip)).rgb;
        if (!targetSrgb) result = toSrgb(result);
    } else {
        // Fetch a real texel: averaging decoded samples would change the stored data.
        int mip = max(preview.mip, 0);
        ivec2 size = textureSize(sourceTexture, mip);
        vec4 texel = texelFetch(sourceTexture, min(ivec2(uv * vec2(size)), size - 1), mip);
        if (sourceSrgb && preview.channel != 4u) texel.rgb = toSrgb(texel.rgb);
        result = preview.channel == 0u ? texel.rgb : vec3(texel[preview.channel - 1u]);
        // Keep raw code values, including alpha, as display brightness after presentation.
        if (targetSrgb) result = fromSrgb(result);
    }
    outColor = vec4(result, 1.0);
}

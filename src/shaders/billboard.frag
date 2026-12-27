#version 450

layout(location = 0) in vec2 local;
layout(location = 1) flat in vec4 tint;
layout(location = 2) in vec2 uv;
layout(set = 0, binding = 0) uniform sampler2D textures[100];
layout(push_constant) uniform BillboardMaterial {
    uint textureIndex;
    float intensity;
} material;
layout(location = 0) out vec4 hdrColor;

void main() {
    if (material.textureIndex == 0) {
        float coverage = 1.0 - smoothstep(0.0, 1.0, dot(local, local));
        hdrColor = vec4(tint.rgb, clamp(tint.a, 0.0, 1.0) * coverage);
    } else {
        vec4 sampleColor = texture(textures[material.textureIndex], uv);
        hdrColor = vec4(tint.rgb * sampleColor.rgb * material.intensity,
                        clamp(tint.a, 0.0, 1.0) * sampleColor.a);
    }
}

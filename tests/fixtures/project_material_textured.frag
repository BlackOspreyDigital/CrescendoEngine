#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 hdr;
layout(set = 0, binding = 0) uniform sampler2D baseTexture;
layout(set = 0, binding = 1) uniform sampler2D maskTexture;
layout(push_constant) uniform ProjectDraw {
    mat4 clipFromLocal;
    uvec4 params[4];
} draw;
void main() {
    vec4 color = texture(baseTexture, uv) * texture(maskTexture, uv);
    color.rgb *= uintBitsToFloat(draw.params[0].x);
    hdr = color;
}

#version 450
layout(location = 0) out vec4 hdr;
layout(push_constant) uniform ProjectDraw {
    mat4 clipFromLocal;
    uvec4 params[4];
} draw;
void main() {
    hdr = uintBitsToFloat(draw.params[0]);
    if (hdr.a <= 0.0) discard;
}

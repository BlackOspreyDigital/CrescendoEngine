#version 450
layout(location = 0) in vec3 position;
layout(push_constant) uniform ProjectDraw {
    mat4 clipFromLocal;
    uvec4 params[4];
} draw;
void main() {
    gl_Position = draw.clipFromLocal * vec4(position, 1.0);
}

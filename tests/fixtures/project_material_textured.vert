#version 450
layout(location = 0) in vec3 position;
layout(location = 3) in vec2 texCoord;
layout(location = 0) out vec2 uv;
layout(set = 0, binding = 0) uniform sampler2D baseTexture;
layout(push_constant) uniform ProjectDraw {
    mat4 clipFromLocal;
    uvec4 params[4];
} draw;
void main() {
    float height = textureLod(baseTexture, texCoord, 0.0).r * 0.01;
    gl_Position = draw.clipFromLocal * vec4(position + vec3(0.0, 0.0, height), 1.0);
    uv = texCoord;
}

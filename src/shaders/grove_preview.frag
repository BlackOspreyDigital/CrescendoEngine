#version 450

layout(set = 0, binding = 0) uniform sampler2D texSampler[17];

layout(push_constant) uniform Constants {
    mat4 viewProj;
    vec4 cameraPos;
    vec4 baseColor;
    vec4 params;
} pc;

layout(location = 0) in vec3 fragNormal;
layout(location = 1) in vec2 fragUV;
layout(location = 2) in vec3 fragColor;

layout(location = 0) out vec4 outColor;

void main() {
    vec3 n = normalize(fragNormal);
    if (!gl_FrontFacing) n = -n;
    vec3 lightDir = normalize(vec3(0.45, -0.35, 0.82));
    float diffuse = max(dot(n, lightDir), 0.0);
    float hemisphere = 0.5 + 0.5 * n.z;
    int slot = clamp(int(pc.params.x + 0.5), 0, 16);
    vec4 texel = texture(texSampler[slot], fragUV);
    if (pc.params.z > 0.5 && texel.a < pc.params.y) discard;
    vec3 base = fragColor * texel.rgb;
    vec3 lit = base * (0.22 + 0.28 * hemisphere + 0.82 * diffuse);
    outColor = vec4(lit, 1.0);
}

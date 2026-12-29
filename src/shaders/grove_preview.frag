#version 450

layout(set = 0, binding = 0) uniform sampler2D texSampler[17];

layout(push_constant) uniform Constants {
    mat4 viewProj;
    vec4 baseColor;
    vec4 params;    // x = texture slot, y = alpha cutoff, z = flags, w = wind time
    vec4 lightDir;  // xyz = normalized light direction
    vec4 effects;   // x = wind strength, y = ambient, z = reserved, w = reserved
} pc;

layout(location = 0) in vec3 fragNormal;
layout(location = 1) in vec2 fragUV;
layout(location = 2) in vec3 fragColor;

layout(location = 0) out vec4 outColor;

void main() {
    int flags = int(pc.params.z + 0.5);
    if ((flags & 4) != 0) {
        outColor = vec4(pc.baseColor.rgb, 1.0);
        return;
    }
    vec3 n = normalize(fragNormal);
    if (!gl_FrontFacing) n = -n;
    vec3 lightDir = normalize(pc.lightDir.xyz);
    float diffuse = max(dot(n, lightDir), 0.0);
    float hemisphere = 0.5 + 0.5 * n.z;
    int slot = clamp(int(pc.params.x + 0.5), 0, 16);
    vec4 texel = texture(texSampler[slot], fragUV);
    if ((flags & 1) != 0 && texel.a < pc.params.y) discard;
    vec3 base = fragColor * texel.rgb;
    bool highlighted = (flags & 2) != 0;
    if (highlighted) base = mix(base, vec3(1.0, 0.62, 0.18), 0.38);
    float ambient = max(pc.effects.y, 0.0);
    vec3 lit = base * (ambient + 0.28 * hemisphere + 0.82 * diffuse);
    if (highlighted) lit += vec3(0.12, 0.06, 0.015);
    outColor = vec4(lit, 1.0);
}

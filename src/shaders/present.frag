#version 450

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(binding = 0) uniform sampler2D finalColor;
layout(constant_id = 0) const bool encodeSrgb = false;

void main() {
    vec3 color = texture(finalColor, uv).rgb;
    // Sampling the sRGB scene attachment decodes it. An sRGB swapchain
    // encodes on write; an UNORM swapchain needs the transfer here.
    if (encodeSrgb) {
        color = mix(12.92 * color, 1.055 * pow(color, vec3(1.0 / 2.4)) - 0.055,
                    greaterThan(color, vec3(0.0031308)));
    }
    outColor = vec4(color, 1.0);
}

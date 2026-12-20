#version 450

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outCorrection;

layout(binding = 1) uniform sampler2D normalTex;
layout(binding = 2) uniform sampler2D depthTex;
layout(binding = 3) uniform sampler2D receiverResponseTex;
layout(binding = 4) uniform sampler2D replaceableEnvironmentTex;
layout(binding = 5) uniform sampler2D traceTex;

layout(push_constant) uniform ResolveParams {
    uvec2 traceExtent;
} params;

vec4 upsampleTrace(ivec2 pixel, ivec2 fullExtent, ivec2 traceExtent) {
    if (all(equal(traceExtent, fullExtent))) return texelFetch(traceTex, pixel, 0);

    float depth = texelFetch(depthTex, pixel, 0).r;
    vec3 normal = texelFetch(normalTex, pixel, 0).xyz;
    if (depth <= 0.0 || dot(normal, normal) < 0.01) return vec4(0.0);
    normal = normalize(normal);
    vec2 tapPos = fragUV * vec2(traceExtent) - 0.5;
    ivec2 base = ivec2(floor(tapPos));
    vec2 f = fract(tapPos);
    vec4 result = vec4(0.0);
    for (int y = 0; y != 2; ++y) {
        for (int x = 0; x != 2; ++x) {
            // Clamp to the actual integer-sized trace, not half the allocated image.
            ivec2 tap = clamp(base + ivec2(x, y), ivec2(0), traceExtent - 1);
            vec4 hit = texelFetch(traceTex, tap, 0);
            if (hit.a <= 0.0) continue;
            ivec2 receiver = ivec2((vec2(tap) + 0.5) * vec2(fullExtent) / vec2(traceExtent));
            float otherDepth = texelFetch(depthTex, receiver, 0).r;
            vec3 otherNormal = texelFetch(normalTex, receiver, 0).xyz;
            if (otherDepth <= 0.0 || dot(otherNormal, otherNormal) < 0.01) continue;
            float depthWeight = 1.0 - smoothstep(0.005, 0.05, abs(depth - otherDepth) / max(depth, otherDepth));
            float normalWeight = smoothstep(0.85, 0.98, dot(normal, normalize(otherNormal)));
            vec2 bilinear = mix(1.0 - f, f, vec2(x, y));
            result += hit * (bilinear.x * bilinear.y * depthWeight * normalWeight);
        }
    }
    // Rejected taps keep the environment contribution rather than smearing a hit across an edge.
    return result;
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec3 response = texelFetch(receiverResponseTex, pixel, 0).rgb;
    if (max(max(response.r, response.g), response.b) < 0.0001) discard;
    vec4 hit = upsampleTrace(pixel, textureSize(depthTex, 0), ivec2(params.traceExtent));
    if (hit.a <= 0.0) discard;
    vec3 fallback = texelFetch(replaceableEnvironmentTex, pixel, 0).rgb;
    // Trace RGB is premultiplied. Replace only the environment energy covered by a hit.
    outCorrection = vec4(hit.rgb * response - hit.a * fallback, 0.0);
}

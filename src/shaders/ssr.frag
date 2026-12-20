#version 450

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outReflection;

layout(binding = 0) uniform sampler2D sceneColorTex;
layout(binding = 1) uniform sampler2D normalRoughnessTex;
layout(binding = 2) uniform sampler2D depthTex;
layout(binding = 3) uniform sampler2D receiverResponseTex;

layout(push_constant) uniform PushConsts {
    mat4 proj;
    mat4 view;
    mat4 invProj;
    mat4 invView;
} params;

vec3 reconstructViewPos(vec2 uv, float depth) {
    vec4 viewSpace = params.invProj * vec4(uv * 2.0 - 1.0, depth, 1.0);
    return viewSpace.xyz / viewSpace.w;
}

float readDepth(vec2 uv) {
    ivec2 size = textureSize(depthTex, 0);
    return texelFetch(depthTex, clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1), 0).r;
}

bool projectRay(vec3 position, out vec2 uv) {
    vec4 clip = params.proj * vec4(position, 1.0);
    if (clip.w <= 0.0) return false;
    vec3 ndc = clip.xyz / clip.w;
    uv = ndc.xy * 0.5 + 0.5;
    return all(greaterThanEqual(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0))) && ndc.z >= 0.0 && ndc.z <= 1.0;
}

// Positive is behind the sampled surface: view Z decreases away from the camera.
float penetration(vec3 position, vec2 uv) {
    float depth = readDepth(uv);
    return depth > 0.0 ? reconstructViewPos(uv, depth).z - position.z : -1.0;
}

void main() {
    outReflection = vec4(0.0);
    ivec2 size = textureSize(depthTex, 0);
    ivec2 pixel = ivec2(fragUV * vec2(size));
    vec3 response = texelFetch(receiverResponseTex, pixel, 0).rgb;
    if (max(max(response.r, response.g), response.b) < 0.0001) return;
    vec3 worldNormal = texelFetch(normalRoughnessTex, pixel, 0).xyz;
    if (dot(worldNormal, worldNormal) < 0.01) return;
    float depth = texelFetch(depthTex, pixel, 0).r;
    if (depth == 0.0) return;

    vec3 viewPos = reconstructViewPos((vec2(pixel) + 0.5) / vec2(size), depth);
    vec3 normal = normalize(mat3(params.view) * worldNormal);
    vec3 direction = reflect(normalize(viewPos), normal);
    vec3 origin = viewPos + normal * 0.025;
    float before = 0.0;
    float distance = 0.025;
    const float maxDistance = 15.0;

    for (int i = 0; i < 64 && distance < maxDistance; ++i) {
        vec3 position = origin + direction * distance;
        vec2 uv;
        if (!projectRay(position, uv)) return;
        if (penetration(position, uv) >= 0.0) {
            float after = distance;
            for (int step = 0; step < 7; ++step) {
                float mid = (before + after) * 0.5;
                position = origin + direction * mid;
                if (!projectRay(position, uv)) return;
                if (penetration(position, uv) >= 0.0) after = mid;
                else before = mid;
            }

            position = origin + direction * after;
            if (!projectRay(position, uv)) return;
            float error = penetration(position, uv);
            float thickness = clamp(-position.z * 0.0125, 0.02, 0.15);
            if (error < 0.0 || error >= thickness) return;

            vec2 border = min(uv, 1.0 - uv);
            float edge = smoothstep(0.0, 0.1, min(border.x, border.y));
            float agreement = 1.0 - smoothstep(0.0, thickness, error);
            float confidence = edge * agreement * (1.0 - smoothstep(maxDistance * 0.7, maxDistance, after));
            vec3 radiance = max(texture(sceneColorTex, uv).rgb, 0.0);
            outReflection = vec4(radiance * confidence, confidence);
            return;
        }
        before = distance;
        distance += min(0.025 + distance * 0.12, 0.3);
    }
}

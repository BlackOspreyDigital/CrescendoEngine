#include "cloud_atlas_layout.glsl"
#include "cloud_overcast.glsl"

layout(set = 0, binding = 11) uniform sampler2D cloudAtlasSampler;

vec4 sampleCloudTile(vec2 position, int layer, float footprint) {
    if (any(greaterThan(abs(position), vec2(cloudAtlasHalfExtent)))) return vec4(0.0);
    float mip = clamp(log2(1.0 + footprint / cloudAtlasTexelMeters), 0.0, cloudAtlasMaxMip);
    // Keep both bilinear taps and both trilinear levels inside this tile.
    float inset = 0.5 * exp2(ceil(mip)) / float(cloudAtlasTileSize);
    vec2 uv = clamp(cloudTileUV(position), vec2(inset), vec2(1.0 - inset));
    return textureLod(cloudAtlasSampler, cloudAtlasUV(uv, layer), mip);
}

vec4 traceCloudAtlas(vec3 position, vec3 ray, float spread) {
    // The scene provides a zero mask outside active procedural clouds.
    int mask = int(global.cloudAtlas.w);
    const vec3 axisX = global.cloudTangent.xyz;
    const vec3 axisY = global.cloudBitangent.xyz;
    const vec3 axisZ = global.cloudUp.xyz;
    const vec3 localPosition = vec3(dot(position, axisX), dot(position, axisY), dot(position, axisZ));
    const vec3 localRay = vec3(dot(ray, axisX), dot(ray, axisY), dot(ray, axisZ));
    if (mask == 0 || abs(localRay.z) < 0.0001) return vec4(0.0);
    float invZ = 1.0 / localRay.z;
    float projectedSpread = spread * min(abs(invZ), 4.0);

    vec4 result = vec4(0.0);
    for (int i = 0; i < cloudAtlasTileCount; ++i) {
        // Layer heights are ascending. Walk from far to near along the ray.
        int layer = localRay.z > 0.0 ? cloudAtlasTileCount - 1 - i : i;
        if ((mask & (1 << layer)) == 0) continue;
        float distance = (global.cloudAtlas[layer] - localPosition.z) * invZ;
        if (distance <= 0.0) continue;
        vec4 cloud = sampleCloudTile(localPosition.xy + localRay.xy * distance, layer, distance * projectedSpread);
        result = cloud + (1.0 - cloud.a) * result;
    }
    return result;
}

vec3 cloudReflection(vec3 sky, vec3 position, vec3 ray, float roughness, float sunFacing, vec3 up) {
    if (global.cloudAtmosphere.y < 0.0) return sky;
    if (global.cloudAtmosphere.y >= 4.0)
        sky = overcastSheet(sky, ray, sunFacing, global.cloudAtmosphere, global.cloudDeck, up);
    float spread = 0.55 * roughness * roughness;
    vec4 cloud = traceCloudAtlas(position, ray, spread);
    return cloud.rgb + (1.0 - cloud.a) * sky;
}

float cloudSunVisibility(vec3 position, vec3 toSun) {
    // A broad sampling cone softens distant penumbras. Keep some scattered sun
    // beneath even a fully opaque deck.
    return 1.0 - 0.72 * traceCloudAtlas(position, toSun, 0.13).a;
}

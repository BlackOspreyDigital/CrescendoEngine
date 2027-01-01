struct EntityData {
    vec4 pos;   // w: road asphalt or terrain dirt tile size in meters.
    vec4 rot;
    vec4 scale; // Road: w is signed course length for painted timing gates.
    vec4 sphereBounds; // xyz: terrain grass/dirt texture IDs and grass tile size. w: planet radius.
    vec4 albedoTint;
    vec4 pbrParams;
    vec4 volumeParams;
    vec4 volumeColor;
    vec4 advancedPbr;
    vec4 extendedPbr;
    vec4 alphaParams;
    vec4 volumeTextures;
    vec4 emissive;
    vec4 planetCenter;   // xyz: planet center camera-relative; w: deterministic seed phase
    vec4 planetLocal;    // xyz: chunk local center in planet-local space; w: planet amplitude
    vec4 planetRockColor; // rgb: exposed rock palette; w reserved
    vec4 planetHighColor; // rgb: highland/frost palette; w reserved
};

layout(std430, set = 0, binding = 2) readonly buffer ObjectBuffer {
    EntityData entities[];
};

// Matches CBaseEntity::AlphaMode.
const int ALPHA_LEGACY = 0;
const int ALPHA_MASK = 2;
const int ALPHA_BLEND = 3;
const int ALPHA_DEPTH_BLEND = 4;
// Treat nearly opaque mip samples as solid, allowing for block-compression rounding.
const float SOLID_ALPHA = 0.98;

#ifndef MATERIAL_TEXTURE_COUNT
#define MATERIAL_TEXTURE_COUNT 100
#endif

vec3 materialEmission(EntityData ent, sampler2D textures[MATERIAL_TEXTURE_COUNT], vec2 uv0, vec2 uv1) {
    vec3 radiance = ent.emissive.rgb;
    int textureID = int(ent.emissive.w);
    if (textureID > 0 && any(greaterThan(radiance, vec3(0.0)))) {
        vec2 uv = (int(ent.alphaParams.w) & 64) != 0 ? uv1 : uv0;
        radiance *= texture(textures[textureID], uv).rgb;
    }
    return radiance;
}

mat3 entityRotation(vec3 r) {
    vec3 c = cos(r);
    vec3 s = sin(r);
    return mat3(
        vec3(c.y * c.z, c.y * s.z, -s.y),
        vec3(c.z * s.x * s.y - c.x * s.z, c.x * c.z + s.x * s.y * s.z, c.y * s.x),
        vec3(c.x * c.z * s.y + s.x * s.z, c.x * s.y * s.z - c.z * s.x, c.x * c.y));
}

mat4 entityModel(EntityData ent) {
    mat3 r = entityRotation(ent.rot.xyz);
    return mat4(vec4(r[0] * ent.scale.x, 0.0), vec4(r[1] * ent.scale.y, 0.0),
        vec4(r[2] * ent.scale.z, 0.0), vec4(ent.pos.xyz, 1.0));
}

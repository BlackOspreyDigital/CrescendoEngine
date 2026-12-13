struct EntityData {
    vec4 pos;
    vec4 rot;
    vec4 scale;
    vec4 sphereBounds;
    vec4 albedoTint;
    vec4 pbrParams;
    vec4 volumeParams;
    vec4 volumeColor;
    vec4 advancedPbr;
    vec4 extendedPbr;
    vec4 alphaParams;
    vec4 volumeTextures;
};

layout(std430, set = 0, binding = 2) readonly buffer ObjectBuffer {
    EntityData entities[];
};

// Matches CBaseEntity::AlphaMode.
const int ALPHA_LEGACY = 0;
const int ALPHA_MASK = 2;
const int ALPHA_BLEND = 3;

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

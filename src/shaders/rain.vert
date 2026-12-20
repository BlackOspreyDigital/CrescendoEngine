#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_uniforms.glsl"
#include "procedural_quad.glsl"

layout(location = 0) out vec3 position;
layout(location = 1) out vec2 streak;
layout(location = 2) flat out float opacity;

const int gridWidth = 24;
const int tileWidth = 3;
const int tilesPerSide = gridWidth / tileWidth;
const int tileCount = tilesPerSide * tilesPerSide;
const int cellsPerTile = tileWidth * tileWidth;
const int dropsPerTile = cellsPerTile * 3;
const float cellSize = 2.4;
const float height = 20.0;

vec3 dropHash(vec3 p) {
    p = fract(p * vec3(0.1031, 0.11369, 0.13787));
    p += dot(p, p.yzx + 19.19);
    return fract((p.xxy + p.yzz) * p.zyx);
}

void main() {
    // Visit every 3x3 tile before adding its next drop. Reversed Morton bits
    // spread even the shortest draw prefixes across the grid's quadrants.
    int id = gl_InstanceIndex;
    uint morton = bitfieldReverse(uint(id)) >> 26u;
    uvec2 axes = uvec2(morton, morton >> 1u);
    uvec2 tile = (((axes & 16u) >> 2u) | ((axes & 4u) >> 1u) | (axes & 1u)) ^ 2u;
    int slot = (id / tileCount + (id % tileCount) * 11) % dropsPerTile;
    ivec2 offset = ivec2(tile) * tileWidth + ivec2(slot % tileWidth, (slot / tileWidth) % tileWidth);
    vec3 camera = global.cameraPos.xyz;
    vec2 cell = floor(camera.xy / cellSize) + vec2(offset - gridWidth / 2);
    vec3 seed = dropHash(vec3(cell, slot / cellsPerTile + 1));
    float fall = mod(seed.z * height - global.skyColor.w * 13.0 - camera.z + 8.0, height);
    vec3 head = vec3((cell + seed.xy) * cellSize - camera.xy - vec2(0.19, 0.07) * (height - fall), fall - 8.0);
    vec3 tail = vec3(0.19, 0.07, 1.0) * mix(0.32, 0.65, seed.z);
    vec3 right = vec3(global.view[0][0], global.view[1][0], global.view[2][0]);
    float viewDepth = -(global.view * vec4(head, 1.0)).z;
    float width = clamp(viewDepth * 0.0013, 0.007, 0.047);
    vec2 corner = quadCorners[gl_VertexIndex];
    streak = vec2(corner.x, corner.y * 0.5 + 0.5);
    position = head + tail * streak.y + right * streak.x * width;
    opacity = smoothstep(1.0, 3.5, viewDepth) * (1.0 - smoothstep(17.0, 26.0, length(head.xy)))
            * smoothstep(0.0, 1.5, fall) * (1.0 - smoothstep(height - 2.0, height, fall));
    gl_Position = global.viewProj * vec4(position, 1.0);
}

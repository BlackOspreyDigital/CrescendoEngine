#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_studio.glsl"

layout(location = 0) out vec3 fragColor;
layout(location = 1) out vec2 fragTexCoord;
layout(location = 2) out vec3 fragNormal;
layout(location = 3) out vec3 fragPos;
layout(location = 4) out vec3 fragTangent;
layout(location = 5) out vec3 fragBitangent;
layout(location = 6) out flat int outEntityIndex;
layout(location = 7) out vec2 fragTexCoord1;
layout(location = 8) out float fragAlpha;

layout(constant_id = 0) const int slices = 64;
layout(constant_id = 1) const int stacks = 32;

void main() {
    vec2 uv = vec2(gl_VertexIndex % (slices + 1), gl_VertexIndex / (slices + 1)) / vec2(slices, stacks);
    vec2 angle = uv * vec2(6.28318530718, 3.14159265359);
    vec2 cs = vec2(cos(angle.x), sin(angle.x));
    vec3 normal = vec3(cs * sin(angle.y), cos(angle.y));
    vec3 tangent = vec3(-cs.y, cs.x, 0.0);
    fragPos = normal - global.cameraPos.xyz;
    gl_Position = global.viewProj * vec4(fragPos, 1.0);
    fragNormal = normal;
    fragTangent = tangent;
    fragBitangent = cross(tangent, normal); // UV +V points toward the south pole.
    fragTexCoord = uv;
    fragTexCoord1 = uv;
    fragColor = vec3(1.0);
    fragAlpha = 1.0;
    outEntityIndex = 0;
}

#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_uniforms.glsl"
#include "cloud_atlas_layout.glsl"
#include "cloud_shape.glsl"

layout(location = 0) in vec2 cloudLocal;
layout(location = 1) flat in vec4 cloudTint;
layout(location = 2) flat in vec4 shapeAndLight;
layout(location = 3) flat in int atlasTile;
layout(location = 0) out vec4 outColor;

void main() {
    if (int(gl_FragCoord.x) / cloudAtlasTileSize != atlasTile) discard;

    CloudLobe lobe = cloudLobeShape(cloudLocal, shapeAndLight.xy);
    if (lobe.coverage == 0.0) discard;
    vec3 sunlight = global.sunColor.rgb * clamp(global.sunDirection.w, 0.0, 1.0);
    // Store view-independent tint. The atlas blend premultiplies it by coverage.
    vec3 tint = cloudLobeColor(lobe, cloudTint.rgb, shapeAndLight.zw, sunlight, 0.0, global.cloudAtmosphere.zw);
    outColor = vec4(tint, cloudLobeAlpha(lobe, cloudTint.a));
}

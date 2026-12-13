#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_entity.glsl"

layout(constant_id = 0) const bool translucent = false;

layout(location = 0) in vec3 fragColor;
layout(location = 1) in vec2 fragTexCoord;
layout(location = 2) in vec3 fragNormal;
layout(location = 3) in vec3 fragPos;
layout(location = 4) in vec3 fragTangent;
layout(location = 5) in vec3 fragBitangent;
layout(location = 6) in flat int inEntityIndex;
layout(location = 7) in vec2 fragTexCoord1;
layout(location = 8) in float fragAlpha;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outNormal; 

layout(binding = 0) uniform sampler2D texSampler[100];
layout(binding = 1) uniform samplerCube skyTexture;
layout(binding = 4) uniform sampler2DArrayShadow shadowMap;
layout(binding = 5) uniform sampler2D refractionTexture;

struct PointLight {
    vec4 positionAndRadius;
    vec4 colorAndIntensity;
};

layout(set = 0, binding = 3) uniform GlobalUniforms {
    mat4 viewProj;
    mat4 view;
    mat4 proj;
    mat4 lightSpaceMatrices[4];
    vec4 cascadeSplits;
    vec4 cameraPos;
    vec4 sunDirection;
    vec4 sunColor;
    vec4 params;
    vec4 fogColor;
    vec4 fogParams;
    vec4 skyColor;
    vec4 groundColor;
    vec4 pointLightParams;
    PointLight pointLights[64];
} global;

const float PI = 3.14159265359;

float DistributionGGX(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = clamp(dot(N, H), 0.0, 1.0);
    float NdotH2 = NdotH * NdotH;
    float denom = a2 * NdotH2 + (1.0 - NdotH2);
    return a2 / (PI * denom * denom);
}

float DistributionGGXAnisotropic(vec3 N, vec3 H, vec3 T, vec3 B, float roughness, float anisotropic) {
    float aspect = sqrt(1.0 - anisotropic * 0.9);
    float ax = max(0.001, (roughness * roughness) / aspect);
    float ay = max(0.001, (roughness * roughness) * aspect);
    float dotNH = max(dot(N, H), 0.0);
    float dotTH = dot(T, H);
    float dotBH = dot(B, H);
    float denom = dotTH * dotTH / (ax * ax) + dotBH * dotBH / (ay * ay) + dotNH * dotNH;
    return 1.0 / (PI * ax * ay * denom * denom);
}

float diffuseScatter(float NdotL, float NdotV, float LdotH, float roughness, float subsurface) {
    if (subsurface == 0.0) return 1.0;
    float fss90 = roughness * LdotH * LdotH;
    float lightScatter = mix(1.0, fss90, pow(1.0 - NdotL, 5.0));
    float viewScatter = mix(1.0, fss90, pow(1.0 - NdotV, 5.0));
    float ss = 1.25 * (lightScatter * viewScatter * (1.0 / max(NdotL + NdotV, 0.001) - 0.5) + 0.5);
    return mix(1.0, ss, subsurface);
}

float GeometrySchlickGGX(float NdotV, float roughness) {
    float r = (roughness + 1.0);
    float k = (r * r) / 8.0;
    float num = NdotV;
    float denom = NdotV * (1.0 - k) + k;
    return num / denom;
}

float GeometrySmith(vec3 N, vec3 V, vec3 L, float roughness) {
    float NdotV = max(dot(N, V), 0.0);
    float NdotL = max(dot(N, L), 0.0);
    float ggx2 = GeometrySchlickGGX(NdotV, roughness);
    float ggx1 = GeometrySchlickGGX(NdotL, roughness);
    return ggx1 * ggx2;
}

vec3 fresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

struct Surface {
    vec3 albedo;
    vec3 N, T, B, V;
    vec3 F0;
    float roughness, metallic, transmission, subsurface, anisotropy;
    float coat, coatRoughness, sheen;
};

vec3 evaluateSurface(Surface s, vec3 L) {
    float NdotL = clamp(dot(s.N, L), 0.0, 1.0);
    float NdotV = clamp(dot(s.N, s.V), 0.0, 1.0);
    if (NdotL == 0.0 || NdotV == 0.0) return vec3(0.0);

    vec3 H = normalize(s.V + L);
    float VdotH = max(dot(s.V, H), 0.0);
    float denominator = 4.0 * NdotV * NdotL + 0.0001;
    float ndf = s.anisotropy > 0.0
        ? DistributionGGXAnisotropic(s.N, H, s.T, s.B, s.roughness, s.anisotropy)
        : DistributionGGX(s.N, H, s.roughness);
    vec3 F = fresnelSchlick(VdotH, s.F0);
    vec3 specular = ndf * GeometrySmith(s.N, s.V, L, s.roughness) * F / denominator;
    float scatter = diffuseScatter(NdotL, NdotV, VdotH, s.roughness, s.subsurface);
    vec3 diffuse = (1.0 - F) * (1.0 - s.metallic) * (1.0 - s.transmission) * scatter * s.albedo / PI;
    vec3 radiance = diffuse + specular;
    if (s.sheen > 0.0) {
        radiance += s.albedo * s.sheen * (1.0 - s.metallic) * (1.0 - s.transmission)
            * pow(1.0 - NdotV, 4.0) * pow(1.0 - NdotL, 4.0);
    }
    if (s.coat > 0.0) {
        vec3 coatF = s.coat * fresnelSchlick(VdotH, vec3(0.04));
        radiance = radiance * (1.0 - coatF) + coatF *
            DistributionGGX(s.N, H, s.coatRoughness) * GeometrySmith(s.N, s.V, L, s.coatRoughness) / denominator;
    }
    return radiance * NdotL;
}

// --- PCF HELPER ---
float SamplePCF(vec3 coords, int cascadeIndex) {
    float shadow = 0.0;
    vec2 texelSize = 1.0 / vec2(textureSize(shadowMap, 0).xy);
    
    for(int x = -1; x <= 1; ++x) {
        for(int y = -1; y <= 1; ++y) {
            shadow += texture(shadowMap, vec4(coords.xy + vec2(x, y) * texelSize, float(cascadeIndex), coords.z));
        }
    }
    return shadow / 9.0;
}

// PCF, Normal Bias, and Bounding-Box Cascade Selection
float CalculateShadow(vec3 worldPos, vec3 normal, float viewDepth) {
    vec3 bias = normal * 0.015;
    int cascadeIndex = -1;
    vec3 projCoords = vec3(0.0);
    
    // Find the tightest, highest-res cascade that actually contains this pixel
    for (int i = 0; i < 4; i++) {
        vec4 fragPosLightSpace = global.lightSpaceMatrices[i] * vec4(worldPos + bias, 1.0);
        vec3 coords = fragPosLightSpace.xyz / fragPosLightSpace.w;
        coords.xy = coords.xy * 0.5 + 0.5;
        
        if (coords.x > 0.01 && coords.x < 0.99 && 
            coords.y > 0.01 && coords.y < 0.99 && 
            coords.z > 0.0 && coords.z < 1.0) {
     
            cascadeIndex = i;
            projCoords = coords;
            break;
        }
    }

    if (cascadeIndex == -1 || projCoords.z > 1.0) return 1.0;

    // Sample the base cascade
    float shadow = SamplePCF(projCoords, cascadeIndex);

    // ==========================================
    // 1. CROSS-CASCADE BLENDING
    // ==========================================
    // If we are close to the edge of the current cascade, blend with the next one
    // to hide the sudden drop in shadow resolution
    float currentSplitDist = global.cascadeSplits[cascadeIndex];
    float blendBand = 5.0; // Blend over a 5-unit intersection zone
    
    if (cascadeIndex < 3 && viewDepth > (currentSplitDist - blendBand)) {
        
        // Calculate where this pixel lands in the NEXT cascade map
        vec4 nextLightSpace = global.lightSpaceMatrices[cascadeIndex + 1] * vec4(worldPos + bias, 1.0);
        vec3 nextCoords = nextLightSpace.xyz / nextLightSpace.w;
        nextCoords.xy = nextCoords.xy * 0.5 + 0.5;
        
        // Sample the blurrier cascade
        float nextShadow = SamplePCF(nextCoords, cascadeIndex + 1);
        
        // Calculate a 0.0 to 1.0 gradient across the 5-unit intersection
        float blendFactor = smoothstep(currentSplitDist - blendBand, currentSplitDist, viewDepth);
        
        // Mathematically merge them
        shadow = mix(shadow, nextShadow, blendFactor);
    }

    // ==========================================
    // 2. FAR DISTANCE FADE
    // ==========================================
    // Smoothly fade shadows out into the lighting at the absolute edge of the render distance
    float maxShadowDist = global.cascadeSplits[3]; 
    float fadeBand = 15.0; // Start fading 15 units before the shadows end
    float fadeFactor = smoothstep(maxShadowDist - fadeBand, maxShadowDist, viewDepth);

    return mix(shadow, 1.0, fadeFactor);
}

vec4 evaluateFog(float dist, vec3 fragPos) {
    float fogDensity = global.fogColor.a;
    if (fogDensity <= 0.00001) return vec4(0.0, 0.0, 0.0, 1.0);

    float fogFalloff = max(global.fogParams.x, 0.001);
    float maxOpacity = clamp(global.fogParams.y, 0.0, 1.0);
    float fogStart   = max(global.fogParams.z, 0.0);
    float fogFloor   = global.fogParams.w; // Reference ground altitude (Z = 0.0)

    // True camera-space ray: fragPos is (worldPos - cameraPos)
    vec3 worldPos = fragPos + global.cameraPos.xyz;
    vec3 ray = fragPos;
    float rayLen = max(dist, 0.001);
    vec3 v = ray / rayLen; // Unit ray direction

    // Analytical 3D Volumetric Exponential Height Fog Integral:
    // Integrates density(z) = fogDensity * exp(-fogFalloff * max(z - fogFloor, 0.0)) along ray
    float cz = max(global.cameraPos.z - fogFloor, 0.0);
    float vz = v.z;

    float tau = 0.0;
    if (abs(vz) > 0.001) {
        float t0 = min(fogStart, rayLen);
        float t1 = rayLen;
        float intStart = exp(-fogFalloff * (cz + t0 * vz));
        float intEnd   = exp(-fogFalloff * (cz + t1 * vz));
        tau = (fogDensity / (fogFalloff * vz)) * (intStart - intEnd);
        tau = max(tau, 0.0);
    } else {
        float d = max(dist - fogStart, 0.0);
        tau = fogDensity * exp(-fogFalloff * cz) * d;
    }

    // Fog of War: 3D Volumetric vision clearing around player base and living units
    float fowRadius = global.pointLightParams.w;
    float visionClear = 0.0;
    if (fowRadius > 1.0) {
        float distToBase = length(worldPos.xy - global.pointLightParams.yz);
        visionClear = max(visionClear, smoothstep(fowRadius, fowRadius * 0.70, distToBase));
    }

    int unitVisionCount = int(global.pointLightParams.x);
    for (int i = 0; i < unitVisionCount && i < 64; ++i) {
        float uRadius = global.pointLights[i].positionAndRadius.w;
        if (uRadius > 1.0) {
            vec3 uPos = global.pointLights[i].positionAndRadius.xyz;
            float distToUnit = length(worldPos - uPos);
            if (distToUnit < uRadius) {
                visionClear = max(visionClear, smoothstep(uRadius, uRadius * 0.65, distToUnit));
                if (visionClear >= 0.999) break;
            }
        }
    }

    // Modulate optical depth by vision clearance
    float tauEffective = tau * (1.0 - clamp(visionClear, 0.0, 1.0));
    float transmittance = clamp(exp(-tauEffective), 1.0 - maxOpacity, 1.0);

    // Sun atmospheric forward-scattering glow through the volume
    vec3 sunDir = normalize(global.sunDirection.xyz);
    float sunScattering = max(dot(-v, sunDir), 0.0);
    vec3 inscatterColor = mix(global.fogColor.rgb, global.sunColor.rgb, pow(sunScattering, 8.0) * 0.35);

    return vec4(inscatterColor * (1.0 - transmittance), transmittance);
}

float analyticPlanetShadow(vec3 fragWorldPos, vec3 planetCenter, float planetRadius, vec3 sunDir) {
    vec3 oc = fragWorldPos - planetCenter;
    
    // Distance along the sun ray. If negative, the fragment is on the dark side.
    float lightDistance = dot(oc, sunDir);
    
    if (lightDistance < 0.0) {
        // Calculate the fragment's perpendicular distance from the exact center of the shadow cylinder
        float distToAxis = length(oc - lightDistance * sunDir);
        
        // Create a soft penumbra at the edge of the planet's radius
        // Tweak these values (0.95 to 1.02) to make the twilight zone sharper or softer!
        float penumbraStart = planetRadius * 0.98;
        float penumbraEnd   = planetRadius * 1.02;
        
        return smoothstep(penumbraStart, penumbraEnd, distToAxis);
    }
    
    return 1.0; // Fragment is on the sun-ward side
}

void main() {
    EntityData ent = entities[inEntityIndex];
    int texID = int(ent.albedoTint.w);
    int uv1Mask = int(ent.alphaParams.w);
    vec2 colorUV = (uv1Mask & 1) != 0 ? fragTexCoord1 : fragTexCoord;
    vec4 texel = texID > 0 ? texture(texSampler[texID], colorUV) : vec4(1.0);
    int alphaMode = int(ent.alphaParams.y);
    float coverage = 1.0;
    if (alphaMode == ALPHA_MASK) {
        if (texel.a * fragAlpha * ent.alphaParams.x < ent.alphaParams.z) discard;
    } else if (translucent) {
        coverage = clamp(ent.alphaParams.x, 0.0, 1.0);
        if (alphaMode == ALPHA_BLEND) coverage *= texel.a * fragAlpha;
        else if (alphaMode == ALPHA_LEGACY) coverage *= texel.a;
        if (coverage <= 0.0) discard;
    } else if (alphaMode == ALPHA_LEGACY && texel.a < 0.5) {
        discard;
    }

    vec3 baseColor = texel.rgb * ent.albedoTint.rgb * fragColor;
    bool gltfOptics = ent.volumeTextures.z != 0.0;
    Surface s;
    s.albedo = baseColor;
    s.N = normalize(gl_FrontFacing ? fragNormal : -fragNormal);
    s.V = normalize(-fragPos);
    s.subsurface = clamp(ent.extendedPbr.x, 0.0, 1.0);
    s.anisotropy = clamp(ent.extendedPbr.w, 0.0, 1.0);
    s.coat = clamp(ent.advancedPbr.x, 0.0, 1.0);
    s.coatRoughness = clamp(ent.advancedPbr.y, 0.04, 1.0);
    s.sheen = clamp(ent.advancedPbr.z, 0.0, 1.0);

    // Preserve the existing dust and cloud treatment on the surface layer.
    vec3 worldPos = fragPos + global.cameraPos.xyz;
    float phase = global.params.x;
    vec2 dustUV = worldPos.xy * 0.016 + vec2(phase * 0.045, phase * 0.022);
    float d1 = sin(dustUV.x * PI) * cos(dustUV.y * PI) * 0.5 + 0.5;
    vec2 dustUV2 = dustUV * 2.35 - vec2(phase * 0.032, phase * 0.038);
    float d2 = sin(dustUV2.x * PI) * cos(dustUV2.y * PI) * 0.5 + 0.5;
    float groundProximity = clamp(1.0 - worldPos.z / 9.0, 0.0, 1.0);
    s.albedo = mix(s.albedo, vec3(0.72, 0.36, 0.18), mix(d2, d1, 0.6) * groundProximity * 0.28);

    int normalTexID = int(ent.volumeColor.a);
    float normalStrength = ent.pbrParams.w;
    bool hasNormalMap = normalTexID > 0 && normalStrength > 0.0;
    if (hasNormalMap || s.anisotropy > 0.0) {
        vec3 tangent = fragTangent - s.N * dot(s.N, fragTangent);
        if (dot(tangent, tangent) <= 0.00001) {
            tangent = cross(abs(s.N.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0), s.N);
        }
        s.T = normalize(tangent);
        float handedness = dot(cross(s.N, s.T), fragBitangent) < 0.0 ? -1.0 : 1.0;
        s.B = cross(s.N, s.T) * handedness;
        if (hasNormalMap) {
            vec3 normal = texture(texSampler[normalTexID], fragTexCoord).rgb * 2.0 - 1.0;
            normal.xy *= normalStrength;
            if (dot(normal, normal) > 0.000001) {
                s.N = normalize(mat3(s.T, s.B, s.N) * normal);
                if (s.anisotropy > 0.0) {
                    // Rebuild the basis around the perturbed normal, including near-tangent normals.
                    vec3 axis = abs(dot(s.T, s.N)) < 0.99 ? s.T : s.B;
                    s.T = normalize(axis - s.N * dot(axis, s.N));
                    s.B = cross(s.N, s.T) * handedness;
                }
            }
        }
    }

    float ao = 1.0;
    float roughness = clamp(ent.pbrParams.x, 0.0, 1.0);
    s.metallic = clamp(ent.pbrParams.y, 0.0, 1.0);
    int ormTexID = int(ent.advancedPbr.w);
    if (ormTexID > 0) {
        vec3 orm = texture(texSampler[ormTexID], fragTexCoord).rgb;
        ao = orm.r;
        roughness *= orm.g;
        s.metallic *= orm.b;
    }

    s.roughness = max(roughness, 0.04);
    s.transmission = translucent ? clamp(ent.volumeParams.x, 0.0, 1.0) * (1.0 - s.metallic) : 0.0;
    int transmissionID = int(ent.volumeTextures.x);
    if (s.transmission > 0.0 && transmissionID > 0) {
        vec2 uv = (uv1Mask & 2) != 0 ? fragTexCoord1 : fragTexCoord;
        s.transmission *= texture(texSampler[transmissionID], uv).r;
    }
    float ior = max(ent.volumeParams.w, 1.0);
    float f0 = (ior - 1.0) / (ior + 1.0);
    float dielectricF0 = (gltfOptics ? f0 * f0 : mix(0.04, f0 * f0, s.transmission))
        * (2.0 * clamp(ent.extendedPbr.y, 0.0, 1.0));
    float luminance = dot(s.albedo, vec3(0.3, 0.59, 0.11));
    vec3 tint = luminance > 0.0 ? s.albedo / luminance : vec3(1.0);
    vec3 dielectric = gltfOptics && ent.volumeParams.w == 0.0 ? vec3(1.0)
        : dielectricF0 * mix(vec3(1.0), tint, ent.extendedPbr.z);
    s.F0 = clamp(mix(dielectric, s.albedo, s.metallic), 0.0, 1.0);

    float ambient = global.params.x;
    float skyWeight = s.N.z * 0.5 + 0.5;
    vec3 diffuseAmbient = mix(global.groundColor.rgb, global.skyColor.rgb, skyWeight) *
        s.albedo * 0.15 * ao * ambient * (1.0 - s.metallic) * (1.0 - s.transmission);
    float dist = length(fragPos);
    float viewDepth = -(global.view * vec4(fragPos, 1.0)).z;
    vec3 direct = vec3(0.0);
    if (length(global.sunDirection.xyz) > 0.01 && global.sunDirection.w > 0.0) {
        vec3 L = normalize(-global.sunDirection.xyz);
        float shadow = CalculateShadow(fragPos, s.N, viewDepth);
        if (ent.sphereBounds.w > 0.0) {
            float planetShadow = analyticPlanetShadow(fragPos, ent.pos.xyz, ent.sphereBounds.w, L);
            shadow = min(shadow, planetShadow);
            diffuseAmbient *= max(0.02, planetShadow);
        }

        vec2 cloudUV = worldPos.xy * 0.0032 + vec2(phase * 0.012, phase * 0.007);
        float c1 = sin(cloudUV.x * 6.283) * cos(cloudUV.y * 6.283) * 0.5 + 0.5;
        vec2 cloudUV2 = cloudUV * 2.15 + vec2(phase * 0.008, -phase * 0.011);
        float c2 = sin(cloudUV2.x * 6.283) * cos(cloudUV2.y * 6.283) * 0.5 + 0.5;
        shadow *= 1.0 - smoothstep(0.42, 0.78, mix(c2, c1, 0.65)) * 0.55;
        direct = evaluateSurface(s, L) * global.sunColor.rgb * global.sunDirection.w * shadow;
    }

    for (int i = 0; i < int(global.pointLightParams.x); ++i) {
        float intensity = global.pointLights[i].colorAndIntensity.w;
        if (intensity <= 0.0001) continue;
        vec3 offset = global.pointLights[i].positionAndRadius.xyz - fragPos;
        float radius = global.pointLights[i].positionAndRadius.w;
        float attenuation = clamp(1.0 - dot(offset, offset) / (radius * radius), 0.0, 1.0);
        direct += evaluateSurface(s, normalize(offset)) * global.pointLights[i].colorAndIntensity.rgb *
            intensity * attenuation * attenuation;
    }

    vec3 R = reflect(-s.V, s.N);
    vec3 sky = global.skyColor.rgb;
    int skyType = int(global.params.y);
    if (skyType == 1) {
        sky = mix(global.groundColor.rgb, sky, smoothstep(-0.2, 0.4, R.z));
        float sunDot = max(dot(R, normalize(global.sunDirection.xyz)), 0.0);
        sky += global.sunColor.rgb * global.sunDirection.w * pow(sunDot, 256.0);
    } else if (skyType != 0) {
        sky = texture(skyTexture, R).rgb;
    }

    float NdotV = clamp(dot(s.N, s.V), 0.0, 1.0);
    vec3 F = fresnelSchlick(NdotV, s.F0);
    vec3 coatF = s.coat * fresnelSchlick(NdotV, vec3(0.04));
    vec3 reflection = sky * ambient *
        (F * (1.0 - roughness) * (1.0 - coatF) + coatF * (1.0 - s.coatRoughness));
    vec3 surface = direct + diffuseAmbient * (1.0 - coatF) + reflection + s.albedo * ent.pbrParams.z;
    vec4 fog = evaluateFog(dist, fragPos);
    vec3 result = surface * fog.a + fog.rgb;
    if (s.transmission > 0.0) {
        vec2 uv = gl_FragCoord.xy / vec2(textureSize(refractionTexture, 0));
        float thickness = max(ent.volumeParams.y, 0.0);
        int thicknessID = int(ent.volumeTextures.y);
        if (thickness > 0.0 && thicknessID > 0) {
            vec2 thicknessUV = (uv1Mask & 4) != 0 ? fragTexCoord1 : fragTexCoord;
            thickness *= texture(texSampler[thicknessID], thicknessUV).g;
        }
        if (thickness > 0.0) {
            vec3 ray = refract(-s.V, s.N, 1.0 / ior);
            if (gltfOptics) {
                vec3 localDirection = transpose(entityRotation(ent.rot.xyz)) * ray;
                thickness /= length(localDirection / max(abs(ent.scale.xyz), vec3(0.00001)));
            }
            if (ior > 1.0) {
                vec4 exitClip = global.viewProj * vec4(fragPos + ray * thickness, 1.0);
                if (exitClip.w > 0.0) uv = exitClip.xy / exitClip.w * 0.5 + 0.5;
            }
        }
        float lod = roughness * float(textureQueryLevels(refractionTexture) - 1);
        vec3 background = textureLod(refractionTexture, clamp(uv, 0.0, 1.0), lod).rgb;
        vec3 attenuation = vec3(1.0);
        if (thickness > 0.0 && ent.volumeParams.z > 0.0) {
            attenuation = pow(clamp(ent.volumeColor.rgb, 0.0, 1.0), vec3(thickness / ent.volumeParams.z));
        }
        if (gltfOptics) attenuation *= baseColor;
        // The snapshot already contains the foreground fog; don't apply it twice.
        result += max(background - fog.rgb, 0.0) * attenuation *
            s.transmission * (1.0 - F) * (1.0 - coatF);
    }

    if (ent.sphereBounds.w > 0.0) {
        float rim = pow(1.0 - NdotV, 3.0);
        float sunScatter = max(dot(s.N, normalize(global.sunDirection.xyz)), 0.0) * 0.5 + 0.5;
        result += ent.volumeColor.rgb * rim * sunScatter;
    }
    outNormal = vec4(s.N, roughness);
    outColor = vec4(result, coverage);
}
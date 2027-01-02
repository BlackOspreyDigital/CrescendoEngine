#include "material_entity.glsl"
#include "planet_surface.glsl"
#include "scene_uniforms.glsl"
#ifdef MATERIAL_STUDIO
#include "material_studio.glsl"
#elif defined(MATERIAL_AUXILIARY)
#include "auxiliary_display.glsl"
#else
#include "cloud_lighting.glsl"
#endif
#ifndef MATERIAL_STUDIO
#include "planet_atmosphere.glsl"
#endif

#ifdef MATERIAL_OPAQUE_SCENE
const bool translucent = false;
#else
layout(constant_id = 0) const bool translucent = false;
#endif
const int surfacePlanet = 1024;

layout(location = 0) in vec3 fragColor;
layout(location = 1) in vec2 fragTexCoord;
layout(location = 2) in vec3 fragNormal;
layout(location = 3) in vec3 fragPos;
layout(location = 4) in vec3 fragTangent;
layout(location = 5) in vec3 fragBitangent;
layout(location = 6) in flat int inEntityIndex;
layout(location = 7) in vec2 fragTexCoord1;
layout(location = 8) in float fragAlpha;
#ifndef MATERIAL_STUDIO
#ifndef MATERIAL_GROVE
#ifndef MATERIAL_GROVE_IMPOSTOR
layout(location = 12) in vec3 fragPlanetLocal;
#endif
#endif
#endif
#ifdef MATERIAL_GROVE
layout(location = 9) in float fragFade;
layout(location = 12) in vec4 fragPlanet;
#include "grove_dither.glsl"
#endif
#ifdef MATERIAL_GROVE_IMPOSTOR
layout(location = 10) in vec2 fragImpostorTexCoordB;
layout(location = 11) in float fragImpostorBlend;
#endif

layout(location = 0) out vec4 outColor;
layout(binding = 0) uniform sampler2D texSampler[MATERIAL_TEXTURE_COUNT];

#ifndef MATERIAL_STUDIO
#ifndef MATERIAL_AUXILIARY
layout(location = 1) out vec4 outNormal;
layout(binding = 4) uniform sampler2DArrayShadow shadowMap;
#endif
#ifdef MATERIAL_OPAQUE_SCENE
layout(location = 2) out vec4 outReflectionResponse;
layout(location = 3) out vec4 outReplaceableEnvironment;
#elif !defined(MATERIAL_AUXILIARY)
layout(binding = 5) uniform sampler2D refractionTexture;
layout(binding = 9) uniform sampler2D opaqueDepth;
#endif
layout(binding = 1) uniform samplerCube skyTexture;

struct LocalAmbient {
    vec4 value; // diffuse irradiance and sky reflection multiplier
    float weight;
};

LocalAmbient sampleLocalAmbient(vec3 position, vec3 skyAmbient) {
    vec4 fallback = vec4(skyAmbient, 1.0);
    vec4 sum = vec4(0.0);
    float total = 0.0;
    for (int i = 0; i < int(global.ambientProbeParams.x); ++i) {
        AmbientProbe probe = global.ambientProbes[i];
        float inset = probeInset(probe, position);
        if (inset <= 0.0) continue;
        float blend = probe.centerAndBlend.w;
        float weight = blend > 0.0 ? smoothstep(0.0, blend, inset) : 1.0;
        sum += weight * vec4(probe.tintAndIntensity.rgb * probe.tintAndIntensity.w, probe.halfSizeAndReflection.w);
        total += weight;
    }
    // Blend with the sky at an edge; normalize overlapping probes instead of stacking them.
    return LocalAmbient((sum + max(0.0, 1.0 - total) * fallback) / max(1.0, total), min(1.0, total));
}
#endif

#ifdef MATERIAL_OPAQUE_SCENE
// Matches the native LightingDebugView enum.
const uint DEBUG_PROBE_WEIGHT = 1u;
const uint DEBUG_PROBE_DIFFUSE = 2u;
const uint DEBUG_PROBE_SPECULAR_ADDED = 3u;
const uint DEBUG_PROBE_SPECULAR_SUPPRESSED = 4u;
const uint DEBUG_GLOBAL_DIFFUSE = 5u;
const uint DEBUG_GLOBAL_SPECULAR = 6u;
const uint DEBUG_LOCAL_DIRECT = 7u;
const uint DEBUG_RECTANGLE_SHADOW_LOSS = 8u;
const uint DEBUG_RECTANGLE_OUTSIDE_SHADOW = 9u;
#endif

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

float rectangleCoverage(vec2 uv, vec2 halfSize, float rayDistance, float roughness) {
    float blur = max(0.002, rayDistance * roughness * roughness);
    vec2 lo = vec2(-blur);
    vec2 hi = vec2(blur);
    vec2 coverage = smoothstep(lo, hi, uv + halfSize) - smoothstep(lo, hi, uv - halfSize);
    return coverage.x * coverage.y;
}

vec3 evaluateAreaLight(Surface s, AreaLight light, vec3 position, vec3 reflectionRay) {
    vec3 right = light.rightAndHalfWidth.xyz;
    vec3 up = light.upAndHalfHeight.xyz;
    vec3 normal = cross(up, right); // Front of the emitter is local -Z.
    vec3 offset = light.center.xyz - position;
    float height = -dot(normal, offset);
    if (height <= 0.0) return vec3(0.0);

    vec2 halfSize = vec2(light.rightAndHalfWidth.w, light.upAndHalfHeight.w);
    float distanceSquared = dot(offset, offset);
    vec3 L = offset * inversesqrt(distanceSquared);
    float projectedArea = 4.0 * halfSize.x * halfSize.y * -dot(normal, L);
    // Approximate diffuse irradiance by the emitter's projected solid angle.
    float solidAngle = projectedArea / (distanceSquared + projectedArea / PI);
    float NdotV = clamp(dot(s.N, s.V), 0.0, 1.0);
    vec3 fresnel = fresnelSchlick(NdotV, s.F0);
    vec3 diffuse = (1.0 - fresnel) * (1.0 - s.metallic) * (1.0 - s.transmission)
        * s.albedo * (max(dot(s.N, L), 0.0) * solidAngle / PI);

    // Intersect the reflected ray with the finite rectangle, then broaden its
    // aperture by the material roughness so strips stay continuous, not point samples.
    vec3 specular = vec3(0.0);
    float facing = -dot(normal, reflectionRay);
    if (facing > 0.0001) {
        float rayDistance = height / facing;
        vec3 hit = reflectionRay * rayDistance - offset;
        vec2 uv = vec2(dot(hit, right), dot(hit, up));
        specular = fresnel * rectangleCoverage(uv, halfSize, rayDistance, s.roughness);
        if (s.coat > 0.0) {
            vec3 coat = s.coat * fresnelSchlick(NdotV, vec3(0.04));
            specular = (1.0 - coat) * specular +
                coat * rectangleCoverage(uv, halfSize, rayDistance, s.coatRoughness);
        }
    }
    return (diffuse + specular) * light.colorAndIntensity.rgb * light.colorAndIntensity.w;
}

#ifndef MATERIAL_STUDIO
#ifndef MATERIAL_AUXILIARY
// --- PCF HELPER ---
float SamplePCF(vec3 coords, int cascadeIndex) {
    float shadow = 0.0;
    vec2 texelSize = global.groundColor.w / vec2(textureSize(shadowMap, 0).xy);
    
    for(int x = -1; x <= 1; ++x) {
        for(int y = -1; y <= 1; ++y) {
            shadow += texture(shadowMap, vec4(coords.xy + vec2(x, y) * texelSize, float(cascadeIndex), coords.z));
        }
    }
    return shadow / 9.0;
}

float areaLightVisibility(vec3 position, vec3 normal, vec3 positionDx, vec3 positionDy, int tile, out bool covered) {
    covered = false;
    mat4 lightMatrix = global.areaShadowMatrices[tile];
    vec4 clip = lightMatrix * vec4(position + normal * 0.02, 1.0);
    if (clip.w <= 0.0) return 1.0;
    vec3 ndc = clip.xyz / clip.w;
    vec3 coords = vec3(ndc.xy * 0.5 + 0.5, ndc.z);
    if (any(lessThan(coords, vec3(0.0))) || any(greaterThan(coords, vec3(1.0)))) return 1.0;
    covered = true;
    vec2 size = vec2(textureSize(shadowMap, 0).xy);
    vec2 tileSize = size * 0.5;
    vec2 tileOrigin = vec2(tile % 2, (tile / 2) % 2) * tileSize;
    vec2 first = tileOrigin + 0.5;
    vec2 last = first + tileSize - 1.0;
    vec2 receiverTexel = tileOrigin + coords.xy * tileSize;
    vec2 positionInAtlas = clamp(receiverTexel, first + 0.5, last - 0.5);

    // Project the receiver plane's two tangents. Depth is affine in the
    // shadow map, so compare each tap to the receiver at that tap, not to
    // the center depth (which falsely shadows shallow or sloped surfaces).
    vec4 clipDx = lightMatrix * vec4(positionDx, 0.0);
    vec4 clipDy = lightMatrix * vec4(positionDy, 0.0);
    vec3 dx = (clipDx.xyz - ndc * clipDx.w) / clip.w;
    vec3 dy = (clipDy.xyz - ndc * clipDy.w) / clip.w;
    float det = dx.x * dy.y - dx.y * dy.x;
    vec2 depthPerTexel = vec2(0.0);
    if (abs(det) > 1e-4 * length(dx.xy) * length(dy.xy)) {
        depthPerTexel = vec2(dx.z * dy.y - dx.y * dy.z, dx.x * dy.z - dx.z * dy.x)
            * (2.0 / tileSize) / det;
    }
    vec2 nearest = floor(positionInAtlas) + 0.5;
    float layer = global.areaLightParams.y + float(tile / 4);
    float blend = global.areaLightParams.z;
    float occlusion = 0.0;
    // Hold full occlusion throughout the four-texel contact footprint. Fade
    // only outside it, so smoothing a step cannot reintroduce the wall seam.
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 tap = nearest + vec2(x, y);
            vec2 offset = abs(tap - positionInAtlas);
            float distanceToTap = max(offset.x, offset.y);
            if (distanceToTap >= 1.0 + blend) continue;
            float weight = distanceToTap <= 1.0 ? 1.0
                : 1.0 - smoothstep(1.0, 1.0 + blend, distanceToTap);
            vec2 sampleTexel = clamp(tap, first, last);
            float receiverDepth = clamp(coords.z + dot(depthPerTexel, sampleTexel - receiverTexel), 0.0, 1.0);
            float blocked = 1.0 - texture(shadowMap, vec4(sampleTexel / size, layer, receiverDepth));
            occlusion = max(occlusion, weight * blocked);
            if (occlusion >= 1.0) return 0.0;
        }
    }
    return 1.0 - occlusion;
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
#endif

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
    float fowRadius = global.fogOfWarParams.w;
    float visionClear = 0.0;
    if (fowRadius > 1.0) {
        float distToBase = length(worldPos.xy - global.fogOfWarParams.yz);
        visionClear = max(visionClear, smoothstep(fowRadius, fowRadius * 0.70, distToBase));
    }

    int unitVisionCount = int(global.fogOfWarParams.x);
    for (int i = 0; i < unitVisionCount && i < 64; ++i) {
        float uRadius = global.fogClearSources[i].w;
        if (uRadius > 1.0) {
            vec3 uPos = global.fogClearSources[i].xyz;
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
    vec3 radial = fragWorldPos - planetCenter;
    float inverseRadius = inversesqrt(max(dot(radial, radial), 1e-12));
    float sinElevation = dot(radial, sunDir) * inverseRadius;

    // Above the reference sphere, the tangent horizon dips below the local
    // horizontal. At or below it, use the local horizontal for the horizon.
    float radiusRatio = min(planetRadius * inverseRadius, 1.0);
    float sinHorizon = -sqrt(max(0.0, 1.0 - radiusRatio * radiusRatio));
    const float penumbraHalfWidth = 0.02;
    return smoothstep(-penumbraHalfWidth, penumbraHalfWidth, sinElevation - sinHorizon);
}

layout(binding = 7) uniform samplerCube reflectionCubemap;

vec3 sampleProceduralEnvironment(vec3 direction, vec3 position, float roughness, float skyBlur, vec3 up) {
    vec3 sky = proceduralSkyBaseColor(direction, up);
    float sunDot = max(dot(direction, normalize(-global.sunDirection.xyz)), 0.0);
    sky += global.sunColor.rgb * global.sunDirection.w * pow(sunDot, 256.0);
    vec3 mean = 0.5 * (proceduralSkyBaseColor(up, up) + proceduralSkyBaseColor(-up, up));
    sky = mix(sky, mean, skyBlur);
#ifdef MATERIAL_AUXILIARY
    sky = applyPlanetAtmosphereToSky(sky, position, direction, up);
    return sky;
#else
    sky = cloudReflection(sky, position, direction, roughness, sunDot, up);
    return applyPlanetAtmosphereToSky(sky, position, direction, up);
#endif
}

vec3 samplePlanetAtmosphereAmbient(vec3 origin, vec3 normal, vec3 up) {
    vec3 reference = abs(dot(normal, up)) < 0.99 ? up
        : (abs(up.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0));
    vec3 tangent = normalize(cross(reference, normal));
    vec3 bitangent = cross(normal, tangent);
    const int sampleCount = 6;
    const float goldenAngle = 2.399963229728653;
    vec3 sum = vec3(0.0);
    for (int i = 0; i < sampleCount; ++i) {
        // Cosine-weighted hemisphere quadrature: the average sky radiance is
        // the diffuse irradiance already divided by PI.
        float u = (float(i) + 0.5) / float(sampleCount);
        float radius = sqrt(u);
        float angle = float(i) * goldenAngle;
        vec3 direction = normalize(
            tangent * (radius * cos(angle)) +
            bitangent * (radius * sin(angle)) +
            normal * sqrt(max(1.0 - u, 0.0)));
        vec3 radiance = proceduralSkyBaseColor(direction, up);
        sum += applyPlanetAtmosphereToSky(radiance, origin, direction, up);
    }
    return sum / float(sampleCount);
}
#endif

vec3 sampleReflectionEnvironment(vec3 direction, vec3 position, float roughness, vec3 up) {
#ifdef MATERIAL_STUDIO
    vec3 sky = mix(studioGround, studioSky, smoothstep(-0.3, 0.8, direction.z));
    float softbox = pow(max(dot(direction, normalize(vec3(-0.55, -0.7, 0.8))), 0.0), 12.0);
    return sky + vec3(1.35, 1.22, 1.04) * softbox;
#else
    int skyType = int(global.params.y);
    if (skyType == 1) return sampleProceduralEnvironment(direction, position, roughness, 0.0, up);
    return skyType != 0 ? texture(skyTexture, direction).rgb : global.skyColor.rgb;
#endif
}

vec3 sampleOpaqueEnvironment(vec3 direction, vec3 position, float roughness, vec3 up) {
#ifdef MATERIAL_STUDIO
    return mix(sampleReflectionEnvironment(direction, position, roughness, up), (studioSky + studioGround) * 0.5, roughness * roughness);
#else
    int skyType = int(global.params.y);
    if (skyType == 0) return global.skyColor.rgb;
    if (skyType == 1) return sampleProceduralEnvironment(direction, position, roughness, roughness * roughness, up);

    float topMip = float(textureQueryLevels(reflectionCubemap) - 1);
    vec3 radiance = textureLod(reflectionCubemap, direction, roughness * topMip).rgb;
#ifndef MATERIAL_AUXILIARY
    if (roughness > 0.75) {
        // A coarse face still points one way. Blend the six coarse faces for
        // the widest lobes so they don't inherit a single dark hemisphere.
        const vec3 axes[3] = vec3[](vec3(1, 0, 0), vec3(0, 1, 0), vec3(0, 0, 1));
        vec3 mean = vec3(0.0);
        for (int i = 0; i < 3; ++i) {
            mean += textureLod(reflectionCubemap, axes[i], topMip).rgb
                 + textureLod(reflectionCubemap, -axes[i], topMip).rgb;
        }
        radiance = mix(radiance, mean / 6.0, smoothstep(0.75, 1.0, roughness));
    }
#endif
    return radiance;
#endif
}

// Analytic split-sum BRDF approximation: roughness broadens the lobe and
// changes its energy, but does not extinguish it at roughness 1.
vec3 opaqueEnvironmentBRDF(float NdotV, float roughness, vec3 f0) {
    vec4 r = roughness * vec4(-1.0, -0.0275, -0.572, 0.022)
        + vec4(1.0, 0.0425, 1.04, -0.04);
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return clamp(f0 * ab.x + ab.y, 0.0, 1.0);
}

#ifndef MATERIAL_STUDIO
#if !defined(MATERIAL_OPAQUE_SCENE) && !defined(MATERIAL_AUXILIARY)
// Opaque draws own the depth attachment; only forward transmission can sample it.
vec3 sampleRoughTransmission(vec2 uv, float lod, vec2 depthGradient) {
    if (lod <= 1.0) return textureLod(refractionTexture, uv, lod).rgb;

    ivec2 extent = textureSize(opaqueDepth, 0);
    vec2 size = vec2(extent);
    float radius = 0.5 * exp2(lod);
    // RenderingServer uses this and the sharp fallback to bound the rebuilt mips.
    float tapLod = max(lod - 3.0, 0.0);
    vec3 sum = vec3(0.0);
    float accepted = 0.0;
    vec2 direction = vec2(1.0, 0.0);
    const mat2 goldenRotation = mat2(-0.737369, 0.675490, -0.675490, -0.737369);
    // Reject foreground at full resolution, then use a finer color mip to
    // smooth between taps without the full-radius foreground bleed.
    for (int i = 0; i < 32; ++i) {
        vec2 offset = direction * (radius * sqrt((float(i) + 0.5) / 32.0));
        direction = goldenRotation * direction;
        ivec2 pixel = clamp(ivec2(floor(uv * size + offset)), ivec2(0), extent - 1);
        vec2 center = vec2(pixel) + 0.5;
        float glassDepth = gl_FragCoord.z + dot(depthGradient, center - gl_FragCoord.xy);
        float sampleDepth = texelFetch(opaqueDepth, pixel, 0).r;
        // Reversed Z: larger values are in front. Keep the receiver-plane
        // comparison stable when the glass is viewed at a shallow angle.
        if (sampleDepth > glassDepth + 0.00001) continue;
        sum += textureLod(refractionTexture, center / size, tapLod).rgb;
        accepted += 1.0;
    }
    vec3 sharp = textureLod(refractionTexture, uv, min(lod, 1.0)).rgb;
    return accepted > 0.0 ? mix(sharp, sum / accepted, smoothstep(1.0, 2.0, lod)) : sharp;
}
#endif

vec3 terrainLayerColor(int textureID, float tileMeters, vec2 meters, vec2 dx, vec2 dy, vec3 fallback) {
    if (textureID == 0) return fallback;
    float repeatsPerMeter = 1.0 / tileMeters;
    return textureGrad(texSampler[textureID], meters * repeatsPerMeter,
        dx * repeatsPerMeter, dy * repeatsPerMeter).rgb;
}

const int SPLINE_ROAD = 128;
const int PAINTED_TERRAIN = 256;
const int WEATHER_GROUND = 512;

float rainPoolNoise(vec2 p) {
    vec2 cell = floor(p);
    vec2 f = smoothstep(vec2(0.0), vec2(1.0), fract(p));
    vec4 x = cell.x + vec4(0, 1, 0, 1);
    vec4 y = cell.y + vec4(0, 0, 1, 1);
    vec4 values = fract(sin(x * 127.1 + y * 311.7) * 43758.5453);
    return mix(mix(values.x, values.y, f.x), mix(values.z, values.w, f.x), f.y);
}
#endif

vec3 evaluateDiffuseAmbient(vec3 irradiance, Surface s, float ao, float ambient) {
    // Sky/ground colors are radiance values. A uniform hemisphere has irradiance
    // PI * radiance, which cancels the diffuse BRDF's 1/PI factor.
    return irradiance * s.albedo * ao * ambient * (1.0 - s.metallic) * (1.0 - s.transmission);
}

void writeMaterial(vec3 radiance, vec3 normal, float roughness, float coverage) {
#ifdef MATERIAL_STUDIO
    outColor = vec4(studioDisplay(radiance), coverage);
#elif defined(MATERIAL_AUXILIARY)
    outColor = vec4(auxiliaryDisplay(radiance, global.params.zw), coverage);
#else
    outNormal = vec4(normal, roughness);
    outColor = vec4(radiance, coverage);
#endif
}

void main() {
#if !defined(MATERIAL_STUDIO) && !defined(MATERIAL_AUXILIARY)
#ifndef MATERIAL_OPAQUE_SCENE
    vec2 glassDepthGradient = translucent ? vec2(dFdx(gl_FragCoord.z), dFdy(gl_FragCoord.z)) : vec2(0.0);
#endif
    vec3 positionDx = vec3(0.0);
    vec3 positionDy = vec3(0.0);
    if (global.areaLightParams.x > 0.0) {
        positionDx = dFdx(fragPos);
        positionDy = dFdy(fragPos);
    }
#endif
    EntityData ent = entities[inEntityIndex];
    int texID = int(ent.albedoTint.w);
    int uv1Mask = int(ent.alphaParams.w);
#ifndef MATERIAL_STUDIO
    bool paintedTerrain = (uv1Mask & PAINTED_TERRAIN) != 0;
    vec2 terrainDx, terrainDy;
    if (paintedTerrain) {
        // Evaluate before alpha coverage and the per-fragment layer branches.
        terrainDx = dFdx(fragColor.xy);
        terrainDy = dFdy(fragColor.xy);
    }
#endif
    vec2 colorUV = (uv1Mask & 1) != 0 ? fragTexCoord1 : fragTexCoord;
    vec4 texel = texID > 0 ? texture(texSampler[texID], colorUV) : vec4(1.0);
#ifdef MATERIAL_GROVE_IMPOSTOR
    // Angular atlas blending: sample both adjacent views and select stochastically
    // with the same screen-space dither pattern used by LOD crossfades, preserving
    // binary alpha coverage in the opaque/MASK pass.
    vec4 impostorTexelB = texID > 0 ? texture(texSampler[texID], fragImpostorTexCoordB) : vec4(1.0);
    if (texID > 0 && fragImpostorBlend > groveDitherThreshold(gl_FragCoord.xy)) {
        texel = impostorTexelB;
    }
#endif
    vec2 normalUV = (uv1Mask & 8) != 0 ? fragTexCoord1 : fragTexCoord;
    int normalTexID = int(ent.volumeColor.a);
    float normalStrength = ent.pbrParams.w;
    bool hasNormalMap = normalTexID > 0 && normalStrength != 0.0;
    vec3 tangent = fragTangent;
    vec3 bitangent = fragBitangent;

    // Reconstruct the frame in the normal map's UV set when no TANGENT was authored.
    // Take derivatives before alpha coverage discards fragments.
    vec2 uvDx, uvDy;
    if (hasNormalMap) {
        uvDx = dFdx(normalUV);
        uvDy = dFdy(normalUV);
        vec3 posDx = dFdx(fragPos), posDy = dFdy(fragPos);
        if (dot(tangent, tangent) == 0.0) {
            float det = uvDx.x * uvDy.y - uvDx.y * uvDy.x;
            if (abs(det) > 1e-6 * length(uvDx) * length(uvDy)) {
                tangent = normalize((posDx * uvDy.y - posDy * uvDx.y) * sign(det));
                bitangent = normalize((posDy * uvDx.x - posDx * uvDy.x) * sign(det));
            } else {
                hasNormalMap = false;
            }
        }
    }

#ifdef MATERIAL_GROVE
    const float groveFade = clamp(abs(fragFade), 0.0, 1.0);
    if (groveFade < 0.9999) {
        float dither = groveDitherThreshold(gl_FragCoord.xy);
        if (fragFade < 0.0) dither = 1.0 - dither;
        if (groveFade <= dither) discard;
    }
#endif
    int alphaMode = int(ent.alphaParams.y);
    float coverage = 1.0;
    if (alphaMode == ALPHA_MASK) {
        if (texel.a * fragAlpha * ent.alphaParams.x < ent.alphaParams.z) discard;
    } else if (alphaMode == ALPHA_DEPTH_BLEND) {
        coverage = texel.a * fragAlpha * ent.alphaParams.x;
        if (coverage <= 0.0) discard;
#ifndef MATERIAL_STUDIO
        // The depth pass owns the solid texels. The blend pass draws only the remaining coverage.
        if (translucent) {
            if (coverage >= SOLID_ALPHA) discard;
        } else {
            if (coverage < SOLID_ALPHA) discard;
            coverage = 1.0;
        }
#endif
    } else if (translucent) {
        coverage = clamp(ent.alphaParams.x, 0.0, 1.0);
        if (alphaMode == ALPHA_BLEND) coverage *= texel.a * fragAlpha;
        else if (alphaMode == ALPHA_LEGACY) coverage *= texel.a;
        if (coverage <= 0.0) discard;
    } else if (alphaMode == ALPHA_LEGACY && texel.a < 0.5) {
        discard;
    }

    vec3 baseColor = texel.rgb * ent.albedoTint.rgb;
#ifdef MATERIAL_STUDIO
    baseColor *= fragColor;
#else
    vec2 terrainWeights = vec2(0.0);
    float terrainBaseWeight = 1.0;
    vec3 paintedColor = vec3(0.0);
    if (paintedTerrain) {
        terrainWeights = fragTexCoord1;
        terrainBaseWeight = max(0.0, 1.0 - terrainWeights.x - terrainWeights.y);
        // Painted terrain carries meter coordinates relative to the shared texture anchor.
        vec2 meters = fragColor.xy;
        if (terrainWeights.x > 0.0) {
            paintedColor += terrainWeights.x * terrainLayerColor(int(ent.sphereBounds.x),
                ent.sphereBounds.z, meters, terrainDx, terrainDy, vec3(0.095, 0.145, 0.045));
        }
        if (terrainWeights.y > 0.0) {
            paintedColor += terrainWeights.y * terrainLayerColor(int(ent.sphereBounds.y),
                ent.pos.w, meters, terrainDx, terrainDy, vec3(0.235, 0.145, 0.080));
        }
    } else {
        baseColor *= fragColor;
    }
    bool splineRoad = (uv1Mask & SPLINE_ROAD) != 0;
    float timingPaint = 0.0;
    if (splineRoad) {
        // Road bands carry distance in meters and their paint/curb weight in UV1.
        float stripe = fragTexCoord1.x / 2.4;
        float feather = clamp(fwidth(stripe), 0.002, 0.25);
        float white = 1.0 - smoothstep(0.25 - feather, 0.25 + feather, abs(fract(stripe) - 0.5));
        white = mix(white, 0.5, smoothstep(0.2, 0.5, fwidth(stripe)));
        vec3 curbColor = mix(vec3(0.66, 0.025, 0.018), vec3(0.84, 0.83, 0.76), white);
        if (fragTexCoord1.y < -1.5) {
            float rail = smoothstep(0.43, 0.49, fragTexCoord1.x) - smoothstep(0.60, 0.66, fragTexCoord1.x);
            baseColor = mix(vec3(0.29, 0.33, 0.36), vec3(0.57, 0.61, 0.64), rail);
        } else {
            baseColor = fragTexCoord1.y < 0.0 ? vec3(0.86, 0.87, 0.83)
                : mix(baseColor, curbColor, fragTexCoord1.y);
            float lengthM = abs(ent.scale.w);
            if (lengthM > 0.0) {
                float along = fragTexCoord1.x;
                // Open tracks use 4 m of staging/runout. A circuit paints both halves of the seam.
                float line = ent.scale.w < 0.0 ? (along < lengthM * 0.5 ? 0.0 : lengthM)
                    : (along < lengthM * 0.5 ? 4.0 : lengthM - 4.0);
                float acrossLine = along - line;
                vec2 tile = vec2(acrossLine, fragTexCoord.y * ent.pos.w) / 0.44;
                vec2 aa = clamp(fwidth(tile), vec2(0.002), vec2(0.25));
                vec2 pattern = smoothstep(0.25 - aa, 0.25 + aa, abs(fract(tile + 0.25) - 0.5));
                vec3 checkers = mix(vec3(0.035), vec3(0.92, 0.93, 0.88),
                    pattern.x * pattern.y + (1.0 - pattern.x) * (1.0 - pattern.y));
                float edgeAA = clamp(fwidth(along), 0.002, 0.22);
                timingPaint = 1.0 - smoothstep(0.44 - edgeAA, 0.44 + edgeAA, abs(acrossLine));
                baseColor = mix(baseColor, checkers, timingPaint);
            }
        }
    }
#endif
    int opticsFlags = int(ent.volumeTextures.z);
    bool gltfOptics = (opticsFlags & 1) != 0;
    bool approximateGlass = (opticsFlags & 2) != 0;
#ifdef MATERIAL_AUXILIARY
    // The lightweight pass has no scene-color snapshot for refractive glass.
    approximateGlass = approximateGlass || ent.volumeParams.x > 0.0;
#endif
    bool fastGlass = translucent && alphaMode != ALPHA_DEPTH_BLEND && approximateGlass;
    vec3 importedEmission = materialEmission(ent, texSampler, fragTexCoord, fragTexCoord1);
    Surface s;
    s.albedo = baseColor;
    float faceSign = gl_FrontFacing ? 1.0 : -1.0;
    s.N = normalize(fragNormal) * faceSign;
    s.V = normalize(-fragPos);
    s.subsurface = clamp(ent.extendedPbr.x, 0.0, 1.0);
    s.anisotropy = clamp(ent.extendedPbr.w, 0.0, 1.0);
    s.coat = clamp(ent.advancedPbr.x, 0.0, 1.0);
    s.coatRoughness = clamp(ent.advancedPbr.y, 0.04, 1.0);
    s.sheen = clamp(ent.advancedPbr.z, 0.0, 1.0);

    // Planet surfaces and vegetation must orient the hemisphere and reflection
    // lookups around the local radial up, not world +Z.
    vec3 lightingUp = vec3(0.0, 0.0, 1.0);
    vec3 planetLightingCenter = vec3(0.0);
    float planetLightingRadius = 0.0;
    bool planetLighting = false;
#ifndef MATERIAL_STUDIO
#ifdef MATERIAL_GROVE
    if (fragPlanet.w > 0.0) {
        planetLightingCenter = fragPlanet.xyz;
        planetLightingRadius = fragPlanet.w;
        const vec3 radial = fragPos - planetLightingCenter;
        const float radialLength = length(radial);
        if (radialLength > 1e-4) {
            lightingUp = radial / radialLength;
            planetLighting = true;
        }
    } else
#endif
    if (ent.sphereBounds.w > 0.0) {
        planetLightingCenter = ent.planetCenter.xyz;
        planetLightingRadius = ent.sphereBounds.w;
        const vec3 radial = fragPos - planetLightingCenter;
        const float radialLength = length(radial);
        if (radialLength > 1e-4) {
            lightingUp = radial / radialLength;
            planetLighting = true;
        }
    } else if (global.skyStarMap.z > 0.5) {
        // Planet frames are sorted nearest-camera first, including airless planets.
        planetLightingCenter = global.planetAtmosphereCenter[0].xyz;
        planetLightingRadius = global.planetAtmosphereParams[0].x;
        const vec3 radial = fragPos - planetLightingCenter;
        const float radialLength = length(radial);
        if (radialLength > 1e-4) {
            lightingUp = radial / radialLength;
            planetLighting = true;
        }
    }
#endif

#ifndef MATERIAL_STUDIO
    vec3 worldPos = fragPos + global.cameraPos.xyz;
    float phase = global.params.x;
    // The engine's procedural dust is not part of an authored glTF material.
    if (!gltfOptics) {
        vec2 dustUV = worldPos.xy * 0.016 + vec2(phase * 0.045, phase * 0.022);
        float d1 = sin(dustUV.x * PI) * cos(dustUV.y * PI) * 0.5 + 0.5;
        vec2 dustUV2 = dustUV * 2.35 - vec2(phase * 0.032, phase * 0.038);
        float d2 = sin(dustUV2.x * PI) * cos(dustUV2.y * PI) * 0.5 + 0.5;
        float groundProximity = clamp(1.0 - worldPos.z / 9.0, 0.0, 1.0);
        s.albedo = mix(s.albedo, vec3(0.72, 0.36, 0.18), mix(d2, d1, 0.6) * groundProximity * 0.28);
    }
    if (paintedTerrain) s.albedo = s.albedo * terrainBaseWeight + paintedColor;
#endif

    if (hasNormalMap || s.anisotropy > 0.0) {
        tangent -= s.N * dot(s.N, tangent);
        if (dot(tangent, tangent) > 0.0) {
            s.T = normalize(tangent) * faceSign;
        } else {
            s.T = normalize(cross(abs(s.N.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0), s.N));
            hasNormalMap = false;
        }
        float handedness = dot(cross(s.N, s.T), bitangent * faceSign) < 0.0 ? -1.0 : 1.0;
        s.B = cross(s.N, s.T) * handedness;
        if (hasNormalMap) {
            vec3 normal = textureGrad(texSampler[normalTexID], normalUV, uvDx, uvDy).rgb * 2.0 - 1.0;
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
    vec3 orm = vec3(1.0);
    if (ormTexID > 0) {
        vec2 ormUV = (uv1Mask & 16) != 0 ? fragTexCoord1 : fragTexCoord;
        orm = texture(texSampler[ormTexID], ormUV).rgb;
        if (!gltfOptics) ao = orm.r;
        roughness *= orm.g;
        s.metallic *= orm.b;
    }
#ifdef MATERIAL_STUDIO
    const float ambient = 1.0;
#else
    float ambient = global.params.x;
    if (paintedTerrain) {
        roughness = dot(vec3(terrainBaseWeight, terrainWeights), vec3(roughness, 0.92, 0.82));
        s.metallic *= terrainBaseWeight;
    }
#if !defined(MATERIAL_GROVE) && !defined(MATERIAL_GROVE_IMPOSTOR)
    if ((uv1Mask & surfacePlanet) != 0) {
        PlanetSurfaceSample planet = evaluatePlanetSurface(ent, fragPlanetLocal, fragPos, s.N,
            s.albedo, roughness);
        s.albedo = planet.albedo;
        s.N = planet.normal;
        roughness = planet.roughness;
    }
#endif
#endif
    if (fastGlass) {
        float clarity = clamp(ent.volumeParams.x, 0.0, 1.0);
        int transmissionID = int(ent.volumeTextures.x);
        if (clarity > 0.0 && transmissionID > 0) {
            vec2 uv = (uv1Mask & 2) != 0 ? fragTexCoord1 : fragTexCoord;
            clarity *= texture(texSampler[transmissionID], uv).r;
        }
        float ior = max(ent.volumeParams.w, 1.0);
        float f0 = (ior - 1.0) / (ior + 1.0);
        float fresnel = ior > 1.0 ? fresnelSchlick(clamp(dot(s.N, s.V), 0.0, 1.0), vec3(f0 * f0)).r : 0.0;
        float reflected = fresnel * (1.0 - roughness);
        vec3 authoredColor = baseColor;
#ifndef MATERIAL_STUDIO
        if (paintedTerrain) authoredColor = baseColor * terrainBaseWeight + paintedColor;
#endif
        vec3 tint = clamp(authoredColor, 0.0, 1.0);
        // Ordinary alpha blending approximates colored transmission with a
        // tinted layer rather than sampling or distorting the backdrop.
        float tinted = (1.0 - reflected) * (1.0 - clarity);
        float opacity = reflected + tinted;
        // A fully clear layer still needs coverage to composite authored emission.
        if (any(greaterThan(importedEmission, vec3(0.0)))) opacity = max(opacity, 0.0001);
        if (opacity <= 0.0) discard;
        vec3 environment = reflected > 0.0
            ? sampleReflectionEnvironment(reflect(-s.V, s.N), fragPos, roughness, lightingUp) : vec3(0.0);
        float skyReflection = 1.0;
        vec4 fog = vec4(0.0, 0.0, 0.0, 1.0);
#ifndef MATERIAL_STUDIO
        skyReflection = sampleLocalAmbient(fragPos, vec3(0.0)).value.w;
        fog = evaluateFog(length(fragPos), fragPos);
#endif
        vec3 color = ((environment * reflected * skyReflection + tint * tinted) * ambient + importedEmission) / opacity;
        writeMaterial(color * fog.a + fog.rgb, s.N, roughness, coverage * opacity);
        return;
    }

    int occlusionID = int(ent.volumeTextures.w);
    if (occlusionID > 0) {
        bool occlusionUV1 = (uv1Mask & 32) != 0;
        vec2 occlusionUV = occlusionUV1 ? fragTexCoord1 : fragTexCoord;
        float occlusion = occlusionID == ormTexID && occlusionUV1 == ((uv1Mask & 16) != 0)
            ? orm.r : texture(texSampler[occlusionID], occlusionUV).r;
        ao = mix(1.0, occlusion, ent.rot.w);
    }

#ifndef MATERIAL_STUDIO
    bool exposedGround = splineRoad ? fragTexCoord1.y >= -1.5 : (uv1Mask & WEATHER_GROUND) != 0;
    float rainIntensity = clamp(global.ambientProbeParams.z, 0.0, 1.0);
    // The opaque pipeline also draws the solid texels of DepthBlend materials.
    if (rainIntensity > 0.0 && exposedGround && !translucent &&
        ent.volumeParams.x <= 0.0 && alphaMode != ALPHA_DEPTH_BLEND) {
        float exposure = smoothstep(0.18, 0.85, normalize(fragNormal).z * faceSign);
        if (exposure > 0.0 && !weatherSheltered(fragPos)) {
            float asphalt = splineRoad && fragTexCoord1.y >= 0.0
                ? (1.0 - clamp(fragTexCoord1.y, 0.0, 1.0)) * (1.0 - timingPaint) : 0.0;
            vec3 layers = vec3(terrainBaseWeight, terrainWeights); // Base, grass, dirt.
            float absorb = splineRoad ? mix(0.10, 0.30, asphalt) : dot(layers, vec3(0.20, 0.12, 0.28));
            float slickness = splineRoad ? asphalt : dot(layers, vec3(0.42, 0.12, 0.53));
            float dampTarget = splineRoad ? 0.48 : dot(layers, vec3(0.72, 0.90, 0.76));
            vec2 ground = worldPos.xy;
            float poolNoise = rainPoolNoise(ground * 0.29) * 0.77 + rainPoolNoise(ground * 0.83) * 0.23;
            float film = rainIntensity * exposure * mix(0.55, 1.0, smoothstep(0.30, 0.72, poolNoise));

            s.albedo *= 1.0 - absorb * film;
            roughness = mix(roughness, min(roughness, dampTarget),
                slickness * film * smoothstep(0.10, 0.60, rainIntensity));

            // Only asphalt holds standing water. Preserve its sampled normals
            // and let the authored aggregate vary the film's specular width.
            float pool = smoothstep(0.66, 0.84, poolNoise) * smoothstep(0.35, 0.85, rainIntensity)
                * exposure * asphalt;
            if (pool > 0.0) {
                float grain = smoothstep(0.06, 0.32, dot(baseColor, vec3(0.2126, 0.7152, 0.0722)));
                float poolRoughness = mix(0.17, 0.29, grain);
                roughness = mix(roughness, min(roughness, poolRoughness), pool);
                float poolCoat = 0.32 * pool;
                if (poolCoat > s.coat) {
                    s.coatRoughness = s.coat > 0.0 ? min(s.coatRoughness, poolRoughness) : poolRoughness;
                    s.coat = poolCoat;
                }
            }
        }
    }
#endif
    s.roughness = max(roughness, 0.04);
    s.transmission = translucent && alphaMode != ALPHA_DEPTH_BLEND
        ? clamp(ent.volumeParams.x, 0.0, 1.0) * (1.0 - s.metallic) : 0.0;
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

    float skyWeight = dot(s.N, lightingUp) * 0.5 + 0.5;
#ifdef MATERIAL_STUDIO
    vec4 localAmbient = vec4(mix(studioGround, studioSky, skyWeight), 1.0);
#else
    vec3 skyAmbient = mix(global.groundColor.rgb, global.skyColor.rgb, skyWeight);
    if (planetLighting && int(global.params.y) == 1 && planetAtmosphereActive()) {
        skyAmbient = samplePlanetAtmosphereAmbient(fragPos, s.N, lightingUp);
    }
    LocalAmbient probe = sampleLocalAmbient(fragPos, skyAmbient);
    vec4 localAmbient = probe.value;
#endif
    float planetVisibility = 1.0;
#ifndef MATERIAL_STUDIO
    if (planetLighting && length(global.sunDirection.xyz) > 0.01) {
        vec3 planetLightDirection = normalize(-global.sunDirection.xyz);
        planetVisibility = analyticPlanetShadow(fragPos, planetLightingCenter,
            planetLightingRadius, planetLightDirection);
    }
#endif
#ifdef MATERIAL_OPAQUE_SCENE
    uint debugView = global.lightingDiagnostics.x;
    vec3 rectangleDebug = vec3(0.0);
#endif
    vec3 diffuseAmbient = evaluateDiffuseAmbient(localAmbient.rgb, s, ao, ambient);
    vec3 R = reflect(-s.V, s.N);
#ifdef MATERIAL_STUDIO
    const vec3 key = normalize(vec3(-0.65, -0.7, 1.0));
    vec3 direct = evaluateSurface(s, key) * vec3(1.7, 1.62, 1.5);
    // Two softboxes at fixed world positions, evaluated with the scene's area-light BRDF.
    AreaLight strip = AreaLight(vec4(-2.4, -2.3, 1.05, 0.0),
        vec4(normalize(vec3(2.3, -2.4, 0.0)), 0.52), vec4(0, 0, 1, 1.25), vec4(1.0, 0.91, 0.8, 1.85), vec4(0.0));
    AreaLight rim = AreaLight(vec4(2.4, 1.1, 0.85, 0.0),
        vec4(normalize(vec3(-1.1, 2.4, 0.0)), 0.62), vec4(0, 0, 1, 1.05), vec4(0.71, 0.83, 1.0, 1.25), vec4(0.0));
    strip.center.xyz -= global.cameraPos.xyz;
    rim.center.xyz -= global.cameraPos.xyz;
    direct += evaluateAreaLight(s, strip, fragPos, R) + evaluateAreaLight(s, rim, fragPos, R);
#else
    vec3 direct = vec3(0.0);
    if (length(global.sunDirection.xyz) > 0.01 && global.sunDirection.w > 0.0) {
        vec3 L = normalize(-global.sunDirection.xyz);
#ifdef MATERIAL_AUXILIARY
        float shadow = 1.0;
#else
        float viewDepth = -(global.view * vec4(fragPos, 1.0)).z;
        float shadow = CalculateShadow(fragPos, s.N, viewDepth);
#endif
        shadow *= planetVisibility;

#ifndef MATERIAL_AUXILIARY
        shadow *= cloudSunVisibility(fragPos, L);
#endif
#ifdef MATERIAL_OPAQUE_SCENE
        if (debugView != DEBUG_LOCAL_DIRECT)
#endif
            direct = evaluateSurface(s, L) * global.sunColor.rgb * global.sunDirection.w * shadow;
    }

    for (int i = 0; i < int(global.pointLightParams.x); ++i) {
        float intensity = global.pointLights[i].colorAndIntensity.w;
        if (intensity <= 0.0001) continue;
        vec3 offset = global.pointLights[i].positionAndRadius.xyz - fragPos;
        float radius = global.pointLights[i].positionAndRadius.w;
        float distanceSquared = dot(offset, offset);
        if (distanceSquared == 0.0 || distanceSquared >= radius * radius) continue;
        vec3 L = normalize(offset);
        float cone = spotConeAttenuation(global.spotCones[i], -L);
        if (cone == 0.0) continue;
        float attenuation = 1.0 - distanceSquared / (radius * radius);
        direct += evaluateSurface(s, L) * global.pointLights[i].colorAndIntensity.rgb *
            intensity * attenuation * attenuation * cone;
    }

    for (int i = 0; i < int(global.areaLightParams.x); ++i) {
        AreaLight light = global.areaLights[i];
        float range = light.influence.x;
        float falloff = 1.0;
        if (range > 0.0) {
            vec3 offset = fragPos - light.center.xyz;
            float distanceSquared = dot(offset, offset);
            if (distanceSquared >= range * range) continue;
            falloff = 1.0 - smoothstep(0.8, 1.0, sqrt(distanceSquared) / range);
        }
        float visibility = 1.0;
#ifndef MATERIAL_AUXILIARY
        int tile = int(light.center.w) - 1;
        bool covered = false;
        if (tile >= 0) {
            visibility = areaLightVisibility(fragPos, s.N, positionDx, positionDy, tile, covered);
            if (range > 0.0 && !covered) visibility = 0.0;
        }
#endif
#ifdef MATERIAL_OPAQUE_SCENE
        if (debugView == DEBUG_RECTANGLE_SHADOW_LOSS) {
            if (visibility < 1.0) rectangleDebug += evaluateAreaLight(s, light, fragPos, R) * (falloff * (1.0 - visibility));
            continue;
        }
        if (debugView == DEBUG_RECTANGLE_OUTSIDE_SHADOW) {
            if (tile >= 0 && !covered && visibility > 0.0) rectangleDebug += evaluateAreaLight(s, light, fragPos, R) * visibility;
            continue;
        }
#endif
        if (visibility > 0.0) direct += evaluateAreaLight(s, light, fragPos, R) * (falloff * visibility);
    }
#endif
    float NdotV = clamp(dot(s.N, s.V), 0.0, 1.0);
    vec3 F = fresnelSchlick(NdotV, s.F0);
    vec3 coatF = s.coat * fresnelSchlick(NdotV, vec3(0.04));
    vec3 reflection;
#ifdef MATERIAL_OPAQUE_SCENE
    vec3 ssrResponse = vec3(0.0);
    vec3 replaceableEnvironment = vec3(0.0);
    bool useSSR = global.ambientProbeParams.w > 0.0;
#endif
    if (translucent) {
        vec3 baseResponse = F * (1.0 - roughness) * (1.0 - coatF);
        vec3 coatResponse = coatF * (1.0 - s.coatRoughness);
        vec3 environment = sampleReflectionEnvironment(R, fragPos, roughness, lightingUp);
#if !defined(MATERIAL_STUDIO) && !defined(MATERIAL_AUXILIARY)
        if (int(global.params.y) == 1 && global.cloudAtlas.w > 0.0 &&
            s.coat > 0.0 && s.coatRoughness < 1.0 && s.coatRoughness != roughness) {
            vec3 coatEnvironment = sampleReflectionEnvironment(R, fragPos, s.coatRoughness, lightingUp);
            reflection = environment * baseResponse + coatEnvironment * coatResponse;
        } else
#endif
        {
            reflection = environment * (baseResponse + coatResponse);
        }
    } else {
        vec3 baseResponse = opaqueEnvironmentBRDF(NdotV, roughness, s.F0) * (1.0 - coatF);
        vec3 baseEnvironment = sampleOpaqueEnvironment(R, fragPos, roughness, lightingUp) * baseResponse;
        reflection = baseEnvironment;
#ifdef MATERIAL_OPAQUE_SCENE
        if (useSSR) {
            float traceWeight = 1.0 - smoothstep(0.0, 0.6, roughness);
            ssrResponse = traceWeight * baseResponse;
            replaceableEnvironment = traceWeight * baseEnvironment;
        }
#endif
        if (s.coat > 0.0) {
            vec3 coatResponse = s.coat * opaqueEnvironmentBRDF(NdotV, s.coatRoughness, vec3(0.04));
            vec3 coatEnvironment = sampleOpaqueEnvironment(R, fragPos, s.coatRoughness, lightingUp) * coatResponse;
            reflection += coatEnvironment;
#ifdef MATERIAL_OPAQUE_SCENE
            if (useSSR) {
                float traceWeight = 1.0 - smoothstep(0.0, 0.6, s.coatRoughness);
                ssrResponse += traceWeight * coatResponse;
                replaceableEnvironment += traceWeight * coatEnvironment;
            }
#endif
        }
    }
#ifdef MATERIAL_OPAQUE_SCENE
    if (debugView != 0u) {
        vec3 color = vec3(0.0);
        switch (debugView) {
            case DEBUG_PROBE_WEIGHT:
                color = vec3(probe.weight);
                break;
            case DEBUG_PROBE_DIFFUSE:
            case DEBUG_GLOBAL_DIFFUSE: {
                vec3 globalIrradiance = (1.0 - probe.weight) * skyAmbient;
                vec3 irradiance = debugView == DEBUG_PROBE_DIFFUSE ? localAmbient.rgb - globalIrradiance : globalIrradiance;
                color = evaluateDiffuseAmbient(irradiance, s, ao, ambient) * (1.0 - coatF);
                break;
            }
            case DEBUG_PROBE_SPECULAR_ADDED:
            case DEBUG_PROBE_SPECULAR_SUPPRESSED: {
                float delta = localAmbient.w - 1.0;
                color = reflection * ambient * (debugView == DEBUG_PROBE_SPECULAR_ADDED ? max(delta, 0.0) : max(-delta, 0.0));
                break;
            }
            case DEBUG_GLOBAL_SPECULAR:
                color = reflection * ambient; // Before the local multiplier or SSR replacement.
                break;
            case DEBUG_LOCAL_DIRECT:
                color = direct;
                break;
            case DEBUG_RECTANGLE_SHADOW_LOSS:
            case DEBUG_RECTANGLE_OUTSIDE_SHADOW:
                color = rectangleDebug;
                break;
        }
        outReflectionResponse = vec4(0.0);
        outReplaceableEnvironment = vec4(0.0);
        writeMaterial(color, s.N, roughness, coverage);
        return;
    }
#endif
    reflection *= ambient * localAmbient.w;
    vec3 surface = direct + diffuseAmbient * (1.0 - coatF) + reflection
        + s.albedo * ent.pbrParams.z + importedEmission;
    vec4 fog = vec4(0.0, 0.0, 0.0, 1.0);
#ifndef MATERIAL_STUDIO
    fog = evaluateFog(length(fragPos), fragPos);
#endif
#ifdef MATERIAL_OPAQUE_SCENE
    float ssrVisibility = ambient * localAmbient.w * fog.a;
    outReflectionResponse = vec4(ssrResponse * ssrVisibility, 0.0);
    outReplaceableEnvironment = vec4(replaceableEnvironment * ssrVisibility, 0.0);
#endif
    vec3 result = surface * fog.a + fog.rgb;
#if !defined(MATERIAL_OPAQUE_SCENE) && !defined(MATERIAL_AUXILIARY)
    if (s.transmission > 0.0) {
#ifdef MATERIAL_STUDIO
        vec2 uv = gl_FragCoord.xy * global.cameraPos.w;
#else
        vec2 uv = gl_FragCoord.xy / vec2(textureSize(refractionTexture, 0));
#endif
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
        // Match the Khronos sample renderer's IOR response: no microfacet
        // refraction at IOR 1.0, full roughness at IOR 1.5 and above.
        float transmissionRoughness = roughness * clamp(2.0 * (ior - 1.0), 0.0, 1.0);
#ifdef MATERIAL_STUDIO
        vec3 background = studioBackdrop(clamp(uv, 0.0, 1.0), transmissionRoughness);
#else
        float lod = transmissionRoughness * float(textureQueryLevels(refractionTexture) - 1);
        vec3 background = sampleRoughTransmission(clamp(uv, 0.0, 1.0), lod, glassDepthGradient);
#endif
        vec3 attenuation = vec3(1.0);
        if (thickness > 0.0 && ent.volumeParams.z > 0.0) {
            attenuation = pow(clamp(ent.volumeColor.rgb, 0.0, 1.0), vec3(thickness / ent.volumeParams.z));
        }
        if (gltfOptics) attenuation *= baseColor;
        // The snapshot already contains the foreground fog; don't apply it twice.
        result += max(background - fog.rgb, 0.0) * attenuation *
            s.transmission * (1.0 - F) * (1.0 - coatF);
    }
#endif

#ifndef MATERIAL_STUDIO
    if (ent.sphereBounds.w > 0.0) {
        float rim = pow(1.0 - NdotV, 3.0);
        float sunScatter = max(dot(s.N, normalize(global.sunDirection.xyz)), 0.0) * 0.5 + 0.5;
        float rimStrength = (uv1Mask & surfacePlanet) != 0 ? max(ent.sphereBounds.z, 0.0) : 1.0;
        result += ent.volumeColor.rgb * rim * sunScatter * rimStrength;
    }
#endif
    writeMaterial(result, s.N, roughness, coverage);
}
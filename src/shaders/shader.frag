#version 450
#extension GL_GOOGLE_include_directive : require
#include "spot_cone.glsl"
#include "material_entity.glsl"

layout(location = 0) in vec3 fragColor;
layout(location = 1) in vec2 fragTexCoord;
layout(location = 2) in vec3 fragNormal;
layout(location = 3) in vec3 fragPos;
layout(location = 4) in vec3 fragTangent;
layout(location = 5) in vec3 fragBitangent;
layout(location = 6) in flat int inEntityIndex;
layout(location = 7) in vec2 fragTexCoord1; 

layout(location = 0) out vec4 outColor;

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
    
    // --- POINT LIGHTS ---
    vec4 pointLightParams; // x = count (No stray 'int' variables here!)
    PointLight pointLights[64];
    vec4 fogOfWarParams;
    vec4 fogClearSources[64];
    SpotCone spotCones[64];
} global;

// Exponential Height Fog MATH
vec3 ApplyFog(vec3 rgb, float dist, vec3 fragPos) {
    float fogDensity = global.fogColor.a;
    if (fogDensity <= 0.0001) return rgb; // Safely early-out if fog is disabled

    float fogFalloff = max(global.fogParams.x, 0.001);
    float maxOpacity = clamp(global.fogParams.y, 0.0, 1.0);
    float fogStart   = max(global.fogParams.z, 0.0);
    float fogFloor   = global.fogParams.w;

    vec3 worldPos = fragPos + global.cameraPos.xyz;
    vec3 ray = fragPos;
    float rayLen = max(dist, 0.001);
    vec3 v = ray / rayLen;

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

    float transmittance = clamp(exp(-tau), 1.0 - maxOpacity, 1.0);
    return mix(global.fogColor.rgb, rgb, transmittance);
}

vec2 EquirectangularUV(vec3 v) {
    // Z is now the vertical axis (asin), and Y/X form the horizontal plane (atan)
    vec2 uv = vec2(atan(v.y, v.x), asin(v.z)); 
    uv *= vec2(0.1591, 0.3183);
    uv += 0.5;
    return uv;
}

const float PI = 3.14159265359;

// Calculates how many micro-facets are aligned with the halfway vector (The highlight shape)
float DistributionGGX(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;

    float num = a2;
    float denom = (NdotH2 * (a2 - 1.0) + 1.0);
    denom = PI * denom * denom;

    return num / denom;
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

vec3 PrincipleDiffuse(float NdotL, float NdotV, float LdotH, float roughness, float subsurface, vec3 albedo) {
    float FL = pow(clamp(1.0 - NdotL, 0.0, 1.0), 5.0);
    float FV = pow(clamp(1.0 - NdotV, 0.0, 1.0), 5.0);
    float Fd90 = 0.5 + 2.0 * roughness * LdotH * LdotH;
    float lightScatter = 1.0 + (Fd90 - 1.0) * FL;
    float viewScatter  = 1.0 + (Fd90 - 1.0) * FV;
    vec3 baseDiffuse = albedo * PI * lightScatter * viewScatter;
    float Fss90 = roughness * LdotH * LdotH;
    float lightScatterSS = 1.0 + (Fss90 - 1.0) * FL;
    float viewScatterSS  = 1.0 + (Fss90 - 1.0) * FV;
    vec3 ssDiffuse = 1.25 * albedo * PI * (lightScatterSS * viewScatterSS * (1.0 / (NdotL + NdotV + 0.0001) - 0.5) + 0.5);
    return mix(baseDiffuse, ssDiffuse, subsurface) / PI;
}

// Calculates geometric shadowing (micro-facets casting shadows on each other)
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

// Calculates the Fresnel effect (more reflective at grazing angles)
vec3 fresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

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
    float shadow = SamplePCF(projCoords, cascadeIndex);

    // ==========================================
    // 1. CROSS-CASCADE BLENDING
    // ==========================================
    float currentSplitDist = global.cascadeSplits[cascadeIndex];
    float blendBand = 5.0; 
    
    if (cascadeIndex < 3 && viewDepth > (currentSplitDist - blendBand)) {
        vec4 nextLightSpace = global.lightSpaceMatrices[cascadeIndex + 1] * vec4(worldPos + bias, 1.0);
        vec3 nextCoords = nextLightSpace.xyz / nextLightSpace.w;
        nextCoords.xy = nextCoords.xy * 0.5 + 0.5;
        float nextShadow = SamplePCF(nextCoords, cascadeIndex + 1);
        float blendFactor = smoothstep(currentSplitDist - blendBand, currentSplitDist, viewDepth);
        shadow = mix(shadow, nextShadow, blendFactor);
    }

    // ==========================================
    // 2. FAR DISTANCE FADE
    // ==========================================
    float maxShadowDist = global.cascadeSplits[3];
    float fadeBand = 15.0; 
    float fadeFactor = smoothstep(maxShadowDist - fadeBand, maxShadowDist, viewDepth);
    return mix(shadow, 1.0, fadeFactor);
}

void main() {
    EntityData ent = entities[inEntityIndex];
    int texID = int(ent.albedoTint.w);
    vec3 baseColor = ent.albedoTint.rgb;
    
    vec4 albedoSample = texture(texSampler[texID], fragTexCoord);
    
    // Standard Alpha cutout for opaque objects (leaves, fences, etc.)
    if (albedoSample.a < 0.5) {
        discard;
    }

    vec3 albedo = albedoSample.rgb * baseColor * fragColor;

    // --- NORMAL MAPPING ---
    vec3 N = normalize(fragNormal);
    vec3 T = normalize(fragTangent);   
    vec3 B = normalize(fragBitangent); 
    float normalStr = ent.pbrParams.w;
    int normalTexID = int(ent.volumeColor.a);
    
    if (normalStr > 0.0 && normalTexID > 0) {
        vec3 mapNormal = texture(texSampler[normalTexID], fragTexCoord).rgb;
        mapNormal = mapNormal * 2.0 - 1.0;
        mapNormal.xy *= normalStr;
        if (length(mapNormal) > 0.001) {
            mapNormal = normalize(mapNormal);
            // Just update T, don't re-declare it!
            T = normalize(T - dot(T, N) * N); 
            mat3 TBN = mat3(T, B, N);
            N = normalize(TBN * mapNormal);
        }
    }

    // --- LIGHTING VECTORS ---
    // In RTE, the camera is always at exactly 0,0,0!
    vec3 V = normalize(-fragPos);
    // Give L a safe fallback, but ensure it points TOWARDS the sun when active
    vec3 L = vec3(0.0, 0.0, 1.0); 
    if (length(global.sunDirection.xyz) > 0.01) {
        L = normalize(-global.sunDirection.xyz); 
    }
    vec3 H = normalize(V + L);

    // --- ORM EXTRACTION ---
    float roughness = max(ent.pbrParams.x, 0.04); // Clamped to prevent NaN!
    float metallic  = ent.pbrParams.y;
    float emission  = ent.pbrParams.z;
    float ao        = 1.0; 

    int ormTexID = int(ent.advancedPbr.w);
    if (ormTexID > 0) {
        vec3 ormSample = texture(texSampler[ormTexID], fragTexCoord).rgb;
        ao        = ormSample.r;             
        roughness = max(roughness * ormSample.g, 0.04); 
        metallic  = metallic * ormSample.b;  
    }

    float subsurface         = ent.extendedPbr.x;
    float specularAmount     = ent.extendedPbr.y;
    float specularTint       = ent.extendedPbr.z;
    float anisotropic        = ent.extendedPbr.w;

    // --- BASE REFLECTIVITY (F0) ---
    float luminance = dot(albedo, vec3(0.3, 0.59, 0.11));
    vec3 tintColor = luminance > 0.0 ? albedo / luminance : vec3(1.0);
    
    vec3 F0_base = mix(vec3(1.0), tintColor, specularTint) * specularAmount * 0.08; 
    vec3 F0 = mix(F0_base, albedo, metallic);

    // --- HEMISPHERE GI (with AO!) ---
    float skyWeight = N.z * 0.5 + 0.5;
    
    // Grab ambient slider from the UI
    float ambientIntensity = global.params.x;

    // Multiply the base hemisphere light by the slider 
    vec3 hemiAmbient = mix(global.groundColor.rgb, global.skyColor.rgb, skyWeight) * albedo * 0.15 * ao * ambientIntensity;

    // --- 1. DIRECTIONAL LIGHT & SHADOWS ---
    vec3 directLight = vec3(0.0);
    float viewDist = length(global.cameraPos.xyz - fragPos);
    float shadowFactor = CalculateShadow(fragPos, N, viewDist); 

    if (length(global.sunDirection.xyz) > 0.01) {
        float NdotL = max(dot(N, L), 0.0);
        float NdotV = max(dot(N, V), 0.0);
        
        // --- BASE LAYER (Standard GGX) ---
        float NDF;
        if (anisotropic > 0.01) {
            // Requires T (Tangent) and B (Bitangent) which you already extract for Normal Mapping!
            NDF = DistributionGGXAnisotropic(N, H, T, B, roughness, anisotropic);
        } else {
            NDF = DistributionGGX(N, H, roughness);
        } 
        float G   = GeometrySmith(N, V, L, roughness);
        vec3 F    = fresnelSchlick(max(dot(H, V), 0.0), F0);
        
        vec3 numerator    = NDF * G * F;
        float denominator = 4.0 * NdotV * NdotL + 0.0001;
        vec3 baseSpecular = numerator / denominator;
        
        vec3 kS = F;
        vec3 kD = vec3(1.0) - kS;
        kD *= 1.0 - metallic;

        float LdotH = max(dot(L, H), 0.0);
        vec3 finalDiffuse = PrincipleDiffuse(NdotL, NdotV, LdotH, roughness, subsurface, albedo);

        // --- CLEARCOAT LAYER (Varnish / Car Paint) ---
        float ccWeight    = ent.advancedPbr.x;
        float ccRoughness = max(ent.advancedPbr.y, 0.04); 
        
        float ccNDF = DistributionGGX(N, H, ccRoughness);
        float ccG   = GeometrySmith(N, V, L, ccRoughness);
        vec3 ccF    = fresnelSchlick(max(dot(H, V), 0.0), vec3(0.04)); 
        
        vec3 ccSpecular = (ccNDF * ccG * ccF) / denominator;

        // --- SHEEN LAYER (Velvet / Peach Fuzz) ---
        float sheenWeight = ent.advancedPbr.z;
        vec3 sheenColor = albedo * sheenWeight * pow(clamp(1.0 - NdotV, 0.0, 1.0), 4.0) * pow(clamp(1.0 - NdotL, 0.0, 1.0), 4.0);

        // --- ENERGY CONSERVATION & BLENDING ---
        vec3 baseLight = (kD * finalDiffuse + baseSpecular);
        baseLight = mix(baseLight, baseLight * (vec3(1.0) - ccF), ccWeight);

        vec3 radiance = global.sunColor.rgb * global.sunDirection.w;
        directLight = (baseLight + (ccSpecular * ccWeight) + sheenColor) * radiance * NdotL * shadowFactor;
    }

    // --- 2. POINT LIGHTS (GGX + CLEARCOAT) ---
    vec3 pointLightAccum = vec3(0.0);
    int pLightCount = int(global.pointLightParams.x);

    for(int i = 0; i < pLightCount; i++) {
        vec3 lightPos = global.pointLights[i].positionAndRadius.xyz;
        float radius = global.pointLights[i].positionAndRadius.w;
        vec3 lightColor = global.pointLights[i].colorAndIntensity.xyz;
        float intensity = global.pointLights[i].colorAndIntensity.w;
        if (intensity <= 0.0001) continue;

        vec3 L_pt = lightPos - fragPos;
        float distanceSquared = dot(L_pt, L_pt);
        if (distanceSquared == 0.0 || distanceSquared >= radius * radius) continue;
        L_pt = normalize(L_pt);
        float cone = spotConeAttenuation(global.spotCones[i], -L_pt);
        if (cone == 0.0) continue;
        vec3 H_pt = normalize(V + L_pt);

        float attenuation = 1.0 - distanceSquared / (radius * radius);
        attenuation *= attenuation * cone;

        float NdotL_pt = max(dot(N, L_pt), 0.0);
        float NdotV_pt = max(dot(N, V), 0.0);
        
        // --- BASE LAYER ---
        float NDF_pt = DistributionGGX(N, H_pt, roughness);   
        float G_pt   = GeometrySmith(N, V, L_pt, roughness);      
        vec3 F_pt    = fresnelSchlick(max(dot(H_pt, V), 0.0), F0);       
        
        vec3 numerator_pt    = NDF_pt * G_pt * F_pt;
        float denominator_pt = 4.0 * NdotV_pt * NdotL_pt + 0.0001;
        vec3 baseSpecular_pt = numerator_pt / denominator_pt;
        
        vec3 kS_pt = F_pt;
        vec3 kD_pt = vec3(1.0) - kS_pt;
        kD_pt *= 1.0 - metallic;

        float LdotH_pt = max(dot(L_pt, H_pt), 0.0);
        vec3 finalDiffuse_pt = PrincipleDiffuse(NdotL_pt, NdotV_pt, LdotH_pt, roughness, subsurface, albedo);

        // --- CLEARCOAT LAYER ---
        float ccWeight    = ent.advancedPbr.x;
        float ccRoughness = max(ent.advancedPbr.y, 0.04);
        
        float ccNDF_pt = DistributionGGX(N, H_pt, ccRoughness);
        float ccG_pt   = GeometrySmith(N, V, L_pt, ccRoughness);
        vec3 ccF_pt    = fresnelSchlick(max(dot(H_pt, V), 0.0), vec3(0.04)); 
        
        vec3 ccSpecular_pt = (ccNDF_pt * ccG_pt * ccF_pt) / denominator_pt;

        // --- SHEEN LAYER ---
        float sheenWeight = ent.advancedPbr.z;
        vec3 sheenColor_pt = albedo * sheenWeight * pow(clamp(1.0 - NdotV_pt, 0.0, 1.0), 4.0) * pow(clamp(1.0 - NdotL_pt, 0.0, 1.0), 4.0);

        // --- BLENDING ---
        vec3 baseLight_pt = (kD_pt * finalDiffuse_pt + baseSpecular_pt);
        baseLight_pt = mix(baseLight_pt, baseLight_pt * (vec3(1.0) - ccF_pt), ccWeight);

        vec3 radiance_pt = lightColor * intensity * attenuation;
        pointLightAccum += (baseLight_pt + (ccSpecular_pt * ccWeight) + sheenColor_pt) * radiance_pt * NdotL_pt;
    }

    // --- 3. COMBINE ALL LIGHTING ---
    vec3 emissive = albedo * emission + materialEmission(ent, texSampler, fragTexCoord, fragTexCoord1);
    vec3 finalColor = directLight + pointLightAccum + hemiAmbient + emissive;

    // --- SKYBOX REFLECTION ---
    vec3 R = reflect(-V, N);
    vec3 skyRefl = vec3(0.0);
    int skyType = int(global.params.y);

    if (skyType == 0) {
        skyRefl = global.skyColor.rgb;
    } 
    if (skyType == 1) {
        float upBlend = smoothstep(-0.2, 0.4, R.z);
        skyRefl = mix(global.groundColor.rgb, global.skyColor.rgb, upBlend);
       
        // INVERT the sun vector here as well for the specular highlight!
        float sunDot = max(dot(R, normalize(-global.sunDirection.xyz)), 0.0);
        skyRefl += global.sunColor.rgb * global.sunDirection.w * pow(sunDot, 256.0);
    }
    else {
        skyRefl = texture(skyTexture, normalize(R)).rgb;
    }
    
    skyRefl *= (1.0 - roughness);
    
    // --- AMBIENT REFLECTION (GGX) ---
    vec3 F_ambient = fresnelSchlick(max(dot(N, V), 0.0), F0);
    
    // Dim the HDR skybox reflection based on the UI slider 
    vec3 finalReflection = skyRefl * F_ambient * ambientIntensity;

    vec3 finalOutput = finalColor + finalReflection;

    // Fog Integration: fragPos is already camera-relative vector
    float dist = length(fragPos);
    finalOutput = ApplyFog(finalOutput, dist, fragPos);

    outColor = vec4(finalOutput, albedoSample.a);
}
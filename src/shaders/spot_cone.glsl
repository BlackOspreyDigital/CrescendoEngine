struct SpotCone {
    vec4 directionAndInnerCos;
    float outerCos;
};

float spotConeAttenuation(SpotCone cone, vec3 lightToSurface) {
    if (cone.outerCos <= 0.0) return 1.0; // Point light
    float alignment = dot(cone.directionAndInnerCos.xyz, lightToSurface);
    float innerCos = cone.directionAndInnerCos.w;
    return innerCos > cone.outerCos ? smoothstep(cone.outerCos, innerCos, alignment)
                                   : step(cone.outerCos, alignment);
}

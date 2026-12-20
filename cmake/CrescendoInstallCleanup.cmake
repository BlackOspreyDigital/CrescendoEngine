# Remove upstream dependency install artifacts that are not part of the
# config-specific Crescendo SDK layout. Required bundled libraries are installed
# under lib/crescendo/<Config>; Jolt public headers under include/Jolt.

if (NOT DEFINED CMAKE_INSTALL_PREFIX OR CMAKE_INSTALL_PREFIX STREQUAL "")
    return()
endif()

set(_prefix "${CMAKE_INSTALL_PREFIX}")

# Upstream Jolt/ENet/Ozz install to top-level lib/ and include/ directories.
file(REMOVE
    "${_prefix}/lib/libJolt.a"
    "${_prefix}/lib/libenet.a"
    "${_prefix}/include/enet.h"
    "${_prefix}/include/Jolt/Jolt.cmake"
)
file(GLOB _crescendo_unwanted_ozz_libs
    "${_prefix}/lib/libozz*.a"
    "${_prefix}/lib/libozz*.so*"
)
if (_crescendo_unwanted_ozz_libs)
    file(REMOVE ${_crescendo_unwanted_ozz_libs})
endif()
file(REMOVE_RECURSE
    "${_prefix}/lib/cmake/enet"
    "${_prefix}/include/ozz"
    "${_prefix}/share/doc/ozz-animation"
)
file(REMOVE "${_prefix}/bin/tools/gltf2ozz")
file(GLOB _crescendo_remaining_bin_tools "${_prefix}/bin/tools/*")
if (NOT _crescendo_remaining_bin_tools)
    file(REMOVE_RECURSE "${_prefix}/bin/tools")
endif()

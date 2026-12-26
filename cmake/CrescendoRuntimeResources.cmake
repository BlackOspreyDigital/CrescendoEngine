# Installed SDK runtime resource staging helper.
# Stages the installed engine configuration and precompiled shaders beside a
# consumer executable without requiring the original SDK source or build tree.

function(crescendo_add_runtime_resources target)
    if (NOT TARGET "${target}")
        message(FATAL_ERROR "crescendo_add_runtime_resources: unknown target '${target}'")
    endif()
    get_target_property(_crescendo_target_type "${target}" TYPE)
    if (NOT _crescendo_target_type STREQUAL "EXECUTABLE")
        message(FATAL_ERROR "crescendo_add_runtime_resources: target '${target}' must be an executable")
    endif()
    if (NOT DEFINED CRESCENDO_INSTALLED_RESOURCE_DIR)
        message(FATAL_ERROR "crescendo_add_runtime_resources: CRESCENDO_INSTALLED_RESOURCE_DIR is not set")
    endif()
    set(_crescendo_resource_root "${CRESCENDO_INSTALLED_RESOURCE_DIR}")
    set(_crescendo_config "${_crescendo_resource_root}/conf/engine_settings.toml")
    if (NOT EXISTS "${_crescendo_config}")
        message(FATAL_ERROR "crescendo_add_runtime_resources: installed engine configuration is missing: ${_crescendo_config}")
    endif()
    file(GLOB _crescendo_shaders "${_crescendo_resource_root}/shaders/*.spv")
    if (NOT _crescendo_shaders)
        message(FATAL_ERROR "crescendo_add_runtime_resources: installed runtime shaders are missing under ${_crescendo_resource_root}/shaders")
    endif()

    # Check resources even when the executable does not need to link.
    add_custom_target("${target}_CrescendoRuntimeResources"
        COMMAND "${CMAKE_COMMAND}"
            "-Druntime_dir=$<TARGET_FILE_DIR:${target}>"
            "-Dconfig=${_crescendo_config}"
            "-Dshaders=${_crescendo_shaders}"
            -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/CrescendoStageRuntimeResources.cmake"
        VERBATIM
    )
    add_dependencies("${target}" "${target}_CrescendoRuntimeResources")
endfunction()

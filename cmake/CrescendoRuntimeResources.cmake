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

    set(_crescendo_link_depends "${_crescendo_config}" ${_crescendo_shaders})
    set_property(TARGET "${target}" APPEND PROPERTY LINK_DEPENDS ${_crescendo_link_depends})

    set(_crescendo_stage_commands
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/shaders"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/conf"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_crescendo_config}" "$<TARGET_FILE_DIR:${target}>/conf/engine_settings.toml"
    )
    foreach(_crescendo_shader IN LISTS _crescendo_shaders)
        get_filename_component(_crescendo_shader_name "${_crescendo_shader}" NAME)
        list(APPEND _crescendo_stage_commands
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_crescendo_shader}" "$<TARGET_FILE_DIR:${target}>/shaders/${_crescendo_shader_name}"
        )
    endforeach()
    add_custom_command(TARGET "${target}" POST_BUILD ${_crescendo_stage_commands} VERBATIM)
endfunction()

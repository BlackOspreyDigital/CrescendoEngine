# Compile project GLSL with the same compiler and naming convention as the
# engine. The generated SPIR-V belongs to the project, not the SDK resources.
function(crescendo_compile_project_shaders target)
    cmake_parse_arguments(PARSE_ARGV 1 shader "" "OUTPUT_DIRECTORY" "SOURCES;INCLUDE_DIRECTORIES")
    if(NOT TARGET "${target}" OR NOT shader_OUTPUT_DIRECTORY OR NOT shader_SOURCES
        OR shader_UNPARSED_ARGUMENTS OR shader_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "crescendo_compile_project_shaders: expected target, OUTPUT_DIRECTORY and SOURCES")
    endif()
    find_program(CRESCENDO_PROJECT_GLSLC glslc REQUIRED)
    find_program(CRESCENDO_PROJECT_SPIRV_VAL spirv-val REQUIRED)
    cmake_path(ABSOLUTE_PATH shader_OUTPUT_DIRECTORY BASE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" NORMALIZE)
    set(include_dirs)
    set(include_args)
    foreach(directory IN LISTS shader_INCLUDE_DIRECTORIES)
        cmake_path(ABSOLUTE_PATH directory BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
        list(APPEND include_dirs "${directory}")
        cmake_path(RELATIVE_PATH directory BASE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" OUTPUT_VARIABLE relative_directory)
        list(APPEND include_args "-I${relative_directory}")
    endforeach()
    set(shader_target "${target}_CrescendoProjectShaders")
    if(NOT TARGET "${shader_target}")
        add_custom_target("${shader_target}")
        add_dependencies("${target}" "${shader_target}")
    endif()
    set(outputs)
    foreach(source IN LISTS shader_SOURCES)
        cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
        cmake_path(GET source FILENAME name)
        if(NOT name MATCHES "\\.(vert|frag)$")
            message(FATAL_ERROR "Unsupported project graphics shader stage: ${source}")
        endif()
        cmake_path(APPEND shader_OUTPUT_DIRECTORY "${name}.spv" OUTPUT_VARIABLE output)
        if(output IN_LIST outputs)
            message(FATAL_ERROR "Duplicate project shader output: ${output}")
        endif()
        list(APPEND outputs "${output}")

        # A single target owns each artifact, even if unrelated consumers
        # (possibly from different directories) depend on it in parallel.
        string(SHA256 output_id "${output}")
        set(producer "_CrescendoProjectShader_${output_id}")
        cmake_path(RELATIVE_PATH source BASE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" OUTPUT_VARIABLE relative_source)
        set(recipe "${source}\n${include_dirs}\n${CRESCENDO_PROJECT_GLSLC}\n${CRESCENDO_PROJECT_SPIRV_VAL}")
        if(TARGET "${producer}")
            get_target_property(existing_recipe "${producer}" _CRESCENDO_SHADER_RECIPE)
            if(NOT "${existing_recipe}" STREQUAL "${recipe}")
                message(FATAL_ERROR "Conflicting project shader commands for output: ${output}")
            endif()
            add_dependencies("${shader_target}" "${producer}")
            continue()
        endif()

        # glslc writes raw input/include paths to its depfile. Relative paths
        # keep the project's absolute parent path out of those raw fields.
        cmake_path(RELATIVE_PATH output BASE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" OUTPUT_VARIABLE dep_target)
        string(REPLACE "$" "$$" dep_target "${dep_target}")
        string(REPLACE " " "\\ " dep_target "${dep_target}")
        string(REPLACE "#" "\\#" dep_target "${dep_target}")

        # Make does not rebuild custom commands just because their recipe
        # changed (for instance when the include search order changes).
        set(recipe_file "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${producer}.txt")
        file(CONFIGURE OUTPUT "${recipe_file}" CONTENT "@recipe@\n" @ONLY)
        add_custom_command(
            OUTPUT "${output}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${shader_OUTPUT_DIRECTORY}"
            # Keep GLSL discard as core OpKill rather than requiring the optional
            # shaderDemoteToHelperInvocation device feature of SPIR-V 1.6 output.
            COMMAND "${CRESCENDO_PROJECT_GLSLC}" --target-env=vulkan1.3 --target-spv=spv1.3 ${include_args}
                -MD -MF "${output}.d" -o "${output}.tmp" -MT "${dep_target}" "${relative_source}"
            COMMAND "${CRESCENDO_PROJECT_SPIRV_VAL}" --target-env vulkan1.3 "${output}.tmp"
            COMMAND "${CMAKE_COMMAND}" -E rename "${output}.tmp" "${output}"
            DEPENDS "${source}" "${CRESCENDO_PROJECT_GLSLC}" "${CRESCENDO_PROJECT_SPIRV_VAL}"
                "${CMAKE_CURRENT_FUNCTION_LIST_FILE}" "${recipe_file}"
            DEPFILE "${output}.d"
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
            VERBATIM
        )
        add_custom_target("${producer}" DEPENDS "${output}")
        set_property(TARGET "${producer}" PROPERTY _CRESCENDO_SHADER_RECIPE "${recipe}")
        add_dependencies("${shader_target}" "${producer}")
    endforeach()
endfunction()

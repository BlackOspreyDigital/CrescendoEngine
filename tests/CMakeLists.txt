add_executable(crescendo_project_shader_validation_test
    project_shader_validation_test.cpp
    ${CMAKE_SOURCE_DIR}/src/servers/rendering/ProjectShaderValidation.cpp
)
target_include_directories(crescendo_project_shader_validation_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_features(crescendo_project_shader_validation_test PRIVATE cxx_std_17)
target_link_libraries(crescendo_project_shader_validation_test PRIVATE SPIRV-Tools SPIRV-Headers::SPIRV-Headers)
add_test(NAME crescendo_project_shader_validation_test COMMAND crescendo_project_shader_validation_test)
set_tests_properties(crescendo_project_shader_validation_test PROPERTIES LABELS "unit")

add_executable(crescendo_flux_test flux_test.cpp)
target_link_libraries(crescendo_flux_test PRIVATE Crescendo::Core)
add_test(NAME crescendo_flux_test COMMAND crescendo_flux_test)
set_tests_properties(crescendo_flux_test PROPERTIES LABELS "unit")

add_executable(crescendo_flux_asset_test flux_asset_test.cpp)
target_link_libraries(crescendo_flux_asset_test PRIVATE Crescendo::Core)
target_compile_features(crescendo_flux_asset_test PRIVATE cxx_std_17)
target_compile_options(crescendo_flux_asset_test PRIVATE -Wall)
target_compile_definitions(crescendo_flux_asset_test PRIVATE
    CRESCENDO_FLUX_ASSET_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/flux_asset_host"
)
add_test(NAME crescendo_flux_asset_test COMMAND crescendo_flux_asset_test)
set_tests_properties(crescendo_flux_asset_test PROPERTIES LABELS "unit" TIMEOUT 60)

add_executable(crescendo_grove_procedural_test grove_procedural_test.cpp)
target_link_libraries(crescendo_grove_procedural_test PRIVATE Crescendo::Core)
target_include_directories(crescendo_grove_procedural_test PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/deps)
target_compile_features(crescendo_grove_procedural_test PRIVATE cxx_std_17)
add_test(NAME crescendo_grove_procedural_test COMMAND crescendo_grove_procedural_test)
set_tests_properties(crescendo_grove_procedural_test PROPERTIES LABELS "unit" TIMEOUT 60)

add_executable(crescendo_grove_hiz_test grove_hiz_test.cpp)
target_include_directories(crescendo_grove_hiz_test PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/include)
target_compile_features(crescendo_grove_hiz_test PRIVATE cxx_std_17)
target_compile_options(crescendo_grove_hiz_test PRIVATE -Wall)
target_compile_definitions(crescendo_grove_hiz_test PRIVATE GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS)
add_test(NAME crescendo_grove_hiz_test COMMAND crescendo_grove_hiz_test)
set_tests_properties(crescendo_grove_hiz_test PROPERTIES LABELS "unit")

add_executable(crescendo_grove_test grove_test.cpp)
target_link_libraries(crescendo_grove_test PRIVATE Crescendo::Core)
target_include_directories(crescendo_grove_test PRIVATE ${CMAKE_SOURCE_DIR})
add_test(NAME crescendo_grove_test COMMAND crescendo_grove_test)
set_tests_properties(crescendo_grove_test PROPERTIES LABELS "unit")

add_executable(crescendo_grove_vegetation_test grove_vegetation_test.cpp)
target_link_libraries(crescendo_grove_vegetation_test PRIVATE Crescendo::Core)
target_compile_features(crescendo_grove_vegetation_test PRIVATE cxx_std_17)
add_test(NAME crescendo_grove_vegetation_test COMMAND crescendo_grove_vegetation_test)
set_tests_properties(crescendo_grove_vegetation_test PROPERTIES LABELS "unit")

add_executable(crescendo_grove_scatter_test grove_scatter_test.cpp)
target_link_libraries(crescendo_grove_scatter_test PRIVATE Crescendo::Core)
target_include_directories(crescendo_grove_scatter_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_features(crescendo_grove_scatter_test PRIVATE cxx_std_17)
add_test(NAME crescendo_grove_scatter_test COMMAND crescendo_grove_scatter_test)
set_tests_properties(crescendo_grove_scatter_test PROPERTIES LABELS "unit")

add_executable(crescendo_grove_surface_scatter_test grove_surface_scatter_test.cpp)
target_link_libraries(crescendo_grove_surface_scatter_test PRIVATE Crescendo::Core)
target_include_directories(crescendo_grove_surface_scatter_test PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_compile_features(crescendo_grove_surface_scatter_test PRIVATE cxx_std_17)
target_compile_options(crescendo_grove_surface_scatter_test PRIVATE -Wall)
add_test(NAME crescendo_grove_surface_scatter_test COMMAND crescendo_grove_surface_scatter_test)
set_tests_properties(crescendo_grove_surface_scatter_test PROPERTIES LABELS "unit" TIMEOUT 60)

add_executable(crescendo_voxel_planet_test voxel_planet_test.cpp)
target_link_libraries(crescendo_voxel_planet_test PRIVATE Crescendo::Core)
target_include_directories(crescendo_voxel_planet_test PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_compile_features(crescendo_voxel_planet_test PRIVATE cxx_std_17)
target_compile_options(crescendo_voxel_planet_test PRIVATE -Wall)
add_test(NAME crescendo_voxel_planet_test COMMAND crescendo_voxel_planet_test)
set_tests_properties(crescendo_voxel_planet_test PROPERTIES LABELS "unit" TIMEOUT 60)

add_executable(crescendo_planet_contract_test planet_contract_test.cpp)
target_link_libraries(crescendo_planet_contract_test PRIVATE Crescendo::SpectraHost)
target_include_directories(crescendo_planet_contract_test PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_compile_features(crescendo_planet_contract_test PRIVATE cxx_std_17)
target_compile_options(crescendo_planet_contract_test PRIVATE -Wall)
add_test(NAME crescendo_planet_contract_test COMMAND crescendo_planet_contract_test)
set_tests_properties(crescendo_planet_contract_test PROPERTIES LABELS "unit" TIMEOUT 60)

add_executable(crescendo_planet_chunk_test planet_chunk_test.cpp)
target_link_libraries(crescendo_planet_chunk_test PRIVATE Crescendo::Core)
target_include_directories(crescendo_planet_chunk_test PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_compile_features(crescendo_planet_chunk_test PRIVATE cxx_std_17)
target_compile_options(crescendo_planet_chunk_test PRIVATE -Wall)
add_test(NAME crescendo_planet_chunk_test COMMAND crescendo_planet_chunk_test)
set_tests_properties(crescendo_planet_chunk_test PROPERTIES LABELS "unit" TIMEOUT 60)

add_executable(crescendo_planet_streaming_test planet_streaming_test.cpp)
target_link_libraries(crescendo_planet_streaming_test PRIVATE Crescendo::Core)
target_include_directories(crescendo_planet_streaming_test PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_compile_features(crescendo_planet_streaming_test PRIVATE cxx_std_17)
target_compile_options(crescendo_planet_streaming_test PRIVATE -Wall)
add_test(NAME crescendo_planet_streaming_test COMMAND crescendo_planet_streaming_test)
set_tests_properties(crescendo_planet_streaming_test PROPERTIES LABELS "unit" TIMEOUT 60)

add_executable(crescendo_planet_collision_test planet_collision_test.cpp)
target_link_libraries(crescendo_planet_collision_test PRIVATE Crescendo::Core)
target_include_directories(crescendo_planet_collision_test PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_compile_features(crescendo_planet_collision_test PRIVATE cxx_std_17)
target_compile_options(crescendo_planet_collision_test PRIVATE -Wall)
add_test(NAME crescendo_planet_collision_test COMMAND crescendo_planet_collision_test)
set_tests_properties(crescendo_planet_collision_test PROPERTIES LABELS "unit" TIMEOUT 60)

add_executable(crescendo_planet_camera_test planet_camera_test.cpp)
target_link_libraries(crescendo_planet_camera_test PRIVATE Crescendo::Core)
target_include_directories(crescendo_planet_camera_test PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_compile_features(crescendo_planet_camera_test PRIVATE cxx_std_17)
target_compile_options(crescendo_planet_camera_test PRIVATE -Wall)
add_test(NAME crescendo_planet_camera_test COMMAND crescendo_planet_camera_test)
set_tests_properties(crescendo_planet_camera_test PROPERTIES LABELS "unit" TIMEOUT 60)

add_executable(crescendo_planet_biome_test planet_biome_test.cpp)
target_link_libraries(crescendo_planet_biome_test PRIVATE Crescendo::Core)
target_include_directories(crescendo_planet_biome_test PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_compile_features(crescendo_planet_biome_test PRIVATE cxx_std_17)
target_compile_options(crescendo_planet_biome_test PRIVATE -Wall)
add_test(NAME crescendo_planet_biome_test COMMAND crescendo_planet_biome_test)
set_tests_properties(crescendo_planet_biome_test PROPERTIES LABELS "unit" TIMEOUT 60)

add_executable(crescendo_planet_grove_test planet_grove_test.cpp)
target_link_libraries(crescendo_planet_grove_test PRIVATE Crescendo::Core)
target_include_directories(crescendo_planet_grove_test PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_compile_features(crescendo_planet_grove_test PRIVATE cxx_std_17)
target_compile_options(crescendo_planet_grove_test PRIVATE -Wall)
add_test(NAME crescendo_planet_grove_test COMMAND crescendo_planet_grove_test)
set_tests_properties(crescendo_planet_grove_test PROPERTIES LABELS "unit" TIMEOUT 60)

add_executable(crescendo_grove_collision_test grove_collision_test.cpp)
target_link_libraries(crescendo_grove_collision_test PRIVATE Crescendo::Core)
target_include_directories(crescendo_grove_collision_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_features(crescendo_grove_collision_test PRIVATE cxx_std_17)
add_test(NAME crescendo_grove_collision_test COMMAND crescendo_grove_collision_test)
set_tests_properties(crescendo_grove_collision_test PROPERTIES LABELS "unit")

add_test(NAME crescendo_grove_preview_test
    COMMAND "${CMAKE_COMMAND}"
        "-DFIXTURE=$<TARGET_FILE:crescendo_grove_test>"
        "-DGROVE=$<TARGET_FILE:CrescendoGrove>"
        "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/grove_preview_test.cmake")
set_tests_properties(crescendo_grove_preview_test PROPERTIES LABELS "integration" TIMEOUT 30)

add_executable(crescendo_flux_workspace_test flux_workspace_test.cpp)
target_link_libraries(crescendo_flux_workspace_test PRIVATE Crescendo::SpectraHost)
target_include_directories(crescendo_flux_workspace_test PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
)
target_compile_features(crescendo_flux_workspace_test PRIVATE cxx_std_17)
target_compile_options(crescendo_flux_workspace_test PRIVATE -Wall)
add_test(NAME crescendo_flux_workspace_test COMMAND crescendo_flux_workspace_test)
set_tests_properties(crescendo_flux_workspace_test PROPERTIES LABELS "unit" TIMEOUT 30)

# Lightweight, display-independent VFS namespace tests.
add_executable(crescendo_vfs_resource_test
    vfs_resource_test.cpp
    ${CMAKE_SOURCE_DIR}/src/IO/VirtualFileSystem.cpp
)
target_include_directories(crescendo_vfs_resource_test PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/src
    ${SDL2_INCLUDE_DIRS}
)
target_link_libraries(crescendo_vfs_resource_test PRIVATE SDL2::SDL2 Threads::Threads)
target_compile_features(crescendo_vfs_resource_test PRIVATE cxx_std_17)
target_compile_options(crescendo_vfs_resource_test PRIVATE -Wall)

 add_test(NAME crescendo_vfs_resource_test COMMAND crescendo_vfs_resource_test)
set_tests_properties(crescendo_vfs_resource_test PROPERTIES
    LABELS "unit"
)

add_executable(crescendo_material_mip_filter_test
    material_mip_filter_test.cpp
    ${CMAKE_SOURCE_DIR}/modules/image/MaterialMipFilter.cpp)
target_include_directories(crescendo_material_mip_filter_test PRIVATE
    ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/src)
add_test(NAME crescendo_material_mip_filter_test COMMAND crescendo_material_mip_filter_test)
set_tests_properties(crescendo_material_mip_filter_test PROPERTIES LABELS "unit")

# stb_image decode/overflow regression coverage (display-independent).
add_executable(crescendo_stb_image_security_test
    stb_image_security_test.cpp
)
target_include_directories(crescendo_stb_image_security_test PRIVATE
    ${CMAKE_SOURCE_DIR}/deps/stb
)
target_compile_features(crescendo_stb_image_security_test PRIVATE cxx_std_17)
target_compile_options(crescendo_stb_image_security_test PRIVATE -Wall)
add_test(NAME crescendo_stb_image_security_test COMMAND crescendo_stb_image_security_test)
set_tests_properties(crescendo_stb_image_security_test PROPERTIES
    LABELS "unit"
)

# ImGui texture allocation bounds regression coverage (display-independent).
add_executable(crescendo_imgui_texture_bounds_test
    imgui_texture_bounds_test.cpp
)
target_link_libraries(crescendo_imgui_texture_bounds_test PRIVATE Crescendo::ImGui)
target_compile_features(crescendo_imgui_texture_bounds_test PRIVATE cxx_std_17)
target_compile_options(crescendo_imgui_texture_bounds_test PRIVATE -Wall)
add_test(NAME crescendo_imgui_texture_bounds_test COMMAND crescendo_imgui_texture_bounds_test)
set_tests_properties(crescendo_imgui_texture_bounds_test PROPERTIES
    LABELS "unit"
)

# Miniaudio decoding/playback regression coverage (headless noDevice engine).
add_executable(crescendo_miniaudio_audio_test
    miniaudio_audio_test.cpp
)
target_include_directories(crescendo_miniaudio_audio_test PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/deps
)
target_link_libraries(crescendo_miniaudio_audio_test PRIVATE Threads::Threads)
target_compile_features(crescendo_miniaudio_audio_test PRIVATE cxx_std_17)
target_compile_options(crescendo_miniaudio_audio_test PRIVATE -Wall)
add_test(NAME crescendo_miniaudio_audio_test COMMAND crescendo_miniaudio_audio_test)
set_tests_properties(crescendo_miniaudio_audio_test PROPERTIES
    LABELS "unit"
)

# xatlas checked-arithmetic and glTF lightmap-UV regression coverage.
add_executable(crescendo_xatlas_security_test
    xatlas_security_test.cpp
)
target_include_directories(crescendo_xatlas_security_test PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/deps
)
target_link_libraries(crescendo_xatlas_security_test PRIVATE Crescendo::Core)
target_compile_definitions(crescendo_xatlas_security_test PRIVATE CRESCENDO_XATLAS_TEST_WITH_ASSET_LOADER=1)
target_compile_features(crescendo_xatlas_security_test PRIVATE cxx_std_17)
target_compile_options(crescendo_xatlas_security_test PRIVATE -Wall)
add_test(NAME crescendo_xatlas_security_test COMMAND crescendo_xatlas_security_test)
set_tests_properties(crescendo_xatlas_security_test PROPERTIES
    LABELS "unit"
    TIMEOUT 30
)

if (NOT EMSCRIPTEN)
    add_executable(crescendo_launcher_test
        launcher_test.cpp
        ${CMAKE_SOURCE_DIR}/src/launcher/LauncherPaths.cpp
        ${CMAKE_SOURCE_DIR}/src/launcher/ProcessRunner.cpp
        ${CMAKE_SOURCE_DIR}/src/launcher/ProjectManifest.cpp
        ${CMAKE_SOURCE_DIR}/src/launcher/RecentProjects.cpp
        ${CMAKE_SOURCE_DIR}/src/IO/VirtualFileSystem.cpp
    )
    target_include_directories(crescendo_launcher_test PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/deps
        ${SDL2_INCLUDE_DIRS}
    )
    target_link_libraries(crescendo_launcher_test PRIVATE SDL2::SDL2 Threads::Threads)
    target_compile_features(crescendo_launcher_test PRIVATE cxx_std_17)
    target_compile_options(crescendo_launcher_test PRIVATE -Wall)
    add_test(NAME crescendo_launcher_test COMMAND crescendo_launcher_test)
    set_tests_properties(crescendo_launcher_test PROPERTIES
        LABELS "unit"
    )

    add_executable(crescendo_project_generator_test
        project_generator_test.cpp
        ${CMAKE_SOURCE_DIR}/src/launcher/ProjectGenerator.cpp
        ${CMAKE_SOURCE_DIR}/src/launcher/ProjectManifest.cpp
        ${CMAKE_SOURCE_DIR}/src/launcher/ProjectTemplates.cpp
        ${CMAKE_SOURCE_DIR}/src/IO/VirtualFileSystem.cpp
    )
    target_include_directories(crescendo_project_generator_test PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/deps
        ${SDL2_INCLUDE_DIRS}
    )
    target_link_libraries(crescendo_project_generator_test PRIVATE SDL2::SDL2 Threads::Threads)
    target_compile_features(crescendo_project_generator_test PRIVATE cxx_std_17)
    target_compile_definitions(crescendo_project_generator_test PRIVATE
        CRESCENDO_TEST_TEMPLATES_DIR="${CMAKE_SOURCE_DIR}/templates"
    )
    target_compile_options(crescendo_project_generator_test PRIVATE -Wall)
    add_test(NAME crescendo_project_generator_test COMMAND crescendo_project_generator_test)
    set_tests_properties(crescendo_project_generator_test PROPERTIES
        LABELS "unit"
    )

    add_executable(crescendo_launcher_orchestration_test
        launcher_orchestration_test.cpp
        ${CMAKE_SOURCE_DIR}/src/launcher/BuildOrchestrator.cpp
        ${CMAKE_SOURCE_DIR}/src/launcher/ProcessRunner.cpp
        ${CMAKE_SOURCE_DIR}/src/launcher/ProjectManifest.cpp
        ${CMAKE_SOURCE_DIR}/src/launcher/SdkDiscovery.cpp
        ${CMAKE_SOURCE_DIR}/src/IO/VirtualFileSystem.cpp
    )
    target_include_directories(crescendo_launcher_orchestration_test PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/deps
        ${SDL2_INCLUDE_DIRS}
    )
    target_link_libraries(crescendo_launcher_orchestration_test PRIVATE SDL2::SDL2 Threads::Threads)
    target_compile_features(crescendo_launcher_orchestration_test PRIVATE cxx_std_17)
    target_compile_options(crescendo_launcher_orchestration_test PRIVATE -Wall)
    add_test(NAME crescendo_launcher_orchestration_test COMMAND crescendo_launcher_orchestration_test)
    set_tests_properties(crescendo_launcher_orchestration_test PROPERTIES
        LABELS "unit"
    )
endif()

# Installed SDK consumption, relocation, header self-containment, and path
# isolation regression. This is independent of a GPU/display.
add_test(NAME crescendo_installed_sdk_test
    COMMAND "${CMAKE_COMMAND}"
        "-DSDK_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
        "-DSDK_BUILD_DIR=${CMAKE_BINARY_DIR}"
        "-DSDK_CONFIG=$<CONFIG>"
        "-DSDK_BUILD_LAUNCHER=${CRESCENDO_BUILD_LAUNCHER}"
        "-DSDK_BUILD_SPECTRA=${CRESCENDO_BUILD_SPECTRA}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/installed_sdk_test.cmake"
)
set_tests_properties(crescendo_installed_sdk_test PROPERTIES
    LABELS "install;integration"
    TIMEOUT 300
)

# Display/Vulkan-dependent integration tests are opt-in.
if (CRESCENDO_BUILD_GPU_TESTS)
    find_program(PYTHON3_EXECUTABLE python3 REQUIRED)
    set(_grove_render_fixture "${CMAKE_CURRENT_BINARY_DIR}/grove_render_fixture")
    add_custom_command(
        OUTPUT "${_grove_render_fixture}/scene.json"
        COMMAND "${PYTHON3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/grove_vegetation_host/generate_project.py"
                "${_grove_render_fixture}"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/grove_vegetation_host/generate_project.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/grove_foliage_host/generate_project.py"
        VERBATIM)
    add_custom_target(crescendo_grove_render_fixture ALL DEPENDS "${_grove_render_fixture}/scene.json")

    set(_grove_hiz_fixture "${CMAKE_CURRENT_BINARY_DIR}/grove_hiz_fixture")
    add_custom_command(
        OUTPUT "${_grove_hiz_fixture}/scene.json"
        COMMAND "${PYTHON3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/grove_vegetation_host/generate_project.py"
                "${_grove_hiz_fixture}" "hiz_occluders"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/grove_vegetation_host/generate_project.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/grove_foliage_host/generate_project.py"
        VERBATIM)
    add_custom_target(crescendo_grove_hiz_fixture ALL DEPENDS "${_grove_hiz_fixture}/scene.json")

    set(_grove_bench_fixture "${CMAKE_CURRENT_BINARY_DIR}/grove_bench_fixture")
    add_custom_command(
        OUTPUT "${_grove_bench_fixture}/species.tree"
        COMMAND "${PYTHON3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/grove_vegetation_host/generate_project.py"
                "${_grove_bench_fixture}" "benchmark"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/grove_vegetation_host/generate_project.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/grove_foliage_host/generate_project.py"
        VERBATIM)
    add_custom_target(crescendo_grove_bench_fixture ALL DEPENDS "${_grove_bench_fixture}/species.tree")

    add_executable(crescendo_grove_hiz_parity_test grove_hiz_parity_test.cpp)
    target_link_libraries(crescendo_grove_hiz_parity_test PRIVATE Crescendo::SpectraHost)
    target_include_directories(crescendo_grove_hiz_parity_test PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src)
    target_compile_features(crescendo_grove_hiz_parity_test PRIVATE cxx_std_17)
    target_compile_options(crescendo_grove_hiz_parity_test PRIVATE -Wall)
    target_compile_definitions(crescendo_grove_hiz_parity_test PRIVATE
        CRESCENDO_GROVE_HIZ_FIXTURE="${_grove_hiz_fixture}")
    set_target_properties(crescendo_grove_hiz_parity_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${sdk_runtime_dir}")
    add_dependencies(crescendo_grove_hiz_parity_test SpectraResources crescendo_grove_hiz_fixture)
    add_test(NAME crescendo_grove_hiz_parity_test COMMAND crescendo_grove_hiz_parity_test)
    set_tests_properties(crescendo_grove_hiz_parity_test PROPERTIES
        LABELS "gpu;integration"
        ENVIRONMENT "CRESCENDO_ENGINE_ROOT=$<TARGET_FILE_DIR:crescendo_grove_hiz_parity_test>"
        SKIP_RETURN_CODE 77
        TIMEOUT 180)

    add_executable(crescendo_grove_render_test grove_render_test.cpp)
    target_link_libraries(crescendo_grove_render_test PRIVATE Crescendo::SpectraHost)
    target_include_directories(crescendo_grove_render_test PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src)
    target_compile_features(crescendo_grove_render_test PRIVATE cxx_std_17)
    target_compile_options(crescendo_grove_render_test PRIVATE -Wall)
    target_compile_definitions(crescendo_grove_render_test PRIVATE
        CRESCENDO_GROVE_RENDER_FIXTURE="${_grove_render_fixture}")
    set_target_properties(crescendo_grove_render_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${sdk_runtime_dir}")
    add_dependencies(crescendo_grove_render_test SpectraResources crescendo_grove_render_fixture)
    add_test(NAME crescendo_grove_render_test COMMAND crescendo_grove_render_test)
    set_tests_properties(crescendo_grove_render_test PROPERTIES
        LABELS "gpu;integration"
        ENVIRONMENT "CRESCENDO_ENGINE_ROOT=$<TARGET_FILE_DIR:crescendo_grove_render_test>"
        SKIP_RETURN_CODE 77)

    add_executable(crescendo_planet_preview_test planet_preview_test.cpp)
    target_link_libraries(crescendo_planet_preview_test PRIVATE Crescendo::SpectraHost)
    target_include_directories(crescendo_planet_preview_test PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src)
    target_compile_features(crescendo_planet_preview_test PRIVATE cxx_std_17)
    target_compile_options(crescendo_planet_preview_test PRIVATE -Wall)
    target_compile_definitions(crescendo_planet_preview_test PRIVATE
        CRESCENDO_PLANET_PREVIEW_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/planet_preview_host")
    set_target_properties(crescendo_planet_preview_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${sdk_runtime_dir}")
    add_dependencies(crescendo_planet_preview_test SpectraResources)
    add_test(NAME crescendo_planet_preview_test COMMAND crescendo_planet_preview_test)
    set_tests_properties(crescendo_planet_preview_test PROPERTIES
        LABELS "gpu;integration"
        ENVIRONMENT "CRESCENDO_ENGINE_ROOT=$<TARGET_FILE_DIR:crescendo_planet_preview_test>"
        SKIP_RETURN_CODE 77
        TIMEOUT 180)

    add_test(NAME crescendo_planet_outline_test COMMAND crescendo_planet_preview_test --outline)
    set_tests_properties(crescendo_planet_outline_test PROPERTIES
        LABELS "gpu;integration"
        TIMEOUT 60)

    add_test(NAME crescendo_planet_lighting_test COMMAND crescendo_planet_preview_test --lighting)
    set_tests_properties(crescendo_planet_lighting_test PROPERTIES
        LABELS "gpu;integration"
        ENVIRONMENT "CRESCENDO_ENGINE_ROOT=$<TARGET_FILE_DIR:crescendo_planet_preview_test>"
        SKIP_RETURN_CODE 77
        TIMEOUT 90)

    add_test(NAME crescendo_planet_handoff_test COMMAND crescendo_planet_preview_test
        --child "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/planet_groveworld_coarse" 640 360 1 handoff)
    set_tests_properties(crescendo_planet_handoff_test PROPERTIES
        LABELS "gpu;integration"
        ENVIRONMENT "CRESCENDO_ENGINE_ROOT=$<TARGET_FILE_DIR:crescendo_planet_preview_test>"
        SKIP_RETURN_CODE 77
        TIMEOUT 60)

    add_test(NAME crescendo_planet_grove_root_test COMMAND crescendo_planet_preview_test
        --child "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/planet_groveworld_foliage" 800 450 1 grove-scatter)
    set_tests_properties(crescendo_planet_grove_root_test PROPERTIES
        LABELS "gpu;integration"
        ENVIRONMENT "CRESCENDO_ENGINE_ROOT=$<TARGET_FILE_DIR:crescendo_planet_preview_test>"
        SKIP_RETURN_CODE 77
        TIMEOUT 90)

    add_executable(crescendo_grove_benchmark grove_benchmark.cpp)
    target_link_libraries(crescendo_grove_benchmark PRIVATE Crescendo::SpectraHost)
    target_include_directories(crescendo_grove_benchmark PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src)
    target_compile_features(crescendo_grove_benchmark PRIVATE cxx_std_17)
    target_compile_options(crescendo_grove_benchmark PRIVATE -Wall)
    set_target_properties(crescendo_grove_benchmark PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${sdk_runtime_dir}")
    add_dependencies(crescendo_grove_benchmark SpectraResources crescendo_grove_bench_fixture)

    add_executable(crescendo_auxiliary_view_test auxiliary_view_test.cpp)
    target_link_libraries(crescendo_auxiliary_view_test PRIVATE Crescendo::SpectraHost)
    target_include_directories(crescendo_auxiliary_view_test PRIVATE
        ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
    set_target_properties(crescendo_auxiliary_view_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${sdk_runtime_dir}")
    add_dependencies(crescendo_auxiliary_view_test SpectraResources)
    add_test(NAME crescendo_auxiliary_view_test COMMAND crescendo_auxiliary_view_test)
    set_tests_properties(crescendo_auxiliary_view_test PROPERTIES
        LABELS "gpu;integration"
        ENVIRONMENT "CRESCENDO_ENGINE_ROOT=$<TARGET_FILE_DIR:crescendo_auxiliary_view_test>"
        SKIP_RETURN_CODE 77)

    add_executable(crescendo_engine_lifecycle_test
        engine_lifecycle_test.cpp
    )
    target_link_libraries(crescendo_engine_lifecycle_test PRIVATE Crescendo::SpectraHost)
    target_include_directories(crescendo_engine_lifecycle_test PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/deps/stb
    )
    target_compile_features(crescendo_engine_lifecycle_test PRIVATE cxx_std_17)
    target_compile_options(crescendo_engine_lifecycle_test PRIVATE -Wall)
    set_target_properties(crescendo_engine_lifecycle_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${sdk_runtime_dir}"
    )
    add_dependencies(crescendo_engine_lifecycle_test SpectraResources)
    set(_project_shader_fixtures "${CMAKE_CURRENT_BINARY_DIR}/project_shader_fixtures")
    crescendo_compile_project_shaders(crescendo_engine_lifecycle_test
        OUTPUT_DIRECTORY "${_project_shader_fixtures}"
        SOURCES fixtures/project_material.vert fixtures/project_material.frag
            fixtures/project_material_textured.vert fixtures/project_material_textured.frag)
    target_compile_definitions(crescendo_engine_lifecycle_test PRIVATE
        CRESCENDO_PROJECT_SHADER_FIXTURES="${_project_shader_fixtures}"
        CRESCENDO_PROJECT_TEXTURE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/project_texture_srgb.ktx2")

    add_test(NAME crescendo_engine_lifecycle_test COMMAND crescendo_engine_lifecycle_test)
    set_tests_properties(crescendo_engine_lifecycle_test PROPERTIES
        LABELS "gpu;integration"
        ENVIRONMENT "CRESCENDO_ENGINE_ROOT=$<TARGET_FILE_DIR:crescendo_engine_lifecycle_test>"
        SKIP_RETURN_CODE 77
    )

    add_executable(crescendo_grove_tree_editor_test
        grove_tree_editor_test.cpp
    )
    target_link_libraries(crescendo_grove_tree_editor_test PRIVATE Crescendo::SpectraHost)
    target_include_directories(crescendo_grove_tree_editor_test PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src
    )
    target_compile_features(crescendo_grove_tree_editor_test PRIVATE cxx_std_17)
    target_compile_options(crescendo_grove_tree_editor_test PRIVATE -Wall)
    set_target_properties(crescendo_grove_tree_editor_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${sdk_runtime_dir}"
    )
    add_dependencies(crescendo_grove_tree_editor_test SpectraResources)
    add_test(NAME crescendo_grove_tree_editor_test COMMAND crescendo_grove_tree_editor_test)
    set_tests_properties(crescendo_grove_tree_editor_test PROPERTIES
        LABELS "unit"
        TIMEOUT 60
    )

    add_executable(crescendo_editor_ui_validation_test
        editor_ui_validation_test.cpp
    )
    target_link_libraries(crescendo_editor_ui_validation_test PRIVATE Crescendo::SpectraHost)
    target_include_directories(crescendo_editor_ui_validation_test PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src
    )
    target_compile_features(crescendo_editor_ui_validation_test PRIVATE cxx_std_17)
    target_compile_options(crescendo_editor_ui_validation_test PRIVATE -Wall)
    target_compile_definitions(crescendo_editor_ui_validation_test PRIVATE
        CRESCENDO_FLUX_ASSET_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/flux_asset_host"
    )
    set_target_properties(crescendo_editor_ui_validation_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${sdk_runtime_dir}"
    )
    add_dependencies(crescendo_editor_ui_validation_test SpectraResources)

    add_test(NAME crescendo_editor_ui_validation_test COMMAND crescendo_editor_ui_validation_test)
    set_tests_properties(crescendo_editor_ui_validation_test PROPERTIES
        LABELS "gpu;integration"
        ENVIRONMENT "CRESCENDO_ENGINE_ROOT=$<TARGET_FILE_DIR:crescendo_editor_ui_validation_test>"
        SKIP_RETURN_CODE 77
    )
endif()

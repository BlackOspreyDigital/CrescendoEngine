cmake_minimum_required(VERSION 3.24)
project(FluxAssetHost LANGUAGES CXX)

find_package(Crescendo CONFIG REQUIRED)

add_executable(FluxAssetHost main.cpp)
target_compile_features(FluxAssetHost PRIVATE cxx_std_17)
target_link_libraries(FluxAssetHost PRIVATE Crescendo::SpectraHost)
crescendo_add_runtime_resources(FluxAssetHost)
set_target_properties(FluxAssetHost PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/runtime")

# Stage the fixture project beside the executable so relocated/installed SDK
# checks can run the host without reaching back into the source tree.
set(_flux_project_dir "$<TARGET_FILE_DIR:FluxAssetHost>/project")
add_custom_command(TARGET FluxAssetHost POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_flux_project_dir}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/project.crescendo"
        "${CMAKE_CURRENT_SOURCE_DIR}/scene.json"
        "${_flux_project_dir}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets"
        "${_flux_project_dir}/assets"
    COMMENT "Staging Flux asset fixture project"
    VERBATIM
)

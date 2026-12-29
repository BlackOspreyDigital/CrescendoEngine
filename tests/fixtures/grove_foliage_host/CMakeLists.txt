cmake_minimum_required(VERSION 3.24)
project(GroveFoliageHost LANGUAGES CXX)

find_package(Crescendo CONFIG REQUIRED)
find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)

set(grove_project "${CMAKE_CURRENT_BINARY_DIR}/project")
set(grove_assets
    "${grove_project}/project.crescendo"
    "${grove_project}/scene.json"
    "${grove_project}/assets/grove.gltf"
    "${grove_project}/assets/grove.bin"
    "${grove_project}/assets/frond.png"
)
add_custom_command(OUTPUT ${grove_assets}
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/generate_project.py" "${grove_project}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/generate_project.py"
    COMMENT "Generating Grove foliage fixture project"
    VERBATIM
)
add_custom_target(GroveFoliageProject DEPENDS ${grove_assets})

add_executable(GroveFoliageHost main.cpp)
add_dependencies(GroveFoliageHost GroveFoliageProject)
target_compile_features(GroveFoliageHost PRIVATE cxx_std_17)
target_link_libraries(GroveFoliageHost PRIVATE Crescendo::SpectraHost)
crescendo_add_runtime_resources(GroveFoliageHost)
set_target_properties(GroveFoliageHost PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/runtime")

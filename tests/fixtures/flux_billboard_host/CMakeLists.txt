cmake_minimum_required(VERSION 3.24)
project(FluxBillboardHost LANGUAGES CXX)

find_package(Crescendo CONFIG REQUIRED)

add_executable(FluxBillboardHost main.cpp)
target_compile_features(FluxBillboardHost PRIVATE cxx_std_17)
target_link_libraries(FluxBillboardHost PRIVATE Crescendo::SpectraHost)
crescendo_add_runtime_resources(FluxBillboardHost)
set_target_properties(FluxBillboardHost PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/runtime")

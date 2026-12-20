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

# Installed SDK consumption, relocation, header self-containment, and path
# isolation regression. This is independent of a GPU/display.
if (CMAKE_CONFIGURATION_TYPES)
    set(_crescendo_install_test_config "$<CONFIG>")
elseif (CMAKE_BUILD_TYPE)
    set(_crescendo_install_test_config "${CMAKE_BUILD_TYPE}")
else()
    set(_crescendo_install_test_config "Debug")
endif()
add_test(NAME crescendo_installed_sdk_test
    COMMAND "${CMAKE_COMMAND}"
        -DSDK_SOURCE_DIR=${CMAKE_SOURCE_DIR}
        -DSDK_BUILD_DIR=${CMAKE_BINARY_DIR}
        -DSDK_CONFIG=${_crescendo_install_test_config}
        -P "${CMAKE_CURRENT_SOURCE_DIR}/installed_sdk_test.cmake"
)
set_tests_properties(crescendo_installed_sdk_test PROPERTIES
    LABELS "install;integration"
    TIMEOUT 300
)

# Display/Vulkan-dependent integration tests are opt-in.
if (CRESCENDO_BUILD_GPU_TESTS)
    add_executable(crescendo_engine_lifecycle_test
        engine_lifecycle_test.cpp
    )
    target_link_libraries(crescendo_engine_lifecycle_test PRIVATE Crescendo::Core)
    target_include_directories(crescendo_engine_lifecycle_test PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/deps/stb
    )
    target_compile_features(crescendo_engine_lifecycle_test PRIVATE cxx_std_17)
    target_compile_options(crescendo_engine_lifecycle_test PRIVATE -Wall)
    set_target_properties(crescendo_engine_lifecycle_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    crescendo_add_runtime_resources(crescendo_engine_lifecycle_test)

    add_test(NAME crescendo_engine_lifecycle_test COMMAND crescendo_engine_lifecycle_test)
    set_tests_properties(crescendo_engine_lifecycle_test PROPERTIES
        LABELS "gpu;integration"
        ENVIRONMENT "CRESCENDO_ENGINE_ROOT=${CMAKE_BINARY_DIR}/bin"
        SKIP_RETURN_CODE 77
    )
endif()

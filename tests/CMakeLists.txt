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

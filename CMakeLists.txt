cmake_minimum_required(VERSION 3.24)
project("Crescendo SDK" VERSION 0.1.0 LANGUAGES C CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# --- 1. Global Settings & Policies ---
set(CRESCENDO_SDK_VERSION "${PROJECT_VERSION}")
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(CRESCENDO_BUILD_GPU_TESTS "Build display/GPU integration regression tests" OFF)
option(CRESCENDO_BUILD_SPECTRA "Build the default Spectra executable" ON)
option(CRESCENDO_BUILD_LAUNCHER "Build the lightweight SpectraLauncher application" ON)
option(CRESCENDO_BUILD_LEMUR "Build the Lemur standalone tag editor" ON)
option(CRESCENDO_BUILD_PACKER "Build the CrescendoPacker tool" ON)
option(CRESCENDO_ENABLE_MARCH_NATIVE "Compile native SDK targets for the build workstation CPU (-march=native and Jolt AVX2)" OFF)
option(CRESCENDO_DISTRIBUTION_BUILD "Build portable SDK distribution artifacts without Release debug symbols" OFF)
if(DEFINED BUILD_TESTING)
    set(_CRESCENDO_BUILD_TESTS_DEFAULT ${BUILD_TESTING})
else()
    set(_CRESCENDO_BUILD_TESTS_DEFAULT ON)
endif()
option(CRESCENDO_BUILD_TESTS "Build SDK regression tests" ${_CRESCENDO_BUILD_TESTS_DEFAULT})
if(CRESCENDO_BUILD_TESTS)
    enable_testing()
endif()

if(POLICY CMP0177)
  cmake_policy(SET CMP0177 NEW)
endif()

# Keep workstation source/build paths out of distributed diagnostics and debug
# information, including third-party targets built in this configure.
if (NOT EMSCRIPTEN AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options("-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=/crescendo-sdk")
    add_compile_options("-ffile-prefix-map=${CMAKE_BINARY_DIR}=/crescendo-build")
    if (NOT CMAKE_CURRENT_BINARY_DIR STREQUAL CMAKE_BINARY_DIR)
        add_compile_options("-ffile-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=/crescendo-build")
    endif()
endif()

# --- GLOBAL COMPILER FLAGS ---
# Suppress strict memory copy errors and enable global threading (Fixes Jolt under Emscripten/Clang)
if (EMSCRIPTEN)
    add_compile_options(-pthread -Wno-nontrivial-memcall -Wno-error=nontrivial-memcall)
endif()

# --- 2. Dependencies ---
find_package(Threads REQUIRED)

if (EMSCRIPTEN)
    message(STATUS "Configuring WebAssembly (Emscripten) + WebGPU")
    include(FetchContent)
    
    # Fetch Web-Specific System Headers
    FetchContent_Declare(glm GIT_REPOSITORY https://github.com/g-truc/glm.git GIT_TAG 0.9.9.8 SOURCE_SUBDIR "disable_build_trick")
    FetchContent_Declare(vulkan_headers GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git GIT_TAG v1.3.280 SOURCE_SUBDIR "disable_build_trick")
    FetchContent_Declare(lua GIT_REPOSITORY https://github.com/lua/lua.git GIT_TAG v5.4.6 SOURCE_SUBDIR "disable_build_trick")
    
    FetchContent_MakeAvailable(glm vulkan_headers lua)
else()
    # Rely on native system packages (e.g., via pacman) for fast desktop builds
    find_package(SDL2 REQUIRED)
    find_package(Vulkan REQUIRED)
    find_package(glm REQUIRED)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LUA REQUIRED IMPORTED_TARGET lua5.4>=5.4)
    find_package(Ktx REQUIRED)
    find_package(SPIRV-Tools CONFIG REQUIRED)
    find_package(SPIRV-Headers CONFIG REQUIRED)
    include(cmake/CrescendoProjectShaders.cmake)
endif()

# Core Physics & Networking
include(FetchContent)
# Populate without adding upstream install rules. CMake 3.24 does not yet
# support FetchContent's EXCLUDE_FROM_ALL option, so add the directories ourselves.
FetchContent_Declare(JoltPhysics
    URL https://github.com/jrouwe/JoltPhysics/archive/refs/tags/v5.0.0.tar.gz
    SOURCE_SUBDIR disable_build_trick
)
set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
# Distribution artifacts do not need Jolt's optional debug symbols; local
# development retains Jolt's default debug-symbol behavior.
if (CRESCENDO_DISTRIBUTION_BUILD)
    set(GENERATE_DEBUG_SYMBOLS OFF CACHE BOOL "" FORCE)
endif()
# Jolt defaults to AVX2/FMA on the build workstation. Keep the portable SDK
# baseline SSE2-only unless the caller explicitly opts into native optimization.
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(USE_SSE4_1 ${CRESCENDO_ENABLE_MARCH_NATIVE} CACHE BOOL "" FORCE)
set(USE_SSE4_2 ${CRESCENDO_ENABLE_MARCH_NATIVE} CACHE BOOL "" FORCE)
set(USE_AVX ${CRESCENDO_ENABLE_MARCH_NATIVE} CACHE BOOL "" FORCE)
set(USE_AVX2 ${CRESCENDO_ENABLE_MARCH_NATIVE} CACHE BOOL "" FORCE)
set(USE_AVX512 OFF CACHE BOOL "" FORCE)
set(USE_LZCNT ${CRESCENDO_ENABLE_MARCH_NATIVE} CACHE BOOL "" FORCE)
set(USE_TZCNT ${CRESCENDO_ENABLE_MARCH_NATIVE} CACHE BOOL "" FORCE)
set(USE_F16C ${CRESCENDO_ENABLE_MARCH_NATIVE} CACHE BOOL "" FORCE)
set(USE_FMADD ${CRESCENDO_ENABLE_MARCH_NATIVE} CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(JoltPhysics)
add_subdirectory("${joltphysics_SOURCE_DIR}/Build" "${joltphysics_BINARY_DIR}" EXCLUDE_FROM_ALL)

FetchContent_Declare(enet
    URL https://codeload.github.com/zpl-c/enet/tar.gz/0f2cd89ece8d2c626d5aaef3a748ea888de388d8
    URL_HASH SHA256=0ef0e70c2eed367afab82cc92db62dc81baad3a2ceeb185806460d8b358b2128
    DOWNLOAD_NAME enet-0f2cd89.tar.gz
    SOURCE_SUBDIR disable_build_trick
)
set(ENET_TEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(enet)
add_subdirectory("${enet_SOURCE_DIR}" "${enet_BINARY_DIR}" EXCLUDE_FROM_ALL)

if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps/ozz-animation/CMakeLists.txt")
    set(ozz_build_tools OFF CACHE BOOL "" FORCE)
    set(ozz_build_fbx OFF CACHE BOOL "" FORCE)
    set(ozz_build_gltf OFF CACHE BOOL "" FORCE)
    set(ozz_build_data OFF CACHE BOOL "" FORCE)
    set(ozz_build_samples OFF CACHE BOOL "" FORCE)
    set(ozz_build_howtos OFF CACHE BOOL "" FORCE)
    set(ozz_build_tests OFF CACHE BOOL "" FORCE)
    set(ozz_build_postfix OFF CACHE BOOL "" FORCE)
    add_subdirectory(deps/ozz-animation EXCLUDE_FROM_ALL)
endif()

# Jolt's actual target properties are the source of truth for ABI-affecting
# definitions and instruction-set options. Export this wrapper so installed
# consumers receive the build-configured usage requirements.
add_library(CrescendoJoltRuntime INTERFACE)
add_library(Crescendo::Jolt ALIAS CrescendoJoltRuntime)
if (TARGET Jolt)
    get_target_property(_crescendo_jolt_definitions Jolt INTERFACE_COMPILE_DEFINITIONS)
    if (_crescendo_jolt_definitions AND NOT _crescendo_jolt_definitions MATCHES "-NOTFOUND$")
        set_property(TARGET CrescendoJoltRuntime PROPERTY INTERFACE_COMPILE_DEFINITIONS "${_crescendo_jolt_definitions}")
    endif()
    get_target_property(_crescendo_jolt_options Jolt INTERFACE_COMPILE_OPTIONS)
    if (_crescendo_jolt_options AND NOT _crescendo_jolt_options MATCHES "-NOTFOUND$")
        set_property(TARGET CrescendoJoltRuntime PROPERTY INTERFACE_COMPILE_OPTIONS "${_crescendo_jolt_options}")
    endif()
endif()
target_include_directories(CrescendoJoltRuntime INTERFACE
    $<BUILD_INTERFACE:${joltphysics_SOURCE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(CrescendoJoltRuntime INTERFACE
    $<BUILD_INTERFACE:Jolt>
    $<INSTALL_INTERFACE:Crescendo::JoltLibrary>
)
set_target_properties(CrescendoJoltRuntime PROPERTIES EXPORT_NAME Jolt)

# --- 3. CENTRALIZED IMGUI RUNTIME ---
set(IMGUI_SOURCES
    deps/imgui/imgui.cpp
    deps/imgui/imgui_draw.cpp
    deps/imgui/imgui_tables.cpp
    deps/imgui/imgui_widgets.cpp
    deps/imgui/backends/imgui_impl_sdl2.cpp
)

if (EMSCRIPTEN)
    list(APPEND IMGUI_SOURCES deps/imgui/backends/imgui_impl_wgpu.cpp)
else()
    list(APPEND IMGUI_SOURCES deps/imgui/backends/imgui_impl_vulkan.cpp)
endif()

add_library(CrescendoImGui STATIC ${IMGUI_SOURCES})
add_library(Crescendo::ImGui ALIAS CrescendoImGui)
target_compile_features(CrescendoImGui PUBLIC cxx_std_17)
target_include_directories(CrescendoImGui PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/deps/imgui>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/deps/imgui/backends>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/crescendo/third_party/imgui>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/crescendo/third_party/imgui/backends>
)
set_target_properties(CrescendoImGui PROPERTIES EXPORT_NAME ImGui)
if (EMSCRIPTEN)
    target_compile_options(CrescendoImGui PRIVATE
        -pthread
        --use-port=emdawnwebgpu
        -Wno-nontrivial-memcall
        -Wno-deprecated-pragma
        -sUSE_SDL=2
    )
else()
    target_link_libraries(CrescendoImGui PUBLIC SDL2::SDL2 Vulkan::Vulkan)
endif()

# --- 4. CRESCENDO CORE LIBRARY ---
# We compile the engine as a library so multiple tools can link it without recompiling.
file(GLOB_RECURSE CORE_SOURCES CONFIGURE_DEPENDS
    "src/core/*.cpp" 
    "src/scene/*.cpp" 
    "src/IO/*.cpp" 
    "src/servers/*.cpp" 
    "modules/gltf/*.cpp" 
    "modules/image/*.cpp"
    "modules/voxel/*.cpp"
    "modules/atmosphere/*.cpp"
    "deps/xatlas.cpp"
)

# Remove the dead OS/UI weight and standalone tool entry points
list(FILTER CORE_SOURCES EXCLUDE REGEX "src/tools/.*")
list(FILTER CORE_SOURCES EXCLUDE REGEX "src/core/CrescendoOS.*")
list(FILTER CORE_SOURCES EXCLUDE REGEX "src/main.cpp")
list(FILTER CORE_SOURCES EXCLUDE REGEX "/src/(servers/interface/|IO/SceneManager\\.cpp$)")

if (EMSCRIPTEN)
    list(FILTER CORE_SOURCES EXCLUDE REGEX "src/servers/rendering/(RenderingServer|AuxiliarySceneView|FullscreenPresentation|ProjectShaderValidation)\\.cpp$")
    list(FILTER CORE_SOURCES EXCLUDE REGEX "src/servers/display/CrescendoWindowIcon\\.cpp$")
    
    # Lua WebAssembly compilation
    file(GLOB LUA_SOURCES "${lua_SOURCE_DIR}/*.c")
    list(FILTER LUA_SOURCES EXCLUDE REGEX "lua.c|luac.c|onelua.c")
    set_source_files_properties(${LUA_SOURCES} PROPERTIES LANGUAGE CXX)
    list(APPEND CORE_SOURCES ${LUA_SOURCES})
else()
    file(GLOB_RECURSE KTX_SOURCES "modules/ktx/*.cpp")
    list(APPEND CORE_SOURCES ${KTX_SOURCES})
    list(FILTER CORE_SOURCES EXCLUDE REGEX "src/servers/rendering/Webgpu/.*")
endif()

add_library(CrescendoCore STATIC ${CORE_SOURCES})
add_library(Crescendo::Core ALIAS CrescendoCore)
target_compile_features(CrescendoCore PUBLIC cxx_std_17)

# Public headers are under include/crescendo; required third-party public
# include paths are propagated explicitly. Source-tree implementation paths
# remain PRIVATE to CrescendoCore.
target_include_directories(CrescendoCore PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${joltphysics_SOURCE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_include_directories(CrescendoCore SYSTEM PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/deps>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/crescendo/vendor>
)
target_include_directories(CrescendoCore PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/sol/include
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/tinygltf
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/json
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/stb
    ${CMAKE_CURRENT_SOURCE_DIR}/modules/gltf
    ${CMAKE_CURRENT_SOURCE_DIR}/modules/image
    ${enet_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/ozz-animation/include
    ${CMAKE_CURRENT_SOURCE_DIR}/modules/ktx
    ${LUA_INCLUDE_DIRS}
)

target_compile_definitions(CrescendoCore PUBLIC 
    GLM_FORCE_RADIANS
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    SOL_ALL_SAFETIES_ON=1
    SOL_COMPILER_CLANG=1
    SOL_LUA_VERSION=504
)

if (EMSCRIPTEN)
    # Replaced -sUSE_WEBGPU=1 with --use-port=emdawnwebgpu
    # Removed -sDEFAULT_TO_CXX=1 to fix linker warning spam
    # Added -Wno-deprecated-pragma to silence miniaudio macro warnings
    target_compile_options(CrescendoCore PRIVATE 
        -pthread 
        --use-port=emdawnwebgpu 
        -Wno-nontrivial-memcall 
        -Wno-deprecated-pragma
    )
    target_compile_definitions(CrescendoCore PUBLIC SOL_USING_CXX_LUA=1)
    target_include_directories(CrescendoCore PUBLIC ${glm_SOURCE_DIR} ${vulkan_headers_SOURCE_DIR}/include)
    target_include_directories(CrescendoCore PRIVATE ${lua_SOURCE_DIR})
else()
    set(_crescendo_native_compile_options -Wall)
    if (CRESCENDO_ENABLE_MARCH_NATIVE AND NOT MSVC)
        list(APPEND _crescendo_native_compile_options -march=native)
    endif()
    target_compile_options(CrescendoCore PRIVATE ${_crescendo_native_compile_options})
    target_link_libraries(CrescendoCore PUBLIC SDL2::SDL2 Vulkan::Vulkan glm::glm)
    target_link_libraries(CrescendoCore PRIVATE PkgConfig::LUA KTX::ktx SPIRV-Tools
        $<BUILD_INTERFACE:SPIRV-Headers::SPIRV-Headers> ${CMAKE_DL_LIBS})

    # Embed the same icon we install for desktop shells so build-tree binaries
    # and relocated SDKs can set their window icon without a resource path.
    set(crescendo_icon "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/crescendologo.png")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${crescendo_icon}")
    file(READ "${crescendo_icon}" crescendo_icon_hex HEX)
    string(REGEX REPLACE "(..)" "0x\\1," crescendo_icon_bytes "${crescendo_icon_hex}")
    set(crescendo_icon_include "${CMAKE_CURRENT_BINARY_DIR}/generated")
    file(CONFIGURE OUTPUT "${crescendo_icon_include}/CrescendoIconBytes.inc"
        CONTENT "@crescendo_icon_bytes@\n" @ONLY)
    set_source_files_properties(src/servers/display/CrescendoWindowIcon.cpp PROPERTIES
        INCLUDE_DIRECTORIES "${crescendo_icon_include}")
endif()

target_link_libraries(CrescendoCore PUBLIC
    Threads::Threads
    CrescendoJoltRuntime
)
target_link_libraries(CrescendoCore PRIVATE
    $<BUILD_INTERFACE:enet_static> $<INSTALL_INTERFACE:Crescendo::Enet>
    $<BUILD_INTERFACE:ozz_animation> $<INSTALL_INTERFACE:Crescendo::OzzAnimation>
    $<BUILD_INTERFACE:ozz_base> $<INSTALL_INTERFACE:Crescendo::OzzBase>
)
set_target_properties(CrescendoCore PROPERTIES EXPORT_NAME Core)

# --- 5. REUSABLE SPECTRA HOST ---
# RunSpectra lives here without a main function so external gameplay hosts can
# provide their own entry point and ProjectSessionFactory.
add_library(CrescendoSpectraHost STATIC src/main.cpp)
if (NOT EMSCRIPTEN)
    target_sources(CrescendoSpectraHost PRIVATE
        deps/imgui/ImGuizmo.cpp
        deps/imgui/misc/cpp/imgui_stdlib.cpp
        src/IO/SceneManager.cpp
        src/servers/interface/ConfigManagerAuthoring.cpp
        src/servers/interface/CurveEditor.cpp
        src/servers/interface/EditorInspectors.cpp
        src/servers/interface/EditorTheme.cpp
        src/servers/interface/EditorUI.cpp
        src/servers/interface/GraphCanvas.cpp
        src/servers/interface/GroveFoliageAtlasEditor.cpp
        src/servers/interface/GroveTreeEditor.cpp
        src/servers/interface/FluxWorkspace.cpp
        src/servers/interface/MaterialLibraryAuthoring.cpp
        src/servers/interface/MaterialLibraryEditor.cpp
        src/servers/interface/MaterialTextureEditor.cpp
        src/servers/interface/RoadEditor.cpp
        src/servers/interface/SceneSerializerAuthoring.cpp
        src/servers/interface/TerrainEditor.cpp
    )
    target_include_directories(CrescendoSpectraHost PRIVATE ${enet_SOURCE_DIR}/include)
endif()
add_library(Crescendo::SpectraHost ALIAS CrescendoSpectraHost)
target_compile_features(CrescendoSpectraHost PUBLIC cxx_std_17)
target_link_libraries(CrescendoSpectraHost PUBLIC Crescendo::Core Crescendo::ImGui)
target_include_directories(CrescendoSpectraHost PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
set_target_properties(CrescendoSpectraHost PROPERTIES EXPORT_NAME SpectraHost)


# --- 6. EXECUTABLE TARGETS (The SDK Suite) ---

if (NOT EMSCRIPTEN)
    # Keep one native runtime tree, including with multi-config generators.
    set(runtime_dir "${CMAKE_CURRENT_BINARY_DIR}/bin")
    set(sdk_runtime_dir "$<1:${runtime_dir}>")
    find_program(GLSLC_EXECUTABLE glslc REQUIRED)
    file(GLOB SHADER_FILES CONFIGURE_DEPENDS "src/shaders/*.vert" "src/shaders/*.frag" "src/shaders/*.comp")
    file(GLOB SHADER_HEADERS CONFIGURE_DEPENDS "src/shaders/*.glsl")
    # Compile directly to the shared runtime tree: each staged file has one producer.
    set(CRESCENDO_RUNTIME_SHADER_DIR "${runtime_dir}/shaders")
    set(CRESCENDO_RUNTIME_SHADER_OUTPUTS "")
    foreach(SHADER ${SHADER_FILES})
        get_filename_component(SHADER_NAME ${SHADER} NAME)
        set(SPV_FILE "${CRESCENDO_RUNTIME_SHADER_DIR}/${SHADER_NAME}.spv")
        add_custom_command(
            OUTPUT "${SPV_FILE}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CRESCENDO_RUNTIME_SHADER_DIR}"
            COMMAND ${GLSLC_EXECUTABLE} "${SHADER}" -o "${SPV_FILE}"
            DEPENDS "${SHADER}" ${SHADER_HEADERS} "${GLSLC_EXECUTABLE}"
            VERBATIM
        )
        list(APPEND CRESCENDO_RUNTIME_SHADER_OUTPUTS "${SPV_FILE}")
    endforeach()
    add_custom_target(CrescendoRuntimeShaders ALL DEPENDS ${CRESCENDO_RUNTIME_SHADER_OUTPUTS})
    set(runtime_config_source "${CMAKE_CURRENT_SOURCE_DIR}/conf/engine_settings.toml")
    set(runtime_config "${runtime_dir}/conf/engine_settings.toml")
    add_custom_command(
        OUTPUT "${runtime_config}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${runtime_dir}/conf"
        COMMAND ${CMAKE_COMMAND} -E copy "${runtime_config_source}" "${runtime_config}"
        DEPENDS "${runtime_config_source}"
        VERBATIM
    )
    add_custom_target(SpectraResources DEPENDS "${runtime_config}")
    add_dependencies(SpectraResources CrescendoRuntimeShaders)
endif()

# [ SPECTRA - 3D WORLD EDITOR ] (Runs the full game engine runtime)
if (CRESCENDO_BUILD_SPECTRA)
    add_executable(Spectra)
    target_link_libraries(Spectra PRIVATE Crescendo::SpectraHost)
    target_sources(Spectra PRIVATE src/SpectraEntry.cpp)

    if (EMSCRIPTEN)
        set_target_properties(Spectra PROPERTIES SUFFIX ".html")
        target_compile_options(Spectra PRIVATE
            "-pthread"
            "--use-port=emdawnwebgpu"
            "-sUSE_SDL=2"
        )
        target_link_options(Spectra PRIVATE
            "-pthread" "-sPTHREAD_POOL_SIZE=8"
            "--use-port=emdawnwebgpu" "-sUSE_SDL=2"
            "--shell-file" "${CMAKE_CURRENT_SOURCE_DIR}/deps/imgui/examples/libs/emscripten/shell_minimal.html"
            "-sALLOW_MEMORY_GROWTH=1" "-sINITIAL_MEMORY=134217728"
            "-sSTACK_SIZE=5242880" "-sEXIT_RUNTIME=0" "-sASYNCIFY" "-g3"
        )
    else()
        set_target_properties(Spectra PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${sdk_runtime_dir}")
        add_dependencies(Spectra SpectraResources)
    endif()
endif()

# [ DESKTOP ONLY SDK TOOLS ]
if (NOT EMSCRIPTEN)
    add_executable(CrescendoPlayer src/PlayerEntry.cpp)
    target_include_directories(CrescendoPlayer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(CrescendoPlayer PRIVATE Crescendo::Core)
    set_target_properties(CrescendoPlayer PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${sdk_runtime_dir}")
    add_dependencies(CrescendoPlayer SpectraResources)

    add_executable(CrescendoGrove src/tools/CrescendoGrove.cpp)
    target_link_libraries(CrescendoGrove PRIVATE Crescendo::Core)
    target_include_directories(CrescendoGrove PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    set_target_properties(CrescendoGrove PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${sdk_runtime_dir}")

    # [ LEMUR - STANDALONE TAG EDITOR ]
    # Lemur keeps its independent SDL_Renderer ImGui backend.
    if (CRESCENDO_BUILD_LEMUR)
        set(LEMUR_IMGUI_SOURCES
            deps/imgui/imgui.cpp
            deps/imgui/imgui_draw.cpp
            deps/imgui/imgui_tables.cpp
            deps/imgui/imgui_widgets.cpp
            deps/imgui/backends/imgui_impl_sdl2.cpp
            deps/imgui/backends/imgui_impl_sdlrenderer2.cpp
        )
        add_executable(Lemur src/tools/lemur/main.cpp src/IO/VirtualFileSystem.cpp ${LEMUR_IMGUI_SOURCES})
        target_include_directories(Lemur PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/deps/imgui
            ${CMAKE_CURRENT_SOURCE_DIR}/deps/imgui/backends
            ${CMAKE_CURRENT_SOURCE_DIR}/deps/json
            ${SDL2_INCLUDE_DIRS}
        )
        target_link_libraries(Lemur PRIVATE SDL2::SDL2)
        set_target_properties(Lemur PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${sdk_runtime_dir}")
    endif()

    # [ SPECTRA LAUNCHER - LIGHTWEIGHT PROJECT BROWSER ]
    # The launcher uses SDL2 + ImGui SDL_Renderer only. It intentionally does
    # not link CrescendoCore, Vulkan, Jolt, audio, physics, or rendering servers.
    if (CRESCENDO_BUILD_LAUNCHER)
        set(LAUNCHER_IMGUI_SOURCES
            deps/imgui/imgui.cpp
            deps/imgui/imgui_draw.cpp
            deps/imgui/imgui_tables.cpp
            deps/imgui/imgui_widgets.cpp
            deps/imgui/backends/imgui_impl_sdl2.cpp
            deps/imgui/backends/imgui_impl_sdlrenderer2.cpp
        )
        add_executable(SpectraLauncher
            src/launcher/main.cpp
            src/launcher/LauncherApp.cpp
            src/launcher/LauncherPaths.cpp
            src/launcher/LauncherTheme.cpp
            src/launcher/BuildOrchestrator.cpp
            src/launcher/ProcessRunner.cpp
            src/launcher/ProjectGenerator.cpp
            src/launcher/ProjectManifest.cpp
            src/launcher/ProjectTemplates.cpp
            src/launcher/RecentProjects.cpp
            src/launcher/SdkDiscovery.cpp
            src/IO/VirtualFileSystem.cpp
            src/servers/display/CrescendoWindowIcon.cpp
            ${LAUNCHER_IMGUI_SOURCES}
        )
        target_include_directories(SpectraLauncher PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/src
            ${CMAKE_CURRENT_SOURCE_DIR}/deps
            ${CMAKE_CURRENT_SOURCE_DIR}/deps/imgui
            ${CMAKE_CURRENT_SOURCE_DIR}/deps/imgui/backends
            ${SDL2_INCLUDE_DIRS}
        )
        target_link_libraries(SpectraLauncher PRIVATE SDL2::SDL2)
        if (WIN32)
            target_link_libraries(SpectraLauncher PRIVATE shell32 ole32)
        endif()
        target_compile_features(SpectraLauncher PRIVATE cxx_std_17)
        set_target_properties(SpectraLauncher PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${sdk_runtime_dir}")
    endif()

    # [ CRESCENDO PACKER - VFS COMPILER ]
    if (CRESCENDO_BUILD_PACKER)
        add_executable(CrescendoPacker src/tools/CrescendoPacker.cpp)
        target_link_libraries(CrescendoPacker PRIVATE Crescendo::Core)
        target_include_directories(CrescendoPacker PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/src
        )
        set_target_properties(CrescendoPacker PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${sdk_runtime_dir}")
    endif()
endif()

# --- 7. TESTS ---
if (CRESCENDO_BUILD_TESTS AND NOT EMSCRIPTEN)
    add_subdirectory(tests)
endif()

# --- 8. INSTALLATION (Native Linux SDK) ---
if (NOT EMSCRIPTEN)
    set(CRESCENDO_INSTALL_CMAKE_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/Crescendo")
    set(CRESCENDO_INSTALL_LICENSE_DIR "${CMAKE_INSTALL_DATADIR}/crescendo/licenses")
    set(CRESCENDO_INSTALL_DOC_DIR "${CMAKE_INSTALL_DATADIR}/doc/crescendo")
    set(CRESCENDO_INSTALL_RESOURCE_DIR "${CMAKE_INSTALL_DATADIR}/crescendo")
    set(CRESCENDO_INSTALL_LIB_DIR "${CMAKE_INSTALL_LIBDIR}/crescendo/$<CONFIG>")

    install(TARGETS CrescendoCore CrescendoImGui CrescendoSpectraHost
        EXPORT CrescendoTargets
        ARCHIVE DESTINATION "${CRESCENDO_INSTALL_LIB_DIR}"
        LIBRARY DESTINATION "${CRESCENDO_INSTALL_LIB_DIR}"
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}/$<CONFIG>"
    )
    install(TARGETS CrescendoJoltRuntime
        EXPORT CrescendoTargets
    )
    install(EXPORT CrescendoTargets
        NAMESPACE Crescendo::
        FILE CrescendoTargets.cmake
        DESTINATION "${CRESCENDO_INSTALL_CMAKE_DIR}"
    )

    configure_package_config_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CrescendoConfig.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/CrescendoConfig.cmake"
        INSTALL_DESTINATION "${CRESCENDO_INSTALL_CMAKE_DIR}"
        PATH_VARS CMAKE_INSTALL_INCLUDEDIR CMAKE_INSTALL_LIBDIR CMAKE_INSTALL_DATADIR
    )
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/CrescendoConfigVersion.cmake"
        VERSION "${CRESCENDO_SDK_VERSION}"
        COMPATIBILITY SameMajorVersion
    )
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/CrescendoConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/CrescendoConfigVersion.cmake"
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CrescendoRuntimeResources.cmake"
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CrescendoProjectShaders.cmake"
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CrescendoStageRuntimeResources.cmake"
        DESTINATION "${CRESCENDO_INSTALL_CMAKE_DIR}"
    )

    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/crescendo/"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/crescendo"
        FILES_MATCHING PATTERN "*.hpp"
    )
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/deps/vk_mem_alloc.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/crescendo/vendor"
    )
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/deps/imgui/"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/crescendo/third_party/imgui"
        FILES_MATCHING PATTERN "*.h"
    )
    install(DIRECTORY "${joltphysics_SOURCE_DIR}/Jolt/"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/Jolt"
        FILES_MATCHING PATTERN "*.h" PATTERN "*.inl"
    )

    install(FILES ${CRESCENDO_RUNTIME_SHADER_OUTPUTS}
        DESTINATION "${CRESCENDO_INSTALL_RESOURCE_DIR}/shaders"
    )
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/conf/engine_settings.toml"
        DESTINATION "${CRESCENDO_INSTALL_RESOURCE_DIR}/conf"
    )
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/templates/"
        DESTINATION "${CRESCENDO_INSTALL_RESOURCE_DIR}/templates"
    )
    file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/templates/"
        DESTINATION "${CMAKE_BINARY_DIR}/share/crescendo/templates"
    )

    if (CRESCENDO_BUILD_SPECTRA)
        install(TARGETS Spectra RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    endif()
    if (CRESCENDO_BUILD_LAUNCHER)
        install(TARGETS SpectraLauncher RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    endif()
    if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        foreach(app IN ITEMS Spectra SpectraLauncher)
            if (TARGET ${app})
                install(FILES "conf/io.github.blackospreydigital.${app}.desktop"
                    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
            endif()
        endforeach()
        if (TARGET Spectra OR TARGET SpectraLauncher)
            install(FILES "${crescendo_icon}"
                DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/64x64/apps"
                RENAME "io.github.blackospreydigital.Crescendo.png")
        endif()
    endif()
    install(TARGETS CrescendoPlayer CrescendoGrove RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    # Installed native hosts resolve engine:// relative to their executable directory.
    install(FILES ${CRESCENDO_RUNTIME_SHADER_OUTPUTS}
        DESTINATION "${CMAKE_INSTALL_BINDIR}/shaders"
    )
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/conf/engine_settings.toml"
        DESTINATION "${CMAKE_INSTALL_BINDIR}/conf"
    )

    install(FILES "$<TARGET_FILE:Jolt>" DESTINATION "${CRESCENDO_INSTALL_LIB_DIR}" RENAME "libJolt.a")
    install(FILES "$<TARGET_FILE:enet_static>" DESTINATION "${CRESCENDO_INSTALL_LIB_DIR}" RENAME "libenet.a")
    install(FILES "$<TARGET_FILE:ozz_animation>" DESTINATION "${CRESCENDO_INSTALL_LIB_DIR}" RENAME "libozz_animation.a")
    install(FILES "$<TARGET_FILE:ozz_base>" DESTINATION "${CRESCENDO_INSTALL_LIB_DIR}" RENAME "libozz_base.a")

    install(FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/README.md"
        "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
        "${CMAKE_CURRENT_SOURCE_DIR}/docs/SDK_DISTRIBUTION.md"
        "${CMAKE_CURRENT_SOURCE_DIR}/docs/flux.md"
        "${CMAKE_CURRENT_SOURCE_DIR}/docs/billboards.md"
        "${CMAKE_CURRENT_SOURCE_DIR}/docs/grove.md"
        "${CMAKE_CURRENT_SOURCE_DIR}/docs/grove-tree-assets.md"
        "${CMAKE_CURRENT_SOURCE_DIR}/docs/grove-vegetation.md"
        "${CMAKE_CURRENT_SOURCE_DIR}/docs/grove-scatter.md"
        "${CMAKE_CURRENT_SOURCE_DIR}/docs/grove-wind-lod.md"
        "${CMAKE_CURRENT_SOURCE_DIR}/docs/grove-impostors-streaming.md"
        "${CMAKE_CURRENT_SOURCE_DIR}/docs/grove-forest-editor.md"
        "${CMAKE_CURRENT_SOURCE_DIR}/docs/vfx-assets.md"
        DESTINATION "${CRESCENDO_INSTALL_DOC_DIR}"
    )
    install(FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/THIRD_PARTY_NOTICES.md"
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/THIRD_PARTY_LICENSES.md"
        DESTINATION "${CRESCENDO_INSTALL_LICENSE_DIR}"
    )
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
        DESTINATION "${CRESCENDO_INSTALL_LICENSE_DIR}" RENAME "Crescendo-LICENSE.txt")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/deps/imgui/LICENSE.txt"
        DESTINATION "${CRESCENDO_INSTALL_LICENSE_DIR}" RENAME "imgui-LICENSE.txt")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/deps/ozz-animation/LICENSE.md"
        DESTINATION "${CRESCENDO_INSTALL_LICENSE_DIR}" RENAME "ozz-animation-LICENSE.md")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/deps/sol/LICENSE.txt"
        DESTINATION "${CRESCENDO_INSTALL_LICENSE_DIR}" RENAME "sol-LICENSE.txt")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/deps/gli/manual.md"
        DESTINATION "${CRESCENDO_INSTALL_LICENSE_DIR}" RENAME "gli-LICENSE.md")
    install(FILES "${joltphysics_SOURCE_DIR}/LICENSE"
        DESTINATION "${CRESCENDO_INSTALL_LICENSE_DIR}" RENAME "jolt-LICENSE.txt")
    install(FILES "${enet_SOURCE_DIR}/LICENSE"
        DESTINATION "${CRESCENDO_INSTALL_LICENSE_DIR}" RENAME "enet-LICENSE.txt")
endif()
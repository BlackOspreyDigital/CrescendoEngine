cmake_minimum_required(VERSION 3.24)

if (NOT DEFINED SDK_SOURCE_DIR OR SDK_SOURCE_DIR STREQUAL "" OR
    NOT DEFINED SDK_BUILD_DIR OR SDK_BUILD_DIR STREQUAL "" OR
    NOT DEFINED SDK_CONFIG)
    message(FATAL_ERROR "installed_sdk_test requires SDK_SOURCE_DIR, SDK_BUILD_DIR, and SDK_CONFIG")
endif()

execute_process(COMMAND mktemp -d -t crescendo-installed-sdk.XXXXXXXX
    OUTPUT_VARIABLE _work OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY
)
set(_stage "${_work}/stage")
set(_install_prefix "${_work}/prefix")
set(_prefix_orig "${_stage}${_install_prefix}")
set(_prefix_relocated "${_work}/prefix-relocated")
set(_consumer_dir "${_work}/consumer project/src")
set(_consumer_build "${_work}/consumer project/build-original")
set(_consumer_build_relocated "${_work}/consumer project/build-relocated")

set(_forbidden_paths
    "${SDK_SOURCE_DIR}"
    "${SDK_BUILD_DIR}"
)

function(_fail message_text)
    message(FATAL_ERROR "[installed-sdk-test] ${message_text}")
endfunction()

function(_run_checked label)
    execute_process(
        COMMAND ${ARGN}
        RESULT_VARIABLE _rc
        OUTPUT_VARIABLE _out
        ERROR_VARIABLE _err
    )
    if (NOT _rc EQUAL 0)
        _fail("${label} failed (${_rc})\n${_out}\n${_err}")
    endif()
endfunction()

function(_require_path path)
    if (NOT EXISTS "${path}")
        _fail("Missing expected path: ${path}")
    endif()
endfunction()

function(_forbid_text_in_file file label)
    if (NOT EXISTS "${file}")
        return()
    endif()
    file(READ "${file}" _content)
    string(REPLACE "${_work}" "<installed-sdk-test-work>" _content "${_content}")
    foreach(_needle IN LISTS _forbidden_paths)
        string(FIND "${_content}" "${_needle}" _pos)
        if (NOT _pos EQUAL -1)
            _fail("${label} leaks forbidden path '${_needle}': ${file}")
        endif()
    endforeach()
endfunction()

function(_scan_tree_for_paths root pattern label)
    file(GLOB_RECURSE _files "${root}/${pattern}")
    foreach(_file IN LISTS _files)
        _forbid_text_in_file("${_file}" "${label}")
    endforeach()
endfunction()

function(_scan_binary_for_strings binary check_retired)
    if (NOT EXISTS "${binary}")
        return()
    endif()
    if (NOT STRINGS_EXECUTABLE)
        return()
    endif()
    execute_process(
        COMMAND "${STRINGS_EXECUTABLE}" "${binary}"
        RESULT_VARIABLE _rc
        OUTPUT_VARIABLE _strings
        ERROR_QUIET
    )
    if (NOT _rc EQUAL 0)
        return()
    endif()
    string(REPLACE "${_work}" "<installed-sdk-test-work>" _strings "${_strings}")
    foreach(_needle IN LISTS _forbidden_paths)
        string(FIND "${_strings}" "${_needle}" _pos)
        if (NOT _pos EQUAL -1)
            _fail("Installed binary leaks forbidden path '${_needle}': ${binary}")
        endif()
    endforeach()
    if (check_retired)
        foreach(_retired_identifier IN ITEMS
            "CrescendoLocalProject"
            "CrescendoLocalProjectHost"
            "LocalProjectSession"
            "LocalProjectHost"
            "SelectLocalProjectFactory"
            "src/controllers")
            string(FIND "${_strings}" "${_retired_identifier}" _pos)
            if (NOT _pos EQUAL -1)
                _fail("Installed binary contains retired compatibility identifier '${_retired_identifier}': ${binary}")
            endif()
        endforeach()
        if (NM_EXECUTABLE)
            execute_process(
                COMMAND "${NM_EXECUTABLE}" -C "${binary}"
                RESULT_VARIABLE _nm_rc
                OUTPUT_VARIABLE _symbols
                ERROR_QUIET
            )
            if (_nm_rc EQUAL 0)
                foreach(_retired_symbol IN ITEMS
                    "Crescendo::LocalProjectSession"
                    "Crescendo::LocalProjectHost"
                    "Crescendo::SelectLocalProjectFactory")
                    string(FIND "${_symbols}" "${_retired_symbol}" _pos)
                    if (NOT _pos EQUAL -1)
                        _fail("Installed binary contains retired compatibility symbol '${_retired_symbol}': ${binary}")
                    endif()
                endforeach()
            endif()
        endif()
    endif()
endfunction()

find_program(STRINGS_EXECUTABLE strings)
find_program(NM_EXECUTABLE nm)

# 1. Stage into scratch space, including any absolute install destinations.
# Seed paths belonging to other packages: the SDK must not replace or remove them.
set(_sentinels lib/libJolt.a include/enet.h include/ozz/unrelated.h lib/cmake/enet/unrelated.cmake)
foreach(_prefix IN ITEMS "${_install_prefix}" "${_prefix_orig}")
    foreach(_path IN LISTS _sentinels)
        file(WRITE "${_prefix}/${_path}" "Pre-existing file: ${_path}\n")
    endforeach()
endforeach()
set(_install_args --install "${SDK_BUILD_DIR}" --prefix "${_install_prefix}")
if (NOT SDK_CONFIG STREQUAL "")
    list(APPEND _install_args --config "${SDK_CONFIG}")
endif()
_run_checked("SDK install" "${CMAKE_COMMAND}" -E env "DESTDIR=${_stage}" "CMAKE_INSTALL_MODE=COPY"
    "${CMAKE_COMMAND}" ${_install_args})
foreach(_prefix IN ITEMS "${_install_prefix}" "${_prefix_orig}")
    foreach(_path IN LISTS _sentinels)
        _require_path("${_prefix}/${_path}")
        file(READ "${_prefix}/${_path}" _contents)
        if (NOT _contents STREQUAL "Pre-existing file: ${_path}\n")
            _fail("SDK install overwrote a pre-existing file: ${_prefix}/${_path}")
        endif()
        file(REMOVE "${_prefix}/${_path}")
    endforeach()
endforeach()

# 2. Verify configuration-aware layout and the absence of upstream install artifacts.
foreach(_lib
    libCrescendoCore.a
    libCrescendoImGui.a
    libCrescendoSpectraHost.a
    libJolt.a
    libenet.a
    libozz_animation.a
    libozz_base.a)
    _require_path("${_prefix_orig}/lib/crescendo/${SDK_CONFIG}/${_lib}")
endforeach()
foreach(_required
    include/crescendo/SpectraHost.hpp
    include/crescendo/ProjectSession.hpp
    include/crescendo/Billboard.hpp
    include/crescendo/AssetLoader.hpp
    include/crescendo/Grove.hpp
    include/crescendo/GroveVegetation.hpp
    include/crescendo/GroveImpostor.hpp
    include/crescendo/Surface.hpp
    include/crescendo/Planet.hpp
    include/crescendo/PlanetDensity.hpp
    include/crescendo/PlanetChunk.hpp
    include/crescendo/PlanetStreaming.hpp
    include/crescendo/PlanetSurface.hpp
    include/crescendo/PlanetCollision.hpp
    include/crescendo/PlanetCamera.hpp
    include/crescendo/PlanetBiome.hpp
    include/crescendo/PlanetGrove.hpp
    include/crescendo/GroveProcedural.hpp
    include/crescendo/GroveFoliageAtlas.hpp
    bin/CrescendoGrove
    include/crescendo/vendor/vk_mem_alloc.h
    include/crescendo/third_party/imgui/imgui.h
    include/Jolt/Jolt.h
    share/crescendo/conf/engine_settings.toml
    share/crescendo/licenses/THIRD_PARTY_NOTICES.md
    share/crescendo/licenses/THIRD_PARTY_LICENSES.md
    share/crescendo/licenses/jolt-LICENSE.txt
    share/crescendo/licenses/enet-LICENSE.txt
    share/crescendo/licenses/imgui-LICENSE.txt
    share/crescendo/licenses/ozz-animation-LICENSE.md
    share/crescendo/licenses/sol-LICENSE.txt
    share/crescendo/licenses/gli-LICENSE.md)
    _require_path("${_prefix_orig}/${_required}")
endforeach()
foreach(_unwanted
    lib/libJolt.a
    lib/libenet.a
    include/enet.h
    include/Jolt/Jolt.cmake
    share/doc/ozz-animation
    bin/tools/gltf2ozz)
    if (EXISTS "${_prefix_orig}/${_unwanted}")
        _fail("Unwanted upstream dependency artifact remains installed: ${_prefix_orig}/${_unwanted}")
    endif()
endforeach()
file(GLOB _upstream_extras
    "${_prefix_orig}/lib/libozz*.a"
    "${_prefix_orig}/lib/libozz*.so*"
    "${_prefix_orig}/lib/cmake/enet/*"
    "${_prefix_orig}/include/ozz/*"
)
if (_upstream_extras)
    _fail("Unwanted upstream dependency artifacts were installed: ${_upstream_extras}")
endif()
foreach(_retired_install_path
    "${_prefix_orig}/src/controllers"
    "${_prefix_orig}/lib/crescendo/${SDK_CONFIG}/libCrescendoLocalProject.a"
    "${_prefix_orig}/lib/crescendo/${SDK_CONFIG}/libCrescendoLocalProjectHost.a")
    if (EXISTS "${_retired_install_path}")
        _fail("Retired compatibility artifact remains installed: ${_retired_install_path}")
    endif()
endforeach()
file(GLOB_RECURSE _retired_install_matches "${_prefix_orig}/*LocalProject*")
if (_retired_install_matches)
    _fail("Retired LocalProject compatibility artifact remains installed: ${_retired_install_matches}")
endif()
file(GLOB _installed_shaders "${_prefix_orig}/share/crescendo/shaders/*.spv")
if (NOT _installed_shaders)
    _fail("No installed shaders were staged")
endif()
foreach(_shader grove_preview.vert.spv grove_preview.frag.spv)
    _require_path("${_prefix_orig}/share/crescendo/shaders/${_shader}")
endforeach()

foreach(_app IN ITEMS SpectraLauncher Spectra CrescendoPlayer)
    if (_app STREQUAL "SpectraLauncher")
        set(_enabled "${SDK_BUILD_LAUNCHER}")
        set(_option SDK_BUILD_LAUNCHER)
    elseif (_app STREQUAL "Spectra")
        set(_enabled "${SDK_BUILD_SPECTRA}")
        set(_option SDK_BUILD_SPECTRA)
    else()
        set(_enabled ON)
    endif()
    set(_exe "${_prefix_orig}/bin/${_app}")
    if (_enabled OR _app STREQUAL "CrescendoPlayer" OR NOT DEFINED ${_option})
        _require_path("${_exe}")
        _run_checked("${_app} executable permissions" test -x "${_exe}")
        _scan_binary_for_strings("${_exe}" TRUE)
        if (NOT _app STREQUAL "SpectraLauncher")
            _require_path("${_prefix_orig}/bin/conf/engine_settings.toml")
            foreach(_shader IN LISTS _installed_shaders)
                get_filename_component(_shader_name "${_shader}" NAME)
                _require_path("${_prefix_orig}/bin/shaders/${_shader_name}")
            endforeach()
            if (_app STREQUAL "CrescendoPlayer")
                _require_path("${_prefix_orig}/bin/shaders/present.frag.spv")
                find_program(_player_nm NAMES nm llvm-nm REQUIRED)
                execute_process(COMMAND "${_player_nm}" -C "${_exe}"
                    RESULT_VARIABLE _nm_status OUTPUT_VARIABLE _player_symbols)
                if (NOT _nm_status EQUAL 0 OR _player_symbols MATCHES "ImGui::|ImGui_Impl|Crescendo::EditorUI::|ImGuizmo::")
                    _fail("Could not verify that the installed Player is free of editor symbols: ${_exe}")
                endif()
            endif()
        else()
            find_program(_readelf NAMES readelf llvm-readelf REQUIRED)
            execute_process(COMMAND "${_readelf}" -d "${_exe}"
                RESULT_VARIABLE _readelf_status OUTPUT_VARIABLE _dynamic)
            if (NOT _readelf_status EQUAL 0)
                _fail("Could not inspect launcher runtime dependencies: ${_exe}")
            endif()
            if (_dynamic MATCHES "NEEDED[^[]*\\[(libvulkan|libJolt|libktx|liblua|libCrescendo)")
                _fail("Launcher depends on an engine runtime library:\n${_dynamic}")
            endif()
        endif()
    elseif (EXISTS "${_exe}")
        _fail("Disabled application was installed: ${_exe}")
    endif()
endforeach()

set(_templates "${_prefix_orig}/share/crescendo/templates")
_require_path("${_templates}/manifest.toml")
foreach(_id IN ITEMS blank first_person third_person top_down rts vehicle_sandbox)
    _require_path("${_templates}/${_id}/template.toml")
    _require_path("${_templates}/${_id}/files/CMakeLists.txt.in")
    _require_path("${_templates}/${_id}/files/src/main.cpp.in")
endforeach()
file(GLOB_RECURSE _template_files RELATIVE "${SDK_SOURCE_DIR}/templates" "${SDK_SOURCE_DIR}/templates/*")
foreach(_path IN LISTS _template_files)
    _require_path("${_templates}/${_path}")
    file(SHA256 "${SDK_SOURCE_DIR}/templates/${_path}" _source_hash)
    file(SHA256 "${_templates}/${_path}" _installed_hash)
    if (NOT _installed_hash STREQUAL _source_hash)
        _fail("Installed template differs from the source template: ${_path}")
    endif()
endforeach()

# Metadata and binary path/private-isolation scans after install.
_scan_tree_for_paths("${_prefix_orig}/lib/cmake/Crescendo" "*.cmake" "installed CMake metadata")
_scan_binary_for_strings("${_prefix_orig}/lib/crescendo/${SDK_CONFIG}/libCrescendoCore.a" FALSE)
_scan_binary_for_strings("${_prefix_orig}/lib/crescendo/${SDK_CONFIG}/libCrescendoImGui.a" FALSE)
_scan_binary_for_strings("${_prefix_orig}/lib/crescendo/${SDK_CONFIG}/libCrescendoSpectraHost.a" FALSE)
_scan_binary_for_strings("${_prefix_orig}/lib/crescendo/${SDK_CONFIG}/libJolt.a" FALSE)

# 3. Generate an external consumer and per-header self-containment translation units.
file(MAKE_DIRECTORY "${_consumer_dir}/src" "${_consumer_dir}/headers")
file(GLOB_RECURSE _installed_headers "${_prefix_orig}/include/crescendo/*.hpp")
list(SORT _installed_headers)
set(_header_sources "")
set(_header_index 0)
foreach(_header IN LISTS _installed_headers)
    file(RELATIVE_PATH _relative_header "${_prefix_orig}/include" "${_header}")
    set(_header_check "${_consumer_dir}/headers/header_check_${_header_index}.cpp")
    file(WRITE "${_header_check}" "#include <${_relative_header}>\n")
    list(APPEND _header_sources "headers/header_check_${_header_index}.cpp")
    math(EXPR _header_index "${_header_index} + 1")
endforeach()

string(REPLACE ";" "\n    " _header_sources_cmake "${_header_sources}")
file(WRITE "${_consumer_dir}/CMakeLists.txt"
"cmake_minimum_required(VERSION 3.24)
project(CrescendoInstalledConsumerRegression CXX)

find_package(Crescendo CONFIG REQUIRED)

add_library(InstalledHeaderSelfContainment OBJECT
    ${_header_sources_cmake}
)
target_link_libraries(InstalledHeaderSelfContainment PRIVATE Crescendo::SpectraHost)

foreach(host InstalledExternalHost InstalledSiblingHost)
    add_executable(\${host} src/main.cpp)
    target_link_libraries(\${host} PRIVATE Crescendo::SpectraHost)
    crescendo_add_runtime_resources(\${host})
    crescendo_compile_project_shaders(\${host}
        OUTPUT_DIRECTORY \"\${CMAKE_CURRENT_BINARY_DIR}/project shaders\"
        SOURCES shaders/project.vert shaders/project.frag
        INCLUDE_DIRECTORIES shaders/shared
    )
    set_target_properties(\${host} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY \"\${CMAKE_BINARY_DIR}/runtime\"
    )
endforeach()
")

file(WRITE "${_consumer_dir}/shaders/shared/color.glsl" "#define PROJECT_COLOR 0.25\n")
file(WRITE "${_consumer_dir}/shaders/project.vert" [=[
#version 450
layout(location = 0) in vec3 position;
layout(location = 0) out vec2 coord;
layout(push_constant) uniform ProjectDraw {
    mat4 clipFromLocal;
    uvec4 params[4];
} draw;
void main() {
    gl_Position = draw.clipFromLocal * vec4(position, 1.0);
    coord = position.xy;
}
]=])
file(WRITE "${_consumer_dir}/shaders/project.frag" [=[
#version 450
#extension GL_GOOGLE_include_directive : require
#include "color.glsl"
layout(location = 0) in vec2 coord;
layout(location = 0) out vec4 color;
void main() {
    if (coord.x < 0.5) discard;
    color = vec4(PROJECT_COLOR);
}
]=])

file(WRITE "${_consumer_dir}/src/main.cpp" [=[
#include <crescendo/SpectraHost.hpp>
#include <crescendo/ProjectSession.hpp>
#include <crescendo/AssetLoader.hpp>
#include <crescendo/GroveFoliageAtlas.hpp>
#include <crescendo/GroveProcedural.hpp>
#include <crescendo/GroveVegetation.hpp>
#include <crescendo/GroveHiZ.hpp>
#include <crescendo/Surface.hpp>
#include <crescendo/Planet.hpp>
#include <crescendo/PlanetDensity.hpp>
#include <crescendo/PlanetChunk.hpp>
#include <crescendo/PlanetStreaming.hpp>
#include <crescendo/PlanetSurface.hpp>
#include <crescendo/PlanetCollision.hpp>
#include <crescendo/PlanetCamera.hpp>
#include <crescendo/PlanetBiome.hpp>
#include <crescendo/PlanetGrove.hpp>
#include <imgui.h>
#include <cmath>
#include <memory>

namespace {
class InstalledRegressionSession final : public Crescendo::ProjectSession {
public:
    Crescendo::ProjectSessionPolicy PolicyFor(const Crescendo::Scene&) const override {
        return {};
    }
    bool Initialize(const Crescendo::ProjectSessionContext&, glm::vec3) override {
        return true;
    }
    void Update(const Crescendo::ProjectSessionContext&, float, float) override {
        (void)ImGui::GetCurrentContext();
    }
    void Shutdown() override {}
};

std::unique_ptr<Crescendo::ProjectSession> CreateSession(const Crescendo::Scene&) {
    return std::make_unique<InstalledRegressionSession>();
}
}

int main(int argc, char* argv[]) {
    Crescendo::Grove::FoliageAtlas installedAtlasProbe;
    installedAtlasProbe.id = "installed_sdk_probe";
    (void)installedAtlasProbe;
    Crescendo::PlanetDefinition installedPlanetProbe;
    installedPlanetProbe.id = Crescendo::PlanetAllocateId();
    installedPlanetProbe.seed = 42;
    if (!installedPlanetProbe.Validate()) return 6;
    const auto installedPlanetFrame = Crescendo::PlanetReferenceFrame::FromEntity(
        {6371000.0, -1234567.0, 987654.0}, {10.0f, 20.0f, 30.0f});
    const auto installedPlanetLocal = installedPlanetFrame.ToLocal(
        installedPlanetFrame.ToWorld({25000.0, 0.0, 0.0}));
    if (glm::length(installedPlanetLocal - glm::dvec3(25000.0, 0.0, 0.0)) > 1e-6) return 7;
    Crescendo::PlanetSurfaceFrame installedPlanetSurface;
    if (!installedPlanetFrame.SampleSurfaceFrame(
            installedPlanetFrame.ToWorld({25000.0, 0.0, 0.0}), installedPlanetSurface) ||
        !installedPlanetSurface.valid) return 8;
    const Crescendo::PlanetDensityField installedDensityProbe(installedPlanetProbe);
    if (!std::isfinite(installedDensityProbe.Evaluate({0.0, 0.0, 0.0})) ||
        installedDensityProbe.Evaluate({50000.0, 0.0, 0.0}) <= 0.0f) return 9;
    const Crescendo::PlanetChunkHierarchy installedChunkHierarchy(installedPlanetProbe);
    const auto installedRootChunk = installedChunkHierarchy.RootKey(Crescendo::PlanetCubeFace::PositiveX);
    if (!installedChunkHierarchy.IsValid(installedRootChunk) ||
        installedChunkHierarchy.Children(installedRootChunk).size() != 4) return 10;
    Crescendo::PlanetChunkSelectionSettings installedSelectionProbe;
    installedSelectionProbe.lodBias = 0.5f;
    installedSelectionProbe.targetPixelSize = 128.0f;
    installedSelectionProbe.viewportHeight = 1080.0f;
    installedSelectionProbe.verticalFovDegrees = 60.0f;
    installedSelectionProbe.maxViewDistance = 500000.0;
    if (installedSelectionProbe.lodBias != 0.5f ||
        installedSelectionProbe.maxViewDistance != 500000.0) return 29;
    const auto installedResolvedSelection = Crescendo::ResolvePlanetChunkSelectionPolicy(
        installedSelectionProbe, 1440, 75.0f);
    if (installedResolvedSelection.viewportHeight != 1440.0f ||
        installedResolvedSelection.verticalFovDegrees != 75.0f) return 30;
    Crescendo::PlanetStreamingSettings installedStreamingProbe;
    installedStreamingProbe.generateCollision = true;
    if (!installedStreamingProbe.generateCollision ||
        Crescendo::PlanetStreamingStats{}.collisionChunks != 0) return 31;
    installedStreamingProbe.maxPendingJobs = 1;
    Crescendo::PlanetChunkStreamer installedStreamer(installedPlanetProbe, {}, {},
        installedStreamingProbe);
    installedStreamer.Shutdown();
    if (installedStreamer.Pending()) return 11;
    const Crescendo::PlanetRenderStats installedPlanetRenderStats{};
    if (installedPlanetRenderStats.enabled || installedPlanetRenderStats.residentChunks != 0) return 12;
    std::array<glm::vec4, 6> installedPlanetPlanes{};
    installedPlanetPlanes[0] = glm::vec4(0.0f, 0.0f, 1.0f, -10.0f);
    if (!Crescendo::PlanetChunkSphereInFrustum(installedPlanetPlanes, {0.0f, 0.0f, 20.0f}, 2.0f) ||
        !Crescendo::PlanetChunkVisibleAboveHorizon(
            {1000.0, 0.0, 0.0}, {0.0, 0.0, 0.0}, 100.0, {100.0, 0.0, 0.0}, 10.0)) return 13;
    Crescendo::PlanetSurfaceAppearance installedPlanetAppearance;
    if (!installedPlanetAppearance.Validate()) return 14;
    installedPlanetAppearance.rockColor = {0.18f, 0.17f, 0.16f};
    installedPlanetAppearance.detailStrength = 0.6f;
    installedPlanetAppearance.roughness = 0.9f;
    if (!installedPlanetAppearance.Validate()) return 15;
    Crescendo::PlanetSurfaceSampler installedPlanetSurfaceSampler(installedPlanetProbe);
    Crescendo::SurfaceQuery installedPlanetQuery;
    installedPlanetQuery.position = {50000.0, 0.0, 0.0};
    Crescendo::SurfaceSample installedPlanetSample;
    if (!installedPlanetSurfaceSampler.Sample(installedPlanetQuery, installedPlanetSample) ||
        !installedPlanetSample.valid) return 16;
    const glm::dvec3 installedPlanetGravity = Crescendo::PlanetGravityAt(
        installedPlanetProbe, {}, {50000.0, 0.0, 0.0});
    if (glm::length(installedPlanetGravity) <= 0.0 ||
        glm::dot(glm::normalize(installedPlanetGravity), glm::dvec3(-1.0, 0.0, 0.0)) < 0.99) return 17;
    Crescendo::PhysicsPlanetChunkCollisionSink* installedCollisionSinkProbe = nullptr;
    (void)installedCollisionSinkProbe;
    Crescendo::PlanetViewCoordinates installedPlanetView;
    installedPlanetView.localDirection = {1.0, 0.0, 0.0};
    installedPlanetView.altitude = 2.0;
    Crescendo::PlanetCameraPose installedPlanetPose;
    if (!Crescendo::ResolvePlanetCameraPose(installedPlanetProbe, {}, installedPlanetView,
            installedPlanetPose) || !installedPlanetPose.valid) return 18;
    Crescendo::PlanetCameraPose installedPlanetOrbitPose;
    if (!Crescendo::BlendPlanetCameraPose(installedPlanetProbe, {}, installedPlanetView,
            installedPlanetView, 0.5f, installedPlanetOrbitPose) || !installedPlanetOrbitPose.valid)
        return 19;
    Crescendo::PlanetOrbitController installedOrbitController;
    installedOrbitController.SetTarget(installedPlanetProbe, installedPlanetFrame);
    Crescendo::PlanetCameraPose installedControllerPose;
    if (!installedOrbitController.HasTarget() ||
        !installedOrbitController.Resolve(installedControllerPose) ||
        !installedControllerPose.valid) return 33;
    Crescendo::PlanetBiomeSurfaceSampler installedBiomeSampler(installedPlanetProbe);
    Crescendo::SurfaceSample installedBiomeSample;
    if (!installedBiomeSampler.Sample(installedPlanetQuery, installedBiomeSample) ||
        !installedBiomeSample.valid || installedBiomeSample.layerCount != 3 ||
        std::abs(installedBiomeSample.TotalWeight() - 1.0f) > 1e-4f) return 20;
    const auto installedBiomeClimateProbe = Crescendo::SamplePlanetBiome(
        installedPlanetProbe, {}, installedPlanetQuery.position);
    if (!installedBiomeClimateProbe.valid ||
        installedBiomeClimateProbe.temperature < 0.0f ||
        installedBiomeClimateProbe.temperature > 1.0f ||
        installedBiomeClimateProbe.moisture < 0.0f ||
        installedBiomeClimateProbe.moisture > 1.0f) return 34;
    Crescendo::PlanetChunkKey installedGroveCell;
    if (!Crescendo::PlanetGroveCellForWorld(installedPlanetProbe, {}, 256.0,
            {50000.0, 0.0, 0.0}, installedGroveCell) ||
        installedGroveCell.planetId != installedPlanetProbe.id) return 21;
    const glm::vec3 installedGroveWind = Crescendo::PlanetGroveTangentWind(
        {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f});
    if (glm::length(installedGroveWind - glm::vec3(0.0f, 1.0f, 0.0f)) > 1e-4f) return 22;
    Crescendo::PlanetGroveScatterCoordinator installedCoordinatorProbe;
    if (installedCoordinatorProbe.PlanetCount() != 0 ||
        installedCoordinatorProbe.PlanetLayerCount() != 0 ||
        installedCoordinatorProbe.HasPlanetLayer(installedPlanetProbe.id, "installed_probe")) return 27;
    const std::string installedProviderProbe =
        Crescendo::PlanetGroveProviderId(installedPlanetProbe.id, "installed_probe");
    if (installedProviderProbe.empty() || installedProviderProbe.size() > 64) return 28;
    Crescendo::PlanetGroveScatterStreamingSettings installedScatterSettingsProbe;
    installedScatterSettingsProbe.async = true;
    installedScatterSettingsProbe.workerThreads = 2;
    installedScatterSettingsProbe.maxPendingJobs = 4;
    Crescendo::PlanetGroveScatterStreamingStats installedScatterStatsProbe;
    installedScatterStatsProbe.async = installedScatterSettingsProbe.async;
    installedScatterStatsProbe.pendingJobs = 1;
    installedScatterStatsProbe.terrainGating = true;
    installedScatterStatsProbe.terrainResidentChunks = 1;
    (void)installedScatterStatsProbe;
    Crescendo::PlanetBiomeAsset installedBiomeAssetProbe;
    installedBiomeAssetProbe.id = "installed_probe";
    installedBiomeAssetProbe.biome.rockSlopeStart = 0.20f;
    const std::string installedBiomeAssetJson =
        Crescendo::SerializePlanetBiomeAssetJson(installedBiomeAssetProbe);
    Crescendo::PlanetBiomeAsset installedBiomeAssetParsed;
    if (!Crescendo::ParsePlanetBiomeAssetJson(installedBiomeAssetJson,
            installedBiomeAssetParsed) || installedBiomeAssetParsed.id != "installed_probe") return 26;
    const auto installedMadeBiomeAsset = Crescendo::MakePlanetBiomeAsset(
        "made_probe", installedPlanetProbe, installedPlanetAppearance);
    if (installedMadeBiomeAsset.id != "made_probe" || !installedMadeBiomeAsset.Validate()) return 32;
    installedPlanetProbe.biome.rockSlopeStart = 0.20f;
    installedPlanetProbe.biome.highlandAltitudeEnd = 0.90f;
    if (!installedPlanetProbe.biome.Validate()) return 25;
    Crescendo::PlanetReferenceFrame installedScatterFrameProbe;
    Crescendo::Grove::ScatterRecipe installedScatterRecipeProbe;
    installedScatterRecipeProbe.id = "installed_probe";
    installedScatterRecipeProbe.species = "oak";
    Crescendo::PlanetGroveScatterStreamer installedScatterStreamerProbe(
        installedPlanetProbe, installedScatterFrameProbe, installedScatterRecipeProbe, 1);
    installedScatterStreamerProbe.SetTerrainResidencyGating(true);
    if (!installedScatterStreamerProbe.TerrainResidencyGatingEnabled()) return 23;
    Crescendo::PlanetChunkResidencyEvent installedResidencyProbe;
    installedResidencyProbe.change = Crescendo::PlanetChunkResidencyChange::Loaded;
    installedScatterStreamerProbe.ApplyTerrainResidencyEvent(installedResidencyProbe);
    installedScatterStreamerProbe.ReplaceTerrainResidency({}, 0);
    installedScatterStreamerProbe.Shutdown();
    if (installedScatterStreamerProbe.ResidentTerrainChunks() != 0) return 24;
    (void)installedPlanetProbe;
    Crescendo::Grove::ProceduralTreeDefinition installedProceduralProbe =
        Crescendo::Grove::MakeProceduralPreset(Crescendo::Grove::ProceduralPreset::Pine);
    installedProceduralProbe.canopy.shape = Crescendo::Grove::CanopyEnvelopeShape::Conical;
    (void)Crescendo::Grove::ParseBranchDistribution("whorled");
    (void)Crescendo::Grove::ParseGroundClumpShape("tuft");
    (void)Crescendo::Grove::ParseProceduralGroupKind("ground_clump");
    (void)Crescendo::Grove::ParseProceduralGroupKind("multi_stem");
    (void)installedProceduralProbe;
    Crescendo::Grove::GpuResidentSettings installedResidentProbe;
    installedResidentProbe.enabled = true;
    installedResidentProbe.maxResidentInstances = 1024;
    installedResidentProbe.maxResidentBytes = 1024ULL * 112ULL;
    installedResidentProbe.gpuDrivenSelection = true;
    Crescendo::Grove::VegetationSettings installedVegetationProbe;
    installedVegetationProbe.gpuResident = installedResidentProbe;
    Crescendo::Grove::RenderStats installedRenderStatsProbe;
    const auto installedHiZProbe = Crescendo::Grove::BuildHiZPyramidCPU({0.5f, 0.25f, 0.75f, 0.0f}, 2, 2);
    if (installedHiZProbe.mipCount != 2 || installedHiZProbe.levels.back().front() != 0.0f) return 3;
    installedRenderStatsProbe.gpuResident = true;
    installedRenderStatsProbe.gpuDrivenSelection = true;
    installedRenderStatsProbe.gpuDrivenCandidates = 9;
    installedRenderStatsProbe.hiZOcclusion = true;
    installedRenderStatsProbe.hiZPyramidLevels = 10;
    installedRenderStatsProbe.hiZCulledCandidates = 4;
    installedRenderStatsProbe.gpuOpaqueMs = 0.5;
    installedRenderStatsProbe.gpuHiZBuildMs = 0.25;
    installedRenderStatsProbe.gpuFrameMs = 4.0;
    installedRenderStatsProbe.residentMetadataBytes = 48ULL * 131072ULL;
    installedVegetationProbe.cull.hiZOcclusion = true;
    installedRenderStatsProbe.uploadedResidentBytes = 112;
    installedRenderStatsProbe.gpuTimingAvailable = true;
    (void)installedVegetationProbe;
    (void)installedRenderStatsProbe;
    Crescendo::Grove::ScatterRecipe installedScatterProbe;
    installedScatterProbe.surface.enabled = true;
    installedScatterProbe.surface.allowedLayers = {"grass"};
    installedScatterProbe.surface.minAllowedWeight = 0.5;
    Crescendo::SurfaceSample installedSurfaceProbe;
    installedSurfaceProbe.valid = true;
    installedSurfaceProbe.layers[0] = {Crescendo::SurfaceLayerIdOf("grass"), 1.0f};
    installedSurfaceProbe.layerCount = 1;
    const auto installedFilterProbe =
        Crescendo::Grove::EvaluateScatterSurfaceFilter(installedScatterProbe.surface, installedSurfaceProbe);
    (void)installedFilterProbe;
    Crescendo::SurfaceTransform installedTransformProbe;
    installedTransformProbe.origin = {1.0, 2.0, 3.0};
    (void)installedTransformProbe;
    Crescendo::SpectraHostOptions options;
    options.windowWidth = 640;
    options.windowHeight = 480;
    options.windowTitle = "Installed SDK Regression";
    return RunSpectra(argc, argv, &CreateSession, options);
}
]=])

function(_build_consumer label build_dir prefix)
    _run_checked("${label} configure"
        "${CMAKE_COMMAND}" -S "${_consumer_dir}" -B "${build_dir}"
        "-DCMAKE_BUILD_TYPE=${SDK_CONFIG}"
        "-DCMAKE_PREFIX_PATH=${prefix}"
        "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"
    )
    _run_checked("${label} build"
        "${CMAKE_COMMAND}" --build "${build_dir}" --parallel 2
    )
endfunction()

function(_find_built_host build_dir output_var)
    set(_hosts "${build_dir}/runtime/InstalledExternalHost")
    if (NOT EXISTS "${_hosts}")
        file(GLOB_RECURSE _hosts "${build_dir}/runtime/*/InstalledExternalHost")
    endif()
    if (NOT _hosts OR NOT EXISTS "${_hosts}")
        _fail("Built external host was not found under ${build_dir}/runtime")
    endif()
    set(${output_var} "${_hosts}" PARENT_SCOPE)
endfunction()

function(_verify_consumer_outputs label build_dir prefix)
    _find_built_host("${build_dir}" _host)
    get_filename_component(_runtime "${_host}" DIRECTORY)
    _require_path("${_runtime}/InstalledSiblingHost")
    foreach(_project_shader project.vert.spv project.frag.spv)
        _require_path("${build_dir}/project shaders/${_project_shader}")
        if (EXISTS "${_runtime}/shaders/${_project_shader}")
            _fail("${label} staged a project shader as an SDK runtime resource")
        endif()
    endforeach()
    file(GLOB _shaders RELATIVE "${prefix}/share/crescendo" "${prefix}/share/crescendo/shaders/*.spv")
    foreach(_resource conf/engine_settings.toml ${_shaders})
        file(SHA256 "${prefix}/share/crescendo/${_resource}" _expected)
        file(SHA256 "${_runtime}/${_resource}" _actual)
        if (NOT _expected STREQUAL _actual)
            _fail("${label} staged different bytes for ${_resource}")
        endif()
    endforeach()
    _forbid_text_in_file("${build_dir}/compile_commands.json" "${label} compile_commands")
    _scan_binary_for_strings("${_host}" TRUE)
endfunction()

# Materialize the installed Blank template and add a CPU-only Flux executable to it.
set(_blank "${_work}/Flux Blank")
set(PROJECT_IDENTIFIER FluxBlank)
set(PROJECT_DISPLAY_NAME_CPP "Flux Blank")
set(PROJECT_DISPLAY_NAME_TOML "Flux Blank")
set(STARTUP_SCENE "scenes/main.json")
set(TEXTURE_FILTER "linear")
set(MIP_FILTER "linear")
set(SHADOW_ATLAS_RESOLUTION 4096)
set(RECTANGLE_SHADOW_DISTANCE 50.0)
set(RECTANGLE_SHADOW_EDGE_BLEND 0.0)
set(RETRO_ENABLED false)
set(RETRO_RENDER_HEIGHT 240)
set(RETRO_NEAREST_UPSCALING true)
set(RETRO_ORDERED_DITHER false)
set(_blank_template "${_templates}/blank/files")
file(GLOB_RECURSE _blank_files RELATIVE "${_blank_template}" "${_blank_template}/*.in")
foreach(_template IN LISTS _blank_files)
    string(REGEX REPLACE "\\.in$" "" _file "${_template}")
    configure_file("${_blank_template}/${_template}" "${_blank}/${_file}" @ONLY)
endforeach()
file(COPY_FILE "${CMAKE_CURRENT_LIST_DIR}/fixtures/flux_blank_probe.cpp" "${_blank}/src/flux_probe.cpp")
file(APPEND "${_blank}/CMakeLists.txt" [=[

add_executable(FluxBlankProbe src/flux_probe.cpp)
target_link_libraries(FluxBlankProbe PRIVATE Crescendo::Core)
]=])

function(_build_flux_blank label prefix)
    set(_build "${_work}/flux-${label}")
    _run_checked("${label} Blank project configure" "${CMAKE_COMMAND}" -S "${_blank}" -B "${_build}"
        "-DCMAKE_PREFIX_PATH=${prefix}" "-DCMAKE_BUILD_TYPE=${SDK_CONFIG}" "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON")
    _run_checked("${label} Blank project build" "${CMAKE_COMMAND}" --build "${_build}" --parallel 2)
    _run_checked("${label} Blank project Flux probe" "${_build}/FluxBlankProbe")
    _forbid_text_in_file("${_build}/compile_commands.json" "${label} Blank project")
    if (NOT "${prefix}" STREQUAL "${_prefix_orig}")
        file(READ "${_build}/compile_commands.json" _commands)
        string(FIND "${_commands}" "${_prefix_orig}" _stale_prefix)
        if (NOT _stale_prefix EQUAL -1)
            _fail("Relocated Flux Blank project still references the original SDK prefix")
        endif()
    endif()
endfunction()

# 4. Build the consumers against the original installed prefix.
_build_consumer("original installed consumer" "${_consumer_build}" "${_prefix_orig}")
_verify_consumer_outputs("original installed consumer" "${_consumer_build}" "${_prefix_orig}")
_build_flux_blank("installed" "${_prefix_orig}")

# 5. Relocate the installed SDK prefix and rebuild the consumer against it.
_run_checked("copy installed prefix" "${CMAKE_COMMAND}" -E copy_directory "${_prefix_orig}" "${_prefix_relocated}")
_run_checked("relocated Grove authoring tool" "${_prefix_relocated}/bin/CrescendoGrove" --help)
_build_consumer("relocated installed consumer" "${_consumer_build_relocated}" "${_prefix_relocated}")
_verify_consumer_outputs("relocated installed consumer" "${_consumer_build_relocated}" "${_prefix_relocated}")
_build_flux_blank("relocated" "${_prefix_relocated}")

# Compile the same standalone host used for visual checks, but exercise only its
# CPU Flux extraction/submission path here (no window, driver, or GPU required).
file(COPY "${CMAKE_CURRENT_LIST_DIR}/fixtures/flux_billboard_host" DESTINATION "${_work}")
set(_billboard_build "${_work}/flux-billboard-build")
_run_checked("Flux billboard host configure" "${CMAKE_COMMAND}"
    -S "${_work}/flux_billboard_host" -B "${_billboard_build}"
    "-DCMAKE_PREFIX_PATH=${_prefix_relocated}" "-DCMAKE_BUILD_TYPE=${SDK_CONFIG}"
    "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON")
_run_checked("Flux billboard host build" "${CMAKE_COMMAND}" --build "${_billboard_build}" --parallel 2)
set(_billboard_host "${_billboard_build}/runtime/FluxBillboardHost")
_require_path("${_billboard_host}")
foreach(_shader billboard.vert.spv billboard.frag.spv)
    _require_path("${_billboard_build}/runtime/shaders/${_shader}")
endforeach()
foreach(_texture glow spark smoke star atlas)
    _require_path("${_work}/flux_billboard_host/textures/${_texture}.png")
endforeach()
_run_checked("Flux billboard dry run (empty)" "${_billboard_host}" --dry-run --count 0)
_run_checked("Flux billboard dry run (translated and animated)" "${_billboard_host}"
    --dry-run --count 257 --translate --animate)
_run_checked("Flux billboard dry run (above renderer capacity)" "${_billboard_host}" --dry-run --count 8193)
_run_checked("Flux billboard dry run (single atlas material)" "${_billboard_host}"
    --dry-run --count 2 --materials atlas --frame 1)
_run_checked("Flux billboard dry run (mixed materials)" "${_billboard_host}"
    --dry-run --count 13 --materials mixed --frame 3 --animate)
_forbid_text_in_file("${_billboard_build}/compile_commands.json" "Flux billboard host")

# Exercise the generic serialized .vfx consumer against the relocated SDK.
file(COPY "${CMAKE_CURRENT_LIST_DIR}/fixtures/flux_asset_host" DESTINATION "${_work}")
set(_asset_build "${_work}/flux-asset-build")
_run_checked("Flux asset host configure" "${CMAKE_COMMAND}"
    -S "${_work}/flux_asset_host" -B "${_asset_build}"
    "-DCMAKE_PREFIX_PATH=${_prefix_relocated}" "-DCMAKE_BUILD_TYPE=${SDK_CONFIG}"
    "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON")
_run_checked("Flux asset host build" "${CMAKE_COMMAND}" --build "${_asset_build}" --parallel 2)
set(_asset_host "${_asset_build}/runtime/FluxAssetHost")
_require_path("${_asset_host}")
_require_path("${_asset_build}/runtime/project/project.crescendo")
foreach(_asset SoftGlow RisingEmbers SparkBurst MagicDust EnergyFountain)
    _require_path("${_work}/flux_asset_host/assets/vfx/${_asset}.vfx")
endforeach()
foreach(_texture glow spark smoke star atlas)
    _require_path("${_work}/flux_asset_host/assets/textures/${_texture}.png")
endforeach()
foreach(_asset SoftGlow RisingEmbers SparkBurst MagicDust EnergyFountain)
    _run_checked("Flux asset dry run (${_asset})" "${_asset_host}"
        -project "${_work}/flux_asset_host" --vfx "assets/vfx/${_asset}.vfx" --dry-run)
endforeach()
_run_checked("Flux asset dry run (atlas and exposed controls)" "${_asset_host}"
    -project "${_work}/flux_asset_host" --vfx assets/vfx/MagicDust.vfx --dry-run
    --atlas-frame sparkles=3 --atlas-frame rune_sprites=1
    --param density=2 --param seed=12345 --ticks 120 --animate)
_run_checked("Flux asset dry run (translated local and world)" "${_asset_host}"
    -project "${_work}/flux_asset_host" --vfx assets/vfx/RisingEmbers.vfx --dry-run --translate)
_forbid_text_in_file("${_asset_build}/compile_commands.json" "Flux asset host")

# Restage deleted outputs on a target-only build without forcing a relink.
_find_built_host("${_consumer_build_relocated}" _relocated_host)
get_filename_component(_relocated_runtime "${_relocated_host}" DIRECTORY)
file(REMOVE "${_relocated_runtime}/conf/engine_settings.toml" "${_relocated_runtime}/shaders/blade.frag.spv")
# The project helper must also notice edits to an included file on a target-only build.
set(_project_fragment "${_consumer_build_relocated}/project shaders/project.frag.spv")
file(SHA256 "${_project_fragment}" _original_fragment_hash)
file(WRITE "${_consumer_dir}/shaders/shared/color.glsl" "#define PROJECT_COLOR 0.75\n")
_run_checked("relocated installed consumer rebuild"
    "${CMAKE_COMMAND}" --build "${_consumer_build_relocated}" --parallel 2 --target InstalledExternalHost
)
_verify_consumer_outputs("rebuilt relocated consumer" "${_consumer_build_relocated}" "${_prefix_relocated}")
file(SHA256 "${_project_fragment}" _rebuilt_fragment_hash)
if (_original_fragment_hash STREQUAL _rebuilt_fragment_hash)
    _fail("An edit to a project shader include did not rebuild the installed consumer's shader")
endif()

file(READ "${_consumer_build_relocated}/compile_commands.json" _relocated_commands)
string(FIND "${_relocated_commands}" "${_prefix_orig}" _old_prefix_pos)
if (NOT _old_prefix_pos EQUAL -1)
    _fail("Relocated consumer still references the original SDK prefix")
endif()

message(STATUS "[installed-sdk-test] Installed SDK consumer validation passed (${SDK_CONFIG})")
file(REMOVE_RECURSE "${_work}")

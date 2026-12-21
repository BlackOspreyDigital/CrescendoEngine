#include "launcher/BuildOrchestrator.hpp"
#include "launcher/ProcessRunner.hpp"
#include "launcher/ProjectManifest.hpp"
#include "launcher/SdkDiscovery.hpp"

#include <crescendo/VirtualFileSystem.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef __linux__
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using namespace SpectraLauncher;

namespace {
int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << "\n";
    } else {
        std::cout << "PASS: " << message << "\n";
    }
}

void writeText(const fs::path& path, const std::string& text, bool executable = false) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
    file.close();
    if (executable) {
        std::error_code error;
        fs::permissions(path, fs::perms::owner_all | fs::perms::group_exec |
                              fs::perms::others_exec, fs::perm_options::replace, error);
    }
}

std::string readText(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream stream;
    stream << file.rdbuf();
    return stream.str();
}

bool waitForRunner(ProcessRunner& runner, ProcessTermination* termination, int timeoutMs = 5000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (runner.Poll(termination)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

bool waitForBuild(BuildOrchestrator& build, int timeoutMs = 5000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (build.IsRunning() && std::chrono::steady_clock::now() < deadline) {
        build.Update();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    build.Update();
    return !build.IsRunning();
}

void writeProject(const fs::path& root, const std::string& displayName) {
    writeText(root / "project.crescendo",
              "[Project]\nname = \"" + displayName + "\"\nstartup_scene = \"scenes/main.json\"\n");
    writeText(root / "scenes/main.json", "{\"SceneName\":\"Main\",\"Entities\":[]}\n");
    writeText(root / "CMakeLists.txt", "cmake_minimum_required(VERSION 3.24)\nproject(FakeProject CXX)\n");
}

void writeFakeSdk(const fs::path& root) {
    writeText(root / "lib/cmake/Crescendo/CrescendoConfig.cmake", "# fake config\n");
    writeText(root / "lib/cmake/Crescendo/CrescendoTargets.cmake", "# fake targets\n");
    for (const char* header : {"SpectraHost.hpp", "ProjectSession.hpp", "AssetLoader.hpp", "IRenderer.hpp"}) {
        writeText(root / "include/crescendo" / header, "// fake header\n");
    }
    writeText(root / "share/crescendo/shaders/fake.spv", "spv");
    writeText(root / "share/crescendo/conf/engine_settings.toml", "");
    fs::create_directories(root / "share/crescendo/templates");
    writeText(root / "bin/Spectra", "#!/bin/sh\nexit 0\n", true);
    writeText(root / "bin/shaders/fake.spv", "spv");
    writeText(root / "bin/conf/engine_settings.toml", "");
    for (const char* configuration : {"Debug", "Release"}) {
        for (const char* library : {"libCrescendoCore.a", "libCrescendoImGui.a", "libCrescendoSpectraHost.a",
                                    "libJolt.a", "libenet.a", "libozz_animation.a", "libozz_base.a"}) {
            writeText(root / "lib/crescendo" / configuration / library, "archive");
        }
    }
}

void writeFakeCmake(const fs::path& path) {
    writeText(path,
R"(#!/bin/sh
if [ "${1:-}" = "--build" ]; then
    build_dir="$2"
    shift 2
    config="Debug"
    clean_first=0
    while [ "$#" -gt 0 ]; do
        if [ "$1" = "--config" ]; then
            shift
            config="$1"
        elif [ "$1" = "--clean-first" ]; then
            clean_first=1
        fi
        shift
    done
    if [ "$clean_first" -eq 1 ]; then
        echo "fake clean-first for $config"
    fi
    root=$(cd "$build_dir/../.." && pwd)
    echo "fake build stdout for $config"
    echo "fake build stderr for $config" >&2
    if [ -f "$root/.fail_build" ]; then
        echo "fake compile failure" >&2
        exit 2
    fi
    if [ "$config" = "Debug" ] && [ -f "$root/.cancel_build" ]; then
        trap 'echo "cancel trap"; exit 143' TERM INT
        i=0
        while [ "$i" -lt 100 ]; do
            sleep 0.1
            i=$((i + 1))
        done
        exit 0
    fi
    mkdir -p "$build_dir/runtime"
    printf '#!/bin/sh\nexit 0\n' > "$build_dir/runtime/FakeHost"
    chmod +x "$build_dir/runtime/FakeHost"
    exit 0
fi
source_dir=""
build_dir=""
config="Debug"
while [ "$#" -gt 0 ]; do
    case "$1" in
        -S) shift; source_dir="$1" ;;
        -B) shift; build_dir="$1" ;;
        -DCMAKE_BUILD_TYPE=*) config="${1#-DCMAKE_BUILD_TYPE=}" ;;
        --fresh) echo "fake fresh configure" ;;
    esac
    shift
done
echo "fake configure stdout for $config"
echo "fake configure stderr for $config" >&2
mkdir -p "$build_dir"
if [ -f "$source_dir/.fail_before_cache" ]; then
    mkdir -p "$build_dir/CMakeFiles"
    exit 1
fi
printf 'CMAKE_HOME_DIRECTORY:INTERNAL=%s\n' "$source_dir" > "$build_dir/CMakeCache.txt"
if [ -f "$source_dir/.fail_configure" ]; then
    echo "fake configure failure" >&2
    exit 1
fi
if [ ! -f "$source_dir/.skip_metadata" ]; then
    printf 'schema_version = 1\nproject_identifier = "FakeProject"\nconfiguration = "%s"\nexecutable = "%s"\n' \
        "$config" "$build_dir/runtime/FakeHost" > "$build_dir/crescendo-project-metadata-$config.toml"
fi
exit 0
)",
              true);
}

void testProcessRunner(const fs::path& tempRoot) {
    {
        ProcessRunner runner;
        ProcessLaunchOptions options;
        options.executable = "/usr/bin/env";
        options.workingDirectory = tempRoot;
        options.inheritEnvironment = false;
        options.environment = {{"LAUNCHER_TEST_ENV", "hello world"}};
        options.captureOutput = true;
        const ProcessLaunchResult launch = runner.Launch(options);
        ProcessTermination termination;
        const bool ended = launch.launched && waitForRunner(runner, &termination);
        std::string stdoutText;
        std::string stderrText;
        runner.ReadOutput(stdoutText, stderrText);
        expect(launch.launched && ended && termination.exitCode == 0 &&
                   stdoutText.find("LAUNCHER_TEST_ENV=hello world") != std::string::npos,
               "process runner applies explicit environment and captures stdout");
    }

    {
        ProcessRunner runner;
        ProcessLaunchOptions options;
        options.executable = "/bin/pwd";
        options.workingDirectory = tempRoot;
        options.captureOutput = true;
        const ProcessLaunchResult launch = runner.Launch(options);
        ProcessTermination termination;
        const bool ended = launch.launched && waitForRunner(runner, &termination);
        std::string stdoutText;
        std::string stderrText;
        runner.ReadOutput(stdoutText, stderrText);
        const std::string canonicalTemp = VirtualFileSystem::CanonicalizePath(tempRoot.string());
        expect(launch.launched && ended && termination.exitCode == 0 &&
                   stdoutText.find(canonicalTemp) != std::string::npos,
               "process runner applies explicit working directory");
    }

    {
        ProcessRunner runner;
        ProcessLaunchOptions options;
        options.executable = "/bin/ls";
        options.arguments = {"/definitely/not/a/real/launcher/path"};
        options.captureOutput = true;
        const ProcessLaunchResult launch = runner.Launch(options);
        ProcessTermination termination;
        const bool ended = launch.launched && waitForRunner(runner, &termination);
        std::string stdoutText;
        std::string stderrText;
        runner.ReadOutput(stdoutText, stderrText);
        expect(launch.launched && ended && termination.exitCode != 0 &&
                   !stderrText.empty() && stdoutText.empty(),
               "process runner captures stderr and nonzero exit status");
    }

    {
        ProcessRunner runner;
        ProcessLaunchOptions options;
        options.executable = "/bin/sleep";
        options.arguments = {"0.2"};
        options.captureOutput = true;
        const ProcessLaunchResult launch = runner.Launch(options);
        const auto before = std::chrono::steady_clock::now();
        ProcessTermination termination;
        const bool polledImmediately = runner.Poll(&termination);
        const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
        const bool ended = launch.launched && waitForRunner(runner, &termination);
        expect(launch.launched && !polledImmediately && elapsed < 0.1 && ended && termination.exitCode == 0,
               "process runner polling is asynchronous and reaps cleanly");
    }

    {
        ProcessRunner runner;
        ProcessLaunchOptions options;
        options.executable = "/bin/sleep";
        options.arguments = {"30"};
        options.captureOutput = true;
        const ProcessLaunchResult launch = runner.Launch(options);
        ProcessTermination termination;
        bool ended = false;
        if (launch.launched) {
            runner.RequestCancel();
            ended = waitForRunner(runner, &termination, 5000);
        }
        expect(launch.launched && ended && runner.IsRunning() == false &&
                   (termination.signaled || termination.exitCode != 0),
               "process runner cancels only the owned process");
    }

    {
        ProcessRunner runner;
        ProcessLaunchOptions options;
        options.executable = "/bin/true";
        options.environment = {{"BAD=NAME", "value"}};
        expect(!runner.Launch(options).launched, "process runner rejects invalid environment names");
    }
    {
        ProcessRunner runner;
        ProcessLaunchOptions options;
        options.executable = "/bin/true";
        options.workingDirectory = tempRoot / "relative-working-directory";
        expect(!runner.Launch(options).launched, "process runner rejects relative working directories");
    }
    {
        ProcessRunner runner;
        ProcessLaunchOptions options;
        options.executable = tempRoot / "missing-process";
        const ProcessLaunchResult result = runner.Launch(options);
        expect(!result.launched && !result.error.empty(), "process runner reports launch failure");
    }
}

void testSdkDiscoveryAndSettings(const fs::path& tempRoot, const fs::path& configHome) {
    const fs::path fakeSdk = tempRoot / "Fake SDK With Spaces";
    writeFakeSdk(fakeSdk);
    const SdkInfo sdk = ValidateInstalledSdk(fakeSdk.string());
    expect(sdk.valid && sdk.HasConfiguration("Debug") && sdk.HasConfiguration("Release") &&
               !sdk.cmakePackagePath.empty(),
           "installed SDK validation accepts complete Debug/Release layout");

    const fs::path incompleteSdk = tempRoot / "Incomplete SDK";
    fs::create_directories(incompleteSdk);
    const SdkInfo incomplete = ValidateInstalledSdk(incompleteSdk.string());
    expect(!incomplete.valid && incomplete.error.find("CMake package") != std::string::npos,
           "installed SDK validation reports missing CMake package");

    LauncherSettings settings;
    settings.sdkPrefix = sdk.prefix;
    settings.buildConfiguration = "Release";
    std::string error;
    expect(settings.Save(&error), "launcher settings save to user://");
    LauncherSettings loaded;
    expect(loaded.Load(&error) && loaded.sdkPrefix == sdk.prefix &&
               loaded.buildConfiguration == "Release",
           "launcher settings persist previous SDK and configuration");

    const auto settingsFile = VirtualFileSystem::Get().Resolve(
        LauncherSettings::fileUri, VirtualFileSystem::Access::Write, true);
    writeText(fs::path(settingsFile.physicalPath), "schema_version = [\n");
    LauncherSettings malformed;
    expect(!malformed.Load(&error) && !error.empty(),
           "malformed launcher settings fail gracefully");

    LauncherSettings emptySettings;
    const SdkInfo explicitSdk = DiscoverInstalledSdk(sdk.prefix, {}, emptySettings);
    expect(explicitSdk.valid && explicitSdk.source == SdkSource::Explicit,
           "SDK discovery uses explicit installed location");
    const SdkInfo badExplicit = DiscoverInstalledSdk(incompleteSdk.string(), fakeSdk.string(), settings);
    expect(!badExplicit.valid && badExplicit.source == SdkSource::Explicit,
           "invalid explicit SDK does not silently fall back");
    const SdkInfo configuredSdk = DiscoverInstalledSdk({}, {}, settings);
    expect(configuredSdk.valid && configuredSdk.source == SdkSource::Configured,
           "SDK discovery uses previously configured location");
    LauncherSettings staleSettings;
    staleSettings.sdkPrefix = incompleteSdk.string();
    const SdkInfo relativeSdk = DiscoverInstalledSdk({}, fakeSdk.string(), staleSettings);
    expect(relativeSdk.valid && relativeSdk.source == SdkSource::LauncherRelative,
           "SDK discovery falls back to launcher-relative installed SDK");
    const SdkInfo noneSdk = DiscoverInstalledSdk({}, incompleteSdk.string(), staleSettings);
    expect(!noneSdk.valid && noneSdk.source == SdkSource::None && !noneSdk.error.empty(),
           "SDK discovery reports actionable missing SDK failure");

    writeText(configHome / "placeholder.txt", "config");
}

void testBuildOrchestrator(const fs::path& tempRoot, const fs::path& fakeCmake, const fs::path& fakeSdk) {
    const SdkInfo sdk = ValidateInstalledSdk(fakeSdk.string());
    const fs::path projectRoot = tempRoot / "Build Project & $Meta;Chars";
    writeProject(projectRoot, "Build Project & $Meta;Chars");

    BuildOrchestrator build;
    std::string error;
    const bool started = build.Start(projectRoot.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error);
    const bool finished = started && waitForBuild(build, 8000);
    const fs::path debugExe = build.ExecutablePath().empty() ? fs::path{} : fs::path(build.ExecutablePath());
    const std::string buildOutput = build.Output();
    expect(started && finished && build.IsSucceeded() && fs::is_regular_file(debugExe),
           "build orchestrator configures and builds Debug project");
    expect(buildOutput.find("fake configure stdout for Debug") != std::string::npos &&
               buildOutput.find("fake configure stderr for Debug") != std::string::npos &&
               buildOutput.find("fake build stdout for Debug") != std::string::npos &&
               buildOutput.find("fake build stderr for Debug") != std::string::npos,
           "build orchestrator captures configure and build stdout/stderr");
    expect(fs::is_regular_file(projectRoot / "build/Debug/CMakeCache.txt"),
           "build orchestrator uses project-owned configuration build directory");

    const ProjectInspection inspection = InspectProject(projectRoot.string());
    std::string resolvedExe;
    expect(BuildOrchestrator::ResolveLaunchExecutable(inspection, BuildConfiguration::Debug, &resolvedExe, &error) &&
               resolvedExe == build.ExecutablePath(),
           "build orchestrator resolves Debug executable from CMake metadata");
    expect(!BuildOrchestrator::ResolveLaunchExecutable(inspection, BuildConfiguration::Release, &resolvedExe, &error),
           "launch metadata is configuration-specific and missing before Release build");

    const bool repeatedStart = build.Start(projectRoot.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error);
    const bool repeatedFinished = repeatedStart && waitForBuild(build, 8000);
    expect(repeatedStart && repeatedFinished && build.IsSucceeded() &&
               fs::is_regular_file(projectRoot / "build/Debug/CMakeCache.txt"),
           "build orchestrator reuses valid build directory for repeated build");

    const bool releaseStart = build.Start(projectRoot.string(), sdk, BuildConfiguration::Release, fakeCmake, &error);
    const bool releaseFinished = releaseStart && waitForBuild(build, 8000);
    const fs::path releaseExe = build.ExecutablePath().empty() ? fs::path{} : fs::path(build.ExecutablePath());
    expect(releaseStart && releaseFinished && build.IsSucceeded() &&
               fs::is_regular_file(releaseExe) && releaseExe != debugExe &&
               fs::is_regular_file(projectRoot / "build/Debug/CMakeCache.txt"),
           "build orchestrator preserves Debug and Release build outputs independently");

    expect(!build.Start(projectRoot.string(), sdk, BuildConfiguration::Debug, tempRoot / "missing-cmake", &error) &&
               build.IsFailed() && build.Configuration() == BuildConfiguration::Debug && build.Output().empty() &&
               build.ExecutablePath().empty() && !error.empty() && build.StatusMessage() == error &&
               BuildOrchestrator::ResolveLaunchExecutable(inspection, BuildConfiguration::Debug, &resolvedExe, &error),
           "preflight reports the new failed attempt without invalidating an untouched previous build");

    writeText(projectRoot / ".fail_configure", "fail");
    const bool configureFailStart = build.Start(projectRoot.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error);
    const bool configureFailFinished = configureFailStart && waitForBuild(build, 8000);
    expect(configureFailStart && configureFailFinished && build.IsFailed() &&
               build.ExecutablePath().empty() &&
               build.Output().find("fake configure failure") != std::string::npos,
           "build orchestrator reports configure failure and clears stale executable");
    resolvedExe = debugExe.string();
    expect(!BuildOrchestrator::ResolveLaunchExecutable(inspection, BuildConfiguration::Debug, &resolvedExe, &error) &&
               resolvedExe.empty() &&
               BuildOrchestrator::ResolveLaunchExecutable(inspection, BuildConfiguration::Release, &resolvedExe, &error),
           "configure failure invalidates only the attempted configuration's persisted launch readiness");
    fs::remove(projectRoot / ".fail_configure");

    writeText(projectRoot / ".fail_build", "fail");
    const bool buildFailStart = build.Start(projectRoot.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error);
    const bool buildFailFinished = buildFailStart && waitForBuild(build, 8000);
    expect(buildFailStart && buildFailFinished && build.IsFailed() &&
               build.ExecutablePath().empty() &&
               build.Output().find("fake compile failure") != std::string::npos,
           "build orchestrator reports compilation failure and does not expose old executable");
    expect(fs::exists(debugExe) &&
               !BuildOrchestrator::ResolveLaunchExecutable(inspection, BuildConfiguration::Debug, &resolvedExe, &error),
           "old executable and newly generated metadata are not launch-ready after compilation fails");
    fs::remove(projectRoot / ".fail_build");

    writeText(projectRoot / ".skip_metadata", "skip");
    const bool metadataFailStart = build.Start(projectRoot.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error);
    const bool metadataFailFinished = metadataFailStart && waitForBuild(build, 8000);
    expect(metadataFailStart && metadataFailFinished && build.IsFailed() &&
               build.StatusMessage().find("launch metadata") != std::string::npos &&
               build.Output().find("fake build stdout") == std::string::npos &&
               !BuildOrchestrator::ResolveLaunchExecutable(inspection, BuildConfiguration::Debug, &resolvedExe, &error),
           "configure that stops generating metadata cannot reuse the previous file or proceed to build");
    fs::remove(projectRoot / ".skip_metadata");

    const fs::path cancelProject = tempRoot / "Cancel Project";
    writeProject(cancelProject, "Cancel Project");
    const ProjectInspection cancelInspection = InspectProject(cancelProject.string());
    BuildOrchestrator cancelBuild;
    expect(cancelBuild.Start(cancelProject.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error) &&
               waitForBuild(cancelBuild) && cancelBuild.IsSucceeded(),
           "establishes a ready executable before attempting a cancelled rebuild");
    const fs::path previousCancelExe(cancelBuild.ExecutablePath());
    writeText(cancelProject / ".cancel_build", "cancel");
    const bool cancelStart = cancelBuild.Start(cancelProject.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error);
    bool reachedBuilding = false;
    const auto buildingDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (cancelBuild.IsRunning() && std::chrono::steady_clock::now() < buildingDeadline) {
        cancelBuild.Update();
        if (cancelBuild.Phase() == BuildPhase::Building) {
            reachedBuilding = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    BuildOrchestrator competingBuild;
    expect(reachedBuilding &&
               !competingBuild.Start(cancelProject.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error) &&
               error.find("already running") != std::string::npos &&
               !BuildOrchestrator::ResolveLaunchExecutable(cancelInspection, BuildConfiguration::Debug,
                                                           &resolvedExe, &error),
           "a concurrent instance cannot configure or resolve launch for the locked configuration");
    expect(reachedBuilding &&
               competingBuild.Start(cancelProject.string(), sdk, BuildConfiguration::Release, fakeCmake, &error) &&
               waitForBuild(competingBuild) && competingBuild.IsSucceeded(),
           "the other configuration remains independently buildable while Debug is locked");
    const auto cancelBegin = std::chrono::steady_clock::now();
    cancelBuild.Cancel();
    const bool cancelled = waitForBuild(cancelBuild, 5000);
    const double cancelSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - cancelBegin).count();
    expect(cancelStart && reachedBuilding && cancelled && cancelBuild.IsCancelled() && cancelSeconds < 4.0,
           "build orchestrator cancels owned configure/build process cleanly");
    expect(fs::exists(previousCancelExe) &&
               !BuildOrchestrator::ResolveLaunchExecutable(cancelInspection, BuildConfiguration::Debug,
                                                           &resolvedExe, &error),
           "cancelled rebuild cannot resolve a previous executable after the build lock is released");
    fs::remove(cancelProject / ".cancel_build");
    const bool recoveryStart = cancelBuild.Start(cancelProject.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error);
    const bool recoveryFinished = recoveryStart && waitForBuild(cancelBuild, 8000);
    expect(recoveryStart && recoveryFinished && cancelBuild.IsSucceeded() &&
               cancelBuild.Output().find("fake fresh configure") != std::string::npos &&
               cancelBuild.Output().find("fake clean-first for Debug") != std::string::npos &&
               !fs::exists(cancelProject / "build/Debug/.crescendo-build-interrupted"),
           "build after cancellation uses clean-first and clears interruption marker");

    const fs::path partialProject = tempRoot / "Incomplete Configure Project";
    writeProject(partialProject, "Incomplete Configure Project");
    writeText(partialProject / ".fail_before_cache", "fail");
    {
        BuildOrchestrator firstAttempt;
        expect(firstAttempt.Start(partialProject.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error) &&
                   waitForBuild(firstAttempt) && firstAttempt.IsFailed() &&
                   fs::is_directory(partialProject / "build/Debug/CMakeFiles") &&
                   !fs::exists(partialProject / "build/Debug/CMakeCache.txt"),
               "failed initial configure leaves a launcher-owned partial build directory");
    }
    fs::remove(partialProject / ".fail_before_cache");
    BuildOrchestrator nextAttempt;
    expect(nextAttempt.Start(partialProject.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error) &&
               waitForBuild(nextAttempt) && nextAttempt.IsSucceeded() &&
               nextAttempt.Output().find("fake fresh configure") != std::string::npos,
           "a new launcher instance recovers its incomplete configure before building");

    const fs::path shutdownProject = tempRoot / "Shutdown Project";
    writeProject(shutdownProject, "Shutdown Project");
    writeText(shutdownProject / ".cancel_build", "cancel");
    {
        BuildOrchestrator shutdownBuild;
        const bool shutdownStart = shutdownBuild.Start(shutdownProject.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error);
        const auto shutdownDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (shutdownBuild.IsRunning() && shutdownBuild.Phase() != BuildPhase::Building &&
               std::chrono::steady_clock::now() < shutdownDeadline) {
            shutdownBuild.Update();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        const bool sawBuilding = shutdownBuild.Phase() == BuildPhase::Building;
        shutdownBuild.Shutdown();
        expect(shutdownStart && sawBuilding && !shutdownBuild.IsRunning() &&
                   shutdownBuild.IsCancelled(),
               "build orchestrator cancels active build during launcher shutdown");
    }

    const fs::path staleProject = tempRoot / "Stale Build Project";
    writeProject(staleProject, "Stale Build Project");
    writeText(staleProject / "build/Debug/CMakeCache.txt",
              "CMAKE_HOME_DIRECTORY:INTERNAL=/some/other/source/tree\n");
    writeText(staleProject / "build/Debug/sentinel.txt", "keep me\n");
    BuildOrchestrator staleBuild;
    expect(!staleBuild.Start(staleProject.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error) &&
               error.find("stale") != std::string::npos &&
               readText(staleProject / "build/Debug/sentinel.txt") == "keep me\n",
           "build orchestrator rejects stale build metadata without deleting files");

    const fs::path nonEmptyProject = tempRoot / "Non Empty Build Project";
    writeProject(nonEmptyProject, "Non Empty Build Project");
    writeText(nonEmptyProject / "build/Debug/stale.txt", "keep me\n");
    BuildOrchestrator nonEmptyBuild;
    expect(!nonEmptyBuild.Start(nonEmptyProject.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error) &&
               error.find("non-empty") != std::string::npos &&
               readText(nonEmptyProject / "build/Debug/stale.txt") == "keep me\n",
           "build orchestrator rejects non-empty build directory without CMake cache");

    const fs::path markerProject = tempRoot / "Unsafe Marker Project";
    writeProject(markerProject, "Unsafe Marker Project");
    const auto marker = markerProject / "build/Debug/.crescendo-build-interrupted";
    writeText(marker.parent_path() / "CMakeCache.txt",
              "CMAKE_HOME_DIRECTORY:INTERNAL=" + markerProject.string() + "\n");
    const auto unrelated = tempRoot / "unrelated.txt";
    writeText(unrelated, "leave unchanged");
    fs::create_symlink(unrelated, marker);
    BuildOrchestrator markerBuild;
    expect(!markerBuild.Start(markerProject.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error) &&
               fs::is_symlink(marker) && readText(unrelated) == "leave unchanged",
           "build orchestration refuses unsafe interruption markers without altering unrelated files");

    const fs::path missingCmakeProject = tempRoot / "Missing CMake Project";
    writeProject(missingCmakeProject, "Missing CMake Project");
    BuildOrchestrator missingCmakeBuild;
    expect(!missingCmakeBuild.Start(missingCmakeProject.string(), sdk, BuildConfiguration::Debug,
                                    tempRoot / "missing-cmake", &error) &&
               error.find("CMake executable") != std::string::npos,
           "build orchestrator reports missing CMake executable");

    const fs::path noCmakeListsProject = tempRoot / "No CMakeLists Project";
    writeText(noCmakeListsProject / "project.crescendo",
              "[Project]\nname = \"No CMakeLists\"\nstartup_scene = \"scenes/main.json\"\n");
    writeText(noCmakeListsProject / "scenes/main.json", "{\"SceneName\":\"Main\",\"Entities\":[]}\n");
    BuildOrchestrator noCmakeListsBuild;
    expect(!noCmakeListsBuild.Start(noCmakeListsProject.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error) &&
               error.find("CMakeLists.txt") != std::string::npos,
           "build orchestrator requires project CMakeLists.txt");

    const fs::path invalidManifestProject = tempRoot / "Invalid Manifest Project";
    fs::create_directories(invalidManifestProject);
    BuildOrchestrator invalidManifestBuild;
    expect(!invalidManifestBuild.Start(invalidManifestProject.string(), sdk, BuildConfiguration::Debug, fakeCmake, &error),
           "build orchestrator validates project manifest before building");

    const fs::path metadataProject = tempRoot / "Bad Metadata Project";
    writeProject(metadataProject, "Bad Metadata Project");
    writeText(metadataProject / "build/Debug/crescendo-project-metadata-Debug.toml",
              "schema_version = 1\nproject_identifier = \"Bad\"\nconfiguration = \"Debug\"\nexecutable = \"/bin/true\"\n");
    std::string outsideExe;
    expect(!BuildOrchestrator::ReadBuildMetadata(metadataProject, BuildConfiguration::Debug, &outsideExe, &error) &&
               error.find("outside") != std::string::npos,
           "launch metadata rejects executable outside project build directory");

    const SdkInfo invalidSdk;
    BuildOrchestrator invalidSdkBuild;
    expect(!invalidSdkBuild.Start(projectRoot.string(), invalidSdk, BuildConfiguration::Debug, fakeCmake, &error) &&
               error.find("SDK") != std::string::npos,
           "build orchestrator rejects invalid installed SDK");

    const char* oldPath = std::getenv("PATH");
    const std::string savedPath = oldPath ? oldPath : "";
    setenv("PATH", "/nonexistent-launcher-test-path", 1);
    fs::path foundCmake;
    std::string pathError;
    const bool found = BuildOrchestrator::FindCmakeExecutable(&foundCmake, &pathError);
    if (oldPath) setenv("PATH", savedPath.c_str(), 1);
    expect(!found && !pathError.empty(), "CMake discovery reports missing CMake on PATH");
}

void testIncrementalCmakeBuild(const fs::path& tempRoot, const fs::path& fakeSdk) {
    const fs::path project = tempRoot / "Incremental Project With Spaces";
    writeProject(project, "Incremental Project With Spaces");
    writeText(project / "CMakeLists.txt", R"(cmake_minimum_required(VERSION 3.24)
project(Incremental CXX)
add_library(dependency STATIC dependency.cpp)
set_target_properties(dependency PROPERTIES OUTPUT_NAME "Dependency With Spaces")
add_executable(host main.cpp)
set_target_properties(host PROPERTIES OUTPUT_NAME "Host With Spaces")
target_link_libraries(host PRIVATE dependency)
add_custom_command(TARGET host POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_BINARY_DIR}/host-linked")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/crescendo-project-metadata-$<CONFIG>.toml"
    CONTENT [=[schema_version = 1
project_identifier = "Incremental"
configuration = "$<CONFIG>"
executable = "$<TARGET_FILE:host>"
]=])
)");
    writeText(project / "dependency.cpp", "int value() { return 0; }\n");
    writeText(project / "main.cpp", "int value(); int main() { return value(); }\n");

    BuildOrchestrator build;
    const SdkInfo sdk = ValidateInstalledSdk(fakeSdk.string());
    const bool first = build.Start(project.string(), sdk, BuildConfiguration::Debug) &&
                       waitForBuild(build, 15000) && build.IsSucceeded();
    expect(first, "real CMake builds and links an executable and static library in paths with spaces");
    if (!first) {
        std::cerr << build.StatusMessage() << "\n" << build.Output() << "\n";
        return;
    }
    const auto linkMarker = BuildOrchestrator::BuildDirectory(project, BuildConfiguration::Debug) / "host-linked";
    fs::last_write_time(linkMarker, fs::file_time_type::clock::now() - std::chrono::hours(1));
    const auto before = fs::last_write_time(linkMarker);
    const bool second = build.Start(project.string(), sdk, BuildConfiguration::Debug) &&
                        waitForBuild(build, 15000) && build.IsSucceeded();
    expect(second && fs::last_write_time(linkMarker) == before,
           "real CMake incrementally reuses the linked executable for an unchanged path with spaces");
    if (!second) std::cerr << build.StatusMessage() << "\n" << build.Output() << "\n";
}

#ifdef __linux__
constexpr auto crashTimeout = std::chrono::seconds(10);
constexpr char crashToolName[] = ".crash-cmake-stand-in";
constexpr char crashReady[] = ".crash-ready";
constexpr char crashReleaseTool[] = ".crash-release-tool";
constexpr char crashReleaseWriter[] = ".crash-release-writer";
constexpr char crashTrace[] = "build/Debug/crash-writes.txt";
int crashAssertions = 0;
int crashFailures = 0;

void expectCrash(bool condition, const std::string& message) {
    ++crashAssertions;
    if (!condition) {
        ++crashFailures;
        ++failures;
    }
    (condition ? std::cout : std::cerr) << (condition ? "PASS [crash]: " : "FAIL [crash]: ") << message << "\n";
}

struct CrashFd {
    explicit CrashFd(int descriptor) : fd(descriptor) {}
    ~CrashFd() { if (fd >= 0) close(fd); }
    CrashFd(const CrashFd&) = delete;
    CrashFd& operator=(const CrashFd&) = delete;

    const int fd;
};

int openCrashFifo(const fs::path& path) {
    if (mkfifo(path.c_str(), 0600) < 0) return -1;
    // The parent keeps both ends open; children open their own ends after exec
    // or descriptor disposal. Closing this keeper also unblocks failure cleanup.
    return open(path.c_str(), O_RDWR | O_CLOEXEC | O_NONBLOCK);
}

bool waitCrashEvent(int fd) {
    if (fd < 0) return false;
    const auto deadline = std::chrono::steady_clock::now() + crashTimeout;
    pollfd event{fd, POLLIN, 0};
    for (;;) {
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (remaining.count() <= 0) return false;
        const int result = poll(&event, 1, static_cast<int>(remaining.count()));
        if (result >= 0 || errno != EINTR) return result > 0 && (event.revents & POLLIN);
    }
}

bool readCrashMessage(int fd, void* message, size_t size) {
    if (!waitCrashEvent(fd)) return false;
    ssize_t count;
    do {
        count = read(fd, message, size);
    } while (count < 0 && errno == EINTR);
    return count == static_cast<ssize_t>(size);
}

bool writeCrashMessage(int fd, const void* message, size_t size) {
    ssize_t count;
    do {
        count = write(fd, message, size);
    } while (count < 0 && errno == EINTR);
    return count == static_cast<ssize_t>(size);
}

bool appendCrashTrace(const char* message) {
    std::ofstream file(crashTrace, std::ios::app);
    file << message << '\n';
    file.close();
    return file.good();
}

bool discardCrashWriterFds() {
    DIR* directory = opendir("/proc/self/fd");
    if (!directory) return false;
    const int listing = dirfd(directory);
    for (;;) {
        errno = 0;
        const dirent* entry = readdir(directory);
        if (!entry) break;
        char* end = nullptr;
        const long fd = std::strtol(entry->d_name, &end, 10);
        if (end != entry->d_name && *end == '\0' && fd != listing) close(static_cast<int>(fd));
    }
    const bool complete = errno == 0;
    closedir(directory);
    return complete;
}

struct CrashProcessIds {
    pid_t tool;
    pid_t writer;
};

int runCrashCmakeStandIn() {
    const pid_t tool = getpid();
    const CrashFd toolRelease(open(crashReleaseTool, O_RDONLY | O_CLOEXEC | O_NONBLOCK));
    if (toolRelease.fd < 0) return 1;
    const pid_t child = fork();
    if (child < 0) return 1;
    char release = 0;
    if (child > 0) return readCrashMessage(toolRelease.fd, &release, sizeof(release)) ? 0 : 1;

    // Escape the original process group and drop even stdio. Only the process
    // tree, not the process group or an inherited descriptor, ties us to CMake.
    if (setsid() < 0 || !discardCrashWriterFds()) _exit(1);
    const CrashFd writerRelease(open(crashReleaseWriter, O_RDONLY | O_CLOEXEC | O_NONBLOCK));
    const CrashProcessIds ids{tool, getpid()};
    {
        const CrashFd ready(open(crashReady, O_WRONLY | O_CLOEXEC | O_NONBLOCK));
        if (writerRelease.fd < 0 || ready.fd < 0 || !appendCrashTrace("writer entered") ||
            !writeCrashMessage(ready.fd, &ids, sizeof(ids))) _exit(1);
    }
    _exit(readCrashMessage(writerRelease.fd, &release, sizeof(release)) &&
                  appendCrashTrace("writer finished") ? 0 : 1);
}

struct CrashLauncher {
    pid_t pid;

    ~CrashLauncher() { killAndReap(); }

    bool killAndReap() {
        if (pid <= 0 || kill(pid, SIGKILL) < 0) return false;
        int status = 0;
        pid_t result;
        do {
            result = waitpid(pid, &status, 0);
        } while (result < 0 && errno == EINTR);
        pid = -1;
        return result > 0 && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL;
    }
};

void testLauncherCrash(const fs::path& project, const fs::path& fakeCmake, const SdkInfo& sdk,
                       const char* phase) {
    constexpr auto debug = BuildConfiguration::Debug;
    constexpr auto release = BuildConfiguration::Release;
    const std::string label = std::string("SIGKILL during ") + phase + ": ";
    auto check = [&](bool condition, const char* message) {
        expectCrash(condition, label + message);
        return condition;
    };
    writeProject(project, "Crash Project");
    const auto inspection = InspectProject(project.string());
    const auto debugDir = BuildOrchestrator::BuildDirectory(project, debug);
    const auto releaseDir = BuildOrchestrator::BuildDirectory(project, release);
    BuildOrchestrator contender;
    auto build = [&](BuildConfiguration configuration, const fs::path& cmake) {
        return contender.Start(project.string(), sdk, configuration, cmake) &&
               waitForBuild(contender) && contender.IsSucceeded();
    };
    std::string oldDebug;
    std::string oldRelease;
    if (!check(build(debug, fakeCmake) &&
                   BuildOrchestrator::ResolveLaunchExecutable(inspection, debug, &oldDebug) &&
                   build(release, fakeCmake) &&
                   BuildOrchestrator::ResolveLaunchExecutable(inspection, release, &oldRelease),
               "seeds launch-ready Debug and Release artifacts")) return;

    writeText(project / "project-notes.txt", "source tree\n");
    writeText(debugDir / "user.txt", "Debug contents\n");
    writeText(releaseDir / "user.txt", "Release contents\n");
    writeText(project / ".crash-phase", phase);
    fs::create_symlink(fs::read_symlink("/proc/self/exe"), project / crashToolName);
    fs::create_symlink(fakeCmake, project / ".crash-normal-cmake");
    const fs::path cmake = project / "crash cmake";
    writeText(cmake, R"sh(#!/bin/sh
if [ "$1" = "--build" ]; then
    stage=build
    build_dir="$2"
else
    stage=configure
    previous=
    for argument; do
        if [ "$previous" = "-B" ]; then
            build_dir="$argument"
            break
        fi
        previous="$argument"
    done
fi
if [ "${build_dir##*/}" = Debug ]; then
    printf '%s\n' "$stage" >> "$build_dir/crash-writes.txt"
    if [ -f .crash-phase ] && [ "$(cat .crash-phase)" = "$stage" ]; then
        exec ./.crash-cmake-stand-in
    fi
fi
exec ./.crash-normal-cmake "$@"
)sh", true);

    const CrashFd ready(openCrashFifo(project / crashReady));
    const CrashFd toolRelease(openCrashFifo(project / crashReleaseTool));
    const CrashFd writerRelease(openCrashFifo(project / crashReleaseWriter));
    if (ready.fd < 0 || toolRelease.fd < 0 || writerRelease.fd < 0) {
        ++failures;
        std::cerr << label << "could not open crash fixture FIFOs\n";
        return;
    }

    // Fork only after the preliminary builds have been fully reaped. The
    // launcher under test is not the test process and cannot run destructors
    // or call Shutdown in response to SIGKILL.
    CrashLauncher launcher{fork()};
    if (launcher.pid == 0) {
        close(ready.fd);
        close(toolRelease.fd);
        close(writerRelease.fd);
        BuildOrchestrator owner;
        if (!owner.Start(project.string(), sdk, debug, cmake)) _exit(1);
        const bool finished = waitForBuild(owner, 30000) && owner.IsSucceeded();
        owner.Shutdown();
        _exit(finished ? 0 : 1);
    }

    CrashProcessIds ids{};
    if (!check(launcher.pid > 0 && readCrashMessage(ready.fd, &ids, sizeof(ids)),
               "owned launcher starts the requested CMake stage and an independent writer")) return;
    // Both peers are blocked on release at this point. Pin each identity so
    // exit observations never probe a reused PID or an unrelated process.
    const CrashFd tool(static_cast<int>(syscall(SYS_pidfd_open, ids.tool, 0)));
    const CrashFd writer(static_cast<int>(syscall(SYS_pidfd_open, ids.writer, 0)));
    if (tool.fd < 0 || writer.fd < 0) {
        ++failures;
        std::cerr << label << "could not open pidfds for crash fixture children\n";
        return;
    }
    fs::remove(project / ".crash-phase");

    std::string error;
    std::string executable;
    auto contenderBlocked = [&] {
        if (contender.Start(project.string(), sdk, debug, cmake, &error)) {
            waitForBuild(contender); // Let an unexpected writer reach the trace before checking it.
            return false;
        }
        return error.find("already running") != std::string::npos;
    };
    auto launchBlocked = [&] {
        executable = oldDebug;
        return !BuildOrchestrator::ResolveLaunchExecutable(inspection, debug, &executable, &error) &&
               executable.empty() && error.find("already running") != std::string::npos;
    };
    const bool initiallyBlocked = contenderBlocked();
    check(initiallyBlocked && launchBlocked(), "active launcher excludes another Debug build and launch");
    if (!check(launcher.killAndReap(), "reaps only the helper launcher, killed by SIGKILL")) return;

    const bool blockedAfterKill = contenderBlocked();
    check(blockedAfterKill && launchBlocked(), "CMake still excludes Debug build and launch after launcher death");

    const char releaseSignal = 'x';
    if (!check(writeCrashMessage(toolRelease.fd, &releaseSignal, sizeof(releaseSignal)) && waitCrashEvent(tool.fd),
               "direct CMake stand-in exits while its writer stays blocked")) return;
    const bool blockedByWriter = contenderBlocked();
    check(blockedByWriter && launchBlocked(), "descriptor-free, out-of-group writer alone excludes Debug build and launch");

    const bool releaseWasReady =
        BuildOrchestrator::ResolveLaunchExecutable(inspection, release, &executable) && executable == oldRelease;
    const bool releaseBuilt = build(release, cmake);
    check(releaseWasReady && releaseBuilt &&
              BuildOrchestrator::ResolveLaunchExecutable(inspection, release, &executable) && executable == oldRelease,
          "Release stays launchable and independently buildable while the Debug writer survives");
    const auto releaseMetadataPath = BuildOrchestrator::MetadataPath(project, release);
    const auto releaseMetadata = readText(releaseMetadataPath);
    if (releaseBuilt) fs::last_write_time(oldRelease, fs::file_time_type::clock::now() - std::chrono::hours(1));
    std::error_code releaseFileError;
    const auto releaseWriteTime = fs::last_write_time(oldRelease, releaseFileError);

    const std::string trace = std::string(phase) == "configure" ? "configure\nwriter entered\n" :
                                                                  "configure\nbuild\nwriter entered\n";
    if (!check(writeCrashMessage(writerRelease.fd, &releaseSignal, sizeof(releaseSignal)) &&
                   waitCrashEvent(writer.fd),
               "releases the surviving writer and observes its exit")) return;
    check(readText(project / crashTrace) == trace + "writer finished\n",
          "no competing Debug command wrote during the interrupted attempt");

    // The writer's exit precedes its supervisor releasing the lock. Retry
    // only the public operation on this configuration until it stops being busy.
    const auto deadline = std::chrono::steady_clock::now() + crashTimeout;
    bool staleRejected;
    do {
        executable = oldDebug;
        staleRejected = !BuildOrchestrator::ResolveLaunchExecutable(inspection, debug, &executable, &error);
        if (!staleRejected || error.find("already running") == std::string::npos) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    } while (std::chrono::steady_clock::now() < deadline);
    if (!check(staleRejected && executable.empty() &&
                   error.find("previous build did not complete") != std::string::npos && fs::is_regular_file(oldDebug),
               "once unlocked, the stale Debug executable remains on disk but cannot launch")) return;

    check(build(debug, cmake) && contender.Output().find("fake fresh configure") != std::string::npos &&
              contender.Output().find("fake clean-first for Debug") != std::string::npos &&
              BuildOrchestrator::ResolveLaunchExecutable(inspection, debug, &executable) &&
              executable == contender.ExecutablePath() &&
              readText(project / crashTrace) == trace + "writer finished\nconfigure\nbuild\n",
          "recovers with fresh configure and clean-first build, then restores Debug launch");
    check(readText(project / "project-notes.txt") == "source tree\n" &&
              readText(debugDir / "user.txt") == "Debug contents\n" &&
              readText(releaseDir / "user.txt") == "Release contents\n" &&
              readText(releaseMetadataPath) == releaseMetadata &&
              fs::last_write_time(oldRelease, releaseFileError) == releaseWriteTime && !releaseFileError &&
              BuildOrchestrator::ResolveLaunchExecutable(inspection, release, &executable) && executable == oldRelease,
          "Debug recovery preserves project files, user build contents, and Release launch readiness");
}
#endif
} // namespace

int main(int argc, char** argv) {
#ifdef __linux__
    if (argc == 1 && fs::path(argv[0]).filename() == crashToolName) return runCrashCmakeStandIn();
#else
    (void)argc;
    (void)argv;
#endif
    const fs::path tempRoot = fs::temp_directory_path() /
        ("crescendo_launcher_orchestration_test_" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(tempRoot / "config");
    fs::create_directories(tempRoot / "cache");
    setenv("XDG_CONFIG_HOME", (tempRoot / "config").c_str(), 1);
    setenv("XDG_CACHE_HOME", (tempRoot / "cache").c_str(), 1);

    const fs::path fakeSdk = tempRoot / "Fake SDK With Spaces";
    writeFakeSdk(fakeSdk);
    const fs::path fakeCmake = tempRoot / "fake cmake";
    writeFakeCmake(fakeCmake);

    testProcessRunner(tempRoot);
    testSdkDiscoveryAndSettings(tempRoot, tempRoot / "config");
    testBuildOrchestrator(tempRoot, fakeCmake, fakeSdk);
    testIncrementalCmakeBuild(tempRoot, fakeSdk);
#ifdef __linux__
    const SdkInfo sdk = ValidateInstalledSdk(fakeSdk.string());
    testLauncherCrash(tempRoot / "Configure Crash Project", fakeCmake, sdk, "configure");
    testLauncherCrash(tempRoot / "Build Crash Project", fakeCmake, sdk, "build");
    std::cout << "Launcher crash assertions: " << crashAssertions - crashFailures << "/" << crashAssertions
              << " passed.\n";
#endif

    std::error_code cleanupError;
    fs::remove_all(tempRoot, cleanupError);
    std::cout << (failures == 0 ? "All launcher orchestration tests passed.\n"
                                : "Launcher orchestration tests failed.\n");
    return failures == 0 ? 0 : 1;
}

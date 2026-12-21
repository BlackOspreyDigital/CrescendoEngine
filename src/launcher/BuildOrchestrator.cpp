#include "BuildOrchestrator.hpp"

#include <crescendo/VirtualFileSystem.hpp>
#include "deps/toml.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <utility>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace SpectraLauncher {
namespace {
namespace fs = std::filesystem;

constexpr size_t maxCapturedOutputBytes = 2 * 1024 * 1024;
constexpr const char* buildInterruptionMarker = ".crescendo-build-interrupted";
constexpr const char* buildOwnerMarker = ".crescendo-build-owner";

bool InspectRegularFile(const fs::path& path, bool* exists, std::string* error) {
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    *exists = fs::exists(status);
    if (ec == std::errc::no_such_file_or_directory || (!ec && !*exists)) return true;
    if (ec || !fs::is_regular_file(status) || fs::hard_link_count(path, ec) != 1 || ec) {
        if (error) *error = "Unsafe or unreadable build file: " + path.string();
        return false;
    }
    return true;
}

bool CreateMarker(const fs::path& path, std::string* error) {
#ifndef _WIN32
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd >= 0) {
        close(fd);
        return true;
    }
    if (error) *error = "Could not create build marker: " + path.string() + ": " + std::strerror(errno);
#else
    if (error) *error = "Build markers are unsupported on this platform: " + path.string();
#endif
    return false;
}

// Lock the directory inode itself so no lock file can be replaced or left stale.
class DirectoryLock {
public:
    ~DirectoryLock() {
#ifndef _WIN32
        if (fd_ >= 0) close(fd_);
#endif
    }

    bool Acquire(const fs::path& directory, bool exclusive, std::string* error) {
#ifndef _WIN32
        const int parent = open(directory.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (parent >= 0) {
            const auto name = directory.filename();
            if (!exclusive || mkdirat(parent, name.c_str(), 0777) == 0 || errno == EEXIST) {
                fd_ = openat(parent, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            }
            const int openError = errno;
            close(parent);
            if (fd_ < 0) errno = openError;
        }
        if (fd_ >= 0 && flock(fd_, (exclusive ? LOCK_EX : LOCK_SH) | LOCK_NB) == 0) return true;
        if (error) {
            *error = (fd_ >= 0 && errno == EWOULDBLOCK ? "Another build is already running for "
                                                     : "Could not lock build directory ") +
                     directory.string();
        }
#else
        if (error) *error = "Build directory locking is unsupported on this platform: " + directory.string();
#endif
        return false;
    }

    int Release() { return std::exchange(fd_, -1); }

private:
    int fd_ = -1;
};

bool IsExecutableFile(const fs::path& path) {
    std::error_code error;
    if (!fs::is_regular_file(path, error) || error) return false;
#ifndef _WIN32
    return access(path.c_str(), X_OK) == 0;
#else
    return true;
#endif
}

bool ReadCmakeSourceDirectory(const fs::path& buildDirectory, std::string& source) {
    std::ifstream cache(buildDirectory / "CMakeCache.txt");
    if (!cache.is_open()) return false;
    std::string line;
    constexpr const char* prefix = "CMAKE_HOME_DIRECTORY:INTERNAL=";
    while (std::getline(cache, line)) {
        if (line.rfind(prefix, 0) != 0) continue;
        source = line.substr(std::strlen(prefix));
        if (!source.empty()) {
            const std::string canonical = VirtualFileSystem::CanonicalizePath(source);
            if (!canonical.empty()) source = canonical;
        }
        return true;
    }
    return cache.eof() && !cache.bad();
}

std::string ExitDescription(const ProcessTermination& termination) {
    if (termination.waitError) return std::string("could not collect child status: ") + std::strerror(termination.waitError);
    if (termination.signaled) return "terminated by signal " + std::to_string(termination.signal);
    return "exit code " + std::to_string(termination.exitCode);
}
} // namespace

const char* BuildConfigurationName(BuildConfiguration configuration) {
    return configuration == BuildConfiguration::Release ? "Release" : "Debug";
}

bool ParseBuildConfiguration(const std::string& value, BuildConfiguration* configuration) {
    if (!configuration) return false;
    if (value == "Debug") {
        *configuration = BuildConfiguration::Debug;
        return true;
    }
    if (value == "Release") {
        *configuration = BuildConfiguration::Release;
        return true;
    }
    return false;
}

const char* BuildPhaseLabel(BuildPhase phase) {
    switch (phase) {
        case BuildPhase::Idle: return "Idle";
        case BuildPhase::Configuring: return "Configuring";
        case BuildPhase::Building: return "Building";
        case BuildPhase::Cancelling: return "Cancelling";
        case BuildPhase::Succeeded: return "Succeeded";
        case BuildPhase::Failed: return "Failed";
        case BuildPhase::Cancelled: return "Cancelled";
    }
    return "Unknown";
}

bool BuildOrchestrator::FindCmakeExecutable(fs::path* output, std::string* error) {
    if (error) error->clear();
    if (!output) {
        if (error) *error = "FindCmakeExecutable requires an output path.";
        return false;
    }
    const char* pathValue = std::getenv("PATH");
    if (!pathValue || !*pathValue) {
        if (error) *error = "CMake was not found because PATH is empty. Install CMake 3.24+ and ensure it is on PATH.";
        return false;
    }
    std::string pathText(pathValue);
    size_t start = 0;
    while (start <= pathText.size()) {
        const size_t separator = pathText.find(':', start);
        const std::string directory = pathText.substr(start, separator == std::string::npos
            ? std::string::npos : separator - start);
        if (!directory.empty()) {
            const fs::path candidate = fs::path(directory) / "cmake";
            if (IsExecutableFile(candidate)) {
                const std::string canonical = VirtualFileSystem::CanonicalizePath(candidate.string());
                *output = canonical.empty() ? fs::weakly_canonical(candidate) : fs::path(canonical);
                return true;
            }
        }
        if (separator == std::string::npos) break;
        start = separator + 1;
    }
    if (error) *error = "CMake was not found on PATH. Install CMake 3.24+ and retry.";
    return false;
}

fs::path BuildOrchestrator::BuildDirectory(const fs::path& projectRoot, BuildConfiguration configuration) {
    return projectRoot / "build" / BuildConfigurationName(configuration);
}

fs::path BuildOrchestrator::MetadataPath(const fs::path& projectRoot, BuildConfiguration configuration) {
    return BuildDirectory(projectRoot, configuration) /
           (std::string("crescendo-project-metadata-") + BuildConfigurationName(configuration) + ".toml");
}

bool BuildOrchestrator::ValidateBuildDirectory(const fs::path& projectRoot,
                                               const fs::path& buildDirectory,
                                               std::string* error) {
    auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return false;
    };
    if (error) error->clear();
    const fs::path rawBuild = buildDirectory;
    if (rawBuild.empty() || !rawBuild.is_absolute()) {
        return fail("Project build directory path is invalid.");
    }
    const fs::path parent = rawBuild.parent_path();
    std::error_code filesystemError;
    const fs::file_status parentStatus = fs::symlink_status(parent, filesystemError);
    if (filesystemError && filesystemError != std::errc::no_such_file_or_directory) {
        return fail("Could not inspect project build directory parent: " + filesystemError.message());
    }
    if (!filesystemError && fs::is_symlink(parentStatus)) {
        return fail("Project build directory parent must not be a symlink: " + parent.string());
    }
    if (fs::exists(parentStatus) && !fs::is_directory(parentStatus)) {
        return fail("Project build directory parent is not a directory: " + parent.string());
    }
    filesystemError.clear();
    const fs::file_status status = fs::symlink_status(rawBuild, filesystemError);
    if (filesystemError && filesystemError != std::errc::no_such_file_or_directory) {
        return fail("Could not inspect project build directory: " + filesystemError.message());
    }
    if (fs::is_symlink(status)) {
        return fail("Project build directory must not be a symlink: " + rawBuild.string());
    }
    if (!fs::exists(status)) return true;
    if (!fs::is_directory(status)) {
        return fail("Project build path exists but is not a directory: " + rawBuild.string());
    }

    bool hasCache;
    bool owned;
    bool interrupted;
    if (!InspectRegularFile(rawBuild / "CMakeCache.txt", &hasCache, error) ||
        !InspectRegularFile(rawBuild / buildOwnerMarker, &owned, error) ||
        !InspectRegularFile(rawBuild / buildInterruptionMarker, &interrupted, error)) return false;

    if (hasCache) {
        std::string cachedSource;
        if (!ReadCmakeSourceDirectory(rawBuild, cachedSource)) {
            return fail("Could not read CMake cache in build directory: " + rawBuild.string());
        }
        const std::string canonicalProject = VirtualFileSystem::CanonicalizeProjectRoot(projectRoot.string());
        if (!cachedSource.empty() && cachedSource == canonicalProject) return true;
        if (!cachedSource.empty() || !owned || !interrupted) {
            return fail("Build directory contains stale CMake metadata for a different or unknown source tree. "
                        "Choose another configuration or resolve the existing build directory manually.");
        }
    }

    if (owned) return true;
    const bool empty = fs::is_empty(rawBuild, filesystemError);
    if (filesystemError) {
        return fail("Could not inspect project build directory contents: " + filesystemError.message());
    }
    if (!empty) {
        return fail("Build directory is non-empty but has no CMakeCache.txt. Refusing to reuse stale build data.");
    }
    return true;
}

namespace {
bool ReadMetadata(const fs::path& projectRoot, BuildConfiguration configuration, bool requireExecutable,
                  std::string* executablePath, std::string* error) {
    auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return false;
    };
    if (error) error->clear();
    if (executablePath) executablePath->clear();
    const fs::path metadataFile = BuildOrchestrator::MetadataPath(projectRoot, configuration);
    bool exists;
    if (!InspectRegularFile(metadataFile, &exists, error)) return false;
    if (!exists) {
        return fail("CMake launch metadata is missing for " + std::string(BuildConfigurationName(configuration)) +
                    ": " + metadataFile.string());
    }
    toml::table metadata;
    try {
        metadata = toml::parse_file(metadataFile.string());
    } catch (const toml::parse_error&) {
        return fail("CMake launch metadata contains invalid TOML: " + metadataFile.string());
    } catch (const std::exception&) {
        return fail("CMake launch metadata could not be read: " + metadataFile.string());
    }
    if (metadata["schema_version"].value_or<int64_t>(0) != 1) {
        return fail("Unsupported CMake launch metadata schema version.");
    }
    const std::string metadataConfig = metadata["configuration"].value_or(std::string{});
    if (metadataConfig != BuildConfigurationName(configuration)) {
        return fail("CMake launch metadata configuration does not match " +
                    std::string(BuildConfigurationName(configuration)) + ".");
    }
    if (metadata["project_identifier"].value_or(std::string{}).empty()) {
        return fail("CMake launch metadata has no project identifier.");
    }
    const std::string rawExecutable = metadata["executable"].value_or(std::string{});
    if (rawExecutable.empty()) return fail("CMake launch metadata has no executable path.");
    const fs::path rawPath(rawExecutable);
    if (!rawPath.is_absolute()) return fail("CMake launch metadata executable path is not absolute.");
    const std::string canonicalExecutable = VirtualFileSystem::CanonicalizePath(rawExecutable);
    if (canonicalExecutable.empty()) return fail("CMake launch metadata executable path is invalid.");
    const fs::path executable(canonicalExecutable);
    const std::string canonicalBuild = VirtualFileSystem::CanonicalizeProjectRoot(
        BuildOrchestrator::BuildDirectory(projectRoot, configuration).string());
    if (canonicalBuild.empty() || !VirtualFileSystem::IsPathContained(canonicalBuild, canonicalExecutable)) {
        return fail("CMake launch metadata executable is outside the project build directory.");
    }
    if (requireExecutable && !IsExecutableFile(executable)) {
        return fail("Built project executable is missing or not executable: " + executable.string());
    }
    if (executablePath) *executablePath = executable.string();
    return true;
}
} // namespace

bool BuildOrchestrator::ReadBuildMetadata(const fs::path& projectRoot,
                                          BuildConfiguration configuration,
                                          std::string* executablePath,
                                          std::string* error) {
    return ReadMetadata(projectRoot, configuration, true, executablePath, error);
}

bool BuildOrchestrator::ResolveLaunchExecutable(const ProjectInspection& project,
                                                BuildConfiguration configuration,
                                                std::string* executablePath,
                                                std::string* error) {
    auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return false;
    };
    if (error) error->clear();
    if (executablePath) executablePath->clear();
    if (!project.valid || !project.directoryExists || !project.manifestExists) {
        return fail("Project manifest is invalid: " + project.status);
    }
    const fs::path buildDir = BuildDirectory(project.projectRoot, configuration);
    std::error_code filesystemError;
    if (!fs::is_directory(buildDir, filesystemError) || filesystemError) {
        return fail("Project has not been configured for " + std::string(BuildConfigurationName(configuration)) +
                    " yet: " + buildDir.string());
    }
    DirectoryLock lock;
    if (!lock.Acquire(buildDir, false, error) ||
        !ValidateBuildDirectory(project.projectRoot, buildDir, error)) return false;
    bool interrupted;
    if (!InspectRegularFile(buildDir / buildInterruptionMarker, &interrupted, error)) return false;
    if (interrupted) return fail("The previous build did not complete. Build again before launching.");
    bool hasCache;
    if (!InspectRegularFile(buildDir / "CMakeCache.txt", &hasCache, error)) return false;
    if (!hasCache) return fail("CMake cache is missing. Build again before launching.");
    return ReadBuildMetadata(project.projectRoot, configuration, executablePath, error);
}

BuildOrchestrator::~BuildOrchestrator() {
    Shutdown();
}

bool BuildOrchestrator::Start(const std::string& projectRoot,
                              const SdkInfo& sdk,
                              BuildConfiguration configuration,
                              const fs::path& cmakeExecutable,
                              std::string* error) {
    auto fail = [&](const std::string& message) {
        if (error) *error = message;
        SetFinished(BuildPhase::Failed, message);
        return false;
    };
    if (error) error->clear();
    if (process_.IsRunning() || phase_ == BuildPhase::Configuring || phase_ == BuildPhase::Building ||
        phase_ == BuildPhase::Cancelling) {
        if (error) *error = "A build is already running.";
        return false;
    }

    projectRoot_ = projectRoot;
    configuration_ = configuration;
    output_.clear();
    executablePath_.clear();
    configuredExecutable_.clear();
    cleanFirst_ = false;
    startedAt_ = std::chrono::steady_clock::now();
    hasStarted_ = true;

#ifndef __linux__
    return fail("Managed builds require Linux process-tree supervision.");
#endif

    ProjectInspection inspection = InspectProject(projectRoot);
    if (!inspection.valid) return fail("Project manifest is invalid: " + inspection.status);
    const fs::path root(inspection.projectRoot);
    const fs::path cmakeLists = root / "CMakeLists.txt";
    std::error_code filesystemError;
    if (!fs::is_regular_file(cmakeLists, filesystemError) || filesystemError) {
        return fail("Project has no CMakeLists.txt: " + cmakeLists.string());
    }
    const std::string canonicalRoot = VirtualFileSystem::CanonicalizeProjectRoot(root.string());
    projectRoot_ = canonicalRoot;
    const std::string canonicalCmakeLists = VirtualFileSystem::CanonicalizePath(cmakeLists.string());
    if (canonicalRoot.empty() || canonicalCmakeLists.empty() ||
        !VirtualFileSystem::IsPathContained(canonicalRoot, canonicalCmakeLists)) {
        return fail("Project CMakeLists.txt escapes the project root.");
    }

    if (!sdk.valid) {
        return fail(sdk.error.empty() ? "Installed SDK is not configured." : "Installed SDK is invalid: " + sdk.error);
    }
    SdkInfo validatedSdk = ValidateInstalledSdk(sdk.prefix);
    if (!validatedSdk.valid) return fail("Installed SDK is invalid: " + validatedSdk.error);
    if (!validatedSdk.HasConfiguration(BuildConfigurationName(configuration))) {
        return fail("Installed SDK at " + validatedSdk.prefix + " does not contain " +
                    std::string(BuildConfigurationName(configuration)) + " libraries.");
    }

    fs::path cmake = cmakeExecutable;
    if (cmake.empty()) {
        std::string cmakeError;
        if (!FindCmakeExecutable(&cmake, &cmakeError)) return fail(cmakeError);
    }
    if (!cmake.is_absolute() || !IsExecutableFile(cmake)) {
        return fail("CMake executable is missing or not executable: " + cmake.string());
    }

    const fs::path buildDir = BuildDirectory(root, configuration);
    std::string buildError;
    fs::create_directory(buildDir.parent_path(), filesystemError);
    if (filesystemError) return fail("Could not create build directory parent: " + filesystemError.message());

    DirectoryLock lock;
    if (!lock.Acquire(buildDir, true, &buildError) ||
        !ValidateBuildDirectory(root, buildDir, &buildError)) return fail(buildError);
    const auto owner = buildDir / buildOwnerMarker;
    const auto marker = buildDir / buildInterruptionMarker;
    const auto metadata = MetadataPath(root, configuration);
    bool owned;
    bool interrupted;
    bool hasCache;
    bool hasMetadata;
    if (!InspectRegularFile(owner, &owned, &buildError) ||
        !InspectRegularFile(marker, &interrupted, &buildError) ||
        !InspectRegularFile(buildDir / "CMakeCache.txt", &hasCache, &buildError) ||
        !InspectRegularFile(metadata, &hasMetadata, &buildError) ||
        (!owned && !CreateMarker(owner, &buildError)) ||
        (!interrupted && !CreateMarker(marker, &buildError))) return fail(buildError);
    cleanFirst_ = interrupted || (owned && !hasCache);

    // file(GENERATE) writes at configure time; an old file must never satisfy this attempt.
    if (hasMetadata) {
        fs::remove(metadata, filesystemError);
        if (filesystemError) return fail("Could not discard old launch metadata: " + filesystemError.message());
    }

    buildLock_ = lock.Release();
    buildDirectory_ = buildDir;
    cmakeExecutable_ = cmake;
    sdkPrefix_ = validatedSdk.prefix;
    return StartConfigureProcess(error);
}

bool BuildOrchestrator::StartConfigureProcess(std::string* error) {
    ProcessLaunchOptions options;
    options.executable = cmakeExecutable_;
    options.arguments = {
        "-S", projectRoot_,
        "-B", buildDirectory_.string(),
        std::string("-DCMAKE_BUILD_TYPE=") + BuildConfigurationName(configuration_),
        // Linker-generated dependency files can mishandle spaces on some toolchains.
        "-DCMAKE_LINK_DEPENDS_USE_LINKER=OFF",
        "-DCMAKE_PREFIX_PATH=" + sdkPrefix_,
        "-DCrescendo_DIR=" + (fs::path(sdkPrefix_) / "lib/cmake/Crescendo").string()
    };
    if (cleanFirst_) options.arguments.push_back("--fresh");
    options.workingDirectory = projectRoot_;
    options.inheritEnvironment = true;
    options.captureOutput = true;
    options.buildLockFd = buildLock_;
    const ProcessLaunchResult launched = process_.Launch(options);
    if (!launched.launched) {
        const std::string message = "Could not start CMake configure: " + launched.error;
        SetFinished(BuildPhase::Failed, message);
        if (error) *error = message;
        return false;
    }
    phase_ = BuildPhase::Configuring;
    statusMessage_ = "Configuring project...";
    return true;
}

void BuildOrchestrator::StartBuildProcess() {
    ProcessLaunchOptions options;
    options.executable = cmakeExecutable_;
    options.arguments = {"--build", buildDirectory_.string()};
    if (cleanFirst_) options.arguments.push_back("--clean-first");
    options.arguments.push_back("--config");
    options.arguments.push_back(BuildConfigurationName(configuration_));
    options.arguments.push_back("--parallel");
    options.workingDirectory = projectRoot_;
    options.inheritEnvironment = true;
    options.captureOutput = true;
    options.buildLockFd = buildLock_;
    const ProcessLaunchResult launched = process_.Launch(options);
    if (!launched.launched) {
        SetFinished(BuildPhase::Failed, "Could not start CMake build: " + launched.error);
        return;
    }
    phase_ = BuildPhase::Building;
    statusMessage_ = "Building project...";
}

void BuildOrchestrator::AppendProcessOutput() {
    std::string stdoutChunk;
    std::string stderrChunk;
    process_.ReadOutput(stdoutChunk, stderrChunk);
    if (!stdoutChunk.empty()) output_ += stdoutChunk;
    if (!stderrChunk.empty()) {
        if (!stdoutChunk.empty() && !output_.empty() && output_.back() != '\n') output_ += '\n';
        output_ += stderrChunk;
    }
    if (output_.size() > maxCapturedOutputBytes) {
        const size_t excess = output_.size() - maxCapturedOutputBytes;
        output_.erase(0, excess);
    }
}

void BuildOrchestrator::ReleaseBuildLock() {
#ifndef _WIN32
    if (buildLock_ >= 0) close(std::exchange(buildLock_, -1));
#endif
}

void BuildOrchestrator::SetFinished(BuildPhase phase, const std::string& message) {
    phase_ = phase;
    finishedAt_ = std::chrono::steady_clock::now();
    statusMessage_ = message;
    ReleaseBuildLock();
}

void BuildOrchestrator::Update() {
    if (phase_ != BuildPhase::Configuring && phase_ != BuildPhase::Building &&
        phase_ != BuildPhase::Cancelling) {
        return;
    }
    ProcessTermination termination;
    const bool ended = process_.Poll(&termination);
    AppendProcessOutput();
    if (!ended) {
        if (phase_ == BuildPhase::Configuring) statusMessage_ = "Configuring project...";
        else if (phase_ == BuildPhase::Building) statusMessage_ = "Building project...";
        else if (phase_ == BuildPhase::Cancelling) statusMessage_ = "Cancelling build...";
        return;
    }

    if (termination.waitError) {
        SetFinished(BuildPhase::Failed, "CMake process failed (" + ExitDescription(termination) + ").");
        return;
    }

    if (phase_ == BuildPhase::Cancelling) {
        SetFinished(BuildPhase::Cancelled, "Build cancelled.");
        return;
    }

    if (phase_ == BuildPhase::Configuring) {
        if (termination.signaled || termination.exitCode != 0) {
            SetFinished(BuildPhase::Failed, "CMake configure failed (" + ExitDescription(termination) + ").");
            return;
        }
        std::string metadataError;
        if (!ReadMetadata(projectRoot_, configuration_, false, &configuredExecutable_, &metadataError)) {
            SetFinished(BuildPhase::Failed, "Configure completed but launch metadata is invalid: " + metadataError);
            return;
        }
        StartBuildProcess();
        return;
    }

    if (phase_ == BuildPhase::Building) {
        if (termination.signaled || termination.exitCode != 0) {
            SetFinished(BuildPhase::Failed, "CMake build failed (" + ExitDescription(termination) + ").");
            return;
        }
        std::string executable;
        std::string metadataError;
        if (!ReadBuildMetadata(projectRoot_, configuration_, &executable, &metadataError)) {
            SetFinished(BuildPhase::Failed, "Build completed but launch metadata is invalid: " + metadataError);
            return;
        }
        if (executable != configuredExecutable_) {
            SetFinished(BuildPhase::Failed, "CMake launch metadata executable changed during the build.");
            return;
        }
        std::error_code removeError;
        fs::remove(buildDirectory_ / buildInterruptionMarker, removeError);
        if (removeError) {
            SetFinished(BuildPhase::Failed, "Could not clear build interruption marker: " + removeError.message());
            return;
        }
        executablePath_ = executable;
        SetFinished(BuildPhase::Succeeded, "Build succeeded: " + executable);
    }
}

void BuildOrchestrator::Cancel() {
    if (!IsRunning() || phase_ == BuildPhase::Cancelling) return;
    phase_ = BuildPhase::Cancelling;
    statusMessage_ = "Cancelling build...";
    process_.RequestCancel();
}

void BuildOrchestrator::Shutdown() {
    process_.Shutdown();
    if (phase_ == BuildPhase::Configuring || phase_ == BuildPhase::Building ||
        phase_ == BuildPhase::Cancelling) {
        SetFinished(BuildPhase::Cancelled, "Build cancelled during launcher shutdown.");
    }
}

bool BuildOrchestrator::IsRunning() const {
    return phase_ == BuildPhase::Configuring || phase_ == BuildPhase::Building ||
           phase_ == BuildPhase::Cancelling;
}

double BuildOrchestrator::ElapsedSeconds() const {
    if (!hasStarted_) return 0.0;
    const auto end = IsRunning() ? std::chrono::steady_clock::now() : finishedAt_;
    return std::chrono::duration<double>(end - startedAt_).count();
}

} // namespace SpectraLauncher

#pragma once

#include "ProcessRunner.hpp"
#include "ProjectManifest.hpp"
#include "SdkDiscovery.hpp"

#include <chrono>
#include <filesystem>
#include <string>

namespace SpectraLauncher {

enum class BuildConfiguration {
    Debug,
    Release
};

enum class BuildPhase {
    Idle,
    Configuring,
    Building,
    Cancelling,
    Succeeded,
    Failed,
    Cancelled
};

const char* BuildConfigurationName(BuildConfiguration configuration);
bool ParseBuildConfiguration(const std::string& value, BuildConfiguration* configuration);
const char* BuildPhaseLabel(BuildPhase phase);

class BuildOrchestrator {
public:
    ~BuildOrchestrator();
    static bool FindCmakeExecutable(std::filesystem::path* output, std::string* error = nullptr);
    static std::filesystem::path BuildDirectory(const std::filesystem::path& projectRoot,
                                                 BuildConfiguration configuration);
    static std::filesystem::path MetadataPath(const std::filesystem::path& projectRoot,
                                              BuildConfiguration configuration);
    static bool ValidateBuildDirectory(const std::filesystem::path& projectRoot,
                                       const std::filesystem::path& buildDirectory,
                                       std::string* error = nullptr);
    static bool ReadBuildMetadata(const std::filesystem::path& projectRoot,
                                  BuildConfiguration configuration,
                                  std::string* executablePath,
                                  std::string* error = nullptr);
    static bool ResolveLaunchExecutable(const ProjectInspection& project,
                                        BuildConfiguration configuration,
                                        std::string* executablePath,
                                        std::string* error = nullptr);

    bool Start(const std::string& projectRoot,
               const SdkInfo& sdk,
               BuildConfiguration configuration,
               const std::filesystem::path& cmakeExecutable = {},
               std::string* error = nullptr);
    void Update();
    void Cancel();
    void Shutdown();

    bool IsRunning() const;
    BuildPhase Phase() const { return phase_; }
    bool IsSucceeded() const { return phase_ == BuildPhase::Succeeded; }
    bool IsFailed() const { return phase_ == BuildPhase::Failed; }
    bool IsCancelled() const { return phase_ == BuildPhase::Cancelled; }
    const std::string& Output() const { return output_; }
    const std::string& StatusMessage() const { return statusMessage_; }
    const std::string& ExecutablePath() const { return executablePath_; }
    const std::string& ProjectRoot() const { return projectRoot_; }
    BuildConfiguration Configuration() const { return configuration_; }
    double ElapsedSeconds() const;

private:
    bool StartConfigureProcess(std::string* error);
    void StartBuildProcess();
    void AppendProcessOutput();
    void ReleaseBuildLock();
    void SetFinished(BuildPhase phase, const std::string& message);

    ProcessRunner process_;
    BuildConfiguration configuration_ = BuildConfiguration::Debug;
    BuildPhase phase_ = BuildPhase::Idle;
    std::string projectRoot_;
    std::filesystem::path buildDirectory_;
    std::filesystem::path cmakeExecutable_;
    std::string sdkPrefix_;
    std::string statusMessage_;
    std::string output_;
    std::string executablePath_;
    std::chrono::steady_clock::time_point startedAt_{};
    std::chrono::steady_clock::time_point finishedAt_{};
    bool hasStarted_ = false;
    bool cleanFirst_ = false;
    int buildLock_ = -1;
    std::string configuredExecutable_;
};

} // namespace SpectraLauncher

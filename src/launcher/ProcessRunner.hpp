#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace SpectraLauncher {

struct ProcessLaunchOptions {
    std::filesystem::path executable;
    std::vector<std::string> arguments;
    std::filesystem::path workingDirectory;
    std::vector<std::pair<std::string, std::string>> environment;
    bool inheritEnvironment = true;
    bool captureOutput = true;
    bool isolateProcessGroup = true;
    int buildLockFd = -1; // Borrowed directory flock; enables Linux process-tree supervision.
};

struct ProcessLaunchResult {
    bool launched = false;
    int64_t pid = -1;
    std::string error;
};

struct ProcessTermination {
    bool exited = false;
    bool signaled = false;
    int exitCode = 0;
    int signal = 0;
    int waitError = 0; // errno when no child exit status could be collected.
};

class ProcessRunner {
public:
    ProcessRunner() = default;
    ~ProcessRunner();
    ProcessRunner(const ProcessRunner&) = delete;
    ProcessRunner& operator=(const ProcessRunner&) = delete;

    ProcessLaunchResult Launch(const std::filesystem::path& executable,
                               const std::vector<std::string>& arguments);
    ProcessLaunchResult Launch(const ProcessLaunchOptions& options);

    // Non-blocking: drains a bounded amount of output and reports completion
    // or a terminal wait error. Supervised builds complete after the whole tree exits.
    bool Poll(ProcessTermination* termination = nullptr);
    bool IsRunning() const { return pid_ > 0; }
    int64_t Pid() const { return pid_; }

    void RequestCancel();
    void ForceTerminate();
    // Kills and reaps the managed child before returning.
    void Shutdown();
    // Only for an uncaptured, uncancelled process when the launcher is exiting.
    void DetachForExit();

    bool IsCancelRequested() const { return cancelRequested_; }
    void ReadOutput(std::string& stdoutChunk, std::string& stderrChunk);

private:
    void DrainPipes();
    void ClosePipes();
    void SendSignal(int signal);
    bool FinishWait(int status, int waitError, ProcessTermination* termination);
    ProcessLaunchResult Fail(const std::string& message);

    int64_t pid_ = -1;
    int stdoutFd_ = -1;
    int stderrFd_ = -1;
    int buildControlFd_ = -1;
    int buildStatusFd_ = -1;
    bool captureOutput_ = false;
    bool isolateProcessGroup_ = true;
    bool cancelRequested_ = false;
    bool killEscalated_ = false;
    std::chrono::steady_clock::time_point cancelRequestedAt_{};
    std::string stdoutBuffer_;
    std::string stderrBuffer_;
};

} // namespace SpectraLauncher

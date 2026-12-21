#include "ProcessRunner.hpp"

#include <cerrno>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string_view>

#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __linux__
#include <cstddef>
#include <dirent.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/syscall.h>
#endif

extern char** environ;
#endif

namespace SpectraLauncher {
namespace {
#ifndef _WIN32
constexpr size_t drainBytesPerPipe = 64 * 1024;
constexpr size_t maxBufferedBytesPerPipe = 256 * 1024;
constexpr auto cancelGrace = std::chrono::milliseconds(1500);

void CloseFd(int& fd) {
    if (fd >= 0) close(std::exchange(fd, -1));
}

// Keep internal descriptors separate from the child's dup2 targets, even
// when the launcher inherited closed standard descriptors.
bool MoveAboveStdio(int& fd) {
    if (fd > STDERR_FILENO) return true;
    const int moved = fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
    if (moved < 0) return false;
    CloseFd(fd);
    fd = moved;
    return true;
}

struct Pipe {
    int reader = -1;
    int writer = -1;

    ~Pipe() {
        CloseFd(reader);
        CloseFd(writer);
    }

    bool Open(bool nonBlockingReader = false) {
        int fds[2];
#ifdef __linux__
        if (pipe2(fds, O_CLOEXEC) < 0) return false;
#else
        if (pipe(fds) < 0) return false;
#endif
        reader = fds[0];
        writer = fds[1];
        for (int* fd : {&reader, &writer}) {
            if (!MoveAboveStdio(*fd)) return false;
#ifndef __linux__
            if (fcntl(*fd, F_SETFD, FD_CLOEXEC) < 0) return false;
#endif
        }
        if (nonBlockingReader) {
            const int flags = fcntl(reader, F_GETFL);
            if (flags < 0 || fcntl(reader, F_SETFL, flags | O_NONBLOCK) < 0) return false;
        }
        return true;
    }
};

pid_t WaitForChild(pid_t pid, int& status) {
    pid_t result;
    do {
        result = waitpid(pid, &status, 0);
    } while (result < 0 && errno == EINTR);
    return result;
}

int ObserveChild(pid_t pid, bool* exited = nullptr) {
    siginfo_t info{};
    int result;
    do {
        result = waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOHANG | WNOWAIT);
    } while (result < 0 && errno == EINTR);
    if (exited) *exited = result == 0 && info.si_pid != 0;
    return result < 0 ? errno : 0;
}

template <typename T>
void WriteMessage(int fd, const T& message) {
    const auto* bytes = reinterpret_cast<const char*>(&message);
    size_t written = 0;
    while (written < sizeof(message)) {
        const ssize_t count = write(fd, bytes + written, sizeof(message) - written);
        if (count > 0) written += static_cast<size_t>(count);
        else if (count == 0 || errno != EINTR) break;
    }
}

[[noreturn]] void ReportChildError(int fd, int error) {
    WriteMessage(fd, error);
    _exit(127);
}

#ifdef __linux__
constexpr uint64_t buildCancel = 1;
constexpr uint64_t buildForce = 2; // eventfd may sum both commands before a read.

// The supervisor never execs: CLOEXEC alone would leave unrelated launcher
// descriptors (including other builds' locks) pinned there indefinitely.
bool CloseInheritedFds(std::initializer_list<int> keep) {
    const int directory = open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory < 0) return false;
    char entries[4096];
    ssize_t count;
    for (;;) {
        count = syscall(SYS_getdents64, directory, entries, sizeof(entries));
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        for (ssize_t offset = 0; offset < count;) {
            const char* entry = entries + offset;
            unsigned short size;
            std::memcpy(&size, entry + offsetof(dirent64, d_reclen), sizeof(size));
            offset += size;
            const char* name = entry + offsetof(dirent64, d_name);
            if (*name == '.') continue;
            int fd = 0;
            for (; *name; ++name) fd = fd * 10 + (*name - '0');
            bool retain = fd == directory;
            for (int preserved : keep) retain |= fd == preserved;
            if (!retain) close(fd);
        }
    }
    const int error = errno;
    close(directory);
    if (count < 0) errno = error;
    return count == 0;
}

template <typename Visit>
bool VisitBuildChildren(int fd, Visit&& visit) {
    if (lseek(fd, 0, SEEK_SET) < 0) return false;
    pid_t pid = 0;
    char bytes[4096];
    for (;;) {
        const ssize_t count = read(fd, bytes, sizeof(bytes));
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) return false;
        if (count == 0) {
            if (pid > 0) visit(pid);
            return true;
        }
        for (ssize_t i = 0; i < count; ++i) {
            if (bytes[i] >= '0' && bytes[i] <= '9') {
                pid = pid * 10 + (bytes[i] - '0');
            } else if (pid > 0) {
                visit(pid);
                pid = 0;
            }
        }
    }
}

pid_t TryWaitBuildChild(pid_t pid, int& status) {
    pid_t result;
    do {
        result = waitpid(pid, &status, WNOHANG | __WALL);
    } while (result < 0 && errno == EINTR);
    return result;
}

[[noreturn]] void SuperviseBuild(pid_t tool, int controlFd, int statusFd, int signalFd, int childrenFd) {
    int toolStatus = 0;
    bool forcing = false;
    // The tool is the group leader. Keep its PID unreaped while signaling
    // the group, even after the tool exits, so its PGID cannot be recycled.
    // The lock owner is outside that group and can survive its SIGKILL.
    bool anchored = true;
    pollfd events[] = {{controlFd, POLLIN, 0}, {signalFd, POLLIN, 0}};
    for (;;) {
        int waitTimeout = forcing ? 50 : -1;
        if (anchored) {
            bool toolExited = false;
            ObserveChild(tool, &toolExited);
            bool hasOtherChild = false;
            bool reaped = false;
            const bool scanned = VisitBuildChildren(childrenFd, [&](pid_t pid) {
                if (pid == tool) return;
                int status = 0;
                const pid_t waited = TryWaitBuildChild(pid, status);
                if (waited > 0) reaped = true;
                if (waited == 0) {
                    hasOtherChild = true;
                    // waitpid just confirmed this is our child. No other
                    // thread can reap it and free its PID before the signal.
                    if (forcing) kill(pid, SIGKILL);
                }
            });
            // Reaping during a proc children scan can skip entries. Start
            // over after every such scan; then require ECHILD below before
            // releasing the lock, independent of the proc snapshot.
            if (reaped) waitTimeout = 0; // Still check cancellation before the next sweep.
            else if (!scanned) waitTimeout = 50;
            else if (toolExited && !hasOtherChild && TryWaitBuildChild(tool, toolStatus) == tool) {
                anchored = false;
                continue;
            }
        } else {
            int status = 0;
            const pid_t waited = TryWaitBuildChild(-1, status);
            if (waited < 0) break; // ECHILD: no descendants remain.
            if (waited > 0) continue;
            if (forcing) {
                VisitBuildChildren(childrenFd, [](pid_t pid) {
                    int status = 0;
                    if (TryWaitBuildChild(pid, status) == 0) kill(pid, SIGKILL);
                });
            }
        }

        // Normally all work is event-driven. Retry a forced sweep if the
        // proc view changed during reparenting or couldn't be read.
        const int ready = poll(events, 2, waitTimeout);
        if (ready <= 0) continue;
        if (events[0].revents & POLLIN) {
            uint64_t command = 0;
            if (read(controlFd, &command, sizeof(command)) == static_cast<ssize_t>(sizeof(command))) {
                if (command >= buildForce) {
                    forcing = true;
                    if (anchored) {
                        kill(-tool, SIGKILL);
                        // An exec-handshake failure can force shutdown before
                        // the tool has created its private process group.
                        kill(tool, SIGKILL);
                    }
                } else if (anchored && !forcing) {
                    kill(-tool, SIGTERM);
                }
            }
        }
        if (events[1].revents & POLLIN) {
            signalfd_siginfo ignored;
            (void)read(signalFd, &ignored, sizeof(ignored));
        }
    }
    WriteMessage(statusFd, toolStatus);
    _exit(0);
}

// Returns only in the tool child. Everything after the launcher's fork uses
// stack state and syscalls: the launcher may have other live threads.
void PrepareBuildTool(int lockFd, int controlFd, int statusFd, int errorFd, int stdoutFd, int stderrFd) {
    if (setsid() < 0 || prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) < 0 ||
        !CloseInheritedFds({STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO,
                            lockFd, controlFd, statusFd, errorFd, stdoutFd, stderrFd})) {
        ReportChildError(errorFd, errno);
    }

    sigset_t childEvents, originalMask;
    sigemptyset(&childEvents);
    sigaddset(&childEvents, SIGCHLD);
    if (sigprocmask(SIG_BLOCK, &childEvents, &originalMask) < 0) ReportChildError(errorFd, errno);
    struct sigaction originalAction, action{};
    action.sa_handler = SIG_DFL;
    action.sa_flags = SA_NOCLDSTOP;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGCHLD, &action, &originalAction) < 0) ReportChildError(errorFd, errno);

    const int signalFd = signalfd(-1, &childEvents, SFD_CLOEXEC);
    if (signalFd < 0) ReportChildError(errorFd, errno);
    const int childrenFd = open("/proc/thread-self/children", O_RDONLY | O_CLOEXEC);
    if (childrenFd < 0) ReportChildError(errorFd, errno);

    const pid_t tool = fork();
    if (tool < 0) ReportChildError(errorFd, errno);
    if (tool == 0) {
        // Only the subreaper needs the flock. Reparenting, not descriptor
        // inheritance by CMake or its children, extends the lock lifetime.
        close(lockFd);
        close(controlFd);
        close(statusFd);
        close(signalFd);
        close(childrenFd);
        if (setsid() < 0 || sigaction(SIGCHLD, &originalAction, nullptr) < 0 ||
            sigprocmask(SIG_SETMASK, &originalMask, nullptr) < 0) ReportChildError(errorFd, errno);
        return;
    }

    close(errorFd);
    if (stdoutFd >= 0) close(stdoutFd);
    if (stderrFd >= 0) close(stderrFd);
    for (int fd : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO}) {
        if (fd != lockFd && fd != signalFd && fd != childrenFd) close(fd);
    }
    SuperviseBuild(tool, controlFd, statusFd, signalFd, childrenFd);
}
#endif
#endif
} // namespace

ProcessRunner::~ProcessRunner() {
    Shutdown();
}

ProcessLaunchResult ProcessRunner::Fail(const std::string& message) {
    ProcessLaunchResult result;
    result.error = message;
    return result;
}

void ProcessRunner::ClosePipes() {
#ifndef _WIN32
    CloseFd(stdoutFd_);
    CloseFd(stderrFd_);
    CloseFd(buildControlFd_);
    CloseFd(buildStatusFd_);
#endif
}

void ProcessRunner::DrainPipes() {
#ifndef _WIN32
    auto drain = [](int& fd, std::string& destination) {
        if (fd < 0) return;
        char buffer[drainBytesPerPipe];
        size_t used = 0;
        // Bound read attempts as well as bytes, including interrupted reads.
        for (int attempt = 0; attempt < 16 && used < sizeof(buffer); ++attempt) {
            const ssize_t count = read(fd, buffer + used, sizeof(buffer) - used);
            if (count > 0) {
                used += static_cast<size_t>(count);
            } else if (count == 0) {
                CloseFd(fd);
                break;
            } else if (errno != EINTR) {
                if (errno != EAGAIN && errno != EWOULDBLOCK) CloseFd(fd);
                break;
            }
        }
        if (used == 0) return;
        if (destination.size() + used > maxBufferedBytesPerPipe) {
            destination.erase(0, destination.size() + used - maxBufferedBytesPerPipe);
        }
        destination.append(buffer, used);
    };
    drain(stdoutFd_, stdoutBuffer_);
    drain(stderrFd_, stderrBuffer_);
#endif
}

void ProcessRunner::ReadOutput(std::string& stdoutChunk, std::string& stderrChunk) {
    DrainPipes();
    stdoutChunk += stdoutBuffer_;
    stderrChunk += stderrBuffer_;
    stdoutBuffer_.clear();
    stderrBuffer_.clear();
}

void ProcessRunner::SendSignal(int signal) {
#ifndef _WIN32
    if (pid_ <= 0) return;
#ifdef __linux__
    if (buildControlFd_ >= 0) {
        WriteMessage(buildControlFd_, signal == SIGKILL ? buildForce : buildCancel);
        return;
    }
#endif
    const pid_t pid = static_cast<pid_t>(pid_);
    if (ObserveChild(pid) != 0) return;
    if (isolateProcessGroup_ && kill(-pid, signal) == 0) return;
    kill(pid, signal);
#else
    (void)signal;
#endif
}

void ProcessRunner::RequestCancel() {
#ifndef _WIN32
    if (pid_ <= 0 || cancelRequested_ || killEscalated_) return;
    cancelRequested_ = true;
    cancelRequestedAt_ = std::chrono::steady_clock::now();
    SendSignal(SIGTERM);
#endif
}

void ProcessRunner::ForceTerminate() {
#ifndef _WIN32
    if (pid_ <= 0 || killEscalated_) return;
    SendSignal(SIGKILL);
    killEscalated_ = true;
#endif
}

void ProcessRunner::Shutdown() {
#ifndef _WIN32
    if (pid_ > 0) {
        ForceTerminate();
        int status = 0;
        const auto result = WaitForChild(static_cast<pid_t>(pid_), status);
        FinishWait(status, result < 0 ? errno : 0, nullptr);
    }
#endif
}

void ProcessRunner::DetachForExit() {
#ifndef _WIN32
    if (pid_ <= 0 || captureOutput_ || buildControlFd_ >= 0 || cancelRequested_ || killEscalated_) return;
    int status = 0;
    (void)waitpid(static_cast<pid_t>(pid_), &status, WNOHANG);
    pid_ = -1;
#endif
}

ProcessLaunchResult ProcessRunner::Launch(const std::filesystem::path& executable,
                                          const std::vector<std::string>& arguments) {
    ProcessLaunchOptions options;
    options.executable = executable;
    options.arguments = arguments;
    return Launch(options);
}

ProcessLaunchResult ProcessRunner::Launch(const ProcessLaunchOptions& options) {
    if (pid_ > 0) return Fail("A process is already running in this runner.");
#ifndef __linux__
    if (options.buildLockFd >= 0) return Fail("Managed builds require Linux process-tree supervision.");
#endif
    if (options.executable.empty()) return Fail("Executable path is empty.");
    if (!options.executable.is_absolute()) return Fail("Executable path must be absolute.");
    if (!options.workingDirectory.empty()) {
        if (!options.workingDirectory.is_absolute()) {
            return Fail("Working directory must be absolute.");
        }
        std::error_code error;
        if (!std::filesystem::is_directory(options.workingDirectory, error) || error) {
            return Fail("Working directory does not exist: " + options.workingDirectory.string());
        }
    }
    for (const auto& entry : options.environment) {
        if (entry.first.empty() || entry.first.find_first_of("=\0", 0, 2) != std::string::npos) {
            return Fail("Invalid environment variable name: " + entry.first);
        }
        if (entry.second.find('\0') != std::string::npos) {
            return Fail("Invalid environment variable value for: " + entry.first);
        }
    }
#ifndef _WIN32
    std::vector<std::string> argvStorage;
    argvStorage.reserve(options.arguments.size() + 1);
    argvStorage.push_back(options.executable.string());
    argvStorage.insert(argvStorage.end(), options.arguments.begin(), options.arguments.end());
    std::vector<char*> argv;
    argv.reserve(argvStorage.size() + 1);
    for (std::string& argument : argvStorage) argv.push_back(argument.data());
    argv.push_back(nullptr);

    std::map<std::string_view, std::string_view> overrides;
    for (const auto& [name, value] : options.environment) overrides[name] = value;
    std::vector<std::string> environment;
    if (options.inheritEnvironment && environ) {
        for (char** variable = environ; *variable; ++variable) {
            const std::string_view entry(*variable);
            const auto separator = entry.find('=');
            if (separator == std::string_view::npos || overrides.find(entry.substr(0, separator)) == overrides.end()) {
                environment.emplace_back(entry);
            }
        }
    }
    for (const auto& [name, value] : overrides) {
        auto& entry = environment.emplace_back();
        entry.reserve(name.size() + value.size() + 1);
        entry.append(name).append(1, '=').append(value);
    }
    std::vector<char*> envp;
    envp.reserve(environment.size() + 1);
    for (auto& entry : environment) envp.push_back(entry.data());
    envp.push_back(nullptr);

    Pipe errorPipe;
    Pipe stdoutPipe;
    Pipe stderrPipe;
    if (!errorPipe.Open()) {
        const int error = errno;
        return Fail(std::string("Could not set up process error pipe: ") + std::strerror(error));
    }
    const bool captureOutput = options.captureOutput;
    const bool isolateProcessGroup = options.isolateProcessGroup;
    if (captureOutput && (!stdoutPipe.Open(true) || !stderrPipe.Open(true))) {
        const int error = errno;
        return Fail(std::string("Could not set up process output pipes: ") + std::strerror(error));
    }

#ifdef __linux__
    Pipe buildStatusPipe;
    int buildControlFd = -1;
    if (options.buildLockFd >= 0) {
        if (!buildStatusPipe.Open()) {
            const int error = errno;
            return Fail(std::string("Could not set up build status pipe: ") + std::strerror(error));
        }
        buildControlFd = eventfd(0, EFD_CLOEXEC);
        if (buildControlFd < 0 || !MoveAboveStdio(buildControlFd)) {
            const int error = errno;
            CloseFd(buildControlFd);
            return Fail(std::string("Could not set up build cancellation: ") + std::strerror(error));
        }
    }
#endif

    const char* executable = argv[0];
    const char* workingDirectory = options.workingDirectory.empty() ? nullptr : options.workingDirectory.c_str();
    char* const* childArgv = argv.data();
    char* const* childEnvp = envp.data();
    const pid_t pid = fork();
    if (pid < 0) {
        const int error = errno;
#ifdef __linux__
        CloseFd(buildControlFd);
#endif
        return Fail(std::string("Could not fork process: ") + std::strerror(error));
    }

    if (pid == 0) {
        close(errorPipe.reader);
        if (captureOutput) {
            close(stdoutPipe.reader);
            close(stderrPipe.reader);
        }
#ifdef __linux__
        if (buildControlFd >= 0) {
            close(buildStatusPipe.reader);
            PrepareBuildTool(options.buildLockFd, buildControlFd, buildStatusPipe.writer,
                             errorPipe.writer, stdoutPipe.writer, stderrPipe.writer);
        } else
#endif
        // The close-on-exec handshake confirms this setup without a racy
        // parent-side setpgid after the child may already have executed.
        if (isolateProcessGroup && setpgid(0, 0) < 0) ReportChildError(errorPipe.writer, errno);
        if (captureOutput) {
            if (dup2(stdoutPipe.writer, STDOUT_FILENO) < 0) ReportChildError(errorPipe.writer, errno);
            if (dup2(stderrPipe.writer, STDERR_FILENO) < 0) ReportChildError(errorPipe.writer, errno);
            close(stdoutPipe.writer);
            close(stderrPipe.writer);
        }
        if (workingDirectory && chdir(workingDirectory) < 0) ReportChildError(errorPipe.writer, errno);
        execve(executable, childArgv, childEnvp);
        ReportChildError(errorPipe.writer, errno);
    }

    CloseFd(errorPipe.writer);
    CloseFd(stdoutPipe.writer);
    CloseFd(stderrPipe.writer);
#ifdef __linux__
    CloseFd(buildStatusPipe.writer);
#endif
    int childError = 0;
    size_t received = 0;
    int handshakeError = 0;
    while (received < sizeof(childError)) {
        const ssize_t count = read(errorPipe.reader, reinterpret_cast<char*>(&childError) + received,
                                   sizeof(childError) - received);
        if (count > 0) received += static_cast<size_t>(count);
        else if (count == 0) {
            if (received != 0) handshakeError = EIO;
            break;
        } else if (errno != EINTR) {
            handshakeError = errno;
            break;
        }
    }
    if (handshakeError != 0 || received != 0) {
        if (handshakeError != 0) {
#ifdef __linux__
            if (buildControlFd >= 0) WriteMessage(buildControlFd, buildForce);
            else
#endif
            if (ObserveChild(pid) == 0) {
                kill(pid, SIGKILL);
                if (isolateProcessGroup) kill(-pid, SIGKILL);
            }
        }
#ifdef __linux__
        CloseFd(buildControlFd);
#endif
        int status = 0;
        WaitForChild(pid, status);
        const int error = handshakeError != 0 ? handshakeError : childError;
        return Fail("Failed to launch " + options.executable.string() + ": " + std::strerror(error));
    }

    stdoutFd_ = std::exchange(stdoutPipe.reader, -1);
    stderrFd_ = std::exchange(stderrPipe.reader, -1);
#ifdef __linux__
    buildControlFd_ = buildControlFd;
    buildStatusFd_ = std::exchange(buildStatusPipe.reader, -1);
#endif
    pid_ = pid;
    captureOutput_ = captureOutput;
    isolateProcessGroup_ = isolateProcessGroup;
    cancelRequested_ = false;
    killEscalated_ = false;
    stdoutBuffer_.clear();
    stderrBuffer_.clear();

    ProcessLaunchResult result;
    result.launched = true;
    result.pid = pid;
    return result;
#else
    return Fail("Process launch is not implemented on Windows yet.");
#endif
}

#ifndef _WIN32
bool ProcessRunner::FinishWait(int status, int waitError, ProcessTermination* termination) {
#ifdef __linux__
    if (termination && waitError == 0 && buildStatusFd_ >= 0) {
        ssize_t count;
        do {
            count = read(buildStatusFd_, &status, sizeof(status));
        } while (count < 0 && errno == EINTR);
        if (count != static_cast<ssize_t>(sizeof(status))) waitError = EIO;
    }
#endif
    ClosePipes();
    if (termination) {
        *termination = {};
        termination->waitError = waitError;
        if (waitError == 0) {
            termination->exited = true;
            if (WIFEXITED(status)) {
                termination->exitCode = WEXITSTATUS(status);
            } else if (WIFSIGNALED(status)) {
                termination->signaled = true;
                termination->signal = WTERMSIG(status);
            }
        }
    }
    pid_ = -1;
    cancelRequested_ = false;
    killEscalated_ = false;
    return true;
}
#endif

bool ProcessRunner::Poll(ProcessTermination* termination) {
#ifndef _WIN32
    if (pid_ <= 0) return false;
    DrainPipes();
    const auto pid = static_cast<pid_t>(pid_);
    if (cancelRequested_ && !killEscalated_) {
        if (std::chrono::steady_clock::now() - cancelRequestedAt_ >= cancelGrace) {
            ForceTerminate();
        } else if (isolateProcessGroup_ && buildControlFd_ < 0) {
            // Do not release the leader PID (also the group ID) until after
            // sending SIGKILL to any group members that ignored SIGTERM.
            const int error = ObserveChild(pid);
            return error != 0 && FinishWait(0, error, termination);
        }
    }
    int status = 0;
    const pid_t result = waitpid(pid, &status, WNOHANG);
    if (result == 0) return false;
    if (result < 0) {
        const int error = errno;
        return error != EINTR && FinishWait(0, error, termination);
    }
    DrainPipes();
    return FinishWait(status, 0, termination);
#else
    (void)termination;
    return false;
#endif
}

} // namespace SpectraLauncher

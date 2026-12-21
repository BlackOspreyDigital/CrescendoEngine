#pragma once

#include <filesystem>
#include <string>

namespace SpectraLauncher {

struct LauncherPaths {
    std::filesystem::path executableDir;
    std::filesystem::path sdkPrefix;
    std::filesystem::path spectraExecutable;
    std::filesystem::path templatesDirectory;
    std::filesystem::path sdkSourceDirectory;
    std::string resolutionError;

    static LauncherPaths Resolve(const std::string& explicitSdkPrefix, const char* argv0 = nullptr);
    static std::filesystem::path DefaultProjectsDirectory();
};

} // namespace SpectraLauncher

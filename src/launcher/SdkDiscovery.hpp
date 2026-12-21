#pragma once

#include <string>
#include <vector>

namespace SpectraLauncher {

enum class SdkSource {
    None,
    Explicit,
    Configured,
    LauncherRelative
};

struct SdkInfo {
    bool valid = false;
    std::string prefix;
    SdkSource source = SdkSource::None;
    std::string error;
    std::string cmakePackagePath;
    std::vector<std::string> availableConfigurations;

    bool HasConfiguration(const std::string& configuration) const;
};

class LauncherSettings {
public:
    static constexpr const char* fileUri = "user://spectra/launcher-settings.toml";

    std::string sdkPrefix;
    std::string buildConfiguration = "Debug";

    bool Load(std::string* error = nullptr);
    bool Save(std::string* error = nullptr) const;
};

SdkInfo ValidateInstalledSdk(const std::string& prefix);
SdkInfo DiscoverInstalledSdk(const std::string& explicitPrefix,
                             const std::string& launcherRelativePrefix,
                             const LauncherSettings& settings);
const char* SdkSourceLabel(SdkSource source);

} // namespace SpectraLauncher

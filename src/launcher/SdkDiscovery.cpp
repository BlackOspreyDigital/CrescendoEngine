#include "SdkDiscovery.hpp"

#include <crescendo/VirtualFileSystem.hpp>
#include "deps/toml.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace SpectraLauncher {
namespace {
namespace fs = std::filesystem;

bool IsExecutableFile(const fs::path& path) {
    std::error_code error;
    if (!fs::is_regular_file(path, error) || error) return false;
#ifndef _WIN32
    return access(path.c_str(), X_OK) == 0;
#else
    return true;
#endif
}

bool DirectoryHasShader(const fs::path& directory) {
    std::error_code error;
    if (!fs::is_directory(directory, error) || error) return false;
    for (fs::directory_iterator it(directory, fs::directory_options::skip_permission_denied, error), end;
         !error && it != end; it.increment(error)) {
        if (it->is_regular_file(error) && it->path().extension() == ".spv") return true;
    }
    return false;
}
} // namespace

bool SdkInfo::HasConfiguration(const std::string& configuration) const {
    for (const auto& available : availableConfigurations) {
        if (available == configuration) return true;
    }
    return false;
}

const char* SdkSourceLabel(SdkSource source) {
    switch (source) {
        case SdkSource::Explicit: return "explicit";
        case SdkSource::Configured: return "configured";
        case SdkSource::LauncherRelative: return "launcher-relative";
        case SdkSource::None: default: return "none";
    }
}

SdkInfo ValidateInstalledSdk(const std::string& prefix) {
    SdkInfo result;
    auto fail = [&](const std::string& message) {
        result.valid = false;
        result.error = message;
        return result;
    };
    if (prefix.empty()) return fail("No installed Crescendo SDK location was selected.");
    const fs::path rawPrefix(prefix);
    if (!rawPrefix.is_absolute()) return fail("Installed Crescendo SDK location must be absolute.");

    const std::string canonical = VirtualFileSystem::CanonicalizePath(prefix);
    if (canonical.empty()) return fail("Installed Crescendo SDK location is invalid.");
    const fs::path root(canonical);
    std::error_code error;
    if (!fs::is_directory(root, error) || error) {
        return fail("Installed Crescendo SDK directory does not exist: " + canonical);
    }
    result.prefix = canonical;

    const fs::path configFile = root / "lib/cmake/Crescendo/CrescendoConfig.cmake";
    const fs::path targetsFile = root / "lib/cmake/Crescendo/CrescendoTargets.cmake";
    if (!fs::is_regular_file(configFile, error) || error) {
        return fail("Installed Crescendo SDK is missing CMake package config: " + configFile.string());
    }
    if (!fs::is_regular_file(targetsFile, error) || error) {
        return fail("Installed Crescendo SDK is missing CMake targets: " + targetsFile.string());
    }
    result.cmakePackagePath = configFile.parent_path().string();

    for (const char* header : {"include/crescendo/SpectraHost.hpp", "include/crescendo/ProjectSession.hpp",
                               "include/crescendo/AssetLoader.hpp", "include/crescendo/IRenderer.hpp"}) {
        const fs::path headerPath = root / header;
        if (!fs::is_regular_file(headerPath, error) || error) {
            return fail("Installed Crescendo SDK is missing public header: " + headerPath.string());
        }
    }

    const fs::path sharedShaders = root / "share/crescendo/shaders";
    const fs::path sharedConf = root / "share/crescendo/conf/engine_settings.toml";
    const fs::path sharedTemplates = root / "share/crescendo/templates";
    if (!DirectoryHasShader(sharedShaders)) {
        return fail("Installed Crescendo SDK is missing runtime shaders: " + sharedShaders.string());
    }
    if (!fs::is_regular_file(sharedConf, error) || error) {
        return fail("Installed Crescendo SDK is missing runtime configuration: " + sharedConf.string());
    }
    if (!fs::is_directory(sharedTemplates, error) || error) {
        return fail("Installed Crescendo SDK is missing installed templates: " + sharedTemplates.string());
    }
    const fs::path spectra = root / "bin/Spectra";
    if (!IsExecutableFile(spectra)) {
        return fail("Installed Crescendo SDK is missing reusable Spectra executable: " + spectra.string());
    }
    if (!DirectoryHasShader(root / "bin/shaders")) {
        return fail("Installed Crescendo SDK is missing Spectra executable runtime shaders: " +
                    (root / "bin/shaders").string());
    }
    if (!fs::is_regular_file(root / "bin/conf/engine_settings.toml", error) || error) {
        return fail("Installed Crescendo SDK is missing Spectra executable configuration: " +
                    (root / "bin/conf/engine_settings.toml").string());
    }

    const char* requiredLibraries[] = {
        "libCrescendoCore.a", "libCrescendoImGui.a", "libCrescendoSpectraHost.a",
        "libJolt.a", "libenet.a", "libozz_animation.a", "libozz_base.a"
    };
    std::string missingLibrary;
    for (const char* configuration : {"Debug", "Release"}) {
        const fs::path libDir = root / "lib/crescendo" / configuration;
        bool complete = true;
        for (const char* library : requiredLibraries) {
            if (!fs::is_regular_file(libDir / library, error) || error) {
                complete = false;
                if (missingLibrary.empty()) missingLibrary = (libDir / library).string();
            }
        }
        if (complete) result.availableConfigurations.emplace_back(configuration);
    }
    if (result.availableConfigurations.empty()) {
        return fail("Installed Crescendo SDK is missing required configuration libraries" +
                    (missingLibrary.empty() ? std::string(".") : ": " + missingLibrary));
    }

    result.valid = true;
    result.error.clear();
    return result;
}

SdkInfo DiscoverInstalledSdk(const std::string& explicitPrefix,
                             const std::string& launcherRelativePrefix,
                             const LauncherSettings& settings) {
    if (!explicitPrefix.empty()) {
        SdkInfo explicitSdk = ValidateInstalledSdk(explicitPrefix);
        explicitSdk.source = SdkSource::Explicit;
        if (!explicitSdk.valid) {
            explicitSdk.error = "Selected SDK is invalid: " + explicitSdk.error;
        }
        return explicitSdk;
    }

    std::string configuredError;
    if (!settings.sdkPrefix.empty()) {
        SdkInfo configuredSdk = ValidateInstalledSdk(settings.sdkPrefix);
        configuredSdk.source = SdkSource::Configured;
        if (configuredSdk.valid) return configuredSdk;
        configuredError = configuredSdk.error;
    }

    std::string relativeError;
    if (!launcherRelativePrefix.empty()) {
        SdkInfo relativeSdk = ValidateInstalledSdk(launcherRelativePrefix);
        relativeSdk.source = SdkSource::LauncherRelative;
        if (relativeSdk.valid) return relativeSdk;
        relativeError = relativeSdk.error;
    }

    SdkInfo result;
    result.valid = false;
    result.source = SdkSource::None;
    result.error = "No valid installed Crescendo SDK was found.";
    if (!configuredError.empty()) result.error += " Configured SDK: " + configuredError;
    if (!relativeError.empty()) result.error += " Launcher-relative SDK: " + relativeError;
    return result;
}

bool LauncherSettings::Load(std::string* error) {
    if (error) error->clear();
    sdkPrefix.clear();
    buildConfiguration = "Debug";

    const auto resolved = VirtualFileSystem::Get().Resolve(fileUri, VirtualFileSystem::Access::Read, false);
    if (!resolved) return true;
    std::error_code filesystemError;
    if (!fs::is_regular_file(resolved.physicalPath, filesystemError)) return true;

    toml::table table;
    try {
        table = toml::parse_file(resolved.physicalPath.string());
    } catch (const toml::parse_error&) {
        if (error) *error = "Launcher settings contain malformed TOML.";
        return false;
    } catch (const std::exception&) {
        if (error) *error = "Launcher settings could not be read.";
        return false;
    }
    if (table["schema_version"].value_or<int64_t>(0) != 1) {
        if (error) *error = "Unsupported launcher settings schema version.";
        return false;
    }
    const std::string storedPrefix = table["sdk_prefix"].value_or(std::string{});
    if (!storedPrefix.empty()) {
        if (!fs::path(storedPrefix).is_absolute()) {
            if (error) *error = "Configured SDK location must be absolute.";
            return false;
        }
        sdkPrefix = storedPrefix;
    }
    const std::string configuration = table["build_configuration"].value_or(std::string{"Debug"});
    if (configuration == "Debug" || configuration == "Release") buildConfiguration = configuration;
    return true;
}

bool LauncherSettings::Save(std::string* error) const {
    if (error) error->clear();
    if (!sdkPrefix.empty() && !fs::path(sdkPrefix).is_absolute()) {
        if (error) *error = "Configured SDK location must be absolute.";
        return false;
    }
    toml::table table;
    table.insert("schema_version", 1);
    table.insert("sdk_prefix", sdkPrefix);
    table.insert("build_configuration", buildConfiguration);
    std::ostringstream output;
    output << table << '\n';

    const auto resolved = VirtualFileSystem::Get().Resolve(fileUri, VirtualFileSystem::Access::Write, true);
    if (!resolved) {
        if (error) *error = "Could not resolve user:// launcher settings path.";
        return false;
    }
    const fs::path target = resolved.physicalPath;
    fs::path temporary = target;
    temporary += ".tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (!file.is_open()) {
            if (error) *error = "Could not open launcher settings temporary file.";
            return false;
        }
        file << output.str();
        file.flush();
        if (!file) {
            if (error) *error = "Could not write launcher settings.";
            return false;
        }
    }
    std::error_code filesystemError;
    fs::rename(temporary, target, filesystemError);
    if (filesystemError) {
        std::error_code removeError;
        fs::remove(temporary, removeError);
        if (error) *error = "Could not replace launcher settings: " + filesystemError.message();
        return false;
    }
    return true;
}

} // namespace SpectraLauncher

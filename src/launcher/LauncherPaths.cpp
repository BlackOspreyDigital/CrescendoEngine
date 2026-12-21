#include "LauncherPaths.hpp"

#include <SDL2/SDL.h>

#include <cstdlib>
#include <fstream>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

namespace SpectraLauncher {
namespace {
namespace fs = std::filesystem;

std::string platformExecutableName(const char* base) {
#ifdef _WIN32
    return std::string(base) + ".exe";
#else
    return std::string(base);
#endif
}

fs::path ReadBuildSourceDirectory(const fs::path& buildDirectory) {
    std::ifstream cache(buildDirectory / "CMakeCache.txt");
    if (!cache.is_open()) return {};
    std::string line;
    constexpr const char* prefix = "CMAKE_HOME_DIRECTORY:INTERNAL=";
    while (std::getline(cache, line)) {
        if (line.rfind(prefix, 0) != 0) continue;
        const fs::path source(line.substr(std::char_traits<char>::length(prefix)));
        std::error_code error;
        const fs::path canonical = fs::weakly_canonical(source, error);
        return error ? source.lexically_normal() : canonical;
    }
    return {};
}

fs::path ResolveDocumentsDirectory() {
#ifdef _WIN32
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &raw))) {
        const fs::path documents(raw);
        CoTaskMemFree(raw);
        return documents;
    }
    if (const char* profile = std::getenv("USERPROFILE")) {
        return fs::path(profile) / "Documents";
    }
    return {};
#else
    const char* homeValue = std::getenv("HOME");
    if (!homeValue || !*homeValue) return {};
    const fs::path home(homeValue);
    if (!home.is_absolute()) return {};

    const char* xdgConfig = std::getenv("XDG_CONFIG_HOME");
    const fs::path configHome = (xdgConfig && fs::path(xdgConfig).is_absolute())
        ? fs::path(xdgConfig) : (home / ".config");
    std::ifstream userDirs(configHome / "user-dirs.dirs");
    std::string line;
    while (std::getline(userDirs, line)) {
        const auto first = line.find_first_not_of(" \t");
        if (first == std::string::npos) continue;
        if (line.compare(first, 17, "XDG_DOCUMENTS_DIR") != 0) continue;
        const auto equals = line.find('=', first);
        if (equals == std::string::npos) continue;
        std::string value = line.substr(equals + 1);
        const auto last = value.find_last_not_of(" \t\r");
        if (last == std::string::npos) continue;
        value.erase(last + 1);
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
            value = value.substr(1, value.size() - 2);
        }
        const std::string homeToken = "$HOME";
        const auto homePosition = value.find(homeToken);
        if (homePosition != std::string::npos) {
            value.replace(homePosition, homeToken.size(), home.string());
        } else if (value.rfind("~/", 0) == 0) {
            value = (home / value.substr(2)).string();
        }
        fs::path documents(value);
        if (documents.is_absolute()) return documents;
    }
    return home / "Documents";
#endif
}

void PopulateInstalledPaths(LauncherPaths& paths) {
    paths.templatesDirectory = paths.sdkPrefix / "share" / "crescendo" / "templates";
    paths.sdkSourceDirectory = ReadBuildSourceDirectory(paths.sdkPrefix);
}
}

LauncherPaths LauncherPaths::Resolve(const std::string& explicitSdkPrefix, const char* argv0) {
    LauncherPaths result;

    if (!explicitSdkPrefix.empty()) {
        fs::path prefix(explicitSdkPrefix);
        if (!prefix.is_absolute()) {
            result.resolutionError = "--sdk-prefix must be an absolute path.";
            return result;
        }
        std::error_code ec;
        result.sdkPrefix = fs::weakly_canonical(prefix, ec);
        if (ec) result.sdkPrefix = prefix.lexically_normal();
        result.spectraExecutable = result.sdkPrefix / "bin" / platformExecutableName("Spectra");
        PopulateInstalledPaths(result);
        return result;
    }

    if (char* base = SDL_GetBasePath()) {
        result.executableDir = fs::path(base).lexically_normal();
        SDL_free(base);
    } else if (argv0 && *argv0) {
        std::error_code ec;
        fs::path executable = fs::weakly_canonical(fs::path(argv0), ec);
        if (ec) executable = fs::absolute(fs::path(argv0), ec);
        if (!ec) result.executableDir = executable.parent_path();
    }

    if (result.executableDir.empty()) {
        result.resolutionError = "Could not determine the SpectraLauncher executable directory.";
        return result;
    }

    std::error_code ec;
    result.executableDir = fs::weakly_canonical(result.executableDir, ec);
    if (ec) result.executableDir = result.executableDir.lexically_normal();

    result.sdkPrefix = result.executableDir.filename() == "bin"
        ? result.executableDir.parent_path()
        : result.executableDir;
    result.spectraExecutable = result.executableDir / platformExecutableName("Spectra");
    PopulateInstalledPaths(result);
    return result;
}

std::filesystem::path LauncherPaths::DefaultProjectsDirectory() {
    const fs::path documents = ResolveDocumentsDirectory();
    if (documents.empty()) return {};
    return documents / "CrescendoProjects";
}

} // namespace SpectraLauncher

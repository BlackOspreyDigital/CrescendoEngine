#include "launcher/LauncherPaths.hpp"
#include "launcher/ProcessRunner.hpp"
#include "launcher/ProjectManifest.hpp"
#include "launcher/RecentProjects.hpp"

#include <crescendo/VirtualFileSystem.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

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

void writeText(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
}

void writeProject(const fs::path& root, const std::string& name, const std::string& startup,
                  const std::string& startupBody = "{\"SceneName\":\"Main\",\"Entities\":[]}",
                  bool createStartup = true) {
    writeText(root / "project.crescendo",
        "[Project]\n"
        "name = \"" + name + "\"\n" +
        (startup.empty() ? std::string() : "startup_scene = \"" + startup + "\"\n"));
    if (createStartup && !startup.empty() &&
        startup.find("..") == std::string::npos && startup.find("://") == std::string::npos) {
        writeText(root / startup, startupBody);
    }
}

void seedRecentFile(const std::string& text) {
    const auto resolved = VirtualFileSystem::Get().Resolve(
        RecentProjectStore::fileUri, VirtualFileSystem::Access::Write, true);
    if (!resolved) return;
    std::ofstream file(resolved.physicalPath, std::ios::binary | std::ios::trunc);
    file << text;
}
}

int main() {
    const fs::path tempRoot = fs::temp_directory_path() /
        ("crescendo_launcher_test_" + std::to_string(static_cast<long long>(
            std::chrono::steady_clock::now().time_since_epoch().count())));
    const fs::path configHome = tempRoot / "config";
    const fs::path cacheHome = tempRoot / "cache";
    fs::create_directories(configHome);
    fs::create_directories(cacheHome);
    setenv("XDG_CONFIG_HOME", configHome.c_str(), 1);
    setenv("XDG_CACHE_HOME", cacheHome.c_str(), 1);

    const fs::path projectA = tempRoot / "Project With Spaces";
    writeProject(projectA, "Spaces Project", "scenes/main.json");
    const fs::path projectNoScene = tempRoot / "No Startup Scene";
    writeProject(projectNoScene, "No Scene", "");
    const fs::path projectBadSyntax = tempRoot / "Bad Syntax";
    writeProject(projectBadSyntax, "Bad", "scenes/main.json");
    writeText(projectBadSyntax / "project.crescendo", "[Project\nname = broken");
    const fs::path projectMissingScene = tempRoot / "Missing Scene";
    writeProject(projectMissingScene, "Missing Scene", "scenes/missing.json", "", false);
    const fs::path projectEscape = tempRoot / "Escaping Scene";
    writeProject(projectEscape, "Escape", "project://../outside.json");

    const ProjectInspection inspectionA = InspectProject(projectA.string());
    expect(inspectionA.valid && inspectionA.directoryExists && inspectionA.manifestExists &&
           inspectionA.startupSceneExists && inspectionA.name == "Spaces Project" &&
           inspectionA.startupScene == "scenes/main.json",
        "manifest inspection accepts valid project with spaces");
    expect(!InspectProject((tempRoot / "Missing Project").string()).valid,
        "manifest inspection rejects missing project directory");
    expect(!InspectProject(projectBadSyntax.string()).valid,
        "manifest inspection rejects malformed project.crescendo syntax");
    expect(!InspectProject(projectMissingScene.string()).valid,
        "manifest inspection rejects missing required startup scene");
    expect(!InspectProject(projectEscape.string()).valid,
        "manifest inspection rejects startup scene containment escape");
    const ProjectInspection inspectionNoScene = InspectProject(projectNoScene.string());
    expect(inspectionNoScene.valid && !inspectionNoScene.hasStartupScene,
        "manifest inspection accepts project without startup scene");

    RecentProjectStore store;
    store.Load();
    expect(store.Entries().empty(), "recent store starts empty when metadata is absent");
    expect(store.MarkOpened(projectA.string(), inspectionA, 100), "mark opened persists entry");
    expect(store.Entries().size() == 1 && store.Entries()[0].lastOpenedUnix == 100 &&
           !store.Entries()[0].pinned,
        "marked project records canonical entry and timestamp");
    expect(store.MarkOpened(projectA.string(), inspectionA, 200), "mark opened updates existing entry");
    expect(store.Entries().size() == 1 && store.Entries()[0].lastOpenedUnix == 200,
        "duplicate project paths are prevented");
    expect(store.TogglePin(projectA.string()), "pin toggles and persists");
    expect(store.Entries().size() == 1 && store.Entries()[0].pinned,
        "pinned state is recorded");

    RecentProjectStore reloaded;
    reloaded.Load();
    expect(reloaded.Entries().size() == 1 &&
           reloaded.Entries()[0].path == inspectionA.projectRoot &&
           reloaded.Entries()[0].lastOpenedUnix == 200 &&
           reloaded.Entries()[0].pinned,
        "recent metadata survives restart");

    const fs::path missingProject = tempRoot / "Gone Project";
    const ProjectInspection missingInspection = InspectProject(missingProject.string());
    expect(reloaded.MarkOpened(missingProject.string(), missingInspection, 300),
        "missing project entry can be retained for indicator");
    expect(reloaded.Entries().size() == 2 &&
           reloaded.Entries()[1].inspection.directoryExists == false,
        "missing project keeps missing indicator");
    expect(reloaded.TogglePin(projectA.string()), "pinned project toggles back");
    expect(reloaded.Remove(missingProject.string()), "recent entry can be removed");
    expect(fs::exists(projectA / "project.crescendo"),
        "removing a different recent entry preserves project files");
    expect(reloaded.Remove(projectA.string()), "recent entry removal succeeds");
    expect(fs::exists(projectA / "project.crescendo"),
        "removing recent entry never deletes project files");

    for (int i = 0; i < 35; ++i) {
        const fs::path capped = tempRoot / ("Cap Project " + std::to_string(i));
        expect(reloaded.MarkOpened(capped.string(), ProjectInspection{}, 1000 + i),
            "bulk recent persistence entry");
    }
    expect(reloaded.Entries().size() == RecentProjectStore::maxUnpinnedEntries,
        "recent store caps unpinned entries at 30");
    expect(reloaded.TogglePin(reloaded.Entries().front().path), "another pinned entry can be added");

    seedRecentFile("schema_version = 1\n[[projects]\n");
    RecentProjectStore malformed;
    malformed.Load();
    expect(malformed.Entries().empty() && !malformed.LastError().empty(),
        "malformed recent metadata loads gracefully as empty");
    expect(malformed.MarkOpened(projectA.string(), inspectionA, 400),
        "malformed recent metadata can be replaced with valid metadata");

    ProcessRunner runner;
    const ProcessLaunchResult missingLaunch = runner.Launch(tempRoot / "MissingSpectra", {});
    expect(!missingLaunch.launched && !missingLaunch.error.empty(),
        "process runner reports nonexistent executable launch failure");
    const ProcessLaunchResult trueLaunch = runner.Launch("/bin/true", {});
    expect(trueLaunch.launched && trueLaunch.pid > 0, "process runner launches real executable");
    ProcessTermination termination;
    bool ended = false;
    for (int i = 0; i < 200 && !ended; ++i) {
        ended = runner.Poll(&termination);
        if (!ended) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    expect(ended && termination.exited && !termination.signaled && termination.exitCode == 0,
        "process runner reaps exited child without blocking");

    const LauncherPaths explicitPaths = LauncherPaths::Resolve(
        (tempRoot / "Prefix With Spaces").string(), nullptr);
    expect(explicitPaths.resolutionError.empty() &&
           explicitPaths.spectraExecutable.filename() == "Spectra" &&
           explicitPaths.spectraExecutable.parent_path().filename() == "bin",
        "explicit SDK prefix resolves installed Spectra path");
    expect(explicitPaths.templatesDirectory.filename() == "templates" &&
           explicitPaths.templatesDirectory.parent_path().filename() == "crescendo",
        "installed template directory resolves relative to SDK prefix");

    const fs::path home = tempRoot / "home";
    fs::create_directories(home);
    setenv("HOME", home.c_str(), 1);
    writeText(configHome / "user-dirs.dirs", "XDG_DOCUMENTS_DIR=\"$HOME/My Documents\"\n");
    expect(LauncherPaths::DefaultProjectsDirectory() == home / "My Documents" / "CrescendoProjects",
        "portable Documents directory honors XDG user-dirs configuration");
    writeText(configHome / "user-dirs.dirs", "XDG_DOCUMENTS_DIR=\"not-absolute\"\n");
    expect(LauncherPaths::DefaultProjectsDirectory() == home / "Documents" / "CrescendoProjects",
        "portable Documents directory falls back to HOME/Documents");

    std::error_code cleanupError;
    fs::remove_all(tempRoot, cleanupError);
    std::cout << (failures == 0 ? "All launcher tests passed.\n" : "Launcher tests failed.\n");
    return failures == 0 ? 0 : 1;
}

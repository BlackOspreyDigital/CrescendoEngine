#include "ProjectManifest.hpp"

#include <crescendo/VirtualFileSystem.hpp>
#include "deps/toml.hpp"

#include <filesystem>
#include <string>

namespace SpectraLauncher {
namespace {
namespace fs = std::filesystem;

ProjectInspection fail(ProjectInspection result, const std::string& status) {
    result.valid = false;
    result.status = status;
    return result;
}
}

ProjectInspection InspectProject(const std::string& projectRoot) {
    ProjectInspection result;
    if (projectRoot.empty()) {
        return fail(result, "Project path is empty.");
    }

    fs::path rawRoot(projectRoot);
    if (!rawRoot.is_absolute()) {
        return fail(result, "Project path must be absolute.");
    }

    const std::string canonicalRoot = VirtualFileSystem::CanonicalizeProjectRoot(projectRoot);
    if (canonicalRoot.empty()) {
        return fail(result, "Project path is invalid.");
    }
    result.projectRoot = canonicalRoot;

    std::error_code error;
    if (!fs::is_directory(canonicalRoot, error)) {
        return fail(result, "Missing project directory.");
    }
    result.directoryExists = true;

    std::string referenceError;
    const auto manifest = VirtualFileSystem::ResolveProjectReferenceForRoot(
        canonicalRoot, "project://project.crescendo", &referenceError);
    if (!manifest) {
        return fail(result, "Missing or invalid project.crescendo reference.");
    }
    if (!fs::is_regular_file(manifest.physicalPath, error)) {
        return fail(result, "Missing project.crescendo.");
    }
    result.manifestExists = true;
    result.manifestPath = manifest.physicalPath.string();

    toml::table parsed;
    try {
        parsed = toml::parse_file(result.manifestPath);
    } catch (const toml::parse_error&) {
        return fail(result, "Invalid project.crescendo syntax.");
    } catch (const std::exception&) {
        return fail(result, "Could not read project.crescendo.");
    }

    const std::string manifestName = parsed["Project"]["name"].value_or(std::string{});
    result.name = manifestName.empty() ? fs::path(canonicalRoot).filename().string() : manifestName;
    result.startupScene = parsed["Project"]["startup_scene"].value_or(std::string{});

    if (result.startupScene.empty()) {
        result.valid = true;
        result.status = "Ready (no startup scene)";
        return result;
    }

    result.hasStartupScene = true;
    const auto scene = VirtualFileSystem::ResolveProjectReferenceForRoot(
        canonicalRoot, result.startupScene, &referenceError);
    if (!scene) {
        return fail(result, "Startup scene escapes project root or has an invalid reference.");
    }
    if (!fs::is_regular_file(scene.physicalPath, error)) {
        return fail(result, "Startup scene not found: " + result.startupScene);
    }

    result.startupSceneExists = true;
    result.startupScenePath = scene.physicalPath.string();
    result.valid = true;
    result.status = "Ready";
    return result;
}

} // namespace SpectraLauncher

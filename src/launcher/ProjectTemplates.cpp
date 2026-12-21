#include "ProjectTemplates.hpp"

#include <crescendo/VirtualFileSystem.hpp>
#include "deps/toml.hpp"

#include <filesystem>
#include <set>
#include <string>

namespace SpectraLauncher {
namespace {
namespace fs = std::filesystem;

bool fail(std::string* error, const std::string& message) {
    if (error) *error = message;
    return false;
}

bool safeTemplateId(const std::string& id) {
    if (id.empty()) return false;
    for (const char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}
}

bool ValidateRelativeTemplatePath(const std::string& path, std::string* error) {
    if (path.empty()) return fail(error, "Template path is empty.");
    if (path.find('\0') != std::string::npos) return fail(error, "Template path contains NUL.");
    if (path.find('\\') != std::string::npos) return fail(error, "Template path contains a backslash.");
    const fs::path relative(path);
    if (relative.is_absolute() || relative.has_root_name() || relative.has_root_directory()) {
        return fail(error, "Template paths must be relative.");
    }
    for (const auto& component : relative) {
        const std::string part = component.string();
        if (part.empty() || part == "." || part == "..") {
            return fail(error, "Template path contains traversal or empty components.");
        }
    }
    return true;
}

bool LoadProjectTemplates(const std::filesystem::path& templatesRoot,
                          std::vector<ProjectTemplate>& templates,
                          std::string* error) {
    templates.clear();
    if (error) error->clear();
    if (templatesRoot.empty()) return fail(error, "Template directory is not configured.");
    if (!templatesRoot.is_absolute()) return fail(error, "Template directory must be absolute.");

    std::error_code filesystemError;
    const fs::path canonicalRoot = fs::weakly_canonical(templatesRoot, filesystemError);
    if (filesystemError || !fs::is_directory(canonicalRoot, filesystemError) || filesystemError) {
        return fail(error, "Template directory was not found: " + templatesRoot.string());
    }

    const fs::path manifestPath = canonicalRoot / "manifest.toml";
    if (!fs::is_regular_file(manifestPath, filesystemError) || filesystemError) {
        return fail(error, "Template manifest is missing: " + manifestPath.string());
    }

    toml::table manifest;
    try {
        manifest = toml::parse_file(manifestPath.string());
    } catch (const toml::parse_error&) {
        return fail(error, "Template manifest contains invalid TOML syntax.");
    } catch (const std::exception&) {
        return fail(error, "Template manifest could not be read.");
    }

    const int64_t schema = manifest["schema_version"].value_or<int64_t>(0);
    if (schema != 1) return fail(error, "Unsupported template manifest schema version.");
    const auto* entries = manifest["templates"].as_array();
    if (!entries) return fail(error, "Template manifest has no templates array.");

    std::set<std::string> seenIds;
    for (const auto& node : *entries) {
        const auto* entry = node.as_table();
        if (!entry) return fail(error, "Template manifest contains a non-table entry.");
        const std::string id = (*entry)["id"].value_or(std::string{});
        const std::string relativePath = (*entry)["path"].value_or(std::string{});
        if (!safeTemplateId(id)) return fail(error, "Template manifest contains an invalid template id.");
        if (!seenIds.insert(id).second) return fail(error, "Duplicate template id: " + id);
        std::string pathError;
        if (!ValidateRelativeTemplatePath(relativePath, &pathError)) {
            return fail(error, "Invalid template path for '" + id + "': " + pathError);
        }

        const fs::path rawTemplateDirectory = canonicalRoot / fs::path(relativePath);
        const fs::path templateDirectory = fs::weakly_canonical(rawTemplateDirectory, filesystemError);
        if (filesystemError ||
            !VirtualFileSystem::IsPathContained(canonicalRoot.string(), templateDirectory.string()) ||
            templateDirectory == canonicalRoot ||
            !fs::is_directory(templateDirectory, filesystemError) || filesystemError) {
            return fail(error, "Template directory escapes the installed template root: " + id);
        }

        const fs::path descriptorPath = templateDirectory / "template.toml";
        if (!fs::is_regular_file(descriptorPath, filesystemError) || filesystemError) {
            return fail(error, "Template descriptor is missing for: " + id);
        }
        toml::table descriptor;
        try {
            descriptor = toml::parse_file(descriptorPath.string());
        } catch (const toml::parse_error&) {
            return fail(error, "Template descriptor contains invalid TOML syntax: " + id);
        } catch (const std::exception&) {
            return fail(error, "Template descriptor could not be read: " + id);
        }
        if (descriptor["schema_version"].value_or<int64_t>(0) != 1) {
            return fail(error, "Unsupported template schema version for: " + id);
        }
        if (descriptor["id"].value_or(std::string{}) != id) {
            return fail(error, "Template id does not match its manifest entry: " + id);
        }

        ProjectTemplate parsed;
        parsed.id = id;
        parsed.version = descriptor["version"].value_or(std::string{});
        if (parsed.version.empty()) {
            return fail(error, "Template has no version: " + id);
        }
        const auto* capabilities = descriptor["required_capabilities"].as_array();
        if (!capabilities) {
            return fail(error, "Template has no required_capabilities array: " + id);
        }
        for (const auto& capabilityNode : *capabilities) {
            const std::string capability = capabilityNode.value_or(std::string{});
            if (capability.empty()) {
                return fail(error, "Template contains an empty required capability: " + id);
            }
            parsed.requiredCapabilities.push_back(capability);
        }
        parsed.displayName = descriptor["display_name"].value_or(std::string{});
        if (parsed.displayName.empty()) parsed.displayName = id;
        parsed.description = descriptor["description"].value_or(std::string{});
        parsed.startupScene = descriptor["startup_scene"].value_or(std::string{});
        if (!ValidateRelativeTemplatePath(parsed.startupScene, &pathError)) {
            return fail(error, "Invalid startup scene path for template '" + id + "': " + pathError);
        }
        parsed.directory = templateDirectory;

        if (const auto* directories = descriptor["directories"].as_array()) {
            std::set<std::string> seenDirectories;
            for (const auto& directoryNode : *directories) {
                const std::string directory = directoryNode.value_or(std::string{});
                if (!ValidateRelativeTemplatePath(directory, &pathError)) {
                    return fail(error, "Invalid template directory entry for '" + id + "': " + pathError);
                }
                if (!seenDirectories.insert(directory).second) {
                    return fail(error, "Duplicate template directory entry for '" + id + "': " + directory);
                }
                parsed.directories.push_back(directory);
            }
        }

        const auto* files = descriptor["files"].as_array();
        if (!files || files->empty()) return fail(error, "Template has no file mappings: " + id);
        std::set<std::string> seenOutputs;
        for (const auto& fileNode : *files) {
            const auto* fileTable = fileNode.as_table();
            if (!fileTable) return fail(error, "Template file mapping is not a table for: " + id);
            TemplateFile mapping;
            mapping.source = (*fileTable)["source"].value_or(std::string{});
            mapping.output = (*fileTable)["output"].value_or(std::string{});
            if (!ValidateRelativeTemplatePath(mapping.source, &pathError)) {
                return fail(error, "Invalid template source path for '" + id + "': " + pathError);
            }
            if (!ValidateRelativeTemplatePath(mapping.output, &pathError)) {
                return fail(error, "Invalid template output path for '" + id + "': " + pathError);
            }
            if (!seenOutputs.insert(mapping.output).second) {
                return fail(error, "Duplicate template output path for '" + id + "': " + mapping.output);
            }

            const fs::path sourcePath = templateDirectory / fs::path(mapping.source);
            if (fs::is_symlink(sourcePath, filesystemError) && !filesystemError) {
                return fail(error, "Template source symlinks are not allowed: " + mapping.source);
            }
            const fs::path canonicalSource = fs::weakly_canonical(sourcePath, filesystemError);
            if (filesystemError ||
                !VirtualFileSystem::IsPathContained(templateDirectory.string(), canonicalSource.string()) ||
                !fs::is_regular_file(canonicalSource, filesystemError) || filesystemError) {
                return fail(error, "Template source file is missing or escapes the template directory: " + mapping.source);
            }
            parsed.files.push_back(std::move(mapping));
        }

        if (!seenOutputs.count(parsed.startupScene)) {
            return fail(error, "Template startup scene is not one of its generated files: " + id);
        }
        templates.push_back(std::move(parsed));
    }

    if (templates.empty()) return fail(error, "No installed project templates were found.");
    return true;
}

} // namespace SpectraLauncher

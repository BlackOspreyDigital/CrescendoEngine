#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace SpectraLauncher {

struct TemplateFile {
    std::string source;
    std::string output;
};

struct ProjectTemplate {
    std::string id;
    std::string version;
    std::string displayName;
    std::string description;
    std::string startupScene;
    std::vector<std::string> requiredCapabilities;
    std::filesystem::path directory;
    std::vector<std::string> directories;
    std::vector<TemplateFile> files;
};

bool ValidateRelativeTemplatePath(const std::string& path, std::string* error = nullptr);
bool LoadProjectTemplates(const std::filesystem::path& templatesRoot,
                          std::vector<ProjectTemplate>& templates,
                          std::string* error = nullptr);

} // namespace SpectraLauncher

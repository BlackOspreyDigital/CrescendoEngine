#pragma once

#include <string>

namespace SpectraLauncher {

struct ProjectInspection {
    bool directoryExists = false;
    bool manifestExists = false;
    bool valid = false;
    bool hasStartupScene = false;
    bool startupSceneExists = false;

    std::string projectRoot;
    std::string manifestPath;
    std::string name;
    std::string startupScene;
    std::string startupScenePath;
    std::string status;
};

ProjectInspection InspectProject(const std::string& projectRoot);

} // namespace SpectraLauncher

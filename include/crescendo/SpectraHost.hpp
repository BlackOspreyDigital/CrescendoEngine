#pragma once

#include <string>
#include <crescendo/ProjectSession.hpp>

namespace Crescendo {
struct SpectraHostOptions {
    int windowWidth = 1920;
    int windowHeight = 1080;
    // Empty keeps the existing default/derived title policy.
    std::string windowTitle;
    // Preserve the existing project.crescendo startup_scene policy by default.
    bool loadProjectStartupScene = true;
};
}

int RunSpectra(int argc, char* argv[], Crescendo::ProjectSessionFactory projectFactory = nullptr);
int RunSpectra(int argc, char* argv[], Crescendo::ProjectSessionFactory projectFactory,
               const Crescendo::SpectraHostOptions& options);

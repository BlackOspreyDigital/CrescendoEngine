#pragma once

#include <filesystem>
#include <string>

namespace SpectraLauncher {

enum class ProjectTextureFilter {
    Linear,
    Nearest
};

struct ProjectRenderingConfig {
    ProjectTextureFilter textureFilter = ProjectTextureFilter::Linear;
    ProjectTextureFilter mipFilter = ProjectTextureFilter::Linear;
    int shadowAtlasResolution = 2048;
    float rectangleShadowDistance = 150.0f;
    float rectangleShadowEdgeBlend = 0.5f;
    bool retroEnabled = false;
    int retroRenderHeight = 360;
    bool retroNearestUpscaling = true;
    bool retroOrderedDither = true;
    bool retroQuantize5Bit = true;
};

struct NewProjectRequest {
    std::string displayName;
    std::string identifier;
    std::string location;
    std::string templateId = "blank";
    ProjectRenderingConfig rendering;
};

struct ProjectGenerationResult {
    bool success = false;
    std::string projectRoot;
    std::string error;
};

class ProjectGenerator {
public:
    static bool IsValidIdentifier(const std::string& identifier, std::string* error = nullptr);
    static std::string DeriveIdentifier(const std::string& displayName);

    static ProjectGenerationResult Generate(const NewProjectRequest& request,
                                             const std::filesystem::path& templatesRoot,
                                             const std::filesystem::path& sdkPrefix,
                                             const std::filesystem::path& sdkSourceDirectory);
};

} // namespace SpectraLauncher

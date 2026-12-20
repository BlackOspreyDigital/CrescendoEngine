#pragma once

#include <string>
#include <glm/glm.hpp>

namespace Crescendo {

    struct ProjectLaunchSettings {
        std::string name;
        std::string startupScene;
    };

    enum class TextureFilter { Linear, Nearest };

    struct TextureFiltering {
        TextureFilter texture = TextureFilter::Linear;
        TextureFilter mip = TextureFilter::Linear;
    };

    struct RetroRenderingSettings {
        bool enabled = false;
        int renderHeight = 360;
        bool nearestUpscaling = true;
        bool orderedDither = true;
        bool quantize5Bit = true;
    };

    struct ShadowSettings {
        int atlasResolution = 2048;
        float rectangleDistance = 150.0f;
        float rectangleEdgeBlend = 0.5f;
    };

    // This struct holds the data we will read/write
    struct EngineConfig {
        //Graphics Settings
        int msaaSamples = 4;
        bool enableSSAO = true;
        bool enableSSR  = true;

        float shadowBiasConstant = 0.015f;
        float shadowBiasSlope = 1.75f;
        float cascadeSplitLambda = 0.95f;
        float shadowDistance = 150.0f;

        glm::vec3 sunColor = glm::vec3(1.0f, 0.95f, 0.9f);
        float sunIntensity = 5.0f;
    };

    class ConfigManager {
    public:
        // Load settings from file
        static EngineConfig loadConfig(const std::string& filepath);

        // save current settings to file
        static void SaveConfig(const EngineConfig& config, const std::string& filepath);

        static ProjectLaunchSettings loadProjectLaunch(const std::string& projectRoot);
        static TextureFiltering loadTextureFiltering(const std::string& projectRoot);
        static bool saveTextureFiltering(const std::string& projectRoot, TextureFiltering filtering);
        static ShadowSettings loadShadowSettings(const std::string& projectRoot, float defaultDistance);
        static bool saveShadowSettings(const std::string& projectRoot, const ShadowSettings& shadows);
        static RetroRenderingSettings loadRetroRendering(const std::string& projectRoot);
        static bool saveRetroRendering(const std::string& projectRoot, const RetroRenderingSettings& settings);
    };
}
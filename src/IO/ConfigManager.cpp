#include "ConfigManager.hpp"
#include "ConfigManagerDetail.hpp"
#include "IO/VirtualFileSystem.hpp"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string_view>

namespace Crescendo {
    namespace ConfigManagerDetail {
        toml::table readProjectConfig(const std::string& projectRoot) {
            if (projectRoot.empty() || !VirtualFileSystem::Get().HasProject()) return {};
            const auto path = VirtualFileSystem::Get().ResolveReadPath(projectConfigUri);
            if (path.empty()) return {};
            std::error_code error;
            if (!std::filesystem::exists(path, error) && !error) return {};
            return toml::parse_file(path.string());
        }
    }

    namespace {
        using ConfigManagerDetail::projectConfigUri;
        using ConfigManagerDetail::readProjectConfig;

        TextureFilter readFilter(const toml::node* value) {
            return value && value->value_or(std::string_view{}) == "nearest"
                ? TextureFilter::Nearest : TextureFilter::Linear;
        }
    }

    ProjectLaunchSettings ConfigManager::loadProjectLaunch(const std::string& projectRoot) {
        if (projectRoot.empty()) return {};
        try {
            const auto project = readProjectConfig(projectRoot);
            return {project["Project"]["name"].value_or(std::string{}),
                    project["Project"]["startup_scene"].value_or(std::string{})};
        } catch (const toml::parse_error& err) {
            std::cerr << "[Config] Could not read " << projectConfigUri << ": " << err.description() << '\n';
            return {};
        }
    }

    TextureFiltering ConfigManager::loadTextureFiltering(const std::string& projectRoot) {
        try {
            const auto project = readProjectConfig(projectRoot);
            if (const auto* rendering = project["Rendering"].as_table()) {
                return {readFilter(rendering->get("texture_filter")), readFilter(rendering->get("mip_filter"))};
            }
        } catch (const toml::parse_error& err) {
            std::cerr << "[Config] Could not read " << projectConfigUri << ": " << err.description() << '\n';
        }
        return {};
    }

    ShadowSettings ConfigManager::loadShadowSettings(const std::string& projectRoot, float defaultDistance) {
        ShadowSettings settings;
        settings.rectangleDistance = defaultDistance;
        if (projectRoot.empty()) return settings;
        try {
            const auto project = readProjectConfig(projectRoot);
            const auto rendering = project["Rendering"];
            const int resolution = rendering["shadow_atlas_resolution"].value_or(settings.atlasResolution);
            if (resolution == 1024 || resolution == 2048 || resolution == 4096) settings.atlasResolution = resolution;
            settings.rectangleDistance = std::clamp(rendering["rectangle_shadow_distance"].value_or(defaultDistance), 1.0f, 1000.0f);
            settings.rectangleEdgeBlend = std::clamp(rendering["rectangle_shadow_edge_blend"].value_or(settings.rectangleEdgeBlend), 0.0f, 0.5f);
        } catch (const toml::parse_error& err) {
            std::cerr << "[Config] Could not read " << projectConfigUri << ": " << err.description() << '\n';
        }
        return settings;
    }

    RetroRenderingSettings ConfigManager::loadRetroRendering(const std::string& projectRoot) {
        RetroRenderingSettings settings;
        if (projectRoot.empty()) return settings;
        try {
            const auto project = readProjectConfig(projectRoot);
            const auto retro = project["Rendering"]["Retro"];
            settings.enabled = retro["enabled"].value_or(settings.enabled);
            settings.renderHeight = std::clamp(retro["render_height"].value_or(settings.renderHeight), 120, 1080);
            settings.nearestUpscaling = retro["nearest_upscaling"].value_or(settings.nearestUpscaling);
            settings.orderedDither = retro["ordered_dither"].value_or(settings.orderedDither);
            settings.quantize5Bit = retro["quantize_5bit"].value_or(settings.quantize5Bit);
        } catch (const toml::parse_error& err) {
            std::cerr << "[Config] Could not read " << projectConfigUri << ": " << err.description() << '\n';
        }
        return settings;
    }

    EngineConfig ConfigManager::loadConfig(const std::string& filepath) {
        EngineConfig config; // start with defaults defined in struct

        try {
            // parse the file
            toml::table tbl = toml::parse_file(filepath);

            // read graphics
            config.msaaSamples = tbl["Graphics"]["msaa_samples"].value_or(config.msaaSamples);
            config.enableSSAO  = tbl["Graphics"]["enable_ssao"].value_or(config.enableSSAO);
            config.enableSSR   = tbl["Graphics"]["enable_ssr"].value_or(config.enableSSR);

            // read shadows
            config.shadowBiasConstant = tbl["Shadows"]["bias_constant"].value_or(config.shadowBiasConstant);
            config.shadowBiasSlope    = tbl["Shadows"]["bias_slope"].value_or(config.shadowBiasSlope);
            config.shadowDistance     = tbl["Shadows"]["shadow_distance"].value_or(config.shadowDistance);
            config.cascadeSplitLambda = tbl["Shadows"]["cascade_split"].value_or(config.cascadeSplitLambda);

            // read sun colors
            if (auto sunArr = tbl["Environment"]["sun_color"].as_array()) {
                config.sunColor.r = sunArr->get(0)->value_or(config.sunColor.r);
                config.sunColor.g = sunArr->get(1)->value_or(config.sunColor.g);
                config.sunColor.b = sunArr->get(2)->value_or(config.sunColor.b);
            }
            config.sunIntensity = tbl["Environment"]["sun_intensity"].value_or(config.sunIntensity);

            std::cout << "[Config] Successfully loaded: " << filepath << std::endl;
        }
        catch (const toml::parse_error& err) {
            std::cerr << "[Config] Parse error or file not found. Using defaults. " << err.description() << std::endl;
        }

        return config;
    }
}
#include "ConfigManager.hpp"
#include <iostream>
#include <fstream>
#include <filesystem>
#include <sstream>
#include <string_view>
#include <algorithm>

#include "IO/VirtualFileSystem.hpp"
#include "deps/toml.hpp"

namespace Crescendo {
    namespace {
        constexpr std::string_view projectConfigUri = "project://project.crescendo";

        toml::table readProjectConfig(const std::string& projectRoot) {
            if (projectRoot.empty() || !VirtualFileSystem::Get().HasProject()) return {};
            const auto path = VirtualFileSystem::Get().ResolveReadPath(projectConfigUri);
            if (path.empty()) return {};
            std::error_code error;
            if (!std::filesystem::exists(path, error) && !error) return {};
            return toml::parse_file(path.string());
        }

        TextureFilter readFilter(const toml::node* value) {
            return value && value->value_or(std::string_view{}) == "nearest"
                ? TextureFilter::Nearest : TextureFilter::Linear;
        }

        const char* filterName(TextureFilter filter) {
            return filter == TextureFilter::Nearest ? "nearest" : "linear";
        }

        template<class Edit>
        bool editProjectRendering(const std::string& projectRoot, Edit edit) {
            if (projectRoot.empty() || !VirtualFileSystem::Get().HasProject()) return false;
            try {
                auto project = readProjectConfig(projectRoot);
                auto* rendering = project["Rendering"].as_table();
                if (!rendering) {
                    if (project.contains("Rendering")) return false;
                    rendering = project.insert("Rendering", toml::table{}).first->second.as_table();
                }
                edit(*rendering);
                std::ostringstream output;
                output << project << '\n';
                const std::string bytes = output.str();
                return VirtualFileSystem::Get().WriteFile(projectConfigUri, bytes.data(), bytes.size());
            } catch (const toml::parse_error& err) {
                std::cerr << "[Config] Could not update " << projectConfigUri << ": " << err.description() << '\n';
                return false;
            }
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

    bool ConfigManager::saveTextureFiltering(const std::string& projectRoot, TextureFiltering filtering) {
        return editProjectRendering(projectRoot, [&](toml::table& rendering) {
            rendering.insert_or_assign("texture_filter", filterName(filtering.texture));
            rendering.insert_or_assign("mip_filter", filterName(filtering.mip));
        });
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

    bool ConfigManager::saveShadowSettings(const std::string& projectRoot, const ShadowSettings& shadows) {
        return editProjectRendering(projectRoot, [&](toml::table& rendering) {
            rendering.insert_or_assign("shadow_atlas_resolution", shadows.atlasResolution);
            rendering.insert_or_assign("rectangle_shadow_distance", shadows.rectangleDistance);
            rendering.insert_or_assign("rectangle_shadow_edge_blend", shadows.rectangleEdgeBlend);
        });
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

    bool ConfigManager::saveRetroRendering(const std::string& projectRoot, const RetroRenderingSettings& settings) {
        if (projectRoot.empty()) return false;
        return editProjectRendering(projectRoot, [&](toml::table& rendering) {
            if (!rendering["Retro"].is_table()) rendering.insert_or_assign("Retro", toml::table{});
            auto& retro = *rendering["Retro"].as_table();
            retro.insert_or_assign("enabled", settings.enabled);
            retro.insert_or_assign("render_height", settings.renderHeight);
            retro.insert_or_assign("nearest_upscaling", settings.nearestUpscaling);
            retro.insert_or_assign("ordered_dither", settings.orderedDither);
            retro.insert_or_assign("quantize_5bit", settings.quantize5Bit);
        });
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

    void ConfigManager::SaveConfig(const EngineConfig& config, const std::string& filepath) {
        // construct table in memory

     auto tbl = toml::table{
            { "Graphics", toml::table{
                { "msaa_samples", config.msaaSamples },
                { "enable_ssao", config.enableSSAO },
                { "enable_ssr", config.enableSSR }
            }},
            { "Shadows", toml::table{
                { "bias_constant", config.shadowBiasConstant },
                { "bias_slope", config.shadowBiasSlope },
                { "shadow_distance", config.shadowDistance },
                { "cascade_split", config.cascadeSplitLambda }
            }},
            { "Environment", toml::table{
                { "sun_intensity", config.sunIntensity },
                { "sun_color", toml::array{config.sunColor.r, config.sunColor.g, config.sunColor.b} }
            }}
        };

        // Write to file
        std::ofstream file(filepath);
        if (file.is_open()) {
            file << tbl;
            file.close();
            std::cout << "[Config] Saved configuration to: " << filepath << std::endl;
        } else {
            std::cerr << "[Config] Failed to open file for writing: " << filepath << std::endl;
        }
    }
}
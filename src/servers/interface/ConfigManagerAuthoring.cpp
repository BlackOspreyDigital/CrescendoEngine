#include "IO/ConfigManager.hpp"
#include "IO/ConfigManagerDetail.hpp"
#include "IO/VirtualFileSystem.hpp"

#include <fstream>
#include <iostream>
#include <sstream>

namespace Crescendo {
    namespace {
        using ConfigManagerDetail::projectConfigUri;
        using ConfigManagerDetail::readProjectConfig;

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

    bool ConfigManager::saveTextureFiltering(const std::string& projectRoot, TextureFiltering filtering) {
        return editProjectRendering(projectRoot, [&](toml::table& rendering) {
            rendering.insert_or_assign("texture_filter", filterName(filtering.texture));
            rendering.insert_or_assign("mip_filter", filterName(filtering.mip));
        });
    }

    bool ConfigManager::saveShadowSettings(const std::string& projectRoot, const ShadowSettings& shadows) {
        return editProjectRendering(projectRoot, [&](toml::table& rendering) {
            rendering.insert_or_assign("shadow_atlas_resolution", shadows.atlasResolution);
            rendering.insert_or_assign("rectangle_shadow_distance", shadows.rectangleDistance);
            rendering.insert_or_assign("rectangle_shadow_edge_blend", shadows.rectangleEdgeBlend);
        });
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

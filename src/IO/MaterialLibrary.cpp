#include "IO/MaterialLibrary.hpp"
#include "IO/VirtualFileSystem.hpp"
#include "modules/gltf/AssetLoader.hpp"
#include "scene/MaterialTextureBindings.hpp"
#include "servers/rendering/IRenderer.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <type_traits>

namespace Crescendo {
    namespace {
        using nlohmann::json;
        using AlphaMode = CBaseEntity::AlphaMode;
        namespace fs = std::filesystem;
        constexpr std::string_view extension = ".material.json";
        constexpr int version = 1;

        template<class Visitor>
        void materialFields(Visitor&& field) {
            field("Material", "Albedo", &CBaseEntity::albedoColor);
            field("Material", "Roughness", &CBaseEntity::roughness);
            field("Material", "Metallic", &CBaseEntity::metallic);
            field("Material", "Emission", &CBaseEntity::emission);
            field("Material", "NormalStrength", &CBaseEntity::normalStrength);
            field("Material", "Alpha", &CBaseEntity::alpha);
            field("Material", "AlphaMode", &CBaseEntity::alphaMode);
            field("Material", "AlphaCutoff", &CBaseEntity::alphaCutoff);
            field("Material", "DoubleSided", &CBaseEntity::doubleSided);
            field("Material", "GltfOptics", &CBaseEntity::gltfOptics);
            field("Material", "FastGlass", &CBaseEntity::fastGlass);
            field("Material", "Clearcoat", &CBaseEntity::clearcoat);
            field("Material", "ClearcoatRoughness", &CBaseEntity::clearcoatRoughness);
            field("Material", "Sheen", &CBaseEntity::sheen);
            field("Material", "SpecularWeight", &CBaseEntity::specularWeight);
            field("Material", "SpecularTint", &CBaseEntity::specularTint);
            field("Material", "Subsurface", &CBaseEntity::subsurface);
            field("Material", "Anisotropy", &CBaseEntity::anisotropic);
            field("Material", "OcclusionStrength", &CBaseEntity::occlusionStrength);
            field("Material", "EmissiveRadiance", &CBaseEntity::emissiveRadiance);
            field("Material", "UV1", &CBaseEntity::materialUV1);
            field("Volume", "Transmission", &CBaseEntity::transmission);
            field("Volume", "Thickness", &CBaseEntity::thickness);
            field("Volume", "AttDistance", &CBaseEntity::attenuationDistance);
            field("Volume", "IOR", &CBaseEntity::ior);
            field("Volume", "AttColor", &CBaseEntity::attenuationColor);
        }

        void readFields(const json& record, CBaseEntity& entity) {
            materialFields([&](const char* section, const char* key, auto member) {
                const auto parent = record.find(section);
                if (parent == record.end()) return;
                const auto entry = parent->find(key);
                if (entry == parent->end()) return;
                auto& field = entity.*member;
                using T = std::remove_reference_t<decltype(field)>;
                if constexpr (std::is_same_v<T, glm::vec3>) {
                    field = {entry->at(0).get<float>(), entry->at(1).get<float>(), entry->at(2).get<float>()};
                } else if constexpr (std::is_same_v<T, AlphaMode>) {
                    const int mode = entry->get<int>();
                    if (mode >= static_cast<int>(AlphaMode::Legacy) && mode <= static_cast<int>(AlphaMode::DepthBlend))
                        field = static_cast<AlphaMode>(mode);
                } else {
                    field = entry->get<T>();
                }
            });
        }

        bool projectRelative(const fs::path& path) {
            const auto relative = path.lexically_normal();
            return !relative.empty() && !relative.has_root_path() && relative.has_filename() &&
                relative != "." && *relative.begin() != "..";
        }

        json writeSource(const MaterialTextureSource& source) {
            if (source.slots == 0) return nullptr;
            return {{"ModelPath", source.modelPath}, {"Mesh", source.mesh}, {"Primitive", source.primitive},
                {"Slots", source.slots}};
        }

        MaterialTextureSource readSource(const json& source) {
            if (source.is_null()) return {};
            MaterialTextureSource result{source.at("ModelPath").get<std::string>(), source.at("Mesh").get<int>(),
                source.at("Primitive").get<int>(), source.at("Slots").get<unsigned>()};
            if (!projectRelative(result.modelPath) || result.mesh < 0 || result.primitive < 0 || result.slots == 0 ||
                result.slots >= (1u << materialTextureBindings.size()))
                throw std::runtime_error("Invalid imported texture source.");
            return result;
        }

        // Resolve every requested texture before modifying the destination draw.
        std::string resolveTextures(const json& material, CBaseEntity& draft, IRenderer& renderer) {
            AssetLoader::TextureIDs imported{};
            if (const auto source = material.find("TextureSource"); source != material.end()) {
                draft.materialTextureSource = readSource(*source);
                const auto textures = AssetLoader::loadMaterialTextures(&renderer, *draft.materialTextureSource);
                if (!textures) return "Could not read textures from " + draft.materialTextureSource->modelPath + ".";
                imported = *textures;
            }
            const auto overrides = material.find("TextureOverrides");
            for (size_t i = 0; i < materialTextureBindings.size(); ++i) {
                const auto& binding = materialTextureBindings[i];
                auto& path = draft.materialTextureOverrides[i];
                auto& id = draft.*binding.id;
                if (overrides != material.end()) path = overrides->value(binding.key, "");
#ifdef __EMSCRIPTEN__
                // The web renderer currently supports only imported base-color maps.
                if (i != 0 || !path.empty()) continue;
#endif
                if (!path.empty()) {
                    if (!projectRelative(path)) return "Texture paths must be project-relative.";
                    id = renderer.acquireMaterialTexture(path, binding.role);
                    if (id <= 0) return "Could not load " + std::string(binding.label) + ": " + path;
                } else if (draft.materialTextureSource && (draft.materialTextureSource->slots & (1u << i)) != 0) {
                    id = imported[i];
                    if (id <= 0) return "Missing " + std::string(binding.label) + " on " + draft.materialTextureSource->modelPath + ".";
                }
            }
            return {};
        }

        void copySnapshot(CBaseEntity& to, CBaseEntity& from) {
            materialFields([&](const char*, const char*, auto member) { to.*member = from.*member; });
            for (const auto& binding : materialTextureBindings) to.*binding.id = from.*binding.id;
            to.materialTextureOverrides = std::move(from.materialTextureOverrides);
            to.materialTextureSource = std::move(from.materialTextureSource);
        }

        fs::path libraryPath() { return fs::path(VirtualFileSystem::Get().GetProjectRoot()) / "tags" / "materials"; }

        bool validName(std::string_view name) {
            return !name.empty() && name.size() <= 64 && name.front() != ' ' && name.back() != ' ' &&
                std::all_of(name.begin(), name.end(), [](char ch) {
                    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
                        ch == ' ' || ch == '-' || ch == '_';
                });
        }
    }

    void WriteMaterial(json& record, const CBaseEntity& entity) {
        materialFields([&](const char* section, const char* key, auto member) {
            const auto& field = entity.*member;
            using T = std::decay_t<decltype(field)>;
            if constexpr (std::is_same_v<T, glm::vec3>) record[section][key] = {field.x, field.y, field.z};
            else record[section][key] = field;
        });
        auto& material = record["Material"];
        for (size_t i = 0; i < materialTextureBindings.size(); ++i) {
            const auto& path = entity.materialTextureOverrides[i];
            if (!path.empty()) material["TextureOverrides"][materialTextureBindings[i].key] = path;
        }
        if (entity.materialTextureSource) material["TextureSource"] = writeSource(*entity.materialTextureSource);
    }

    bool RestoreMaterial(const json& record, CBaseEntity& entity, IRenderer& renderer) {
        try {
            const auto material = record.find("Material");
            if (material != record.end() && material->contains("TextureSource")) {
                CBaseEntity draft;
                readFields(record, draft);
                if (const auto error = resolveTextures(*material, draft, renderer); !error.empty()) {
                    std::cerr << "[Serializer] Material on '" << entity.targetName << "': " << error << '\n';
                    return false;
                }
                copySnapshot(entity, draft);
                return true;
            }
            readFields(record, entity);
            if (material == record.end()) return true;
            const auto overrides = material->find("TextureOverrides");
            if (overrides == material->end() || !overrides->is_object()) return true;
            for (size_t i = 0; i < materialTextureBindings.size(); ++i) {
                const auto& binding = materialTextureBindings[i];
                const auto entry = overrides->find(binding.key);
                if (entry == overrides->end() || !entry->is_string() || entry->get_ref<const std::string&>().empty()) continue;
                auto& path = entity.materialTextureOverrides[i] = entry->get_ref<const std::string&>();
                const int id = renderer.acquireMaterialTexture(path, binding.role);
                if (id > 0) entity.*binding.id = id;
                else std::cerr << "[Serializer] Could not bind " << path << " to " << binding.label
                    << " on '" << entity.targetName << "'; keeping the imported binding.\n";
            }
            return true;
        } catch (const std::exception& error) {
            std::cerr << "[Serializer] Invalid material on '" << entity.targetName << "': " << error.what() << '\n';
            return false;
        }
    }

    std::vector<std::string> MaterialLibrary::List(std::string& error) {
        error.clear();
        std::vector<std::string> names;
        std::error_code ec;
        for (fs::directory_iterator it(libraryPath(), ec), end; !ec && it != end; it.increment(ec)) {
            const auto filename = it->path().filename().string();
            if (filename.size() <= extension.size() || filename.compare(filename.size() - extension.size(), extension.size(), extension) != 0 ||
                !it->is_regular_file(ec)) continue;
            auto name = filename.substr(0, filename.size() - extension.size());
            if (validName(name)) names.push_back(std::move(name));
        }
        if (ec && ec != std::errc::no_such_file_or_directory) error = "Could not read the project material library: " + ec.message();
        std::sort(names.begin(), names.end());
        return names;
    }

    std::string MaterialLibrary::Save(const std::string& name, const CBaseEntity& entity) {
        if (!validName(name)) return "Use 1–64 letters, digits, spaces, hyphens, or underscores for the name.";
        MaterialTextureSource source = entity.materialTextureSource ? *entity.materialTextureSource
            : MaterialTextureSource{entity.modelPath, entity.modelMesh, entity.modelPrimitive};
        source.slots = 0;
        for (size_t i = 0; i < materialTextureBindings.size(); ++i) {
            const bool hasMap = entity.*materialTextureBindings[i].id > 0;
            const auto& path = entity.materialTextureOverrides[i];
            if (!path.empty() && (!hasMap || !projectRelative(path))) return "Invalid texture override: " + path;
            if (hasMap && path.empty()) source.slots |= 1u << i;
        }
        if (source.slots) {
            fs::path modelPath(source.modelPath);
            if (modelPath.is_absolute()) {
                std::error_code ec;
                const auto root = fs::absolute(VirtualFileSystem::Get().GetProjectRoot(), ec);
                if (ec) return "Could not resolve the project directory.";
                modelPath = modelPath.lexically_normal().lexically_relative(root.lexically_normal());
            }
            if (!projectRelative(modelPath) || source.mesh < 0 || source.primitive < 0)
                return "Keep the imported model in the project to reuse its textures.";
            source.modelPath = modelPath.lexically_normal().generic_string();
        }

        json record = {{"Version", version}};
        WriteMaterial(record, entity);
        record["Material"]["TextureSource"] = writeSource(source);
        const std::string bytes = record.dump(4) + '\n';

        std::error_code ec;
        const auto directory = libraryPath();
        fs::create_directories(directory, ec);
        if (ec) return "Could not create the project material library: " + ec.message();
        const auto path = directory / (name + std::string(extension));
        // Exclusive creation protects existing presets even if another editor is open.
        auto* file = std::fopen(path.string().c_str(), "wbx");
        if (!file) return "Could not create '" + name + "'. Check permissions or choose an unused name.";
        const bool wrote = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
        if (std::fclose(file) != 0 || !wrote) {
            fs::remove(path, ec);
            return "Could not finish writing '" + name + "'.";
        }
        return {};
    }

    std::string MaterialLibrary::Apply(const std::string& name, CBaseEntity& entity, IRenderer& renderer) {
        if (!validName(name)) return "Invalid material name.";
        std::ifstream file(libraryPath() / (name + std::string(extension)));
        if (!file) return "Could not open '" + name + "'.";
        try {
            const auto record = json::parse(file);
            if (record.at("Version").get<int>() != version) return "Unsupported material file version.";
            const auto& material = record.at("Material");
            if (!material.contains("TextureSource")) return "Material file is missing its texture bindings.";
            CBaseEntity draft;
            readFields(record, draft);
            if (auto error = resolveTextures(material, draft, renderer); !error.empty()) return error;
            copySnapshot(entity, draft);
        } catch (const std::exception& error) {
            return std::string("Invalid material file: ") + error.what();
        }
        return {};
    }
}

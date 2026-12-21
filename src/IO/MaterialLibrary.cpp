#include "IO/MaterialLibrary.hpp"
#include "MaterialLibraryDetail.hpp"
#include "IO/VirtualFileSystem.hpp"
#include "modules/gltf/AssetLoader.hpp"
#include "scene/MaterialTextureBindings.hpp"
#include "servers/rendering/IRenderer.hpp"

#include <iostream>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace Crescendo {
    namespace {
        using nlohmann::json;
        using AlphaMode = CBaseEntity::AlphaMode;
        using MaterialLibraryDetail::materialFields;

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

        MaterialTextureSource readSource(const json& source) {
            if (source.is_null()) return {};
            MaterialTextureSource result{source.at("ModelPath").get<std::string>(), source.at("Mesh").get<int>(),
                source.at("Primitive").get<int>(), source.at("Slots").get<unsigned>()};
            std::string error;
            result.modelPath = VirtualFileSystem::Get().CanonicalProjectReference(result.modelPath, &error);
            if (result.modelPath.empty() || result.mesh < 0 || result.primitive < 0 || result.slots == 0 ||
                result.slots >= (1u << materialTextureBindings.size()))
                throw std::runtime_error(error.empty() ? "Invalid imported texture source." : error);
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
                path.clear();
                if (overrides != material.end()) {
                    const std::string raw = overrides->value(binding.key, "");
                    if (!raw.empty()) {
                        std::string error;
                        path = VirtualFileSystem::Get().CanonicalProjectReference(raw, &error);
                        if (path.empty()) return "Texture paths must be project-relative: " + error;
                    }
                }
#ifdef __EMSCRIPTEN__
                // The web renderer currently supports only imported base-color maps.
                if (i != 0 || !path.empty()) continue;
#endif
                if (!path.empty()) {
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
    }

    std::string MaterialLibraryDetail::restoreMaterialSnapshot(const json& record, const json& material,
        CBaseEntity& entity, IRenderer& renderer) {
        CBaseEntity draft;
        readFields(record, draft);
        if (auto error = resolveTextures(material, draft, renderer); !error.empty()) return error;
        copySnapshot(entity, draft);
        return {};
    }

    bool RestoreMaterial(const json& record, CBaseEntity& entity, IRenderer& renderer) {
        try {
            const auto material = record.find("Material");
            if (material != record.end() && material->contains("TextureSource")) {
                if (const auto error = MaterialLibraryDetail::restoreMaterialSnapshot(record, *material, entity, renderer);
                    !error.empty()) {
                    std::cerr << "[Serializer] Material on '" << entity.targetName << "': " << error << '\n';
                    return false;
                }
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
                const std::string raw = entry->get_ref<const std::string&>();
                std::string referenceError;
                const std::string path = VirtualFileSystem::Get().CanonicalProjectReference(raw, &referenceError);
                if (path.empty()) {
                    std::cerr << "[Serializer] Invalid texture path '" << raw << "' on '" << entity.targetName
                        << "': " << referenceError << '\n';
                    return false;
                }
                entity.materialTextureOverrides[i] = path;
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
}

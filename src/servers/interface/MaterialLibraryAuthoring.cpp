#include "IO/MaterialLibrary.hpp"
#include "IO/MaterialLibraryDetail.hpp"
#include "IO/VirtualFileSystem.hpp"
#include "scene/MaterialTextureBindings.hpp"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <string_view>
#include <type_traits>
#include <utility>

namespace Crescendo {
    namespace {
        using nlohmann::json;
        using MaterialLibraryDetail::materialFields;
        namespace fs = std::filesystem;
        constexpr std::string_view extension = ".material.json";
        constexpr int version = 1;
        constexpr std::string_view libraryUri = "project://tags/materials";

        json writeSource(const MaterialTextureSource& source) {
            if (source.slots == 0) return nullptr;
            return {{"ModelPath", source.modelPath}, {"Mesh", source.mesh}, {"Primitive", source.primitive},
                {"Slots", source.slots}};
        }

        bool validName(std::string_view name) {
            return !name.empty() && name.size() <= 64 && name.front() != ' ' && name.back() != ' ' &&
                std::all_of(name.begin(), name.end(), [](char ch) {
                    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
                        ch == ' ' || ch == '-' || ch == '_';
                });
        }
    }

    bool WriteMaterial(json& record, const CBaseEntity& entity, std::string* error) {
        materialFields([&](const char* section, const char* key, auto member) {
            const auto& field = entity.*member;
            using T = std::decay_t<decltype(field)>;
            if constexpr (std::is_same_v<T, glm::vec3>) record[section][key] = {field.x, field.y, field.z};
            else record[section][key] = field;
        });
        auto& material = record["Material"];
        for (size_t i = 0; i < materialTextureBindings.size(); ++i) {
            const auto& path = entity.materialTextureOverrides[i];
            if (path.empty()) continue;
            std::string referenceError;
            const std::string canonical = VirtualFileSystem::Get().CanonicalProjectReference(path, &referenceError);
            if (canonical.empty()) {
                if (error) *error = "Invalid texture override '" + path + "': " + referenceError;
                return false;
            }
            material["TextureOverrides"][materialTextureBindings[i].key] = canonical;
        }
        if (entity.materialTextureSource) {
            MaterialTextureSource source = *entity.materialTextureSource;
            if (!source.modelPath.empty()) {
                std::string referenceError;
                const std::string canonical = VirtualFileSystem::Get().CanonicalProjectReference(source.modelPath, &referenceError);
                if (canonical.empty()) {
                    if (error) *error = "Invalid texture source '" + source.modelPath + "': " + referenceError;
                    return false;
                }
                source.modelPath = canonical;
            } else if (source.slots != 0) {
                if (error) *error = "Texture source is missing its model path.";
                return false;
            }
            material["TextureSource"] = writeSource(source);
        }
        if (error) error->clear();
        return true;
    }

    std::vector<std::string> MaterialLibrary::List(std::string& error) {
        error.clear();
        std::vector<std::string> names;
        if (!VirtualFileSystem::Get().HasProject()) {
            error = "Open a project to use its material library.";
            return names;
        }
        std::string listError;
        const auto entries = VirtualFileSystem::Get().ListDirectory(libraryUri, false, &listError);
        if (!listError.empty()) {
            error = "Could not read the project material library: " + listError;
            return names;
        }
        for (const auto& entry : entries) {
            if (entry.isDirectory) continue;
            const auto filename = entry.physicalPath.filename().string();
            if (filename.size() <= extension.size() || filename.compare(filename.size() - extension.size(), extension.size(), extension) != 0)
                continue;
            auto name = filename.substr(0, filename.size() - extension.size());
            if (validName(name)) names.push_back(std::move(name));
        }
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
            if (!path.empty()) {
                std::string referenceError;
                if (VirtualFileSystem::Get().CanonicalProjectReference(path, &referenceError).empty() || !hasMap)
                    return "Invalid texture override: " + path;
            }
            if (hasMap && path.empty()) source.slots |= 1u << i;
        }
        if (source.slots) {
            std::string referenceError;
            const std::string canonicalModelPath = VirtualFileSystem::Get().CanonicalProjectReference(source.modelPath, &referenceError);
            if (canonicalModelPath.empty() || source.mesh < 0 || source.primitive < 0)
                return "Keep the imported model in the project to reuse its textures.";
            source.modelPath = canonicalModelPath;
        }

        json record = {{"Version", version}};
        std::string materialError;
        if (!WriteMaterial(record, entity, &materialError))
            return materialError.empty() ? "Invalid material reference." : materialError;
        record["Material"]["TextureSource"] = writeSource(source);
        const std::string bytes = record.dump(4) + '\n';

        if (!VirtualFileSystem::Get().HasProject())
            return "Open a project to use its material library.";
        const std::string uri = std::string(libraryUri) + "/" + name + std::string(extension);
        const auto path = VirtualFileSystem::Get().PrepareWriteFile(uri);
        if (path.empty()) return "Could not create '" + name + "' inside the project material library.";
        // Exclusive creation protects existing presets even if another editor is open.
        auto* file = std::fopen(path.string().c_str(), "wbx");
        if (!file) return "Could not create '" + name + "'. Check permissions or choose an unused name.";
        const bool wrote = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
        if (std::fclose(file) != 0 || !wrote) {
            std::error_code ec;
            fs::remove(path, ec);
            return "Could not finish writing '" + name + "'.";
        }
        return {};
    }

    std::string MaterialLibrary::Apply(const std::string& name, CBaseEntity& entity, IRenderer& renderer) {
        if (!validName(name)) return "Invalid material name.";
        if (!VirtualFileSystem::Get().HasProject())
            return "Open a project to use its material library.";
        const std::string uri = std::string(libraryUri) + "/" + name + std::string(extension);
        if (!VirtualFileSystem::Get().Exists(uri)) return "Could not open '" + name + "'.";
        const auto bytes = VirtualFileSystem::Get().ReadFile(uri);
        if (bytes.empty()) return "Could not open '" + name + "'.";
        try {
            const auto record = json::parse(std::string(bytes.begin(), bytes.end()));
            if (record.at("Version").get<int>() != version) return "Unsupported material file version.";
            const auto& material = record.at("Material");
            if (!material.contains("TextureSource")) return "Material file is missing its texture bindings.";
            return MaterialLibraryDetail::restoreMaterialSnapshot(record, material, entity, renderer);
        } catch (const std::exception& error) {
            return std::string("Invalid material file: ") + error.what();
        }
    }
}

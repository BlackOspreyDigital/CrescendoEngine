#include "SceneVfxPlayback.hpp"

#include "IO/VirtualFileSystem.hpp"
#include "scene/BaseEntity.hpp"
#include "scene/Scene.hpp"

#include <crescendo/Billboard.hpp>
#include <crescendo/FluxAsset.hpp>
#include <crescendo/IRenderer.hpp>

#include <algorithm>
#include <iostream>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Crescendo {
    struct SceneVfxPlayback::Impl {
        struct AssetEntry {
            std::shared_ptr<const Flux::CompiledEffect> effect;
            std::string error;
        };

        struct EntityEntry {
            CBaseEntity* entity = nullptr;
            std::string rawPath;
            std::string canonicalPath;
            Flux::Instance instance;
            std::string error;
            std::string lastLoggedError;
            bool seen = false;
        };

        Flux::Runtime runtime;
        IRenderer* renderer = nullptr;
        Scene* scene = nullptr;
        std::vector<EntityEntry> entries;
        std::unordered_map<std::string, AssetEntry> assets;
        const CBaseEntity* workspacePreviewEntity = nullptr;
        std::string lastError;

        CBaseEntity* FindEntity(CBaseEntity* candidate) const {
            if (!scene || !candidate) return nullptr;
            for (auto* entity : scene->entities)
                if (entity == candidate) return entity;
            return nullptr;
        }

        void ReleaseEntity(EntityEntry& entry) {
            entry.instance.ReleaseMaterials();
            entry.instance.Release();
            entry.error.clear();
        }

        void ReportError(EntityEntry& entry, const std::string& message) {
            entry.error = message;
            lastError = "Entity '" + (entry.entity && entry.entity->targetName.empty()
                    ? entry.entity->className : entry.entity ? entry.entity->targetName : std::string{}) +
                "' (" + entry.canonicalPath + "): " + message;
            if (entry.lastLoggedError == lastError) return;
            entry.lastLoggedError = lastError;
            std::cerr << "[SceneVfx] " << lastError << '\n';
        }

        const AssetEntry& EnsureAsset(const std::string& canonicalPath) {
            const auto existing = assets.find(canonicalPath);
            if (existing != assets.end()) return existing->second;

            AssetEntry entry;
            auto loaded = Flux::Asset::Load(canonicalPath);
            if (!loaded) {
                entry.error = loaded.error;
            } else {
                auto compiled = loaded.asset->Compile(true);
                if (!compiled) entry.error = compiled.error;
                else entry.effect = compiled.effect;
            }
            const auto inserted = assets.emplace(canonicalPath, std::move(entry));
            return inserted.first->second;
        }

        void BuildInstance(EntityEntry& entry) {
            ReleaseEntity(entry);
            CBaseEntity* entity = FindEntity(entry.entity);
            if (!entity) return;

            const auto& asset = EnsureAsset(entry.canonicalPath);
            if (!asset.effect) {
                ReportError(entry, asset.error);
                return;
            }

            std::string error;
            if (!entry.instance.Initialize(runtime, asset.effect, Flux::Drive::Automatic, &error)) {
                ReportError(entry, "Initialize failed: " + error);
                return;
            }
            if (renderer && !entry.instance.BindMaterials(*renderer, &error)) {
                entry.instance.ReleaseMaterials();
                entry.instance.Release();
                ReportError(entry, "Materials failed: " + error);
                return;
            }
            entry.instance.SetTransform({entity->origin});
            if (!entry.instance.Play()) {
                entry.instance.ReleaseMaterials();
                entry.instance.Release();
                ReportError(entry, "Play failed");
                return;
            }
            entry.error.clear();
            entry.lastLoggedError.clear();
        }

        void ReleaseAllEntities() {
            for (auto& entry : entries) ReleaseEntity(entry);
            entries.clear();
        }
    };

    SceneVfxPlayback::SceneVfxPlayback() : impl(std::make_unique<Impl>()) {}
    SceneVfxPlayback::~SceneVfxPlayback() { Reset(); }

    void SceneVfxPlayback::SetRenderer(IRenderer* renderer) {
        if (impl->renderer == renderer) return;
        if (impl->renderer) {
            for (auto& entry : impl->entries) entry.instance.ReleaseMaterials();
        }
        impl->renderer = renderer;
        if (!renderer) return;

        for (auto& entry : impl->entries) {
            if (!entry.instance.Valid()) {
                if (impl->FindEntity(entry.entity)) impl->BuildInstance(entry);
                continue;
            }
            std::string error;
            if (!entry.instance.BindMaterials(*renderer, &error)) {
                entry.instance.ReleaseMaterials();
                entry.instance.Release();
                impl->ReportError(entry, "Materials failed: " + error);
            }
        }
    }

    void SceneVfxPlayback::SetScene(Scene* scene) {
        if (impl->scene == scene) return;
        impl->ReleaseAllEntities();
        impl->scene = scene;
        impl->workspacePreviewEntity = nullptr;
    }

    void SceneVfxPlayback::Sync() {
        if (!impl->scene) return;
        for (auto& entry : impl->entries) entry.seen = false;

        auto& vfs = VirtualFileSystem::Get();
        for (auto* entity : impl->scene->entities) {
            if (!entity || entity->vfxPath.empty()) continue;
            std::string referenceError;
            const std::string canonical = vfs.CanonicalProjectReference(entity->vfxPath, &referenceError);
            if (canonical.empty()) {
                impl->lastError = "Invalid VfxPath '" + entity->vfxPath + "' on '" + entity->targetName +
                    "': " + referenceError;
                continue;
            }

            auto existing = std::find_if(impl->entries.begin(), impl->entries.end(),
                [&](const Impl::EntityEntry& entry) { return entry.entity == entity; });
            if (existing == impl->entries.end()) {
                Impl::EntityEntry entry;
                entry.entity = entity;
                entry.rawPath = entity->vfxPath;
                entry.canonicalPath = canonical;
                entry.seen = true;
                impl->entries.push_back(std::move(entry));
                impl->BuildInstance(impl->entries.back());
                continue;
            }

            existing->seen = true;
            if (existing->rawPath != entity->vfxPath || existing->canonicalPath != canonical) {
                existing->rawPath = entity->vfxPath;
                existing->canonicalPath = canonical;
                impl->BuildInstance(*existing);
            } else if (!existing->instance.Valid()) {
                impl->BuildInstance(*existing);
            }
        }

        for (std::size_t i = impl->entries.size(); i-- > 0;) {
            if (impl->entries[i].seen) continue;
            impl->ReleaseEntity(impl->entries[i]);
            impl->entries.erase(impl->entries.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }

    void SceneVfxPlayback::Advance(float frameDelta) {
        Sync();
        if (frameDelta > 0.0f) impl->runtime.AdvanceFrame(frameDelta);
    }

    void SceneVfxPlayback::Restart() {
        for (auto& entry : impl->entries) {
            if (entry.instance.Valid()) entry.instance.Restart();
        }
    }

    void SceneVfxPlayback::GatherSceneBillboards(BillboardSink& sink) {
        GatherBillboards(sink);
    }

    void SceneVfxPlayback::GatherBillboards(BillboardSink& sink) {
        if (!impl->scene) return;
        for (auto& entry : impl->entries) {
            auto* entity = impl->FindEntity(entry.entity);
            if (!entity || entity == impl->workspacePreviewEntity || entity->vfxPath != entry.rawPath)
                continue;
            if (!entry.instance.Valid()) continue;
            entry.instance.SetTransform({entity->origin});
            entry.instance.GatherBillboards(sink);
        }
    }

    bool SceneVfxPlayback::ReloadAsset(std::string_view path, std::string* error) {
        auto& vfs = VirtualFileSystem::Get();
        std::string referenceError;
        const std::string canonical = vfs.CanonicalProjectReference(path, &referenceError);
        if (canonical.empty()) {
            const std::string message = "Could not resolve effect path: " + referenceError;
            if (error) *error = message;
            return false;
        }

        impl->assets.erase(canonical);
        bool ok = true;
        std::string failure;
        for (auto& entry : impl->entries) {
            if (entry.canonicalPath != canonical) continue;
            impl->ReleaseEntity(entry);
            if (!impl->FindEntity(entry.entity)) continue;
            impl->BuildInstance(entry);
            if (!entry.error.empty()) {
                ok = false;
                failure = entry.error;
            }
        }
        if (error) *error = ok ? std::string{} : failure;
        return ok;
    }

    void SceneVfxPlayback::SetWorkspacePreviewEntity(const CBaseEntity* entity) {
        impl->workspacePreviewEntity = entity;
    }

    void SceneVfxPlayback::Reset() {
        impl->ReleaseAllEntities();
        impl->assets.clear();
        impl->runtime.Clear();
        impl->scene = nullptr;
        impl->workspacePreviewEntity = nullptr;
        impl->lastError.clear();
    }

    std::size_t SceneVfxPlayback::ActiveInstanceCount() const {
        return static_cast<std::size_t>(std::count_if(impl->entries.begin(), impl->entries.end(),
            [](const Impl::EntityEntry& entry) { return entry.instance.Valid(); }));
    }

    const std::string& SceneVfxPlayback::LastError() const {
        return impl->lastError;
    }
} // namespace Crescendo

#include "servers/interface/FluxWorkspace.hpp"

#include "IO/VirtualFileSystem.hpp"
#include "scene/BaseEntity.hpp"
#include "scene/Scene.hpp"

#include <imgui.h>
#include "misc/cpp/imgui_stdlib.h"
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cfloat>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Crescendo {
namespace {

using namespace Flux;

constexpr std::size_t UndoLimit = 128;

const char* TypeName(ModuleType type) {
    switch (type) {
        case ModuleType::SpawnRate: return "spawn_rate";
        case ModuleType::Burst: return "burst";
        case ModuleType::InitialPosition: return "initial_position";
        case ModuleType::InitialVelocity: return "initial_velocity";
        case ModuleType::Lifetime: return "lifetime";
        case ModuleType::Gravity: return "gravity";
        case ModuleType::Drag: return "drag";
        case ModuleType::AngularVelocity: return "angular_velocity";
        case ModuleType::SizeOverLife: return "size_over_life";
        case ModuleType::ColorOverLife: return "color_over_life";
    }
    return "unknown";
}

const char* TargetName(ExposedParameterTarget target) {
    switch (target) {
        case ExposedParameterTarget::TimeScale: return "time_scale";
        case ExposedParameterTarget::RateScale: return "rate_scale";
        case ExposedParameterTarget::Seed: return "seed";
    }
    return "unknown";
}
const char* PlaybackName(Playback playback) {
    switch (playback) {
        case Playback::Stopped: return "Stopped";
        case Playback::Playing: return "Playing";
        case Playback::Paused: return "Paused";
        case Playback::Finished: return "Finished";
    }
    return "Unknown";
}


bool LowerExtension(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return false;
    std::string ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".vfx";
}

AssetModule DefaultModule(ModuleType type, const std::string& id) {
    AssetModule module;
    module.id = id;
    module.type = type;
    switch (type) {
        case ModuleType::SpawnRate: module.rate = 20.0f; break;
        case ModuleType::Burst: module.time = 0.0; module.count = 1; break;
        case ModuleType::InitialPosition:
            module.min = glm::vec3(-0.2f, -0.2f, 0.0f);
            module.max = glm::vec3(0.2f, 0.2f, 0.2f);
            break;
        case ModuleType::InitialVelocity:
            module.min = glm::vec3(-0.2f, -0.2f, 0.5f);
            module.max = glm::vec3(0.2f, 0.2f, 1.2f);
            break;
        case ModuleType::Lifetime: module.minLifetime = 0.6f; module.maxLifetime = 1.2f; break;
        case ModuleType::Gravity: module.acceleration = glm::vec3(0.0f, 0.0f, -1.0f); break;
        case ModuleType::Drag: module.drag = 0.5f; break;
        case ModuleType::AngularVelocity: module.angularVelocity = 1.0f; break;
        case ModuleType::SizeOverLife: module.startSize = 0.25f; module.endSize = 0.05f; module.aspectRatio = 1.0f; break;
        case ModuleType::ColorOverLife: module.colors = {glm::vec4(1.0f)}; break;
    }
    return module;
}

AssetEmitter StarterEmitter(double duration) {
    AssetEmitter emitter;
    emitter.id = "emitter";
    emitter.name = "Emitter";
    emitter.enabled = true;
    emitter.material = "procedural";
    emitter.startDelay = 0.0;
    emitter.duration = std::max(0.0, duration);
    emitter.capacity = 128;
    emitter.atlasFrame = 0;
    emitter.modules.push_back(DefaultModule(ModuleType::SpawnRate, "spawn_rate"));
    emitter.modules.push_back(DefaultModule(ModuleType::InitialPosition, "initial_position"));
    emitter.modules.push_back(DefaultModule(ModuleType::InitialVelocity, "initial_velocity"));
    emitter.modules.push_back(DefaultModule(ModuleType::Lifetime, "lifetime"));
    emitter.modules.push_back(DefaultModule(ModuleType::Gravity, "gravity"));
    emitter.modules.push_back(DefaultModule(ModuleType::Drag, "drag"));
    emitter.modules.push_back(DefaultModule(ModuleType::SizeOverLife, "size_over_life"));
    AssetModule colors = DefaultModule(ModuleType::ColorOverLife, "color_over_life");
    colors.colors = {glm::vec4(1.0f, 0.65f, 0.25f, 1.0f), glm::vec4(1.0f, 0.2f, 0.05f, 0.0f)};
    emitter.modules.push_back(std::move(colors));
    return emitter;
}

Asset NewEffectAsset() {
    Asset asset;
    asset.name = "New Effect";
    asset.description = "Created in the Spectra Flux workspace.";
    asset.duration = 2.0;
    asset.looping = true;
    asset.seed = 1;
    asset.timeScale = 1.0f;
    asset.rateScale = 1.0f;
    asset.simulationSpace = SimulationSpace::Local;
    asset.emitters.push_back(StarterEmitter(asset.duration));
    return asset;
}

template<class Predicate>
std::string UniqueId(const std::string& base, Predicate taken) {
    if (!taken(base)) return base;
    for (std::uint64_t suffix = 2; suffix < 1000000; ++suffix) {
        const std::string candidate = base + std::to_string(suffix);
        if (!taken(candidate)) return candidate;
    }
    return base;
}

void PushBounded(std::vector<Asset>& stack, const Asset& value) {
    if (stack.size() >= UndoLimit) stack.erase(stack.begin());
    stack.push_back(value);
}

} // namespace

struct FluxWorkspace::Impl {
    std::string projectRoot;
    std::vector<std::string> assets;
    std::string assetListError;
    std::string currentPath;
    std::optional<Asset> asset;
    Asset committedAsset;
    std::string committedJson;
    std::string savedJson;
    std::vector<Asset> undoStack;
    std::vector<Asset> redoStack;
    std::string status;
    std::string diagnostics;
    std::shared_ptr<const CompiledEffect> compiled;

    IRenderer* renderer = nullptr;
    Runtime previewRuntime;
    Instance previewInstance;
    std::shared_ptr<const CompiledEffect> previewEffect;
    std::string previewError;
    bool previewVisible = false;
    bool previewEnabled = true;
    InstanceTransform previewTransform{};
    Scene* scene = nullptr;
    int selectedEntityIndex = -1;
    CBaseEntity* attachedEntity = nullptr;

    enum class Pending { None, Open, New, Reload };
    Pending pending = Pending::None;
    std::string pendingOpenPath;
    std::string pendingSceneReloadPath;
    bool confirmPopupRequested = false;

    bool Fail(const std::string& message, std::string* error = nullptr) {
        status = message;
        if (error) *error = message;
        return false;
    }

    bool Succeed(const std::string& message, std::string* error = nullptr) {
        status = message;
        if (error) error->clear();
        return true;
    }

    bool DirtyNow() const {
        if (!asset) return false;
        return asset->ToJson() != savedJson;
    }

    CBaseEntity* SelectedEntity() const {
        if (!scene || selectedEntityIndex < 0 ||
            static_cast<std::size_t>(selectedEntityIndex) >= scene->entities.size()) return nullptr;
        return scene->entities[static_cast<std::size_t>(selectedEntityIndex)];
    }

    CBaseEntity* AttachedEntity() const {
        if (!scene || !attachedEntity) return nullptr;
        for (auto* entity : scene->entities) {
            if (entity == attachedEntity)
                return entity->vfxPath == currentPath ? entity : nullptr;
        }
        return nullptr;
    }

    int AttachedEntityIndex() const {
        if (!scene) return -1;
        const auto* entity = AttachedEntity();
        if (!entity) return -1;
        for (std::size_t i = 0; i < scene->entities.size(); ++i)
            if (scene->entities[i] == entity) return static_cast<int>(i);
        return -1;
    }

    std::string AttachedEntityName() const {
        const auto* entity = AttachedEntity();
        return entity ? entity->targetName : std::string{};
    }

    bool CanAttachPreview() const {
        return asset && !currentPath.empty() && compiled != nullptr &&
               previewInstance.Valid() && previewError.empty();
    }

    void ValidateAttachment() {
        if (attachedEntity && !AttachedEntity()) attachedEntity = nullptr;
    }

    void ApplyPreviewTransform() {
        if (!previewInstance.Valid()) return;
        if (const auto* entity = AttachedEntity()) previewInstance.SetTransform({entity->origin});
        else previewInstance.SetTransform(previewTransform);
    }

    void DropAttachment(bool clearStoredPath) {
        if (clearStoredPath) {
            if (auto* entity = AttachedEntity(); entity && entity->vfxPath == currentPath)
                entity->vfxPath.clear();
        }
        attachedEntity = nullptr;
        ApplyPreviewTransform();
    }

    void AutoAttachCurrentPath() {
        if (!scene || currentPath.empty()) return;
        for (auto* entity : scene->entities) {
            if (entity && entity->vfxPath == currentPath) {
                attachedEntity = entity;
                ApplyPreviewTransform();
                return;
            }
        }
    }

    void ClearPreview() {
        previewInstance.ReleaseMaterials();
        previewInstance.Release();
        previewRuntime.Clear();
        previewEffect.reset();
        previewError.clear();
    }

    void SyncPreview() {
        previewError.clear();
        if (!renderer || !compiled) {
            ClearPreview();
            return;
        }
        if (previewEffect && previewInstance.Valid()) {
            std::string error;
            if (previewInstance.ApplyAsset(compiled, &error)) {
                previewEffect = compiled;
                ApplyPreviewTransform();
                return;
            }
            ClearPreview();
            previewError = "Preview update failed: " + error;
            return;
        }
        ClearPreview();
        std::string error;
        if (!previewInstance.Initialize(previewRuntime, compiled, Flux::Drive::Automatic, &error)) {
            previewError = "Preview: " + error;
            return;
        }
        if (!previewInstance.BindMaterials(*renderer, &error)) {
            previewInstance.Release();
            previewError = "Preview: " + error;
            return;
        }
        ApplyPreviewTransform();
        previewEffect = compiled;
        previewInstance.Play();
    }

    void RefreshDiagnostics() {
        compiled.reset();
        diagnostics.clear();
        if (!asset) {
            ClearPreview();
            return;
        }
        std::string error;
        if (!asset->Validate(&error)) {
            diagnostics = error;
            ClearPreview();
            return;
        }
        auto result = asset->Compile(true);
        if (!result) {
            diagnostics = result.error;
            ClearPreview();
            return;
        }
        compiled = result.effect;
        SyncPreview();
    }

    void ResetContent() {
        assets.clear();
        assetListError.clear();
        currentPath.clear();
        asset.reset();
        committedAsset = {};
        committedJson.clear();
        savedJson.clear();
        undoStack.clear();
        redoStack.clear();
        status.clear();
        diagnostics.clear();
        compiled.reset();
        ClearPreview();
        previewVisible = false;
        previewTransform = {};
        previewEnabled = true;
        scene = nullptr;
        selectedEntityIndex = -1;
        attachedEntity = nullptr;
        pending = Pending::None;
        pendingOpenPath.clear();
        pendingSceneReloadPath.clear();
        confirmPopupRequested = false;
    }

    void SetRenderer(IRenderer* nextRenderer) {
        if (renderer == nextRenderer) return;
        ClearPreview();
        renderer = nextRenderer;
        if (renderer && compiled) SyncPreview();
    }

    void SetScene(Scene* nextScene, int selectedEntity) {
        selectedEntityIndex = selectedEntity;
        if (scene != nextScene) {
            attachedEntity = nullptr;
            scene = nextScene;
            AutoAttachCurrentPath();
        }
        ValidateAttachment();
        ApplyPreviewTransform();
    }

    bool AttachPreviewToEntity(int entityIndex, std::string* error = nullptr) {
        if (!asset || currentPath.empty()) return Fail("Open a Flux asset before attaching it.", error);
        if (!CanAttachPreview())
            return Fail("Cannot attach a Flux effect until its preview compiles successfully.", error);
        if (!scene || entityIndex < 0 || static_cast<std::size_t>(entityIndex) >= scene->entities.size() ||
            !scene->entities[static_cast<std::size_t>(entityIndex)])
            return Fail("Select a scene entity to attach the Flux effect to.", error);
        auto* entity = scene->entities[static_cast<std::size_t>(entityIndex)];
        attachedEntity = entity;
        entity->vfxPath = currentPath;
        ApplyPreviewTransform();
        return Succeed("Attached " + currentPath + " to " + (entity->targetName.empty() ? entity->className : entity->targetName), error);
    }

    void DetachPreview() {
        DropAttachment(true);
        status = "Detached Flux preview from scene entity";
    }

    void PreparePreview(IRenderer& nextRenderer, float frameDelta, bool editorState, bool workspaceVisible) {
        if (renderer != &nextRenderer) SetRenderer(&nextRenderer);
        ValidateAttachment();
        const bool attached = PreviewAttached();
        previewVisible = editorState && previewEnabled && (attached || workspaceVisible);
        if (!previewVisible || !compiled) return;
        if (!previewEffect || previewEffect != compiled) SyncPreview();
        if (previewInstance.Valid() && previewError.empty()) {
            ApplyPreviewTransform();
            previewRuntime.AdvanceFrame(frameDelta);
        }
    }

    void GatherPreviewBillboards(BillboardSink& sink) const {
        if (!previewVisible || !previewEnabled || !compiled ||
            previewEffect != compiled || !previewError.empty() || !previewInstance.Valid()) return;
        previewInstance.GatherBillboards(sink);
    }

    bool PlayPreview() {
        if (!previewInstance.Valid()) return false;
        const auto status = previewInstance.Status();
        if (status && status->playback == Playback::Paused) return previewInstance.Resume();
        return previewInstance.Play();
    }

    bool PausePreview() { return previewInstance.Valid() && previewInstance.Pause(); }
    bool RestartPreview() { return previewInstance.Valid() && previewInstance.Restart(); }

    bool SetPreviewEnabled(bool enabled) {
        previewEnabled = enabled;
        return true;
    }

    bool SetPreviewTransform(const InstanceTransform& transform) {
        if (!std::isfinite(transform.translation.x) || !std::isfinite(transform.translation.y) ||
            !std::isfinite(transform.translation.z)) return false;
        previewTransform = transform;
        if (previewInstance.Valid() && !previewInstance.SetTransform(transform)) return false;
        return true;
    }

    std::optional<EffectStatus> PreviewStatus() const {
        if (!previewInstance.Valid()) return std::nullopt;
        return previewInstance.Status();
    }

    bool PreviewAttached() const {
        return attachedEntity && AttachedEntity() != nullptr;
    }

    bool PreviewAttachedVisible() const {
        return PreviewAttached() && previewVisible && compiled && previewError.empty() &&
               previewEffect == compiled && previewInstance.Valid();
    }

    void CommitMutation(const Asset& before, std::string* error) {
        if (!asset) return;
        if (before.ToJson() == asset->ToJson()) {
            if (error) error->clear();
            return;
        }
        PushBounded(undoStack, before);
        redoStack.clear();
        committedAsset = *asset;
        committedJson = asset->ToJson();
        RefreshDiagnostics();
        if (error) error->clear();
    }

    bool CommitPendingEdit(bool force) {
        if (!asset) return false;
        if (!force && ImGui::GetCurrentContext() && ImGui::IsAnyItemActive()) return false;
        std::string current = asset->ToJson();
        if (current == committedJson) return false;
        PushBounded(undoStack, committedAsset);
        redoStack.clear();
        committedAsset = *asset;
        committedJson = std::move(current);
        RefreshDiagnostics();
        return true;
    }

    void ExecutePending() {
        const Pending action = pending;
        pending = Pending::None;
        if (action == Pending::Open) {
            std::string error;
            if (!OpenAsset(pendingOpenPath, &error)) status = error;
        } else if (action == Pending::New) {
            std::string error;
            if (!CreateNewEffect(&error)) status = error;
        } else if (action == Pending::Reload) {
            std::string error;
            if (!ReloadAsset(&error)) status = error;
        }
        pendingOpenPath.clear();
    }

    void RefreshAssets() {
        assets.clear();
        assetListError.clear();
        if (projectRoot.empty()) return;
        auto& vfs = VirtualFileSystem::Get();
        if (!vfs.HasProject()) return;
        std::string error;
        const auto entries = vfs.ListDirectory("project://assets", true, &error);
        if (!error.empty()) {
            assetListError = error;
            return;
        }
        for (const auto& entry : entries) {
            if (entry.isDirectory || !LowerExtension(entry.resourceId)) continue;
            assets.push_back(entry.resourceId);
        }
        std::sort(assets.begin(), assets.end());
        assets.erase(std::unique(assets.begin(), assets.end()), assets.end());
    }

    bool OpenAsset(std::string_view path, std::string* error = nullptr) {
        auto loaded = Asset::Load(path);
        if (!loaded) return Fail(loaded.error, error);
        std::string referenceError;
        const std::string canonical = VirtualFileSystem::Get().CanonicalProjectReference(path, &referenceError);
        if (canonical.empty()) return Fail("Could not resolve effect path: " + referenceError, error);
        DropAttachment(false);
        ClearPreview();
        currentPath = canonical;
        asset = std::move(*loaded.asset);
        committedAsset = *asset;
        committedJson = asset->ToJson();
        savedJson = committedJson;
        undoStack.clear();
        redoStack.clear();
        RefreshDiagnostics();
        AutoAttachCurrentPath();
        RefreshAssets();
        return Succeed("Opened " + currentPath, error);
    }

    bool CreateNewEffect(std::string* error = nullptr) {
        auto& vfs = VirtualFileSystem::Get();
        if (projectRoot.empty() || !vfs.HasProject())
            return Fail("Open a project before creating a Flux effect.", error);
        Asset fresh = NewEffectAsset();
        std::string canonical;
        std::string referenceError;
        std::string chosen;
        bool found = false;
        for (std::uint64_t index = 1; index < 100000 && !found; ++index) {
            chosen = index == 1 ? "assets/vfx/NewEffect.vfx"
                                : "assets/vfx/NewEffect" + std::to_string(index) + ".vfx";
            canonical = vfs.CanonicalProjectReference(chosen, &referenceError);
            if (canonical.empty()) return Fail(referenceError, error);
            found = !vfs.Exists(canonical);
        }
        if (!found) return Fail("Could not choose a unique .vfx filename under assets/vfx.", error);
        fresh.name = chosen == "assets/vfx/NewEffect.vfx" ? "New Effect"
            : "New Effect " + chosen.substr(std::string("assets/vfx/NewEffect").size(),
                                             chosen.size() - std::string("assets/vfx/NewEffect.vfx").size());
        std::string saveError;
        if (!fresh.Save(canonical, &saveError)) return Fail(saveError, error);
        DropAttachment(false);
        ClearPreview();
        currentPath = canonical;
        asset = std::move(fresh);
        committedAsset = *asset;
        committedJson = asset->ToJson();
        savedJson = committedJson;
        undoStack.clear();
        redoStack.clear();
        RefreshDiagnostics();
        RefreshAssets();
        return Succeed("Created " + currentPath, error);
    }

    bool SaveAsset(std::string* error = nullptr) {
        if (!asset || currentPath.empty()) return Fail("No Flux asset is open.", error);
        std::string errorMessage;
        if (!asset->Validate(&errorMessage)) {
            diagnostics = errorMessage;
            return Fail("Cannot save invalid asset: " + errorMessage, error);
        }
        if (!asset->Save(currentPath, &errorMessage)) return Fail(errorMessage, error);
        committedAsset = *asset;
        committedJson = asset->ToJson();
        savedJson = committedJson;
        RefreshDiagnostics();
        RefreshAssets();
        pendingSceneReloadPath = currentPath;
        return Succeed("Saved " + currentPath, error);
    }

    bool ReloadAsset(std::string* error = nullptr) {
        if (currentPath.empty()) return Fail("No Flux asset is open.", error);
        auto loaded = Asset::Load(currentPath);
        if (!loaded) return Fail("Reload failed: " + loaded.error, error);
        ClearPreview();
        asset = std::move(*loaded.asset);
        committedAsset = *asset;
        committedJson = asset->ToJson();
        savedJson = committedJson;
        undoStack.clear();
        redoStack.clear();
        RefreshDiagnostics();
        ValidateAttachment();
        ApplyPreviewTransform();
        RefreshAssets();
        pendingSceneReloadPath = currentPath;
        return Succeed("Reloaded " + currentPath, error);
    }

    bool SaveHistoryState() {
        if (!asset) return false;
        return CommitPendingEdit(true);
    }

    bool Undo() {
        if (!asset) return false;
        SaveHistoryState();
        if (undoStack.empty()) return false;
        PushBounded(redoStack, *asset);
        asset = std::move(undoStack.back());
        undoStack.pop_back();
        committedAsset = *asset;
        committedJson = asset->ToJson();
        RefreshDiagnostics();
        status = "Undo";
        return true;
    }

    bool Redo() {
        if (!asset) return false;
        SaveHistoryState();
        if (redoStack.empty()) return false;
        PushBounded(undoStack, *asset);
        asset = std::move(redoStack.back());
        redoStack.pop_back();
        committedAsset = *asset;
        committedJson = asset->ToJson();
        RefreshDiagnostics();
        status = "Redo";
        return true;
    }

    bool AddEmitter(std::string* error = nullptr) {
        if (!asset) return Fail("No Flux asset is open.", error);
        if (asset->emitters.size() >= MaxVfxEmitters)
            return Fail("Emitter limit reached (" + std::to_string(MaxVfxEmitters) + ").", error);
        const Asset before = *asset;
        AssetEmitter emitter = StarterEmitter(asset->duration);
        emitter.id = UniqueId("emitter", [&](const std::string& id) {
            return std::any_of(asset->emitters.begin(), asset->emitters.end(),
                               [&](const auto& existing) { return existing.id == id; });
        });
        emitter.name = "Emitter";
        asset->emitters.push_back(std::move(emitter));
        CommitMutation(before, error);
        return Succeed("Added emitter " + asset->emitters.back().id, error);
    }

    bool RemoveEmitter(std::size_t index, std::string* error = nullptr) {
        if (!asset || index >= asset->emitters.size()) return Fail("Unknown emitter index.", error);
        const Asset before = *asset;
        const std::string id = asset->emitters[index].id;
        asset->emitters.erase(asset->emitters.begin() + static_cast<std::ptrdiff_t>(index));
        CommitMutation(before, error);
        return Succeed("Removed emitter " + id, error);
    }

    bool AddMaterial(std::string* error = nullptr) {
        if (!asset) return Fail("No Flux asset is open.", error);
        if (asset->materials.size() >= MaxVfxMaterials)
            return Fail("Material limit reached (" + std::to_string(MaxVfxMaterials) + ").", error);
        const Asset before = *asset;
        AssetMaterial material;
        material.id = UniqueId("material", [&](const std::string& id) {
            return std::any_of(asset->materials.begin(), asset->materials.end(),
                               [&](const auto& existing) { return existing.id == id; });
        });
        material.name = "Material";
        material.kind = AssetMaterialKind::Procedural;
        asset->materials.push_back(std::move(material));
        CommitMutation(before, error);
        return Succeed("Added material " + asset->materials.back().id, error);
    }

    bool RemoveMaterial(std::size_t index, std::string* error = nullptr) {
        if (!asset || index >= asset->materials.size()) return Fail("Unknown material index.", error);
        const std::string id = asset->materials[index].id;
        for (const auto& emitter : asset->emitters) {
            if (emitter.material == id)
                return Fail("Material '" + id + "' is referenced by emitter '" + emitter.id + "'.", error);
        }
        const Asset before = *asset;
        asset->materials.erase(asset->materials.begin() + static_cast<std::ptrdiff_t>(index));
        CommitMutation(before, error);
        return Succeed("Removed material " + id, error);
    }

    bool AddModule(std::size_t emitterIndex, ModuleType type, std::string* error = nullptr) {
        if (!asset || emitterIndex >= asset->emitters.size()) return Fail("Unknown emitter index.", error);
        auto& emitter = asset->emitters[emitterIndex];
        if (emitter.modules.size() >= MaxVfxModulesPerEmitter)
            return Fail("Module limit reached (" + std::to_string(MaxVfxModulesPerEmitter) + ").", error);
        if (type != ModuleType::Burst) {
            const auto existing = std::find_if(emitter.modules.begin(), emitter.modules.end(),
                                               [&](const auto& module) { return module.type == type; });
            if (existing != emitter.modules.end())
                return Fail(std::string("Emitter already has a ") + TypeName(type) + " module.", error);
        } else {
            std::size_t bursts = 0;
            for (const auto& module : emitter.modules) if (module.type == ModuleType::Burst) ++bursts;
            if (bursts >= MaxVfxBurstsPerEmitter)
                return Fail("Burst module limit reached (" + std::to_string(MaxVfxBurstsPerEmitter) + ").", error);
        }
        const Asset before = *asset;
        const std::string base = TypeName(type);
        std::string id = UniqueId(base, [&](const std::string& candidate) {
            return std::any_of(emitter.modules.begin(), emitter.modules.end(),
                               [&](const auto& module) { return module.id == candidate; });
        });
        emitter.modules.push_back(DefaultModule(type, id));
        CommitMutation(before, error);
        return Succeed("Added module " + id, error);
    }

    bool RemoveModule(std::size_t emitterIndex, std::size_t moduleIndex, std::string* error = nullptr) {
        if (!asset || emitterIndex >= asset->emitters.size()) return Fail("Unknown emitter index.", error);
        auto& modules = asset->emitters[emitterIndex].modules;
        if (moduleIndex >= modules.size()) return Fail("Unknown module index.", error);
        const Asset before = *asset;
        const std::string id = modules[moduleIndex].id;
        modules.erase(modules.begin() + static_cast<std::ptrdiff_t>(moduleIndex));
        CommitMutation(before, error);
        return Succeed("Removed module " + id, error);
    }

    bool AddExposedParameter(std::string* error = nullptr) {
        if (!asset) return Fail("No Flux asset is open.", error);
        if (asset->exposedParameters.size() >= MaxVfxExposedParameters)
            return Fail("Exposed parameter limit reached (" + std::to_string(MaxVfxExposedParameters) + ").", error);
        bool used[3] = {false, false, false};
        for (const auto& parameter : asset->exposedParameters)
            used[static_cast<int>(parameter.target)] = true;
        ExposedParameterTarget target = ExposedParameterTarget::TimeScale;
        if (used[0] && used[1] && used[2]) return Fail("All built-in exposed parameter targets are already used.", error);
        if (used[0]) target = used[1] ? ExposedParameterTarget::Seed : ExposedParameterTarget::RateScale;
        const Asset before = *asset;
        ExposedParameterDefinition parameter;
        parameter.id = UniqueId("parameter", [&](const std::string& id) {
            return std::any_of(asset->exposedParameters.begin(), asset->exposedParameters.end(),
                               [&](const auto& existing) { return existing.id == id; });
        });
        parameter.name = "Parameter";
        parameter.target = target;
        parameter.minValue = 0.0;
        parameter.maxValue = 100.0;
        if (target == ExposedParameterTarget::TimeScale && asset->timeScale > parameter.maxValue)
            parameter.maxValue = static_cast<double>(asset->timeScale);
        if (target == ExposedParameterTarget::RateScale && asset->rateScale > parameter.maxValue)
            parameter.maxValue = static_cast<double>(asset->rateScale);
        asset->exposedParameters.push_back(parameter);
        CommitMutation(before, error);
        return Succeed("Added exposed parameter " + parameter.id, error);
    }

    bool RemoveExposedParameter(std::size_t index, std::string* error = nullptr) {
        if (!asset || index >= asset->exposedParameters.size())
            return Fail("Unknown exposed parameter index.", error);
        const Asset before = *asset;
        const std::string id = asset->exposedParameters[index].id;
        asset->exposedParameters.erase(asset->exposedParameters.begin() + static_cast<std::ptrdiff_t>(index));
        CommitMutation(before, error);
        return Succeed("Removed exposed parameter " + id, error);
    }

    void RequestOpenAsset(std::string path) {
        if (path == currentPath) return;
        SaveHistoryState();
        if (!asset || !DirtyNow()) {
            std::string error;
            if (!OpenAsset(path, &error)) status = error;
            return;
        }
        pending = Pending::Open;
        pendingOpenPath = std::move(path);
        confirmPopupRequested = true;
    }

    void RequestCreateNewEffect() {
        SaveHistoryState();
        if (asset && DirtyNow()) {
            pending = Pending::New;
            confirmPopupRequested = true;
            return;
        }
        std::string error;
        if (!CreateNewEffect(&error)) status = error;
    }

    void RequestReloadAsset() {
        SaveHistoryState();
        if (!asset) return;
        if (DirtyNow()) {
            pending = Pending::Reload;
            confirmPopupRequested = true;
            return;
        }
        std::string error;
        if (!ReloadAsset(&error)) status = error;
    }

    void DrawModule(AssetModule& module, bool& removeRequested) {
        ImGui::InputText("Module ID", &module.id);
        ImGui::TextDisabled("Type: %s", TypeName(module.type));
        if (ImGui::Button("Remove Module")) removeRequested = true;
        switch (module.type) {
            case ModuleType::SpawnRate:
                ImGui::DragFloat("Rate (particles/s)", &module.rate, 0.5f, 0.0f, 100000.0f, "%.3f");
                break;
            case ModuleType::Burst: {
                ImGui::InputDouble("Time (s, relative to start)", &module.time, 0.05, 0.25, "%.3f");
                int count = module.count > static_cast<std::size_t>(std::numeric_limits<int>::max())
                    ? std::numeric_limits<int>::max() : static_cast<int>(module.count);
                if (ImGui::InputInt("Count", &count)) module.count = count < 0 ? 0u : static_cast<std::size_t>(count);
                break;
            }
            case ModuleType::InitialPosition:
            case ModuleType::InitialVelocity:
                ImGui::DragFloat3("Min", glm::value_ptr(module.min), 0.05f, -100000.0f, 100000.0f, "%.3f");
                ImGui::DragFloat3("Max", glm::value_ptr(module.max), 0.05f, -100000.0f, 100000.0f, "%.3f");
                break;
            case ModuleType::Lifetime:
                ImGui::DragFloat("Min Lifetime (s)", &module.minLifetime, 0.05f, 0.0f, 10000.0f, "%.3f");
                ImGui::DragFloat("Max Lifetime (s)", &module.maxLifetime, 0.05f, 0.0f, 10000.0f, "%.3f");
                break;
            case ModuleType::Gravity:
                ImGui::DragFloat3("Acceleration", glm::value_ptr(module.acceleration), 0.1f, -10000.0f, 10000.0f, "%.3f");
                break;
            case ModuleType::Drag:
                ImGui::DragFloat("Drag Coefficient", &module.drag, 0.05f, 0.0f, 1000.0f, "%.3f");
                break;
            case ModuleType::AngularVelocity:
                ImGui::DragFloat("Angular Velocity (rad/s)", &module.angularVelocity, 0.05f, -1000.0f, 1000.0f, "%.3f");
                break;
            case ModuleType::SizeOverLife:
                ImGui::DragFloat("Start Size", &module.startSize, 0.02f, 0.0f, 10000.0f, "%.3f");
                ImGui::DragFloat("End Size", &module.endSize, 0.02f, 0.0f, 10000.0f, "%.3f");
                ImGui::DragFloat("Aspect (width / height)", &module.aspectRatio, 0.02f, 0.0f, 1000.0f, "%.3f");
                break;
            case ModuleType::ColorOverLife: {
                ImGui::TextUnformatted("Linear HDR color keys");
                int removeColor = -1;
                for (std::size_t k = 0; k < module.colors.size(); ++k) {
                    ImGui::PushID(static_cast<int>(k));
                    ImGui::DragFloat4("Color", glm::value_ptr(module.colors[k]), 0.05f, 0.0f, 100.0f, "%.2f");
                    ImGui::SameLine();
                    ImGui::BeginDisabled(module.colors.size() <= 1);
                    if (ImGui::SmallButton("Remove")) removeColor = static_cast<int>(k);
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                if (removeColor >= 0)
                    module.colors.erase(module.colors.begin() + removeColor);
                ImGui::BeginDisabled(module.colors.size() >= MaxVfxColorStops);
                if (ImGui::SmallButton("Add Color Stop")) module.colors.push_back(glm::vec4(1.0f));
                ImGui::EndDisabled();
                break;
            }
        }
    }

    void DrawEmitters() {
        if (!asset) return;
        bool addEmitter = false;
        std::optional<std::size_t> removeEmitter;
        std::optional<std::pair<std::size_t, Flux::ModuleType>> addModule;
        std::optional<std::pair<std::size_t, std::size_t>> removeModule;
        if (ImGui::CollapsingHeader("Emitters", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (ImGui::Button("Add Emitter")) addEmitter = true;
            for (std::size_t i = 0; i < asset->emitters.size(); ++i) {
                auto& emitter = asset->emitters[i];
                ImGui::PushID(static_cast<int>(i));
                const std::string header = "Emitter " + std::to_string(i + 1) + "##emitter";
                const bool open = ImGui::CollapsingHeader(header.c_str(), i == 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0);
                if (open) {
                    ImGui::Checkbox("Enabled", &emitter.enabled);
                    ImGui::InputText("Emitter ID", &emitter.id);
                    ImGui::InputText("Display Name", &emitter.name);
                    std::string preview = emitter.material;
                    if (preview != "procedural" &&
                        std::none_of(asset->materials.begin(), asset->materials.end(),
                                     [&](const auto& m) { return m.id == emitter.material; }))
                        preview += " (missing)";
                    if (ImGui::BeginCombo("Material", preview.c_str())) {
                        if (ImGui::Selectable("procedural", emitter.material == "procedural"))
                            emitter.material = "procedural";
                        for (const auto& material : asset->materials) {
                            if (ImGui::Selectable(material.id.c_str(), emitter.material == material.id))
                                emitter.material = material.id;
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::InputDouble("Start Delay (s)", &emitter.startDelay, 0.05, 0.25, "%.3f");
                    ImGui::InputDouble("Emission Duration (s)", &emitter.duration, 0.05, 0.25, "%.3f");
                    int capacity = emitter.capacity > static_cast<std::size_t>(std::numeric_limits<int>::max())
                        ? std::numeric_limits<int>::max() : static_cast<int>(emitter.capacity);
                    if (ImGui::InputInt("Capacity", &capacity))
                        emitter.capacity = capacity < 0 ? 0u : static_cast<std::size_t>(capacity);
                    int frame = emitter.atlasFrame > static_cast<std::uint32_t>(std::numeric_limits<int>::max())
                        ? std::numeric_limits<int>::max() : static_cast<int>(emitter.atlasFrame);
                    if (ImGui::InputInt("Initial Atlas Frame", &frame))
                        emitter.atlasFrame = frame < 0 ? 0u : static_cast<std::uint32_t>(frame);
                    if (ImGui::Button("Remove Emitter")) removeEmitter = i;

                    ImGui::Separator();
                    ImGui::TextUnformatted("Modules");
                    for (std::size_t j = 0; j < emitter.modules.size(); ++j) {
                        auto& module = emitter.modules[j];
                        ImGui::PushID(static_cast<int>(j));
                        const std::string moduleHeader = std::string(TypeName(module.type)) + "##module";
                        if (ImGui::CollapsingHeader(moduleHeader.c_str())) {
                            bool removeRequested = false;
                            DrawModule(module, removeRequested);
                            if (removeRequested) removeModule = std::make_pair(i, j);
                        }
                        ImGui::PopID();
                    }
                    if (ImGui::BeginCombo("Add Module", "Choose module type")) {
                        const ModuleType types[] = {
                            ModuleType::SpawnRate, ModuleType::Burst, ModuleType::InitialPosition,
                            ModuleType::InitialVelocity, ModuleType::Lifetime, ModuleType::Gravity,
                            ModuleType::Drag, ModuleType::AngularVelocity, ModuleType::SizeOverLife,
                            ModuleType::ColorOverLife
                        };
                        for (ModuleType type : types) {
                            const bool singleton = type != ModuleType::Burst;
                            const bool present = singleton && std::any_of(emitter.modules.begin(), emitter.modules.end(),
                                [&](const auto& module) { return module.type == type; });
                            const bool full = emitter.modules.size() >= MaxVfxModulesPerEmitter;
                            if (ImGui::Selectable(TypeName(type), false,
                                    (present || full) ? ImGuiSelectableFlags_Disabled : 0) && !present && !full)
                                addModule = std::make_pair(i, type);
                        }
                        ImGui::EndCombo();
                    }
                }
                ImGui::PopID();
            }
        }
        if (addEmitter) AddEmitter();
        if (removeEmitter) RemoveEmitter(*removeEmitter);
        if (addModule) AddModule(addModule->first, addModule->second);
        if (removeModule) RemoveModule(removeModule->first, removeModule->second);
    }

    void DrawMaterials() {
        if (!asset) return;
        bool addMaterial = false;
        std::optional<std::size_t> removeMaterial;
        if (ImGui::CollapsingHeader("Materials", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (ImGui::Button("Add Material")) addMaterial = true;
            for (std::size_t i = 0; i < asset->materials.size(); ++i) {
                auto& material = asset->materials[i];
                const bool referenced = std::any_of(asset->emitters.begin(), asset->emitters.end(),
                    [&](const auto& emitter) { return emitter.material == material.id; });
                ImGui::PushID(static_cast<int>(i));
                const std::string header = "Material " + std::to_string(i + 1) + "##material";
                if (ImGui::CollapsingHeader(header.c_str(), i == 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0)) {
                    ImGui::InputText("Material ID", &material.id);
                    ImGui::InputText("Display Name", &material.name);
                    int kind = material.kind == AssetMaterialKind::Texture ? 1 : 0;
                    if (ImGui::Combo("Kind", &kind, "Procedural\0Texture\0")) {
                        material.kind = kind == 0 ? AssetMaterialKind::Procedural : AssetMaterialKind::Texture;
                        if (material.kind == AssetMaterialKind::Procedural) {
                            material.texture.clear();
                            material.role = MaterialTextureRole::Color;
                            material.atlas.reset();
                        }
                    }
                    if (material.kind == AssetMaterialKind::Texture) {
                        ImGui::InputText("Texture Path", &material.texture);
                        int role = material.role == MaterialTextureRole::Data ? 1 : 0;
                        if (ImGui::Combo("Texture Role", &role, "Color\0Data\0"))
                            material.role = role == 1 ? MaterialTextureRole::Data : MaterialTextureRole::Color;
                        bool atlas = material.atlas.has_value();
                        if (ImGui::Checkbox("Use Atlas Grid", &atlas)) {
                            if (atlas) material.atlas = AssetAtlas{};
                            else material.atlas.reset();
                        }
                        if (material.atlas) {
                            int columns = static_cast<int>(std::min<std::uint32_t>(material.atlas->columns, 1000000));
                            int rows = static_cast<int>(std::min<std::uint32_t>(material.atlas->rows, 1000000));
                            if (ImGui::InputInt("Atlas Columns", &columns))
                                material.atlas->columns = columns < 0 ? 0u : static_cast<std::uint32_t>(columns);
                            if (ImGui::InputInt("Atlas Rows", &rows))
                                material.atlas->rows = rows < 0 ? 0u : static_cast<std::uint32_t>(rows);
                            ImGui::DragFloat("Atlas Padding", &material.atlas->padding, 0.005f, 0.0f, 0.49f, "%.4f");
                        }
                    }
                    ImGui::DragFloat("Emissive Intensity", &material.emissiveIntensity, 0.05f, 0.0f, 10000.0f, "%.3f");
                    ImGui::DragFloat4("Tint (linear HDR)", glm::value_ptr(material.tint), 0.05f, 0.0f, 100.0f, "%.3f");
                    ImGui::BeginDisabled(referenced);
                    if (ImGui::Button("Remove Material")) removeMaterial = i;
                    ImGui::EndDisabled();
                    if (referenced) ImGui::SetItemTooltip("Referenced by an emitter; change its material first.");
                }
                ImGui::PopID();
            }
        }
        if (addMaterial) AddMaterial();
        if (removeMaterial) RemoveMaterial(*removeMaterial);
    }

    void DrawExposedParameters() {
        if (!asset) return;
        bool addParameter = false;
        std::optional<std::size_t> removeParameter;
        if (ImGui::CollapsingHeader("Exposed Parameters")) {
            if (ImGui::Button("Add Exposed Parameter")) addParameter = true;
            for (std::size_t i = 0; i < asset->exposedParameters.size(); ++i) {
                auto& parameter = asset->exposedParameters[i];
                ImGui::PushID(static_cast<int>(i));
                const std::string header = "Parameter " + std::to_string(i + 1) + "##exposed";
                if (ImGui::CollapsingHeader(header.c_str())) {
                    ImGui::InputText("Parameter ID", &parameter.id);
                    ImGui::InputText("Display Name", &parameter.name);
                    int target = static_cast<int>(parameter.target);
                    if (ImGui::Combo("Target", &target, "Time Scale\0Rate Scale\0Seed\0")) {
                        parameter.target = static_cast<ExposedParameterTarget>(std::clamp(target, 0, 2));
                        if (parameter.target == ExposedParameterTarget::TimeScale &&
                            asset->timeScale > parameter.maxValue)
                            parameter.maxValue = static_cast<double>(asset->timeScale);
                        if (parameter.target == ExposedParameterTarget::RateScale &&
                            asset->rateScale > parameter.maxValue)
                            parameter.maxValue = static_cast<double>(asset->rateScale);
                    }
                    if (parameter.target != ExposedParameterTarget::Seed) {
                        ImGui::InputDouble("Minimum Value", &parameter.minValue, 0.05, 0.25, "%.3f");
                        ImGui::InputDouble("Maximum Value", &parameter.maxValue, 0.05, 0.25, "%.3f");
                    } else {
                        ImGui::TextDisabled("Seed uses the effect seed as its default.");
                    }
                    if (ImGui::Button("Remove Parameter")) removeParameter = i;
                }
                ImGui::PopID();
            }
        }
        if (addParameter) AddExposedParameter();
        if (removeParameter) RemoveExposedParameter(*removeParameter);
    }

    void DrawEditor() {
        if (!asset) {
            ImGui::TextWrapped("Select a .vfx effect from the project list or create a new effect. "
                               "Assets are loaded and saved through the project VFS.");
            return;
        }
        ImGui::TextUnformatted(asset->name.c_str());
        ImGui::SameLine();
        if (DirtyNow()) {
            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.3f, 1.0f), "(unsaved)");
        } else {
            ImGui::TextDisabled("(saved)");
        }
        ImGui::TextDisabled("%s", currentPath.c_str());
        if (!status.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextWrapped("%s", status.c_str());
            ImGui::PopTextWrapPos();
        }
        if (!diagnostics.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.35f, 1.0f));
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextWrapped("Validation: %s", diagnostics.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        } else if (compiled) {
            ImGui::TextDisabled("Compiled: %zu emitters, %zu materials, capacity %zu",
                                compiled->emitters.size(), compiled->materials.size(), compiled->totalCapacity);
        }
        if (ImGui::CollapsingHeader("Viewport Preview", ImGuiTreeNodeFlags_DefaultOpen)) {
            bool enabled = previewEnabled;
            if (ImGui::Checkbox("Show in Editor Viewport", &enabled)) SetPreviewEnabled(enabled);
            if (ImGui::Button("Play")) PlayPreview();
            ImGui::SameLine();
            if (ImGui::Button("Pause")) PausePreview();
            ImGui::SameLine();
            if (ImGui::Button("Restart")) RestartPreview();
            if (const auto status = PreviewStatus()) {
                ImGui::Text("State: %s  Time: %.2f s  Particles: %zu",
                            PlaybackName(status->playback), status->time, status->particles);
            } else {
                ImGui::TextDisabled("Preview available after a valid effect compiles.");
            }
            if (!previewError.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.35f, 1.0f));
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextWrapped("%s", previewError.c_str());
                ImGui::PopTextWrapPos();
                ImGui::PopStyleColor();
            }
            const bool attached = PreviewAttached();
            if (attached) {
                ImGui::Text("Attached to entity: %s", AttachedEntityName().c_str());
                if (ImGui::Button("Detach from Entity")) DetachPreview();
                if (const auto* entity = AttachedEntity())
                    ImGui::TextDisabled("Entity origin: %.2f, %.2f, %.2f", entity->origin.x, entity->origin.y, entity->origin.z);
            } else {
                const auto* selected = SelectedEntity();
                ImGui::BeginDisabled(selected == nullptr || !CanAttachPreview());
                if (ImGui::Button("Attach Preview to Selected Entity"))
                    AttachPreviewToEntity(selectedEntityIndex);
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (selected) {
                    const auto& label = selected->targetName.empty() ? selected->className : selected->targetName;
                    ImGui::TextDisabled("%s", label.c_str());
                } else {
                    ImGui::TextDisabled("Select an entity in Scene Hierarchy to attach this effect.");
                }
                if (ImGui::DragScalarN("Preview Origin", ImGuiDataType_Double,
                                       glm::value_ptr(previewTransform.translation), 3, 0.1, nullptr, nullptr, "%.2f")) {
                    SetPreviewTransform(previewTransform);
                }
            }
            ImGui::TextDisabled(attached
                ? "Attached previews follow the entity origin and remain visible in Editor while the workspace is closed."
                : "Shown in the editor viewport while this workspace is open.");
        }
        ImGui::Separator();
        if (ImGui::CollapsingHeader("Effect", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::InputText("Display Name", &asset->name);
            ImGui::InputTextMultiline("Description", &asset->description, ImVec2(-FLT_MIN, 72.0f));
            ImGui::InputDouble("Duration (s)", &asset->duration, 0.05, 0.25, "%.3f");
            ImGui::Checkbox("Looping", &asset->looping);
            ImGui::InputScalar("Seed", ImGuiDataType_U32, &asset->seed);
            ImGui::DragFloat("Time Scale", &asset->timeScale, 0.05f, 0.0f, 100.0f, "%.3f");
            ImGui::DragFloat("Rate Scale", &asset->rateScale, 0.05f, 0.0f, 100.0f, "%.3f");
            int space = asset->simulationSpace == SimulationSpace::World ? 1 : 0;
            if (ImGui::Combo("Simulation Space", &space, "Local\0World\0"))
                asset->simulationSpace = space == 1 ? SimulationSpace::World : SimulationSpace::Local;
        }
        DrawEmitters();
        DrawMaterials();
        DrawExposedParameters();
    }

    void Draw(bool* open) {
        if (!open || !*open) return;
        ImGui::SetNextWindowSize(ImVec2(1180.0f, 740.0f), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin("Flux Workspace", open)) {
            ImGui::End();
            return;
        }

        if (confirmPopupRequested) {
            ImGui::OpenPopup("Discard unsaved changes?##flux");
            confirmPopupRequested = false;
        }
        if (ImGui::BeginPopupModal("Discard unsaved changes?##flux", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("The current effect has unsaved changes.");
            ImGui::TextUnformatted("Discard them and continue?");
            ImGui::Separator();
            if (ImGui::Button("Discard", ImVec2(120, 0))) {
                ImGui::CloseCurrentPopup();
                ExecutePending();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(120, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                pending = Pending::None;
                pendingOpenPath.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        ImGui::BeginDisabled(!asset);
        if (ImGui::Button("Save")) SaveAsset();
        ImGui::SameLine();
        if (ImGui::Button("Reload")) RequestReloadAsset();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!asset || undoStack.empty());
        if (ImGui::Button("Undo")) Undo();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!asset || redoStack.empty());
        if (ImGui::Button("Redo")) Redo();
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("New Effect")) RequestCreateNewEffect();
        if (!status.empty() && !asset) ImGui::TextWrapped("%s", status.c_str());

        ImGui::Separator();
        ImGui::BeginChild("##FluxAssetList", ImVec2(230.0f, 0.0f), true);
        ImGui::TextUnformatted("Project .vfx assets");
        if (projectRoot.empty()) {
            ImGui::TextDisabled("No project open.");
        } else if (!assetListError.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", assetListError.c_str());
            ImGui::PopTextWrapPos();
        }
        if (ImGui::SmallButton("Refresh")) RefreshAssets();
        for (const auto& path : assets) {
            std::string label = path;
            constexpr std::string_view prefix = "project://";
            if (label.rfind(prefix, 0) == 0) label.erase(0, prefix.size());
            ImGui::PushID(path.c_str());
            if (ImGui::Selectable(label.c_str(), path == currentPath)) RequestOpenAsset(path);
            ImGui::PopID();
        }
        if (assets.empty() && !projectRoot.empty())
            ImGui::TextDisabled("No .vfx assets under assets/");
        ImGui::EndChild();

        ImGui::SameLine();
        ImGui::BeginChild("##FluxEditor", ImVec2(0.0f, 0.0f), true);
        DrawEditor();
        ImGui::EndChild();

        ImGui::End();
        if (!ImGui::IsAnyItemActive()) CommitPendingEdit(false);
    }
};

FluxWorkspace::FluxWorkspace() : impl_(std::make_unique<Impl>()) {}
FluxWorkspace::~FluxWorkspace() = default;

void FluxWorkspace::SetProjectRoot(const std::string& root) {
    if (impl_->projectRoot == root) {
        impl_->RefreshAssets();
        return;
    }
    impl_->ResetContent();
    impl_->projectRoot = root;
    impl_->RefreshAssets();
}

void FluxWorkspace::Reset() {
    impl_->ResetContent();
    impl_->projectRoot.clear();
}

void FluxWorkspace::RefreshAssets() { impl_->RefreshAssets(); }
bool FluxWorkspace::OpenAsset(std::string_view path, std::string* error) { return impl_->OpenAsset(path, error); }
void FluxWorkspace::RequestOpenAsset(std::string path) { impl_->RequestOpenAsset(std::move(path)); }
bool FluxWorkspace::CreateNewEffect(std::string* error) { return impl_->CreateNewEffect(error); }
void FluxWorkspace::RequestCreateNewEffect() { impl_->RequestCreateNewEffect(); }
bool FluxWorkspace::SaveAsset(std::string* error) { return impl_->SaveAsset(error); }
bool FluxWorkspace::ReloadAsset(std::string* error) { return impl_->ReloadAsset(error); }
void FluxWorkspace::RequestReloadAsset() { impl_->RequestReloadAsset(); }
bool FluxWorkspace::AddEmitter(std::string* error) { return impl_->AddEmitter(error); }
bool FluxWorkspace::RemoveEmitter(std::size_t index, std::string* error) { return impl_->RemoveEmitter(index, error); }
bool FluxWorkspace::AddMaterial(std::string* error) { return impl_->AddMaterial(error); }
bool FluxWorkspace::RemoveMaterial(std::size_t index, std::string* error) { return impl_->RemoveMaterial(index, error); }
bool FluxWorkspace::AddModule(std::size_t emitterIndex, Flux::ModuleType type, std::string* error) {
    return impl_->AddModule(emitterIndex, type, error);
}
bool FluxWorkspace::RemoveModule(std::size_t emitterIndex, std::size_t moduleIndex, std::string* error) {
    return impl_->RemoveModule(emitterIndex, moduleIndex, error);
}
bool FluxWorkspace::AddExposedParameter(std::string* error) { return impl_->AddExposedParameter(error); }
bool FluxWorkspace::RemoveExposedParameter(std::size_t index, std::string* error) {
    return impl_->RemoveExposedParameter(index, error);
}
bool FluxWorkspace::Undo() { return impl_->Undo(); }
bool FluxWorkspace::Redo() { return impl_->Redo(); }
bool FluxWorkspace::CanUndo() const { return impl_->asset && !impl_->undoStack.empty(); }
bool FluxWorkspace::CanRedo() const { return impl_->asset && !impl_->redoStack.empty(); }
bool FluxWorkspace::IsDirty() const { return impl_->DirtyNow(); }
bool FluxWorkspace::HasAsset() const { return impl_->asset.has_value(); }

const Flux::Asset* FluxWorkspace::CurrentAsset() const { return impl_->asset ? &*impl_->asset : nullptr; }
const std::string& FluxWorkspace::CurrentPath() const { return impl_->currentPath; }
const std::string& FluxWorkspace::Status() const { return impl_->status; }
const std::string& FluxWorkspace::Diagnostics() const { return impl_->diagnostics; }
const std::vector<std::string>& FluxWorkspace::Assets() const { return impl_->assets; }
const std::shared_ptr<const Flux::CompiledEffect>& FluxWorkspace::Compiled() const { return impl_->compiled; }
void FluxWorkspace::Draw(bool* open) { impl_->Draw(open); }
void FluxWorkspace::SetRenderer(IRenderer* renderer) { impl_->SetRenderer(renderer); }
void FluxWorkspace::PreparePreview(IRenderer& renderer, float frameDelta, bool editorState, bool workspaceVisible) {
    impl_->PreparePreview(renderer, frameDelta, editorState, workspaceVisible);
}
void FluxWorkspace::GatherPreviewBillboards(BillboardSink& sink) const { impl_->GatherPreviewBillboards(sink); }
void FluxWorkspace::SetScene(Scene* scene, int selectedEntityIndex) {
    impl_->SetScene(scene, selectedEntityIndex);
}
bool FluxWorkspace::AttachPreviewToEntity(int entityIndex, std::string* error) {
    return impl_->AttachPreviewToEntity(entityIndex, error);
}
void FluxWorkspace::DetachPreview() { impl_->DetachPreview(); }
bool FluxWorkspace::PreviewAttached() const { return impl_->PreviewAttached(); }
bool FluxWorkspace::PreviewAttachedVisible() const { return impl_->PreviewAttachedVisible(); }
std::string FluxWorkspace::TakePendingSceneReload() {
    std::string path = std::move(impl_->pendingSceneReloadPath);
    impl_->pendingSceneReloadPath.clear();
    return path;
}
int FluxWorkspace::AttachedEntityIndex() const { return impl_->AttachedEntityIndex(); }
std::string FluxWorkspace::AttachedEntityName() const { return impl_->AttachedEntityName(); }
bool FluxWorkspace::PlayPreview() { return impl_->PlayPreview(); }
bool FluxWorkspace::PausePreview() { return impl_->PausePreview(); }
bool FluxWorkspace::RestartPreview() { return impl_->RestartPreview(); }
bool FluxWorkspace::SetPreviewEnabled(bool enabled) { return impl_->SetPreviewEnabled(enabled); }
bool FluxWorkspace::SetPreviewTransform(const Flux::InstanceTransform& transform) {
    return impl_->SetPreviewTransform(transform);
}
std::optional<Flux::EffectStatus> FluxWorkspace::PreviewStatus() const { return impl_->PreviewStatus(); }
const std::string& FluxWorkspace::PreviewError() const { return impl_->previewError; }

} // namespace Crescendo

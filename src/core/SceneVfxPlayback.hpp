#pragma once

#include <crescendo/Billboard.hpp>

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

namespace Crescendo {
    class BillboardSink;
    class CBaseEntity;
    class IRenderer;
    class Scene;

    // Renderer-independent playback of Flux effects attached to scene entities.
    // Owns its own Flux::Runtime and per-entity Flux::Instances; renderer
    // material handles are registered through IRenderer and released before
    // the renderer is torn down. Single-threaded.
    class SceneVfxPlayback final : public SceneBillboardSource {
    public:
        SceneVfxPlayback();
        ~SceneVfxPlayback();
        SceneVfxPlayback(const SceneVfxPlayback&) = delete;
        SceneVfxPlayback& operator=(const SceneVfxPlayback&) = delete;

        void SetRenderer(IRenderer* renderer);
        void SetScene(Scene* scene);
        void Sync();
        void Advance(float frameDelta);
        void Restart();
        void GatherSceneBillboards(BillboardSink& sink) override;
        void GatherBillboards(BillboardSink& sink);
        bool ReloadAsset(std::string_view path, std::string* error = nullptr) override;
        void SetWorkspacePreviewEntity(const CBaseEntity* entity) override;
        void Reset();

        std::size_t ActiveInstanceCount() const;
        const std::string& LastError() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl;
    };
} // namespace Crescendo

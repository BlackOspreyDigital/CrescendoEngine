#pragma once

#include <crescendo/Component.hpp>
#include <crescendo/Heightfield.hpp>
#include <array>
#include <optional>

namespace Crescendo {
    class IRenderer;
    class Scene;
    struct TerrainTileNeighbor;
    struct TerrainTileView;

    class TerrainComponent final : public Component {
    public:
        TerrainComponent(IRenderer& renderer, Scene& scene);
        ~TerrainComponent() override;
        std::string GetName() const override { return "Terrain"; }

        const Heightfield& Data() const { return field; }
        uint64_t SurfaceRevision() const { return surfaceRevision; }
        bool HasPaintedSurface() const { return paintedSurface; }
        const std::array<int, 2>& LayerTextureIDs() const { return layerTextureIDs; }
        // A failed commit leaves the authored grid, mesh and collider unchanged.
        const char* Commit(Heightfield next, const std::vector<TerrainTileView>* neighbors = nullptr);
        // Draw brush samples on the committed grid without changing its data or collider.
        const char* Preview(const Heightfield& draft, const std::vector<TerrainTileView>& neighbors);
        std::optional<double> HeightAt(glm::dvec2 worldXY) const;
        std::optional<glm::dvec3> RayHit(glm::dvec3 start, glm::dvec3 displacement) const;

    private:
        friend const char* RefreshTerrainMeshes(Scene& scene);
        const char* PreviewMesh(const Heightfield& draft, const std::vector<TerrainTileNeighbor>& neighbors);

        IRenderer& renderer;
        Scene& scene;
        Heightfield field;
        std::array<int, 2> layerTextureIDs{};
        std::array<int, 2> layerTextureCache{-1, -1};
        glm::dvec3 colliderOrigin{0.0};
        int meshSlot = -1;
        uint64_t surfaceRevision = 1;
        bool paintedSurface = false;
        bool meshPreviewed = false;
    };

    const char* RefreshTerrainMeshes(Scene& scene);
}

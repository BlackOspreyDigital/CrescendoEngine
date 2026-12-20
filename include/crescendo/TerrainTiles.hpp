#pragma once

#include <crescendo/Heightfield.hpp>

namespace Crescendo {
    struct TerrainTileView {
        glm::dvec3 origin;
        const Heightfield* field;
    };

    struct TerrainTileEdit {
        glm::dvec3 origin;
        Heightfield* field;
        bool changed = false;
    };

    struct TerrainTileNeighbor {
        const Heightfield* field;
        glm::ivec2 offset; // Neighbor origin in the current tile's grid coordinates.
    };

    bool TerrainTilesStitch(TerrainTileView a, TerrainTileView b);
    const char* CheckTerrainTilePlacement(TerrainTileView proposed, const std::vector<TerrainTileView>& existing);
    const char* StitchNewTerrainTile(TerrainTileEdit tile, const std::vector<TerrainTileView>& existing);
    std::vector<TerrainTileNeighbor> TerrainTileNeighbors(TerrainTileView tile, const std::vector<TerrainTileView>& existing);
    glm::dvec3 TerrainTileNormal(const Heightfield& field, const std::vector<TerrainTileNeighbor>& neighbors, int x, int y);
    void ApplyTerrainTileBrush(std::vector<TerrainTileEdit>& tiles, glm::dvec2 center, float radius, float strength,
                               TerrainBrush mode, double worldTarget);
    void ApplyTerrainTilePaint(std::vector<TerrainTileEdit>& tiles, glm::dvec2 center, float radius, float strength,
                               TerrainPaint layer);
    void CopySharedTerrainSamples(TerrainTileView source, TerrainTileEdit& destination);
}

#pragma once

namespace Crescendo {
    class RoadSplineComponent;
    class TerrainComponent;

    // Grade only the terrain. The road remains unchanged.
    const char* GradeTerrainToRoad(TerrainComponent& terrain, const RoadSplineComponent& road, float falloff);
    // Paint a Dirt-to-Grass shoulder without changing either surface or collision.
    const char* PaintTerrainRoadShoulder(TerrainComponent& terrain, const RoadSplineComponent& road, float falloff);
}

#include "scene/components/TerrainComponent.hpp"
#include "scene/Scene.hpp"
#include "scene/TerrainTiles.hpp"
#include "servers/physics/PhysicsServer.hpp"
#include "servers/rendering/IRenderer.hpp"
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <exception>
#include <utility>

namespace Crescendo {
namespace {
    struct OwnCollider final : JPH::BodyFilter {
        explicit OwnCollider(JPH::BodyID id) : id(id) {}
        bool ShouldCollide(const JPH::BodyID& other) const override { return other == id; }
        JPH::BodyID id;
    };

    // Find the interval between the actual float positions used in both meshes.
    std::pair<int, double> gridInterval(double position, double size, int cells) {
        int cell = std::clamp(static_cast<int>(position / size * cells), 0, cells - 1);
        auto coordinate = [&](int gridIndex) { return double(HeightfieldGrid::Coordinate(size, cells, gridIndex)); };
        if (cell > 0 && position < coordinate(cell)) --cell;
        else if (cell + 1 < cells && position >= coordinate(cell + 1)) ++cell;
        const double left = coordinate(cell);
        return {cell, (position - left) / (coordinate(cell + 1) - left)};
    }

    std::vector<TerrainTileView> committedTileViews(const Scene& scene, const TerrainComponent* exclude = nullptr) {
        std::vector<TerrainTileView> views;
        for (auto* entity : scene.entities) {
            const auto* terrain = entity ? entity->GetComponent<TerrainComponent>() : nullptr;
            if (terrain && terrain != exclude && !terrain->Data().heights.empty())
                views.push_back({entity->origin, &terrain->Data()});
        }
        return views;
    }

    glm::dvec2 surfaceOffset(const Heightfield& field, glm::dvec2 origin) {
        return origin - field.surfaceAnchor.value_or(origin);
    }

    std::vector<Vertex> buildTerrainVertices(const Heightfield& field, const std::vector<TerrainTileNeighbor>& neighbors,
                                              glm::dvec2 metersOffset, bool painted) {
        std::vector<Vertex> vertices;
        vertices.reserve(field.heights.size());
        const auto step = field.size / glm::dvec2(field.cells);
        for (int y = 0; y <= field.cells.y; ++y) {
            const double localY = field.size.y * (double(y) / field.cells.y);
            for (int x = 0; x <= field.cells.x; ++x) {
                const size_t index = vertices.size();
                const double localX = field.size.x * (double(x) / field.cells.x);
                const bool seam = !neighbors.empty() && (x == 0 || x == field.cells.x || y == 0 || y == field.cells.y);
                const auto normal = seam ? TerrainTileNormal(field, neighbors, x, y)
                    : HeightfieldGrid::Normal(field.heights, field.cells, step, x, y);
                const auto tangent = glm::normalize(glm::dvec3(normal.z, 0.0, -normal.x));
                Vertex v{};
                v.pos = {float(localX), float(localY), field.heights[index]};
                // Painted terrain uses the color varying for anchor-relative meter coordinates.
                v.color = painted ? glm::vec3(float(localX + metersOffset.x), float(localY + metersOffset.y), 1.0f)
                    : glm::vec3(1.0f);
                v.normal = glm::vec3(normal);
                v.tangent = glm::vec3(tangent);
                v.bitangent = glm::vec3(glm::cross(normal, tangent));
                v.texCoord = {float(x) / field.cells.x, float(y) / field.cells.y};
                v.texCoord1 = painted ? field.surfaceWeights[index] : v.texCoord;
                v.lightmapUV = glm::vec2(0.0f);
                vertices.push_back(v);
            }
        }
        return vertices;
    }

    std::array<int, 2> loadLayerTextures(IRenderer& renderer, const Heightfield& field, bool hasGrass, bool hasDirt,
                                         std::array<int, 2>& cache) {
        const auto acquire = [&](size_t layer, bool active, const std::string& path) {
            if (!active || path.empty()) return 0;
            if (cache[layer] < 0) cache[layer] = renderer.acquireTexture(path);
            return cache[layer];
        };
        return {acquire(0, hasGrass, field.grassTexture), acquire(1, hasDirt, field.dirtTexture)};
    }

    bool updateTerrainVertices(IRenderer& renderer, int meshSlot, [[maybe_unused]] glm::ivec2 cells,
                               const std::vector<Vertex>& vertices) {
#ifdef __EMSCRIPTEN__
        // WebGPU only implements full procedural mesh uploads.
        std::vector<uint32_t> indices;
        HeightfieldGrid::BuildIndices(cells, indices);
        return renderer.setProceduralMesh(meshSlot, vertices, indices) >= 0;
#else
        return renderer.updateMesh(meshSlot, vertices);
#endif
    }

    const char* previewException(const std::exception& error) {
        std::cerr << "[Terrain] " << error.what() << '\n';
        return "Could not update the terrain preview.";
    }
}

TerrainComponent::TerrainComponent(IRenderer& renderer, Scene& scene) : renderer(renderer), scene(scene) {}

TerrainComponent::~TerrainComponent() {
    if (meshSlot >= 0) renderer.setProceduralMesh(meshSlot, {}, {});
}

const char* TerrainComponent::Commit(Heightfield next, const std::vector<TerrainTileView>* neighbors) {
    if (!HeightfieldGrid::ValidLayout(next) ||
        next.size.x > std::numeric_limits<float>::max() || next.size.y > std::numeric_limits<float>::max())
        return "Use positive finite terrain dimensions and 1–256 cells per axis.";
    const auto step = next.size / glm::dvec2(next.cells);
    if (step.x < std::numeric_limits<float>::min() || step.y < std::numeric_limits<float>::min())
        return "Terrain cells are too small to represent.";
    if (!std::all_of(next.heights.begin(), next.heights.end(), [](float h) { return std::isfinite(h); }))
        return "Terrain elevations must be finite.";
    if (!owner || !scene.physics || !scene.physics->bodyInterface) return "Terrain requires an entity and physics scene.";
    if (!std::isfinite(owner->origin.x) || !std::isfinite(owner->origin.y) || !std::isfinite(owner->origin.z))
        return "Terrain origin must be finite.";
    const auto metersOffset = surfaceOffset(next, glm::dvec2(owner->origin));
    const auto representable = [](double meters) { return std::abs(meters) <= std::numeric_limits<float>::max(); };
    if (!representable(metersOffset.x) || !representable(metersOffset.y) ||
        !representable(metersOffset.x + next.size.x) || !representable(metersOffset.y + next.size.y))
        return "Terrain paint coordinates must be finite and representable.";
    const auto validTile = [](float tile) { return std::isfinite(tile) && tile >= 0.1f && tile <= 512.0f; };
    if (!validTile(next.grassTileMeters) || !validTile(next.dirtTileMeters))
        return "Terrain material tiles must be 0.1–512 meters.";
    if (!next.surfaceWeights.empty() && next.surfaceWeights.size() != next.heights.size())
        return "Terrain material weights must match the heightfield grid.";
    bool hasGrass = false, hasDirt = false;
    for (auto& weights : next.surfaceWeights) {
        const float total = weights.x + weights.y;
        if (!std::isfinite(total) || weights.x < 0.0f || weights.y < 0.0f || total > 1.00001f)
            return "Terrain material weights must be finite, nonnegative and sum to at most one.";
        if (total > 1.0f) weights /= total; // Interpolation can overshoot by one float rounding step.
        hasGrass |= weights.x > 0.0f;
        hasDirt |= weights.y > 0.0f;
    }
    if (!hasGrass && !hasDirt) next.surfaceWeights.clear();

    const bool hadField = !field.heights.empty() && field.size.x > 0.0 && field.size.y > 0.0;
    const glm::dvec2 oldMin(colliderOrigin.x, colliderOrigin.y);
    const glm::dvec2 oldMax = oldMin + field.size;
    const glm::dvec2 newMin(owner->origin.x, owner->origin.y);
    const glm::dvec2 newMax = newMin + next.size;

    auto& physics = *scene.physics;
    auto& bodies = physics.entityBodyMap;
    const bool geometryChanged = meshSlot < 0 || colliderOrigin != owner->origin || field.size != next.size ||
        field.cells != next.cells || field.heights != next.heights;
    // An explicit neighborhood is authoritative, even when only a neighbor's samples changed.
    const bool meshChanged = geometryChanged || meshPreviewed || neighbors || field.surfaceWeights != next.surfaceWeights ||
        ((hasGrass || hasDirt) && field.surfaceAnchor != next.surfaceAnchor);
    std::array<int, 2> textureIDs{};
    auto textureCache = layerTextureCache;
    if (next.grassTexture != field.grassTexture) textureCache[0] = -1;
    if (next.dirtTexture != field.dirtTexture) textureCache[1] = -1;
    JPH::BodyID nextBody;
    JPH::BodyID previousBody;
    bool inserted = false;
    std::string className;
    int uploaded = meshSlot;
    const auto removeBody = [&](JPH::BodyID id) {
        physics.bodyInterface->RemoveBody(id);
        physics.bodyInterface->DestroyBody(id);
    };
    const auto rollback = [&] {
        if (inserted) bodies.erase(owner->index);
        if (!nextBody.IsInvalid()) removeBody(nextBody);
    };
    try {
        className = "landscape_terrain";
        textureIDs = loadLayerTextures(renderer, next, hasGrass, hasDirt, textureCache);
        if (meshChanged) {
            const TerrainTileView tile{owner->origin, &next};
            const auto adjacent = neighbors ? TerrainTileNeighbors(tile, *neighbors)
                : TerrainTileNeighbors(tile, committedTileViews(scene, this));
            const auto vertices = buildTerrainVertices(next, adjacent, metersOffset, hasGrass || hasDirt);
            if (geometryChanged) {
                std::vector<uint32_t> indices;
                HeightfieldGrid::BuildIndices(next.cells, indices);
                nextBody = physics.CreateStaticMeshBody(vertices, indices, owner->origin,
                    glm::quat(1, 0, 0, 0), glm::vec3(1.0f), false, 1.0f);
                if (nextBody.IsInvalid()) return "Could not build the terrain collider.";
                const auto [tracked, added] = bodies.try_emplace(owner->index, nextBody);
                inserted = added;
                uploaded = renderer.setProceduralMesh(meshSlot, vertices, indices);
                if (uploaded < 0) {
                    rollback();
                    return "Could not upload the terrain mesh.";
                }
                if (!inserted) {
                    previousBody = tracked->second;
                    tracked->second = nextBody;
                }
            } else if (!updateTerrainVertices(renderer, meshSlot, next.cells, vertices)) {
                return "Could not upload the terrain mesh.";
            }
        }
    } catch (const std::exception& error) {
        rollback();
        std::cerr << "[Terrain] " << error.what() << '\n';
        return "Could not replace the terrain surface.";
    }
    if (!previousBody.IsInvalid()) removeBody(previousBody);
    meshSlot = uploaded;
    paintedSurface = hasGrass || hasDirt;
    meshPreviewed = false;
    layerTextureIDs = textureIDs;
    layerTextureCache = textureCache;
    colliderOrigin = owner->origin;
    owner->modelIndex = meshSlot;
    owner->className.swap(className);
    owner->roadTerrain = true;
    owner->angles = glm::vec3(0.0f);
    owner->scale = glm::vec3(1.0f);
    // Compute the smallest changed sample rectangle before swapping the grid. This keeps
    // paint/undo/redo edits to dirty scatter cells around the edit instead of the whole tile.
    std::optional<std::pair<glm::dvec2, glm::dvec2>> changedBounds;
    const bool layoutChanged = !hadField || field.size != next.size || field.cells != next.cells ||
        colliderOrigin != owner->origin;
    if (!scene.vegetation.ScatterRecipes().empty()) {
        if (layoutChanged) {
            if (hadField) scene.vegetation.MarkScatterDirtyBounds(oldMin, oldMax);
            changedBounds = std::make_pair(newMin, newMax);
        } else {
            const int stride = next.cells.x + 1;
            int minX = next.cells.x + 1, minY = next.cells.y + 1, maxX = -1, maxY = -1;
            for (int y = 0; y <= next.cells.y; ++y) {
                for (int x = 0; x <= next.cells.x; ++x) {
                    const size_t index = static_cast<size_t>(y * stride + x);
                    const bool heightsChanged = field.heights[index] != next.heights[index];
                    const bool weightsShapeChanged = field.surfaceWeights.empty() != next.surfaceWeights.empty();
                    const bool weightsChanged = !weightsShapeChanged &&
                        !field.surfaceWeights.empty() && field.surfaceWeights[index] != next.surfaceWeights[index];
                    if (!heightsChanged && !weightsShapeChanged && !weightsChanged) continue;
                    minX = std::min(minX, x);
                    maxX = std::max(maxX, x);
                    minY = std::min(minY, y);
                    maxY = std::max(maxY, y);
                }
            }
            if (maxX >= minX && maxY >= minY) {
                // A changed sample affects the triangles and surface samples in all adjacent cells.
                const int x0 = std::max(0, minX - 1);
                const int y0 = std::max(0, minY - 1);
                const int x1 = std::min(next.cells.x, maxX + 1);
                const int y1 = std::min(next.cells.y, maxY + 1);
                const glm::dvec2 step = next.size / glm::dvec2(next.cells);
                changedBounds = std::make_pair(
                    newMin + glm::dvec2(x0, y0) * step,
                    newMin + glm::dvec2(x1, y1) * step);
            }
        }
    }
    field = std::move(next);
    ++surfaceRevision;
    if (changedBounds) scene.vegetation.MarkScatterDirtyBounds(changedBounds->first, changedBounds->second);
    return nullptr;
}

const char* TerrainComponent::Preview(const Heightfield& draft, const std::vector<TerrainTileView>& neighbors) {
    if (meshSlot < 0 || draft.size != field.size || draft.cells != field.cells ||
        draft.heights.size() != field.heights.size() ||
        (!draft.surfaceWeights.empty() && draft.surfaceWeights.size() != draft.heights.size()))
        return "Terrain previews require the committed grid.";
    try {
        const auto adjacent = TerrainTileNeighbors({owner->origin, &draft}, neighbors);
        if (const auto* error = PreviewMesh(draft, adjacent)) return error;
        meshPreviewed = true;
        return nullptr;
    } catch (const std::exception& error) {
        return previewException(error);
    }
}

const char* TerrainComponent::PreviewMesh(const Heightfield& draft, const std::vector<TerrainTileNeighbor>& neighbors) {
    bool hasGrass = false, hasDirt = false;
    for (const auto weights : draft.surfaceWeights) {
        hasGrass |= weights.x > 0.0f;
        hasDirt |= weights.y > 0.0f;
        if (hasGrass && hasDirt) break;
    }
    auto textureCache = layerTextureCache;
    const auto textureIDs = loadLayerTextures(renderer, field, hasGrass, hasDirt, textureCache);
    const auto vertices = buildTerrainVertices(draft, neighbors, surfaceOffset(field, glm::dvec2(owner->origin)), hasGrass || hasDirt);
    if (!updateTerrainVertices(renderer, meshSlot, draft.cells, vertices)) return "Could not upload the terrain preview.";
    paintedSurface = hasGrass || hasDirt;
    layerTextureIDs = textureIDs;
    layerTextureCache = textureCache;
    return nullptr;
}

const char* RefreshTerrainMeshes(Scene& scene) {
    try {
        const auto views = committedTileViews(scene);
        if (views.size() < 2) return nullptr;
        for (auto* entity : scene.entities) {
            auto* terrain = entity ? entity->GetComponent<TerrainComponent>() : nullptr;
            if (!terrain || terrain->Data().heights.empty()) continue;
            const auto adjacent = TerrainTileNeighbors({entity->origin, &terrain->Data()}, views);
            if (!adjacent.empty())
                if (const auto* error = terrain->PreviewMesh(terrain->Data(), adjacent)) return error;
        }
        return nullptr;
    } catch (const std::exception& error) {
        return previewException(error);
    }
}

std::optional<double> TerrainComponent::HeightAt(glm::dvec2 worldXY) const {
    if (field.heights.empty()) return std::nullopt;
    const auto xy = worldXY - glm::dvec2(owner->origin);
    const auto inside = [](double position, double size, int cells) {
        return position >= 0.0 && position <= HeightfieldGrid::Coordinate(size, cells, cells);
    };
    if (!inside(xy.x, field.size.x, field.cells.x) || !inside(xy.y, field.size.y, field.cells.y)) return std::nullopt;
    const auto [x, u] = gridInterval(xy.x, field.size.x, field.cells.x);
    const auto [y, v] = gridInterval(xy.y, field.size.y, field.cells.y);
    const int stride = field.cells.x + 1;
    const int i = y * stride + x;
    const double b = field.heights[i + 1], c = field.heights[i + stride];
    // The shared grid uses the diagonal joining the lower-right and upper-left vertices.
    const double height = u + v <= 1.0
        ? (1.0 - u - v) * field.heights[i] + u * b + v * c
        : (1.0 - v) * b + (u + v - 1.0) * field.heights[i + stride + 1] + (1.0 - u) * c;
    return owner->origin.z + height;
}

std::optional<glm::dvec3> TerrainComponent::RayHit(glm::dvec3 start, glm::dvec3 displacement) const {
    if (field.heights.empty()) return std::nullopt;
    const auto& physics = *scene.physics;
    const auto body = physics.entityBodyMap.find(owner->index);
    if (body == physics.entityBodyMap.end()) return std::nullopt;
    const JPH::RRayCast ray(JPH::RVec3(start.x, start.y, start.z),
        JPH::Vec3(displacement.x, displacement.y, displacement.z));
    const OwnCollider filter(body->second);
    JPH::RayCastResult hit;
    if (!physics.physicsSystem->GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, filter)) return std::nullopt;
    return start + displacement * double(hit.mFraction);
}
}

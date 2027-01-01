#include <crescendo/GroveVegetation.hpp>

#include "scene/Scene.hpp"
#include "scene/components/RoadSplineComponent.hpp"
#include "scene/components/TerrainComponent.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <tuple>
#include <crescendo/Heightfield.hpp>
#include <crescendo/Surface.hpp>

namespace Crescendo::Grove {
namespace {

constexpr double MaxScatterDensity = 10000.0;
constexpr double MaxScatterCandidatesPerCell = 4096.0;

bool Fail(std::string* error, const std::string& message) {
    if (error) *error = message;
    return false;
}

bool Finite(double value) {
    return std::isfinite(value);
}

bool ValidRecipeId(std::string_view id) {
    if (id.empty() || id.size() > 64) return false;
    for (const char ch : id) {
        const bool alpha = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
        const bool digit = ch >= '0' && ch <= '9';
        if (!(alpha || digit || ch == '_' || ch == '-')) return false;
    }
    return true;
}

uint64_t Mix(uint64_t key) {
    key = (key ^ (key >> 30)) * 0xbf58476d1ce4e5b9ULL;
    key = (key ^ (key >> 27)) * 0x94d049bb133111ebULL;
    return key ^ (key >> 31);
}

template<class T>
void HashBytes(uint64_t& hash, const T& value) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(&value);
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }
}

uint64_t HashCell(const ScatterRecipe& recipe, int32_t x, int32_t y, uint32_t index, uint32_t tag) {
    uint64_t hash = 14695981039346656037ULL;
    HashBytes(hash, recipe.seed);
    for (const char ch : recipe.id) {
        hash ^= static_cast<unsigned char>(ch);
        hash *= 1099511628211ULL;
    }
    HashBytes(hash, x);
    HashBytes(hash, y);
    HashBytes(hash, index);
    HashBytes(hash, tag);
    return Mix(hash);
}

double Unit(uint64_t value) {
    return static_cast<double>(value >> 11) * 0x1p-53;
}

struct TerrainTileSnapshot {
    Heightfield field;
    SurfaceTransform transform;
    uint64_t revision = 0;

    glm::dvec3 Origin() const { return transform.origin; }
    glm::dvec2 Size() const { return field.size; }
};

bool IdentityPlacement(const SurfaceTransform& transform) {
    const glm::dquat identity{1.0, 0.0, 0.0, 0.0};
    return glm::abs(glm::dot(transform.rotation, identity)) > 1.0 - 1e-12 &&
        glm::all(glm::epsilonEqual(transform.scale, glm::dvec3(1.0), 1e-12));
}

struct RoadSnapshot {
    std::vector<glm::dvec2> centers;
    bool closedLoop = false;
    double halfWidth = 0.0;
    bool barriers = false;
    double barrierOffset = 0.0;
};

struct ScatterSnapshot {
    std::vector<TerrainTileSnapshot> terrains;
    std::vector<RoadSnapshot> roads;
};

std::pair<int, double> SnapshotGridInterval(double position, double size, int cells) {
    int cell = std::clamp(static_cast<int>(position / size * cells), 0, cells - 1);
    const auto coordinate = [&](int gridIndex) {
        return double(HeightfieldGrid::Coordinate(size, cells, gridIndex));
    };
    if (cell > 0 && position < coordinate(cell)) --cell;
    else if (cell + 1 < cells && position >= coordinate(cell + 1)) ++cell;
    const double left = coordinate(cell);
    return {cell, (position - left) / (coordinate(cell + 1) - left)};
}

bool HeightAtSnapshot(const TerrainTileSnapshot& tile, glm::dvec2 worldXY, double& height) {
    const auto& field = tile.field;
    if (field.heights.empty()) return false;
    glm::dvec3 localCoords;
    if (IdentityPlacement(tile.transform)) {
        localCoords = {worldXY.x - tile.transform.origin.x, worldXY.y - tile.transform.origin.y, 0.0};
    } else {
        localCoords = tile.transform.ToLocal(
            glm::dvec3(worldXY.x, worldXY.y, tile.transform.origin.z));
    }
    const auto inside = [](double position, double size, int cells) {
        return position >= 0.0 && position <= HeightfieldGrid::Coordinate(size, cells, cells);
    };
    if (!inside(localCoords.x, field.size.x, field.cells.x) ||
        !inside(localCoords.y, field.size.y, field.cells.y)) return false;
    const auto [x, u] = SnapshotGridInterval(localCoords.x, field.size.x, field.cells.x);
    const auto [y, v] = SnapshotGridInterval(localCoords.y, field.size.y, field.cells.y);
    const int stride = field.cells.x + 1;
    const int i = y * stride + x;
    const double b = field.heights[i + 1], c = field.heights[i + stride];
    const double local = u + v <= 1.0
        ? (1.0 - u - v) * field.heights[i] + u * b + v * c
        : (1.0 - v) * b + (u + v - 1.0) * field.heights[i + stride + 1] + (1.0 - u) * c;
    if (IdentityPlacement(tile.transform)) height = tile.transform.origin.z + local;
    else height = tile.transform.ToWorld(glm::dvec3(localCoords.x, localCoords.y, local)).z;
    return true;
}

bool TerrainSampleAt(const ScatterSnapshot& snapshot, glm::dvec2 xy, double& height, glm::dvec3& normal,
                     SurfaceSample* surface = nullptr) {
    for (const auto& tile : snapshot.terrains) {
        if (tile.field.heights.empty()) continue;
        const double eps = 0.25;
        if (!HeightAtSnapshot(tile, xy, height)) continue;
        double dhdx = 0.0, dhdy = 0.0;
        double sample = 0.0;
        const auto hasLeft = HeightAtSnapshot(tile, xy - glm::dvec2(eps, 0.0), sample);
        const double leftHeight = sample;
        const auto hasRight = HeightAtSnapshot(tile, xy + glm::dvec2(eps, 0.0), sample);
        const double rightHeight = sample;
        const auto hasDown = HeightAtSnapshot(tile, xy - glm::dvec2(0.0, eps), sample);
        const double downHeight = sample;
        const auto hasUp = HeightAtSnapshot(tile, xy + glm::dvec2(0.0, eps), sample);
        const double upHeight = sample;
        if (hasLeft && hasRight) dhdx = (rightHeight - leftHeight) / (2.0 * eps);
        else if (hasRight) dhdx = (rightHeight - height) / eps;
        else if (hasLeft) dhdx = (height - leftHeight) / eps;
        if (hasDown && hasUp) dhdy = (upHeight - downHeight) / (2.0 * eps);
        else if (hasUp) dhdy = (upHeight - height) / eps;
        else if (hasDown) dhdy = (height - downHeight) / eps;
        normal = glm::normalize(glm::dvec3(-dhdx, -dhdy, 1.0));
        if (surface) {
            SurfaceQuery query;
            query.position = {xy.x, xy.y, height};
            if (!SampleHeightfieldSurface(tile.field, tile.transform, tile.revision, query, *surface))
                *surface = {};
        }
        return true;
    }
    if (surface) *surface = {};
    return false;
}

ScatterSnapshot BuildScatterSnapshot(const Scene& scene) {
    ScatterSnapshot snapshot;
    for (auto* entity : scene.entities) {
        if (!entity) continue;
        if (const auto* terrain = entity->GetComponent<TerrainComponent>()) {
            const auto& field = terrain->Data();
            if (field.heights.empty()) continue;
            TerrainTileSnapshot tile;
            tile.field = field;
            tile.transform = SurfaceTransform::FromEntity(entity->origin, entity->angles, entity->scale);
            tile.revision = terrain->SurfaceRevision();
            snapshot.terrains.push_back(std::move(tile));
        }
        if (const auto* road = entity->GetComponent<RoadSplineComponent>()) {
            const auto& settings = road->Settings();
            const auto& samples = road->Samples();
            if (samples.size() < 2) continue;
            RoadSnapshot entry;
            entry.centers.reserve(samples.size());
            for (const auto& sample : samples) entry.centers.emplace_back(sample.center.x, sample.center.y);
            entry.closedLoop = settings.closedLoop;
            entry.halfWidth = 0.5 * settings.width;
            entry.barriers = settings.turnBarriers;
            entry.barrierOffset = settings.turnBarrierOffset;
            snapshot.roads.push_back(std::move(entry));
        }
    }
    return snapshot;
}

double DistanceToSegment2D(glm::dvec2 point, glm::dvec2 a, glm::dvec2 b) {
    const glm::dvec2 ab = b - a;
    const double lengthSq = glm::dot(ab, ab);
    if (lengthSq <= 1e-18) return glm::length(point - a);
    const double t = std::clamp(glm::dot(point - a, ab) / lengthSq, 0.0, 1.0);
    return glm::length(point - (a + ab * t));
}

double NearestRoadEdgeDistance(const ScatterSnapshot& snapshot, glm::dvec2 xy) {
    double best = std::numeric_limits<double>::infinity();
    bool hasRoad = false;
    for (const auto& road : snapshot.roads) {
        if (road.centers.size() < 2) continue;
        hasRoad = true;
        double centerDistance = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i + 1 < road.centers.size(); ++i) {
            centerDistance = std::min(centerDistance, DistanceToSegment2D(xy, road.centers[i], road.centers[i + 1]));
        }
        if (road.closedLoop && road.centers.size() > 2) {
            centerDistance = std::min(centerDistance,
                DistanceToSegment2D(xy, road.centers.back(), road.centers.front()));
        }
        best = std::min(best, std::max(0.0, centerDistance - road.halfWidth));
    }
    return hasRoad ? best : std::numeric_limits<double>::infinity();
}

bool ExcludedByRoadEdgeBand(const ScatterSnapshot& snapshot, const ScatterRecipe& recipe, glm::dvec2 xy) {
    if (recipe.minRoadEdgeDistance <= 0.0 && recipe.maxRoadEdgeDistance <= 0.0) return false;
    if (snapshot.roads.empty()) return false;
    const double distance = NearestRoadEdgeDistance(snapshot, xy);
    if (distance < recipe.minRoadEdgeDistance) return true;
    return recipe.maxRoadEdgeDistance > 0.0 && distance > recipe.maxRoadEdgeDistance;
}

double DensityWeather(const ScatterRecipe& recipe, double worldX, double worldY) {
    if (recipe.densityVariation <= 0.0) return 1.0;
    const double scale = std::max(recipe.clusterScale, 1.0);
    const double gx = worldX / scale;
    const double gy = worldY / scale;
    const int32_t ix = static_cast<int32_t>(std::floor(gx));
    const int32_t iy = static_cast<int32_t>(std::floor(gy));
    const double fx = gx - static_cast<double>(ix);
    const double fy = gy - static_cast<double>(iy);
    const auto corner = [&](int32_t cx, int32_t cy) {
        return Unit(HashCell(recipe, cx, cy, 0, 0xD1));
    };
    const double smoothX = fx * fx * (3.0 - 2.0 * fx);
    const double smoothY = fy * fy * (3.0 - 2.0 * fy);
    const double a = glm::mix(corner(ix, iy), corner(ix + 1, iy), smoothX);
    const double b = glm::mix(corner(ix, iy + 1), corner(ix + 1, iy + 1), smoothX);
    const double noise = glm::mix(a, b, smoothY);
    return 1.0 + recipe.densityVariation * (2.0 * noise - 1.0);
}

bool ExcludedByRoad(const ScatterSnapshot& snapshot, const ScatterRecipe& recipe, glm::dvec2 xy) {
    for (const auto& road : snapshot.roads) {
        if (road.centers.size() < 2) continue;
        double margin = road.halfWidth + recipe.roadShoulder + recipe.roadSafetySetback + recipe.treeRadius;
        if (recipe.includeRoadBarriers && road.barriers)
            margin += std::max(0.0, road.barrierOffset);
        for (std::size_t i = 0; i + 1 < road.centers.size(); ++i) {
            if (DistanceToSegment2D(xy, road.centers[i], road.centers[i + 1]) <= margin) return true;
        }
        if (road.closedLoop && road.centers.size() > 2 &&
            DistanceToSegment2D(xy, road.centers.back(), road.centers.front()) <= margin)
            return true;
    }
    return false;
}

bool PointInPolygon(glm::dvec2 point, const std::vector<glm::dvec2>& points) {
    bool inside = false;
    for (std::size_t i = 0, j = points.size() - 1; i < points.size(); j = i++) {
        const auto& a = points[i];
        const auto& b = points[j];
        if (((a.y > point.y) != (b.y > point.y)) &&
            point.x < (b.x - a.x) * (point.y - a.y) / (b.y - a.y) + a.x) {
            inside = !inside;
        }
    }
    return inside;
}

bool ExcludedByShape(glm::dvec2 xy, const ScatterExclusion& exclusion) {
    if (exclusion.shape == ScatterExclusion::Shape::Circle) {
        return glm::length(xy - exclusion.center) <= exclusion.radius + exclusion.margin;
    }
    if (exclusion.points.size() < 3) return false;
    if (PointInPolygon(xy, exclusion.points)) return true;
    if (exclusion.margin <= 0.0) return false;
    for (std::size_t i = 0; i < exclusion.points.size(); ++i) {
        const auto& a = exclusion.points[i];
        const auto& b = exclusion.points[(i + 1) % exclusion.points.size()];
        if (DistanceToSegment2D(xy, a, b) <= exclusion.margin) return true;
    }
    return false;
}

bool ExcludedByShapes(const ScatterRecipe& recipe, glm::dvec2 xy) {
    for (const auto& exclusion : recipe.exclusions) {
        if (ExcludedByShape(xy, exclusion)) return true;
    }
    return false;
}

glm::dvec3 StreamingLookahead(glm::dvec3 velocity, const StreamingSettings& settings) {
    const double seconds = std::max(0.0, settings.predictiveSeconds);
    glm::dvec3 offset = velocity * seconds;
    const double limit = std::max(settings.loadRadius, settings.unloadRadius) * 2.0;
    const double length = glm::length(offset);
    if (length > limit && length > 0.0) offset *= limit / length;
    return offset;
}

bool LowerRank(int32_t x, int32_t y, std::size_t index, int32_t ox, int32_t oy, std::size_t oindex) {
    if (x != ox) return x < ox;
    if (y != oy) return y < oy;
    return index < oindex;
}

void MarkCellDirty(Vegetation::ScatterLayerCache& layer, int32_t x, int32_t y) {
    const auto it = layer.cells.find({x, y});
    if (it != layer.cells.end()) {
        it->second.dirty = true;
        it->second.acceptedValid = true;
    }
}

double DistanceToCellAabb(glm::dvec3 camera, int32_t x, int32_t y, double cellSize) {
    const double x0 = static_cast<double>(x) * cellSize;
    const double y0 = static_cast<double>(y) * cellSize;
    const double x1 = x0 + cellSize;
    const double y1 = y0 + cellSize;
    const double dx = camera.x < x0 ? x0 - camera.x : (camera.x > x1 ? camera.x - x1 : 0.0);
    const double dy = camera.y < y0 ? y0 - camera.y : (camera.y > y1 ? camera.y - y1 : 0.0);
    return std::sqrt(dx * dx + dy * dy);
}

std::string GeneratedId(const ScatterRecipe& recipe, int32_t cellX, int32_t cellY, uint32_t index) {
    return "scatter_" + recipe.id + "_" + std::to_string(cellX) + "_" + std::to_string(cellY) + "_" +
        std::to_string(index);
}

struct CompiledSurfaceFilter {
    bool enabled = false;
    std::vector<SurfaceLayerId> allowed;
    std::vector<SurfaceLayerId> excluded;
    double minAllowedWeight = 0.0;
    double excludedThreshold = 0.0;
    double densityFromWeight = 0.0;
    double edgeClearance = 0.0;
};

CompiledSurfaceFilter CompileSurfaceFilter(const ScatterSurfaceFilter& filter) {
    CompiledSurfaceFilter compiled;
    compiled.enabled = filter.enabled;
    compiled.allowed.reserve(filter.allowedLayers.size());
    compiled.excluded.reserve(filter.excludedLayers.size());
    for (const auto& layer : filter.allowedLayers) compiled.allowed.push_back(SurfaceLayerIdOf(layer));
    for (const auto& layer : filter.excludedLayers) compiled.excluded.push_back(SurfaceLayerIdOf(layer));
    compiled.minAllowedWeight = filter.minAllowedWeight;
    compiled.excludedThreshold = filter.excludedThreshold;
    compiled.densityFromWeight = filter.densityFromWeight;
    compiled.edgeClearance = filter.edgeClearance;
    return compiled;
}

enum class SurfaceDecision { Allow, Reject, Missing };

SurfaceDecision EvaluateSurfaceFilter(const CompiledSurfaceFilter& filter, const SurfaceSample& sample,
                                      double* allowedWeightOut = nullptr) {
    if (!filter.enabled) {
        if (allowedWeightOut) *allowedWeightOut = 1.0;
        return SurfaceDecision::Allow;
    }
    if (!sample.valid) return SurfaceDecision::Missing;
    double allowedWeight = 0.0;
    if (!filter.allowed.empty()) {
        for (const SurfaceLayerId id : filter.allowed) {
            if (!sample.HasLayer(id)) return SurfaceDecision::Missing;
            allowedWeight += sample.Weight(id);
        }
    }
    double excludedWeight = 0.0;
    for (const SurfaceLayerId id : filter.excluded) excludedWeight += sample.Weight(id);
    if (filter.allowed.empty())
        allowedWeight = std::max(0.0, double(sample.TotalWeight()) - excludedWeight);
    if (allowedWeightOut) *allowedWeightOut = std::clamp(allowedWeight, 0.0, 1.0);
    if (allowedWeight + 1e-5 < filter.minAllowedWeight) return SurfaceDecision::Reject;
    if (!filter.excluded.empty() && excludedWeight > filter.excludedThreshold + 1e-5)
        return SurfaceDecision::Reject;
    return SurfaceDecision::Allow;
}

bool SatisfiesSurfaceEdgeClearance(const ScatterSnapshot& snapshot, const CompiledSurfaceFilter& filter,
                                   glm::dvec2 xy) {
    if (filter.edgeClearance <= 0.0) return true;
    constexpr int directions = 8;
    for (int i = 0; i < directions; ++i) {
        const double angle = (2.0 * 3.14159265358979323846 * i) / directions;
        const glm::dvec2 offset(std::cos(angle), std::sin(angle));
        double height = 0.0;
        glm::dvec3 normal;
        SurfaceSample sample;
        if (!TerrainSampleAt(snapshot, xy + offset * filter.edgeClearance, height, normal, &sample))
            return false;
        if (EvaluateSurfaceFilter(filter, sample) != SurfaceDecision::Allow) return false;
    }
    return true;
}

std::pair<std::vector<Placement>, ScatterStats> GenerateCellCandidates(
    const ScatterSnapshot& snapshot, const ScatterRecipe& recipe, std::size_t variantCount,
    int32_t x, int32_t y, const std::atomic<bool>* cancel = nullptr) {
    std::vector<Placement> result;
    ScatterStats stats;
    if (variantCount == 0) return {result, stats};
    const double baseX = static_cast<double>(x) * recipe.cellSize;
    const double baseY = static_cast<double>(y) * recipe.cellSize;
    double expected = recipe.densityPerHectare * recipe.cellSize * recipe.cellSize / 10000.0;
    if (recipe.densityVariation > 0.0) {
        expected *= DensityWeather(recipe,
            baseX + recipe.cellSize * 0.5, baseY + recipe.cellSize * 0.5);
        expected = std::clamp(expected, 0.0, MaxScatterCandidatesPerCell);
    }
    const uint64_t base = static_cast<uint64_t>(std::floor(expected));
    const double fraction = expected - static_cast<double>(base);
    uint64_t count = base;
    if (fraction > 0.0 && Unit(HashCell(recipe, x, y, 0, 0xA1)) < fraction) ++count;
    const CompiledSurfaceFilter surfaceFilter = CompileSurfaceFilter(recipe.surface);
    for (uint32_t index = 0; index < static_cast<uint32_t>(count); ++index) {
        if (cancel && (index & 63u) == 0 && cancel->load(std::memory_order_relaxed)) break;
        ++stats.candidates;
        const glm::dvec2 xy(
            baseX + Unit(HashCell(recipe, x, y, index, 0xB1)) * recipe.cellSize,
            baseY + Unit(HashCell(recipe, x, y, index, 0xB2)) * recipe.cellSize);
        double height = 0.0;
        glm::dvec3 normal;
        SurfaceSample surface;
        if (!TerrainSampleAt(snapshot, xy, height, normal, surfaceFilter.enabled ? &surface : nullptr)) {
            ++stats.rejectedTerrain;
            continue;
        }
        if (height < recipe.minHeight || height > recipe.maxHeight) {
            ++stats.rejectedHeight;
            continue;
        }
        const double slope = glm::degrees(std::acos(std::clamp(normal.z, -1.0, 1.0)));
        if (slope > recipe.maxSlopeDegrees) {
            ++stats.rejectedSlope;
            continue;
        }
        if (surfaceFilter.enabled) {
            double allowedWeight = 1.0;
            const SurfaceDecision decision = EvaluateSurfaceFilter(surfaceFilter, surface, &allowedWeight);
            if (decision != SurfaceDecision::Allow) {
                if (decision == SurfaceDecision::Missing) ++stats.rejectedSurfaceMissing;
                ++stats.rejectedSurface;
                continue;
            }
            if (!SatisfiesSurfaceEdgeClearance(snapshot, surfaceFilter, xy)) {
                ++stats.rejectedSurfaceEdge;
                ++stats.rejectedSurface;
                continue;
            }
            if (surfaceFilter.densityFromWeight > 0.0) {
                const double modulation = std::clamp(1.0 - surfaceFilter.densityFromWeight +
                    surfaceFilter.densityFromWeight * allowedWeight, 0.0, 1.0);
                if (modulation <= 0.0 ||
                    Unit(HashCell(recipe, x, y, index, 0xB7)) >= modulation) {
                    ++stats.rejectedSurfaceDensity;
                    ++stats.rejectedSurface;
                    continue;
                }
            }
        }
        if (ExcludedByRoad(snapshot, recipe, xy) || ExcludedByRoadEdgeBand(snapshot, recipe, xy)) {
            ++stats.rejectedRoad;
            continue;
        }
        if (ExcludedByShapes(recipe, xy)) {
            ++stats.rejectedExclusion;
            continue;
        }
        Placement placement;
        placement.id = GeneratedId(recipe, x, y, index);
        placement.species = recipe.species;
        placement.variant = static_cast<uint32_t>(HashCell(recipe, x, y, index, 0xB3) % variantCount);
        placement.position = {xy.x, xy.y, height};
        placement.yawDegrees = static_cast<float>(Unit(HashCell(recipe, x, y, index, 0xB4)) * 360.0);
        placement.scale = static_cast<float>(recipe.scaleMin +
            (recipe.scaleMax - recipe.scaleMin) * Unit(HashCell(recipe, x, y, index, 0xB5)));
        placement.tint = {1.0f, 1.0f, 1.0f, 1.0f};
        placement.owner = recipe.id;
        placement.windPhase = static_cast<float>(
            Unit(HashCell(recipe, x, y, index, 0xB6)) * 6.283185307179586);
        result.push_back(std::move(placement));
    }
    return {result, stats};
}

} // namespace

SurfaceFilterResult EvaluateScatterSurfaceFilter(const ScatterSurfaceFilter& filter,
                                                 const SurfaceSample& sample) {
    SurfaceFilterResult result;
    if (!filter.enabled) return result;
    if (!sample.valid) {
        result.state = SurfaceEligibility::MissingData;
        result.allowedWeight = 0.0f;
        return result;
    }
    double allowedWeight = 0.0;
    if (!filter.allowedLayers.empty()) {
        for (const auto& layer : filter.allowedLayers) {
            const SurfaceLayerId id = SurfaceLayerIdOf(layer);
            if (!sample.HasLayer(id)) {
                result.state = SurfaceEligibility::MissingData;
                result.missingLayer = id;
                result.allowedWeight = 0.0f;
                return result;
            }
            allowedWeight += sample.Weight(id);
        }
    }
    double excludedWeight = 0.0;
    for (const auto& layer : filter.excludedLayers)
        excludedWeight += sample.Weight(SurfaceLayerIdOf(layer));
    if (filter.allowedLayers.empty())
        allowedWeight = std::max(0.0, double(sample.TotalWeight()) - excludedWeight);
    result.allowedWeight = static_cast<float>(std::clamp(allowedWeight, 0.0, 1.0));
    result.excludedWeight = static_cast<float>(std::clamp(excludedWeight, 0.0, 1.0));
    if (allowedWeight + 1e-5 < filter.minAllowedWeight ||
        (!filter.excludedLayers.empty() && excludedWeight > filter.excludedThreshold + 1e-5)) {
        result.state = SurfaceEligibility::Disallowed;
    }
    return result;
}

bool ValidateScatterRecipe(const ScatterRecipe& recipe, std::string* error) {
    if (!ValidRecipeId(recipe.id))
        return Fail(error, "scatter id must use 1–64 ASCII letters, digits, '_' or '-'");
    if (recipe.species.empty() || recipe.species.size() > 512)
        return Fail(error, "scatter species is empty or too long");
    if (!Finite(recipe.densityPerHectare) || recipe.densityPerHectare < 0.0 || recipe.densityPerHectare > MaxScatterDensity)
        return Fail(error, "scatter density must be finite and between 0 and 10000 trees per hectare");
    if (!Finite(recipe.cellSize) || recipe.cellSize <= 0.0 || recipe.cellSize > 4096.0)
        return Fail(error, "scatter cell size must be finite and between 0 and 4096 meters");
    const double expected = recipe.densityPerHectare * recipe.cellSize * recipe.cellSize / 10000.0;
    if (!Finite(expected) || expected > MaxScatterCandidatesPerCell)
        return Fail(error, "scatter recipe exceeds 4096 candidates in one cell; reduce density or cell size");
    if (!Finite(recipe.minSpacing) || recipe.minSpacing < 0.0 || recipe.minSpacing > 10000.0)
        return Fail(error, "scatter min spacing must be finite and nonnegative");
    if (!Finite(recipe.maxSlopeDegrees) || recipe.maxSlopeDegrees < 0.0 || recipe.maxSlopeDegrees > 90.0)
        return Fail(error, "scatter max slope must be between 0 and 90 degrees");
    if (!Finite(recipe.minHeight) || !Finite(recipe.maxHeight) || recipe.minHeight > recipe.maxHeight)
        return Fail(error, "scatter height range must be finite with minimum <= maximum");
    if (!Finite(recipe.roadShoulder) || recipe.roadShoulder < 0.0 || recipe.roadShoulder > 1000.0 ||
        !Finite(recipe.roadSafetySetback) || recipe.roadSafetySetback < 0.0 || recipe.roadSafetySetback > 1000.0 ||
        !Finite(recipe.treeRadius) || recipe.treeRadius < 0.0 || recipe.treeRadius > 1000.0)
        return Fail(error, "scatter road clearances and tree radius must be finite and between 0 and 1000 meters");
    if (!Finite(recipe.minRoadEdgeDistance) || recipe.minRoadEdgeDistance < 0.0 ||
        !Finite(recipe.maxRoadEdgeDistance) || recipe.maxRoadEdgeDistance < 0.0 ||
        recipe.minRoadEdgeDistance > 1'000'000.0 || recipe.maxRoadEdgeDistance > 1'000'000.0 ||
        (recipe.maxRoadEdgeDistance > 0.0 && recipe.minRoadEdgeDistance > recipe.maxRoadEdgeDistance))
        return Fail(error, "scatter road-edge distance band must be finite, ordered and between 0 and 1000000 meters");
    if (!Finite(recipe.densityVariation) || recipe.densityVariation < 0.0 || recipe.densityVariation > 1.0 ||
        !Finite(recipe.clusterScale) || recipe.clusterScale < 1.0 || recipe.clusterScale > 4096.0)
        return Fail(error, "scatter density variation must be in [0, 1] with cluster scale in [1, 4096] meters");
    if (recipe.densityVariation > 0.0 &&
        recipe.densityPerHectare * recipe.cellSize * recipe.cellSize / 10000.0 *
            (1.0 + recipe.densityVariation) > MaxScatterCandidatesPerCell)
        return Fail(error, "scatter density variation pushes candidates past the per-cell limit");
    if (!Finite(recipe.scaleMin) || !Finite(recipe.scaleMax) || recipe.scaleMin <= 0.0 ||
        recipe.scaleMax < recipe.scaleMin || recipe.scaleMax > 100.0)
        return Fail(error, "scatter scale range must be positive, finite and ordered up to 100");
    const auto& surface = recipe.surface;
    if (surface.allowedLayers.size() > MaxSurfaceLayers || surface.excludedLayers.size() > MaxSurfaceLayers)
        return Fail(error, "scatter surface filter lists at most " + std::to_string(MaxSurfaceLayers) + " layers per side");
    const auto validLayerName = [](const std::string& name) {
        return !name.empty() && name.size() <= 64;
    };
    std::set<std::string> allowedSet;
    for (const auto& layer : surface.allowedLayers) {
        if (!validLayerName(layer)) return Fail(error, "scatter allowed surface layer names must be 1–64 characters");
        if (!allowedSet.insert(layer).second)
            return Fail(error, "scatter surface filter duplicates allowed layer '" + layer + "'");
    }
    std::set<std::string> excludedSet;
    for (const auto& layer : surface.excludedLayers) {
        if (!validLayerName(layer)) return Fail(error, "scatter excluded surface layer names must be 1–64 characters");
        if (!excludedSet.insert(layer).second)
            return Fail(error, "scatter surface filter duplicates excluded layer '" + layer + "'");
        if (allowedSet.find(layer) != allowedSet.end())
            return Fail(error, "scatter surface layer '" + layer + "' cannot be both allowed and excluded");
    }
    if (!Finite(surface.minAllowedWeight) || surface.minAllowedWeight < 0.0 || surface.minAllowedWeight > 1.0 ||
        !Finite(surface.excludedThreshold) || surface.excludedThreshold < 0.0 || surface.excludedThreshold > 1.0 ||
        !Finite(surface.densityFromWeight) || surface.densityFromWeight < 0.0 || surface.densityFromWeight > 1.0 ||
        !Finite(surface.edgeClearance) || surface.edgeClearance < 0.0 || surface.edgeClearance > 1'000'000.0)
        return Fail(error, "scatter surface thresholds/density must be in [0, 1] and edge clearance in [0, 1000000] meters");
    for (const auto& exclusion : recipe.exclusions) {
        if (exclusion.shape == ScatterExclusion::Shape::Circle) {
            if (!Finite(exclusion.center.x) || !Finite(exclusion.center.y) || !Finite(exclusion.radius) ||
                exclusion.radius <= 0.0 || !Finite(exclusion.margin) || exclusion.margin < 0.0)
                return Fail(error, "scatter circle exclusion needs finite center, positive radius and nonnegative margin");
        } else if (exclusion.shape == ScatterExclusion::Shape::Polygon) {
            if (exclusion.points.size() < 3 || exclusion.points.size() > 1024)
                return Fail(error, "scatter polygon exclusion needs 3–1024 points");
            if (!Finite(exclusion.margin) || exclusion.margin < 0.0)
                return Fail(error, "scatter polygon margin must be finite and nonnegative");
            for (const auto& point : exclusion.points) {
                if (!Finite(point.x) || !Finite(point.y))
                    return Fail(error, "scatter polygon exclusion contains a non-finite point");
            }
        } else {
            return Fail(error, "scatter exclusion shape is invalid");
        }
    }
    return true;
}

bool Vegetation::AddScatterRecipe(ScatterRecipe recipe, std::string* error) {
    if (!ValidateScatterRecipe(recipe, error)) return false;
    if (!FindSpecies(recipe.species)) return Fail(error, "scatter species is not loaded: " + recipe.species);
    if (std::any_of(scatterRecipes_.begin(), scatterRecipes_.end(),
            [&](const ScatterRecipe& existing) { return existing.id == recipe.id; }))
        return Fail(error, "duplicate scatter id '" + recipe.id + "'");
    const std::string id = recipe.id;
    scatterRecipes_.push_back(std::move(recipe));
    scatterLayers_.erase(id);
    ++revision_;
    return true;
}

bool Vegetation::UpdateScatterRecipe(std::size_t index, ScatterRecipe recipe, std::string* error) {
    if (index >= scatterRecipes_.size()) return Fail(error, "scatter recipe index is out of range");
    if (!ValidateScatterRecipe(recipe, error)) return false;
    if (!FindSpecies(recipe.species)) return Fail(error, "scatter species is not loaded: " + recipe.species);
    for (std::size_t i = 0; i < scatterRecipes_.size(); ++i) {
        if (i != index && scatterRecipes_[i].id == recipe.id)
            return Fail(error, "duplicate scatter id '" + recipe.id + "'");
    }
    const std::string oldId = scatterRecipes_[index].id;
    scatterRecipes_[index] = std::move(recipe);
    scatterLayers_.erase(oldId);
    scatterLayers_.erase(scatterRecipes_[index].id);
    ++revision_;
    return true;
}

bool Vegetation::RemoveScatterRecipe(std::size_t index, std::string* error) {
    if (index >= scatterRecipes_.size()) {
        if (error) *error = "scatter recipe index is out of range";
        return false;
    }
    scatterLayers_.erase(scatterRecipes_[index].id);
    scatterRecipes_.erase(scatterRecipes_.begin() + static_cast<std::ptrdiff_t>(index));
    ++revision_;
    return true;
}

void Vegetation::MarkScatterDirtyBounds(glm::dvec2 min, glm::dvec2 max) {
    if (scatterRecipes_.empty()) return;
    if (min.x > max.x) std::swap(min.x, max.x);
    if (min.y > max.y) std::swap(min.y, max.y);
    for (const auto& recipe : scatterRecipes_) {
        auto found = scatterLayers_.find(recipe.id);
        if (found == scatterLayers_.end() || !found->second.initialized) continue;
        auto& layer = found->second;
        const double absorb = 0.5 + (recipe.surface.enabled ? recipe.surface.edgeClearance : 0.0);
        const int32_t x0 = static_cast<int32_t>(std::floor((min.x - absorb) / recipe.cellSize));
        const int32_t x1 = static_cast<int32_t>(std::floor((max.x + absorb) / recipe.cellSize));
        const int32_t y0 = static_cast<int32_t>(std::floor((min.y - absorb) / recipe.cellSize));
        const int32_t y1 = static_cast<int32_t>(std::floor((max.y + absorb) / recipe.cellSize));
        for (int32_t y = y0; y <= y1; ++y) {
            for (int32_t x = x0; x <= x1; ++x) MarkCellDirty(layer, x, y);
        }
    }
    if (!scatterRecipes_.empty()) ++revision_;
}

void Vegetation::MarkScatterDirtyPoint(glm::dvec2 point, double radius) {
    if (scatterRecipes_.empty() || !Finite(point.x) || !Finite(point.y) || !Finite(radius)) return;
    MarkScatterDirtyBounds(point - glm::dvec2(radius), point + glm::dvec2(radius));
}

void Vegetation::MarkScatterDirtyNear(glm::dvec2 point, double radius) {
    if (scatterRecipes_.empty()) return;
    for (const auto& recipe : scatterRecipes_) {
        auto found = scatterLayers_.find(recipe.id);
        if (found == scatterLayers_.end() || !found->second.initialized) continue;
        const double margin = std::max(radius, recipe.minSpacing);
        MarkScatterDirtyBounds(point - glm::dvec2(margin), point + glm::dvec2(margin));
    }
}

void Vegetation::MarkScatterRoadDirty(const std::vector<glm::dvec2>& centerline, bool closedLoop,
                                      double halfWidth, double barrierOffset) {
    if (scatterRecipes_.empty() || centerline.size() < 2) return;
    for (auto& entry : scatterLayers_) {
        const std::string& id = entry.first;
        auto& layer = entry.second;
        if (!layer.initialized) continue;
        const ScatterRecipe* recipe = nullptr;
        for (const auto& candidate : scatterRecipes_) {
            if (candidate.id == id) {
                recipe = &candidate;
                break;
            }
        }
        if (!recipe) continue;
        const double margin = std::max(0.0, halfWidth) + recipe->roadShoulder + recipe->roadSafetySetback +
            recipe->treeRadius + (recipe->includeRoadBarriers ? std::max(0.0, barrierOffset) : 0.0);
        const auto markSegment = [&](glm::dvec2 a, glm::dvec2 b) {
            const glm::dvec2 lo = glm::min(a, b) - glm::dvec2(margin);
            const glm::dvec2 hi = glm::max(a, b) + glm::dvec2(margin);
            const int32_t x0 = static_cast<int32_t>(std::floor(lo.x / recipe->cellSize));
            const int32_t x1 = static_cast<int32_t>(std::floor(hi.x / recipe->cellSize));
            const int32_t y0 = static_cast<int32_t>(std::floor(lo.y / recipe->cellSize));
            const int32_t y1 = static_cast<int32_t>(std::floor(hi.y / recipe->cellSize));
            for (int32_t y = y0; y <= y1; ++y)
                for (int32_t x = x0; x <= x1; ++x)
                    MarkCellDirty(layer, x, y);
        };
        for (std::size_t i = 0; i + 1 < centerline.size(); ++i) markSegment(centerline[i], centerline[i + 1]);
        if (closedLoop) markSegment(centerline.back(), centerline.front());
    }
    if (!scatterRecipes_.empty()) ++revision_;
}

bool Vegetation::HasDirtyScatter() const {
    if (!settings.enabled) return false;
    if (scatterRecipes_.empty() && placements_.empty()) return false;
    for (const auto& recipe : scatterRecipes_) {
        const auto found = scatterLayers_.find(recipe.id);
        if (found == scatterLayers_.end() || !found->second.initialized) return true;
        if (!recipe.enabled && std::any_of(placements_.begin(), placements_.end(),
                [&](const Placement& placement) { return placement.owner == recipe.id; }))
            return true;
        for (const auto& [key, cell] : found->second.cells) {
            if (cell.dirty || cell.acceptedValid) return true;
        }
    }
    for (const auto& placement : placements_) {
        if (!placement.owner.empty() &&
            std::none_of(scatterRecipes_.begin(), scatterRecipes_.end(),
                [&](const ScatterRecipe& recipe) { return recipe.id == placement.owner; }))
            return true;
    }
    return false;
}

bool Vegetation::RebuildScatter(const Scene& scene, bool rebuildAll, ScatterStats* outStats, std::string* error) {
    return RebuildScatterInternal(scene, rebuildAll, outStats, error, nullptr);
}

bool Vegetation::RebuildScatterInternal(const Scene& scene, bool rebuildAll, ScatterStats* outStats,
                                        std::string* error, const ScatterCandidateMap* precomputed) {
    if (!settings.enabled) {
        StopAsyncStreaming();
        std::vector<Placement> kept;
        kept.reserve(placements_.size());
        bool removedGenerated = false;
        for (auto& placement : placements_) {
            if (placement.owner.empty()) kept.push_back(std::move(placement));
            else removedGenerated = true;
        }
        placements_ = std::move(kept);
        scatterLayers_.clear();
        if (removedGenerated) {
            cellsValid_ = false;
            placementBounds_.clear();
            ++revision_;
        }
        lastScatterStats_ = {};
        if (outStats) *outStats = {};
        return true;
    }
    ScatterSnapshot snapshot = BuildScatterSnapshot(scene);
    for (const auto& recipe : scatterRecipes_) {
        if (!ValidateScatterRecipe(recipe, error)) return false;
        if (!FindSpecies(recipe.species)) return Fail(error, "scatter species is not loaded: " + recipe.species);
    }
    ScatterStats stats;
    struct TerrainRect {
        double x0, y0, x1, y1;
    };
    std::vector<TerrainRect> terrainRects;
    for (auto* entity : scene.entities) {
        if (!entity) continue;
        auto* terrain = entity->GetComponent<TerrainComponent>();
        if (!terrain || terrain->Data().heights.empty()) continue;
        const auto& field = terrain->Data();
        if (field.size.x <= 0.0 || field.size.y <= 0.0) continue;
        terrainRects.push_back({entity->origin.x, entity->origin.y,
            entity->origin.x + field.size.x, entity->origin.y + field.size.y});
    }
    std::map<std::string, std::set<std::pair<int32_t, int32_t>>> recipeCells;
    for (const auto& recipe : scatterRecipes_) {
        if (!recipe.enabled) continue;
        auto& cells = recipeCells[recipe.id];
        for (const auto& rect : terrainRects) {
            const int32_t cx0 = static_cast<int32_t>(std::floor(rect.x0 / recipe.cellSize));
            const int32_t cx1 = static_cast<int32_t>(std::floor((rect.x1 - 1e-7) / recipe.cellSize));
            const int32_t cy0 = static_cast<int32_t>(std::floor(rect.y0 / recipe.cellSize));
            const int32_t cy1 = static_cast<int32_t>(std::floor((rect.y1 - 1e-7) / recipe.cellSize));
            for (int32_t y = cy0; y <= cy1; ++y) {
                for (int32_t x = cx0; x <= cx1; ++x) {
                    cells.insert({x, y});
                    if (cells.size() > MaxGroveCells)
                        return Fail(error, "scatter cell count exceeds the Grove limit");
                }
            }
        }
    }

    // Prepare per-layer cells and mark dirty cells.
    for (const auto& recipe : scatterRecipes_) {
        auto& layer = scatterLayers_[recipe.id];
        if (!recipe.enabled) {
            layer.initialized = true;
            layer.cells.clear();
            ++stats.skippedDisabled;
            continue;
        }
        const auto& terrainCells = recipeCells[recipe.id];
        if (rebuildAll || !layer.initialized) {
            layer.cells.clear();
            layer.initialized = true;
            for (const auto& cell : terrainCells) {
                ScatterCellCache cache;
                cache.dirty = true;
                layer.cells.emplace(cell, std::move(cache));
            }
        } else {
            for (auto it = layer.cells.begin(); it != layer.cells.end();) {
                if (terrainCells.find(it->first) == terrainCells.end()) it = layer.cells.erase(it);
                else ++it;
            }
            for (const auto& cell : terrainCells) {
                auto [it, inserted] = layer.cells.emplace(cell, ScatterCellCache{});
                if (inserted) it->second.dirty = true;
            }
        }
    }

    // Resolve streaming residency before generation. Non-streaming keeps every cell resident.
    const bool streaming = settings.streaming.enabled;
    uint32_t loadedThisUpdate = 0;
    uint32_t unloadedThisUpdate = 0;
    uint32_t pendingDirtyCells = 0;
    uint32_t skippedBudget = 0;
    if (streaming) {
        struct ResidentCandidate {
            double distance = 0.0;
            std::string recipe;
            int32_t x = 0;
            int32_t y = 0;
        };
        std::vector<ResidentCandidate> candidates;
        const glm::dvec3 loadCenter = streamingCamera_ +
            StreamingLookahead(streamingVelocity_, settings.streaming);
        const auto cellDistance = [&](const ScatterRecipe& recipe, int32_t x, int32_t y) {
            if (!streamingCameraValid_) return std::numeric_limits<double>::infinity();
            return DistanceToCellAabb(streamingCamera_, x, y, recipe.cellSize);
        };
        const auto forwardDistance = [&](const ScatterRecipe& recipe, int32_t x, int32_t y) {
            if (!streamingCameraValid_) return std::numeric_limits<double>::infinity();
            return DistanceToCellAabb(loadCenter, x, y, recipe.cellSize);
        };
        for (const auto& recipe : scatterRecipes_) {
            if (!recipe.enabled) continue;
            auto& layer = scatterLayers_[recipe.id];
            for (const auto& [key, cell] : layer.cells) {
                if (cell.dirty) ++pendingDirtyCells;
                const double currentDistance = cellDistance(recipe, key.first, key.second);
                const double forward = forwardDistance(recipe, key.first, key.second);
                const double loadDistance = std::min(currentDistance, forward);
                const bool wanted = streamingCameraValid_ &&
                    (cell.resident ? currentDistance <= settings.streaming.unloadRadius
                                   : loadDistance <= settings.streaming.loadRadius);
                if (wanted) candidates.push_back({cell.resident ? currentDistance : loadDistance,
                    recipe.id, key.first, key.second});
            }
        }
        std::sort(candidates.begin(), candidates.end(), [](const ResidentCandidate& a, const ResidentCandidate& b) {
            if (a.distance != b.distance) return a.distance < b.distance;
            if (a.recipe != b.recipe) return a.recipe < b.recipe;
            if (a.x != b.x) return a.x < b.x;
            return a.y < b.y;
        });
        const std::size_t residentLimit = std::max<uint32_t>(1, settings.streaming.maxResidentCells);
        if (candidates.size() > residentLimit) {
            for (std::size_t i = residentLimit; i < candidates.size(); ++i) ++skippedBudget;
            candidates.resize(residentLimit);
        }
        std::set<std::tuple<std::string, int32_t, int32_t>> selected;
        for (const auto& candidate : candidates)
            selected.emplace(candidate.recipe, candidate.x, candidate.y);
        for (const auto& recipe : scatterRecipes_) {
            if (!recipe.enabled) continue;
            auto& layer = scatterLayers_[recipe.id];
            for (auto& [key, cell] : layer.cells) {
                const bool wanted = selected.find(std::make_tuple(recipe.id, key.first, key.second)) != selected.end();
                if (wanted) {
                    if (!cell.resident) {
                        cell.resident = true;
                        cell.dirty = true;
                        ++loadedThisUpdate;
                    }
                } else {
                    if (cell.resident) ++unloadedThisUpdate;
                    cell.resident = false;
                    cell.candidates.clear();
                    cell.accepted.clear();
                    cell.candidatesValid = false;
                    cell.acceptedValid = false;
                    cell.dirty = false;
                }
            }
        }
    } else {
        for (const auto& recipe : scatterRecipes_) {
            auto& layer = scatterLayers_[recipe.id];
            for (auto& entry : layer.cells) entry.second.resident = true;
        }
    }

    // Rebuilding one cell can change accepted placements in spacing neighbors.
    for (const auto& recipe : scatterRecipes_) {
        if (!recipe.enabled) continue;
        auto& layer = scatterLayers_[recipe.id];
        const int32_t radius = recipe.minSpacing <= 0.0 ? 0 :
            static_cast<int32_t>(std::floor(recipe.minSpacing / recipe.cellSize)) + 1;
        if (radius <= 0) continue;
        std::vector<std::pair<int32_t, int32_t>> dirtyCells;
        for (const auto& [key, cell] : layer.cells) {
            if (cell.dirty && cell.resident) dirtyCells.push_back(key);
        }
        for (const auto& [x, y] : dirtyCells) {
            for (int32_t dy = -radius; dy <= radius; ++dy) {
                for (int32_t dx = -radius; dx <= radius; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    const auto it = layer.cells.find({x + dx, y + dy});
                    if (it == layer.cells.end()) continue;
                    it->second.dirty = true;
                    it->second.acceptedValid = true;
                }
            }
        }
    }

    // Generate deterministic candidates and evaluate seam-safe spacing.
    for (const auto& recipe : scatterRecipes_) {
        if (!recipe.enabled) continue;
        auto& layer = scatterLayers_[recipe.id];
        const Species* species = FindSpecies(recipe.species);
        if (!species) return Fail(error, "scatter species is not loaded: " + recipe.species);
        stats.cellsConsidered += static_cast<uint32_t>(layer.cells.size());

        std::vector<std::pair<int32_t, int32_t>> dirty;
        for (const auto& [key, cell] : layer.cells) {
            if (cell.dirty && cell.resident) dirty.push_back(key);
        }
        for (const auto& [x, y] : dirty) {
            auto& cell = layer.cells.at({x, y});
            cell.candidates.clear();
            cell.accepted.clear();
            cell.candidatesValid = false;
            cell.acceptedValid = true;
            cell.dirty = false;
            ++stats.cellsRebuilt;

            const auto key = std::make_pair(recipe.id, std::make_pair(x, y));
            const auto precomputedIt = precomputed ? precomputed->find(key) : Vegetation::ScatterCandidateMap::const_iterator{};
            if (precomputed && precomputedIt != precomputed->end()) {
                cell.candidates = precomputedIt->second.first;
                const auto& source = precomputedIt->second.second;
                stats.candidates += source.candidates;
                stats.rejectedTerrain += source.rejectedTerrain;
                stats.rejectedHeight += source.rejectedHeight;
                stats.rejectedSlope += source.rejectedSlope;
                stats.rejectedRoad += source.rejectedRoad;
                stats.rejectedExclusion += source.rejectedExclusion;
                stats.rejectedSurface += source.rejectedSurface;
                stats.rejectedSurfaceMissing += source.rejectedSurfaceMissing;
                stats.rejectedSurfaceEdge += source.rejectedSurfaceEdge;
                stats.rejectedSurfaceDensity += source.rejectedSurfaceDensity;
            } else {
                auto generated = GenerateCellCandidates(snapshot, recipe, species->prepared.variants.size(), x, y);
                cell.candidates = std::move(generated.first);
                stats.candidates += generated.second.candidates;
                stats.rejectedTerrain += generated.second.rejectedTerrain;
                stats.rejectedHeight += generated.second.rejectedHeight;
                stats.rejectedSlope += generated.second.rejectedSlope;
                stats.rejectedRoad += generated.second.rejectedRoad;
                stats.rejectedExclusion += generated.second.rejectedExclusion;
                stats.rejectedSurface += generated.second.rejectedSurface;
                stats.rejectedSurfaceMissing += generated.second.rejectedSurfaceMissing;
                stats.rejectedSurfaceEdge += generated.second.rejectedSurfaceEdge;
                stats.rejectedSurfaceDensity += generated.second.rejectedSurfaceDensity;
            }
            cell.candidatesValid = true;
        }

        const int32_t radius = recipe.minSpacing <= 0.0 ? 0 :
            static_cast<int32_t>(std::floor(recipe.minSpacing / recipe.cellSize)) + 1;
        const double spacingSq = recipe.minSpacing * recipe.minSpacing;
        for (const auto& [x, y] : dirty) {
            auto& cell = layer.cells.at({x, y});
            cell.accepted.clear();
            for (std::size_t i = 0; i < cell.candidates.size(); ++i) {
                const auto& candidate = cell.candidates[i];
                bool rejected = false;
                if (recipe.minSpacing > 0.0) {
                    const glm::dvec2 xy(candidate.position.x, candidate.position.y);
                    for (const auto& fixed : placements_) {
                        if (!fixed.owner.empty()) continue;
                        if (glm::dot(glm::dvec2(fixed.position.x, fixed.position.y) - xy,
                                     glm::dvec2(fixed.position.x, fixed.position.y) - xy) < spacingSq) {
                            rejected = true;
                            break;
                        }
                    }
                    if (!rejected) {
                        for (int32_t dy = -radius; dy <= radius && !rejected; ++dy) {
                            for (int32_t dx = -radius; dx <= radius && !rejected; ++dx) {
                                const auto found = layer.cells.find({x + dx, y + dy});
                                if (found == layer.cells.end() || !found->second.resident ||
                                    !found->second.candidatesValid) continue;
                                const auto& other = found->second.candidates;
                                for (std::size_t j = 0; j < other.size(); ++j) {
                                    if (!LowerRank(x + dx, y + dy, j, x, y, i)) continue;
                                    const auto& point = other[j];
                                    const glm::dvec2 delta(point.position.x - candidate.position.x,
                                                           point.position.y - candidate.position.y);
                                    if (glm::dot(delta, delta) < spacingSq) {
                                        rejected = true;
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
                if (rejected) {
                    ++stats.rejectedSpacing;
                } else {
                    cell.accepted.push_back(candidate);
                }
            }
            cell.acceptedValid = false;
        }
    }

    // Rebuild generated placements in deterministic recipe/cell order without moving manual placements.
    // Provider-owned placements are preserved separately from recipe-generated placements.
    std::vector<Placement> next;
    next.reserve(placements_.size());
    for (const auto& placement : placements_) {
        if (placement.owner.empty()) next.push_back(placement);
    }
    for (const auto& [providerId, provider] : providerPlacements_) {
        (void)providerId;
        for (const Placement& placement : provider) next.push_back(placement);
    }
    uint32_t streamingInstances = 0;
    const uint32_t streamingInstanceLimit = settings.streaming.enabled
        ? settings.streaming.maxResidentInstances : std::numeric_limits<uint32_t>::max();
    for (const auto& recipe : scatterRecipes_) {
        if (!recipe.enabled) continue;
        auto& layer = scatterLayers_[recipe.id];
        for (const auto& [key, cell] : layer.cells) {
            if (streaming && !cell.resident) continue;
            for (const auto& placement : cell.accepted) {
                if (streaming && streamingInstances >= streamingInstanceLimit) {
                    ++skippedBudget;
                    continue;
                }
                next.push_back(placement);
                ++stats.placed;
                if (streaming) ++streamingInstances;
            }
        }
    }
    bool changed = next.size() != placements_.size();
    if (!changed) {
        for (std::size_t i = 0; i < next.size(); ++i) {
            const auto& a = next[i];
            const auto& b = placements_[i];
            if (a.id != b.id || a.owner != b.owner || a.species != b.species || a.variant != b.variant ||
                a.position != b.position || a.yawDegrees != b.yawDegrees || a.scale != b.scale ||
                a.tint != b.tint || a.windPhase != b.windPhase || a.up != b.up ||
                a.planetId != b.planetId || a.regionId != b.regionId) {
                changed = true;
                break;
            }
        }
    }
    if (changed) {
        placements_ = std::move(next);
        cellsValid_ = false;
        placementBounds_.clear();
        ++revision_;
    }
    lastScatterStats_ = stats;
    if (outStats) *outStats = stats;
    if (streaming) {
        uint32_t residentCells = 0;
        for (const auto& recipe : scatterRecipes_) {
            const auto found = scatterLayers_.find(recipe.id);
            if (found == scatterLayers_.end()) continue;
            for (const auto& [key, cell] : found->second.cells) {
                if (cell.resident) ++residentCells;
            }
        }
        lastStreamingStats_.enabled = true;
        lastStreamingStats_.async = settings.streaming.async;
        lastStreamingStats_.pendingJobs = 0;
        streamingApplied_ = true;
        appliedStreamingSettings_ = settings.streaming;
        lastStreamingStats_.residentCells = residentCells;
        lastStreamingStats_.loadedThisUpdate = loadedThisUpdate;
        lastStreamingStats_.unloadedThisUpdate = unloadedThisUpdate;
        lastStreamingStats_.pendingDirtyCells = pendingDirtyCells;
        lastStreamingStats_.residentInstances = streamingInstances;
        lastStreamingStats_.skippedBudget = skippedBudget;
        lastStreamingStats_.updateSerial = ++streamingSerial_;
    } else {
        lastStreamingStats_ = {};
    }
    return true;
}

struct StreamingAsyncState {
    std::thread worker;
    std::atomic<bool> ready{false};
    std::atomic<bool> cancelRequested{false};
    uint64_t baseRevision = 0;
    glm::dvec3 loadCenter{0.0};
    StreamingSettings settings;
    Vegetation::ScatterCandidateMap candidates;
    std::string error;
};

namespace {

bool SameStreamingSettings(const StreamingSettings& a, const StreamingSettings& b) {
    return a.enabled == b.enabled && a.async == b.async &&
        a.loadRadius == b.loadRadius && a.unloadRadius == b.unloadRadius &&
        a.predictiveSeconds == b.predictiveSeconds &&
        a.maxResidentCells == b.maxResidentCells && a.maxResidentInstances == b.maxResidentInstances;
}

} // namespace

void Vegetation::StopAsyncStreaming() {
    auto state = std::move(asyncStreaming_);
    if (!state) return;
    state->cancelRequested.store(true, std::memory_order_release);
    if (state->worker.joinable()) state->worker.join();
}

Vegetation::~Vegetation() {
    StopAsyncStreaming();
}

bool Vegetation::StreamingPending() const {
    return asyncStreaming_ && !asyncStreaming_->ready.load(std::memory_order_acquire);
}

bool Vegetation::UpdateStreaming(const Scene& scene, glm::dvec3 cameraPosition, StreamingStats* outStats,
                                 std::string* error) {
    return UpdateStreaming(scene, cameraPosition, streamingVelocity_, outStats, error);
}

bool Vegetation::UpdateStreaming(const Scene& scene, glm::dvec3 cameraPosition, glm::dvec3 cameraVelocity,
                                 StreamingStats* outStats, std::string* error) {
    struct UpdateTimer {
        StreamingStats& output;
        StreamingStats* caller;
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        ~UpdateTimer() {
            const double ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - start).count();
            output.lastUpdateMs = ms;
            if (caller) caller->lastUpdateMs = ms;
        }
    } updateTimer{lastStreamingStats_, outStats};
    if (!std::isfinite(cameraPosition.x) || !std::isfinite(cameraPosition.y) ||
        !std::isfinite(cameraPosition.z)) return Fail(error, "streaming camera position must be finite");
    if (!std::isfinite(cameraVelocity.x) || !std::isfinite(cameraVelocity.y) ||
        !std::isfinite(cameraVelocity.z)) return Fail(error, "streaming camera velocity must be finite");
    if (!settings.enabled) {
        StopAsyncStreaming();
        lastStreamingStats_ = {};
        if (outStats) *outStats = lastStreamingStats_;
        return true;
    }
    streamingVelocity_ = cameraVelocity;
    const glm::dvec3 predictedCenter = cameraPosition +
        StreamingLookahead(cameraVelocity, settings.streaming);
    if (!settings.streaming.enabled) {
        StopAsyncStreaming();
        lastStreamingStats_ = {};
        if (outStats) *outStats = lastStreamingStats_;
        return true;
    }
    if (!settings.streaming.async) StopAsyncStreaming();

    if (settings.streaming.async && asyncStreaming_) {
        if (!asyncStreaming_->ready.load(std::memory_order_acquire)) {
            const double moved = glm::length(asyncStreaming_->loadCenter - predictedCenter);
            if (moved > std::max(settings.streaming.loadRadius, settings.streaming.unloadRadius))
                asyncStreaming_->cancelRequested.store(true, std::memory_order_release);
            lastStreamingStats_.enabled = true;
            lastStreamingStats_.async = true;
            lastStreamingStats_.pendingJobs = 1;
            if (outStats) *outStats = lastStreamingStats_;
            return true;
        }
        auto state = std::move(asyncStreaming_);
        if (state->worker.joinable()) state->worker.join();
        const bool valid = state->baseRevision == revision_ &&
            SameStreamingSettings(state->settings, settings.streaming);
        if (valid && !state->error.empty()) {
            if (error) *error = state->error;
            return false;
        }
        const double moveSinceJob = valid ? glm::length(state->loadCenter - predictedCenter) : 0.0;
        const bool usable = valid && !state->cancelRequested.load(std::memory_order_acquire) &&
            moveSinceJob <= std::max(settings.streaming.loadRadius, settings.streaming.unloadRadius);
        if (usable) {
            streamingCamera_ = cameraPosition;
            streamingCameraValid_ = true;
            ScatterStats stats;
            if (!RebuildScatterInternal(scene, false, &stats, error, &state->candidates)) return false;
            lastStreamingStats_.async = true;
            lastStreamingStats_.pendingJobs = 0;
            if (outStats) *outStats = lastStreamingStats_;
            return true;
        }
        streamingCameraValid_ = false;
    }

    if (streamingCameraValid_ && !HasDirtyScatter() && streamingApplied_ &&
        SameStreamingSettings(appliedStreamingSettings_, settings.streaming)) {
        const double moved = glm::length(cameraPosition - streamingCamera_);
        const double updateThreshold = std::max(4.0,
            std::min(settings.streaming.loadRadius, settings.streaming.unloadRadius) * 0.08);
        if (moved <= updateThreshold) {
            if (outStats) {
                *outStats = lastStreamingStats_;
                outStats->loadedThisUpdate = 0;
                outStats->unloadedThisUpdate = 0;
                outStats->skippedBudget = 0;
            }
            return true;
        }
    }

    if (settings.streaming.async) {
        if (asyncStreaming_ && asyncStreaming_->worker.joinable()) asyncStreaming_->worker.join();
        auto state = std::make_shared<StreamingAsyncState>();
        state->baseRevision = revision_;
        state->loadCenter = predictedCenter;
        state->settings = settings.streaming;
        const ScatterSnapshot snapshot = BuildScatterSnapshot(scene);
        const std::vector<ScatterRecipe> recipes = scatterRecipes_;
        std::map<std::string, std::size_t> variantCounts;
        for (const auto& species : species_) variantCounts[species.path] = species.prepared.variants.size();
        struct Request {
            std::size_t recipe = 0;
            int32_t x = 0;
            int32_t y = 0;
        };
        std::vector<Request> requests;
        const std::size_t perRecipeRequestLimit =
            std::min<std::size_t>(MaxGroveCells, std::max<std::size_t>(64,
                static_cast<std::size_t>(settings.streaming.maxResidentCells) * 4 + 32));
        for (std::size_t ri = 0; ri < recipes.size(); ++ri) {
            const auto& recipe = recipes[ri];
            if (!recipe.enabled) continue;
            std::set<std::pair<int32_t, int32_t>> residentCells;
            const auto layerFound = scatterLayers_.find(recipe.id);
            if (layerFound != scatterLayers_.end()) {
                for (const auto& [key, cell] : layerFound->second.cells) {
                    if (cell.resident || cell.dirty) residentCells.insert(key);
                }
            }
            std::vector<std::pair<double, std::pair<int32_t, int32_t>>> cells;
            const double searchRadius = settings.streaming.unloadRadius + recipe.minSpacing + recipe.cellSize;
            for (const auto& terrain : snapshot.terrains) {
                if (terrain.Size().x <= 0.0 || terrain.Size().y <= 0.0) continue;
                const glm::dvec3 terrainOrigin = terrain.Origin();
                const glm::dvec2 terrainSize = terrain.Size();
                const int32_t cx0 = static_cast<int32_t>(std::floor(terrainOrigin.x / recipe.cellSize));
                const int32_t cx1 = static_cast<int32_t>(std::floor((terrainOrigin.x + terrainSize.x - 1e-7) / recipe.cellSize));
                const int32_t cy0 = static_cast<int32_t>(std::floor(terrainOrigin.y / recipe.cellSize));
                const int32_t cy1 = static_cast<int32_t>(std::floor((terrainOrigin.y + terrainSize.y - 1e-7) / recipe.cellSize));
                for (int32_t y = cy0; y <= cy1; ++y) {
                    for (int32_t x = cx0; x <= cx1; ++x) {
                        const double d = std::min(
                            DistanceToCellAabb(cameraPosition, x, y, recipe.cellSize),
                            DistanceToCellAabb(predictedCenter, x, y, recipe.cellSize));
                        if (d <= searchRadius) cells.push_back({d, {x, y}});
                    }
                }
            }
            for (const auto& key : residentCells) {
                const double d = std::min(
                    DistanceToCellAabb(cameraPosition, key.first, key.second, recipe.cellSize),
                    DistanceToCellAabb(predictedCenter, key.first, key.second, recipe.cellSize));
                cells.push_back({d, key});
            }
            std::sort(cells.begin(), cells.end());
            std::set<std::pair<int32_t, int32_t>> selected;
            for (const auto& key : residentCells) {
                if (selected.size() >= perRecipeRequestLimit) break;
                selected.insert(key);
            }
            for (const auto& [distance, cell] : cells) {
                (void)distance;
                if (selected.size() >= perRecipeRequestLimit) break;
                selected.insert(cell);
            }
            for (const auto& cell : selected) requests.push_back({ri, cell.first, cell.second});
        }
        state->worker = std::thread([state, snapshot, recipes, variantCounts, requests]() {
            try {
                Vegetation::ScatterCandidateMap candidates;
                for (const auto& request : requests) {
                    if (state->cancelRequested.load(std::memory_order_acquire)) break;
                    if (request.recipe >= recipes.size()) continue;
                    const auto& recipe = recipes[request.recipe];
                    const auto variantIt = variantCounts.find(recipe.species);
                    if (variantIt == variantCounts.end() || variantIt->second == 0) continue;
                    auto generated = GenerateCellCandidates(snapshot, recipe, variantIt->second,
                        request.x, request.y, &state->cancelRequested);
                    candidates[std::make_pair(recipe.id, std::make_pair(request.x, request.y))] =
                        std::move(generated);
                }
                state->candidates = std::move(candidates);
            } catch (const std::exception& exception) {
                state->error = exception.what();
            }
            state->ready.store(true, std::memory_order_release);
        });
        asyncStreaming_ = state;
        lastStreamingStats_.enabled = true;
        lastStreamingStats_.async = true;
        lastStreamingStats_.pendingJobs = 1;
        if (outStats) *outStats = lastStreamingStats_;
        return true;
    }

    streamingCamera_ = cameraPosition;
    streamingCameraValid_ = true;
    if (!RebuildScatter(scene, false, nullptr, error)) return false;
    if (outStats) *outStats = lastStreamingStats_;
    return true;
}

} // namespace Crescendo::Grove

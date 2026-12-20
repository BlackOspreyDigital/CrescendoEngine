#include "scene/TerrainRoadGrade.hpp"
#include "scene/BaseEntity.hpp"
#include "scene/components/RoadSplineComponent.hpp"
#include "scene/components/TerrainComponent.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace Crescendo {
namespace {
    constexpr double clearance = 0.035; // A small lip; never let the ground compete with the asphalt depth.
    constexpr double noHeight = std::numeric_limits<double>::infinity();

    double cross(glm::dvec2 a, glm::dvec2 b) { return a.x * b.y - a.y * b.x; }

    struct Grid {
        glm::ivec2 cells;
        glm::dvec2 spacing;

        size_t index(glm::ivec2 p) const { return static_cast<size_t>(p.y) * (cells.x + 1) + p.x; }
        glm::dvec2 position(glm::ivec2 p) const {
            return {HeightfieldGrid::Coordinate(spacing.x * cells.x, cells.x, p.x),
                    HeightfieldGrid::Coordinate(spacing.y * cells.y, cells.y, p.y)};
        }

        template<typename Visit>
        void visit(glm::dvec2 lower, glm::dvec2 upper, glm::ivec2 limit, Visit&& visitPoint) const {
            if (upper.x < 0 || upper.y < 0 || lower.x > spacing.x * cells.x || lower.y > spacing.y * cells.y) return;
            const auto lo = glm::ivec2(glm::clamp(glm::floor(lower / spacing), glm::dvec2(0), glm::dvec2(limit)));
            const auto hi = glm::ivec2(glm::clamp(glm::ceil(upper / spacing), glm::dvec2(0), glm::dvec2(limit)));
            for (int y = lo.y; y <= hi.y; ++y) {
                for (int x = lo.x; x <= hi.x; ++x) visitPoint(glm::ivec2(x, y));
            }
        }
    };

    struct Triangle {
        std::array<glm::dvec3, 3> p;
        glm::dvec2 lower() const { return glm::dvec2(glm::min(glm::min(p[0], p[1]), p[2])); }
        glm::dvec2 upper() const { return glm::dvec2(glm::max(glm::max(p[0], p[1]), p[2])); }

        glm::dvec2 coordinates(glm::dvec2 point) const {
            const glm::dvec2 d = point - glm::dvec2(p[0]);
            const glm::dvec2 ab(p[1] - p[0]), ac(p[2] - p[0]);
            const double area = cross(ab, ac);
            return {cross(d, ac) / area, cross(ab, d) / area};
        }
        double height(glm::dvec2 uv) const { return p[0].z + uv.x * (p[1].z - p[0].z) + uv.y * (p[2].z - p[0].z); }
    };

    using Polygon = std::array<glm::dvec2, 8>;

    // The largest penetration of two linear triangles is at a vertex of their XY intersection.
    double penetration(const Triangle& terrain, const Triangle& road) {
        Polygon clipped{glm::dvec2(terrain.p[0]), glm::dvec2(terrain.p[1]), glm::dvec2(terrain.p[2])};
        size_t count = 3;
        for (size_t e = 0; e < 3 && count; ++e) {
            const glm::dvec2 a(road.p[e]), direction = glm::dvec2(road.p[(e + 1) % 3]) - a;
            Polygon next;
            size_t n = 0;
            auto previous = clipped[count - 1];
            double side = cross(direction, previous - a);
            for (size_t i = 0; i < count; ++i) {
                const auto point = clipped[i];
                const double other = cross(direction, point - a);
                if ((side >= 0.0) != (other >= 0.0)) next[n++] = glm::mix(previous, point, side / (side - other));
                if (other >= 0.0) next[n++] = point;
                previous = point;
                side = other;
            }
            std::copy_n(next.begin(), n, clipped.begin());
            count = n;
        }
        double depth = 0.0;
        for (size_t i = 0; i < count; ++i) {
            depth = std::max(depth, terrain.height(terrain.coordinates(clipped[i])) - road.height(road.coordinates(clipped[i])) + clearance);
        }
        return depth;
    }
}

static const char* gradeOrPaint(TerrainComponent& terrain, const RoadSplineComponent& road, float falloff, bool paint) {
    if (!std::isfinite(falloff) || falloff <= 0.0f) return "Enter a positive shoulder falloff.";
    std::vector<Vertex> deck;
    std::vector<uint32_t> triangles;
    if (!road.BuildGradingSurface(deck, triangles)) return "The road needs a committed driving surface.";

    auto next = terrain.Data();
    if (next.heights.empty()) return "The landscape has no heightfield.";
    const Grid grid{next.cells, next.size / glm::dvec2(next.cells)};
    const auto offset = road.owner->origin - terrain.owner->origin;
    const auto triangleAt = [&](size_t i) -> Triangle {
        return {{offset + glm::dvec3(deck[triangles[i]].pos), offset + glm::dvec3(deck[triangles[i + 1]].pos),
                 offset + glm::dvec3(deck[triangles[i + 2]].pos)}};
    };
    std::vector<double> surface(next.heights.size(), noHeight);
    for (size_t i = 0; i < triangles.size(); i += 3) {
        const auto tri = triangleAt(i);
        grid.visit(tri.lower(), tri.upper(), grid.cells, [&](glm::ivec2 p) {
            const auto uv = tri.coordinates(grid.position(p));
            if (uv.x >= -1e-9 && uv.y >= -1e-9 && uv.x + uv.y <= 1.0 + 1e-9) {
                auto& z = surface[grid.index(p)];
                z = std::min(z, tri.height(uv));
            }
        });
    }

    struct Shoulder { double distanceSquared; double z; };
    const double radiusSquared = double(falloff) * falloff;
    std::vector<Shoulder> shoulder(next.heights.size(), {radiusSquared, 0.0});
    const auto recordEdge = [&](glm::dvec3 a, glm::dvec3 b) {
        const glm::dvec2 dir(b - a), start(a);
        const double lengthSquared = glm::dot(dir, dir);
        if (lengthSquared < 1e-10) return;
        const glm::dvec2 expansion(falloff);
        grid.visit(glm::dvec2(glm::min(a, b)) - expansion, glm::dvec2(glm::max(a, b)) + expansion,
            grid.cells, [&](glm::ivec2 p) {
                const size_t index = grid.index(p);
                if (surface[index] != noHeight) return;
                const auto delta = grid.position(p) - start;
                const double t = std::clamp(glm::dot(dir, delta) / lengthSquared, 0.0, 1.0);
                const auto d = delta - t * dir;
                const double distanceSquared = glm::dot(d, d);
                if (distanceSquared < shoulder[index].distanceSquared) {
                    shoulder[index] = {distanceSquared, glm::mix(a.z, b.z, t)};
                }
            });
    };
    const auto& sections = road.Samples();
    const float halfWidth = road.Settings().width * 0.5f;
    const auto edge = [&](size_t section, double side) {
        return sections[section].center - terrain.owner->origin + sections[section].right * (side * halfWidth);
    };
    for (size_t i = 1; i < sections.size(); ++i) {
        for (double side : {-1.0, 1.0}) recordEdge(edge(i - 1, side), edge(i, side));
    }
    if (!road.Settings().closedLoop) {
        recordEdge(edge(0, -1), edge(0, 1));
        const size_t last = sections.size() - 1;
        recordEdge(edge(last, -1), edge(last, 1));
    }

    if (paint) {
        if (next.surfaceWeights.empty()) next.surfaceWeights.resize(next.heights.size(), glm::vec2(0.0f));
        bool changed = false;
        for (size_t i = 0; i < next.surfaceWeights.size(); ++i) {
            if (surface[i] == noHeight && shoulder[i].distanceSquared >= radiusSquared) continue;
            const float t = surface[i] != noHeight ? 0.0f :
                static_cast<float>(std::sqrt(shoulder[i].distanceSquared) / falloff);
            const float grass = glm::smoothstep(0.15f, 0.65f, t);
            const float blend = 1.0f - glm::smoothstep(0.72f, 1.0f, t);
            auto& weight = next.surfaceWeights[i];
            const auto painted = glm::mix(weight, glm::vec2(grass, 1.0f - grass), blend);
            changed |= painted != weight;
            weight = painted;
        }
        return changed ? terrain.Commit(std::move(next)) : nullptr;
    }

    for (size_t i = 0; i < next.heights.size(); ++i) {
        if (surface[i] != noHeight) next.heights[i] = static_cast<float>(surface[i] - clearance);
        else if (shoulder[i].distanceSquared < radiusSquared) {
            const double weight = 1.0 - glm::smoothstep(0.0, double(falloff), std::sqrt(shoulder[i].distanceSquared));
            next.heights[i] = static_cast<float>(glm::mix(double(next.heights[i]), shoulder[i].z - clearance, weight));
        }
    }

    // A terrain cell can bridge a dip or a bank even when all its nodes individually clear the deck.
    // Lower only cells with an actual triangle intersection, by enough to restore the lip.
    std::vector<double> correction(next.heights.size());
    for (size_t i = 0; i < triangles.size(); i += 3) {
        const auto tri = triangleAt(i);
        const auto min = tri.lower();
        const auto max = tri.upper();
        grid.visit(min, max, grid.cells - 1, [&](glm::ivec2 p) {
            const auto lower = grid.position(p), upper = grid.position(p + glm::ivec2(1));
            if (glm::any(glm::greaterThan(lower, max)) || glm::any(glm::lessThan(upper, min))) return;
            const auto check = [&](std::array<glm::ivec2, 3> cell) {
                Triangle ground;
                for (size_t k = 0; k < 3; ++k) ground.p[k] = {grid.position(cell[k]), next.heights[grid.index(cell[k])]};
                const double depth = penetration(ground, tri);
                for (const auto& node : cell) {
                    auto& shift = correction[grid.index(node)];
                    shift = std::max(shift, depth);
                }
            };
            const auto x = p + glm::ivec2(1, 0), y = p + glm::ivec2(0, 1), xy = p + glm::ivec2(1, 1);
            check({p, x, y});
            check({x, xy, y});
        });
    }
    for (size_t i = 0; i < correction.size(); ++i) next.heights[i] -= static_cast<float>(correction[i]);
    if (next.heights == terrain.Data().heights) return nullptr;
    return terrain.Commit(std::move(next));
}

const char* GradeTerrainToRoad(TerrainComponent& terrain, const RoadSplineComponent& road, float falloff) {
    return gradeOrPaint(terrain, road, falloff, false);
}

const char* PaintTerrainRoadShoulder(TerrainComponent& terrain, const RoadSplineComponent& road, float falloff) {
    return gradeOrPaint(terrain, road, falloff, true);
}
}

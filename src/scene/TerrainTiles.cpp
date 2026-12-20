#include "TerrainTiles.hpp"

#include <cstring>

namespace Crescendo {
    namespace {
        TerrainTileView View(const TerrainTileEdit& tile) { return {tile.origin, tile.field}; }

        bool Valid(TerrainTileView tile) {
            return tile.field && HeightfieldGrid::ValidLayout(*tile.field) &&
                (tile.field->surfaceWeights.empty() || tile.field->surfaceWeights.size() == tile.field->heights.size()) &&
                std::isfinite(tile.origin.x) && std::isfinite(tile.origin.y) && std::isfinite(tile.origin.z);
        }

        glm::dvec2 Step(const Heightfield& field) { return field.size / glm::dvec2(field.cells); }

        enum class Contact { None, Overlap, Incompatible, Shared };

        Contact Classify(TerrainTileView a, TerrainTileView b, glm::ivec2& offset) {
            const glm::dvec2 delta = glm::dvec2(b.origin) - glm::dvec2(a.origin);
            const auto stepA = Step(*a.field);
            const auto stepB = Step(*b.field);
            const auto tolerance = glm::min(stepA, stepB) * 1e-7;
            const auto extent = glm::min(a.field->size, delta + b.field->size) - glm::max(glm::dvec2(0), delta);
            if (extent.x < -tolerance.x || extent.y < -tolerance.y) return Contact::None;
            if (extent.x > tolerance.x && extent.y > tolerance.y) return Contact::Overlap;

            const auto shift = glm::round(delta / stepA);
            if (a.origin.z != b.origin.z ||
                glm::any(glm::greaterThan(glm::abs(stepA - stepB), tolerance / double(Heightfield::maxCells))) ||
                glm::any(glm::greaterThan(glm::abs(delta - shift * stepA), tolerance)) ||
                glm::any(glm::lessThan(shift, -glm::dvec2(b.field->cells))) ||
                glm::any(glm::greaterThan(shift, glm::dvec2(a.field->cells)))) return Contact::Incompatible;

            offset = glm::ivec2(shift);
            const auto first = glm::max(glm::ivec2(0), offset);
            const auto last = glm::min(a.field->cells, offset + b.field->cells);
            if (first.x < last.x && first.y < last.y) return Contact::Overlap;
            return Contact::Shared;
        }

        size_t Index(const Heightfield& field, glm::ivec2 point) {
            return size_t(point.y) * (field.cells.x + 1) + point.x;
        }

        bool Contains(const Heightfield& field, glm::ivec2 point) {
            return point.x >= 0 && point.y >= 0 && point.x <= field.cells.x && point.y <= field.cells.y;
        }

        glm::vec2 Weight(const Heightfield& field, size_t index) {
            return field.surfaceWeights.empty() ? glm::vec2(0) : field.surfaceWeights[index];
        }

        bool Same(float a, float b) { return std::memcmp(&a, &b, sizeof(float)) == 0; }
        bool Same(glm::vec2 a, glm::vec2 b) { return Same(a.x, b.x) && Same(a.y, b.y); }

        void SetWeight(TerrainTileEdit& tile, size_t index, glm::vec2 weight) {
            auto& field = *tile.field;
            if (Same(Weight(field, index), weight)) return;
            if (field.surfaceWeights.empty()) field.surfaceWeights.resize(field.heights.size(), glm::vec2(0));
            field.surfaceWeights[index] = weight;
            tile.changed = true;
        }

        void SetHeight(TerrainTileEdit& tile, size_t index, float height) {
            auto& prior = tile.field->heights[index];
            if (Same(prior, height)) return;
            prior = height;
            tile.changed = true;
        }

        template<class Sample>
        void VisitShared(const Heightfield& a, const Heightfield& b, glm::ivec2 offset, Sample sample) {
            const auto first = glm::max(glm::ivec2(0), offset);
            const auto last = glm::min(a.cells, offset + b.cells);
            for (int y = first.y; y <= last.y; ++y) {
                for (int x = first.x; x <= last.x; ++x) {
                    const glm::ivec2 point(x, y);
                    sample(point, Index(b, point - offset));
                }
            }
        }

        struct EdgeSample {
            const Heightfield* field = nullptr;
            size_t index = 0;
        };

        // Consecutive indices around the perimeter, with each corner represented once.
        size_t EdgeIndex(glm::ivec2 cells, glm::ivec2 point) {
            if (point.y == 0) return point.x;
            if (point.x == cells.x) return cells.x + point.y;
            if (point.y == cells.y) return 2 * cells.x + cells.y - point.x;
            return 2 * (cells.x + cells.y) - point.y;
        }

        const char* CollectEdges(TerrainTileView tile, const std::vector<TerrainTileView>& existing,
                                 std::vector<EdgeSample>& edges) {
            if (!Valid(tile)) return "Invalid terrain grid";
            for (const auto other : existing) {
                if (!Valid(other)) return "Invalid existing terrain grid";
                glm::ivec2 offset;
                switch (Classify(tile, other, offset)) {
                    case Contact::None: continue;
                    case Contact::Overlap: return "Terrain tiles overlap";
                    case Contact::Incompatible: return "Touching terrain tiles must have aligned grids and the same elevation datum";
                    case Contact::Shared: break;
                }
                if (edges.empty()) edges.resize(2 * (tile.field->cells.x + tile.field->cells.y));
                bool conflict = false;
                VisitShared(*tile.field, *other.field, offset, [&](glm::ivec2 point, size_t index) {
                    auto& edge = edges[EdgeIndex(tile.field->cells, point)];
                    if (!edge.field) edge = {other.field, index};
                    else if (!Same(edge.field->heights[edge.index], other.field->heights[index]) ||
                             !Same(Weight(*edge.field, edge.index), Weight(*other.field, index))) conflict = true;
                });
                if (conflict) return "Touching terrain tiles disagree on shared heights or surface weights";
            }
            return nullptr;
        }

        struct BrushLink {
            size_t tile;
            glm::ivec2 offset;
        };

        struct BrushGrid {
            struct Tile {
                std::vector<BrushLink> links;
                size_t group;
                bool active;
            };
            std::vector<Tile> grid;

            size_t Root(size_t i) {
                while (i != grid[i].group) {
                    grid[i].group = grid[grid[i].group].group;
                    i = grid[i].group;
                }
                return i;
            }

            BrushGrid(const std::vector<TerrainTileEdit>& tiles, glm::dvec2 center, float radius, float strength) {
                grid.reserve(tiles.size());
                for (size_t i = 0; i < tiles.size(); ++i) {
                    const auto& tile = tiles[i];
                    const auto local = center - glm::dvec2(tile.origin);
                    grid.push_back({{}, i, Valid(View(tile)) && HeightfieldGrid::ValidBrush(*tile.field, local, radius, strength)});
                    if (!grid[i].active) continue;
                    for (size_t j = 0; j < i; ++j) {
                        if (!grid[j].active) continue;
                        glm::ivec2 offset;
                        if (Classify(View(tiles[j]), View(tile), offset) != Contact::Shared) continue;
                        grid[j].links.push_back({i, offset});
                        grid[i].links.push_back({j, -offset});
                        const size_t first = Root(j);
                        grid[Root(i)].group = first;
                    }
                }
                for (size_t i = 0; i < grid.size(); ++i) grid[i].group = Root(i);
            }

            template<class Sample>
            void Visit(const std::vector<TerrainTileEdit>& tiles, glm::dvec2 center, float radius, Sample sample) const {
                for (size_t i = 0; i < tiles.size(); ++i) {
                    if (!grid[i].active) continue;
                    const auto& tile = tiles[i];
                    const auto& field = *tile.field;
                    const size_t stride = field.cells.x + 1;
                    HeightfieldGrid::VisitBrush(field, center - glm::dvec2(tile.origin), radius,
                        [&](size_t index, double distanceSquared) {
                            const glm::ivec2 point(index % stride, index / stride);
                            const bool boundary = point.x == 0 || point.y == 0 || point.x == field.cells.x || point.y == field.cells.y;
                            if (boundary) {
                                // Every tile containing this lattice point touches every other one there.
                                for (const auto& link : grid[i].links) {
                                    if (link.tile >= i) break;
                                    if (Contains(*tiles[link.tile].field, point - link.offset)) return;
                                }
                            }
                            sample(i, index, point, boundary, distanceSquared);
                        });
                }
            }

            template<class Set>
            void Broadcast(std::vector<TerrainTileEdit>& tiles, size_t i, glm::ivec2 point, Set set) const {
                for (const auto& link : grid[i].links) {
                    auto& other = tiles[link.tile];
                    const auto local = point - link.offset;
                    if (Contains(*other.field, local)) set(other, Index(*other.field, local));
                }
            }
        };
    }

    bool TerrainTilesStitch(TerrainTileView a, TerrainTileView b) {
        glm::ivec2 offset;
        return Valid(a) && Valid(b) && Classify(a, b, offset) == Contact::Shared;
    }

    const char* CheckTerrainTilePlacement(TerrainTileView proposed, const std::vector<TerrainTileView>& existing) {
        std::vector<EdgeSample> edges;
        return CollectEdges(proposed, existing, edges);
    }

    const char* StitchNewTerrainTile(TerrainTileEdit tile, const std::vector<TerrainTileView>& existing) {
        std::vector<EdgeSample> edges;
        if (const auto* error = CollectEdges(View(tile), existing, edges)) return error;
        if (edges.empty()) return nullptr;
        auto& field = *tile.field;
        // Use a compact smooth kernel: exact constraints on the seams, flat away from them.
        constexpr int reach = 8;
        struct Blend { double height = 0; double sum = 0; double envelope = 0; };
        std::vector<Blend> blends;
        const auto edgeAt = [&](glm::ivec2 point) -> const EdgeSample* {
            if (point.x != 0 && point.y != 0 && point.x != field.cells.x && point.y != field.cells.y) return nullptr;
            const auto& edge = edges[EdgeIndex(field.cells, point)];
            return edge.field ? &edge : nullptr;
        };
        const auto seed = [&](glm::ivec2 point) {
            const auto* edge = edgeAt(point);
            if (!edge) return;
            const float height = edge->field->heights[edge->index];
            const auto first = glm::max(glm::ivec2(0), point - reach + 1);
            const auto last = glm::min(field.cells, point + reach - 1);
            for (int y = first.y; y <= last.y; ++y) {
                for (int x = first.x; x <= last.x; ++x) {
                    const int dx = x - point.x;
                    const int dy = y - point.y;
                    const int squared = dx * dx + dy * dy;
                    if (squared >= reach * reach) continue;
                    const double t = 1.0 - std::sqrt(double(squared)) / reach;
                    const double kernel = t * t * (3.0 - 2.0 * t);
                    auto& blend = blends[Index(field, {x, y})];
                    blend.height += kernel * height;
                    blend.sum += kernel;
                    blend.envelope = std::max(blend.envelope, kernel);
                }
            }
        };
        if (std::any_of(edges.begin(), edges.end(), [](const EdgeSample& edge) {
                return edge.field && edge.field->heights[edge.index] != 0.0f;
            })) {
            blends.resize(field.heights.size());
            for (int x = 0; x <= field.cells.x; ++x) {
                seed({x, 0});
                seed({x, field.cells.y});
            }
            for (int y = 1; y < field.cells.y; ++y) {
                seed({0, y});
                seed({field.cells.x, y});
            }
        }
        for (int y = 0; y <= field.cells.y; ++y) {
            for (int x = 0; x <= field.cells.x; ++x) {
                const auto index = Index(field, {x, y});
                if (const auto* edge = edgeAt({x, y})) {
                    SetHeight(tile, index, edge->field->heights[edge->index]);
                    SetWeight(tile, index, Weight(*edge->field, edge->index));
                } else if (blends.empty()) {
                    SetHeight(tile, index, 0.0f);
                } else {
                    const auto& blend = blends[index];
                    SetHeight(tile, index, blend.sum ? static_cast<float>(blend.envelope * blend.height / blend.sum) : 0.0f);
                }
            }
        }
        return nullptr;
    }

    std::vector<TerrainTileNeighbor> TerrainTileNeighbors(TerrainTileView tile, const std::vector<TerrainTileView>& existing) {
        std::vector<TerrainTileNeighbor> neighbors;
        if (!Valid(tile)) return neighbors;
        for (const auto other : existing) {
            if (!Valid(other) || other.field == tile.field) continue;
            glm::ivec2 offset;
            if (Classify(tile, other, offset) == Contact::Shared) neighbors.push_back({other.field, offset});
        }
        return neighbors;
    }

    glm::dvec3 TerrainTileNormal(const Heightfield& field, const std::vector<TerrainTileNeighbor>& neighbors, int x, int y) {
        auto step = Step(field);
        const glm::ivec2 point(x, y);
        if (x == 0 || y == 0 || x == field.cells.x || y == field.cells.y) {
            // Equivalent steps may differ by rounding after reconstructing their sizes.
            for (const auto& neighbor : neighbors) {
                if (Contains(*neighbor.field, point - neighbor.offset)) step = glm::min(step, Step(*neighbor.field));
            }
        }
        const auto sample = [&](glm::ivec2 at, double& value) {
            if (Contains(field, at)) {
                value = field.heights[Index(field, at)];
                return true;
            }
            for (const auto& neighbor : neighbors) {
                const auto local = at - neighbor.offset;
                if (Contains(*neighbor.field, local)) {
                    value = neighbor.field->heights[Index(*neighbor.field, local)];
                    return true;
                }
            }
            return false;
        };
        const auto slope = [&](glm::ivec2 axis, double spacing) {
            const double center = field.heights[Index(field, point)];
            double low = center;
            double high = center;
            const bool hasLow = sample(point - axis, low);
            const bool hasHigh = sample(point + axis, high);
            const int span = int(hasLow) + int(hasHigh);
            return span ? (high - low) / (span * spacing) : 0.0;
        };
        return glm::normalize(glm::dvec3(-slope({1, 0}, step.x), -slope({0, 1}, step.y), 1.0));
    }

    void ApplyTerrainTileBrush(std::vector<TerrainTileEdit>& tiles, glm::dvec2 center, float radius, float strength,
                               TerrainBrush mode, double worldTarget) {
        if (mode == TerrainBrush::Flatten && !std::isfinite(worldTarget)) return;
        const BrushGrid grid(tiles, center, radius, strength);
        strength = std::min(strength, 4.0f);
        struct Average { double sum = 0; size_t count = 0; };
        std::vector<Average> averages;
        if (mode == TerrainBrush::Smooth) {
            averages.resize(tiles.size());
            grid.Visit(tiles, center, radius, [&](size_t i, size_t index, glm::ivec2, bool, double) {
                auto& average = averages[grid.grid[i].group];
                average.sum += tiles[i].field->heights[index];
                ++average.count;
            });
        }
        grid.Visit(tiles, center, radius, [&](size_t i, size_t index, glm::ivec2 point, bool boundary, double distanceSquared) {
            auto& tile = tiles[i];
            float target = 0;
            if (mode == TerrainBrush::Smooth) {
                const auto& average = averages[grid.grid[i].group];
                target = static_cast<float>(average.sum / average.count);
            } else if (mode == TerrainBrush::Flatten) {
                target = static_cast<float>(worldTarget - tile.origin.z);
                if (!std::isfinite(target)) return;
            }
            const float delta = strength * HeightfieldGrid::BrushFalloff(static_cast<float>(std::sqrt(distanceSquared)), radius);
            if (delta <= 0.0f) return;
            auto& heights = tile.field->heights;
            const float prior = heights[index];
            HeightfieldGrid::BrushSample(heights, index, mode, delta, target);
            const float value = heights[index];
            tile.changed |= !Same(prior, value);
            if (boundary) grid.Broadcast(tiles, i, point, [&](TerrainTileEdit& other, size_t at) { SetHeight(other, at, value); });
        });
    }

    void ApplyTerrainTilePaint(std::vector<TerrainTileEdit>& tiles, glm::dvec2 center, float radius, float strength,
                               TerrainPaint layer) {
        const BrushGrid grid(tiles, center, radius, strength);
        const glm::vec2 target(layer == TerrainPaint::Grass ? 1.0f : 0.0f, layer == TerrainPaint::Dirt ? 1.0f : 0.0f);
        const float amount = std::min(strength, 4.0f) * 0.45f;
        grid.Visit(tiles, center, radius, [&](size_t i, size_t index, glm::ivec2 point, bool boundary, double distanceSquared) {
            const float brush = HeightfieldGrid::BrushFalloff(static_cast<float>(std::sqrt(distanceSquared)), radius);
            const float weight = std::min(amount * brush, 1.0f);
            if (weight <= 0.0f) return;
            const auto value = glm::mix(Weight(*tiles[i].field, index), target, weight);
            SetWeight(tiles[i], index, value);
            if (boundary) grid.Broadcast(tiles, i, point, [&](TerrainTileEdit& other, size_t at) { SetWeight(other, at, value); });
        });
    }

    void CopySharedTerrainSamples(TerrainTileView source, TerrainTileEdit& destination) {
        const auto dest = View(destination);
        glm::ivec2 offset;
        if (!Valid(source) || !Valid(dest) || Classify(dest, source, offset) != Contact::Shared) return;
        VisitShared(*dest.field, *source.field, offset, [&](glm::ivec2 point, size_t index) {
            const auto at = Index(*dest.field, point);
            SetHeight(destination, at, source.field->heights[index]);
            SetWeight(destination, at, Weight(*source.field, index));
        });
    }
}

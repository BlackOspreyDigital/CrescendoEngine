#pragma once

#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace Crescendo {
    struct Heightfield {
        static constexpr int maxCells = 256;
        glm::dvec2 size{0.0};
        glm::ivec2 cells{0};
        // (cells.x + 1) by (cells.y + 1) samples, X first; heights are offsets from the origin.
        std::vector<float> heights;
        // Grass and Dirt weights, with Base taking the remainder. Empty means entirely Base.
        std::vector<glm::vec2> surfaceWeights;
        std::string grassTexture;
        std::string dirtTexture;
        float grassTileMeters = 2.5f;
        float dirtTileMeters = 2.0f;
        // World XY at which painted textures start; unset keeps the tile's own origin.
        std::optional<glm::dvec2> surfaceAnchor;
    };

    enum class TerrainBrush { Raise, Lower, Smooth, Flatten };
    enum class TerrainPaint { Base, Grass, Dirt };

    namespace HeightfieldGrid {
        inline bool ValidLayout(const Heightfield& field) {
            return field.cells.x > 0 && field.cells.y > 0 &&
                field.cells.x <= Heightfield::maxCells && field.cells.y <= Heightfield::maxCells &&
                field.heights.size() == static_cast<size_t>((field.cells.x + 1) * (field.cells.y + 1)) &&
                std::isfinite(field.size.x) && std::isfinite(field.size.y) &&
                field.size.x > 0.0 && field.size.y > 0.0;
        }

        // Positions used by the indexed render mesh and its collider.
        inline float Coordinate(double size, int cells, int gridIndex) {
            return static_cast<float>(size * (double(gridIndex) / cells));
        }

        inline void BuildIndices(glm::ivec2 cells, std::vector<uint32_t>& indices) {
            const int stride = cells.x + 1;
            indices.clear();
            indices.reserve(size_t(cells.x) * cells.y * 6);
            for (int y = 0; y < cells.y; ++y) {
                for (int x = 0; x < cells.x; ++x) {
                    const auto a = static_cast<uint32_t>(y * stride + x);
                    const auto b = a + 1;
                    const auto c = a + stride;
                    indices.insert(indices.end(), {a, b, c, b, c + 1, c});
                }
            }
        }

        template <typename Scalar>
        glm::vec<3, Scalar> Normal(const std::vector<float>& heights, glm::ivec2 cells,
                                   glm::vec<2, Scalar> step, int x, int y, Scalar minSpacing = Scalar(0)) {
            const int stride = cells.x + 1;
            const int left = std::max(0, x - 1), right = std::min(cells.x, x + 1);
            const int down = std::max(0, y - 1), up = std::min(cells.y, y + 1);
            const Scalar dx = (right - left) * step.x, dy = (up - down) * step.y;
            const Scalar sx = (Scalar(heights[y * stride + right]) - heights[y * stride + left]) /
                (dx > minSpacing ? dx : Scalar(1));
            const Scalar sy = (Scalar(heights[up * stride + x]) - heights[down * stride + x]) /
                (dy > minSpacing ? dy : Scalar(1));
            return glm::normalize(glm::vec<3, Scalar>(-sx, -sy, Scalar(1)));
        }

        inline float BrushFalloff(float distance, float radius) {
            return 0.5f + 0.5f * ::cos((distance / radius) * 3.14159265f);
        }

        inline bool BrushSample(std::vector<float>& heights, size_t index, TerrainBrush mode, float delta,
                                float target, float floor = -std::numeric_limits<float>::max(),
                                float ceiling = std::numeric_limits<float>::max()) {
            float& height = heights[index];
            const float prior = height;
            switch (mode) {
                case TerrainBrush::Raise: height = std::clamp(height + delta, floor, ceiling); break;
                case TerrainBrush::Lower: height = std::clamp(height - delta, floor, ceiling); break;
                case TerrainBrush::Smooth: height = glm::mix(height, target, std::clamp(delta * 0.35f, 0.0f, 1.0f)); break;
                case TerrainBrush::Flatten: height = glm::mix(height, target, std::clamp(delta * 0.45f, 0.0f, 1.0f)); break;
            }
            return height != prior;
        }

        inline bool ValidBrush(const Heightfield& field, glm::dvec2 center, float radius, float strength) {
            return ValidLayout(field) && std::isfinite(center.x) && std::isfinite(center.y) &&
                std::isfinite(radius) && radius > 0 && std::isfinite(strength) && strength > 0;
        }

        template<typename Sample>
        void VisitBrush(const Heightfield& field, glm::dvec2 centerLocal, float radius, Sample sample) {
            const auto bounds = [&](glm::dvec2 point, bool end) {
                const auto grid = point / field.size * glm::dvec2(field.cells);
                return glm::ivec2(glm::clamp(end ? glm::ceil(grid) : glm::floor(grid), glm::dvec2(0), glm::dvec2(field.cells)));
            };
            const auto first = bounds(centerLocal - double(radius), false);
            const auto last = bounds(centerLocal + double(radius), true);
            const int stride = field.cells.x + 1;
            const double radiusSquared = double(radius) * radius;
            for (int y = first.y; y <= last.y; ++y) {
                const double dy = HeightfieldGrid::Coordinate(field.size.y, field.cells.y, y) - centerLocal.y;
                const double dySquared = dy * dy;
                if (dySquared > radiusSquared) continue;
                for (int x = first.x; x <= last.x; ++x) {
                    const double dx = HeightfieldGrid::Coordinate(field.size.x, field.cells.x, x) - centerLocal.x;
                    const double distanceSquared = dx * dx + dySquared;
                    if (distanceSquared <= radiusSquared) sample(y * stride + x, distanceSquared);
                }
            }
        }
    }

    inline bool ApplyTerrainBrush(Heightfield& field, glm::dvec2 centerLocal, float radius, float strength,
                                  TerrainBrush mode, float targetLocalHeight) {
        if (!HeightfieldGrid::ValidBrush(field, centerLocal, radius, strength) ||
            (mode == TerrainBrush::Flatten && !std::isfinite(targetLocalHeight))) return false;
        strength = std::min(strength, 4.0f);
        if (mode == TerrainBrush::Smooth) {
            double total = 0.0;
            int count = 0;
            HeightfieldGrid::VisitBrush(field, centerLocal, radius, [&](size_t index, double) {
                total += field.heights[index];
                ++count;
            });
            if (!count) return false;
            targetLocalHeight = static_cast<float>(total / count);
        }
        bool changed = false;
        HeightfieldGrid::VisitBrush(field, centerLocal, radius, [&](size_t index, double distanceSquared) {
            const float delta = strength * HeightfieldGrid::BrushFalloff(static_cast<float>(std::sqrt(distanceSquared)), radius);
            changed |= HeightfieldGrid::BrushSample(field.heights, index, mode, delta, targetLocalHeight);
        });
        return changed;
    }

    inline bool ApplyTerrainPaint(Heightfield& field, glm::dvec2 centerLocal, float radius, float strength,
                                  TerrainPaint layer) {
        if (!HeightfieldGrid::ValidBrush(field, centerLocal, radius, strength) ||
            (field.surfaceWeights.empty() ? layer == TerrainPaint::Base : field.surfaceWeights.size() != field.heights.size()))
            return false;
        const glm::vec2 target(layer == TerrainPaint::Grass ? 1.0f : 0.0f, layer == TerrainPaint::Dirt ? 1.0f : 0.0f);
        bool changed = false;
        HeightfieldGrid::VisitBrush(field, centerLocal, radius, [&](size_t index, double distanceSquared) {
            const float brush = HeightfieldGrid::BrushFalloff(static_cast<float>(std::sqrt(distanceSquared)), radius);
            const float weight = std::min(std::min(strength, 4.0f) * 0.45f * brush, 1.0f);
            if (weight <= 0.0f) return;
            if (field.surfaceWeights.empty()) field.surfaceWeights.resize(field.heights.size(), glm::vec2(0.0f));
            auto& current = field.surfaceWeights[index];
            const auto next = glm::mix(current, target, weight);
            if (next == current) return;
            current = next;
            changed = true;
        });
        return changed;
    }
}

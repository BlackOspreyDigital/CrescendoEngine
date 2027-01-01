#include "PlanetMeshExtractor.hpp"
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <tuple>
#include <vector>

namespace Crescendo::Voxel {
    namespace {
        using GridPosition = std::function<glm::dvec3(int, int, int)>;

        struct GridCorner {
            glm::dvec3 position{0.0};
            float density = 0.0f;
            glm::vec3 gradient{0.0f};
        };

        struct SurfaceVertex {
            glm::vec3 position{0.0f};
            glm::vec3 gradient{0.0f};
            glm::vec2 uv{0.0f};
        };

        glm::vec2 SphericalUV(const glm::vec3& position) {
            const float length = glm::length(position);
            if (!std::isfinite(length) || length <= 1e-6f) return {0.0f, 0.0f};
            const glm::vec3 direction = position / length;
            const float u = std::atan2(direction.z, direction.x) / (2.0f * glm::pi<float>()) + 0.5f;
            const float v = std::asin(std::clamp(direction.y, -1.0f, 1.0f)) / glm::pi<float>() + 0.5f;
            return {std::clamp(u, 0.0f, 1.0f), std::clamp(v, 0.0f, 1.0f)};
        }

        Vertex MakeVertex(const SurfaceVertex& source, const glm::vec3& normal) {
            Vertex vertex{};
            vertex.pos = source.position;
            vertex.color = glm::vec3(1.0f);
            vertex.normal = normal;
            vertex.texCoord = source.uv;
            vertex.alpha = 1.0f;
            vertex.windWeight = 0.0f;
            return vertex;
        }

        int ClampCells(int cells) {
            return std::clamp(cells, 1, 32);
        }

        glm::vec3 LodDebugColor(int level) {
            switch (level & 3) {
                case 0: return glm::vec3(0.20f, 0.42f, 0.85f);
                case 1: return glm::vec3(0.24f, 0.72f, 0.32f);
                case 2: return glm::vec3(0.92f, 0.72f, 0.18f);
                default: return glm::vec3(0.88f, 0.28f, 0.22f);
            }
        }

        using PositionKey = std::tuple<long long, long long, long long>;
        PositionKey QuantizedPosition(const glm::vec3& position, double scale) {
            return {
                static_cast<long long>(std::llround(static_cast<double>(position.x) * scale)),
                static_cast<long long>(std::llround(static_cast<double>(position.y) * scale)),
                static_cast<long long>(std::llround(static_cast<double>(position.z) * scale))
            };
        }

        void AddBoundarySkirts(ChunkMesh& mesh, double inset) {
            if (!mesh.hasGeometry || mesh.vertices.empty() || mesh.indices.empty() || inset <= 0.0) return;
            // Chunk extraction emits triangle-soup vertices; weld by quantized
            // position so shared mesh edges and open chunk-boundary edges can be
            // identified reliably.
            std::map<PositionKey, uint32_t> welded;
            std::vector<uint32_t> canonical(mesh.vertices.size(), 0);
            std::vector<uint32_t> representatives;
            representatives.reserve(mesh.vertices.size());
            for (uint32_t i = 0; i < mesh.vertices.size(); ++i) {
                const PositionKey key = QuantizedPosition(mesh.vertices[i].pos, 1000.0);
                const auto [it, inserted] = welded.emplace(key, static_cast<uint32_t>(representatives.size()));
                if (inserted) representatives.push_back(i);
                canonical[i] = it->second;
            }
            std::map<std::pair<uint32_t, uint32_t>, uint32_t> edgeCounts;
            const auto edgeKey = [](uint32_t a, uint32_t b) {
                return a < b ? std::make_pair(a, b) : std::make_pair(b, a);
            };
            (void)edgeKey;
            for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
                const uint32_t a = canonical[mesh.indices[i]];
                const uint32_t b = canonical[mesh.indices[i + 1]];
                const uint32_t c = canonical[mesh.indices[i + 2]];
                if (a == b || b == c || a == c) continue;
                ++edgeCounts[edgeKey(a, b)];
                ++edgeCounts[edgeKey(b, c)];
                ++edgeCounts[edgeKey(c, a)];
            }
            const auto radialInset = [&](const glm::vec3& position) {
                const float length = glm::length(position);
                if (!std::isfinite(length) || length <= 1e-6f) return glm::vec3(0.0f);
                return position - (position / length) * static_cast<float>(inset);
            };
            const auto pushVertex = [&](const Vertex& source, const glm::vec3& position,
                                        const glm::vec3& normal) {
                Vertex vertex = source;
                vertex.pos = position;
                vertex.normal = normal;
                return vertex;
            };
            for (const auto& [edge, count] : edgeCounts) {
                if (count != 1) continue;
                const uint32_t aIndex = representatives[edge.first];
                const uint32_t bIndex = representatives[edge.second];
                const Vertex& sourceA = mesh.vertices[aIndex];
                const Vertex& sourceB = mesh.vertices[bIndex];
                const glm::vec3 a = sourceA.pos;
                const glm::vec3 b = sourceB.pos;
                const glm::vec3 aInset = radialInset(a);
                const glm::vec3 bInset = radialInset(b);
                glm::vec3 face = glm::cross(b - a, aInset - a);
                if (glm::length(face) <= 1e-12f) face = glm::cross(b - a, bInset - b);
                if (glm::length(face) <= 1e-12f) continue;
                const glm::vec3 midpoint = (a + b) * 0.5f;
                if (glm::dot(face, midpoint) < 0.0f) face = -face;
                const glm::vec3 normal = glm::normalize(face);
                const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
                mesh.vertices.push_back(pushVertex(sourceA, a, normal));
                mesh.vertices.push_back(pushVertex(sourceB, b, normal));
                mesh.vertices.push_back(pushVertex(sourceB, bInset, normal));
                mesh.vertices.push_back(pushVertex(sourceA, aInset, normal));
                mesh.indices.push_back(base);
                mesh.indices.push_back(base + 1);
                mesh.indices.push_back(base + 2);
                mesh.indices.push_back(base);
                mesh.indices.push_back(base + 2);
                mesh.indices.push_back(base + 3);
            }
        }

        using TransitionSamples = std::array<std::vector<GridCorner>, 4>;

        ChunkMesh ExtractCells(int resolution, const GridPosition& positionAt,
                               const std::vector<float>& densities,
                               const std::vector<glm::vec3>& gradients,
                               ChunkMesh mesh, const TransitionSamples* transitions = nullptr) {
            const int dim = resolution + 1;
            const auto index = [dim](int x, int y, int z) -> size_t {
                return static_cast<size_t>(x) + static_cast<size_t>(dim) *
                    (static_cast<size_t>(y) + static_cast<size_t>(dim) * static_cast<size_t>(z));
            };
            const int cornerOffsets[8][3] = {
                {0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0},
                {0, 0, 1}, {1, 0, 1}, {0, 1, 1}, {1, 1, 1}
            };
            const int tetIndices[6][4] = {
                {0, 1, 3, 7}, {0, 3, 2, 7}, {0, 2, 6, 7},
                {0, 6, 4, 7}, {0, 4, 5, 7}, {0, 5, 1, 7}
            };

            const float areaEpsilon = 1e-12f;
            uint32_t skippedDegenerate = 0;
            uint32_t normalFallbacks = 0;

            const auto appendTriangle = [&](SurfaceVertex a, SurfaceVertex b, SurfaceVertex c,
                                            const glm::vec3& away) {
                glm::vec3 face = glm::cross(b.position - a.position, c.position - a.position);
                float area = glm::length(face);
                if (!std::isfinite(area) || !(area > areaEpsilon)) {
                    ++skippedDegenerate;
                    return;
                }
                if (glm::dot(face, away) < 0.0f) {
                    std::swap(b, c);
                    face = -face;
                }
                const glm::vec3 faceNormal = face / area;
                const auto normalFor = [&](const SurfaceVertex& vertex) {
                    const float length = glm::length(vertex.gradient);
                    if (std::isfinite(length) && length > 1e-8f) {
                        const glm::vec3 normal = vertex.gradient / length;
                        if (std::isfinite(normal.x) && std::isfinite(normal.y) && std::isfinite(normal.z))
                            return normal;
                    }
                    ++normalFallbacks;
                    return faceNormal;
                };
                const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
                mesh.vertices.push_back(MakeVertex(a, normalFor(a)));
                mesh.vertices.push_back(MakeVertex(b, normalFor(b)));
                mesh.vertices.push_back(MakeVertex(c, normalFor(c)));
                mesh.indices.push_back(base);
                mesh.indices.push_back(base + 1);
                mesh.indices.push_back(base + 2);
            };

            const auto emitTet = [&](const GridCorner* const (&corners)[4]) {
                int inside[4] = {0, 0, 0, 0};
                int outside[4] = {0, 0, 0, 0};
                int insideCount = 0;
                int outsideCount = 0;
                for (int i = 0; i < 4; ++i) {
                    if (corners[i]->density < 0.0f) inside[insideCount++] = i;
                    else outside[outsideCount++] = i;
                }
                if (insideCount == 0 || outsideCount == 0) return;

                glm::vec3 insideAverage(0.0f);
                glm::vec3 outsideAverage(0.0f);
                for (int i = 0; i < insideCount; ++i)
                    insideAverage += glm::vec3(corners[inside[i]]->position);
                for (int i = 0; i < outsideCount; ++i)
                    outsideAverage += glm::vec3(corners[outside[i]]->position);
                insideAverage /= static_cast<float>(insideCount);
                outsideAverage /= static_cast<float>(outsideCount);
                const glm::vec3 away = outsideAverage - insideAverage;

                const auto crossing = [&](int a, int b) {
                    const GridCorner& ca = *corners[a];
                    const GridCorner& cb = *corners[b];
                    const double denominator = static_cast<double>(ca.density) -
                        static_cast<double>(cb.density);
                    const double t = std::abs(denominator) > 1e-12
                        ? std::clamp(static_cast<double>(ca.density) / denominator, 0.0, 1.0)
                        : 0.5;
                    SurfaceVertex vertex;
                    const glm::dvec3 position = ca.position + (cb.position - ca.position) * t;
                    vertex.position = glm::vec3(position);
                    vertex.gradient = ca.gradient + (cb.gradient - ca.gradient) * static_cast<float>(t);
                    vertex.uv = SphericalUV(vertex.position);
                    return vertex;
                };

                if (insideCount == 1) {
                    const int i0 = inside[0];
                    appendTriangle(crossing(i0, outside[0]), crossing(i0, outside[1]),
                        crossing(i0, outside[2]), away);
                } else if (insideCount == 3) {
                    const int o0 = outside[0];
                    appendTriangle(crossing(o0, inside[0]), crossing(o0, inside[1]),
                        crossing(o0, inside[2]), away);
                } else {
                    const SurfaceVertex a = crossing(inside[0], outside[0]);
                    const SurfaceVertex b = crossing(inside[0], outside[1]);
                    const SurfaceVertex c = crossing(inside[1], outside[1]);
                    const SurfaceVertex d = crossing(inside[1], outside[0]);
                    appendTriangle(a, b, c, away);
                    appendTriangle(a, c, d, away);
                }
            };

            for (int z = 0; z < resolution; ++z) {
                for (int y = 0; y < resolution; ++y) {
                    for (int x = 0; x < resolution; ++x) {
                        GridCorner cube[8];
                        for (int corner = 0; corner < 8; ++corner) {
                            const int ix = x + cornerOffsets[corner][0];
                            const int iy = y + cornerOffsets[corner][1];
                            const int iz = z + cornerOffsets[corner][2];
                            const auto at = index(ix, iy, iz);
                            cube[corner] = {positionAt(ix, iy, iz), densities[at], gradients[at]};
                        }
                        unsigned split = 0;
                        if (transitions) {
                            const bool edges[] = {x == 0, x == resolution - 1, y == 0, y == resolution - 1};
                            for (int side = 0; side < 4; ++side) {
                                if (edges[side] && !(*transitions)[side].empty()) split |= 1u << side;
                            }
                        }
                        if (split == 0) {
                            for (const auto& tet : tetIndices)
                                emitTet({&cube[tet[0]], &cube[tet[1]], &cube[tet[2]], &cube[tet[3]]});
                            continue;
                        }

                        // Split the angular triangles only along the fine-facing edges.
                        // Extrude each angular triangle radially and tetrahedralize its
                        // prism in a common vertex order. This keeps the same diagonal
                        // on every shared radial quad, including the two fine half-quads.
                        const GridCorner* low[8] = {&cube[0], &cube[1], &cube[2], &cube[3]};
                        const GridCorner* high[8] = {&cube[4], &cube[5], &cube[6], &cube[7]};
                        for (int side = 0; side < 4; ++side) {
                            if ((split & (1u << side)) == 0) continue;
                            const auto& samples = (*transitions)[side];
                            const int offset = z * resolution + (side < 2 ? y : x);
                            low[4 + side] = &samples[offset];
                            high[4 + side] = &samples[offset + resolution];
                        }
                        const auto prism = [&](int a, int b, int c) {
                            constexpr int order[] = {0, 3, 4, 7, 1, 5, 2, 6};
                            if (order[a] > order[b]) std::swap(a, b);
                            if (order[b] > order[c]) std::swap(b, c);
                            if (order[a] > order[b]) std::swap(a, b);
                            emitTet({low[a], low[b], low[c], high[c]});
                            emitTet({low[a], low[b], high[b], high[c]});
                            emitTet({low[a], high[a], high[b], high[c]});
                        };
                        const auto angularTriangle = [&](int middle, int ab, int bc) {
                            if (low[ab]) {
                                if (low[bc]) {
                                    prism(0, ab, bc);
                                    prism(ab, middle, bc);
                                    prism(0, bc, 3);
                                } else {
                                    prism(0, ab, 3);
                                    prism(ab, middle, 3);
                                }
                            } else if (low[bc]) {
                                prism(0, middle, bc);
                                prism(0, bc, 3);
                            } else {
                                prism(0, middle, 3);
                            }
                        };
                        angularTriangle(1, 6, 5); // bottom, right
                        angularTriangle(2, 4, 7); // left, top
                    }
                }
            }

            mesh.triangleCount = static_cast<uint32_t>(mesh.vertices.size() / 3);
            mesh.skippedDegenerateTriangles += skippedDegenerate;
            mesh.normalFallbacks += normalFallbacks;
            mesh.nonFiniteNormals = 0;
            mesh.hasGeometry = !mesh.vertices.empty() && !mesh.indices.empty();
            return mesh;
        }
    }

    ChunkMesh PlanetMeshExtractor::GeneratePlanetPreview(const VoxelSettings& settings, int resolution) {
        const PlanetDensityField field(settings);
        const double radius = std::max(0.001, static_cast<double>(settings.radius));
        const double maxDisplacement = std::abs(static_cast<double>(settings.amplitude)) +
            std::max(0.0, static_cast<double>(settings.caveAmplitude));
        const double extent = radius + maxDisplacement + std::max(1.0, radius * 0.01);
        return ExtractVolume(field, {-extent, -extent, -extent}, {extent, extent, extent}, resolution);
    }

    ChunkMesh PlanetMeshExtractor::ExtractVolume(const PlanetDensityField& field,
                                                  glm::dvec3 minCorner, glm::dvec3 maxCorner,
                                                  int resolution) {
        ChunkMesh mesh;
        mesh.generatorVersion = PlanetGeneratorVersion;
        mesh.seed = field.Definition().seed;
        const int gridResolution = std::clamp(resolution, 8, 128);
        mesh.gridResolution = gridResolution;
        mesh.evaluatedCells = static_cast<uint32_t>(gridResolution) *
            static_cast<uint32_t>(gridResolution) * static_cast<uint32_t>(gridResolution);

        const int dim = gridResolution + 1;
        const glm::dvec3 extent = maxCorner - minCorner;
        if (extent.x <= 0.0 || extent.y <= 0.0 || extent.z <= 0.0 ||
            !std::isfinite(extent.x) || !std::isfinite(extent.y) || !std::isfinite(extent.z)) {
            return mesh;
        }
        const glm::dvec3 step = extent / static_cast<double>(gridResolution);
        const GridPosition positionAt = [minCorner, step](int x, int y, int z) {
            return minCorner + glm::dvec3(static_cast<double>(x) * step.x,
                static_cast<double>(y) * step.y, static_cast<double>(z) * step.z);
        };
        const auto index = [dim](int x, int y, int z) -> size_t {
            return static_cast<size_t>(x) + static_cast<size_t>(dim) *
                (static_cast<size_t>(y) + static_cast<size_t>(dim) * static_cast<size_t>(z));
        };

        const size_t sampleCount = static_cast<size_t>(dim) * static_cast<size_t>(dim) *
            static_cast<size_t>(dim);
        std::vector<float> densities(sampleCount, 0.0f);
        for (int z = 0; z < dim; ++z) {
            for (int y = 0; y < dim; ++y) {
                for (int x = 0; x < dim; ++x) {
                    const float density = field.Evaluate(positionAt(x, y, z));
                    if (!std::isfinite(density)) {
                        mesh.nonFiniteNormals = 1;
                        return mesh;
                    }
                    densities[index(x, y, z)] = density;
                }
            }
        }

        std::vector<glm::vec3> gradients(sampleCount, glm::vec3(0.0f));
        const auto sampleDensity = [&](int x, int y, int z) -> double {
            x = std::clamp(x, 0, gridResolution);
            y = std::clamp(y, 0, gridResolution);
            z = std::clamp(z, 0, gridResolution);
            return static_cast<double>(densities[index(x, y, z)]);
        };
        for (int z = 0; z < dim; ++z) {
            for (int y = 0; y < dim; ++y) {
                for (int x = 0; x < dim; ++x) {
                    const auto slope = [&](int axis) -> double {
                        const int coordinate = axis == 0 ? x : (axis == 1 ? y : z);
                        const double h = axis == 0 ? step.x : (axis == 1 ? step.y : step.z);
                        if (coordinate == 0) {
                            const int ax = axis == 0 ? 1 : x;
                            const int ay = axis == 1 ? 1 : y;
                            const int az = axis == 2 ? 1 : z;
                            return (sampleDensity(ax, ay, az) - sampleDensity(x, y, z)) / h;
                        }
                        if (coordinate == gridResolution) {
                            const int ax = axis == 0 ? x - 1 : x;
                            const int ay = axis == 1 ? y - 1 : y;
                            const int az = axis == 2 ? z - 1 : z;
                            return (sampleDensity(x, y, z) - sampleDensity(ax, ay, az)) / h;
                        }
                        const int bx = axis == 0 ? x + 1 : x;
                        const int by = axis == 1 ? y + 1 : y;
                        const int bz = axis == 2 ? z + 1 : z;
                        const int cx = axis == 0 ? x - 1 : x;
                        const int cy = axis == 1 ? y - 1 : y;
                        const int cz = axis == 2 ? z - 1 : z;
                        return (sampleDensity(bx, by, bz) - sampleDensity(cx, cy, cz)) / (2.0 * h);
                    };
                    gradients[index(x, y, z)] = glm::vec3(
                        static_cast<float>(slope(0)),
                        static_cast<float>(slope(1)),
                        static_cast<float>(slope(2)));
                }
            }
        }
        return ExtractCells(gridResolution, positionAt, densities, gradients, std::move(mesh));
    }

    ChunkMesh PlanetMeshExtractor::ExtractChunk(const PlanetDensityField& field,
                                                 const PlanetChunkHierarchy& hierarchy,
                                                 const PlanetChunkKey& key, int cellsPerChunk,
                                                 uint8_t transitionMask) {
        ChunkMesh mesh;
        mesh.generatorVersion = PlanetGeneratorVersion;
        mesh.seed = field.Definition().seed;
        const int cells = ClampCells(cellsPerChunk);
        mesh.gridResolution = cells;
        mesh.evaluatedCells = static_cast<uint32_t>(cells) * static_cast<uint32_t>(cells) *
            static_cast<uint32_t>(cells);
        if (!hierarchy.IsValid(key)) return mesh;

        // Marching tetrahedra splits each radial face from low tangent/low radius
        // to high tangent/high radius. Orient both tangents toward increasing
        // cube coordinates so neighbors agree even when their face axes reverse.
        const glm::dvec3 high = hierarchy.FaceToDirection(key.face, 1.0, 1.0);
        const glm::dvec3 increasing(1.0);
        const bool flipU = glm::dot(high - hierarchy.FaceToDirection(key.face, -1.0, 1.0), increasing) < 0.0;
        const bool flipV = glm::dot(high - hierarchy.FaceToDirection(key.face, 1.0, -1.0), increasing) < 0.0;

        const int dim = cells + 1;
        const auto positionAt = [&hierarchy, &key, cells, flipU, flipV](double x, double y, int z) {
            return hierarchy.SampleLocal(key, static_cast<double>(flipU ? cells - x : x) / cells,
                static_cast<double>(flipV ? cells - y : y) / cells, static_cast<double>(z) / cells);
        };
        const auto index = [dim](int x, int y, int z) -> size_t {
            return static_cast<size_t>(x) + static_cast<size_t>(dim) *
                (static_cast<size_t>(y) + static_cast<size_t>(dim) * static_cast<size_t>(z));
        };
        const size_t sampleCount = static_cast<size_t>(dim) * static_cast<size_t>(dim) *
            static_cast<size_t>(dim);
        std::vector<float> densities(sampleCount, 0.0f);
        std::vector<glm::vec3> gradients(sampleCount, glm::vec3(0.0f));
        const double epsilon = std::max(1e-3, static_cast<double>(field.Definition().radius) * 1e-5);

        const auto sample = [&](double x, double y, int z) {
            GridCorner corner;
            corner.position = positionAt(x, y, z);
            corner.density = field.Evaluate(corner.position);
            if (!std::isfinite(corner.density)) {
                mesh.nonFiniteNormals = 1;
                return corner;
            }
            const auto& p = corner.position;
            const double dx = (field.Evaluate(p + glm::dvec3(epsilon, 0.0, 0.0)) -
                field.Evaluate(p - glm::dvec3(epsilon, 0.0, 0.0))) / (2.0 * epsilon);
            const double dy = (field.Evaluate(p + glm::dvec3(0.0, epsilon, 0.0)) -
                field.Evaluate(p - glm::dvec3(0.0, epsilon, 0.0))) / (2.0 * epsilon);
            const double dz = (field.Evaluate(p + glm::dvec3(0.0, 0.0, epsilon)) -
                field.Evaluate(p - glm::dvec3(0.0, 0.0, epsilon))) / (2.0 * epsilon);
            corner.gradient = glm::vec3(static_cast<float>(dx), static_cast<float>(dy), static_cast<float>(dz));
            return corner;
        };
        for (int z = 0; z < dim; ++z) {
            for (int y = 0; y < dim; ++y) {
                for (int x = 0; x < dim; ++x) {
                    const auto corner = sample(x, y, z);
                    const size_t at = index(x, y, z);
                    densities[at] = corner.density;
                    gradients[at] = corner.gradient;
                }
            }
        }
        TransitionSamples transitions;
        for (int side = 0; side < 4; ++side) {
            const int logicalSide = side ^ (side < 2 ? flipU : flipV);
            if ((transitionMask & (1u << logicalSide)) == 0) continue;
            auto& edge = transitions[side];
            edge.reserve(dim * cells);
            const double fixed = (side & 1) ? cells : 0;
            for (int z = 0; z < dim; ++z) {
                for (int i = 0; i < cells; ++i) {
                    const double along = i + 0.5;
                    edge.push_back(side < 2 ? sample(fixed, along, z) : sample(along, fixed, z));
                }
            }
        }
        if (mesh.nonFiniteNormals != 0) return mesh;
        return ExtractCells(cells, positionAt, densities, gradients, std::move(mesh),
            transitionMask ? &transitions : nullptr);
    }

    ChunkMesh PlanetMeshExtractor::GenerateHierarchyPreview(
        const VoxelSettings& settings,
        const PlanetChunkSelectionSettings& selection,
        const PlanetChunkHierarchySettings& hierarchySettings,
        int cellsPerChunk,
        bool debugLodColors,
        bool addBoundarySkirts) {
        ChunkMesh result;
        result.generatorVersion = PlanetGeneratorVersion;
        result.seed = settings.seed;
        const int cells = ClampCells(cellsPerChunk);
        result.gridResolution = cells;
        const PlanetChunkHierarchy hierarchy(settings, hierarchySettings);
        const PlanetDensityField field(settings);
        const std::vector<PlanetChunkKey> chunks = hierarchy.Select(selection);
        result.chunkCount = static_cast<uint32_t>(chunks.size());
        result.evaluatedCells = 0;
        for (const PlanetChunkKey& key : chunks) {
            ChunkMesh chunk = ExtractChunk(field, hierarchy, key, cells);
            result.evaluatedCells += chunk.evaluatedCells;
            result.skippedDegenerateTriangles += chunk.skippedDegenerateTriangles;
            result.normalFallbacks += chunk.normalFallbacks;
            result.nonFiniteNormals += chunk.nonFiniteNormals;
            if (!chunk.hasGeometry) continue;
            const uint32_t offset = static_cast<uint32_t>(result.vertices.size());
            result.vertices.insert(result.vertices.end(), chunk.vertices.begin(), chunk.vertices.end());
            if (debugLodColors) {
                const glm::vec3 color = LodDebugColor(key.level);
                for (size_t i = offset; i < result.vertices.size(); ++i)
                    result.vertices[i].color = color;
            }
            for (uint32_t index : chunk.indices) result.indices.push_back(offset + index);
        }
        if (addBoundarySkirts) {
            result.hasGeometry = !result.vertices.empty() && !result.indices.empty();
            const double inset = std::max(1.0, static_cast<double>(settings.radius) * 0.005);
            AddBoundarySkirts(result, inset);
        }
        result.triangleCount = static_cast<uint32_t>(result.indices.size() / 3);
        result.hasGeometry = !result.vertices.empty() && !result.indices.empty();
        return result;
    }
}

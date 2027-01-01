#include <crescendo/PlanetChunk.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <tuple>

namespace Crescendo {
    namespace {
        struct FaceBasis {
            glm::dvec3 normal;
            glm::dvec3 u;
            glm::dvec3 v;
        };

        FaceBasis BasisFor(PlanetCubeFace face) {
            switch (face) {
                case PlanetCubeFace::PositiveX: return {{1, 0, 0}, {0, 0, -1}, {0, -1, 0}};
                case PlanetCubeFace::NegativeX: return {{-1, 0, 0}, {0, 0, 1}, {0, -1, 0}};
                case PlanetCubeFace::PositiveY: return {{0, 1, 0}, {1, 0, 0}, {0, 0, 1}};
                case PlanetCubeFace::NegativeY: return {{0, -1, 0}, {1, 0, 0}, {0, 0, -1}};
                case PlanetCubeFace::PositiveZ: return {{0, 0, 1}, {1, 0, 0}, {0, -1, 0}};
                case PlanetCubeFace::NegativeZ: return {{0, 0, -1}, {-1, 0, 0}, {0, -1, 0}};
            }
            return {{1, 0, 0}, {0, 0, -1}, {0, -1, 0}};
        }

        glm::dvec3 FaceToCube(PlanetCubeFace face, double s, double t) {
            const FaceBasis basis = BasisFor(face);
            return basis.normal + basis.u * s + basis.v * t;
        }

        double Clamp(double value, double low, double high) {
            return std::max(low, std::min(high, value));
        }

        bool AncestorOf(const PlanetChunkKey& ancestor, const PlanetChunkKey& key) {
            if (ancestor.planetId != key.planetId || ancestor.face != key.face ||
                ancestor.radialBand != key.radialBand || ancestor.level > key.level) {
                return false;
            }
            const int shift = key.level - ancestor.level;
            return ancestor.x == (key.x >> shift) && ancestor.y == (key.y >> shift);
        }

        uint64_t Mix(uint64_t hash, uint64_t value) {
            hash ^= value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
            return hash;
        }
    }

    uint64_t PlanetChunkKey::Hash() const {
        uint64_t hash = 1469598103934665603ull;
        hash = Mix(hash, planetId);
        hash = Mix(hash, static_cast<uint64_t>(face));
        hash = Mix(hash, static_cast<uint64_t>(level));
        hash = Mix(hash, static_cast<uint64_t>(x));
        hash = Mix(hash, static_cast<uint64_t>(y));
        hash = Mix(hash, static_cast<uint64_t>(radialBand));
        return hash;
    }

    PlanetChunkHierarchy::PlanetChunkHierarchy(const PlanetDefinition& definition,
                                               const PlanetChunkHierarchySettings& settings) {
        definition_ = definition;
        settings_ = settings;
        settings_.cellsPerChunk = std::max(1, settings_.cellsPerChunk);
        settings_.maxLevel = std::clamp(settings_.maxLevel, 0, 20);
        settings_.radialBandCount = std::max(1, settings_.radialBandCount);
        const double radius = std::max(0.001, static_cast<double>(definition_.radius));
        const double amplitude = std::max(0.0, static_cast<double>(definition_.amplitude));
        const double cave = std::max(0.0, static_cast<double>(definition_.caveAmplitude));
        shellInner_ = std::max(0.0, radius - amplitude - cave);
        shellOuter_ = radius + amplitude + std::max(0.0, std::max(1.0, radius * 0.001));
    }

    glm::dvec3 PlanetChunkHierarchy::FaceToDirection(PlanetCubeFace face, double s, double t) {
        return glm::normalize(FaceToCube(face, s, t));
    }

    glm::dvec3 PlanetChunkHierarchy::FaceToDirectionUV(PlanetCubeFace face, double u, double v) {
        return FaceToDirection(face, u * 2.0 - 1.0, v * 2.0 - 1.0);
    }

    bool PlanetChunkHierarchy::DirectionToFaceUV(glm::dvec3 direction, PlanetCubeFace& face,
                                                 double& u, double& v) {
        const double length = glm::length(direction);
        if (!std::isfinite(length) || length <= 1e-12) return false;
        const glm::dvec3 normalized = direction / length;
        double bestDot = -std::numeric_limits<double>::infinity();
        PlanetCubeFace bestFace = PlanetCubeFace::PositiveX;
        for (int candidate = 0; candidate < PlanetCubeFaceCount; ++candidate) {
            const auto candidateFace = static_cast<PlanetCubeFace>(candidate);
            const double dot = glm::dot(normalized, BasisFor(candidateFace).normal);
            if (dot > bestDot + 1e-12) {
                bestDot = dot;
                bestFace = candidateFace;
            }
        }
        if (bestDot <= 1e-12) return false;
        const FaceBasis basis = BasisFor(bestFace);
        const double s = glm::dot(normalized, basis.u) / bestDot;
        const double t = glm::dot(normalized, basis.v) / bestDot;
        face = bestFace;
        u = (Clamp(s, -1.0, 1.0) + 1.0) * 0.5;
        v = (Clamp(t, -1.0, 1.0) + 1.0) * 0.5;
        return true;
    }

    glm::dvec3 PlanetChunkHierarchy::FaceToLocal(PlanetCubeFace face, double s, double t,
                                                  double radius) {
        return FaceToDirection(face, s, t) * radius;
    }

    PlanetChunkKey PlanetChunkHierarchy::RootKey(PlanetCubeFace face, int radialBand) const {
        return MakeKey(face, 0, 0, 0, radialBand);
    }

    PlanetChunkKey PlanetChunkHierarchy::MakeKey(PlanetCubeFace face, int level, int x, int y,
                                                 int radialBand) const {
        PlanetChunkKey key;
        key.planetId = definition_.id;
        key.face = face;
        key.level = level;
        key.x = x;
        key.y = y;
        key.radialBand = radialBand;
        return key;
    }

    bool PlanetChunkHierarchy::IsValid(const PlanetChunkKey& key) const {
        if (key.planetId != definition_.id) return false;
        if (key.level < 0 || key.level > settings_.maxLevel) return false;
        const int faceResolution = 1 << key.level;
        if (key.x < 0 || key.y < 0 || key.x >= faceResolution || key.y >= faceResolution) return false;
        if (key.radialBand < 0 || key.radialBand >= settings_.radialBandCount) return false;
        const int faceIndex = static_cast<int>(key.face);
        return faceIndex >= 0 && faceIndex < PlanetCubeFaceCount;
    }

    bool PlanetChunkHierarchy::HasParent(const PlanetChunkKey& key) const {
        return IsValid(key) && key.level > 0;
    }

    PlanetChunkKey PlanetChunkHierarchy::Parent(const PlanetChunkKey& key) const {
        if (!HasParent(key)) return {};
        return MakeKey(key.face, key.level - 1, key.x >> 1, key.y >> 1, key.radialBand);
    }

    std::vector<PlanetChunkKey> PlanetChunkHierarchy::Children(const PlanetChunkKey& key) const {
        std::vector<PlanetChunkKey> children;
        if (!IsValid(key) || key.level >= settings_.maxLevel) return children;
        children.reserve(4);
        const int childLevel = key.level + 1;
        children.push_back(MakeKey(key.face, childLevel, key.x * 2, key.y * 2, key.radialBand));
        children.push_back(MakeKey(key.face, childLevel, key.x * 2 + 1, key.y * 2, key.radialBand));
        children.push_back(MakeKey(key.face, childLevel, key.x * 2, key.y * 2 + 1, key.radialBand));
        children.push_back(MakeKey(key.face, childLevel, key.x * 2 + 1, key.y * 2 + 1, key.radialBand));
        return children;
    }

    std::vector<PlanetChunkKey> PlanetChunkHierarchy::Neighbors(const PlanetChunkKey& key) const {
        std::vector<PlanetChunkKey> neighbors;
        if (!IsValid(key)) return neighbors;
        neighbors.reserve(4);
        const int resolution = 1 << key.level;
        const double s0 = 2.0 * static_cast<double>(key.x) / resolution - 1.0;
        const double s1 = 2.0 * static_cast<double>(key.x + 1) / resolution - 1.0;
        const double t0 = 2.0 * static_cast<double>(key.y) / resolution - 1.0;
        const double t1 = 2.0 * static_cast<double>(key.y + 1) / resolution - 1.0;
        const double sm = (s0 + s1) * 0.5;
        const double tm = (t0 + t1) * 0.5;
        const double epsilon = 0.25 / resolution;

        const auto sameFaceOrCross = [&](double nudgedS, double nudgedT) -> PlanetChunkKey {
            const glm::dvec3 cube = FaceToCube(key.face, nudgedS, nudgedT);
            PlanetCubeFace adjacentFace = key.face;
            double u = 0.5;
            double v = 0.5;
            if (!DirectionToFaceUV(cube, adjacentFace, u, v)) return {};
            const int nx = std::clamp(static_cast<int>(std::floor(u * resolution)), 0, resolution - 1);
            const int ny = std::clamp(static_cast<int>(std::floor(v * resolution)), 0, resolution - 1);
            return MakeKey(adjacentFace, key.level, nx, ny, key.radialBand);
        };

        // Left (s = s0).
        if (key.x > 0) neighbors.push_back(MakeKey(key.face, key.level, key.x - 1, key.y, key.radialBand));
        else neighbors.push_back(sameFaceOrCross(s0 - epsilon, tm));
        // Right (s = s1).
        if (key.x + 1 < resolution) neighbors.push_back(MakeKey(key.face, key.level, key.x + 1, key.y, key.radialBand));
        else neighbors.push_back(sameFaceOrCross(s1 + epsilon, tm));
        // Bottom (t = t0).
        if (key.y > 0) neighbors.push_back(MakeKey(key.face, key.level, key.x, key.y - 1, key.radialBand));
        else neighbors.push_back(sameFaceOrCross(sm, t0 - epsilon));
        // Top (t = t1).
        if (key.y + 1 < resolution) neighbors.push_back(MakeKey(key.face, key.level, key.x, key.y + 1, key.radialBand));
        else neighbors.push_back(sameFaceOrCross(sm, t1 + epsilon));
        return neighbors;
    }

    bool PlanetChunkHierarchy::TransitionMasks(const std::vector<PlanetChunkKey>& cover,
                                               std::vector<uint8_t>& masks) const {
        struct Edge {
            // Radial band, varying axis, and fixed cube coordinates in integer lattice units.
            std::array<int, 5> line;
            int start, end;
            size_t chunk;
            uint8_t side;
        };
        masks.assign(cover.size(), 0);
        const int extent = 1 << settings_.maxLevel;
        std::vector<Edge> edges;
        edges.reserve(4 * cover.size());
        for (size_t i = 0; i < cover.size(); ++i) {
            const auto& key = cover[i];
            const auto basis = BasisFor(key.face);
            const glm::ivec3 u(basis.u), v(basis.v);
            const int step = 2 * (extent >> key.level);
            const glm::ivec3 p = glm::ivec3(basis.normal) * extent +
                u * (key.x * step - extent) + v * (key.y * step - extent);
            const auto addEdge = [&](glm::ivec3 start, glm::ivec3 direction, uint8_t side) {
                int axis = direction.x != 0 ? 0 : (direction.y != 0 ? 1 : 2);
                const int a = start[axis];
                const int b = a + step * direction[axis];
                start[axis] = 0;
                edges.push_back({{key.radialBand, axis, start.x, start.y, start.z},
                    std::min(a, b), std::max(a, b), i, side});
            };
            addEdge(p, v, 0);
            addEdge(p + step * u, v, 1);
            addEdge(p, u, 2);
            addEdge(p + step * v, u, 3);
        }
        std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) {
            return std::tie(a.line, a.start) < std::tie(b.line, b.start);
        });
        for (size_t i = 0; i < edges.size(); ++i) {
            const Edge& a = edges[i];
            for (size_t j = i + 1; j < edges.size(); ++j) {
                const Edge& b = edges[j];
                if (b.line != a.line || b.start >= a.end) break;
                const int delta = cover[a.chunk].level - cover[b.chunk].level;
                if (std::abs(delta) > 1) return false;
                if (delta < 0) masks[a.chunk] |= static_cast<uint8_t>(1u << a.side);
                if (delta > 0) masks[b.chunk] |= static_cast<uint8_t>(1u << b.side);
            }
        }
        return true;
    }

    glm::dvec3 PlanetChunkHierarchy::SampleLocal(const PlanetChunkKey& key, double u, double v,
                                                  double radialFraction) const {
        const int resolution = 1 << key.level;
        const double s0 = 2.0 * static_cast<double>(key.x) / resolution - 1.0;
        const double s1 = 2.0 * static_cast<double>(key.x + 1) / resolution - 1.0;
        const double t0 = 2.0 * static_cast<double>(key.y) / resolution - 1.0;
        const double t1 = 2.0 * static_cast<double>(key.y + 1) / resolution - 1.0;
        const double s = s0 + (s1 - s0) * u;
        const double t = t0 + (t1 - t0) * v;
        const double bandStart = static_cast<double>(key.radialBand) / settings_.radialBandCount;
        const double bandEnd = static_cast<double>(key.radialBand + 1) / settings_.radialBandCount;
        const double r0 = shellInner_ + (shellOuter_ - shellInner_) * bandStart;
        const double r1 = shellInner_ + (shellOuter_ - shellInner_) * bandEnd;
        const double radius = r0 + (r1 - r0) * Clamp(radialFraction, 0.0, 1.0);
        return FaceToDirection(key.face, s, t) * radius;
    }

    std::vector<glm::dvec3> PlanetChunkHierarchy::BoundarySamples(const PlanetChunkKey& key,
                                                                   int side, int sampleCount,
                                                                   double radialFraction) const {
        std::vector<glm::dvec3> samples;
        const int count = std::max(1, sampleCount);
        samples.reserve(count);
        for (int i = 0; i < count; ++i) {
            const double t = count == 1 ? 0.5 : static_cast<double>(i) / (count - 1);
            switch (side & 3) {
                case 0: samples.push_back(SampleLocal(key, 0.0, t, radialFraction)); break;
                case 1: samples.push_back(SampleLocal(key, 1.0, t, radialFraction)); break;
                case 2: samples.push_back(SampleLocal(key, t, 0.0, radialFraction)); break;
                default: samples.push_back(SampleLocal(key, t, 1.0, radialFraction)); break;
            }
        }
        return samples;
    }

    PlanetChunkBounds PlanetChunkHierarchy::Bounds(const PlanetChunkKey& key) const {
        PlanetChunkBounds bounds;
        const int resolution = 1 << key.level;
        const double s0 = 2.0 * static_cast<double>(key.x) / resolution - 1.0;
        const double s1 = 2.0 * static_cast<double>(key.x + 1) / resolution - 1.0;
        const double t0 = 2.0 * static_cast<double>(key.y) / resolution - 1.0;
        const double t1 = 2.0 * static_cast<double>(key.y + 1) / resolution - 1.0;
        const double sCenter = Clamp(0.0, s0, s1);
        const double tCenter = Clamp(0.0, t0, t1);
        const double sValues[5] = {s0, s0 + (s1 - s0) * 0.25, s0 + (s1 - s0) * 0.5,
            s0 + (s1 - s0) * 0.75, s1};
        const double tValues[5] = {t0, t0 + (t1 - t0) * 0.25, t0 + (t1 - t0) * 0.5,
            t0 + (t1 - t0) * 0.75, t1};
        const double bandStart = static_cast<double>(key.radialBand) / settings_.radialBandCount;
        const double bandEnd = static_cast<double>(key.radialBand + 1) / settings_.radialBandCount;
        const double r0 = shellInner_ + (shellOuter_ - shellInner_) * bandStart;
        const double r1 = shellInner_ + (shellOuter_ - shellInner_) * bandEnd;
        const double radii[2] = {r0, r1};

        bounds.min = glm::dvec3(std::numeric_limits<double>::infinity());
        bounds.max = glm::dvec3(-std::numeric_limits<double>::infinity());
        for (int i = 0; i < 5; ++i) {
            for (int j = 0; j < 5; ++j) {
                const double s = sValues[i];
                const double t = tValues[j];
                const glm::dvec3 direction = FaceToDirection(key.face, s, t);
                for (double radius : radii) {
                    const glm::dvec3 point = direction * radius;
                    bounds.min = glm::min(bounds.min, point);
                    bounds.max = glm::max(bounds.max, point);
                }
            }
        }
        const glm::dvec3 direction = FaceToDirection(key.face, sCenter, tCenter);
        for (double radius : radii) {
            const glm::dvec3 point = direction * radius;
            bounds.min = glm::min(bounds.min, point);
            bounds.max = glm::max(bounds.max, point);
        }
        return bounds;
    }

    PlanetChunkSelectionSettings ResolvePlanetChunkSelectionPolicy(
        PlanetChunkSelectionSettings selection,
        uint32_t viewportHeight,
        float verticalFovDegrees) {
        if (!std::isfinite(selection.targetPixelSize) || selection.targetPixelSize <= 0.0f)
            return selection;
        if (viewportHeight > 0) selection.viewportHeight = static_cast<float>(viewportHeight);
        if (std::isfinite(verticalFovDegrees))
            selection.verticalFovDegrees = std::clamp(verticalFovDegrees, 10.0f, 170.0f);
        return selection;
    }

    std::vector<PlanetChunkKey> PlanetChunkHierarchy::Select(
        const PlanetChunkSelectionSettings& selection,
        const std::vector<PlanetChunkKey>& previous) const {
        std::vector<PlanetChunkKey> selected;
        const int maxLevel = std::clamp(selection.maxLevel, 0, settings_.maxLevel);
        const int maxChunks = std::max(PlanetCubeFaceCount * settings_.radialBandCount, selection.maxChunks);
        const double maxViewDistance = (std::isfinite(selection.maxViewDistance) &&
            selection.maxViewDistance > 0.0) ? selection.maxViewDistance : 0.0;
        const auto boundsFor = [&](const PlanetChunkKey& key) {
            const PlanetChunkBounds bounds = Bounds(key);
            const double radius = std::max(bounds.Radius(), 1e-6);
            const double centerDistance = glm::length(selection.cameraLocalPosition - bounds.Center());
            const double nearestDistance = std::max(0.0, centerDistance - radius);
            return std::pair<double, double>{radius / std::max(nearestDistance, radius * 0.05), nearestDistance};
        };
        const auto previouslyHadDetail = [&](const PlanetChunkKey& key) {
            for (const PlanetChunkKey& prior : previous) {
                if (prior.planetId == key.planetId && prior.face == key.face &&
                    prior.radialBand == key.radialBand && prior.level > key.level &&
                    AncestorOf(key, prior)) {
                    return true;
                }
            }
            return false;
        };

        double baseThreshold = selection.splitThreshold;
        if (std::isfinite(selection.targetPixelSize) && selection.targetPixelSize > 0.0f &&
            std::isfinite(selection.viewportHeight) && selection.viewportHeight > 0.0f) {
            const float fov = std::clamp(std::isfinite(selection.verticalFovDegrees) ?
                selection.verticalFovDegrees : 60.0f, 10.0f, 170.0f);
            baseThreshold = static_cast<double>(selection.targetPixelSize) *
                std::tan(glm::radians(fov * 0.5f)) / static_cast<double>(selection.viewportHeight);
        }
        if (!std::isfinite(baseThreshold) || baseThreshold <= 0.0) baseThreshold = 0.18;
        const double bias = std::isfinite(selection.lodBias) ?
            std::pow(2.0, -std::clamp(static_cast<double>(selection.lodBias), -4.0, 4.0)) : 1.0;
        baseThreshold *= bias;
        const double hysteresisScale =
            std::max(0.0, 1.0 - static_cast<double>(std::clamp(selection.hysteresis, 0.0f, 1.0f)));

        struct Candidate {
            PlanetChunkKey key;
            double score = 0.0;
            double nearestDistance = 0.0;
            bool hadDetail = false;
        };
        const auto makeCandidate = [&](const PlanetChunkKey& key) {
            const auto [score, nearestDistance] = boundsFor(key);
            return Candidate{key, score, nearestDistance, previouslyHadDetail(key)};
        };
        std::vector<Candidate> candidates;
        candidates.reserve(static_cast<std::size_t>(maxChunks) + 8);
        for (int face = 0; face < PlanetCubeFaceCount; ++face) {
            for (int band = 0; band < settings_.radialBandCount; ++band) {
                const PlanetChunkKey root = RootKey(static_cast<PlanetCubeFace>(face), band);
                Candidate candidate = makeCandidate(root);
                if (maxViewDistance > 0.0 && candidate.nearestDistance > maxViewDistance) continue;
                candidates.push_back(candidate);
            }
        }

        for (int iteration = 0; iteration < maxChunks * 4; ++iteration) {
            int best = -1;
            double bestScore = -std::numeric_limits<double>::infinity();
            for (int i = 0; i < static_cast<int>(candidates.size()); ++i) {
                const Candidate& candidate = candidates[static_cast<std::size_t>(i)];
                const PlanetChunkKey& key = candidate.key;
                if (!IsValid(key) || key.level >= maxLevel) continue;
                if (maxViewDistance > 0.0 && candidate.nearestDistance > maxViewDistance) continue;
                double score = candidate.score;
                if (key.level < selection.minLevel) {
                    score = 1e9 - static_cast<double>(key.level);
                } else {
                    const float threshold = static_cast<float>(baseThreshold *
                        (candidate.hadDetail ? hysteresisScale : 1.0));
                    if (score <= threshold) continue;
                }
                if (score > bestScore) {
                    bestScore = score;
                    best = i;
                }
            }
            if (best < 0) break;
            if (static_cast<int>(candidates.size()) + 3 > maxChunks) break;
            const PlanetChunkKey key = candidates[static_cast<std::size_t>(best)].key;
            candidates.erase(candidates.begin() + best);
            for (const PlanetChunkKey& child : Children(key))
                candidates.push_back(makeCandidate(child));
        }

        selected.reserve(candidates.size());
        for (const Candidate& candidate : candidates)
            selected.push_back(candidate.key);

        if (selection.enforceNeighborLevelDifference) {
            const auto keyOrder = [](const PlanetChunkKey& a, const PlanetChunkKey& b) {
                return std::tie(a.planetId, a.face, a.radialBand, a.level, a.y, a.x) <
                       std::tie(b.planetId, b.face, b.radialBand, b.level, b.y, b.x);
            };
            std::set<PlanetChunkKey, decltype(keyOrder)> selectedSet(keyOrder);
            selectedSet.insert(selected.begin(), selected.end());
            std::map<PlanetChunkKey, std::vector<PlanetChunkKey>, decltype(keyOrder)>
                neighborCache(keyOrder);
            const auto neighborsOf = [&](const PlanetChunkKey& key)
                -> const std::vector<PlanetChunkKey>& {
                const auto found = neighborCache.find(key);
                if (found != neighborCache.end()) return found->second;
                return neighborCache.emplace(key, Neighbors(key)).first->second;
            };
            for (int iteration = 0; iteration < maxChunks * 8; ++iteration) {
                bool changed = false;
                for (std::size_t index = 0; index < selected.size(); ++index) {
                    const PlanetChunkKey key = selected[index];
                    int neighborLevel = std::numeric_limits<int>::max();
                    for (const PlanetChunkKey& neighbor : neighborsOf(key)) {
                        if (!IsValid(neighbor)) continue;
                        PlanetChunkKey ancestor = neighbor;
                        while (IsValid(ancestor)) {
                            if (ancestor.level <= key.level && selectedSet.find(ancestor) != selectedSet.end())
                                neighborLevel = std::min(neighborLevel, ancestor.level);
                            if (!HasParent(ancestor)) break;
                            ancestor = Parent(ancestor);
                        }
                    }
                    if (neighborLevel < key.level - 1) {
                        const int targetLevel = std::clamp(neighborLevel + 1, 0, key.level);
                        PlanetChunkKey ancestor = key;
                        while (ancestor.level > targetLevel) ancestor = Parent(ancestor);
                        selected.erase(std::remove_if(selected.begin(), selected.end(),
                            [&](const PlanetChunkKey& candidate) {
                                const bool remove = candidate.planetId == ancestor.planetId &&
                                    candidate.face == ancestor.face &&
                                    candidate.radialBand == ancestor.radialBand &&
                                    AncestorOf(ancestor, candidate);
                                if (remove) selectedSet.erase(candidate);
                                return remove;
                            }), selected.end());
                        selected.push_back(ancestor);
                        selectedSet.insert(ancestor);
                        changed = true;
                        break;
                    }
                }
                if (!changed) break;
            }
        }

        std::sort(selected.begin(), selected.end(), [](const PlanetChunkKey& a, const PlanetChunkKey& b) {
            return std::tie(a.face, a.radialBand, a.level, a.y, a.x) <
                   std::tie(b.face, b.radialBand, b.level, b.y, b.x);
        });
        return selected;
    }

    bool PlanetChunkSphereInFrustum(const std::array<glm::vec4, 6>& planes,
                                    const glm::vec3& renderCenter, float radius) {
        if (!std::isfinite(radius) || radius < 0.0f ||
            !std::isfinite(renderCenter.x) || !std::isfinite(renderCenter.y) ||
            !std::isfinite(renderCenter.z)) return true;
        for (const glm::vec4& plane : planes) {
            const glm::vec3 normal(plane);
            const float len = glm::length(normal);
            if (!std::isfinite(len) || !std::isfinite(plane.w)) return true;
            if (len <= 1e-6f) continue;
            if (glm::dot(normal, renderCenter) + plane.w < -radius * len) return false;
        }
        return true;
    }

    bool PlanetChunkVisibleAboveHorizon(const glm::dvec3& cameraWorld,
                                        const glm::dvec3& planetCenter,
                                        double planetRadius,
                                        const glm::dvec3& chunkWorldCenter,
                                        double chunkRadius) {
        if (!std::isfinite(planetRadius) || planetRadius <= 0.0 ||
            !std::isfinite(chunkRadius) || chunkRadius < 0.0) return true;
        const glm::dvec3 cameraOffset = cameraWorld - planetCenter;
        const double cameraDistance = glm::length(cameraOffset);
        if (!std::isfinite(cameraDistance) || cameraDistance <= planetRadius) return true;
        const glm::dvec3 chunkOffset = chunkWorldCenter - planetCenter;
        const double chunkDistance = glm::length(chunkOffset);
        if (!std::isfinite(chunkDistance) || chunkDistance <= 1e-6) return true;
        const double cosine = glm::dot(chunkOffset / chunkDistance, cameraOffset / cameraDistance);
        const double horizonCosine = planetRadius / cameraDistance;
        const double angularRadius = std::clamp(chunkRadius / chunkDistance, 0.0, 1.0);
        if (!std::isfinite(cosine) || !std::isfinite(horizonCosine) || !std::isfinite(angularRadius))
            return true;
        return cosine + angularRadius >= horizonCosine;
    }
}

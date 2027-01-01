#include <crescendo/PlanetGrove.hpp>
#include <crescendo/PlanetDensity.hpp>
#include <crescendo/PlanetSurface.hpp>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <utility>

namespace Crescendo {
    namespace {
        constexpr double MaxPlanetCandidatesPerCell = 4096.0;
        constexpr double Pi = 3.14159265358979323846;

        uint64_t Mix(uint64_t value) {
            value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
            value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
            return value ^ (value >> 31);
        }

        template<class T>
        void HashBytes(uint64_t& hash, const T& value) {
            const auto* bytes = reinterpret_cast<const unsigned char*>(&value);
            for (std::size_t i = 0; i < sizeof(T); ++i) {
                hash ^= bytes[i];
                hash *= 1099511628211ULL;
            }
        }

        template <typename T>
        void HashValue(uint64_t& hash, const T& value) {
            HashBytes(hash, value);
            hash *= 1099511628211ULL;
        }

        uint64_t PlacementSignature(const std::vector<Grove::Placement>& placements) {
            uint64_t hash = 14695981039346656037ULL;
            HashValue(hash, placements.size());
            for (const Grove::Placement& placement : placements) {
                HashValue(hash, std::hash<std::string>{}(placement.id));
                HashValue(hash, std::hash<std::string>{}(placement.species));
                HashValue(hash, placement.variant);
                HashValue(hash, placement.position.x);
                HashValue(hash, placement.position.y);
                HashValue(hash, placement.position.z);
                HashValue(hash, placement.yawDegrees);
                HashValue(hash, placement.scale);
                HashValue(hash, placement.tint.x);
                HashValue(hash, placement.tint.y);
                HashValue(hash, placement.tint.z);
                HashValue(hash, placement.tint.w);
                HashValue(hash, std::hash<std::string>{}(placement.owner));
                HashValue(hash, placement.windPhase);
                HashValue(hash, placement.up.x);
                HashValue(hash, placement.up.y);
                HashValue(hash, placement.up.z);
                HashValue(hash, placement.planetId);
                HashValue(hash, placement.regionId);
            }
            return hash;
        }

        uint64_t HashPlanetCell(uint64_t planetSeed, const Grove::ScatterRecipe& recipe,
                                const PlanetChunkKey& cell, uint32_t index, uint32_t tag) {
            uint64_t hash = 14695981039346656037ULL;
            HashBytes(hash, planetSeed);
            HashBytes(hash, recipe.seed);
            for (const char ch : recipe.id) {
                hash ^= static_cast<unsigned char>(ch);
                hash *= 1099511628211ULL;
            }
            HashBytes(hash, cell.planetId);
            HashBytes(hash, static_cast<uint64_t>(cell.face));
            HashBytes(hash, static_cast<uint64_t>(cell.level));
            HashBytes(hash, static_cast<uint64_t>(cell.x));
            HashBytes(hash, static_cast<uint64_t>(cell.y));
            HashBytes(hash, static_cast<uint64_t>(cell.radialBand));
            HashBytes(hash, index);
            HashBytes(hash, tag);
            return Mix(hash);
        }

        uint64_t HashPlanetWeather(uint64_t planetSeed, const Grove::ScatterRecipe& recipe, PlanetId planetId,
                                   PlanetCubeFace face, int32_t x, int32_t y, uint32_t tag) {
            uint64_t hash = 14695981039346656037ULL;
            HashBytes(hash, planetSeed);
            HashBytes(hash, recipe.seed);
            for (const char ch : recipe.id) {
                hash ^= static_cast<unsigned char>(ch);
                hash *= 1099511628211ULL;
            }
            HashBytes(hash, planetId);
            HashBytes(hash, static_cast<uint64_t>(face));
            HashBytes(hash, x);
            HashBytes(hash, y);
            HashBytes(hash, tag);
            return Mix(hash);
        }

        double Unit(uint64_t value) {
            return static_cast<double>(value >> 11) * 0x1p-53;
        }

        bool ValidFrame(const PlanetReferenceFrame& frame) {
            const double orientationLength = glm::length(frame.orientation);
            if (!std::isfinite(orientationLength) || orientationLength <= 1e-12) return false;
            if (!std::isfinite(frame.origin.x) || !std::isfinite(frame.origin.y) ||
                !std::isfinite(frame.origin.z)) return false;
            return std::isfinite(frame.scale.x) && std::isfinite(frame.scale.y) &&
                std::isfinite(frame.scale.z) && std::abs(frame.scale.x) > 1e-12 &&
                std::abs(frame.scale.y) > 1e-12 && std::abs(frame.scale.z) > 1e-12;
        }

        double CellSurfaceArea(const PlanetDefinition& definition,
                               const PlanetReferenceFrame& frame,
                               const PlanetChunkKey& cell) {
            const uint64_t grid = 1ULL << cell.level;
            const double s0 = 2.0 * static_cast<double>(cell.x) / grid - 1.0;
            const double s1 = 2.0 * static_cast<double>(cell.x + 1) / grid - 1.0;
            const double t0 = 2.0 * static_cast<double>(cell.y) / grid - 1.0;
            const double t1 = 2.0 * static_cast<double>(cell.y + 1) / grid - 1.0;
            constexpr int samples = 3;
            glm::dvec3 positions[samples + 1][samples + 1];
            PlanetDensityField field(definition);
            for (int j = 0; j <= samples; ++j) {
                for (int i = 0; i <= samples; ++i) {
                    const double s = s0 + (s1 - s0) * static_cast<double>(i) / samples;
                    const double t = t0 + (t1 - t0) * static_cast<double>(j) / samples;
                    const glm::dvec3 direction = PlanetChunkHierarchy::FaceToDirection(cell.face, s, t);
                    const double radius = field.SurfaceRadiusAt(direction);
                    if (!std::isfinite(radius) || radius <= 0.0) return 0.0;
                    positions[j][i] = frame.ToWorld(direction * radius);
                    if (!std::isfinite(positions[j][i].x) || !std::isfinite(positions[j][i].y) ||
                        !std::isfinite(positions[j][i].z)) return 0.0;
                }
            }
            double area = 0.0;
            for (int j = 0; j < samples; ++j) {
                for (int i = 0; i < samples; ++i) {
                    const glm::dvec3 a = positions[j][i];
                    const glm::dvec3 b = positions[j][i + 1];
                    const glm::dvec3 c = positions[j + 1][i + 1];
                    const glm::dvec3 d = positions[j + 1][i];
                    area += 0.5 * glm::length(glm::cross(b - a, c - a));
                    area += 0.5 * glm::length(glm::cross(c - a, d - a));
                }
            }
            return std::isfinite(area) && area > 0.0 ? area : 0.0;
        }

        double DensityWeather(uint64_t planetSeed, const Grove::ScatterRecipe& recipe, const PlanetChunkKey& cell) {
            if (recipe.densityVariation <= 0.0) return 1.0;
            const double scale = std::max(recipe.clusterScale, 1.0);
            const double gx = (static_cast<double>(cell.x) + 0.5) * recipe.cellSize / scale;
            const double gy = (static_cast<double>(cell.y) + 0.5) * recipe.cellSize / scale;
            const int32_t ix = static_cast<int32_t>(std::floor(gx));
            const int32_t iy = static_cast<int32_t>(std::floor(gy));
            const double fx = gx - static_cast<double>(ix);
            const double fy = gy - static_cast<double>(iy);
            const auto corner = [&](int32_t cx, int32_t cy) {
                return Unit(HashPlanetWeather(planetSeed, recipe, cell.planetId, cell.face, cx, cy, 0xD1));
            };
            const double smoothX = fx * fx * (3.0 - 2.0 * fx);
            const double smoothY = fy * fy * (3.0 - 2.0 * fy);
            const double a = glm::mix(corner(ix, iy), corner(ix + 1, iy), smoothX);
            const double b = glm::mix(corner(ix, iy + 1), corner(ix + 1, iy + 1), smoothX);
            const double noise = glm::mix(a, b, smoothY);
            return 1.0 + recipe.densityVariation * (2.0 * noise - 1.0);
        }

        bool SatisfiesEdgeClearance(const PlanetBiomeSurfaceSampler& sampler,
                                    const PlanetReferenceFrame& frame,
                                    const SurfaceSample& center,
                                    const Grove::ScatterSurfaceFilter& filter) {
            if (filter.edgeClearance <= 0.0) return true;
            glm::dvec3 up;
            glm::dvec3 tangent;
            glm::dvec3 bitangent;
            if (!frame.BuildTangentFrame(center.position, up, tangent, bitangent, glm::dvec3(0.0, 0.0, 1.0)))
                return false;
            constexpr int directions = 8;
            for (int i = 0; i < directions; ++i) {
                const double angle = (2.0 * Pi * i) / directions;
                const glm::dvec3 offset = tangent * std::cos(angle) + bitangent * std::sin(angle);
                SurfaceQuery query;
                query.position = center.position + offset * filter.edgeClearance;
                query.up = glm::vec3(frame.WorldUpAt(query.position));
                SurfaceSample sample;
                if (!sampler.Sample(query, sample) ||
                    Grove::EvaluateScatterSurfaceFilter(filter, sample).state != Grove::SurfaceEligibility::Allowed)
                    return false;
            }
            return true;
        }

        glm::dvec3 CellCenterWorld(const PlanetDefinition& definition,
                                   const PlanetReferenceFrame& frame,
                                   const PlanetChunkKey& cell) {
            const uint64_t grid = 1ULL << cell.level;
            const double s = (2.0 * static_cast<double>(cell.x) / grid - 1.0 +
                2.0 * static_cast<double>(cell.x + 1) / grid - 1.0) * 0.5;
            const double t = (2.0 * static_cast<double>(cell.y) / grid - 1.0 +
                2.0 * static_cast<double>(cell.y + 1) / grid - 1.0) * 0.5;
            const glm::dvec3 direction = PlanetChunkHierarchy::FaceToDirection(cell.face, s, t);
            PlanetDensityField field(definition);
            const double radius = field.SurfaceRadiusAt(direction);
            if (!std::isfinite(radius) || radius <= 0.0) return glm::dvec3(0.0);
            return frame.ToWorld(direction * radius);
        }

        PlanetGroveScatterStreamingSettings ClampPlanetStreamingSettings(
            PlanetGroveScatterStreamingSettings settings) {
            settings.loadRadius = std::max(0.0, settings.loadRadius);
            settings.unloadRadius = std::max(settings.loadRadius, settings.unloadRadius);
            settings.maxResidentCells = std::max(1u, settings.maxResidentCells);
            settings.maxResidentInstances = std::max(1u, settings.maxResidentInstances);
            settings.workerThreads = std::clamp(settings.workerThreads, 1, 4);
            settings.maxPendingJobs = std::clamp(settings.maxPendingJobs, 1, 64);
            return settings;
        }

        std::string PlanetPlacementId(const Grove::ScatterRecipe& recipe,
                                      const PlanetChunkKey& cell, uint32_t index) {
            return "planet_" + recipe.id + "_" + std::to_string(cell.Hash()) + "_" +
                std::to_string(index);
        }
    }

    int PlanetGroveScatterLevel(const PlanetDefinition& definition, double cellSize) {
        if (!std::isfinite(definition.radius) || definition.radius <= 0.0f ||
            !std::isfinite(cellSize) || cellSize <= 0.0) return 0;
        const double faceArc = 0.5 * Pi * static_cast<double>(definition.radius);
        const double ratio = faceArc / cellSize;
        if (ratio <= 1.0) return 0;
        return std::clamp(static_cast<int>(std::ceil(std::log2(ratio))), 0, 20);
    }

    glm::vec3 PlanetGroveTangentWind(const glm::vec3& up,
                                     const glm::vec3& worldWindDirection) {
        glm::vec3 normal = up;
        const float upLength = glm::length(normal);
        if (!std::isfinite(upLength) || upLength <= 1e-6f) normal = {0.0f, 0.0f, 1.0f};
        else normal /= upLength;
        const float windLength = glm::length(worldWindDirection);
        if (!std::isfinite(windLength) || windLength <= 1e-6f) return {0.0f, 0.0f, 0.0f};
        const glm::vec3 wind = worldWindDirection / windLength;
        const glm::vec3 tangent = wind - normal * glm::dot(wind, normal);
        const float tangentLength = glm::length(tangent);
        if (!std::isfinite(tangentLength) || tangentLength <= 1e-6f)
            return {0.0f, 0.0f, 0.0f};
        return tangent / tangentLength;
    }

    bool PlanetGroveCellForWorld(const PlanetDefinition& definition,
                                 const PlanetReferenceFrame& frame,
                                 double cellSize,
                                 glm::dvec3 worldPosition,
                                 PlanetChunkKey& out) {
        out = {};
        if (!ValidFrame(frame)) return false;
        std::string validationError;
        if (!definition.Validate(&validationError)) return false;
        if (!std::isfinite(worldPosition.x) || !std::isfinite(worldPosition.y) ||
            !std::isfinite(worldPosition.z)) return false;
        const glm::dvec3 local = frame.ToLocal(worldPosition);
        const double length = glm::length(local);
        if (!std::isfinite(length) || length <= 1e-9) return false;
        PlanetCubeFace face = PlanetCubeFace::PositiveX;
        double u = 0.0;
        double v = 0.0;
        if (!PlanetChunkHierarchy::DirectionToFaceUV(local / length, face, u, v)) return false;
        const int level = PlanetGroveScatterLevel(definition, cellSize);
        const uint64_t grid = 1ULL << level;
        const int x = std::clamp(static_cast<int>(std::floor(u * grid)), 0,
            static_cast<int>(grid) - 1);
        const int y = std::clamp(static_cast<int>(std::floor(v * grid)), 0,
            static_cast<int>(grid) - 1);
        out.planetId = definition.id;
        out.face = face;
        out.level = level;
        out.x = x;
        out.y = y;
        out.radialBand = 0;
        return true;
    }

    bool ValidatePlanetGrovePlacementSettings(const PlanetGrovePlacementSettings& settings, std::string* error) {
        const auto fail = [&](const char* message) {
            if (error) *error = message;
            return false;
        };
        if (!std::isfinite(settings.normalAlignment) || settings.normalAlignment < 0.0 ||
            settings.normalAlignment > 1.0)
            return fail("planet Grove normal alignment must be between 0 and 1");
        if (settings.presets.size() > PlanetGrovePlacementSettings::MaxPresets)
            return fail("planet Grove preset palette exceeds 16 presets");
        double total = 0.0;
        for (auto it = settings.presets.begin(); it != settings.presets.end(); ++it) {
            if (it->species.empty() || it->variants == 0 || !std::isfinite(it->weight) || it->weight < 0.0)
                return fail("planet Grove presets need a species, variants, and a nonnegative finite weight");
            if (std::any_of(settings.presets.begin(), it, [&](const auto& preset) {
                return preset.species == it->species;
            })) return fail("planet Grove preset palette contains duplicate species");
            total += it->weight;
        }
        if (!settings.presets.empty() && (!std::isfinite(total) || total <= 0.0))
            return fail("planet Grove preset palette needs a positive finite total weight");
        return true;
    }

    std::vector<Grove::Placement> GeneratePlanetGroveCell(
        const PlanetDefinition& definition,
        const PlanetReferenceFrame& frame,
        const Grove::ScatterRecipe& recipe,
        std::size_t variantCount,
        const PlanetChunkKey& cell,
        Grove::ScatterStats* stats,
        std::string* error,
        const PlanetGrovePlacementSettings& placementSettings) {
        if (stats) *stats = {};
        if (error) error->clear();
        if (!recipe.enabled || (variantCount == 0 && placementSettings.presets.empty())) return {};
        if (!ValidatePlanetGrovePlacementSettings(placementSettings, error)) return {};
        if (!ValidFrame(frame)) {
            if (error) *error = "planet Grove scatter requires a valid reference frame";
            return {};
        }
        std::string validationError;
        if (!definition.Validate(&validationError)) {
            if (error) *error = validationError;
            return {};
        }
        if (!Grove::ValidateScatterRecipe(recipe, &validationError)) {
            if (error) *error = validationError;
            return {};
        }
        if (!recipe.exclusions.empty()) {
            if (error) *error = "planet Grove scatter does not support world-XY exclusions";
            return {};
        }
        if (cell.planetId != definition.id || cell.radialBand != 0 ||
            static_cast<int>(cell.face) >= PlanetCubeFaceCount) {
            if (error) *error = "planet Grove scatter cell does not match the planet";
            return {};
        }
        if (cell.level < 0 || cell.level > 20) {
            if (error) *error = "planet Grove scatter cell level is out of range";
            return {};
        }
        const uint64_t grid = 1ULL << cell.level;
        if (cell.x < 0 || cell.y < 0 || static_cast<uint64_t>(cell.x) >= grid ||
            static_cast<uint64_t>(cell.y) >= grid) {
            if (error) *error = "planet Grove scatter cell coordinates are out of range";
            return {};
        }
        struct Candidate {
            glm::dvec3 position;
            glm::vec3 up;
            uint64_t priority;
            uint32_t index;
            bool blocked = false;
        };
        Grove::ScatterStats localStats;
        localStats.cellsConsidered = 1;
        localStats.cellsRebuilt = 1;
        PlanetBiomeSurfaceSampler sampler(definition, frame, PlanetSurfaceRevision(definition, frame));
        const auto sampleCell = [&](const PlanetChunkKey& key, Grove::ScatterStats& counts,
                                    std::vector<Candidate>& out) {
            const auto random = [&](uint32_t index, uint32_t tag) {
                return HashPlanetCell(definition.seed, recipe, key, index, tag);
            };
            const double area = CellSurfaceArea(definition, frame, key);
            if (area <= 0.0) return false;
            const double expected = std::clamp(recipe.densityPerHectare * area / 10000.0 *
                DensityWeather(definition.seed, recipe, key), 0.0, MaxPlanetCandidatesPerCell);
            const auto base = static_cast<uint32_t>(std::floor(expected));
            const uint32_t count = base + (Unit(random(0, 0xA1)) < expected - base);
            const double step = 2.0 / grid;
            out.clear();
            out.reserve(count);
            for (uint32_t index = 0; index < count; ++index) {
                ++counts.candidates;
                // Strictly inside the owning face/cell, including rare endpoint hashes.
                const double u = std::clamp(Unit(random(index, 0xB1)), 1e-8, 1.0 - 1e-8);
                const double v = std::clamp(Unit(random(index, 0xB2)), 1e-8, 1.0 - 1e-8);
                const auto direction = PlanetChunkHierarchy::FaceToDirection(
                    key.face, step * (key.x + u) - 1.0, step * (key.y + v) - 1.0);
                SurfaceQuery query;
                query.position = frame.ToWorld(direction * static_cast<double>(definition.radius));
                query.up = glm::vec3(frame.WorldUpAt(query.position));
                SurfaceSample surface;
                if (!sampler.Sample(query, surface) || !surface.valid) {
                    ++counts.rejectedTerrain;
                    continue;
                }
                const glm::dvec3 localSurface = frame.ToLocal(surface.position);
                const double localRadius = glm::length(localSurface);
                if (!std::isfinite(localRadius)) {
                    ++counts.rejectedTerrain;
                    continue;
                }
                const double height = localRadius - static_cast<double>(definition.radius);
                if (height < recipe.minHeight || height > recipe.maxHeight) {
                    ++counts.rejectedHeight;
                    continue;
                }
                const float normalLength = glm::length(surface.normal);
                const float upLength = glm::length(surface.up);
                if (normalLength <= 1e-6f || upLength <= 1e-6f) {
                    ++counts.rejectedTerrain;
                    continue;
                }
                const double slope = glm::degrees(std::acos(std::clamp(
                    static_cast<double>(glm::dot(surface.normal / normalLength, surface.up / upLength)),
                    -1.0, 1.0)));
                if (slope > recipe.maxSlopeDegrees) {
                    ++counts.rejectedSlope;
                    continue;
                }
                if (recipe.surface.enabled) {
                    const auto filter = Grove::EvaluateScatterSurfaceFilter(recipe.surface, surface);
                    if (filter.state != Grove::SurfaceEligibility::Allowed) {
                        if (filter.state == Grove::SurfaceEligibility::MissingData)
                            ++counts.rejectedSurfaceMissing;
                        ++counts.rejectedSurface;
                        continue;
                    }
                    if (!SatisfiesEdgeClearance(sampler, frame, surface, recipe.surface)) {
                        ++counts.rejectedSurfaceEdge;
                        ++counts.rejectedSurface;
                        continue;
                    }
                    if (recipe.surface.densityFromWeight > 0.0) {
                        const double modulation = std::clamp(1.0 - recipe.surface.densityFromWeight +
                            recipe.surface.densityFromWeight * filter.allowedWeight, 0.0, 1.0);
                        if (Unit(random(index, 0xB7)) >= modulation) {
                            ++counts.rejectedSurfaceDensity;
                            ++counts.rejectedSurface;
                            continue;
                        }
                    }
                }
                const auto up = glm::mix(surface.up / upLength, surface.normal / normalLength,
                    static_cast<float>(placementSettings.normalAlignment));
                const float length = glm::length(up);
                out.push_back({surface.position, length > 1e-6f ? up / length : surface.up / upLength,
                    random(index, 0xC1), index});
            }
            return true;
        };

        std::vector<Candidate> candidates;
        if (!sampleCell(cell, localStats, candidates)) {
            if (error) *error = "planet Grove scatter cell has invalid area";
            return {};
        }
        if (recipe.minSpacing > 0.0 && !candidates.empty()) {
            const double spacingSquared = recipe.minSpacing * recipe.minSpacing;
            // Compare against eligible raw candidates, not the current resident
            // set. A total priority order makes thinning independent of load order.
            const auto thin = [&](std::vector<Candidate>& neighbors, bool earlierCell, bool sameCell) {
                std::sort(neighbors.begin(), neighbors.end(), [](const Candidate& a, const Candidate& b) {
                    return a.position.x < b.position.x;
                });
                for (auto& a : candidates) {
                    if (a.blocked) continue;
                    const auto first = std::lower_bound(neighbors.begin(), neighbors.end(),
                        a.position.x - recipe.minSpacing,
                        [](const Candidate& b, double x) { return b.position.x < x; });
                    for (auto it = first; it != neighbors.end() && it->position.x <= a.position.x + recipe.minSpacing;
                         ++it) {
                        const auto& b = *it;
                        if (b.priority > a.priority || (b.priority == a.priority &&
                            !(sameCell ? b.index < a.index : earlierCell))) continue;
                        const auto d = a.position - b.position;
                        if (glm::dot(d, d) < spacingSquared) {
                            a.blocked = true;
                            break;
                        }
                    }
                }
            };
            thin(candidates, false, true);

            // Normalizing points on a unit cube face is 1-Lipschitz. A
            // direction ball with radius sqrt(2)/grid contains the entire cell.
            // Distance between scaled radial points is at least minScale *
            // minRadius times chord distance between their directions.
            const auto scale = glm::abs(frame.scale);
            const double minRadius = static_cast<double>(definition.radius) - definition.amplitude;
            const double reach = minRadius > 0.0 ? std::sqrt(2.0) / grid +
                recipe.minSpacing / (minRadius * std::min({scale.x, scale.y, scale.z})) : 2.0;
            const auto directionOf = [](const PlanetChunkKey& key) {
                const double step = 2.0 / (1ULL << key.level);
                return PlanetChunkHierarchy::FaceToDirection(key.face,
                    step * (key.x + 0.5) - 1.0, step * (key.y + 0.5) - 1.0);
            };
            const auto center = directionOf(cell);
            std::vector<Candidate> neighbors;
            Grove::ScatterStats ignored;
            const auto visit = [&](auto&& self, const PlanetChunkKey& key) -> void {
                const double radius = reach + std::sqrt(2.0) / (1ULL << key.level);
                const auto d = directionOf(key) - center;
                if (glm::dot(d, d) > radius * radius) return;
                if (key.level == cell.level) {
                    if (!(key == cell) && sampleCell(key, ignored, neighbors))
                        thin(neighbors, PlanetGroveCellOrder{}(key, cell), false);
                    return;
                }
                for (int y = 0; y < 2; ++y)
                    for (int x = 0; x < 2; ++x)
                        self(self, {key.planetId, key.face, key.level + 1, 2 * key.x + x, 2 * key.y + y, 0});
            };
            for (int face = 0; face < PlanetCubeFaceCount; ++face)
                visit(visit, {cell.planetId, static_cast<PlanetCubeFace>(face), 0, 0, 0, 0});
            std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
                return a.index < b.index;
            });
        }

        double totalWeight = 0.0;
        for (const auto& preset : placementSettings.presets) totalWeight += preset.weight;
        std::vector<Grove::Placement> result;
        result.reserve(candidates.size());
        for (const auto& candidate : candidates) {
            if (candidate.blocked) {
                ++localStats.rejectedSpacing;
                continue;
            }
            const uint32_t index = candidate.index;
            const auto random = [&](uint32_t tag) {
                return HashPlanetCell(definition.seed, recipe, cell, index, tag);
            };
            const PlanetGrovePresetWeight* selected = nullptr;
            double choice = Unit(random(0xC2)) * totalWeight;
            for (const auto& preset : placementSettings.presets) {
                if (preset.weight <= 0.0) continue;
                selected = &preset;
                choice -= preset.weight;
                if (choice < 0.0) break;
            }
            Grove::Placement placement;
            placement.id = PlanetPlacementId(recipe, cell, index);
            placement.species = selected ? selected->species : recipe.species;
            placement.variant = static_cast<uint32_t>(random(0xB3) % (selected ? selected->variants : variantCount));
            placement.position = candidate.position;
            placement.up = candidate.up;
            placement.yawDegrees = placementSettings.randomYaw ? static_cast<float>(Unit(random(0xB4)) * 360.0) : 0.0f;
            placement.scale = static_cast<float>(recipe.scaleMin +
                (recipe.scaleMax - recipe.scaleMin) * Unit(random(0xB5)));
            placement.tint = {1.0f, 1.0f, 1.0f, 1.0f};
            placement.owner = recipe.id;
            placement.windPhase = static_cast<float>(
                Unit(random(0xB6)) * 2.0 * Pi);
            placement.planetId = definition.id;
            placement.regionId = cell.Hash();
            result.push_back(std::move(placement));
        }
        localStats.placed = static_cast<uint32_t>(result.size());
        if (stats) *stats = localStats;
        return result;
    }

    namespace {
        bool ValidTerrainSurfaceKey(const PlanetDefinition& definition, const PlanetChunkKey& key) {
            if (key.planetId != definition.id || key.radialBand != 0) return false;
            if (key.level < 0 || key.level > 20) return false;
            const int face = static_cast<int>(key.face);
            if (face < 0 || face >= PlanetCubeFaceCount) return false;
            const uint64_t grid = 1ULL << key.level;
            return key.x >= 0 && key.y >= 0 &&
                static_cast<uint64_t>(key.x) < grid && static_cast<uint64_t>(key.y) < grid;
        }
    }

    bool PlanetGroveCellOrder::operator()(const PlanetChunkKey& a, const PlanetChunkKey& b) const {
        return std::tie(a.planetId, a.face, a.level, a.x, a.y, a.radialBand) <
            std::tie(b.planetId, b.face, b.level, b.x, b.y, b.radialBand);
    }

    struct PlanetGroveScatterStreamer::AsyncState {
        struct Job {
            PlanetDefinition definition;
            PlanetReferenceFrame frame;
            Grove::ScatterRecipe recipe;
            PlanetGrovePlacementSettings placement;
            std::size_t variantCount = 0;
            PlanetChunkKey key;
            uint64_t epoch = 0;
        };
        struct Completed {
            PlanetChunkKey key;
            uint64_t epoch = 0;
            std::vector<Grove::Placement> placements;
        };
        std::mutex mutex;
        std::condition_variable cv;
        std::deque<Job> queue;
        std::vector<Completed> completed;
        std::set<PlanetChunkKey, PlanetGroveCellOrder> scheduled;
        std::vector<std::thread> workers;
        uint32_t active = 0;
        bool stop = false;
    };

    PlanetGroveScatterStreamer::PlanetGroveScatterStreamer(
        const PlanetDefinition& definition, const PlanetReferenceFrame& frame,
        const Grove::ScatterRecipe& recipe, std::size_t variantCount,
        const PlanetGroveScatterStreamingSettings& settings)
        : definition_(definition), frame_(frame), recipe_(recipe), providerId_(recipe.id),
          variantCount_(variantCount), settings_(ClampPlanetStreamingSettings(settings)) {}

    PlanetGroveScatterStreamer::~PlanetGroveScatterStreamer() {
        Shutdown();
    }

    void PlanetGroveScatterStreamer::EnsureWorkers() {
        if (shutdown_ || !settings_.async) return;
        if (!async_) async_ = std::make_unique<AsyncState>();
        AsyncState* state = async_.get();
        if (!state->workers.empty()) return;
        state->stop = false;
        const int count = std::clamp(settings_.workerThreads, 1, 4);
        for (int i = 0; i < count; ++i) {
            state->workers.emplace_back([state]() {
                for (;;) {
                    AsyncState::Job job;
                    {
                        std::unique_lock<std::mutex> lock(state->mutex);
                        state->cv.wait(lock, [&]() { return state->stop || !state->queue.empty(); });
                        if (state->stop && state->queue.empty()) return;
                        job = std::move(state->queue.front());
                        state->queue.pop_front();
                        ++state->active;
                    }
                    std::vector<Grove::Placement> placements = GeneratePlanetGroveCell(
                        job.definition, job.frame, job.recipe, job.variantCount, job.key, nullptr, nullptr, job.placement);
                    {
                        std::lock_guard<std::mutex> lock(state->mutex);
                        --state->active;
                        state->completed.push_back({job.key, job.epoch, std::move(placements)});
                    }
                    state->cv.notify_all();
                }
            });
        }
    }

    void PlanetGroveScatterStreamer::StopWorkers() {
        if (!async_) return;
        {
            std::lock_guard<std::mutex> lock(async_->mutex);
            async_->stop = true;
            async_->queue.clear();
            async_->scheduled.clear();
            async_->completed.clear();
        }
        async_->cv.notify_all();
        for (std::thread& worker : async_->workers) {
            if (worker.joinable()) worker.join();
        }
        async_.reset();
    }

    void PlanetGroveScatterStreamer::SetReferenceFrame(const PlanetReferenceFrame& frame) {
        if (frame_.origin == frame.origin && frame_.orientation == frame.orientation &&
            frame_.scale == frame.scale) return;
        frame_ = frame;
        Invalidate();
    }

    void PlanetGroveScatterStreamer::SetRecipe(const Grove::ScatterRecipe& recipe,
                                               std::size_t variantCount) {
        recipe_ = recipe;
        variantCount_ = variantCount;
        Invalidate();
    }

    void PlanetGroveScatterStreamer::SetStreamingSettings(
        const PlanetGroveScatterStreamingSettings& settings) {
        const bool placementChanged = !(settings_.placement == settings.placement);
        settings_ = ClampPlanetStreamingSettings(settings);
        if (!settings_.async) StopWorkers();
        if (placementChanged) Invalidate();
    }

    bool PlanetGroveScatterStreamer::TerrainCoversCell(const PlanetChunkKey& cell) const {
        if (terrainResident_.empty()) return false;
        if (cell.planetId != definition_.id || cell.radialBand != 0 ||
            cell.level < 0 || cell.level > 20) return false;
        const uint64_t grid = 1ULL << cell.level;
        if (cell.x < 0 || cell.y < 0 || static_cast<uint64_t>(cell.x) >= grid ||
            static_cast<uint64_t>(cell.y) >= grid) return false;
        const double u = (static_cast<double>(cell.x) + 0.5) / static_cast<double>(grid);
        const double v = (static_cast<double>(cell.y) + 0.5) / static_cast<double>(grid);
        for (const auto& [key, revision] : terrainResident_) {
            (void)revision;
            if (key.planetId != cell.planetId || key.face != cell.face ||
                key.radialBand != cell.radialBand) continue;
            const uint64_t terrainGrid = 1ULL << key.level;
            const double u0 = static_cast<double>(key.x) / static_cast<double>(terrainGrid);
            const double u1 = static_cast<double>(key.x + 1) / static_cast<double>(terrainGrid);
            const double v0 = static_cast<double>(key.y) / static_cast<double>(terrainGrid);
            const double v1 = static_cast<double>(key.y + 1) / static_cast<double>(terrainGrid);
            if (u >= u0 && u <= u1 && v >= v0 && v <= v1) return true;
        }
        return false;
    }

    void PlanetGroveScatterStreamer::PruneTerrainResidency() {
        uint64_t removed = 0;
        for (auto it = cells_.begin(); it != cells_.end();) {
            if (!TerrainCoversCell(it->first)) {
                it = cells_.erase(it);
                ++removed;
            } else {
                ++it;
            }
        }
        uint64_t cancelled = 0;
        uint64_t discarded = 0;
        if (async_) {
            std::lock_guard<std::mutex> lock(async_->mutex);
            for (auto it = async_->queue.begin(); it != async_->queue.end();) {
                if (!TerrainCoversCell(it->key)) {
                    async_->scheduled.erase(it->key);
                    it = async_->queue.erase(it);
                    ++cancelled;
                } else {
                    ++it;
                }
            }
            for (auto it = async_->completed.begin(); it != async_->completed.end();) {
                if (!TerrainCoversCell(it->key)) {
                    async_->scheduled.erase(it->key);
                    it = async_->completed.erase(it);
                    ++discarded;
                } else {
                    ++it;
                }
            }
        }
        residentCells_.clear();
        placements_.clear();
        residentCells_.reserve(cells_.size());
        for (const auto& [key, cellPlacements] : cells_) {
            residentCells_.push_back(key);
            placements_.insert(placements_.end(), cellPlacements.begin(), cellPlacements.end());
        }
        stats_.terrainGating = terrainGating_;
        stats_.terrainResidentChunks = static_cast<uint32_t>(terrainResident_.size());
        stats_.terrainEvictedCells += removed;
        stats_.cancelledJobs += cancelled;
        stats_.discardedStaleResults += discarded;
        stats_.residentCells = static_cast<uint32_t>(cells_.size());
        stats_.placements = static_cast<uint32_t>(placements_.size());
        placementsSignature_ = PlacementSignature(placements_);
        if (removed > 0 || cancelled > 0 || discarded > 0) stats_.serial++;
    }

    void PlanetGroveScatterStreamer::SetTerrainResidencyGating(bool enabled) {
        if (terrainGating_ == enabled) return;
        terrainGating_ = enabled;
        stats_.terrainGating = enabled;
        stats_.terrainResidentChunks = static_cast<uint32_t>(terrainResident_.size());
        if (enabled) PruneTerrainResidency();
        else stats_.serial++;
    }

    void PlanetGroveScatterStreamer::ApplyTerrainResidencyEvent(
        const PlanetChunkResidencyEvent& event) {
        if (shutdown_) return;
        if (!ValidTerrainSurfaceKey(definition_, event.key) ||
            (event.change != PlanetChunkResidencyChange::Loaded &&
             event.change != PlanetChunkResidencyChange::Evicted)) {
            ++stats_.terrainIgnoredEvents;
            return;
        }
        if (event.streamRevision < terrainStreamRevision_) {
            ++stats_.terrainIgnoredEvents;
            return;
        }
        bool changed = false;
        if (event.streamRevision > terrainStreamRevision_) {
            terrainStreamRevision_ = event.streamRevision;
            if (!terrainResident_.empty()) {
                terrainResident_.clear();
                changed = true;
            }
        }
        auto it = terrainResident_.find(event.key);
        if (event.change == PlanetChunkResidencyChange::Loaded) {
            if (it == terrainResident_.end()) {
                terrainResident_.emplace(event.key, event.chunkRevision);
                changed = true;
            } else if (event.chunkRevision > it->second) {
                it->second = event.chunkRevision;
                changed = true;
            } else if (event.chunkRevision < it->second) {
                ++stats_.terrainIgnoredEvents;
                return;
            }
        } else {
            if (it != terrainResident_.end()) {
                if (event.chunkRevision < it->second) {
                    ++stats_.terrainIgnoredEvents;
                    return;
                }
                terrainResident_.erase(it);
                changed = true;
            }
        }
        if (changed) {
            if (terrainGating_) PruneTerrainResidency();
            else {
                stats_.terrainResidentChunks = static_cast<uint32_t>(terrainResident_.size());
                stats_.serial++;
            }
        }
    }

    void PlanetGroveScatterStreamer::ReplaceTerrainResidency(
        const std::vector<PlanetChunkKey>& keys, uint64_t streamRevision) {
        if (shutdown_) return;
        if (streamRevision < terrainStreamRevision_) {
            ++stats_.terrainIgnoredEvents;
            return;
        }
        terrainStreamRevision_ = streamRevision;
        terrainResident_.clear();
        for (const PlanetChunkKey& key : keys) {
            if (ValidTerrainSurfaceKey(definition_, key))
                terrainResident_.emplace(key, streamRevision);
        }
        if (terrainGating_) PruneTerrainResidency();
        else {
            stats_.terrainResidentChunks = static_cast<uint32_t>(terrainResident_.size());
            stats_.serial++;
        }
    }

    bool PlanetGroveScatterStreamer::Update(glm::dvec3 cameraWorldPosition, std::string* error) {
        if (error) error->clear();
        if (shutdown_) {
            if (error) *error = "planet Grove scatter streamer is shut down";
            return false;
        }
        if (variantCount_ == 0) {
            Clear();
            return true;
        }
        if (!ValidFrame(frame_)) {
            if (error) *error = "planet Grove scatter streamer requires a valid reference frame";
            return false;
        }
        std::string validationError;
        if (!definition_.Validate(&validationError)) {
            if (error) *error = validationError;
            return false;
        }
        if (!ValidatePlanetGrovePlacementSettings(settings_.placement, &validationError) ||
            !Grove::ValidateScatterRecipe(recipe_, &validationError)) {
            if (error) *error = validationError;
            return false;
        }
        if (!recipe_.exclusions.empty()) {
            if (error) *error = "planet Grove scatter does not support world-XY exclusions";
            return false;
        }
        if (!std::isfinite(cameraWorldPosition.x) || !std::isfinite(cameraWorldPosition.y) ||
            !std::isfinite(cameraWorldPosition.z)) {
            if (error) *error = "planet Grove scatter camera position must be finite";
            return false;
        }
        PlanetChunkKey cameraCell;
        const auto scale = glm::abs(frame_.scale);
        // Avoid a many-cell spacing halo for recipes with spacing larger than
        // their nominal cell size, including nonuniformly scaled planets.
        const double minScale = std::min({scale.x, scale.y, scale.z});
        const double radiusRatio = static_cast<double>(definition_.radius) /
            std::max(0.001, static_cast<double>(definition_.radius) - definition_.amplitude);
        const double cellSize = std::max(recipe_.cellSize, recipe_.minSpacing * radiusRatio / minScale);
        if (!PlanetGroveCellForWorld(definition_, frame_, cellSize,
                cameraWorldPosition, cameraCell)) {
            if (error) *error = "planet Grove scatter camera could not be mapped to a cell";
            return false;
        }

        PlanetChunkHierarchySettings hierarchySettings;
        hierarchySettings.cellsPerChunk = 1;
        hierarchySettings.maxLevel = 20;
        hierarchySettings.radialBandCount = 1;
        const PlanetChunkHierarchy hierarchy(definition_, hierarchySettings);
        const double radius = std::max(static_cast<double>(definition_.radius), 1.0);
        const double grid = static_cast<double>(1ULL << cameraCell.level);
        const double cellArc = std::max(1.0, 0.5 * Pi * radius / grid);
        const int maxDepth = std::clamp(
            static_cast<int>(std::ceil(settings_.unloadRadius / cellArc)) + 2, 1, 96);

        std::set<PlanetChunkKey, PlanetGroveCellOrder> visited;
        std::deque<std::pair<PlanetChunkKey, int>> queue;
        queue.push_back({cameraCell, 0});
        std::map<PlanetChunkKey, double, PlanetGroveCellOrder> wanted;
        while (!queue.empty() && visited.size() < 4096) {
            const auto entry = queue.front();
            queue.pop_front();
            const PlanetChunkKey& key = entry.first;
            if (!visited.insert(key).second) continue;
            const glm::dvec3 center = CellCenterWorld(definition_, frame_, key);
            if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z))
                continue;
            const double distance = glm::length(center - cameraWorldPosition);
            const bool covered = !terrainGating_ || TerrainCoversCell(key);
            const bool resident = covered && cells_.find(key) != cells_.end();
            const double limit = resident ? settings_.unloadRadius : settings_.loadRadius;
            if (covered && distance <= limit) wanted[key] = distance;
            if (entry.second >= maxDepth || distance > settings_.unloadRadius + cellArc * 2.0)
                continue;
            for (const PlanetChunkKey& neighbor : hierarchy.Neighbors(key)) {
                if (neighbor.planetId != definition_.id || neighbor.level != key.level ||
                    neighbor.radialBand != 0 || neighbor.x < 0 || neighbor.y < 0 ||
                    static_cast<uint64_t>(neighbor.x) >= static_cast<uint64_t>(grid) ||
                    static_cast<uint64_t>(neighbor.y) >= static_cast<uint64_t>(grid)) continue;
                queue.push_back({neighbor, entry.second + 1});
            }
        }

        std::vector<std::pair<double, PlanetChunkKey>> ordered;
        ordered.reserve(wanted.size());
        for (const auto& [key, distance] : wanted) ordered.push_back({distance, key});
        std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) {
            if (a.first != b.first) return a.first < b.first;
            return PlanetGroveCellOrder{}(a.second, b.second);
        });

        if (settings_.async) {
            EnsureWorkers();
            if (!async_) {
                if (error) *error = "planet Grove scatter async worker state is unavailable";
                return false;
            }
            AsyncState& state = *async_;
            std::set<PlanetChunkKey, PlanetGroveCellOrder> wantedSet;
            for (const auto& [key, distance] : wanted) {
                (void)distance;
                wantedSet.insert(key);
            }
            std::vector<AsyncState::Completed> completed;
            uint64_t cancelledNow = 0;
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                completed.swap(state.completed);
                for (const AsyncState::Completed& item : completed) {
                    state.scheduled.erase(item.key);
                }
                for (auto it = state.queue.begin(); it != state.queue.end();) {
                    if (wantedSet.find(it->key) == wantedSet.end()) {
                        state.scheduled.erase(it->key);
                        it = state.queue.erase(it);
                        ++cancelledNow;
                    } else {
                        ++it;
                    }
                }
            }
            uint32_t generated = 0;
            uint64_t discarded = 0;
            std::set<PlanetChunkKey, PlanetGroveCellOrder> freshKeys;
            for (AsyncState::Completed& item : completed) {
                if (item.epoch != epoch_ || wantedSet.find(item.key) == wantedSet.end() ||
                    cells_.find(item.key) != cells_.end()) {
                    ++discarded;
                    continue;
                }
                freshKeys.insert(item.key);
                cells_.emplace(item.key, std::move(item.placements));
                ++generated;
            }

            std::map<PlanetChunkKey, std::vector<Grove::Placement>, PlanetGroveCellOrder> nextCells;
            std::vector<PlanetChunkKey> missing;
            uint32_t residentPlacements = 0;
            uint32_t loaded = 0;
            uint32_t skipped = 0;
            for (const auto& [distance, key] : ordered) {
                (void)distance;
                if (nextCells.size() + missing.size() >= settings_.maxResidentCells) {
                    ++skipped;
                    continue;
                }
                const auto old = cells_.find(key);
                if (old != cells_.end()) {
                    const uint32_t count = static_cast<uint32_t>(old->second.size());
                    if (count > settings_.maxResidentInstances ||
                        residentPlacements + count > settings_.maxResidentInstances) {
                        ++skipped;
                        continue;
                    }
                    nextCells.emplace(key, std::move(old->second));
                    residentPlacements += count;
                    if (freshKeys.find(key) != freshKeys.end()) ++loaded;
                    continue;
                }
                missing.push_back(key);
            }

            uint32_t pending = 0;
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                const size_t maxPending = static_cast<size_t>(
                    std::clamp(settings_.maxPendingJobs, 1, 64));
                for (const PlanetChunkKey& key : missing) {
                    if (state.scheduled.size() >= maxPending) break;
                    if (state.scheduled.find(key) != state.scheduled.end()) continue;
                    state.scheduled.insert(key);
                    AsyncState::Job job;
                    job.definition = definition_;
                    job.frame = frame_;
                    job.recipe = recipe_;
                    job.placement = settings_.placement;
                    job.variantCount = variantCount_;
                    job.key = key;
                    job.epoch = epoch_;
                    state.queue.push_back(std::move(job));
                }
                state.cv.notify_all();
                pending = static_cast<uint32_t>(
                    state.queue.size() + state.active + state.completed.size());
            }

            uint32_t unloaded = 0;
            for (const auto& [key, placements] : cells_) {
                (void)placements;
                if (nextCells.find(key) == nextCells.end()) ++unloaded;
            }
            cells_ = std::move(nextCells);
            residentCells_.clear();
            placements_.clear();
            residentCells_.reserve(cells_.size());
            placements_.reserve(residentPlacements);
            for (const auto& [key, cellPlacements] : cells_) {
                residentCells_.push_back(key);
                placements_.insert(placements_.end(), cellPlacements.begin(), cellPlacements.end());
            }
            stats_.async = true;
            stats_.residentCells = static_cast<uint32_t>(cells_.size());
            stats_.loadedCells = loaded;
            stats_.unloadedCells = unloaded;
            stats_.generatedCells += generated;
            stats_.skippedCells = skipped;
            stats_.placements = static_cast<uint32_t>(placements_.size());
            placementsSignature_ = PlacementSignature(placements_);
            stats_.pendingJobs = pending;
            stats_.discardedStaleResults += discarded;
            stats_.cancelledJobs += cancelledNow;
            stats_.terrainGating = terrainGating_;
            stats_.terrainResidentChunks = static_cast<uint32_t>(terrainResident_.size());
            stats_.serial++;
            return true;
        }

        std::map<PlanetChunkKey, std::vector<Grove::Placement>, PlanetGroveCellOrder> nextCells;
        uint32_t residentPlacements = 0;
        uint32_t loaded = 0;
        uint32_t generated = 0;
        uint32_t skipped = 0;
        for (const auto& [distance, key] : ordered) {
            (void)distance;
            if (nextCells.size() >= settings_.maxResidentCells) {
                ++skipped;
                continue;
            }
            const auto old = cells_.find(key);
            if (old != cells_.end()) {
                const uint32_t count = static_cast<uint32_t>(old->second.size());
                if (count > settings_.maxResidentInstances ||
                    residentPlacements + count > settings_.maxResidentInstances) {
                    ++skipped;
                    continue;
                }
                nextCells.emplace(key, std::move(old->second));
                residentPlacements += count;
                continue;
            }
            std::vector<Grove::Placement> generatedPlacements = GeneratePlanetGroveCell(
                 definition_, frame_, recipe_, variantCount_, key, nullptr, nullptr, settings_.placement);
            ++generated;
            const uint32_t count = static_cast<uint32_t>(generatedPlacements.size());
            if (count > settings_.maxResidentInstances ||
                residentPlacements + count > settings_.maxResidentInstances) {
                ++skipped;
                continue;
            }
            nextCells.emplace(key, std::move(generatedPlacements));
            residentPlacements += count;
            ++loaded;
        }

        uint32_t unloaded = 0;
        for (const auto& [key, placements] : cells_) {
            (void)placements;
            if (nextCells.find(key) == nextCells.end()) ++unloaded;
        }
        cells_ = std::move(nextCells);
        residentCells_.clear();
        placements_.clear();
        residentCells_.reserve(cells_.size());
        placements_.reserve(residentPlacements);
        for (const auto& [key, cellPlacements] : cells_) {
            residentCells_.push_back(key);
            placements_.insert(placements_.end(), cellPlacements.begin(), cellPlacements.end());
        }
        stats_.async = false;
        stats_.residentCells = static_cast<uint32_t>(cells_.size());
        stats_.loadedCells = loaded;
        stats_.unloadedCells = unloaded;
        stats_.generatedCells += generated;
        stats_.skippedCells = skipped;
        stats_.placements = static_cast<uint32_t>(placements_.size());
        placementsSignature_ = PlacementSignature(placements_);
        stats_.terrainGating = terrainGating_;
        stats_.terrainResidentChunks = static_cast<uint32_t>(terrainResident_.size());
        stats_.serial++;
        return true;
    }

    void PlanetGroveScatterStreamer::Invalidate() {
        ++epoch_;
        cells_.clear();
        residentCells_.clear();
        placements_.clear();
        placementsSignature_ = PlacementSignature(placements_);
        if (async_) {
            std::lock_guard<std::mutex> lock(async_->mutex);
            async_->queue.clear();
            async_->scheduled.clear();
            async_->completed.clear();
        }
        stats_ = {};
        stats_.async = settings_.async;
        stats_.terrainGating = terrainGating_;
        stats_.terrainResidentChunks = static_cast<uint32_t>(terrainResident_.size());
        stats_.serial++;
    }

    void PlanetGroveScatterStreamer::Clear() {
        Invalidate();
    }

    void PlanetGroveScatterStreamer::Shutdown() {
        if (shutdown_) return;
        StopWorkers();
        cells_.clear();
        residentCells_.clear();
        placements_.clear();
        placementsSignature_ = PlacementSignature(placements_);
        terrainResident_.clear();
        terrainStreamRevision_ = 0;
        stats_ = {};
        stats_.async = settings_.async;
        stats_.terrainGating = terrainGating_;
        stats_.serial++;
        shutdown_ = true;
    }

    bool PlanetGroveScatterStreamer::Pending() const {
        if (!async_) return false;
        std::lock_guard<std::mutex> lock(async_->mutex);
        return !async_->queue.empty() || async_->active > 0 || !async_->completed.empty();
    }

    void PlanetGroveScatterStreamer::SetProviderId(std::string providerId) {
        providerId_ = providerId.empty() ? recipe_.id : std::move(providerId);
    }

    bool PlanetGroveScatterStreamer::SyncToVegetation(Grove::Vegetation& vegetation,
                                                       std::string* error) const {
        return vegetation.ReplaceProviderPlacements(providerId_, placements_, error);
    }

    std::string PlanetGroveProviderId(PlanetId planetId, std::string_view recipeId) {
        uint64_t hash = 14695981039346656037ULL;
        for (const unsigned char ch : recipeId) {
            hash ^= ch;
            hash *= 1099511628211ULL;
        }
        static constexpr char Hex[] = "0123456789abcdef";
        std::string out = "pg_" + std::to_string(planetId) + "_";
        out.reserve(out.size() + 16);
        for (int shift = 60; shift >= 0; shift -= 4)
            out.push_back(Hex[(hash >> shift) & 0xFull]);
        return out;
    }

    PlanetGroveScatterCoordinator::PlanetGroveScatterCoordinator() = default;

    PlanetGroveScatterCoordinator::~PlanetGroveScatterCoordinator() {
        Shutdown();
    }

    bool PlanetGroveScatterCoordinator::InsertPlanetLayer(
        const PlanetDefinition& definition, const PlanetReferenceFrame& frame,
        const Grove::ScatterRecipe& recipe, std::size_t variantCount,
        const PlanetGroveScatterStreamingSettings& settings, std::string* error) {
        if (definition.id == InvalidPlanetId) {
            if (error) *error = "planet Grove coordinator requires a nonzero planet id";
            return false;
        }
        std::string validationError;
        if (!definition.Validate(&validationError)) {
            if (error) *error = validationError;
            return false;
        }
        if (!Grove::ValidateScatterRecipe(recipe, &validationError)) {
            if (error) *error = validationError;
            return false;
        }
        if (variantCount == 0) {
            if (error) *error = "planet Grove coordinator requires at least one variant";
            return false;
        }
        if (!ValidatePlanetGrovePlacementSettings(settings.placement, error)) return false;
        LayerEntry entry;
        entry.providerId = PlanetGroveProviderId(definition.id, recipe.id);
        entry.streamer = std::make_unique<PlanetGroveScatterStreamer>(
            definition, frame, recipe, variantCount, settings);
        entry.streamer->SetProviderId(entry.providerId);
        if (settings.requireResidentTerrain) entry.streamer->SetTerrainResidencyGating(true);
        auto& planet = planets_[definition.id];
        auto existing = planet.layers.find(recipe.id);
        if (existing != planet.layers.end()) {
            if (existing->second.streamer) existing->second.streamer->Shutdown();
            existing->second = std::move(entry);
        } else {
            planet.layers.emplace(recipe.id, std::move(entry));
        }
        return true;
    }

    bool PlanetGroveScatterCoordinator::AddPlanet(
        const PlanetDefinition& definition, const PlanetReferenceFrame& frame,
        const Grove::ScatterRecipe& recipe, std::size_t variantCount,
        const PlanetGroveScatterStreamingSettings& settings, std::string* error) {
        if (error) error->clear();
        if (definition.id != InvalidPlanetId && planets_.find(definition.id) != planets_.end()) {
            if (error) *error = "planet Grove coordinator already contains planet " +
                std::to_string(definition.id);
            return false;
        }
        return InsertPlanetLayer(definition, frame, recipe, variantCount, settings, error);
    }

    bool PlanetGroveScatterCoordinator::AddPlanetLayer(
        const PlanetDefinition& definition, const PlanetReferenceFrame& frame,
        const Grove::ScatterRecipe& recipe, std::size_t variantCount,
        const PlanetGroveScatterStreamingSettings& settings, std::string* error) {
        if (error) error->clear();
        return InsertPlanetLayer(definition, frame, recipe, variantCount, settings, error);
    }

    bool PlanetGroveScatterCoordinator::RemovePlanet(
        PlanetId planetId, Grove::Vegetation* vegetation, std::string* error) {
        if (error) error->clear();
        const auto it = planets_.find(planetId);
        if (it == planets_.end()) return true;
        if (vegetation) {
            for (const auto& [recipeId, entry] : it->second.layers) {
                (void)recipeId;
                std::string localError;
                if (!vegetation->RemoveProviderPlacements(entry.providerId, &localError)) {
                    if (error) *error = localError;
                    return false;
                }
            }
        }
        for (auto& [recipeId, entry] : it->second.layers) {
            (void)recipeId;
            if (entry.streamer) entry.streamer->Shutdown();
        }
        planets_.erase(it);
        return true;
    }

    bool PlanetGroveScatterCoordinator::RemovePlanetLayer(
        PlanetId planetId, std::string_view recipeId, Grove::Vegetation* vegetation,
        std::string* error) {
        if (error) error->clear();
        const auto planet = planets_.find(planetId);
        if (planet == planets_.end()) return true;
        const auto layer = planet->second.layers.find(std::string(recipeId));
        if (layer == planet->second.layers.end()) return true;
        if (vegetation && !vegetation->RemoveProviderPlacements(layer->second.providerId, error))
            return false;
        if (layer->second.streamer) layer->second.streamer->Shutdown();
        planet->second.layers.erase(layer);
        if (planet->second.layers.empty()) planets_.erase(planet);
        return true;
    }

    bool PlanetGroveScatterCoordinator::Update(glm::dvec3 cameraWorldPosition, std::string* error) {
        if (error) error->clear();
        for (auto& [planetId, planet] : planets_) {
            for (auto& [recipeId, entry] : planet.layers) {
                std::string localError;
                if (!entry.streamer || !entry.streamer->Update(cameraWorldPosition, &localError)) {
                    if (error) *error = "planet " + std::to_string(planetId) +
                        " recipe '" + recipeId + "' Grove scatter update failed: " + localError;
                    return false;
                }
            }
        }
        return true;
    }

    void PlanetGroveScatterCoordinator::ApplyTerrainResidencyEvent(
        const PlanetChunkResidencyEvent& event) {
        const auto planet = planets_.find(event.key.planetId);
        if (planet == planets_.end()) return;
        for (auto& [recipeId, entry] : planet->second.layers) {
            (void)recipeId;
            if (entry.streamer && entry.streamer->TerrainResidencyGatingEnabled())
                entry.streamer->ApplyTerrainResidencyEvent(event);
        }
    }

    void PlanetGroveScatterCoordinator::ReplaceTerrainResidency(
        PlanetId planetId, const std::vector<PlanetChunkKey>& keys, uint64_t streamRevision) {
        const auto planet = planets_.find(planetId);
        if (planet == planets_.end()) return;
        for (auto& [recipeId, entry] : planet->second.layers) {
            (void)recipeId;
            if (entry.streamer)
                entry.streamer->ReplaceTerrainResidency(keys, streamRevision);
        }
    }

    bool PlanetGroveScatterCoordinator::SyncToVegetation(
        Grove::Vegetation& vegetation, std::string* error) const {
        if (error) error->clear();
        for (const auto& [planetId, planet] : planets_) {
            for (const auto& [recipeId, entry] : planet.layers) {
                if (!entry.streamer) continue;
                const uint64_t signature = entry.streamer->PlacementsSignature();
                if (entry.synced && signature == entry.syncedSignature) continue;
                std::string localError;
                if (!entry.streamer->SyncToVegetation(vegetation, &localError)) {
                    if (error) *error = "planet " + std::to_string(planetId) +
                        " recipe '" + recipeId + "' Grove provider sync failed: " + localError;
                    return false;
                }
                entry.syncedSignature = signature;
                entry.synced = true;
            }
        }
        return true;
    }

    void PlanetGroveScatterCoordinator::Invalidate() {
        for (auto& [planetId, planet] : planets_) {
            (void)planetId;
            for (auto& [recipeId, entry] : planet.layers) {
                (void)recipeId;
                if (entry.streamer) entry.streamer->Invalidate();
            }
        }
    }

    void PlanetGroveScatterCoordinator::Clear() {
        for (auto& [planetId, planet] : planets_) {
            (void)planetId;
            for (auto& [recipeId, entry] : planet.layers) {
                (void)recipeId;
                if (entry.streamer) entry.streamer->Clear();
            }
        }
    }

    void PlanetGroveScatterCoordinator::Shutdown() {
        for (auto& [planetId, planet] : planets_) {
            (void)planetId;
            for (auto& [recipeId, entry] : planet.layers) {
                (void)recipeId;
                if (entry.streamer) entry.streamer->Shutdown();
            }
        }
        planets_.clear();
    }

    bool PlanetGroveScatterCoordinator::Pending() const {
        for (const auto& [planetId, planet] : planets_) {
            (void)planetId;
            for (const auto& [recipeId, entry] : planet.layers) {
                (void)recipeId;
                if (entry.streamer && entry.streamer->Pending()) return true;
            }
        }
        return false;
    }

    bool PlanetGroveScatterCoordinator::HasPlanet(PlanetId planetId) const {
        const auto it = planets_.find(planetId);
        return it != planets_.end() && !it->second.layers.empty();
    }

    bool PlanetGroveScatterCoordinator::HasPlanetLayer(
        PlanetId planetId, std::string_view recipeId) const {
        const auto planet = planets_.find(planetId);
        return planet != planets_.end() &&
            planet->second.layers.find(std::string(recipeId)) != planet->second.layers.end();
    }

    std::size_t PlanetGroveScatterCoordinator::PlanetLayerCount() const {
        std::size_t count = 0;
        for (const auto& [planetId, planet] : planets_) {
            (void)planetId;
            count += planet.layers.size();
        }
        return count;
    }

    const PlanetGroveScatterStreamer* PlanetGroveScatterCoordinator::FindPlanet(
        PlanetId planetId) const {
        const auto it = planets_.find(planetId);
        if (it == planets_.end() || it->second.layers.empty()) return nullptr;
        return it->second.layers.begin()->second.streamer.get();
    }

    const PlanetGroveScatterStreamer* PlanetGroveScatterCoordinator::FindPlanetLayer(
        PlanetId planetId, std::string_view recipeId) const {
        const auto planet = planets_.find(planetId);
        if (planet == planets_.end()) return nullptr;
        const auto layer = planet->second.layers.find(std::string(recipeId));
        return layer == planet->second.layers.end() ? nullptr : layer->second.streamer.get();
    }

    std::string PlanetGroveScatterCoordinator::ProviderIdForPlanet(PlanetId planetId) const {
        const auto planet = planets_.find(planetId);
        if (planet == planets_.end() || planet->second.layers.empty()) return {};
        return planet->second.layers.begin()->second.providerId;
    }

} // namespace Crescendo

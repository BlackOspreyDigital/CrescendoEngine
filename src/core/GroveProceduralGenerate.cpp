#include <crescendo/GroveProcedural.hpp>

#include "IO/VirtualFileSystem.hpp"
#include "modules/gltf/GroveModel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace Crescendo::Grove {
namespace {

constexpr double Pi = glm::pi<double>();
constexpr double TwoPi = glm::two_pi<double>();

double Clamp01(double value) { return std::clamp(value, 0.0, 1.0); }

uint64_t Mix(uint64_t key) {
    key = (key ^ (key >> 30)) * 0xbf58476d1ce4e5b9ULL;
    key = (key ^ (key >> 27)) * 0x94d049bb133111ebULL;
    return key ^ (key >> 31);
}

uint64_t Key(std::string_view id) {
    uint64_t value = 14695981039346656037ULL;
    for (const unsigned char c : id) value = (value ^ c) * 1099511628211ULL;
    return Mix(value);
}

class Rng {
public:
    explicit Rng(uint64_t seed) : state(seed) {}
    uint64_t Next() { return Mix(state += 0x9e3779b97f4a7c15ULL); }
    double Unit() { return static_cast<double>(Next() >> 11) * 0x1p-53; }
    double Range(double lo, double hi) { return lo + (hi - lo) * Unit(); }
    uint32_t Count(uint32_t lo, uint32_t hi) {
        if (hi <= lo) return lo;
        return lo + static_cast<uint32_t>((Next() >> 32) % (uint64_t(hi - lo) + 1));
    }
private:
    uint64_t state;
};

struct Frame {
    glm::dvec3 p{0.0};
    glm::dvec3 x{1.0, 0.0, 0.0};
    glm::dvec3 y{0.0, 1.0, 0.0};
    glm::dvec3 z{0.0, 0.0, 1.0};
};

Frame FrameFromTangent(glm::dvec3 tangent, glm::dvec3 hintX) {
    tangent = glm::length(tangent) > 1e-12 ? glm::normalize(tangent) : glm::dvec3(0.0, 1.0, 0.0);
    hintX -= tangent * glm::dot(hintX, tangent);
    if (glm::length(hintX) < 1e-7) {
        const glm::dvec3 fallback = std::abs(tangent.z) < 0.9 ? glm::dvec3(0.0, 0.0, 1.0) : glm::dvec3(1.0, 0.0, 0.0);
        hintX = fallback - tangent * glm::dot(fallback, tangent);
    }
    hintX = glm::normalize(hintX);
    const glm::dvec3 z = glm::cross(hintX, tangent);
    return {glm::dvec3(0.0), hintX, tangent, glm::normalize(z)};
}

glm::dmat4 FrameMatrix(const Frame& frame, glm::dvec3 origin) {
    return glm::dmat4{
        glm::dvec4(frame.x, 0.0),
        glm::dvec4(frame.y, 0.0),
        glm::dvec4(frame.z, 0.0),
        glm::dvec4(origin, 1.0),
    };
}

glm::dvec3 XformPoint(const glm::dmat4& matrix, const glm::dvec3& point) {
    return glm::dvec3(matrix * glm::dvec4(point, 1.0));
}

glm::dmat4 RotationDegrees(const glm::dvec3& degrees) {
    const double x = glm::radians(degrees.x);
    const double y = glm::radians(degrees.y);
    const double z = glm::radians(degrees.z);
    glm::dmat4 result(1.0);
    result = glm::rotate(result, z, glm::dvec3(0.0, 0.0, 1.0));
    result = glm::rotate(result, y, glm::dvec3(0.0, 1.0, 0.0));
    result = glm::rotate(result, x, glm::dvec3(1.0, 0.0, 0.0));
    return result;
}

struct CurveSampler {
    std::array<double, 65> cdf{};
    double total = 0.0;

    explicit CurveSampler(const DistributionCurve& curve) {
        cdf[0] = 0.0;
        double previous = std::max(0.0, curve.Evaluate(0.0));
        for (std::size_t i = 1; i < cdf.size(); ++i) {
            const double current = std::max(0.0, curve.Evaluate(static_cast<double>(i) / 64.0));
            cdf[i] = cdf[i - 1] + 0.5 * (previous + current);
            previous = current;
        }
        total = cdf.back();
    }

    double Sample(double u) const {
        const double target = Clamp01(u) * (total > 1e-8 ? total : 1.0);
        if (total <= 1e-8) return Clamp01(u);
        for (std::size_t i = 1; i < cdf.size(); ++i) {
            if (target <= cdf[i]) {
                const double span = cdf[i] - cdf[i - 1];
                const double local = span > 1e-12 ? (target - cdf[i - 1]) / span : 0.0;
                return Clamp01((static_cast<double>(i - 1) + local) / 64.0);
            }
        }
        return 1.0;
    }
};

struct StemSample {
    Frame frame;
    double t = 0.0;
    double radius = 0.0;
    double wind = 0.0;
};

struct PlacementCandidate {
    uint32_t index = 0;
    double t = 0.0;
    double azimuthDeg = 0.0;
    double angleDeg = 0.0;
    double scale = 1.0;
    double rollDeg = 0.0;
    double length = 1.0;
    double significance = 0.0;
    uint64_t seed = 0;
    double lengthScale = 1.0;
    double radiusScale = 1.0;
    double angleScale = 1.0;
    uint32_t whorl = 0;
    bool whorlStart = false;
};

struct LoadedMeshSource {
    SourceModel model;
    Bounds bounds;
    bool boundsValid = false;
};

Bounds ExpandBounds(Bounds bounds, const glm::vec3& point) {
    bounds.min = glm::min(bounds.min, point);
    bounds.max = glm::max(bounds.max, point);
    return bounds;
}

Bounds EmptyBounds() {
    constexpr float max = std::numeric_limits<float>::max();
    return {{max, max, max}, {-max, -max, -max}};
}

bool BoundsValid(const Bounds& bounds) {
    return bounds.min.x <= bounds.max.x && bounds.min.y <= bounds.max.y && bounds.min.z <= bounds.max.z;
}

StemSample SampleStem(const std::vector<StemSample>& samples, double t) {
    if (samples.empty()) return {};
    if (samples.size() == 1) return samples.front();
    t = Clamp01(t);
    const double scaled = t * static_cast<double>(samples.size() - 1);
    const std::size_t index = std::min(samples.size() - 2, static_cast<std::size_t>(std::floor(scaled)));
    const double u = scaled - static_cast<double>(index);
    const auto& a = samples[index];
    const auto& b = samples[index + 1];
    const glm::dvec3 tangent = glm::normalize(glm::mix(a.frame.y, b.frame.y, u));
    const glm::dvec3 hintX = glm::mix(a.frame.x, b.frame.x, u);
    Frame frame = FrameFromTangent(tangent, hintX);
    frame.p = glm::mix(a.frame.p, b.frame.p, u);
    return {frame, glm::mix(a.t, b.t, u), glm::mix(a.radius, b.radius, u), glm::mix(a.wind, b.wind, u)};
}

uint32_t RadialForLod(const ProceduralGroup& group, const ProceduralLodPolicy& policy, uint32_t lod) {
    if (lod == 0) return group.radialResolution;
    return std::max(policy.minRadial[lod], group.radialResolution > 2u * lod ? group.radialResolution - 2u * lod : 0u);
}

uint32_t LongitudinalForLod(const ProceduralGroup& group, const ProceduralLodPolicy& policy, uint32_t lod) {
    if (lod == 0) return group.longitudinalResolution;
    return std::max(policy.minLongitudinal[lod],
                    group.longitudinalResolution > lod ? group.longitudinalResolution - lod : 0u);
}

class Generator {
public:
    Generator(const ProceduralTreeDefinition& definition, uint32_t variantIndex, uint32_t lodIndex)
        : definition(definition), variant(variantIndex), lod(lodIndex), policy(definition.lod),
          maxInstances(std::min(definition.budget.maxInstances, MaxProceduralInstances)),
          maxVertices(std::min(definition.budget.maxVertices, static_cast<uint32_t>(MaxProceduralVertices))),
          maxTriangles(std::min(definition.budget.maxTriangles, MaxProceduralTriangles)),
          maxDepth(std::min(definition.budget.maxDepth, MaxProceduralDepth)) {
        for (const auto& material : definition.materials) {
            materialIndex.emplace(material.id, materialIndex.size());
            batches.emplace_back();
            batches.back().material = material.id;
        }
        std::map<std::string, const ProceduralGroup*> byId;
        for (const auto& group : definition.groups) byId.emplace(group.id, &group);
        for (const auto& group : definition.groups) {
            if (group.kind != ProceduralGroupKind::Tree) children[byId.find(group.parent)->second].push_back(&group);
        }
        for (const auto& group : definition.groups) {
            if (group.kind == ProceduralGroupKind::Tree) tree = &group;
        }
        output.bounds = EmptyBounds();
        const uint64_t variantBase = Mix(Mix(definition.seed ^ Key(definition.id)) ^ Mix(uint64_t(variant) + 1));
        treeSeed = variantBase;
    }

    ProceduralLodResult Run() {
        std::string error;
        if (!definition.Validate(&error)) return {std::nullopt, error};
        if (variant >= definition.variants) return {std::nullopt, "variant index is out of range"};
        if (lod >= definition.lod.count || lod >= MaxTreeLods) return {std::nullopt, "LOD index is out of range"};
        if (!tree) return {std::nullopt, "tree group is missing"};
        for (const auto* child : children[tree]) {
            if (!child->enabled) continue;
            GenerateTreeChild(*child, 1);
            if (!failure.empty()) return {std::nullopt, failure};
        }
        if (!BoundsValid(output.bounds)) return {std::nullopt, "procedural generation produced no geometry"};
        BuildCanopyAndGroundOverlay();
        BuildFinalMeshes();
        warnings = ComputeWarnings();
        return {std::move(output), {}, warnings};
    }

private:
    const ProceduralTreeDefinition& definition;
    uint32_t variant = 0;
    uint32_t lod = 0;
    const ProceduralLodPolicy& policy;
    uint32_t maxInstances = 0;
    uint32_t maxVertices = 0;
    uint32_t maxTriangles = 0;
    uint32_t maxDepth = 0;
    const ProceduralGroup* tree = nullptr;
    uint64_t treeSeed = 0;
    std::map<const ProceduralGroup*, std::vector<const ProceduralGroup*>> children;
    std::map<std::string, std::size_t> materialIndex;
    std::vector<ProceduralMeshData> batches;
    ProceduralLodData output;
    std::map<std::string, Bounds> groupBounds;
    std::map<std::string, ProceduralGroupStats> groupStats;
    std::map<std::string, uint32_t> foliageRegionCards;
    std::vector<ProceduralDebugMarker> debugMarkers;
    std::vector<ProceduralOverlayLine> overlayLines;
    std::vector<ProceduralBranchIdentity> branchIdentities;
    double foliageArea = 0.0;
    std::set<std::string> activeGroups;
    std::map<std::string, LoadedMeshSource> meshCache;
    std::map<std::string, FoliageAtlas> foliageAtlasCache;
    std::string failure;
    std::vector<std::string> warnings;
    uint32_t generatedInstances = 0;
    uint32_t generatedDepth = 0;
    uint32_t generatedBranchInstances = 0;
    uint32_t generatedFoliageCards = 0;

    bool Fail(std::string message) {
        if (failure.empty()) failure = std::move(message);
        return false;
    }

    bool AddInstance(const ProceduralGroup& group, bool foliageCard = false) {
        if (generatedInstances >= maxInstances) {
            return Fail("generation exceeds max_instances budget (" + std::to_string(maxInstances) + ")");
        }
        ++generatedInstances;
        activeGroups.insert(group.id);
        auto& stats = groupStats[group.id];
        ++stats.instances;
        stats.foliage = group.kind == ProceduralGroupKind::Foliage || group.kind == ProceduralGroupKind::GroundClump;
        stats.stem = group.kind == ProceduralGroupKind::Trunk || group.kind == ProceduralGroupKind::Branch ||
                     group.kind == ProceduralGroupKind::Twig || group.kind == ProceduralGroupKind::Root ||
                     group.kind == ProceduralGroupKind::MultiStem;
        if (foliageCard) {
            ++stats.foliageCards;
            ++generatedFoliageCards;
        } else if (stats.stem) {
            ++generatedBranchInstances;
        }
        return true;
    }

    const FoliageAtlas* LoadFoliageAtlasForGroup(const ProceduralGroup& group) {
        if (group.foliageAtlas.empty()) return nullptr;
        auto& vfs = VirtualFileSystem::Get();
        std::string resolveError;
        const auto canonical = vfs.CanonicalProjectReference(group.foliageAtlas, &resolveError);
        const std::string key = canonical.empty() ? group.foliageAtlas : canonical;
        auto found = foliageAtlasCache.find(key);
        if (found == foliageAtlasCache.end()) {
            auto loaded = LoadFoliageAtlas(group.foliageAtlas);
            if (!loaded) {
                Fail("foliage atlas '" + group.foliageAtlas + "' for group '" + group.id + "': " + loaded.error);
                return nullptr;
            }
            found = foliageAtlasCache.emplace(key, std::move(*loaded.atlas)).first;
        }
        return &found->second;
    }

    bool CheckGeometryDelta(std::size_t addedVertices, std::size_t addedIndices) {
        if (output.stats.vertices + addedVertices > maxVertices)
            return Fail("generation exceeds max_vertices budget (" + std::to_string(maxVertices) + ")");
        if (output.stats.indices + addedIndices > MaxProceduralIndices ||
            (output.stats.indices + addedIndices) / 3 > maxTriangles)
            return Fail("generation exceeds max_triangles budget (" + std::to_string(maxTriangles) + ")");
        return true;
    }

    bool AppendGeometry(const std::string& groupId, const std::string& material,
                        std::vector<MeshVertex>& vertices, std::vector<uint32_t>& indices) {
        if (vertices.empty() || indices.empty()) return true;
        if (!CheckGeometryDelta(vertices.size(), indices.size())) return false;
        const auto it = materialIndex.find(material);
        if (it == materialIndex.end()) return Fail("unknown material '" + material + "'");
        auto& target = batches[it->second];
        const uint32_t base = static_cast<uint32_t>(target.vertices.size());
        const uint32_t firstIndex = static_cast<uint32_t>(target.indices.size());
        target.vertices.insert(target.vertices.end(), vertices.begin(), vertices.end());
        target.indices.reserve(target.indices.size() + indices.size());
        for (const uint32_t index : indices) target.indices.push_back(base + index);
        if (!target.groupRanges.empty()) {
            auto& last = target.groupRanges.back();
            if (last.group == groupId && last.firstIndex + last.indexCount == firstIndex &&
                last.baseVertex + last.vertexCount == base) {
                last.indexCount += static_cast<uint32_t>(indices.size());
                last.vertexCount += static_cast<uint32_t>(vertices.size());
            } else {
                target.groupRanges.push_back({groupId, firstIndex, static_cast<uint32_t>(indices.size()),
                                              base, static_cast<uint32_t>(vertices.size())});
            }
        } else {
            target.groupRanges.push_back({groupId, firstIndex, static_cast<uint32_t>(indices.size()),
                                          base, static_cast<uint32_t>(vertices.size())});
        }
        auto& stats = groupStats[groupId];
        stats.vertices += vertices.size();
        stats.triangles += indices.size() / 3;
        auto boundsIt = groupBounds.emplace(groupId, EmptyBounds()).first;
        for (const auto& vertex : vertices) {
            output.bounds = ExpandBounds(output.bounds, vertex.position);
            boundsIt->second = ExpandBounds(boundsIt->second, vertex.position);
        }
        output.stats.vertices += vertices.size();
        output.stats.indices += indices.size();
        output.stats.triangles = output.stats.indices / 3;
        return true;
    }

    double RadiusAt(const ProceduralGroup& group, double radiusScale, double t) const {
        const double base = group.baseRadius * radiusScale;
        const double tip = group.tipRadius * radiusScale;
        const double factor = std::pow(Clamp01(1.0 - t), std::max(0.1, group.taper));
        return std::max(0.0, tip + (base - tip) * factor);
    }

    std::vector<StemSample> BuildStemSamples(const ProceduralGroup& group, const glm::dmat4& anchor,
                                             uint64_t instanceSeed, double radiusScale, double length) {
        Rng rng(Mix(instanceSeed ^ 0x9b7f73c5d1a4e203ULL));
        const uint32_t segments = LongitudinalForLod(group, policy, lod);
        const double bendAmount = length * group.curvature * 0.35;
        const double bendAngle = rng.Range(0.0, TwoPi);
        const double bendX = bendAmount * std::cos(bendAngle);
        const double bendZ = bendAmount * std::sin(bendAngle);
        const double noiseAmount = length * group.directionalNoise * 0.12;
        const double noiseAngle = rng.Range(0.0, TwoPi);
        const double noiseFreq = rng.Range(1.0, 4.0);
        const double noisePhase = rng.Range(0.0, TwoPi);
        const glm::dvec3 anchorHint = glm::normalize(glm::dvec3(anchor[0]));

        std::vector<glm::dvec3> points;
        points.reserve(segments + 1);
        for (uint32_t i = 0; i <= segments; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(segments);
            const double envelope = std::sin(Pi * t);
            const double wobble = envelope * noiseAmount;
            const glm::dvec3 local{
                bendX * t * t + wobble * std::cos(noiseAngle) * std::sin(noiseFreq * Pi * t + noisePhase),
                length * t,
                bendZ * t * t + wobble * std::sin(noiseAngle) * std::sin(noiseFreq * Pi * t + noisePhase),
            };
            glm::dvec3 point = XformPoint(anchor, local);
            point.z -= group.gravity * length * t * t;
            if (group.kind == ProceduralGroupKind::Root) {
                // Keep the root centerline above the ground while preserving its
                // cross-section. Clamping the centerline to z=0 collapses lower
                // rings into coplanar strips and reverses triangle winding.
                point.z = std::max(point.z, RadiusAt(group, radiusScale, t) * 0.5);
            } else {
                point.z = std::max(0.0, point.z);
            }
            points.push_back(point);
        }

        std::vector<StemSample> samples;
        samples.reserve(points.size());
        glm::dvec3 previousHint = anchorHint;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const glm::dvec3 previous = points[i == 0 ? 0 : i - 1];
            const glm::dvec3 next = points[i + 1 < points.size() ? i + 1 : i];
            const glm::dvec3 tangent = points.size() > 1 ? glm::normalize(next - previous) : glm::dvec3(0.0, 1.0, 0.0);
            Frame frame = FrameFromTangent(tangent, previousHint);
            frame.p = points[i];
            previousHint = frame.x;
            const double t = static_cast<double>(i) / static_cast<double>(segments);
            const double radius = RadiusAt(group, radiusScale, t);
            const double wind = Clamp01(glm::mix(group.windStart, group.windEnd, t));
            samples.push_back({frame, t, radius, wind});
        }
        return samples;
    }

    bool EmitStemMesh(const ProceduralGroup& group, const std::vector<StemSample>& samples, double length, double radiusScale) {
        uint32_t radial = RadialForLod(group, policy, lod);
        // Allocate stem segments according to actual radius; thin twigs do not
        // need the same circumference resolution as a trunk or primary branch.
        if (group.kind == ProceduralGroupKind::Branch || group.kind == ProceduralGroupKind::Twig) {
            const double actualRadius = group.baseRadius * radiusScale;
            if (actualRadius < 0.006) radial = std::min(radial, 3u);
            else if (actualRadius < 0.015) radial = std::min(radial, 4u);
            else if (actualRadius < 0.03) radial = std::min(radial, 5u);
        }
        const uint32_t segments = static_cast<uint32_t>(samples.size() - 1);
        if (radial < 3 || samples.size() < 2) return Fail("stem resolution is invalid");
        std::vector<MeshVertex> vertices;
        std::vector<uint32_t> indices;
        vertices.reserve((segments + 1) * radial + 1);
        indices.reserve(segments * radial * 6 + radial * 3);

        for (uint32_t i = 0; i <= segments; ++i) {
            const StemSample& sample = samples[i];
            const double t = sample.t;
            const double eps = 1e-4;
            const double r0 = RadiusAt(group, radiusScale, std::max(0.0, t - eps));
            const double r1 = RadiusAt(group, radiusScale, std::min(1.0, t + eps));
            const double drds = (r1 - r0) / (2.0 * eps * std::max(length, 1e-5));
            for (uint32_t s = 0; s < radial; ++s) {
                const double angle = TwoPi * static_cast<double>(s) / static_cast<double>(radial);
                const double cs = std::cos(angle);
                const double sn = std::sin(angle);
                const glm::dvec3 radialDir = sample.frame.x * cs + sample.frame.z * sn;
                const glm::dvec3 around = -sample.frame.x * sn + sample.frame.z * cs;
                const glm::dvec3 along = sample.frame.y + radialDir * drds;
                glm::dvec3 normal = glm::cross(along, around);
                if (glm::length(normal) < 1e-9) normal = radialDir;
                normal = glm::normalize(normal);
                glm::dvec3 tangent = along - normal * glm::dot(along, normal);
                if (glm::length(tangent) < 1e-9) tangent = sample.frame.y;
                tangent = glm::normalize(tangent);
                MeshVertex vertex;
                vertex.position = glm::vec3(sample.frame.p + radialDir * sample.radius);
                vertex.position.z = std::max(0.0f, vertex.position.z);
                vertex.normal = glm::vec3(normal);
                vertex.color = glm::vec4(1.0f);
                vertex.tangent = glm::vec4(glm::vec3(tangent), 1.0f);
                vertex.uv0 = {static_cast<float>(s) / static_cast<float>(radial),
                              static_cast<float>(t * length)};
                vertex.windWeight = static_cast<float>(sample.wind);
                vertices.push_back(vertex);
            }
        }
        for (uint32_t i = 0; i < segments; ++i) {
            for (uint32_t s = 0; s < radial; ++s) {
                const uint32_t sNext = (s + 1) % radial;
                const uint32_t a = i * radial + s;
                const uint32_t b = i * radial + sNext;
                const uint32_t c = (i + 1) * radial + s;
                const uint32_t d = (i + 1) * radial + sNext;
                indices.insert(indices.end(), {a, c, b, c, d, b});
            }
        }
        // Close the tip with a small cap.
        const StemSample& tip = samples.back();
        const uint32_t capCenter = static_cast<uint32_t>(vertices.size());
        MeshVertex center;
        center.position = glm::vec3(tip.frame.p);
        center.normal = glm::vec3(tip.frame.y);
        center.color = glm::vec4(1.0f);
        center.tangent = glm::vec4(glm::vec3(tip.frame.x), 1.0f);
        center.uv0 = {0.5f, static_cast<float>(length)};
        center.windWeight = static_cast<float>(tip.wind);
        vertices.push_back(center);
        const uint32_t lastRing = segments * radial;
        for (uint32_t s = 0; s < radial; ++s) {
            const uint32_t sNext = (s + 1) % radial;
            indices.insert(indices.end(), {capCenter, lastRing + sNext, lastRing + s});
        }
        return AppendGeometry(group.id, group.material, vertices, indices);
    }

    void GenerateTreeChild(const ProceduralGroup& group, uint32_t depth) {
        if (!failure.empty() || depth > maxDepth || depth > MaxProceduralDepth) {
            Fail("generation exceeds max_depth budget (" + std::to_string(maxDepth) + ")");
            return;
        }
        generatedDepth = std::max(generatedDepth, depth);
        if (group.kind == ProceduralGroupKind::Trunk) {
            Rng scaleRng(Mix(treeSeed ^ Key(group.id) ^ Mix(group.seed) ^ 0x71a4d3ULL));
            const double scale = scaleRng.Range(group.scaleVariation.min, group.scaleVariation.max);
            Frame trunkFrame;
            trunkFrame.x = glm::dvec3(1.0, 0.0, 0.0);
            trunkFrame.y = glm::dvec3(0.0, 0.0, 1.0);
            trunkFrame.z = glm::dvec3(0.0, -1.0, 0.0);
            const uint64_t seed = Mix(treeSeed ^ Key(group.id) ^ Mix(group.seed));
            GenerateStem(group, FrameMatrix(trunkFrame, glm::dvec3(0.0)), seed, scale, depth);
            return;
        }
        if (group.kind == ProceduralGroupKind::Root) {
            GenerateRootGroup(group, depth);
            return;
        }
        if (group.kind == ProceduralGroupKind::GroundClump) {
            GenerateGroundClump(group, depth);
            return;
        }
        if (group.kind == ProceduralGroupKind::MultiStem) {
            GenerateMultiStemGroup(group, depth);
            return;
        }
        if (group.kind == ProceduralGroupKind::Mesh) {
            Rng countRng(Mix(treeSeed ^ Key(group.id) ^ Mix(group.seed) ^ 0xc2d9ULL));
            const uint32_t count = countRng.Count(static_cast<uint32_t>(group.count.min),
                                                  static_cast<uint32_t>(group.count.max));
            for (uint32_t i = 0; i < count && failure.empty(); ++i) {
                const uint64_t seed = Mix(treeSeed ^ Key(group.id) ^ Mix(group.seed) ^ Mix(uint64_t(i) + 1));
                Rng scaleRng(Mix(seed ^ 0x77c1d2ULL));
                const double chosenScale = scaleRng.Range(group.scaleVariation.min, group.scaleVariation.max);
                Frame frame;
                frame.x = glm::dvec3(1.0, 0.0, 0.0);
                frame.y = glm::dvec3(0.0, 1.0, 0.0);
                frame.z = glm::dvec3(0.0, 0.0, 1.0);
                EmitMeshAttachment(group, FrameMatrix(frame, glm::dvec3(0.0)), seed, chosenScale, true);
            }
            return;
        }
    }

    void AddOverlayLine(const glm::dvec3& start, const glm::dvec3& end, uint8_t kind, const std::string& group) {
        if (overlayLines.size() >= 8192) return;
        if (!std::isfinite(start.x) || !std::isfinite(start.y) || !std::isfinite(start.z) ||
            !std::isfinite(end.x) || !std::isfinite(end.y) || !std::isfinite(end.z)) return;
        overlayLines.push_back({glm::vec3(start), glm::vec3(end), kind, group});
    }

    void AddWhorlRing(const StemSample& parent, const std::string& group) {
        const double radius = std::clamp(parent.radius * 1.8, 0.035, 0.18);
        constexpr uint32_t segments = 8;
        glm::dvec3 previous{};
        for (uint32_t i = 0; i <= segments; ++i) {
            const double angle = TwoPi * static_cast<double>(i) / static_cast<double>(segments);
            const glm::dvec3 point = parent.frame.p +
                (parent.frame.x * std::cos(angle) + parent.frame.z * std::sin(angle)) * radius;
            if (i > 0) AddOverlayLine(previous, point, 2, group);
            previous = point;
        }
    }

    void BuildCanopyAndGroundOverlay() {
        if (definition.canopy.Enabled()) {
            constexpr uint32_t rings = 11;
            constexpr uint32_t segments = 16;
            std::vector<std::vector<glm::dvec3>> ringPoints(rings + 1);
            for (uint32_t ring = 0; ring <= rings; ++ring) {
                const double t = static_cast<double>(ring) / static_cast<double>(rings);
                const double z = definition.canopy.startHeight + definition.canopy.height * t;
                const double r = definition.canopy.RadiusAtHeight(z);
                const auto center = definition.canopy.CenterAtHeight(z);
                if (r <= 1e-5) continue;
                ringPoints[ring].resize(segments + 1);
                for (uint32_t s = 0; s <= segments; ++s) {
                    const double angle = TwoPi * static_cast<double>(s) / static_cast<double>(segments);
                    ringPoints[ring][s] = {center.x + std::cos(angle) * r, center.y + std::sin(angle) * r, z};
                }
                for (uint32_t s = 0; s < segments; ++s)
                    AddOverlayLine(ringPoints[ring][s], ringPoints[ring][s + 1], 0, "canopy");
            }
            for (uint32_t ring = 0; ring < rings; ++ring) {
                if (ringPoints[ring].empty() || ringPoints[ring + 1].empty()) continue;
                for (uint32_t s = 0; s < segments; ++s)
                    AddOverlayLine(ringPoints[ring][s], ringPoints[ring + 1][s], 0, "canopy");
            }
        }
        // Neutral ground-plane grid used by the optional preview overlay.
        const double extent = 6.0;
        for (int i = -6; i <= 6; ++i) {
            const double v = static_cast<double>(i);
            AddOverlayLine({-extent, v, 0.0}, {extent, v, 0.0}, 4, "ground");
            AddOverlayLine({v, -extent, 0.0}, {v, extent, 0.0}, 4, "ground");
        }
    }

    void GenerateMultiStemGroup(const ProceduralGroup& group, uint32_t depth) {
        if (!failure.empty()) return;
        if (depth > maxDepth || depth > MaxProceduralDepth) {
            Fail("generation exceeds max_depth budget (" + std::to_string(maxDepth) + ")");
            return;
        }
        generatedDepth = std::max(generatedDepth, depth);
        Rng layout(Mix(treeSeed ^ Key(group.id) ^ Mix(group.seed) ^ 0x6d756c7469737465ULL));
        const uint32_t count = layout.Count(static_cast<uint32_t>(group.count.min),
                                            static_cast<uint32_t>(group.count.max));
        if (count == 0) return;
        const double globalLean = glm::radians(group.leanDirection);
        const glm::dvec3 worldLean(std::cos(globalLean), std::sin(globalLean), 0.0);
        for (uint32_t i = 0; i < count && failure.empty(); ++i) {
            Rng rng(Mix(layout.Next() ^ Mix(uint64_t(i) + 1) ^ 0x6d7374656dULL));
            const double angle = TwoPi * static_cast<double>(i) / static_cast<double>(count) +
                rng.Range(-0.25, 0.25) + group.angularOffset * (Pi / 180.0);
            const glm::dvec3 radial(std::cos(angle), std::sin(angle), 0.0);
            const double radialDistance = group.clumpRadius * std::sqrt(std::clamp(0.2 + 0.8 * rng.Unit(), 0.0, 1.0)) *
                                          (0.6 + 0.4 * group.baseSpread);
            const glm::dvec3 base = radial * radialDistance;
            const glm::dvec3 leanDir = glm::normalize(worldLean * 0.35 + radial * 0.65);
            const glm::dvec3 direction = glm::normalize(glm::dvec3(0.0, 0.0, 1.0) +
                leanDir * (group.baseSpread * 0.45));
            glm::dvec3 hint = glm::cross(direction, radial);
            if (glm::length(hint) < 1e-5) hint = glm::dvec3(1.0, 0.0, 0.0);
            Frame frame = FrameFromTangent(direction, hint);
            frame.p = base;
            const double scale = rng.Range(group.scaleVariation.min, group.scaleVariation.max);
            const uint64_t seed = Mix(treeSeed ^ Key(group.id) ^ Mix(group.seed) ^ Mix(uint64_t(i) + 1) ^ 0x73ca1fULL);
            GenerateStem(group, FrameMatrix(frame, base), seed, scale, depth, 0, 1.0, 1.0, 0, 0.0);
        }
    }

    void GenerateGroundClump(const ProceduralGroup& group, uint32_t depth) {
        if (!failure.empty()) return;
        if (depth > maxDepth || depth > MaxProceduralDepth) {
            Fail("generation exceeds max_depth budget (" + std::to_string(maxDepth) + ")");
            return;
        }
        generatedDepth = std::max(generatedDepth, depth);
        Rng layout(Mix(treeSeed ^ Key(group.id) ^ Mix(group.seed) ^ 0x67726f756e64ULL));
        const uint32_t requested = layout.Count(static_cast<uint32_t>(group.count.min),
                                                static_cast<uint32_t>(group.count.max));
        if (requested == 0) return;
        uint32_t count = requested;
        if (lod > 0 && requested > 1) {
            count = std::max(1u, static_cast<uint32_t>(std::ceil(
                policy.foliageRetain[lod] * static_cast<double>(requested))));
        }
        const FoliageAtlas* atlas = nullptr;
        if (group.texturedCards && !group.foliageAtlas.empty()) {
            atlas = LoadFoliageAtlasForGroup(group);
            if (!atlas) return;
        }
        const FoliageCardMode cardMode = EffectiveCardMode(group.cardMode, lod);
        const uint32_t cardSegments = EffectiveFoliageCardSegments(group.cardMode, group.cardSegments, lod);
        const uint32_t cardPlanes = cardMode == FoliageCardMode::TripleCrossedCards ? 3u
            : (cardMode == FoliageCardMode::CrossedCards ? 2u : 1u);
        const bool cardFolded = cardMode == FoliageCardMode::FoldedCard;
        const bool cardBent = cardMode == FoliageCardMode::BentCard || cardFolded;
        const double leanAzimuth = glm::radians(group.leanDirection);
        const glm::dvec3 worldLean(std::cos(leanAzimuth), std::sin(leanAzimuth), 0.0);
        const glm::dvec3 worldUp(0.0, 0.0, 1.0);
        const uint32_t bladeSegments = lod == 0 ? 2u : 1u;
        for (uint32_t i = 0; i < count && failure.empty(); ++i) {
            const uint32_t sourceIndex = requested == count ? i
                : std::min(requested - 1, static_cast<uint32_t>(std::llround(
                    static_cast<double>(i) * static_cast<double>(requested - 1) /
                    static_cast<double>(std::max(1u, count - 1)))));
            const uint64_t bladeSeed = Mix(treeSeed ^ Key(group.id) ^ Mix(group.seed) ^
                                           Mix(uint64_t(sourceIndex) + 1) ^ 0x626c616465ULL);
            Rng rng(Mix(bladeSeed ^ 0x1eaf5eedULL));
            double shapeRadius = 0.9;
            double shapeHeight = 1.0;
            double shapeSpread = 0.7;
            switch (group.clumpShape) {
                case GroundClumpShape::Cluster: break;
                case GroundClumpShape::Tuft: shapeRadius = 0.38; shapeHeight = 1.15; shapeSpread = 0.35; break;
                case GroundClumpShape::Tall: shapeRadius = 0.42; shapeHeight = 1.35; shapeSpread = 0.32; break;
                case GroundClumpShape::Spreading: shapeRadius = 1.0; shapeHeight = 0.78; shapeSpread = 1.25; break;
                case GroundClumpShape::Fan: shapeRadius = 0.95; shapeHeight = 0.95; shapeSpread = 0.80; break;
            }
            double angle = rng.Range(0.0, TwoPi);
            const double regularAngle = TwoPi * static_cast<double>(sourceIndex) / static_cast<double>(requested);
            angle = glm::mix(angle, regularAngle, Clamp01(group.radialArrangement));
            if (group.clumpShape == GroundClumpShape::Fan) {
                const double centered = (static_cast<double>(sourceIndex) + 0.5) /
                    static_cast<double>(requested) - 0.5;
                angle = glm::radians(group.leanDirection) + centered * glm::radians(130.0) +
                        rng.Range(-0.08, 0.08);
            }
            const double radialDistance = group.clumpRadius * shapeRadius *
                std::sqrt(std::clamp(0.08 + 0.92 * rng.Unit(), 0.0, 1.0));
            const glm::dvec3 radial(std::cos(angle), std::sin(angle), 0.0);
            const glm::dvec3 base = radial * radialDistance;
            const glm::dvec3 leanDir = glm::length(worldLean + radial * (group.clumpShape == GroundClumpShape::Spreading ? 0.9 : 0.35)) > 1e-5
                ? glm::normalize(worldLean * 0.75 + radial * (group.clumpShape == GroundClumpShape::Spreading ? 0.9 : 0.35))
                : worldLean;
            const double heightFactor = std::max(0.15, 1.0 - group.heightVariation * 0.35 +
                group.heightVariation * 0.7 * rng.Unit());
            const double bladeHeight = std::clamp(rng.Range(group.bladeHeight.min, group.bladeHeight.max) *
                                                  shapeHeight * heightFactor, 0.02, 20.0);
            const double bladeWidth = std::clamp(rng.Range(group.bladeWidth.min, group.bladeWidth.max) *
                                                 (0.8 + 0.2 * shapeHeight), 0.005, 5.0);
            const double leanAmount = bladeHeight * group.baseSpread * shapeSpread * (0.35 + 0.45 * rng.Unit());
            const glm::dvec3 up = glm::normalize(worldUp + leanDir * (group.baseSpread * 0.45));
            glm::dvec3 side = glm::cross(up, leanDir);
            if (glm::length(side) < 1e-5) side = glm::cross(up, glm::dvec3(1.0, 0.0, 0.0));
            side = glm::normalize(side);
            const glm::dvec3 bladeBase = base + glm::dvec3(0.0, 0.0, -group.groundEmbedding);
            if (!AddInstance(group, true)) return;
            if (group.texturedCards) {
                const FoliageAtlasRegion* region = nullptr;
                FoliageAtlasUvRect uvRect{0.0, 0.0, 1.0, 1.0};
                double pivotU = group.attachmentPivotU;
                double pivotV = group.attachmentPivotV;
                if (atlas) {
                    region = SelectFoliageAtlasRegion(*atlas, bladeSeed ^ 0x51a7e11ULL);
                    if (!region) {
                        Fail("foliage atlas '" + group.foliageAtlas + "' has no selectable enabled regions");
                        return;
                    }
                    const auto resolvedUv = ResolveFoliageAtlasUv(*atlas, *region);
                    if (!resolvedUv) {
                        Fail("foliage atlas region '" + region->id + "' is too small for its UV inset");
                        return;
                    }
                    uvRect = *resolvedUv;
                    if (!group.overrideAtlasPivot) {
                        pivotU = region->pivotU;
                        pivotV = region->pivotV;
                    }
                }
                ++foliageRegionCards[region ? region->id : std::string("default")];
                std::vector<MeshVertex> vertices;
                std::vector<uint32_t> indices;
                for (uint32_t plane = 0; plane < cardPlanes; ++plane) {
                    const double planeAngle = cardPlanes == 1 ? 0.0
                        : (cardPlanes == 2 ? (plane == 0 ? 0.0 : 90.0) : plane * 60.0);
                    const double a = glm::radians(planeAngle);
                    const glm::dvec3 planeSide = glm::normalize(side * std::cos(a) + glm::cross(up, side) * std::sin(a));
                    const glm::dvec3 planeNormal = glm::normalize(glm::cross(planeSide, up));
                    EmitFoliagePlane(group, bladeBase, planeSide, up, planeNormal, bladeWidth, bladeHeight,
                                     pivotU, pivotV, cardBent ? group.bendAmount : 0.0, group.foldAngle,
                                     cardFolded, cardSegments, false, uvRect,
                                     static_cast<float>(Clamp01(glm::mix(group.windStart, group.windEnd, 0.65) * group.windFlexibility)),
                                     vertices, indices);
                }
                foliageArea += bladeWidth * bladeHeight * static_cast<double>(cardPlanes);
                if (!AppendGeometry(group.id, group.material, vertices, indices)) return;
            } else {
                std::vector<MeshVertex> vertices;
                std::vector<uint32_t> indices;
                vertices.reserve((bladeSegments + 1) * 2);
                indices.reserve(bladeSegments * 6);
                const double curveAmount = group.curvature * bladeHeight * 0.12;
                for (uint32_t row = 0; row <= bladeSegments; ++row) {
                    const double t = static_cast<double>(row) / static_cast<double>(bladeSegments);
                    const glm::dvec3 center = bladeBase + worldUp * (bladeHeight * t) +
                        leanDir * (leanAmount * t * t) + side * (curveAmount * std::sin(Pi * t));
                    const double halfWidth = bladeWidth * (1.0 - 0.78 * t) * 0.5;
                    const glm::dvec3 tangent = glm::normalize(worldUp * bladeHeight +
                        leanDir * (2.0 * leanAmount * t) + side * (curveAmount * Pi * std::cos(Pi * t)));
                    glm::dvec3 normal = glm::cross(side, tangent);
                    if (glm::length(normal) < 1e-8) normal = glm::cross(side, worldUp);
                    normal = glm::normalize(normal);
                    const double wind = Clamp01(glm::mix(group.windStart, group.windEnd, t) * group.windFlexibility);
                    for (uint32_t column = 0; column < 2; ++column) {
                        MeshVertex vertex;
                        vertex.position = glm::vec3(center + side * ((column == 0 ? -1.0 : 1.0) * halfWidth));
                        vertex.normal = glm::vec3(normal);
                        vertex.color = glm::vec4(1.0f);
                        vertex.tangent = glm::vec4(glm::vec3(tangent), 1.0f);
                        vertex.uv0 = {column == 0 ? 0.0f : 1.0f, static_cast<float>(t)};
                        vertex.windWeight = static_cast<float>(wind);
                        vertices.push_back(vertex);
                    }
                }
                for (uint32_t row = 0; row < bladeSegments; ++row) {
                    const uint32_t a = row * 2;
                    const uint32_t b = a + 1;
                    const uint32_t c = a + 2;
                    const uint32_t d = a + 3;
                    indices.insert(indices.end(), {a, b, d, a, d, c});
                }
                foliageArea += bladeWidth * bladeHeight * 0.5;
                if (!AppendGeometry(group.id, group.material, vertices, indices)) return;
            }
            if (overlayLines.size() < 8192) {
                AddOverlayLine(bladeBase, bladeBase + worldUp * 0.05, 3, group.id);
            }
            if (debugMarkers.size() + 2 <= 1024) {
                ProceduralDebugMarker pivotMarker;
                pivotMarker.position = glm::vec3(bladeBase);
                pivotMarker.direction = glm::vec3(worldUp);
                pivotMarker.kind = 0;
                pivotMarker.group = group.id;
                debugMarkers.push_back(std::move(pivotMarker));
                ProceduralDebugMarker normalMarker;
                normalMarker.position = glm::vec3(bladeBase);
                glm::dvec3 bladeNormal = glm::cross(side, up);
                if (glm::length(bladeNormal) < 1e-5) bladeNormal = glm::dvec3(1.0, 0.0, 0.0);
                normalMarker.direction = glm::vec3(glm::normalize(bladeNormal));
                normalMarker.kind = 1;
                normalMarker.group = group.id;
                debugMarkers.push_back(std::move(normalMarker));
            }
        }
    }

    void GenerateRootGroup(const ProceduralGroup& group, uint32_t depth) {
        Rng rng(Mix(treeSeed ^ Key(group.id) ^ Mix(group.seed) ^ 0x2f93ULL));
        const uint32_t count = rng.Count(static_cast<uint32_t>(group.count.min), static_cast<uint32_t>(group.count.max));
        const double phase = rng.Range(0.0, TwoPi);
        for (uint32_t i = 0; i < count && failure.empty(); ++i) {
            const double azimuth = glm::radians(group.azimuth.min) +
                (glm::radians(group.azimuth.max) - glm::radians(group.azimuth.min)) *
                (static_cast<double>(i) + 0.5) / std::max(1u, count);
            const double angle = azimuth + phase;
            const glm::dvec3 radial(std::cos(angle), std::sin(angle), 0.0);
            const glm::dvec3 tangent = glm::normalize(radial - glm::dvec3(0.0, 0.0, 0.16));
            const glm::dvec3 hint = glm::cross(tangent, glm::dvec3(0.0, 0.0, 1.0));
            Frame frame = FrameFromTangent(tangent, glm::length(hint) > 1e-6 ? hint : glm::dvec3(0.0, 1.0, 0.0));
            // Start roots at half their radius so the lower side rests on ground.
            frame.p = glm::dvec3(0.0, 0.0, group.baseRadius * 0.5);
            Rng scaleRng(Mix(rng.Next() ^ Mix(i + 1)));
            const double scale = scaleRng.Range(group.scaleVariation.min, group.scaleVariation.max);
            const uint64_t seed = Mix(treeSeed ^ Key(group.id) ^ Mix(group.seed) ^ Mix(uint64_t(i) + 1));
            GenerateStem(group, FrameMatrix(frame, glm::dvec3(0.0)), seed, scale, depth);
        }
    }

    void GenerateStem(const ProceduralGroup& group, const glm::dmat4& anchor, uint64_t instanceSeed,
                      double totalScale, uint32_t depth, uint32_t forkLevel = 0,
                      double lengthMultiplier = 1.0, double radiusMultiplier = 1.0,
                      uint64_t parentIdentity = 0, double attachT = 0.0) {
        if (!failure.empty()) return;
        if (depth > maxDepth || depth > MaxProceduralDepth) {
            Fail("generation exceeds max_depth budget (" + std::to_string(maxDepth) + ")");
            return;
        }
        generatedDepth = std::max(generatedDepth, depth);
        Rng lengthRng(Mix(instanceSeed ^ 0x4a9e2c3bULL));
        const double length = lengthRng.Range(group.length.min, group.length.max) * totalScale * lengthMultiplier;
        const double radiusScale = totalScale * radiusMultiplier;
        if (!(length > 1e-5)) return;
        if (!AddInstance(group)) return;
        const uint64_t identity = Mix(0x517cc1b727220a95ULL ^ Key(group.id) ^ Mix(instanceSeed) ^
                                      Mix(static_cast<uint64_t>(forkLevel) + 1u));
        if (branchIdentities.size() < static_cast<std::size_t>(maxInstances)) {
            branchIdentities.push_back({identity, parentIdentity, group.id, depth, forkLevel, attachT});
        }
        const auto samples = BuildStemSamples(group, anchor, instanceSeed, radiusScale, length);
        if (!EmitStemMesh(group, samples, length, radiusScale)) return;
        for (std::size_t i = 1; i < samples.size(); ++i)
            AddOverlayLine(samples[i - 1].frame.p, samples[i].frame.p, 1, group.id);

        const auto childIt = children.find(&group);
        if (childIt != children.end()) {
            for (const auto* child : childIt->second) {
                if (!child->enabled || !failure.empty()) continue;
                switch (child->kind) {
                    case ProceduralGroupKind::Branch:
                    case ProceduralGroupKind::Twig:
                        GenerateBranchChildren(*child, samples, instanceSeed, totalScale, depth + 1, identity);
                        break;
                    case ProceduralGroupKind::Foliage:
                        GenerateFoliage(*child, samples, instanceSeed, totalScale, depth + 1);
                        break;
                    case ProceduralGroupKind::Mesh:
                        GenerateMeshChildren(*child, samples, instanceSeed, totalScale, depth + 1);
                        break;
                    default:
                        break;
                }
            }
        }
        if (failure.empty() && (group.kind == ProceduralGroupKind::Branch ||
                                group.kind == ProceduralGroupKind::Twig) &&
            group.forkProbability > 0.0 && forkLevel < group.maxForkDepth && depth < maxDepth) {
            Rng forkRng(Mix(instanceSeed ^ 0x9e3779b97f4a7c15ULL ^ Mix(static_cast<uint64_t>(forkLevel) + 1u)));
            uint32_t forks = forkRng.Unit() < group.forkProbability ? 1u : 0u;
            if (forkRng.Unit() < group.forkProbability * 0.45) ++forks;
            for (uint32_t f = 0; f < forks && failure.empty(); ++f) {
                const double forkT = std::clamp(forkRng.Range(0.52, 0.94), 0.0, 1.0);
                const StemSample forkParent = SampleStem(samples, forkT);
                const double azimuth = forkRng.Range(0.0, TwoPi);
                const glm::dvec3 perpendicular = forkParent.frame.x * std::cos(azimuth) +
                                                  forkParent.frame.z * std::sin(azimuth);
                const double angle = glm::radians(group.forkAngle) *
                    (f == 0 ? 1.0 : forkRng.Range(0.55, 1.0));
                const glm::dvec3 direction = glm::normalize(forkParent.frame.y * std::cos(angle) +
                                                            perpendicular * std::sin(angle) +
                                                            glm::dvec3(0.0, 0.0, group.growthDirection * 0.25));
                Frame forkFrame = FrameFromTangent(direction, perpendicular);
                forkFrame.p = forkParent.frame.p;
                const double forkTotalScale = totalScale * group.childLengthRatio;
                const double forkRadiusMultiplier = group.childLengthRatio > 1e-6
                    ? group.childRadiusRatio / group.childLengthRatio : 1.0;
                const uint64_t forkSeed = Mix(instanceSeed ^ Mix(uint64_t(f) + 1u) ^
                                              Mix(static_cast<uint64_t>(forkLevel) + 1u) ^ 0x7a3c1d5fULL);
                GenerateStem(group, FrameMatrix(forkFrame, forkFrame.p), forkSeed, forkTotalScale,
                             depth + 1, forkLevel + 1, 1.0, forkRadiusMultiplier, identity, forkT);
            }
        }
        if (failure.empty() && group.terminalTwigFormation && group.terminalTwigCount > 0 &&
            group.maxForkDepth > 0 && forkLevel == 0 && depth < maxDepth && !samples.empty()) {
            Rng tipRng(Mix(instanceSeed ^ 0x7465726d696e616cULL));
            const StemSample tip = samples.back();
            for (uint32_t k = 0; k < group.terminalTwigCount && failure.empty(); ++k) {
                const double azimuth = static_cast<double>(k) * TwoPi /
                    static_cast<double>(group.terminalTwigCount) + tipRng.Range(-0.35, 0.35);
                const glm::dvec3 perpendicular = tip.frame.x * std::cos(azimuth) +
                                                  tip.frame.z * std::sin(azimuth);
                const double angle = glm::radians(group.forkAngle) * 0.7;
                const glm::dvec3 direction = glm::normalize(tip.frame.y * std::cos(angle) +
                                                            perpendicular * std::sin(angle));
                Frame tipFrame = FrameFromTangent(direction, perpendicular);
                tipFrame.p = tip.frame.p;
                const uint64_t tipSeed = Mix(instanceSeed ^ Mix(uint64_t(k) + 1u) ^ 0x71f3a9c1ULL);
                const double terminalScale = totalScale * 0.45;
                GenerateStem(group, FrameMatrix(tipFrame, tipFrame.p), tipSeed, terminalScale,
                             depth + 1, group.maxForkDepth, 1.0, group.childRadiusRatio, identity, 1.0);
            }
        }
    }

    std::vector<PlacementCandidate> BuildCandidates(const ProceduralGroup& group, uint64_t parentSeed,
                                                    bool multiplierDensity) {
        std::vector<PlacementCandidate> result;
        const uint64_t groupSeed = Mix(parentSeed ^ Key(group.id) ^ Mix(group.seed));
        Rng layout(Mix(groupSeed ^ 0x83b7d2ULL));
        const uint32_t baseCount = layout.Count(static_cast<uint32_t>(group.count.min),
                                                static_cast<uint32_t>(group.count.max));
        uint32_t count = baseCount;
        if (multiplierDensity) {
            const double scaled = static_cast<double>(baseCount) * group.foliageDensity;
            count = static_cast<uint32_t>(std::clamp(std::llround(scaled), 0LL, static_cast<long long>(MaxProceduralCount)));
        }
        const bool branchLike = group.kind == ProceduralGroupKind::Branch ||
                                group.kind == ProceduralGroupKind::Twig;
        uint32_t whorledGroups = 0;
        uint32_t whorledPerGroup = 0;
        if (branchLike && group.branchDistribution == BranchDistribution::Whorled) {
            whorledPerGroup = std::max(1u, group.branchesPerWhorl);
            whorledGroups = group.whorlCount > 0 ? group.whorlCount
                : std::max(1u, (count + whorledPerGroup - 1u) / whorledPerGroup);
            count = static_cast<uint32_t>(std::min<uint64_t>(
                MaxProceduralCount, static_cast<uint64_t>(whorledGroups) * whorledPerGroup));
        }
        if (count == 0) return result;
        const CurveSampler sampler(group.growthCurve);
        Rng layout2(Mix(groupSeed ^ 0x72a1c9ULL));
        const double azimuthSpan = group.azimuth.max - group.azimuth.min;
        const double phaseJitter = layout2.Range(0.0, std::max(1e-6, azimuthSpan / std::max(1u, count) * 0.35));
        const double safeSpan = std::max(1e-6, azimuthSpan);
        const auto wrapAzimuth = [&](double angle) {
            if (azimuthSpan >= 359.999) {
                double wrapped = std::fmod(angle, 360.0);
                if (wrapped < 0.0) wrapped += 360.0;
                return wrapped;
            }
            double relative = std::fmod(angle - group.azimuth.min, safeSpan);
            if (relative < 0.0) relative += safeSpan;
            return std::clamp(group.azimuth.min + relative, group.azimuth.min, group.azimuth.max);
        };
        const auto candidateHash = [](uint64_t seed, uint64_t salt) {
            return static_cast<double>(Mix(seed ^ salt) & 0xffffULL) / 65536.0;
        };
        for (uint32_t i = 0; i < count; ++i) {
            Rng rng(Mix(groupSeed ^ Mix(uint64_t(i) + 1) ^ 0x5c1d9eULL));
            PlacementCandidate candidate;
            candidate.index = i;
            const double u = rng.Unit();
            candidate.t = group.attachStart + (group.attachEnd - group.attachStart) * sampler.Sample(u);
            candidate.azimuthDeg = group.azimuth.min +
                (static_cast<double>(i) + 0.5) / static_cast<double>(count) * azimuthSpan +
                phaseJitter * rng.Range(-1.0, 1.0);
            candidate.azimuthDeg = std::clamp(candidate.azimuthDeg, 0.0, 360.0);
            candidate.angleDeg = rng.Range(group.branchAngle.min, group.branchAngle.max);
            candidate.scale = rng.Range(group.scaleVariation.min, group.scaleVariation.max);
            candidate.rollDeg = rng.Range(-group.orientationVariation, group.orientationVariation);
            candidate.length = rng.Range(group.length.min, group.length.max);
            candidate.significance = (group.baseRadius > 0.0 ? group.baseRadius : 0.0001) *
                candidate.length * candidate.scale;
            candidate.seed = Mix(groupSeed ^ Mix(uint64_t(i) + 1) ^ 0x1a2b3c4dULL);
            const double attachSpan = std::max(1e-6, group.attachEnd - group.attachStart);

            if (branchLike && group.branchDistribution != BranchDistribution::Random) {
                switch (group.branchDistribution) {
                    case BranchDistribution::Alternating: {
                        const double side = (i % 2 == 0) ? 0.25 : 0.75;
                        candidate.azimuthDeg = wrapAzimuth(group.azimuth.min + side * azimuthSpan +
                            static_cast<double>(i / 2) * group.angularOffset);
                        break;
                    }
                    case BranchDistribution::Opposite: {
                        const double pairs = static_cast<double>(std::max(1u, (count + 1u) / 2u));
                        const double pair = static_cast<double>(i / 2u);
                        const double base = group.azimuth.min + (pair + 0.5) / pairs * azimuthSpan;
                        candidate.azimuthDeg = wrapAzimuth(base + (i % 2u == 0u ? 0.0 : 180.0) +
                                                           pair * group.angularOffset);
                        break;
                    }
                    case BranchDistribution::Spiral:
                        candidate.azimuthDeg = wrapAzimuth(group.azimuth.min +
                            static_cast<double>(i) * 137.50776405 + static_cast<double>(i) * group.angularOffset);
                        break;
                    case BranchDistribution::Whorled: {
                        const uint32_t whorl = whorledPerGroup > 0 ? i / whorledPerGroup : 0u;
                        const uint32_t part = whorledPerGroup > 0 ? i % whorledPerGroup : 0u;
                        candidate.whorl = whorl;
                        candidate.whorlStart = part == 0;
                        if (group.verticalSpacing > 0.0 && whorledGroups > 1) {
                            const double step = Clamp01(group.verticalSpacing);
                            const double total = static_cast<double>(whorledGroups - 1u) * step;
                            const double start = group.attachStart +
                                std::max(0.0, (group.attachEnd - group.attachStart - total) * 0.5);
                            candidate.t = std::clamp(start + static_cast<double>(whorl) * step,
                                                     group.attachStart, group.attachEnd);
                        } else {
                            candidate.t = group.attachStart + attachSpan *
                                (static_cast<double>(whorl) + 0.5) / static_cast<double>(std::max(1u, whorledGroups));
                        }
                        candidate.azimuthDeg = wrapAzimuth(group.azimuth.min +
                            (static_cast<double>(part) + 0.5) / static_cast<double>(std::max(1u, whorledPerGroup)) *
                            azimuthSpan + static_cast<double>(whorl) * group.angularOffset);
                        break;
                    }
                    case BranchDistribution::Forked: {
                        const double pairs = static_cast<double>(std::max(1u, (count + 1u) / 2u));
                        const double pair = static_cast<double>(i / 2u);
                        candidate.t = group.attachStart + attachSpan * sampler.Sample(
                            std::clamp((pair + 0.5) / pairs, 0.0, 1.0));
                        const double base = group.azimuth.min + (pair + 0.5) / pairs * azimuthSpan;
                        const double split = std::clamp(group.forkAngle, 15.0, 90.0) * 0.5;
                        candidate.azimuthDeg = wrapAzimuth(base + (i % 2u == 0u ? -split : split) +
                                                           pair * group.angularOffset);
                        break;
                    }
                    case BranchDistribution::Random:
                        break;
                }
            }
            if (branchLike) {
                const double tNorm = Clamp01((candidate.t - group.attachStart) / attachSpan);
                candidate.lengthScale = group.lengthCurve.Evaluate(tNorm);
                candidate.radiusScale = group.thicknessCurve.Evaluate(tNorm);
                candidate.angleScale = group.angleCurve.Evaluate(tNorm);
                candidate.angleDeg = std::clamp(candidate.angleDeg * candidate.angleScale, 0.0, 180.0);
                candidate.length *= candidate.lengthScale;
                candidate.significance *= candidate.lengthScale * candidate.radiusScale;
                if (group.azimuthVariation > 0.0) {
                    candidate.azimuthDeg = wrapAzimuth(candidate.azimuthDeg +
                        rng.Range(-group.azimuthVariation, group.azimuthVariation));
                }
                const double density = group.densityCurve.Evaluate(tNorm);
                const double variation = group.densityVariation > 0.0
                    ? (1.0 - group.densityVariation * 0.45 * candidateHash(candidate.seed, 0x64656e73ULL)) : 1.0;
                if (density * variation < 0.9999 &&
                    candidateHash(candidate.seed, 0x61737361ULL) > density * variation) continue;
            }

            if (group.kind == ProceduralGroupKind::Foliage) {
                Rng dist(Mix(groupSeed ^ Mix(uint64_t(i) + 1) ^ 0x6d3f9a17ULL));
                const double span = std::max(1e-6, azimuthSpan);
                if (group.arrangement == FoliageArrangement::Alternating) {
                    candidate.azimuthDeg = group.azimuth.min + ((i % 2 == 0) ? 0.25 : 0.75) * span;
                } else if (group.arrangement == FoliageArrangement::Spiral) {
                    candidate.azimuthDeg = group.azimuth.min +
                        std::fmod(static_cast<double>(i) * 137.50776405, std::max(1.0, span));
                }
                if (group.spacingJitter > 0.0) {
                    const double nominal = span / static_cast<double>(std::max(1u, count));
                    candidate.azimuthDeg += dist.Range(-1.0, 1.0) * group.spacingJitter * nominal * 0.5;
                    const double tStep = attachSpan / static_cast<double>(std::max(1u, count)) *
                                         group.spacingJitter * 0.4;
                    candidate.t = std::clamp(candidate.t + dist.Range(-1.0, 1.0) * tStep,
                                             group.attachStart, group.attachEnd);
                }
                const double tipAmount = group.arrangement == FoliageArrangement::TipClusters
                    ? std::max({group.tipClustering, group.branchTipCoverage, 0.85})
                    : std::max(group.tipClustering, group.branchTipCoverage);
                if (tipAmount > 0.0) {
                    const double blend = Clamp01(tipAmount);
                    const double clusteredT = group.attachEnd -
                        attachSpan * 0.35 * dist.Unit();
                    candidate.t = glm::mix(candidate.t, clusteredT, blend);
                    if (group.arrangement == FoliageArrangement::TipClusters) {
                        const double centers = 3.0;
                        const double cluster = std::fmod(static_cast<double>(i) * centers /
                                                        static_cast<double>(std::max(1u, count)), centers);
                        const double centerAz = group.azimuth.min + (cluster + 0.5) / centers * span;
                        candidate.azimuthDeg = glm::mix(candidate.azimuthDeg,
                            centerAz + dist.Range(-0.15, 0.15) * span / centers, blend);
                    }
                }
                if (group.foliageClustering > 0.0) {
                    const double blend = Clamp01(group.foliageClustering);
                    const double clusters = 3.0;
                    const double cluster = std::fmod(static_cast<double>(i) * clusters /
                                                    static_cast<double>(std::max(1u, count)), clusters);
                    const double centerAz = group.azimuth.min + (cluster + 0.5) / clusters * span;
                    candidate.azimuthDeg = glm::mix(candidate.azimuthDeg,
                        centerAz + dist.Range(-0.15, 0.15) * span / clusters, blend);
                    const double clusterT = group.attachEnd - attachSpan * 0.32 * dist.Unit();
                    candidate.t = glm::mix(candidate.t, clusterT, blend * 0.7);
                }
                candidate.azimuthDeg = std::clamp(candidate.azimuthDeg, 0.0, 360.0);
                candidate.t = std::clamp(candidate.t, group.attachStart, group.attachEnd);
                const double tNorm = Clamp01((candidate.t - group.attachStart) / attachSpan);
                const double density = group.densityCurve.Evaluate(tNorm);
                const double variation = group.densityVariation > 0.0
                    ? (1.0 - group.densityVariation * 0.45 * candidateHash(candidate.seed, 0x64656e73ULL)) : 1.0;
                if (density * variation < 0.9999 &&
                    candidateHash(candidate.seed, 0x61737361ULL) > density * variation) continue;
                if (group.minimumSpacing > 0.0) {
                    bool tooClose = false;
                    for (const auto& previous : result) {
                        const double dt = candidate.t - previous.t;
                        double daz = std::fmod(candidate.azimuthDeg - previous.azimuthDeg + 540.0, 360.0) - 180.0;
                        const double distance = std::sqrt(dt * dt + (daz / 180.0) * (daz / 180.0));
                        if (distance < group.minimumSpacing) {
                            tooClose = true;
                            break;
                        }
                    }
                    if (tooClose) continue;
                }
            }
            result.push_back(candidate);
        }
        return result;
    }

    std::vector<PlacementCandidate> ApplyBranchRetention(const ProceduralGroup& group,
                                                         std::vector<PlacementCandidate> candidates) {
        if (lod == 0 || candidates.empty()) return candidates;
        const double retain = group.kind == ProceduralGroupKind::Twig
            ? policy.twigRetain[lod]
            : policy.branchRetain[lod];
        const std::size_t keep = std::min(candidates.size(),
            static_cast<std::size_t>(std::ceil(retain * static_cast<double>(candidates.size()))));
        if (keep == 0) return {};
        if (keep >= candidates.size()) return candidates;
        std::vector<std::size_t> order(candidates.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            if (candidates[a].significance != candidates[b].significance)
                return candidates[a].significance > candidates[b].significance;
            return candidates[a].index < candidates[b].index;
        });
        std::vector<std::size_t> selected(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(keep));
        std::sort(selected.begin(), selected.end());
        std::vector<PlacementCandidate> kept;
        kept.reserve(keep);
        for (const auto index : selected) kept.push_back(candidates[index]);
        return kept;
    }

    void GenerateBranchChildren(const ProceduralGroup& group, const std::vector<StemSample>& parentSamples,
                                uint64_t parentSeed, double parentScale, uint32_t depth,
                                uint64_t parentIdentity = 0) {
        if (!failure.empty()) return;
        if (depth > maxDepth || depth > MaxProceduralDepth) {
            Fail("generation exceeds max_depth budget (" + std::to_string(maxDepth) + ")");
            return;
        }
        generatedDepth = std::max(generatedDepth, depth);
        auto candidates = ApplyBranchRetention(group, BuildCandidates(group, parentSeed, false));
        for (const auto& candidate : candidates) {
            if (!failure.empty()) break;
            const StemSample parent = SampleStem(parentSamples, candidate.t);
            const double azimuth = glm::radians(candidate.azimuthDeg);
            double tiltDeg = candidate.angleDeg * candidate.angleScale;
            double lengthMultiplier = candidate.lengthScale;
            const double radiusMultiplier = candidate.radiusScale;
            if (definition.canopy.Enabled()) {
                const auto& canopy = definition.canopy;
                const double z = parent.frame.p.z;
                if (group.kind == ProceduralGroupKind::Branch && canopy.lowerClearance > 0.0 &&
                    z < canopy.startHeight + canopy.lowerClearance) continue;
                if (canopy.density <= 0.0) continue;
                if (canopy.density < 0.999) {
                    const double fraction = static_cast<double>(Mix(candidate.seed ^ 0x6c616e6365ULL) & 0xffffULL) / 65536.0;
                    if (fraction > canopy.density) continue;
                }
                const double localRadius = canopy.RadiusAtHeight(z);
                if (localRadius > 1e-6) {
                    const auto center = canopy.CenterAtHeight(z);
                    const glm::dvec2 offset(parent.frame.p.x - center.x, parent.frame.p.y - center.y);
                    const double radialDistance = glm::length(offset);
                    if (canopy.branchExtension > 0.0) {
                        const double nominalLength = std::max(0.08,
                            (0.5 * (group.length.min + group.length.max)) * parentScale * candidate.scale);
                        const double desired = std::clamp((localRadius - radialDistance) / nominalLength, 0.3, 1.9);
                        lengthMultiplier *= glm::mix(1.0, desired, Clamp01(canopy.branchExtension));
                    }
                    const double canopyT = std::clamp((z - canopy.startHeight) / canopy.height, 0.0, 1.0);
                    double angleFactor = 1.0;
                    switch (canopy.shape) {
                        case CanopyEnvelopeShape::Conical: angleFactor = 1.18 - 0.42 * canopyT; break;
                        case CanopyEnvelopeShape::Rounded: angleFactor = 1.0 + 0.12 * std::sin(Pi * canopyT); break;
                        case CanopyEnvelopeShape::Ellipsoidal: angleFactor = 0.9 + 0.12 * canopyT; break;
                        case CanopyEnvelopeShape::Columnar: angleFactor = 0.68; break;
                        case CanopyEnvelopeShape::Spreading: angleFactor = 1.22 - 0.5 * canopyT; break;
                        case CanopyEnvelopeShape::InvertedCone: angleFactor = 0.78 + 0.48 * canopyT; break;
                        case CanopyEnvelopeShape::Custom: angleFactor = 1.0; break;
                        case CanopyEnvelopeShape::None: break;
                    }
                    tiltDeg *= angleFactor;
                }
            }
            const double tilt = glm::radians(std::clamp(tiltDeg, 0.0, 175.0));
            const glm::dvec3 radial = parent.frame.x * std::cos(azimuth) + parent.frame.z * std::sin(azimuth);
            glm::dvec3 direction = glm::normalize(parent.frame.y * std::cos(tilt) + radial * std::sin(tilt));
            if (group.growthDirection != 0.0)
                direction = glm::normalize(direction + glm::dvec3(0.0, 0.0, group.growthDirection * 0.55));
            glm::dvec3 hint = glm::cross(parent.frame.y, radial);
            if (glm::length(hint) < 1e-6) hint = parent.frame.x;
            Frame frame = FrameFromTangent(direction, hint);
            frame.p = parent.frame.p;
            if (group.branchDistribution == BranchDistribution::Whorled && candidate.whorlStart)
                AddWhorlRing(parent, group.id);
            AddOverlayLine(parent.frame.p, parent.frame.p + direction * 0.08, 3, group.id);
            const glm::dmat4 anchor = FrameMatrix(frame, parent.frame.p);
            GenerateStem(group, anchor, candidate.seed, parentScale * candidate.scale, depth, 0,
                         lengthMultiplier, radiusMultiplier, parentIdentity, candidate.t);
        }
    }

    static FoliageCardMode EffectiveCardMode(FoliageCardMode mode, uint32_t lodIndex) {
        switch (mode) {
            case FoliageCardMode::TripleCrossedCards:
                if (lodIndex == 0) return FoliageCardMode::TripleCrossedCards;
                if (lodIndex == 1) return FoliageCardMode::CrossedCards;
                return FoliageCardMode::SingleQuad;
            case FoliageCardMode::CrossedCards:
                return lodIndex >= 2 ? FoliageCardMode::SingleQuad : FoliageCardMode::CrossedCards;
            default:
                return mode;
        }
    }

    void EmitFoliagePlane(const ProceduralGroup& group, const glm::dvec3& attachment,
                          const glm::dvec3& sideAxis, const glm::dvec3& upAxis, const glm::dvec3& normalAxis,
                          double width, double height, double pivotU, double pivotV,
                          double bendAmount, double foldAngleDeg, bool folded, uint32_t segments,
                          bool mirrorU, const FoliageAtlasUvRect& uv, float wind,
                          std::vector<MeshVertex>& vertices, std::vector<uint32_t>& indices) {
        const uint32_t columns = folded ? 3u : 2u;
        const uint32_t rows = segments + 1u;
        std::vector<glm::dvec3> positions(static_cast<std::size_t>(columns * rows));
        std::vector<glm::vec2> texcoords(static_cast<std::size_t>(columns * rows));
        const double foldHalf = folded ? glm::radians(std::clamp(foldAngleDeg, 0.0, 180.0)) * 0.5 : 0.0;
        const double foldCos = std::cos(foldHalf);
        const double foldSin = std::sin(foldHalf);
        const double creaseX = (0.5 - pivotU) * width;
        for (uint32_t row = 0; row < rows; ++row) {
            const double v = static_cast<double>(row) / static_cast<double>(segments);
            for (uint32_t col = 0; col < columns; ++col) {
                const double u = static_cast<double>(col) / static_cast<double>(columns - 1u);
                const double baseX = (u - pivotU) * width;
                const double x = folded ? creaseX + (baseX - creaseX) * foldCos : baseX;
                const double foldZ = folded ? -std::abs(baseX - creaseX) * foldSin : 0.0;
                const double y = (pivotV - v) * height;
                const double bendZ = bendAmount * height * std::pow(1.0 - v, 2.0);
                glm::dvec3 world = attachment + sideAxis * x + upAxis * y + normalAxis * (foldZ + bendZ);
                const double droop = group.gravity * height *
                    std::pow(std::clamp(pivotV - v, 0.0, 1.0), 2.0) * 0.5;
                world.z -= droop;
                positions[static_cast<std::size_t>(row * columns + col)] = world;
                const double uu = mirrorU ? (1.0 - u) : u;
                texcoords[static_cast<std::size_t>(row * columns + col)] = {
                    static_cast<float>(uv.u0 + (uv.u1 - uv.u0) * uu),
                    static_cast<float>(uv.v0 + (uv.v1 - uv.v0) * v)};
            }
        }
        double minZ = positions.front().z;
        for (const auto& position : positions) minZ = std::min(minZ, position.z);
        if (minZ < 0.0) {
            for (auto& position : positions) position.z -= minZ;
        }
        const uint32_t baseVertex = static_cast<uint32_t>(vertices.size());
        for (uint32_t row = 0; row < rows; ++row) {
            for (uint32_t col = 0; col < columns; ++col) {
                const std::size_t index = static_cast<std::size_t>(row * columns + col);
                const auto samplePosition = [&](uint32_t r, uint32_t c) {
                    return positions[static_cast<std::size_t>(r * columns + c)];
                };
                const uint32_t leftCol = col > 0 ? col - 1 : col;
                const uint32_t rightCol = col + 1 < columns ? col + 1 : col;
                const uint32_t upRow = row > 0 ? row - 1 : row;
                const uint32_t downRow = row + 1 < rows ? row + 1 : row;
                glm::dvec3 tangentU = samplePosition(row, rightCol) - samplePosition(row, leftCol);
                glm::dvec3 tangentV = samplePosition(downRow, col) - samplePosition(upRow, col);
                if (glm::length(tangentU) < 1e-9) tangentU = sideAxis;
                if (glm::length(tangentV) < 1e-9) tangentV = -upAxis;
                tangentU = glm::normalize(tangentU);
                tangentV = glm::normalize(tangentV);
                glm::dvec3 normal = glm::cross(tangentV, tangentU);
                if (glm::length(normal) < 1e-9) normal = normalAxis;
                normal = glm::normalize(normal);
                MeshVertex vertex;
                vertex.position = glm::vec3(positions[index]);
                vertex.normal = glm::vec3(normal);
                vertex.color = glm::vec4(1.0f);
                vertex.tangent = glm::vec4(glm::vec3(tangentU), 1.0f);
                vertex.uv0 = texcoords[index];
                vertex.windWeight = wind;
                vertices.push_back(vertex);
            }
        }
        for (uint32_t row = 0; row < segments; ++row) {
            for (uint32_t col = 0; col + 1 < columns; ++col) {
                const uint32_t topLeft = baseVertex + row * columns + col;
                const uint32_t topRight = topLeft + 1;
                const uint32_t bottomLeft = baseVertex + (row + 1) * columns + col;
                const uint32_t bottomRight = bottomLeft + 1;
                indices.insert(indices.end(), {bottomLeft, bottomRight, topRight, bottomLeft, topRight, topLeft});
            }
        }
    }

    void GenerateFoliage(const ProceduralGroup& group, const std::vector<StemSample>& parentSamples,
                         uint64_t parentSeed, double parentScale, uint32_t depth) {
        if (!failure.empty()) return;
        if (depth > maxDepth || depth > MaxProceduralDepth) {
            Fail("generation exceeds max_depth budget (" + std::to_string(maxDepth) + ")");
            return;
        }
        generatedDepth = std::max(generatedDepth, depth);
        auto candidates = BuildCandidates(group, parentSeed, true);
        if (lod > 0 && !candidates.empty()) {
            const double retain = policy.foliageRetain[lod];
            const std::size_t keep = std::min(candidates.size(),
                static_cast<std::size_t>(std::ceil(retain * static_cast<double>(candidates.size()))));
            std::vector<PlacementCandidate> kept;
            kept.reserve(keep);
            for (std::size_t i = 0; i < keep; ++i) {
                const std::size_t index = keep == 1 ? candidates.size() / 2 :
                    (i * (candidates.size() - 1)) / std::max<std::size_t>(1, keep - 1);
                kept.push_back(candidates[index]);
            }
            candidates = std::move(kept);
        }
        if (candidates.empty()) return;
        const FoliageAtlas* atlas = nullptr;
        if (!group.foliageAtlas.empty()) {
            atlas = LoadFoliageAtlasForGroup(group);
            if (!atlas) return;
        }
        const FoliageCardMode effectiveMode = EffectiveCardMode(group.cardMode, lod);
        const uint32_t segments = EffectiveFoliageCardSegments(group.cardMode, group.cardSegments, lod);
        const uint32_t planeCount = effectiveMode == FoliageCardMode::TripleCrossedCards ? 3u
            : (effectiveMode == FoliageCardMode::CrossedCards ? 2u : 1u);
        const bool folded = effectiveMode == FoliageCardMode::FoldedCard;
        const bool applyBend = effectiveMode == FoliageCardMode::BentCard || folded;
        const uint32_t cardTriangles = FoliageCardTriangleCount(group.cardMode, group.cardSegments, lod);
        std::vector<MeshVertex> vertices;
        std::vector<uint32_t> indices;
        vertices.reserve(candidates.size() * static_cast<std::size_t>(FoliageCardVertexCount(group.cardMode, group.cardSegments, lod)));
        indices.reserve(candidates.size() * static_cast<std::size_t>(cardTriangles) * 3u);
        static const std::string defaultRegionKey = "default";
        for (const auto& candidate : candidates) {
            const StemSample parent = SampleStem(parentSamples, candidate.t);
            const double attachSpan = std::max(1e-6, group.attachEnd - group.attachStart);
            const double tNorm = Clamp01((candidate.t - group.attachStart) / attachSpan);
            double scale = parentScale * candidate.scale *
                std::clamp(group.cardScaleCurve.Evaluate(tNorm), 0.05, 2.0);
            double spread = group.radialSpread;
            if (definition.canopy.Enabled()) {
                const auto& canopy = definition.canopy;
                const double z = parent.frame.p.z;
                const auto center = canopy.CenterAtHeight(z);
                const double localRadius = canopy.RadiusAtHeight(z);
                if (localRadius > 1e-6) {
                    const glm::dvec2 offset(parent.frame.p.x - center.x, parent.frame.p.y - center.y);
                    const double ratio = std::clamp(glm::length(offset) / localRadius, 0.0, 1.5);
                    if (ratio < 0.6 && group.interiorDensity < 0.999) {
                        const double fraction = static_cast<double>(Mix(candidate.seed ^ 0x696e6e6572ULL) & 0xffffULL) / 65536.0;
                        if (fraction > std::clamp(group.interiorDensity, 0.0, 1.0)) continue;
                    }
                    spread += group.outerCanopyBias * localRadius * 0.08 * ratio;
                    scale *= 1.0 + group.outerCanopyBias * 0.18 * ratio;
                }
            }
            if (group.clusterRadius > 0.0) spread += group.clusterRadius * 0.12;
            if (!AddInstance(group, true)) return;
            const double azimuth = glm::radians(candidate.azimuthDeg);
            const FoliageAtlasRegion* region = nullptr;
            FoliageAtlasUvRect uvRect{0.0, 0.0, 1.0, 1.0};
            double pivotU = group.attachmentPivotU;
            double pivotV = group.attachmentPivotV;
            double width = std::max(0.001, group.cardWidth * scale);
            double height = std::max(0.001, group.cardHeight * scale);
            if (atlas) {
                region = SelectFoliageAtlasRegion(*atlas, candidate.seed ^ 0x51a7e11ULL);
                if (!region) {
                    Fail("foliage atlas '" + group.foliageAtlas + "' has no selectable enabled regions");
                    return;
                }
                const auto resolvedUv = ResolveFoliageAtlasUv(*atlas, *region);
                if (!resolvedUv) {
                    Fail("foliage atlas region '" + region->id + "' is too small for its UV inset");
                    return;
                }
                uvRect = *resolvedUv;
                if (group.preserveAspect) {
                    const double aspect = FoliageAtlasRegionAspect(*atlas, *region);
                    if (aspect > 1e-5) height = std::max(0.001, width / aspect);
                }
                if (!group.overrideAtlasPivot) {
                    pivotU = region->pivotU;
                    pivotV = region->pivotV;
                }
            }
            const std::string& regionKey = region ? region->id : defaultRegionKey;
            ++foliageRegionCards[regionKey];

            const glm::dvec3 radial = parent.frame.x * std::cos(azimuth) + parent.frame.z * std::sin(azimuth);
            const glm::dvec3 tangentUp = glm::normalize(parent.frame.y * 0.72 + radial * 0.55);
            glm::dvec3 baseUp = glm::normalize(glm::mix(parent.frame.y, tangentUp, Clamp01(group.surfaceAlignment)));
            const glm::dvec3 worldUp(0.0, 0.0, 1.0);
            glm::dvec3 up = baseUp + worldUp * (group.upwardBias * 0.6);
            up = glm::length(up) > 1e-6 ? glm::normalize(up) : glm::normalize(parent.frame.y);
            glm::dvec3 side = glm::cross(radial, up);
            if (glm::length(side) < 1e-5) side = parent.frame.x;
            side = glm::normalize(side);
            const double clusterRoll = group.clusterOrientation > 0.0
                ? group.clusterOrientation * (candidate.azimuthDeg - 180.0) * 0.12 : 0.0;
            const double roll = glm::radians(group.cardOrientation + clusterRoll +
                ((group.randomRotation && (!region || region->allowRotation)) ? candidate.rollDeg : 0.0));
            const glm::dvec3 rolledSide = side * std::cos(roll) + up * std::sin(roll);
            const glm::dvec3 rolledUp = -side * std::sin(roll) + up * std::cos(roll);
            const glm::dvec3 cardNormal = glm::normalize(glm::cross(rolledSide, rolledUp));
            const double outward = width * 0.03 +
                spread * (parent.radius * 1.25 + width * 0.12);
            const glm::dvec3 attachment = parent.frame.p + radial * outward;
            const bool mirrorU = group.horizontalMirror && (!region || region->allowMirror) &&
                ((Mix(candidate.seed ^ 0x7f3a1bULL) & 1ULL) != 0ULL);
            const float wind = static_cast<float>(Clamp01(glm::mix(group.windStart, group.windEnd, parent.t)));
            const double bendAmount = applyBend ? group.bendAmount : 0.0;
            foliageArea += width * height * static_cast<double>(planeCount);
            for (uint32_t plane = 0; plane < planeCount; ++plane) {
                const double angleDeg = planeCount == 1 ? 0.0 : (planeCount == 2 ? (plane == 0 ? 0.0 : 90.0) : plane * 60.0);
                const double angle = glm::radians(angleDeg);
                const glm::dvec3 planeSide = glm::normalize(rolledSide * std::cos(angle) - cardNormal * std::sin(angle));
                const glm::dvec3 planeNormal = glm::normalize(glm::cross(planeSide, rolledUp));
                EmitFoliagePlane(group, attachment, planeSide, rolledUp, planeNormal, width, height,
                                 pivotU, pivotV, bendAmount, group.foldAngle, folded, segments,
                                 mirrorU, uvRect, wind, vertices, indices);
            }
            if (debugMarkers.size() < 1024) {
                ProceduralDebugMarker pivotMarker;
                pivotMarker.position = glm::vec3(attachment);
                pivotMarker.direction = glm::vec3(glm::dvec3(0.0, 0.0, 1.0));
                pivotMarker.kind = 0;
                pivotMarker.group = group.id;
                debugMarkers.push_back(std::move(pivotMarker));
            }
            if (debugMarkers.size() < 1024) {
                ProceduralDebugMarker normalMarker;
                normalMarker.position = glm::vec3(attachment);
                normalMarker.direction = glm::vec3(cardNormal);
                normalMarker.kind = 1;
                normalMarker.group = group.id;
                debugMarkers.push_back(std::move(normalMarker));
            }
        }
        AppendGeometry(group.id, group.material, vertices, indices);
    }

    void GenerateMeshChildren(const ProceduralGroup& group, const std::vector<StemSample>& parentSamples,
                              uint64_t parentSeed, double parentScale, uint32_t depth) {
        if (!failure.empty()) return;
        if (depth > maxDepth || depth > MaxProceduralDepth) {
            Fail("generation exceeds max_depth budget (" + std::to_string(maxDepth) + ")");
            return;
        }
        generatedDepth = std::max(generatedDepth, depth);
        const auto candidates = BuildCandidates(group, parentSeed, false);
        for (const auto& candidate : candidates) {
            if (!failure.empty()) break;
            const StemSample parent = SampleStem(parentSamples, candidate.t);
            const double azimuth = glm::radians(candidate.azimuthDeg);
            const double tilt = glm::radians(candidate.angleDeg);
            const glm::dvec3 radial = parent.frame.x * std::cos(azimuth) + parent.frame.z * std::sin(azimuth);
            const glm::dvec3 direction = glm::normalize(parent.frame.y * std::cos(tilt) + radial * std::sin(tilt));
            glm::dvec3 hint = glm::cross(parent.frame.y, radial);
            if (glm::length(hint) < 1e-6) hint = parent.frame.x;
            Frame frame = FrameFromTangent(direction, hint);
            frame.p = parent.frame.p;
            EmitMeshAttachment(group, FrameMatrix(frame, parent.frame.p), candidate.seed,
                               parentScale * candidate.scale, false, candidate.t);
        }
    }

    const LoadedMeshSource* LoadMeshAsset(const ProceduralGroup& group, uint64_t seed) {
        if (group.meshAssets.empty()) {
            Fail("mesh group '" + group.id + "' has no assets");
            return nullptr;
        }
        const std::string& requested = group.meshAssets[seed % group.meshAssets.size()];
        auto& vfs = VirtualFileSystem::Get();
        std::string error;
        const std::string canonical = vfs.CanonicalProjectReference(requested, &error);
        if (canonical.empty()) {
            Fail("mesh asset '" + requested + "' could not be resolved: " + error);
            return nullptr;
        }
        auto found = meshCache.find(canonical);
        if (found != meshCache.end()) return &found->second;
        LoadedMeshSource loaded;
        if (!LoadSourceModel(canonical, loaded.model, error)) {
            Fail("mesh asset '" + canonical + "': " + error);
            return nullptr;
        }
        loaded.bounds = EmptyBounds();
        for (const auto& draw : loaded.model.draws) {
            if (draw.geometry >= loaded.model.geometry.size()) continue;
            for (const auto& vertex : loaded.model.geometry[draw.geometry].vertices) {
                const glm::dvec3 point = XformPoint(draw.meshToPart, glm::dvec3(vertex.position));
                loaded.bounds = ExpandBounds(loaded.bounds, glm::vec3(point));
            }
        }
        if (!BoundsValid(loaded.bounds)) {
            Fail("mesh asset '" + canonical + "' contains no renderable geometry");
            return nullptr;
        }
        loaded.boundsValid = true;
        auto [it, inserted] = meshCache.emplace(canonical, std::move(loaded));
        (void)inserted;
        return &it->second;
    }

    void EmitMeshAttachment(const ProceduralGroup& group, const glm::dmat4& anchor, uint64_t seed,
                            double scale, bool parentIsTree, double attachT = 0.0) {
        if (!failure.empty()) return;
        const LoadedMeshSource* loaded = LoadMeshAsset(group, seed);
        if (!loaded) return;
        if (!AddInstance(group)) return;
        const Bounds& bounds = loaded->bounds;
        const glm::dvec3 center = (glm::dvec3(bounds.min) + glm::dvec3(bounds.max)) * 0.5;
        glm::dvec3 pivotShift(0.0);
        if (group.pivot == "center") pivotShift = center;
        else if (group.pivot == "base") {
            pivotShift = parentIsTree ? glm::dvec3(center.x, center.y, bounds.min.z)
                                      : glm::dvec3(center.x, bounds.min.y, center.z);
        } else if (group.pivot == "tip") {
            pivotShift = parentIsTree ? glm::dvec3(center.x, center.y, bounds.max.z)
                                      : glm::dvec3(center.x, bounds.max.y, center.z);
        }
        glm::dmat4 attachment = anchor;
        attachment[3] += anchor[0] * group.attachmentOffset.x + anchor[1] * group.attachmentOffset.y +
                         anchor[2] * group.attachmentOffset.z;
        attachment = attachment * RotationDegrees(group.attachmentRotation);
        const glm::dmat4 localScale = glm::scale(glm::dmat4(1.0), glm::dvec3(scale, scale, scale));
        const glm::dmat4 pivot = glm::translate(glm::dmat4(1.0), -pivotShift);
        const glm::dmat4 baseTransform = attachment * localScale * pivot;
        const auto materialIt = materialIndex.find(group.material);
        if (materialIt == materialIndex.end()) {
            Fail("unknown material '" + group.material + "' on mesh group '" + group.id + "'");
            return;
        }
        bool added = false;
        const float parentWind = static_cast<float>(Clamp01(glm::mix(group.windStart, group.windEnd, attachT)));
        for (const auto& draw : loaded->model.draws) {
            if (!failure.empty()) return;
            if (draw.geometry >= loaded->model.geometry.size()) continue;
            const auto& source = loaded->model.geometry[draw.geometry];
            const glm::dmat4 world = baseTransform * draw.meshToPart;
            const glm::dmat3 linear(world);
            const glm::dmat3 normalMatrix = glm::transpose(glm::inverse(linear));
            std::vector<MeshVertex> vertices;
            vertices.reserve(source.vertices.size());
            for (MeshVertex vertex : source.vertices) {
                const glm::dvec3 position = XformPoint(world, glm::dvec3(vertex.position));
                const glm::dvec3 normal = glm::normalize(normalMatrix * glm::dvec3(vertex.normal));
                if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z) ||
                    !std::isfinite(normal.x) || !std::isfinite(normal.y) || !std::isfinite(normal.z) ||
                    !std::isfinite(vertex.windWeight)) continue;
                vertex.position = glm::vec3(position);
                vertex.normal = glm::vec3(normal);
                if (vertex.tangent.w != 0.0f) {
                    const glm::dvec3 tangent = linear * glm::dvec3(vertex.tangent);
                    const glm::dvec3 orthogonal = tangent - normal * glm::dot(normal, tangent);
                    const double lengthSquared = glm::dot(orthogonal, orthogonal);
                    vertex.tangent = lengthSquared > 0.0
                        ? glm::vec4(glm::vec3(orthogonal / std::sqrt(lengthSquared)), vertex.tangent.w)
                        : glm::vec4(0.0f);
                }
                vertex.windWeight = Clamp01(std::max<double>(parentWind, vertex.windWeight));
                vertices.push_back(vertex);
            }
            if (vertices.size() != source.vertices.size() || source.indices.empty()) continue;
            std::vector<uint32_t> indices = source.indices;
            if (!AppendGeometry(group.id, group.material, vertices, indices)) return;
            added = true;
        }
        (void)added;
    }

    void BuildFinalMeshes() {
        output.meshes.clear();
        output.stats.vertices = 0;
        output.stats.indices = 0;
        output.stats.triangles = 0;
        for (const auto& batch : batches) {
            if (batch.vertices.empty() || batch.indices.empty()) continue;
            output.meshes.push_back(batch);
            output.stats.vertices += batch.vertices.size();
            output.stats.indices += batch.indices.size();
        }
        output.stats.triangles = output.stats.indices / 3;
        output.stats.groups = static_cast<uint32_t>(activeGroups.size());
        output.stats.instances = generatedInstances;
        output.stats.maxDepth = generatedDepth;
        output.stats.branchInstances = generatedBranchInstances;
        output.stats.foliageCards = generatedFoliageCards;
        output.groupBounds.clear();
        output.groupStats = groupStats;
        output.foliageRegionCards = foliageRegionCards;
        output.debugMarkers = std::move(debugMarkers);
        output.overlayLines = std::move(overlayLines);
        output.branchIdentities = std::move(branchIdentities);
        output.groupBounds = groupBounds;
        output.groupBounds[tree->id] = output.bounds;
        double silhouetteArea = 0.0;
        if (definition.canopy.Enabled()) {
            silhouetteArea = Pi * std::max(0.01, definition.canopy.radius) * std::max(0.01, definition.canopy.radius);
        } else {
            const double width = std::max(0.05, static_cast<double>(std::max(output.bounds.max.x - output.bounds.min.x,
                                                                             output.bounds.max.y - output.bounds.min.y)));
            const double height = std::max(0.05, static_cast<double>(output.bounds.max.z - output.bounds.min.z));
            silhouetteArea = width * height;
        }
        output.stats.foliageOverdraw = foliageArea > 0.0 ? foliageArea / std::max(0.001, silhouetteArea) : 0.0;
        float maxWind = 0.0f;
        for (const auto& mesh : output.meshes) {
            for (const auto& vertex : mesh.vertices) maxWind = std::max(maxWind, vertex.windWeight);
        }
        output.maxWindWeight = maxWind;
    }

    std::vector<std::string> ComputeWarnings() const {
        std::vector<std::string> result;
        if (output.stats.triangles > static_cast<std::size_t>(maxTriangles) * 8 / 10)
            result.push_back("triangle count is above 80% of the configured max_triangles budget");
        if (output.stats.vertices > static_cast<std::size_t>(maxVertices) * 8 / 10)
            result.push_back("vertex count is above 80% of the configured max_vertices budget");
        if (output.stats.instances > maxInstances * 8 / 10)
            result.push_back("instance count is above 80% of the configured max_instances budget");
        return result;
    }
};

} // namespace

ProceduralLodResult GenerateProceduralLod(const ProceduralTreeDefinition& definition, uint32_t variant, uint32_t lod) {
    Generator generator(definition, variant, lod);
    return generator.Run();
}

ProceduralVariantResult GenerateProceduralVariant(const ProceduralTreeDefinition& definition, uint32_t variant) {
    if (variant >= definition.variants) return {std::nullopt, "variant index is out of range"};
    ProceduralVariantData result;
    std::vector<std::string> warnings;
    result.lods.reserve(definition.lod.count);
    for (uint32_t lod = 0; lod < definition.lod.count; ++lod) {
        auto generated = GenerateProceduralLod(definition, variant, lod);
        if (!generated) return {std::nullopt, "variant " + std::to_string(variant) + " LOD " + std::to_string(lod) +
                                                    ": " + generated.error};
        for (const auto& warning : generated.warnings) {
            if (std::find(warnings.begin(), warnings.end(), warning) == warnings.end())
                warnings.push_back(warning);
        }
        result.lods.push_back(std::move(*generated.lod));
    }
    if (!result.lods.empty()) result.stats = result.lods.front().stats;
    return {std::move(result), {}, warnings};
}

} // namespace Crescendo::Grove

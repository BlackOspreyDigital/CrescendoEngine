#include <crescendo/Grove.hpp>
#include <crescendo/GroveFoliageAtlas.hpp>
#include <crescendo/GroveImpostor.hpp>
#include <crescendo/GroveProcedural.hpp>
#include <crescendo/VirtualFileSystem.hpp>

#include "deps/json/json.hpp"
#include "deps/stb/stb_image_write.h"
#include "modules/gltf/GroveModel.hpp"
#include "modules/image/ImageLoader.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;
using namespace Crescendo::Grove;
using Json = nlohmann::json;

namespace {

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void WriteBytes(const fs::path& path, const void* data, std::size_t size) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    Require(bool(out), "could not write " + path.string());
}

void AppendPng(void* context, void* data, int size) {
    auto* bytes = static_cast<std::vector<unsigned char>*>(context);
    const auto* begin = static_cast<const unsigned char*>(data);
    bytes->insert(bytes->end(), begin, begin + size);
}

void WriteTestPng(const fs::path& path, bool foliage) {
    constexpr int size = 16;
    std::vector<unsigned char> rgba(static_cast<std::size_t>(size) * size * 4, 0);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * size + x) * 4;
            const bool inside = foliage ? ((x - 8) * (x - 8) + (y - 8) * (y - 8) <= 36) : true;
            rgba[offset + 0] = foliage ? (inside ? 70 : 20) : 120;
            rgba[offset + 1] = foliage ? (inside ? 145 : 30) : 90;
            rgba[offset + 2] = foliage ? (inside ? 55 : 20) : 60;
            rgba[offset + 3] = inside ? 255 : 0;
        }
    }
    std::vector<unsigned char> png;
    Require(stbi_write_png_to_func(AppendPng, &png, size, size, 4, rgba.data(), size * 4) != 0 && !png.empty(),
            "could not encode test PNG");
    WriteBytes(path, png.data(), png.size());
}

void WriteTriangleGltf(const fs::path& root, const std::string& relative) {
    // Three vertices, a simple triangle with normal/UV/tangent/color/wind attributes.
    const float positions[] = {0, 0, 0, 0.2f, 0, 0, 0, 0.5f, 0};
    const float normals[] = {0, 0, 1, 0, 0, 1, 0, 0, 1};
    const float tangents[] = {1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1};
    const float uvs[] = {0, 0, 1, 0, 0, 1};
    const uint16_t indices[] = {0, 1, 2};
    std::string buffer;
    auto append = [&](const void* data, std::size_t size) {
        const auto offset = buffer.size();
        buffer.append(static_cast<const char*>(data), size);
        return offset;
    };
    const auto pOff = append(positions, sizeof(positions));
    const auto nOff = append(normals, sizeof(normals));
    const auto tOff = append(tangents, sizeof(tangents));
    const auto uOff = append(uvs, sizeof(uvs));
    const auto iOff = append(indices, sizeof(indices));
    const auto modelPath = root / relative;
    WriteBytes(root / "assets" / "triangle.bin", buffer.data(), buffer.size());
    Json doc = {
        {"asset", {{"version", "2.0"}}},
        {"scene", 0},
        {"scenes", {{{"nodes", {0}}}}},
        {"nodes", {{{"name", "ImportedTriangle"}, {"mesh", 0}}}},
        {"buffers", {{{"uri", "triangle.bin"}, {"byteLength", buffer.size()}}}},
        {"bufferViews", {
            {{"buffer", 0}, {"byteOffset", pOff}, {"byteLength", sizeof(positions)}},
            {{"buffer", 0}, {"byteOffset", nOff}, {"byteLength", sizeof(normals)}},
            {{"buffer", 0}, {"byteOffset", tOff}, {"byteLength", sizeof(tangents)}},
            {{"buffer", 0}, {"byteOffset", uOff}, {"byteLength", sizeof(uvs)}},
            {{"buffer", 0}, {"byteOffset", iOff}, {"byteLength", sizeof(indices)}},
        }},
        {"accessors", {
            {{"bufferView", 0}, {"componentType", 5126}, {"count", 3}, {"type", "VEC3"}, {"min", {0, 0, 0}}, {"max", {0.2, 0.5, 0}}},
            {{"bufferView", 1}, {"componentType", 5126}, {"count", 3}, {"type", "VEC3"}},
            {{"bufferView", 2}, {"componentType", 5126}, {"count", 3}, {"type", "VEC4"}},
            {{"bufferView", 3}, {"componentType", 5126}, {"count", 3}, {"type", "VEC2"}},
            {{"bufferView", 4}, {"componentType", 5123}, {"count", 3}, {"type", "SCALAR"}},
        }},
        {"meshes", {{{"primitives", {{{"attributes", {{"POSITION", 0}, {"NORMAL", 1}, {"TANGENT", 2}, {"TEXCOORD_0", 3}}},
                                      {"indices", 4}, {"material", 0}}}}}}},
        {"materials", {{{"name", "Imported"}}}},
    };
    const auto text = doc.dump(2);
    WriteBytes(modelPath, text.data(), text.size());
}

bool SameMesh(const ProceduralLodData& a, const ProceduralLodData& b) {
    if (a.meshes.size() != b.meshes.size() || a.stats.vertices != b.stats.vertices ||
        a.stats.indices != b.stats.indices) return false;
    for (std::size_t i = 0; i < a.meshes.size(); ++i) {
        const auto& ma = a.meshes[i];
        const auto& mb = b.meshes[i];
        if (ma.material != mb.material || ma.vertices.size() != mb.vertices.size() ||
            ma.indices != mb.indices) return false;
        for (std::size_t j = 0; j < ma.vertices.size(); ++j) {
            const auto& va = ma.vertices[j];
            const auto& vb = mb.vertices[j];
            if (va.position != vb.position || va.normal != vb.normal || va.uv0 != vb.uv0 ||
                va.tangent != vb.tangent || va.windWeight != vb.windWeight) return false;
        }
    }
    return true;
}

bool SameBounds(const Bounds& a, const Bounds& b) {
    return a.min == b.min && a.max == b.max;
}

double MaxGroundEmbedding(const ProceduralTreeDefinition& definition) {
    double value = 0.0;
    for (const auto& group : definition.groups) {
        if (group.enabled && group.kind == ProceduralGroupKind::GroundClump)
            value = std::max(value, group.groundEmbedding);
    }
    return value;
}

void ValidateMeshVertices(const ProceduralLodData& lod, double maxGroundEmbedding = 0.0) {
    Require(lod.meshes.size() == 1 || lod.meshes.size() == 2, "unexpected material batch count");
    for (const auto& mesh : lod.meshes) {
        Require(!mesh.vertices.empty() && !mesh.indices.empty() && mesh.indices.size() % 3 == 0,
                "mesh geometry is empty or not triangles");
        Require(mesh.indices.size() / 3 == lod.stats.triangles ||
                lod.meshes.size() > 1, "single mesh triangle stat mismatch");
        for (const auto& index : mesh.indices) Require(index < mesh.vertices.size(), "index out of range");
        for (const auto& vertex : mesh.vertices) {
            Require(std::isfinite(vertex.position.x) && std::isfinite(vertex.position.y) && std::isfinite(vertex.position.z),
                    "non-finite position");
            Require(std::isfinite(vertex.normal.x) && std::isfinite(vertex.normal.y) && std::isfinite(vertex.normal.z),
                    "non-finite normal");
            Require(std::fabs(glm::length(vertex.normal) - 1.0f) < 1e-3f, "normal is not normalized");
            Require(std::isfinite(vertex.tangent.x) && std::isfinite(vertex.tangent.y) &&
                    std::isfinite(vertex.tangent.z) && std::isfinite(vertex.tangent.w) &&
                    (vertex.tangent.w == 1.0f || vertex.tangent.w == -1.0f),
                    "tangent is non-finite or has invalid handedness");
            Require(std::isfinite(vertex.windWeight) && vertex.windWeight >= 0.0f && vertex.windWeight <= 1.0f,
                    "wind weight is outside [0, 1]");
            Require(vertex.position.z >= -maxGroundEmbedding - 1e-4f, "generated geometry extends below ground");
        }
    }
}

double DistanceToBounds(const glm::vec3& point, const Bounds& bounds) {
    const glm::vec3 clamped = glm::clamp(point, bounds.min, bounds.max);
    return glm::length(point - clamped);
}

void ValidateGeometryInvariants(const ProceduralTreeDefinition& definition, const ProceduralLodData& lod) {
    std::map<std::string, const ProceduralGroup*> groups;
    for (const auto& group : definition.groups) groups.emplace(group.id, &group);
    std::map<std::string, std::size_t> rangeTriangles;
    std::map<std::string, std::size_t> rangeVertices;
    for (const auto& mesh : lod.meshes) {
        std::size_t indexCursor = 0;
        std::size_t vertexCursor = 0;
        for (const auto& range : mesh.groupRanges) {
            Require(!range.group.empty(), "geometry range has no group provenance");
            const auto groupIt = groups.find(range.group);
            Require(groupIt != groups.end(), "geometry range references an unknown group");
            const ProceduralGroup& group = *groupIt->second;
            Require(range.firstIndex == indexCursor && range.baseVertex == vertexCursor,
                    "group ranges do not partition the material batch contiguously");
            Require(range.firstIndex % 3 == 0 && range.indexCount % 3 == 0,
                    "group range is not triangle-aligned");
            Require(range.firstIndex + range.indexCount <= mesh.indices.size() &&
                    range.baseVertex + range.vertexCount <= mesh.vertices.size(),
                    "group range exceeds material batch bounds");
            const bool foliageOwned = group.kind == ProceduralGroupKind::Foliage ||
                                      group.kind == ProceduralGroupKind::GroundClump;
            Require(mesh.material == group.material && mesh.material == (foliageOwned ? "foliage" : "bark"),
                    "group geometry was routed to the wrong material batch");
            const auto statsIt = lod.groupStats.find(range.group);
            Require(statsIt != lod.groupStats.end() &&
                    statsIt->second.foliage == foliageOwned &&
                    statsIt->second.stem != foliageOwned,
                    "group provenance flags disagree with the authored group kind");
            const uint32_t rangeEnd = range.baseVertex + range.vertexCount;
            const double maxEdgeAllowed = group.kind == ProceduralGroupKind::Foliage
                ? 2.2 * std::max(group.cardWidth, group.cardHeight) + 1.0
                : group.kind == ProceduralGroupKind::GroundClump
                    ? 2.2 * std::max(group.bladeWidth.max, group.bladeHeight.max) + 1.0
                    : 2.5 * group.length.max + 2.0 * group.baseRadius;
            for (std::size_t i = range.firstIndex; i < range.firstIndex + range.indexCount; i += 3) {
                const uint32_t ia = mesh.indices[i];
                const uint32_t ib = mesh.indices[i + 1];
                const uint32_t ic = mesh.indices[i + 2];
                Require(ia >= range.baseVertex && ia < rangeEnd &&
                        ib >= range.baseVertex && ib < rangeEnd &&
                        ic >= range.baseVertex && ic < rangeEnd,
                        "group range references vertices outside its own slice");
                const MeshVertex& a = mesh.vertices[ia];
                const MeshVertex& b = mesh.vertices[ib];
                const MeshVertex& c = mesh.vertices[ic];
                const glm::dvec3 pa(a.position);
                const glm::dvec3 pb(b.position);
                const glm::dvec3 pc(c.position);
                const glm::dvec3 cross = glm::cross(pb - pa, pc - pa);
                const double area = glm::length(cross) * 0.5;
                Require(area > 1e-10, "generated triangle is degenerate");
                const double maxEdge = std::max({glm::length(pb - pa), glm::length(pc - pb), glm::length(pa - pc)});
                Require(std::isfinite(maxEdge) && maxEdge > 1e-6 && maxEdge <= maxEdgeAllowed,
                        "generated triangle has an invalid or excessively long edge");
                const glm::dvec3 averageNormal = glm::dvec3(a.normal) + glm::dvec3(b.normal) + glm::dvec3(c.normal);
                if (glm::length(averageNormal) > 1e-6) {
                    const glm::dvec3 faceNormal = glm::normalize(cross);
                    Require(glm::dot(faceNormal, glm::normalize(averageNormal)) > -0.2,
                            "generated triangle winding opposes its vertex normals");
                }
            }
            indexCursor += range.indexCount;
            vertexCursor += range.vertexCount;
            rangeTriangles[range.group] += range.indexCount / 3;
            rangeVertices[range.group] += range.vertexCount;
        }
        Require(indexCursor == mesh.indices.size() && vertexCursor == mesh.vertices.size(),
                "group ranges do not cover the full material batch");
    }
    std::size_t totalTriangles = 0;
    std::size_t totalVertices = 0;
    for (const auto& [groupId, stats] : lod.groupStats) {
        Require(rangeTriangles[groupId] == stats.triangles && rangeVertices[groupId] == stats.vertices,
                "group stats disagree with material range geometry");
        totalTriangles += stats.triangles;
        totalVertices += stats.vertices;
    }
    Require(totalTriangles == lod.stats.triangles && totalVertices == lod.stats.vertices,
            "tree stats disagree with group geometry");
    for (const auto& group : definition.groups) {
        if (group.kind != ProceduralGroupKind::Foliage && group.kind != ProceduralGroupKind::GroundClump) continue;
        const auto statsIt = lod.groupStats.find(group.id);
        if (statsIt == lod.groupStats.end()) continue;
        std::size_t pivots = 0;
        std::size_t normals = 0;
        for (const auto& marker : lod.debugMarkers) {
            if (marker.group != group.id) continue;
            Require(std::isfinite(marker.position.x) && std::isfinite(marker.position.y) &&
                    std::isfinite(marker.position.z) && std::isfinite(marker.direction.x) &&
                    std::isfinite(marker.direction.y) && std::isfinite(marker.direction.z),
                    "foliage debug marker is not finite");
            if (marker.kind == 0) ++pivots;
            if (marker.kind == 1) {
                ++normals;
                Require(std::fabs(glm::length(marker.direction) - 1.0f) < 1e-3f,
                        "foliage normal debug marker is not normalized");
            }
            const auto parentBounds = lod.groupBounds.find(group.parent);
            if (parentBounds != lod.groupBounds.end()) {
                const double tolerance = group.kind == ProceduralGroupKind::Foliage
                    ? std::max(0.5, std::max(group.cardWidth, group.cardHeight))
                    : std::max(0.5, group.bladeHeight.max + group.groundEmbedding);
                Require(DistanceToBounds(marker.position, parentBounds->second) <= tolerance,
                        "foliage debug marker is detached from its parent group bounds");
            }
        }
        if (statsIt->second.foliageCards <= 512) {
            Require(pivots == statsIt->second.foliageCards && normals == statsIt->second.foliageCards,
                    "foliage attachment/normal marker counts do not match generated cards");
        }
    }
    const auto rootsBounds = lod.groupBounds.find("roots");
    if (rootsBounds != lod.groupBounds.end()) {
        Require(rootsBounds->second.min.z >= -1e-5f,
                "root geometry extends below ground");
        Require(rangeTriangles["roots"] > 0 && rangeVertices["roots"] > 0,
                "root provenance range is empty");
    }
}

void TestCurves() {
    DistributionCurve curve = DistributionCurve::Linear(1.0, 0.0);
    Require(std::fabs(curve.Evaluate(0.0) - 1.0) < 1e-9 && std::fabs(curve.Evaluate(0.5) - 0.5) < 1e-9 &&
            std::fabs(curve.Evaluate(1.0)) < 1e-9, "linear curve did not evaluate correctly");
    std::string error;
    Require(curve.Validate(&error), "linear curve did not validate");
    DistributionCurve bad;
    bad.points = {{0.5, 0.0}, {1.0, 1.0}};
    Require(!bad.Validate(&error), "curve not starting at x=0 was accepted");
    bad.points = {{0.0, 0.0}, {0.5, 0.3}, {0.5, 0.4}, {1.0, 1.0}};
    Require(!bad.Validate(&error), "non-increasing curve was accepted");
}

void TestPresetsAndDeterminism() {
    for (const auto preset : {ProceduralPreset::Pine, ProceduralPreset::Birch, ProceduralPreset::Maple,
                              ProceduralPreset::Broadleaf, ProceduralPreset::Bush, ProceduralPreset::Grass}) {
        auto definition = MakeProceduralPreset(preset);
        std::string error;
        Require(definition.Validate(&error), std::string(ProceduralPresetName(preset)) + ": " + error);
        const double embedding = MaxGroundEmbedding(definition);
        const auto first = GenerateProceduralVariant(definition, 0);
        Require(bool(first), std::string(ProceduralPresetName(preset)) + " generation failed: " + first.error);
        Require(first.variant->lods.size() == definition.lod.count, "preset did not generate all LODs");
        const auto again = GenerateProceduralVariant(definition, 0);
        Require(bool(again), "second generation failed");
        for (std::size_t l = 0; l < first.variant->lods.size(); ++l) {
            Require(SameMesh(first.variant->lods[l], again.variant->lods[l]), "procedural generation is not deterministic");
            ValidateMeshVertices(first.variant->lods[l], embedding);
            ValidateGeometryInvariants(definition, first.variant->lods[l]);
            Require(first.variant->lods[l].stats.triangles <= definition.budget.maxTriangles,
                    "preset exceeded its triangle budget");
        }
        Require(first.variant->lods[0].stats.triangles >= first.variant->lods[1].stats.triangles &&
                first.variant->lods[1].stats.triangles >= first.variant->lods.back().stats.triangles,
                "preset LODs do not reduce triangle count");
        const struct {
            ProceduralPreset preset;
            uint32_t minTriangles;
            uint32_t maxTriangles;
        } speciesTargets[] = {
            {ProceduralPreset::Pine, 1500, 2000}, {ProceduralPreset::Birch, 1200, 1800},
            {ProceduralPreset::Maple, 1500, 2000}, {ProceduralPreset::Broadleaf, 2000, 3500},
            {ProceduralPreset::Bush, 150, 400}, {ProceduralPreset::Grass, 8, 32},
        };
        for (const auto& speciesTarget : speciesTargets) {
            if (speciesTarget.preset != preset) continue;
            Require(definition.budget.maxTriangles == speciesTarget.maxTriangles,
                    std::string(ProceduralPresetName(preset)) + " does not use its target triangle budget");
            Require(first.variant->lods[0].stats.triangles >= speciesTarget.minTriangles &&
                    first.variant->lods[0].stats.triangles <= speciesTarget.maxTriangles,
                    std::string(ProceduralPresetName(preset)) + " LOD0 falls outside its target triangle range");
        }
        for (std::size_t l = 1; l < first.variant->lods.size(); ++l) {
            const auto& baseBounds = first.variant->lods[0].bounds;
            const auto& lodBounds = first.variant->lods[l].bounds;
            const glm::vec3 baseCenter = 0.5f * (baseBounds.min + baseBounds.max);
            const glm::vec3 lodCenter = 0.5f * (lodBounds.min + lodBounds.max);
            const float baseExtent = std::max(baseBounds.max.x - baseBounds.min.x, baseBounds.max.y - baseBounds.min.y);
            Require(lodBounds.max.z >= baseBounds.max.z * 0.75f,
                    "preset LOD height collapsed relative to LOD0");
            Require(glm::length(glm::vec2(lodCenter.x - baseCenter.x, lodCenter.y - baseCenter.y)) <=
                    0.35f * baseExtent + 0.5f,
                    "preset LOD silhouette shifted excessively relative to LOD0");
        }
        for (uint32_t variant = 1; variant < definition.variants; ++variant) {
            const auto generated = GenerateProceduralVariant(definition, variant);
            Require(bool(generated), std::string(ProceduralPresetName(preset)) +
                    " preset variant generation failed: " + generated.error);
            for (std::size_t l = 0; l < generated.variant->lods.size(); ++l) {
                ValidateMeshVertices(generated.variant->lods[l], embedding);
                ValidateGeometryInvariants(definition, generated.variant->lods[l]);
                Require(generated.variant->lods[l].stats.triangles <= definition.budget.maxTriangles,
                        "preset variant exceeded its triangle budget");
                if (l > 0) {
                    Require(generated.variant->lods[l].stats.triangles <=
                            generated.variant->lods[l - 1].stats.triangles,
                            "preset variant LOD triangle count increased");
                }
            }
            Require(!SameMesh(first.variant->lods[0], generated.variant->lods[0]),
                    "procedural variants are identical");
        }
        for (uint64_t seedSalt : {uint64_t{0x1234567ULL}, uint64_t{0xfedcba98ULL}}) {
            auto reseeded = definition;
            reseeded.seed ^= seedSalt;
            const auto generated = GenerateProceduralVariant(reseeded, 0);
            Require(bool(generated), std::string(ProceduralPresetName(preset)) +
                    " reseeded preset generation failed: " + generated.error);
            ValidateMeshVertices(generated.variant->lods[0], embedding);
            ValidateGeometryInvariants(reseeded, generated.variant->lods[0]);
            Require(generated.variant->lods[0].stats.triangles <= reseeded.budget.maxTriangles,
                    "reseeded preset exceeded its triangle budget");
        }
    }
}

void TestHierarchyAndIndependentStreams() {
    auto definition = MakeProceduralPreset(ProceduralPreset::Pine);
    const auto base = GenerateProceduralLod(definition, 0, 0);
    Require(bool(base), base.error);

    // Editing the foliage group must not change stem bounds.
    auto edited = definition;
    auto& needles = *std::find_if(edited.groups.begin(), edited.groups.end(),
                                  [](const ProceduralGroup& g) { return g.id == "needles"; });
    needles.orientationVariation = 95.0;
    needles.cardWidth = 1.4;
    needles.seed = 77;
    const auto changed = GenerateProceduralLod(edited, 0, 0);
    Require(bool(changed), changed.error);
    Require(SameBounds(base.lod->groupBounds.at("trunk"), changed.lod->groupBounds.at("trunk")),
            "editing foliage changed trunk geometry bounds");
    Require(SameBounds(base.lod->groupBounds.at("branches_lower"), changed.lod->groupBounds.at("branches_lower")),
            "editing foliage changed branch geometry bounds");
    Require(!SameBounds(base.lod->groupBounds.at("needles"), changed.lod->groupBounds.at("needles")),
            "editing foliage did not change foliage geometry");

    // Changing the branch group seed must not change the trunk stream.
    auto branchSeedChanged = definition;
    auto& branches = *std::find_if(branchSeedChanged.groups.begin(), branchSeedChanged.groups.end(),
                                   [](const ProceduralGroup& g) { return g.id == "branches_lower"; });
    branches.seed = 12345;
    const auto branchChanged = GenerateProceduralLod(branchSeedChanged, 0, 0);
    Require(bool(branchChanged), branchChanged.error);
    Require(SameBounds(base.lod->groupBounds.at("trunk"), branchChanged.lod->groupBounds.at("trunk")),
            "changing a branch seed randomised the unrelated trunk");
    Require(!SameBounds(base.lod->groupBounds.at("branches_lower"), branchChanged.lod->groupBounds.at("branches_lower")),
            "changing a branch seed did not change branch geometry");

    // Disabling a parent removes its generated children.
    auto disabled = definition;
    auto& disabledBranches = *std::find_if(disabled.groups.begin(), disabled.groups.end(),
                                           [](const ProceduralGroup& g) { return g.id == "branches_lower"; });
    disabledBranches.enabled = false;
    const auto pruned = GenerateProceduralLod(disabled, 0, 0);
    Require(bool(pruned), pruned.error);
    Require(pruned.lod->groupBounds.count("trunk") == 1 && pruned.lod->groupBounds.count("branches_lower") == 0 &&
            pruned.lod->groupBounds.count("twigs_lower") == 0 && pruned.lod->groupBounds.count("needles") == 0,
            "disabling a parent group did not prune its child geometry");
    Require(pruned.lod->stats.triangles < base.lod->stats.triangles,
            "disabled branch group did not reduce triangle count");

    // LOD retention and radial reduction.
    const auto lod2 = GenerateProceduralLod(definition, 0, 2);
    Require(bool(lod2), lod2.error);
    Require(lod2.lod->stats.triangles < base.lod->stats.triangles, "LOD2 did not reduce triangles");
    Require(lod2.lod->stats.instances < base.lod->stats.instances, "LOD2 did not reduce instances");
    Require(lod2.lod->stats.vertices < base.lod->stats.vertices, "LOD2 did not reduce vertices");
}

void TestInvalidAndBudgets() {
    auto definition = MakeProceduralPreset(ProceduralPreset::Pine);
    std::string error;
    {
        auto bad = definition;
        bad.groups[1].id = bad.groups[2].id;
        Require(!bad.Validate(&error), "duplicate group id was accepted");
    }
    {
        auto bad = definition;
        bad.groups[2].parent = "missing_parent";
        Require(!bad.Validate(&error), "unknown parent was accepted");
    }
    {
        auto bad = definition;
        bad.groups[1].parent = "twigs"; // trunk under twig creates a cycle/disallowed parent
        Require(!bad.Validate(&error), "invalid trunk parent was accepted");
    }
    {
        auto bad = definition;
        auto& foliage = *std::find_if(bad.groups.begin(), bad.groups.end(),
                                      [](const ProceduralGroup& g) { return g.id == "needles"; });
        foliage.material = "missing_material";
        Require(!bad.Validate(&error), "unknown material was accepted");
    }
    {
        auto bad = definition;
        bad.groups[2].count = {2.5, 4.0};
        Require(!bad.Validate(&error), "non-integer count range was accepted");
    }
    {
        auto bad = definition;
        bad.groups[2].growthCurve.points = {{0.0, 0.0}};
        Require(!bad.Validate(&error), "invalid growth curve was accepted");
    }
    {
        auto bad = definition;
        bad.budget.maxTriangles = 20;
        const auto result = GenerateProceduralLod(bad, 0, 0);
        Require(!result && result.error.find("max_triangles") != std::string::npos,
                "triangle budget overflow was not rejected");
    }
    {
        auto bad = definition;
        bad.budget.maxInstances = 1;
        const auto result = GenerateProceduralLod(bad, 0, 0);
        Require(!result && result.error.find("max_instances") != std::string::npos,
                "instance budget overflow was not rejected");
    }
    {
        auto bad = definition;
        bad.budget.maxDepth = 2;
        const auto result = GenerateProceduralLod(bad, 0, 0);
        Require(!result, "depth budget overflow was not rejected");
    }
    {
        auto bad = definition;
        bad.groups.resize(1);
        Require(!bad.Validate(&error), "tree with only root group was accepted");
    }
}

void TestSerializationAndCompile() {
    const auto root = fs::temp_directory_path() / ("crescendo-grove-procedural-" + std::to_string(
        static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count())));
    fs::create_directories(root / "assets");
    auto& vfs = VirtualFileSystem::Get();
    vfs.SetProjectRoot(root.string());

    {
        const std::string textureDirectory = "assets/grove/placeholder_textures";
        const auto generatedPreset = MakeProceduralPreset(ProceduralPreset::Pine, textureDirectory);
        std::string textureError;
        Require(WritePresetPlaceholderTextures(ProceduralPreset::Pine, textureDirectory, &textureError),
                "placeholder texture generation failed: " + textureError);
        for (const auto& material : generatedPreset.materials) {
            Require(!material.baseColorTexture.empty() &&
                    fs::is_regular_file(root / material.baseColorTexture),
                    "placeholder texture was not written: " + material.baseColorTexture);
        }
        for (const std::string& relative : {textureDirectory + "/pine_bark.png",
                                            textureDirectory + "/pine_foliage.png"}) {
            const auto png = VirtualFileSystem::Get().ReadFile(relative);
            Crescendo::RawImageData image = Crescendo::ImageLoader::decodeStandardTexture(png.data(), png.size());
            Require(image.pixels != nullptr && image.width > 0 && image.height > 0,
                    "placeholder texture could not be decoded: " + relative);
            long sumR = 0, sumG = 0, sumB = 0;
            int count = 0;
            for (int i = 0; i < image.width * image.height; ++i) {
                const unsigned char* pixel = image.pixels + static_cast<std::size_t>(i) * 4;
                if (pixel[3] < 115) continue;
                sumR += pixel[0];
                sumG += pixel[1];
                sumB += pixel[2];
                ++count;
            }
            image.free();
            Require(count > 0 && std::abs(sumR - sumG) <= count && std::abs(sumR - sumB) <= count,
                    "placeholder texture bakes baseColor into RGB and double-tints foliage");
        }
        const fs::path barkPath = root / "assets/grove/placeholder_textures/pine_bark.png";
        const std::string marker = "artist-replacement-marker";
        WriteBytes(barkPath, marker.data(), marker.size());
        Require(WritePresetPlaceholderTextures(ProceduralPreset::Pine, textureDirectory, &textureError),
                "placeholder texture regeneration failed: " + textureError);
        const auto preserved = VirtualFileSystem::Get().ReadFile("assets/grove/placeholder_textures/pine_bark.png");
        Require(std::string(preserved.begin(), preserved.end()) == marker,
                "placeholder texture generation overwrote an existing texture");
    }

    auto definition = MakeProceduralPreset(ProceduralPreset::Pine, "assets/grove/textures");
    definition.name = "Procedural Pine";
    definition.variants = 2;
    definition.budget.maxTriangles = 12000;
    definition.budget.maxVertices = 24000;
    {
        std::string textureError;
        Require(WritePresetPlaceholderTextures(ProceduralPreset::Pine, "assets/grove/textures", &textureError),
                "placeholder atlas generation failed: " + textureError);
        Require(fs::is_regular_file(root / "assets/grove/textures/pine.groveatlas.json"),
                "preset foliage atlas metadata was not written");
    }
    WriteTestPng(root / "assets/grove/textures/pine_bark.png", false);
    WriteTestPng(root / "assets/grove/textures/pine_foliage.png", true);
    std::string error;
    Require(definition.Validate(&error), error);
    Require(definition.Save("assets/species/pine.gtree", &error), error);
    const auto loaded = ProceduralTreeDefinition::Load("assets/species/pine.gtree");
    Require(bool(loaded), loaded.error);
    Require(loaded.definition->ToJson() == definition.ToJson(), "procedural Save/Load did not round-trip");

    const auto badJson = Json::parse(definition.ToJson());
    auto unknown = badJson;
    unknown["unknown_top_field"] = 1;
    Require(!ProceduralTreeDefinition::Parse(unknown.dump()), "unknown top-level field was accepted");
    auto badVersion = badJson;
    badVersion["schema_version"] = 99;
    Require(!ProceduralTreeDefinition::Parse(badVersion.dump()), "unsupported schema version was accepted");

    ProceduralCompileOptions options;
    options.runtimeTreePath = "assets/species/procedural_pine.tree";
    options.bakedDirectory = "assets/grove/baked";
    options.impostor.enabled = true;
    options.impostor.metadataPath = "assets/species/procedural_pine.impostor.json";
    options.impostor.azimuths = 4;
    options.impostor.resolution = 32;
    options.impostor.padding = 2;
    const auto compiled = CompileProceduralRuntime(definition, options);
    Require(bool(compiled), compiled.error);
    Require(compiled.files.size() == 1 + 2 * 3 + 2, "compile did not report all runtime files");
    Require(fs::is_regular_file(root / "assets/species/procedural_pine.tree"), "runtime .tree was not written");
    Require(fs::is_regular_file(root / "assets/grove/baked/procedural_pine_v0_lod0.glb"), "compiled GLB was not written");
    Require(fs::is_regular_file(root / "assets/species/procedural_pine.impostor.json"), "impostor metadata was not written");
    Require(fs::is_regular_file(root / "assets/species/procedural_pine.impostor.png"), "impostor atlas was not written");

    const auto tree = TreeAsset::Load("assets/species/procedural_pine.tree");
    Require(bool(tree), tree.error);
    Require(tree.asset->variants == 2 && tree.asset->parts.size() == 1 &&
            tree.asset->parts[0].variantLods.size() == 2,
            "compiled .tree did not preserve variant_lods");
    const auto parsedTree = TreeAsset::Parse(tree.asset->ToJson());
    Require(parsedTree && parsedTree.asset->parts[0].variantLods.size() == 2,
            "compiled .tree variant_lods did not round-trip");
    Require(parsedTree.asset->parts[0].variantLods[1][0].find("_v1_lod0.glb") != std::string::npos,
            "compiled variant LOD path is wrong");

    const auto prepared = Prepare(*tree.asset);
    Require(bool(prepared), prepared.error);
    Require(prepared.species->variants.size() == 2, "prepared species did not have two procedural variants");
    Require(prepared.species->variants[0].lods.size() == 3 && prepared.species->variants[1].lods.size() == 3,
            "prepared species did not have three LODs per variant");
    Require(prepared.species->variants[0].lods[0].meshes.size() == 2,
            "compiled procedural LOD did not contain bark and foliage batches");
    Require(prepared.species->variants[0].lods[2].meshes.size() <= 2 &&
            prepared.species->variants[0].lods[2].meshes[0].indices.size() <
            prepared.species->variants[0].lods[0].meshes[0].indices.size(),
            "compiled LOD2 did not reduce the trunk/bark geometry");
    const auto cpuVariant = GenerateProceduralVariant(definition, 0);
    Require(bool(cpuVariant), "CPU comparison generation failed: " + cpuVariant.error);
    for (std::size_t l = 0; l < cpuVariant.variant->lods.size(); ++l) {
        const auto& cpuLod = cpuVariant.variant->lods[l];
        const auto& compiledLod = prepared.species->variants[0].lods[l];
        Require(compiledLod.meshes.size() == cpuLod.meshes.size(),
                "compiled GLB primitive count differs from CPU material batches");
        std::size_t compiledVertices = 0;
        std::size_t compiledIndices = 0;
        for (std::size_t m = 0; m < cpuLod.meshes.size(); ++m) {
            Require(compiledLod.meshes[m].vertices.size() == cpuLod.meshes[m].vertices.size() &&
                    compiledLod.meshes[m].indices.size() == cpuLod.meshes[m].indices.size(),
                    "compiled GLB vertex/index topology differs from CPU generation");
            compiledVertices += compiledLod.meshes[m].vertices.size();
            compiledIndices += compiledLod.meshes[m].indices.size();
        }
        Require(compiledVertices == cpuLod.stats.vertices && compiledIndices == cpuLod.stats.indices,
                "compiled GLB geometry totals differ from CPU generation");
        const glm::vec3 cpuExtent = cpuLod.bounds.max - cpuLod.bounds.min;
        const glm::vec3 compiledExtent = compiledLod.bounds.max - compiledLod.bounds.min;
        Require(glm::length(cpuExtent - compiledExtent) < 1e-4f,
                "compiled GLB bounds differ from CPU generation");
    }
    const auto& variantA = prepared.species->variants[0].lods.front();
    const auto& variantB = prepared.species->variants[1].lods.front();
    bool variantsDiffer = !SameBounds(variantA.bounds, variantB.bounds);
    if (!variantsDiffer && variantA.meshes.size() == variantB.meshes.size()) {
        variantsDiffer = variantA.meshes.front().vertices.front().position !=
                         variantB.meshes.front().vertices.front().position;
    }
    Require(variantsDiffer, "compiled procedural variants are identical");

    int texturedSources = 0;
    bool foundFoliageAlpha = false;
    for (const auto& source : prepared.species->sources) {
        SourceMaterialCapture capture;
        std::string captureError;
        if (!LoadSourceMaterialCapture(source, capture, captureError)) continue;
        if (capture.width == 0 || capture.height == 0 || capture.rgba.empty()) continue;
        ++texturedSources;
        bool transparent = false;
        bool opaque = false;
        for (std::size_t i = 3; i < capture.rgba.size(); i += 4) {
            transparent |= capture.rgba[i] < 128;
            opaque |= capture.rgba[i] >= 200;
        }
        foundFoliageAlpha |= transparent && opaque;
    }
    Require(texturedSources >= 2 && foundFoliageAlpha,
            "compiled GLB materials did not preserve embedded bark/alpha foliage textures");

    auto badTree = *tree.asset;
    badTree.parts[0].variantLods.resize(1);
    Require(!badTree.Validate(&error), "mismatched variant_lods count was accepted");

    const auto impostorText = [&] {
        std::ifstream input(root / "assets/species/procedural_pine.impostor.json", std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    }();
    const auto impostor = ParseImpostorMetadata(impostorText);
    Require(bool(impostor), impostor.error);
    Require(impostor.metadata->speciesId == "procedural_pine" && impostor.metadata->variant == 0 &&
            impostor.metadata->lod == 0 && impostor.metadata->azimuthCount == 4 &&
            impostor.metadata->viewResolution == 32 && impostor.metadata->atlasWidth == 128,
            "compiled impostor metadata is incorrect");

    auto missingTexture = definition;
    missingTexture.materials[0].baseColorTexture = "assets/grove/textures/does_not_exist.png";
    missingTexture.id = "procedural_missing_texture";
    const auto failedCompile = CompileProceduralRuntime(missingTexture, options);
    Require(!failedCompile && failedCompile.error.find("texture") != std::string::npos,
            "missing material texture was not rejected by the compiler");

    vfs.SetProjectRoot({});
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

void WriteAtlasPng(const fs::path& path, int width, int height) {
    std::vector<unsigned char> rgba(static_cast<std::size_t>(width) * height * 4, 0);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4;
            rgba[offset + 0] = static_cast<unsigned char>((x * 255) / std::max(1, width - 1));
            rgba[offset + 1] = static_cast<unsigned char>((y * 255) / std::max(1, height - 1));
            rgba[offset + 2] = 120;
            rgba[offset + 3] = ((x + y) % 3 == 0) ? 0 : 255;
        }
    }
    std::vector<unsigned char> png;
    Require(stbi_write_png_to_func(AppendPng, &png, width, height, 4, rgba.data(), width * 4) != 0 && !png.empty(),
            "could not encode custom test PNG");
    WriteBytes(path, png.data(), png.size());
}

ProceduralTreeDefinition MakeCardTestDefinition(const std::string& atlasPath) {
    ProceduralTreeDefinition definition;
    definition.id = "card_test";
    definition.name = "Card Test";
    definition.seed = 2026;
    definition.variants = 1;
    definition.materials = {
        ProceduralMaterial{"bark", {0.4f, 0.3f, 0.2f, 1.0f}, "", 0.9f, 0.0f, false, false, 0.5f},
        ProceduralMaterial{"foliage", {0.2f, 0.5f, 0.2f, 1.0f}, "", 0.9f, 0.0f, true, true, 0.45f},
    };
    ProceduralGroup tree;
    tree.id = "tree";
    tree.kind = ProceduralGroupKind::Tree;
    definition.groups.push_back(tree);
    ProceduralGroup trunk;
    trunk.id = "trunk";
    trunk.kind = ProceduralGroupKind::Trunk;
    trunk.parent = "tree";
    trunk.length = {4.0, 4.0};
    trunk.baseRadius = 0.25;
    trunk.tipRadius = 0.08;
    trunk.taper = 0.8;
    trunk.radialResolution = 6;
    trunk.longitudinalResolution = 3;
    trunk.count = {1.0, 1.0};
    trunk.material = "bark";
    trunk.windStart = 0.02;
    trunk.windEnd = 0.2;
    definition.groups.push_back(trunk);
    ProceduralGroup leaves;
    leaves.id = "leaves";
    leaves.kind = ProceduralGroupKind::Foliage;
    leaves.parent = "trunk";
    leaves.count = {5.0, 5.0};
    leaves.attachStart = 0.45;
    leaves.attachEnd = 1.0;
    leaves.growthCurve = DistributionCurve::Linear(1.0, 0.8);
    leaves.azimuth = {0.0, 360.0};
    leaves.scaleVariation = {1.0, 1.0};
    leaves.orientationVariation = 0.0;
    leaves.cardWidth = 1.2;
    leaves.cardHeight = 0.9;
    leaves.foliageAtlas = atlasPath;
    leaves.cardMode = FoliageCardMode::SingleQuad;
    leaves.cardSegments = 3;
    leaves.bendAmount = 0.25;
    leaves.foldAngle = 45.0;
    leaves.preserveAspect = false;
    leaves.randomRotation = true;
    leaves.horizontalMirror = false;
    leaves.surfaceAlignment = 0.85;
    leaves.attachmentPivotU = 0.5;
    leaves.attachmentPivotV = 1.0;
    leaves.overrideAtlasPivot = false;
    leaves.arrangement = FoliageArrangement::Random;
    leaves.tipClustering = 0.1;
    leaves.radialSpread = 0.1;
    leaves.spacingJitter = 0.1;
    leaves.upwardBias = 0.1;
    leaves.gravity = 0.1;
    leaves.windStart = 0.6;
    leaves.windEnd = 1.0;
    leaves.material = "foliage";
    definition.groups.push_back(leaves);
    definition.budget.maxTriangles = 50000;
    definition.budget.maxVertices = 120000;
    return definition;
}

void TestFoliageAtlasAndCards() {
    const fs::path root = fs::temp_directory_path() / ("crescendo-grove-atlas-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "assets/atlas");
    auto& vfs = VirtualFileSystem::Get();
    vfs.SetProjectRoot(root.string());

    WriteAtlasPng(root / "assets/atlas/test.png", 64, 32);
    FoliageAtlas atlas;
    atlas.id = "test_atlas";
    atlas.name = "Test Foliage Atlas";
    atlas.texture = "assets/atlas/test.png";
    atlas.textureWidth = 64;
    atlas.textureHeight = 32;
    atlas.alphaCutoff = 0.35f;
    atlas.doubleSided = true;
    atlas.paddingPixels = 2;
    atlas.uvInset = 0.02;
    atlas.regions = {
        FoliageAtlasRegion{"a", 0.0, 0.0, 0.5, 0.5, 0.5, 1.0, 1.2, 1.0, true, true, true},
        FoliageAtlasRegion{"b", 0.5, 0.0, 1.0, 0.5, 0.25, 0.75, 1.0, 1.0, 3.0, true, true, true},
        FoliageAtlasRegion{"disabled", 0.0, 0.5, 0.5, 1.0, 0.5, 1.0, 1.0, 1.0, 20.0, true, true, false},
    };
    std::string error;
    Require(atlas.Validate(&error), "valid foliage atlas did not validate: " + error);
    Require(atlas.Save("assets/atlas/test.groveatlas.json", &error), "atlas save failed: " + error);
    const auto loaded = LoadFoliageAtlas("assets/atlas/test.groveatlas.json");
    Require(bool(loaded) && loaded.atlas->ToJson() == atlas.ToJson(), "atlas save/load did not round-trip");
    uint32_t width = 0;
    uint32_t height = 0;
    Require(ReadFoliageAtlasTextureInfo(atlas.texture, width, height, &error) && width == 64 && height == 32,
            "atlas texture dimensions were not read: " + error);
    Require(!ReadFoliageAtlasTextureInfo("assets/atlas/missing.png", width, height, &error),
            "missing atlas texture header was accepted");

    {
        const auto invalid = ParseFoliageAtlas("{ malformed");
        Require(!invalid, "malformed atlas JSON was accepted");
        Json document = Json::parse(atlas.ToJson());
        document["unknown_field"] = 1;
        Require(!ParseFoliageAtlas(document.dump()), "unknown atlas JSON field was accepted");
    }
    {
        FoliageAtlas duplicate = atlas;
        duplicate.regions[1].id = duplicate.regions[0].id;
        Require(!duplicate.Validate(&error), "duplicate atlas region id was accepted");
        FoliageAtlas outOfBounds = atlas;
        outOfBounds.regions[0].u1 = 1.2;
        Require(!outOfBounds.Validate(&error), "out-of-bounds atlas region was accepted");
        FoliageAtlas tooSmall = atlas;
        tooSmall.uvInset = 0.05;
        tooSmall.regions[0] = FoliageAtlasRegion{"tiny", 0.1, 0.1, 0.15, 0.15, 0.5, 1.0, 1.0, 1.0, 1.0, true, true, true};
        Require(!tooSmall.Validate(&error), "atlas region smaller than uv inset was accepted");
        Require(!ResolveFoliageAtlasUv(tooSmall, tooSmall.regions[0]).has_value(),
                "UV inset resolution accepted a tiny region");
        FoliageAtlas zeroWeight = atlas;
        for (auto& region : zeroWeight.regions) region.weight = 0.0;
        Require(!zeroWeight.Validate(&error), "atlas with no positive selection weight was accepted");
        FoliageAtlas badTexture = atlas;
        badTexture.texture = "assets/atlas/test.bmp";
        Require(!badTexture.Validate(&error), "non-PNG/JPEG atlas texture extension was accepted");
        Require(!ParseFoliageCardMode("not_a_mode").has_value() && !ParseFoliageArrangement("not_an_arrangement").has_value(),
                "invalid foliage card mode or arrangement name was parsed");
        Require(FoliageCardModeName(FoliageCardMode::FoldedCard) == "folded_card" &&
                ParseFoliageCardMode("triple_crossed_cards") == FoliageCardMode::TripleCrossedCards &&
                FoliageArrangementName(FoliageArrangement::TipClusters) == "tip_clusters" &&
                ParseFoliageArrangement("alternating") == FoliageArrangement::Alternating,
                "foliage mode/arrangement name parsing is inconsistent");
    }
    {
        const auto rect = ResolveFoliageAtlasUv(atlas, atlas.regions[0]);
        Require(rect && std::fabs(rect->u0 - 0.02) < 1e-9 && std::fabs(rect->v0 - 0.02) < 1e-9 &&
                std::fabs(rect->u1 - 0.48) < 1e-9 && std::fabs(rect->v1 - 0.48) < 1e-9,
                "atlas UV inset resolution is incorrect");
        const auto secondRow = ResolveFoliageAtlasUv(atlas, atlas.regions[2]);
        Require(secondRow && secondRow->u0 == 0.0 + 0.02 && secondRow->v0 == 0.5 + 0.02,
                "second-row atlas UV inset resolution is incorrect");
        Require(std::fabs(FoliageAtlasRegionAspect(atlas, atlas.regions[0]) - 2.0) < 1e-9,
                "atlas region pixel aspect is incorrect");
        int counts[3] = {0, 0, 0};
        for (uint64_t seed = 0; seed < 4096; ++seed) {
            const auto* first = SelectFoliageAtlasRegion(atlas, seed);
            const auto* second = SelectFoliageAtlasRegion(atlas, seed);
            Require(first && first == second, "weighted atlas selection is not deterministic");
            Require(first->id != "disabled", "disabled atlas region was selected");
            if (first->id == "a") ++counts[0];
            else if (first->id == "b") ++counts[1];
            else ++counts[2];
        }
        Require(counts[0] > 0 && counts[1] > counts[0] && counts[2] == 0,
                "weighted atlas selection did not respect weights/disabled regions");
    }

    const std::string textureDirectory = "assets/grove/procedural/textures";
    for (const auto preset : {ProceduralPreset::Pine, ProceduralPreset::Birch, ProceduralPreset::Maple,
                              ProceduralPreset::Broadleaf, ProceduralPreset::Bush, ProceduralPreset::Grass}) {
        Require(WritePresetPlaceholderTextures(preset, textureDirectory, &error),
                std::string(ProceduralPresetName(preset)) + " placeholder textures failed: " + error);
    }
    {
        const std::string pineAtlasPath = textureDirectory + "/pine.groveatlas.json";
        const auto pineAtlas = LoadFoliageAtlas(pineAtlasPath);
        Require(bool(pineAtlas) && pineAtlas.atlas->regions.size() == 4,
                "starter pine foliage atlas was not written/loaded");
        auto definition = MakeProceduralPreset(ProceduralPreset::Pine, textureDirectory);
        std::vector<ProceduralMaterial> resolved;
        for (auto& material : definition.materials) {
            if (material.id == "foliage") {
                material.baseColorTexture = "assets/atlas/stale.png";
                material.alphaMasked = false;
                material.doubleSided = false;
                material.alphaCutoff = 0.9f;
            }
        }
        definition.budget.maxTriangles = 2000;
        Require(ResolveProceduralFoliageMaterials(definition, definition.materials, resolved, &error),
                "atlas material resolution failed: " + error);
        Require(resolved.size() == definition.materials.size(), "resolved material count changed");
        for (const auto& material : resolved) {
            if (material.id == "foliage") {
                Require(material.baseColorTexture == pineAtlas.atlas->texture && material.alphaMasked &&
                        material.doubleSided &&
                        std::fabs(material.alphaCutoff - pineAtlas.atlas->alphaCutoff) < 1e-6f,
                        "atlas did not override foliage material texture/alpha/double-sided state");
            } else {
                Require(material.baseColorTexture == textureDirectory + "/pine_bark.png",
                        "atlas resolution modified the bark material");
            }
        }
        auto missingAtlas = definition;
        for (auto& group : missingAtlas.groups) {
            if (group.kind == ProceduralGroupKind::Foliage) group.foliageAtlas = "assets/missing.groveatlas.json";
        }
        Require(!ResolveProceduralFoliageMaterials(missingAtlas, missingAtlas.materials, resolved, &error),
                "missing foliage atlas was not rejected during material resolution");
        auto nonFoliageAtlas = definition;
        for (auto& group : nonFoliageAtlas.groups) {
            if (group.kind == ProceduralGroupKind::Trunk) group.foliageAtlas = pineAtlasPath;
        }
        Require(!nonFoliageAtlas.Validate(&error), "non-foliage group atlas reference was accepted");
        auto missingMaterial = definition;
        for (auto& group : missingMaterial.groups) {
            if (group.kind == ProceduralGroupKind::Foliage) group.material = "missing_material";
        }
        Require(!ResolveProceduralFoliageMaterials(missingMaterial, missingMaterial.materials, resolved, &error),
                "missing foliage material was not rejected");

        const struct {
            ProceduralPreset preset;
            uint32_t budget;
        } targets[] = {
            {ProceduralPreset::Pine, 2000}, {ProceduralPreset::Birch, 1800},
            {ProceduralPreset::Maple, 2000}, {ProceduralPreset::Broadleaf, 3500},
            {ProceduralPreset::Bush, 400}, {ProceduralPreset::Grass, 32},
        };
        for (const auto& target : targets) {
            const auto preset = MakeProceduralPreset(target.preset, textureDirectory);
            Require(preset.budget.maxTriangles == target.budget,
                    std::string(ProceduralPresetName(target.preset)) + " budget target is wrong");
            for (uint32_t variant = 0; variant < preset.variants; ++variant) {
                const auto generated = GenerateProceduralVariant(preset, variant);
                Require(bool(generated), std::string(ProceduralPresetName(target.preset)) + " atlas generation failed: " +
                        generated.error);
                Require(generated.variant->lods.front().stats.triangles <= target.budget,
                        std::string(ProceduralPresetName(target.preset)) + " exceeded its LOD0 target budget");
                for (std::size_t i = 1; i < generated.variant->lods.size(); ++i) {
                    Require(generated.variant->lods[i].stats.triangles <= generated.variant->lods[i - 1].stats.triangles,
                            std::string(ProceduralPresetName(target.preset)) + " LOD triangle count increased");
                }
            }
        }
        const auto grass = MakeProceduralPreset(ProceduralPreset::Grass, textureDirectory);
        const auto bush = MakeProceduralPreset(ProceduralPreset::Bush, textureDirectory);
        bool grassFolded = false;
        for (const auto& group : grass.groups) if (group.cardMode == FoliageCardMode::FoldedCard) grassFolded = true;
        bool bushCrossed = false, bushBent = false;
        for (const auto& group : bush.groups) {
            bushCrossed |= group.cardMode == FoliageCardMode::CrossedCards;
            bushBent |= group.cardMode == FoliageCardMode::BentCard;
        }
        Require(grassFolded && bushCrossed && bushBent, "starter species do not demonstrate the requested card modes");
    }

    {
        const std::string atlasPath = textureDirectory + "/pine.groveatlas.json";
        const auto pineAtlas = LoadFoliageAtlas(atlasPath);
        Require(bool(pineAtlas), "card test atlas missing");
        std::vector<FoliageAtlasUvRect> sampleRects;
        for (const auto& region : pineAtlas.atlas->regions) {
            if (region.enabled && region.weight > 0.0) {
                const auto rect = ResolveFoliageAtlasUv(*pineAtlas.atlas, region);
                Require(rect.has_value(), "pine atlas region UV inset resolution failed");
                sampleRects.push_back(*rect);
            }
        }
        struct ModeExpectation {
            FoliageCardMode mode;
            uint32_t triangles[3];
            uint32_t vertices[3];
        };
        const ModeExpectation expectations[] = {
            {FoliageCardMode::SingleQuad, {2, 2, 2}, {4, 4, 4}},
            {FoliageCardMode::BentCard, {6, 4, 2}, {8, 6, 4}},
            {FoliageCardMode::CrossedCards, {4, 4, 2}, {8, 8, 4}},
            {FoliageCardMode::TripleCrossedCards, {6, 4, 2}, {12, 8, 4}},
            {FoliageCardMode::FoldedCard, {12, 8, 4}, {12, 9, 6}},
        };
        for (const auto& expectation : expectations) {
            for (uint32_t lod = 0; lod < 3; ++lod) {
                Require(FoliageCardTriangleCount(expectation.mode, 3, lod) == expectation.triangles[lod] &&
                        FoliageCardVertexCount(expectation.mode, 3, lod) == expectation.vertices[lod],
                        "foliage card count helpers disagree with expected LOD geometry");
            }
            auto definition = MakeCardTestDefinition(atlasPath);
            definition.groups[2].cardMode = expectation.mode;
            const auto generated = GenerateProceduralVariant(definition, 0);
            Require(bool(generated), "foliage card mode generation failed: " + generated.error);
            uint32_t previousTriangles = std::numeric_limits<uint32_t>::max();
            for (uint32_t lod = 0; lod < 3; ++lod) {
                const auto& data = generated.variant->lods[lod];
                ValidateMeshVertices(data);
                const uint32_t cards = lod == 0 ? 5 : (lod == 1 ? 3 : 2);
                Require(data.stats.foliageCards == cards, "foliage card count did not follow LOD retention");
                const auto leavesIt = data.groupStats.find("leaves");
                const auto trunkIt = data.groupStats.find("trunk");
                Require(leavesIt != data.groupStats.end() && leavesIt->second.foliage && !leavesIt->second.stem &&
                        trunkIt != data.groupStats.end() && !trunkIt->second.foliage && trunkIt->second.stem,
                        "group provenance foliage/stem flags are incorrect");
                Require(leavesIt->second.triangles == expectation.triangles[lod] * cards &&
                        leavesIt->second.vertices == expectation.vertices[lod] * cards,
                        "generated foliage card triangles/vertices disagree with card mode counts");
                Require(data.stats.triangles <= previousTriangles, "card mode LOD triangle count increased");
                previousTriangles = static_cast<uint32_t>(data.stats.triangles);
                uint32_t regionCards = 0;
                for (const auto& entry : data.foliageRegionCards) {
                    regionCards += entry.second;
                    Require(pineAtlas.atlas->regions.size() == 4 && entry.second > 0,
                            "foliage region card provenance contains an unknown region");
                }
                Require(regionCards == cards && !data.foliageRegionCards.empty() &&
                        data.foliageRegionCards.size() <= 4,
                        "foliage region card provenance is incomplete");
                Require(data.debugMarkers.size() == static_cast<std::size_t>(cards) * 2,
                        "foliage debug marker count is incorrect");
                uint32_t pivotMarkers = 0;
                uint32_t normalMarkers = 0;
                for (const auto& marker : data.debugMarkers) {
                    Require(marker.group == "leaves" && glm::length(marker.direction) > 0.5f,
                            "foliage debug marker provenance/direction is invalid");
                    if (marker.kind == 0) ++pivotMarkers;
                    else if (marker.kind == 1) ++normalMarkers;
                }
                Require(pivotMarkers == cards && normalMarkers == cards, "foliage pivot/normal marker kinds are wrong");
                const ProceduralMeshData* foliageMesh = nullptr;
                const ProceduralGroupRange* leafRange = nullptr;
                for (const auto& mesh : data.meshes) {
                    if (mesh.material != "foliage") continue;
                    foliageMesh = &mesh;
                    for (const auto& range : mesh.groupRanges) {
                        if (range.group == "leaves") leafRange = &range;
                    }
                }
                Require(foliageMesh && leafRange, "foliage group range was not generated");
                for (uint32_t i = 0; i < leafRange->vertexCount; ++i) {
                    const auto& uv = foliageMesh->vertices[leafRange->baseVertex + i].uv0;
                    bool inside = false;
                    for (const auto& rect : sampleRects) {
                        inside |= uv.x >= static_cast<float>(rect.u0) - 1e-4f &&
                                  uv.x <= static_cast<float>(rect.u1) + 1e-4f &&
                                  uv.y >= static_cast<float>(rect.v0) - 1e-4f &&
                                  uv.y <= static_cast<float>(rect.v1) + 1e-4f;
                    }
                    Require(inside, "foliage card UV escaped resolved atlas region inset bounds");
                }
            }
        }
    }

    {
        const std::string atlasPath = textureDirectory + "/pine.groveatlas.json";
        auto base = MakeCardTestDefinition(atlasPath);
        base.groups[2].randomRotation = false;
        auto random = base;
        random.groups[2].arrangement = FoliageArrangement::Random;
        const auto randomA = GenerateProceduralVariant(random, 0);
        const auto randomB = GenerateProceduralVariant(random, 0);
        Require(bool(randomA) && bool(randomB) && SameMesh(randomA.variant->lods[0], randomB.variant->lods[0]),
                "foliage card generation is not deterministic");
        auto alternating = base;
        alternating.groups[2].arrangement = FoliageArrangement::Alternating;
        auto spiral = base;
        spiral.groups[2].arrangement = FoliageArrangement::Spiral;
        auto clusters = base;
        clusters.groups[2].arrangement = FoliageArrangement::TipClusters;
        const auto altGenerated = GenerateProceduralVariant(alternating, 0);
        const auto spiralGenerated = GenerateProceduralVariant(spiral, 0);
        const auto clusterGenerated = GenerateProceduralVariant(clusters, 0);
        Require(bool(altGenerated) && bool(spiralGenerated) && bool(clusterGenerated),
                "foliage arrangement generation failed");
        Require(!SameMesh(randomA.variant->lods[0], spiralGenerated.variant->lods[0]) &&
                !SameMesh(randomA.variant->lods[0], clusterGenerated.variant->lods[0]) &&
                !SameMesh(altGenerated.variant->lods[0], spiralGenerated.variant->lods[0]),
                "foliage arrangement modes produced identical distributions");
        auto spread = base;
        spread.groups[2].radialSpread = 0.0;
        auto spreadOut = base;
        spreadOut.groups[2].radialSpread = 1.0;
        auto biased = base;
        biased.groups[2].upwardBias = 1.0;
        auto mirrored = base;
        mirrored.groups[2].horizontalMirror = true;
        const auto spreadA = GenerateProceduralVariant(spread, 0);
        const auto spreadB = GenerateProceduralVariant(spreadOut, 0);
        const auto biasedGenerated = GenerateProceduralVariant(biased, 0);
        const auto mirroredGenerated = GenerateProceduralVariant(mirrored, 0);
        Require(bool(spreadA) && bool(spreadB) && bool(biasedGenerated) && bool(mirroredGenerated),
                "foliage distribution controls failed to generate");
        Require(!SameMesh(spreadA.variant->lods[0], spreadB.variant->lods[0]) &&
                !SameMesh(spreadA.variant->lods[0], biasedGenerated.variant->lods[0]) &&
                !SameMesh(spreadA.variant->lods[0], mirroredGenerated.variant->lods[0]),
                "radial spread, upward bias or mirror controls had no geometric effect");

        auto capped = base;
        capped.groups[2].count = {600.0, 600.0};
        capped.groups[2].cardMode = FoliageCardMode::CrossedCards;
        const auto cappedGenerated = GenerateProceduralVariant(capped, 0);
        Require(bool(cappedGenerated) && cappedGenerated.variant->lods[0].debugMarkers.size() == 1024 &&
                cappedGenerated.variant->lods[0].stats.foliageCards == 600,
                "foliage debug markers were not capped at 1024");

        auto invalid = base;
        invalid.groups[2].bendAmount = 1.5;
        Require(!invalid.Validate(&error), "invalid bend amount was accepted");
        invalid = base;
        invalid.groups[2].cardSegments = 0;
        Require(!invalid.Validate(&error), "zero card segments was accepted");
        invalid = base;
        invalid.groups[2].surfaceAlignment = 2.0;
        Require(!invalid.Validate(&error), "invalid surface alignment was accepted");
        invalid = base;
        invalid.groups[2].upwardBias = 2.0;
        Require(!invalid.Validate(&error), "invalid upward bias was accepted");
        invalid = base;
        invalid.groups[2].attachmentPivotV = 2.0;
        Require(!invalid.Validate(&error), "invalid attachment pivot was accepted");
    }

    vfs.SetProjectRoot({});
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

ProceduralGroup* FindTestGroup(ProceduralTreeDefinition& definition, const std::string& id) {
    for (auto& group : definition.groups)
        if (group.id == id) return &group;
    return nullptr;
}

const ProceduralGroup* FindTestGroup(const ProceduralTreeDefinition& definition, const std::string& id) {
    for (const auto& group : definition.groups)
        if (group.id == id) return &group;
    return nullptr;
}

ProceduralTreeDefinition MakeBranchTestDefinition() {
    ProceduralTreeDefinition definition;
    definition.id = "branch_test";
    definition.name = "Branch Test";
    definition.seed = 4242;
    definition.variants = 1;
    definition.lod.count = 1;
    definition.budget.maxTriangles = 12000;
    definition.budget.maxVertices = 24000;
    definition.budget.maxGroups = 16;
    definition.budget.maxInstances = 512;
    definition.budget.maxDepth = 8;
    definition.materials = {
        ProceduralMaterial{"bark", {0.42f, 0.34f, 0.25f, 1.0f}, "", 0.9f, 0.0f, false, false, 0.5f},
        ProceduralMaterial{"foliage", {0.26f, 0.46f, 0.20f, 1.0f}, "", 0.85f, 0.0f, true, true, 0.45f},
    };
    ProceduralGroup tree;
    tree.id = "tree";
    tree.kind = ProceduralGroupKind::Tree;
    definition.groups.push_back(tree);
    ProceduralGroup trunk;
    trunk.id = "trunk";
    trunk.kind = ProceduralGroupKind::Trunk;
    trunk.parent = "tree";
    trunk.length = {6.0, 6.0};
    trunk.baseRadius = 0.20;
    trunk.tipRadius = 0.04;
    trunk.taper = 1.0;
    trunk.radialResolution = 5;
    trunk.longitudinalResolution = 4;
    trunk.curvature = 0.0;
    trunk.directionalNoise = 0.0;
    trunk.gravity = 0.0;
    trunk.count = {1.0, 1.0};
    trunk.material = "bark";
    definition.groups.push_back(trunk);
    return definition;
}

ProceduralGroup MakeTestBranchGroup(const std::string& id, const std::string& parent) {
    ProceduralGroup group;
    group.id = id;
    group.kind = ProceduralGroupKind::Branch;
    group.parent = parent;
    group.count = {6.0, 6.0};
    group.length = {1.5, 1.5};
    group.baseRadius = 0.04;
    group.tipRadius = 0.012;
    group.taper = 1.0;
    group.radialResolution = 4;
    group.longitudinalResolution = 2;
    group.curvature = 0.0;
    group.directionalNoise = 0.0;
    group.gravity = 0.0;
    group.branchAngle = {60.0, 60.0};
    group.attachStart = 0.25;
    group.attachEnd = 0.85;
    group.growthCurve = DistributionCurve::Linear(1.0, 1.0);
    group.scaleVariation = {1.0, 1.0};
    group.azimuth = {0.0, 360.0};
    group.material = "bark";
    return group;
}

ProceduralGroup MakeTestFoliageGroup(const std::string& id, const std::string& parent) {
    ProceduralGroup group;
    group.id = id;
    group.kind = ProceduralGroupKind::Foliage;
    group.parent = parent;
    group.count = {16.0, 16.0};
    group.length = {1.0, 1.0};
    group.attachStart = 0.2;
    group.attachEnd = 1.0;
    group.growthCurve = DistributionCurve::Linear(1.0, 1.0);
    group.scaleVariation = {1.0, 1.0};
    group.foliageDensity = 1.0;
    group.cardWidth = 1.0;
    group.cardHeight = 1.0;
    group.cardMode = FoliageCardMode::CrossedCards;
    group.arrangement = FoliageArrangement::Random;
    group.tipClustering = 0.0;
    group.radialSpread = 0.0;
    group.spacingJitter = 0.0;
    group.material = "foliage";
    return group;
}

std::vector<glm::vec3> FoliagePivotPositions(const ProceduralLodData& lod, const std::string& groupId) {
    std::vector<glm::vec3> positions;
    for (const auto& marker : lod.debugMarkers) {
        if (marker.group == groupId && marker.kind == 0) positions.push_back(marker.position);
    }
    return positions;
}

void TestPhase11DBranchDistributionAndForks() {
    std::string error;
    {
        auto definition = MakeBranchTestDefinition();
        auto branch = MakeTestBranchGroup("branches", "trunk");
        branch.count = {6.0, 6.0};
        branch.branchDistribution = BranchDistribution::Whorled;
        branch.branchesPerWhorl = 4;
        branch.whorlCount = 3;
        branch.verticalSpacing = 0.0;
        branch.azimuthVariation = 0.0;
        definition.groups.push_back(branch);
        Require(definition.Validate(&error), error);
        const auto generated = GenerateProceduralLod(definition, 0, 0);
        Require(bool(generated), generated.error);
        const auto& lod = *generated.lod;
        uint64_t trunkId = 0;
        std::map<uint32_t, uint32_t> whorlAttachments;
        uint32_t branchCount = 0;
        for (const auto& identity : lod.branchIdentities) {
            if (identity.group == "trunk") trunkId = identity.id;
            if (identity.group != "branches") continue;
            ++branchCount;
            Require(identity.attachT >= 0.25 - 1e-9 && identity.attachT <= 0.85 + 1e-9,
                    "whorled branch attachment escaped its configured height range");
            ++whorlAttachments[static_cast<uint32_t>(std::llround(identity.attachT * 10000.0))];
        }
        Require(trunkId != 0, "trunk identity was not recorded");
        Require(branchCount == 12, "whorled distribution did not generate whorls * branches_per_whorl branches");
        Require(whorlAttachments.size() == 3, "whorled distribution did not create three distinct vertical levels");
        for (const auto& [level, count] : whorlAttachments) {
            (void)level;
            Require(count == 4, "whorl level did not contain branches_per_whorl branches");
        }
        for (const auto& identity : lod.branchIdentities) {
            if (identity.group == "branches") Require(identity.parentId == trunkId, "branch lineage did not reference its trunk");
        }
        std::size_t whorlLines = 0;
        for (const auto& line : lod.overlayLines)
            if (line.group == "branches" && line.kind == 2) ++whorlLines;
        Require(whorlLines == 24, "whorl overlay rings did not match whorl levels");
    }
    {
        auto definition = MakeBranchTestDefinition();
        auto branch = MakeTestBranchGroup("branches", "trunk");
        branch.count = {8.0, 8.0};
        branch.attachStart = 0.3;
        branch.attachEnd = 0.7;
        branch.branchAngle = {40.0, 80.0};
        definition.groups.push_back(branch);
        Require(definition.Validate(&error), error);
        const auto generated = GenerateProceduralLod(definition, 0, 0);
        Require(bool(generated), generated.error);
        for (const auto& identity : generated.lod->branchIdentities) {
            if (identity.group != "branches") continue;
            Require(identity.attachT >= 0.3 - 1e-9 && identity.attachT <= 0.7 + 1e-9,
                    "branch attachment fell outside the authored range");
        }
    }
    {
        auto definition = MakeBranchTestDefinition();
        auto branch = MakeTestBranchGroup("branches", "trunk");
        branch.count = {1.0, 1.0};
        branch.attachStart = 0.5;
        branch.attachEnd = 0.5;
        branch.azimuth = {0.0, 0.0};
        branch.branchAngle = {60.0, 60.0};
        branch.length = {2.0, 2.0};
        definition.groups.push_back(branch);
        Require(definition.Validate(&error), error);
        const auto generated = GenerateProceduralLod(definition, 0, 0);
        Require(bool(generated), generated.error);
        bool foundSkeleton = false;
        glm::dvec3 direction{};
        for (const auto& line : generated.lod->overlayLines) {
            if (line.group != "branches" || line.kind != 1) continue;
            foundSkeleton = true;
            direction = glm::normalize(glm::dvec3(line.end) - glm::dvec3(line.start));
            Require(std::fabs(line.start.z - 3.0) < 0.05, "branch did not attach at the requested parent height");
            break;
        }
        Require(foundSkeleton, "branch skeleton overlay was not generated");
        Require(std::fabs(direction.z - 0.5) < 0.05, "branch elevation angle did not match the authored angle");

        auto drooping = definition;
        FindTestGroup(drooping, "branches")->growthDirection = -1.0;
        Require(drooping.Validate(&error), error);
        const auto droopingGenerated = GenerateProceduralLod(drooping, 0, 0);
        Require(bool(droopingGenerated), droopingGenerated.error);
        for (const auto& line : droopingGenerated.lod->overlayLines) {
            if (line.group != "branches" || line.kind != 1) continue;
            const glm::dvec3 droopDirection = glm::normalize(glm::dvec3(line.end) - glm::dvec3(line.start));
            Require(droopDirection.z < 0.10, "negative growth direction did not droop the branch");
            break;
        }
    }
    {
        auto baseDefinition = MakeBranchTestDefinition();
        auto branch = MakeTestBranchGroup("branches", "trunk");
        branch.count = {4.0, 4.0};
        branch.azimuth = {0.0, 360.0};
        baseDefinition.groups.push_back(branch);
        for (const auto distribution : {BranchDistribution::Random, BranchDistribution::Alternating,
                                        BranchDistribution::Opposite, BranchDistribution::Spiral,
                                        BranchDistribution::Forked}) {
            auto definition = baseDefinition;
            FindTestGroup(definition, "branches")->branchDistribution = distribution;
            Require(definition.Validate(&error), std::string(BranchDistributionName(distribution)));
            const auto first = GenerateProceduralLod(definition, 0, 0);
            Require(bool(first), first.error);
            const auto second = GenerateProceduralLod(definition, 0, 0);
            Require(bool(second), second.error);
            Require(SameMesh(*first.lod, *second.lod), "branch distribution is not deterministic");
            std::vector<glm::dvec3> directions;
            for (const auto& line : first.lod->overlayLines) {
                if (line.group != "branches" || line.kind != 3) continue;
                glm::dvec3 dir = glm::dvec3(line.end) - glm::dvec3(line.start);
                dir.z = 0.0;
                if (glm::length(dir) > 1e-6) directions.push_back(glm::normalize(dir));
            }
            Require(directions.size() == 4, "branch distribution did not emit attachment directions");
            if (distribution == BranchDistribution::Alternating || distribution == BranchDistribution::Opposite) {
                bool foundOpposite = false;
                for (std::size_t a = 0; a < directions.size(); ++a)
                    for (std::size_t b = a + 1; b < directions.size(); ++b)
                        foundOpposite |= glm::dot(directions[a], directions[b]) < -0.98;
                Require(foundOpposite, "opposite/alternating distribution did not produce opposing pairs");
            }
            if (distribution == BranchDistribution::Forked) {
                std::map<uint32_t, uint32_t> pairAttachments;
                for (const auto& identity : first.lod->branchIdentities) {
                    if (identity.group != "branches") continue;
                    ++pairAttachments[static_cast<uint32_t>(std::llround(identity.attachT * 10000.0))];
                }
                Require(pairAttachments.size() == 2, "forked distribution did not pair branches at shared heights");
                for (const auto& [height, count] : pairAttachments) {
                    (void)height;
                    Require(count == 2, "forked branch pair did not share one parent attachment");
                }
            }
        }
    }
    {
        auto definition = MakeBranchTestDefinition();
        auto branch = MakeTestBranchGroup("branches", "trunk");
        branch.count = {2.0, 2.0};
        branch.forkProbability = 1.0;
        branch.forkAngle = 35.0;
        branch.childRadiusRatio = 0.5;
        branch.childLengthRatio = 0.6;
        branch.maxForkDepth = 1;
        definition.groups.push_back(branch);
        Require(definition.Validate(&error), error);
        const auto generated = GenerateProceduralLod(definition, 0, 0);
        Require(bool(generated), generated.error);
        std::set<uint64_t> rootIds;
        for (const auto& identity : generated.lod->branchIdentities) {
            if (identity.group == "branches" && identity.forkLevel == 0) rootIds.insert(identity.id);
        }
        uint32_t forks = 0;
        for (const auto& identity : generated.lod->branchIdentities) {
            if (identity.group != "branches") continue;
            Require(identity.forkLevel <= branch.maxForkDepth, "fork depth exceeded the configured bound");
            if (identity.forkLevel == 0) continue;
            ++forks;
            Require(rootIds.count(identity.parentId) == 1, "fork lineage did not reference a parent branch");
        }
        Require(forks >= 2, "fork probability did not generate forked branches");

        auto terminal = MakeBranchTestDefinition();
        auto twigBranch = MakeTestBranchGroup("branches", "trunk");
        twigBranch.count = {2.0, 2.0};
        twigBranch.forkProbability = 0.0;
        twigBranch.terminalTwigFormation = true;
        twigBranch.terminalTwigCount = 2;
        twigBranch.maxForkDepth = 1;
        terminal.groups.push_back(twigBranch);
        Require(terminal.Validate(&error), error);
        const auto terminalGenerated = GenerateProceduralLod(terminal, 0, 0);
        Require(bool(terminalGenerated), terminalGenerated.error);
        uint32_t terminalTwigs = 0;
        for (const auto& identity : terminalGenerated.lod->branchIdentities)
            if (identity.group == "branches" && identity.forkLevel > 0) ++terminalTwigs;
        Require(terminalTwigs >= 4, "terminal twig formation did not spawn tip twigs");
        auto zeroDepth = terminal;
        FindTestGroup(zeroDepth, "branches")->maxForkDepth = 0;
        Require(zeroDepth.Validate(&error), error);
        const auto zeroDepthGenerated = GenerateProceduralLod(zeroDepth, 0, 0);
        Require(bool(zeroDepthGenerated), zeroDepthGenerated.error);
        uint32_t zeroDepthForks = 0;
        for (const auto& identity : zeroDepthGenerated.lod->branchIdentities)
            if (identity.group == "branches" && identity.forkLevel > 0) ++zeroDepthForks;
        Require(zeroDepthForks == 0, "zero fork depth still spawned terminal twigs");

        auto depthLimited = definition;
        depthLimited.budget.maxDepth = 2;
        Require(depthLimited.Validate(&error), error);
        const auto limited = GenerateProceduralLod(depthLimited, 0, 0);
        Require(bool(limited), limited.error);
        for (const auto& identity : limited.lod->branchIdentities)
            Require(identity.depth <= depthLimited.budget.maxDepth,
                    "fork recursion was not stopped by the max depth budget");
        Require(limited.lod->stats.maxDepth <= depthLimited.budget.maxDepth,
                "bounded fork generation reported a depth beyond the budget");

        auto shortForks = definition;
        FindTestGroup(shortForks, "branches")->childLengthRatio = 0.3;
        const auto shortGenerated = GenerateProceduralLod(shortForks, 0, 0);
        Require(bool(shortGenerated), shortGenerated.error);
        Require(!SameBounds(generated.lod->groupBounds.at("branches"), shortGenerated.lod->groupBounds.at("branches")),
                "child-to-parent length ratio did not affect fork geometry");
    }
    {
        auto definition = MakeBranchTestDefinition();
        auto branch = MakeTestBranchGroup("branches", "trunk");
        branch.count = {4.0, 4.0};
        branch.length = {2.0, 2.0};
        definition.groups.push_back(branch);
        auto tapered = definition;
        FindTestGroup(tapered, "branches")->lengthCurve = DistributionCurve::Linear(1.0, 0.25);
        Require(tapered.Validate(&error), error);
        const auto first = GenerateProceduralLod(tapered, 0, 0);
        Require(bool(first), first.error);
        auto reversed = definition;
        FindTestGroup(reversed, "branches")->lengthCurve = DistributionCurve::Linear(0.25, 1.0);
        const auto second = GenerateProceduralLod(reversed, 0, 0);
        Require(bool(second), second.error);
        Require(!SameBounds(first.lod->groupBounds.at("branches"), second.lod->groupBounds.at("branches")),
                "branch length curve did not vary branch length along the parent");

        auto emptyDensity = definition;
        FindTestGroup(emptyDensity, "branches")->densityCurve = DistributionCurve::Linear(0.0, 0.0);
        const auto densityGenerated = GenerateProceduralLod(emptyDensity, 0, 0);
        Require(bool(densityGenerated), densityGenerated.error);
        const auto emptyStats = densityGenerated.lod->groupStats.find("branches");
        Require(emptyStats == densityGenerated.lod->groupStats.end() || emptyStats->second.instances == 0,
                "branch density curve did not suppress candidate generation");

        auto thicknessA = definition;
        FindTestGroup(thicknessA, "branches")->thicknessCurve = DistributionCurve::Linear(0.5, 1.0);
        const auto thickFirst = GenerateProceduralLod(thicknessA, 0, 0);
        Require(bool(thickFirst), thickFirst.error);
        auto thicknessB = definition;
        FindTestGroup(thicknessB, "branches")->thicknessCurve = DistributionCurve::Linear(1.0, 0.5);
        const auto thickSecond = GenerateProceduralLod(thicknessB, 0, 0);
        Require(bool(thickSecond), thickSecond.error);
        Require(!SameMesh(*thickFirst.lod, *thickSecond.lod), "branch thickness curve did not affect stem geometry");

        auto angleA = definition;
        FindTestGroup(angleA, "branches")->angleCurve = DistributionCurve::Linear(0.5, 1.0);
        const auto angleFirst = GenerateProceduralLod(angleA, 0, 0);
        Require(bool(angleFirst), angleFirst.error);
        auto angleB = definition;
        FindTestGroup(angleB, "branches")->angleCurve = DistributionCurve::Linear(1.0, 0.5);
        const auto angleSecond = GenerateProceduralLod(angleB, 0, 0);
        Require(bool(angleSecond), angleSecond.error);
        Require(!SameMesh(*angleFirst.lod, *angleSecond.lod), "branch angle curve did not affect stem geometry");
    }
}

void TestPhase11DCanopyAndFoliageCoverage() {
    {
        ProceduralCanopy canopy;
        canopy.shape = CanopyEnvelopeShape::Conical;
        canopy.startHeight = 2.0;
        canopy.height = 6.0;
        canopy.radius = 3.0;
        canopy.irregularity = 0.0;
        canopy.outerVariation = 0.0;
        Require(canopy.Enabled(), "canopy shape did not enable the envelope");
        Require(std::fabs(canopy.Profile(0.0) - 1.0) < 1e-6 && std::fabs(canopy.Profile(1.0)) < 1e-6,
                "conical canopy profile endpoints are wrong");
        Require(canopy.RadiusAtHeight(2.0) > canopy.RadiusAtHeight(7.0),
                "conical canopy did not taper toward the top");
        Require(canopy.RadiusAtHeight(1.5) == 0.0 && canopy.RadiusAtHeight(8.5) == 0.0,
                "canopy radius is non-zero outside the envelope height range");
        canopy.asymmetry = {0.4, -0.2};
        const glm::dvec2 center = canopy.CenterAtHeight(2.0);
        const double localRadius = canopy.radius * canopy.Profile(0.0);
        Require(std::fabs(center.x - 0.4 * localRadius * 0.5) < 1e-6 &&
                std::fabs(center.y + 0.2 * localRadius * 0.5) < 1e-6,
                "canopy asymmetry did not shift the envelope centre");

        canopy.shape = CanopyEnvelopeShape::Custom;
        canopy.silhouette.points = {{0.0, 0.2}, {0.5, 1.0}, {1.0, 0.2}};
        Require(canopy.Profile(0.5) > canopy.Profile(0.1) && canopy.Profile(0.5) > canopy.Profile(0.9),
                "custom canopy silhouette curve did not shape the profile");
    }
    auto baseDefinition = [&] {
        auto definition = MakeBranchTestDefinition();
        auto branch = MakeTestBranchGroup("branches", "trunk");
        branch.count = {12.0, 12.0};
        branch.attachStart = 0.1;
        branch.attachEnd = 0.9;
        branch.branchAngle = {70.0, 70.0};
        branch.azimuth = {0.0, 360.0};
        branch.length = {2.0, 2.0};
        definition.groups.push_back(branch);
        return definition;
    };
    {
        auto definition = baseDefinition();
        std::string error;
        Require(definition.Validate(&error), error);
        const auto noCanopy = GenerateProceduralLod(definition, 0, 0);
        Require(bool(noCanopy), noCanopy.error);
        std::size_t canopyLines = 0;
        std::size_t groundLines = 0;
        for (const auto& line : noCanopy.lod->overlayLines) {
            if (line.kind == 0) ++canopyLines;
            if (line.kind == 4) ++groundLines;
        }
        Require(canopyLines == 0, "canopy envelope overlay was emitted for a disabled canopy");
        Require(groundLines > 0, "ground plane overlay was not generated");

        auto withCanopy = definition;
        withCanopy.canopy.shape = CanopyEnvelopeShape::Conical;
        withCanopy.canopy.startHeight = 2.0;
        withCanopy.canopy.height = 6.0;
        withCanopy.canopy.radius = 3.0;
        withCanopy.canopy.density = 1.0;
        withCanopy.canopy.irregularity = 0.0;
        const auto generated = GenerateProceduralLod(withCanopy, 0, 0);
        Require(bool(generated), generated.error);
        canopyLines = 0;
        for (const auto& line : generated.lod->overlayLines)
            if (line.kind == 0) ++canopyLines;
        Require(canopyLines > 0, "canopy envelope overlay was not generated");

        auto noBranches = withCanopy;
        noBranches.canopy.density = 0.0;
        Require(noBranches.Validate(&error), error);
        const auto suppressed = GenerateProceduralLod(noBranches, 0, 0);
        Require(bool(suppressed), suppressed.error);
        const auto suppressedStats = suppressed.lod->groupStats.find("branches");
        Require(suppressedStats == suppressed.lod->groupStats.end() || suppressedStats->second.instances == 0,
                "canopy density zero did not suppress branch generation");

        auto clearance = withCanopy;
        clearance.canopy.lowerClearance = 3.0;
        Require(clearance.Validate(&error), error);
        const auto cleared = GenerateProceduralLod(clearance, 0, 0);
        Require(bool(cleared), cleared.error);
        uint32_t clearedBranches = 0;
        for (const auto& identity : cleared.lod->branchIdentities) {
            if (identity.group != "branches") continue;
            ++clearedBranches;
            Require(identity.attachT >= 0.625 - 1e-6, "canopy lower clearance did not suppress low branches");
        }
        Require(clearedBranches > 0 && clearedBranches < 12, "canopy lower clearance did not trim branch count");

        auto compactCanopy = withCanopy;
        compactCanopy.canopy.radius = 0.65;
        compactCanopy.canopy.branchExtension = 0.0;
        const auto compactBase = GenerateProceduralLod(compactCanopy, 0, 0);
        Require(bool(compactBase), compactBase.error);
        compactCanopy.canopy.branchExtension = 1.0;
        const auto compactExtended = GenerateProceduralLod(compactCanopy, 0, 0);
        Require(bool(compactExtended), compactExtended.error);
        const auto baseExtent = compactBase.lod->groupBounds.at("branches").max -
                                compactBase.lod->groupBounds.at("branches").min;
        const auto extendedExtent = compactExtended.lod->groupBounds.at("branches").max -
                                    compactExtended.lod->groupBounds.at("branches").min;
        Require(glm::length(extendedExtent) < glm::length(baseExtent) - 0.05f,
                "canopy branch extension did not pull branches toward the envelope");
    }
    {
        auto definition = MakeBranchTestDefinition();
        auto crown = MakeTestFoliageGroup("crown", "trunk");
        crown.count = {24.0, 24.0};
        definition.groups.push_back(crown);
        std::string error;
        Require(definition.Validate(&error), error);
        const auto base = GenerateProceduralLod(definition, 0, 0);
        Require(bool(base), base.error);
        Require(base.lod->stats.foliageOverdraw > 0.0 && std::isfinite(base.lod->stats.foliageOverdraw),
                "foliage overdraw estimate was not reported");

        auto tipCovered = definition;
        FindTestGroup(tipCovered, "crown")->branchTipCoverage = 1.0;
        const auto tip = GenerateProceduralLod(tipCovered, 0, 0);
        Require(bool(tip), tip.error);
        const auto basePositions = FoliagePivotPositions(*base.lod, "crown");
        const auto tipPositions = FoliagePivotPositions(*tip.lod, "crown");
        Require(!basePositions.empty() && basePositions.size() == tipPositions.size(),
                "branch tip coverage changed foliage card count unexpectedly");
        double baseMeanZ = 0.0;
        double tipMeanZ = 0.0;
        for (const auto& position : basePositions) baseMeanZ += position.z;
        for (const auto& position : tipPositions) tipMeanZ += position.z;
        baseMeanZ /= static_cast<double>(basePositions.size());
        tipMeanZ /= static_cast<double>(tipPositions.size());
        Require(tipMeanZ > baseMeanZ + 0.25,
                "branch tip coverage did not bias foliage toward the parent tip");

        auto scaled = definition;
        FindTestGroup(scaled, "crown")->cardScaleCurve = DistributionCurve::Linear(0.4, 0.4);
        const auto scaledGenerated = GenerateProceduralLod(scaled, 0, 0);
        Require(bool(scaledGenerated), scaledGenerated.error);
        const auto baseExtent = base.lod->groupBounds.at("crown").max - base.lod->groupBounds.at("crown").min;
        const auto scaledExtent = scaledGenerated.lod->groupBounds.at("crown").max -
                                  scaledGenerated.lod->groupBounds.at("crown").min;
        Require(glm::length(scaledExtent) < glm::length(baseExtent),
                "card scale curve did not scale foliage cards along the parent");

        auto spaced = definition;
        FindTestGroup(spaced, "crown")->minimumSpacing = 0.4;
        const auto spacedGenerated = GenerateProceduralLod(spaced, 0, 0);
        Require(bool(spacedGenerated), spacedGenerated.error);
        Require(FoliagePivotPositions(*spacedGenerated.lod, "crown").size() < basePositions.size(),
                "minimum spacing did not reject clustered foliage candidates");

        auto varied = definition;
        FindTestGroup(varied, "crown")->densityVariation = 1.0;
        const auto variedGenerated = GenerateProceduralLod(varied, 0, 0);
        Require(bool(variedGenerated), variedGenerated.error);
        Require(FoliagePivotPositions(*variedGenerated.lod, "crown").size() <= basePositions.size(),
                "density variation increased foliage card count");

        auto clustered = definition;
        auto& clusteredGroup = *FindTestGroup(clustered, "crown");
        clusteredGroup.foliageClustering = 0.8;
        clusteredGroup.clusterRadius = 0.35;
        clusteredGroup.clusterOrientation = 0.6;
        const auto clusteredGenerated = GenerateProceduralLod(clustered, 0, 0);
        Require(bool(clusteredGenerated), clusteredGenerated.error);
        Require(!SameMesh(*base.lod, *clusteredGenerated.lod),
                "foliage clustering controls did not affect generated cards");

        auto canopyDef = definition;
        canopyDef.canopy.shape = CanopyEnvelopeShape::Rounded;
        canopyDef.canopy.startHeight = 2.0;
        canopyDef.canopy.height = 6.0;
        canopyDef.canopy.radius = 2.0;
        canopyDef.canopy.irregularity = 0.0;
        canopyDef.canopy.outerVariation = 0.0;
        canopyDef.canopy.asymmetry = {0.5, 0.2};
        Require(canopyDef.Validate(&error), error);
        const auto canopyBase = GenerateProceduralLod(canopyDef, 0, 0);
        Require(bool(canopyBase), canopyBase.error);
        auto interior = canopyDef;
        FindTestGroup(interior, "crown")->interiorDensity = 0.1;
        const auto interiorGenerated = GenerateProceduralLod(interior, 0, 0);
        Require(bool(interiorGenerated), interiorGenerated.error);
        Require(FoliagePivotPositions(*interiorGenerated.lod, "crown").size() <
                FoliagePivotPositions(*canopyBase.lod, "crown").size(),
                "interior canopy density did not thin interior foliage");
        auto outer = canopyDef;
        FindTestGroup(outer, "crown")->outerCanopyBias = 1.0;
        Require(outer.Validate(&error), error);
        const auto outerGenerated = GenerateProceduralLod(outer, 0, 0);
        Require(bool(outerGenerated), outerGenerated.error);
        Require(outerGenerated.lod->stats.foliageOverdraw > canopyBase.lod->stats.foliageOverdraw,
                "outer canopy bias did not increase foliage coverage");
    }
}

void TestPhase11DGroundVegetation() {
    std::string error;
    {
        auto grass = MakeProceduralPreset(ProceduralPreset::Grass);
        Require(grass.Validate(&error), error);
        const auto* clump = FindTestGroup(grass, "clump");
        Require(clump && clump->kind == ProceduralGroupKind::GroundClump, "grass preset has no ground clump group");
        Require(!FindTestGroup(grass, "trunk"), "grass preset still relies on visible trunk geometry");
        Require(clump->material == "foliage" && !clump->texturedCards, "grass clump material or card mode is wrong");
        const auto generated = GenerateProceduralVariant(grass, 0);
        Require(bool(generated), generated.error);
        for (const auto& lod : generated.variant->lods) {
            ValidateMeshVertices(lod, MaxGroundEmbedding(grass));
            ValidateGeometryInvariants(grass, lod);
            Require(lod.meshes.size() == 1 && lod.meshes[0].material == "foliage",
                    "grass generation emitted unexpected bark geometry or material batches");
        }
        const auto& lod0 = generated.variant->lods[0];
        const auto& stats = lod0.groupStats.at("clump");
        Require(stats.foliage && !stats.stem && stats.foliageCards > 0,
                "ground clump provenance flags are wrong");
        Require(lod0.bounds.min.z >= -clump->groundEmbedding - 1e-4 &&
                lod0.bounds.min.z <= 1e-4, "grass blades do not originate near the ground plane");
        std::size_t pivots = 0;
        for (const auto& marker : lod0.debugMarkers) {
            if (marker.group != "clump" || marker.kind != 0) continue;
            ++pivots;
            Require(marker.position.z <= 1e-4 && marker.position.z >= -clump->groundEmbedding - 1e-4,
                    "grass blade base is not anchored near the ground plane");
            Require(std::sqrt(marker.position.x * marker.position.x + marker.position.y * marker.position.y) <=
                    clump->clumpRadius * 1.2f + 1e-4f, "grass blade base lies outside the clump radius");
        }
        Require(pivots == stats.foliageCards, "grass pivot markers disagree with blade count");
        std::size_t attachments = 0;
        for (const auto& line : lod0.overlayLines)
            if (line.group == "clump" && line.kind == 3) ++attachments;
        Require(attachments == pivots, "ground attachment overlay does not match blade count");
        Require(lod0.stats.triangles >= 8 && lod0.stats.triangles <= 32,
                "grass LOD0 triangle count falls outside the target budget");
        Require(generated.variant->lods[1].stats.triangles <= lod0.stats.triangles &&
                generated.variant->lods[2].stats.triangles <= generated.variant->lods[1].stats.triangles,
                "grass LODs do not reduce triangle counts");
    }
    {
        auto grass = MakeProceduralPreset(ProceduralPreset::Grass);
        float previousHeight = 0.0f;
        for (const auto shape : {GroundClumpShape::Cluster, GroundClumpShape::Tuft, GroundClumpShape::Tall,
                                 GroundClumpShape::Spreading, GroundClumpShape::Fan}) {
            auto definition = grass;
            FindTestGroup(definition, "clump")->clumpShape = shape;
            std::string error;
            Require(definition.Validate(&error), std::string(GroundClumpShapeName(shape)));
            const auto first = GenerateProceduralLod(definition, 0, 0);
            Require(bool(first), first.error);
            const auto second = GenerateProceduralLod(definition, 0, 0);
            Require(bool(second), second.error);
            Require(SameMesh(*first.lod, *second.lod), "ground clump shapes are not deterministic");
            ValidateMeshVertices(*first.lod, MaxGroundEmbedding(definition));
            Require(first.lod->meshes.size() == 1 && first.lod->meshes[0].material == "foliage",
                    "ground clump shape generated an unexpected material batch");
            if (shape == GroundClumpShape::Tall) previousHeight = first.lod->bounds.max.z;
            if (shape == GroundClumpShape::Spreading) {
                Require(previousHeight > first.lod->bounds.max.z,
                        "tall reed clump is not taller than the spreading clump");
            }
        }
        auto narrow = grass;
        FindTestGroup(narrow, "clump")->clumpRadius = 0.1;
        const auto narrowGenerated = GenerateProceduralLod(narrow, 0, 0);
        Require(bool(narrowGenerated), narrowGenerated.error);
        auto wide = grass;
        FindTestGroup(wide, "clump")->clumpRadius = 1.2;
        const auto wideGenerated = GenerateProceduralLod(wide, 0, 0);
        Require(bool(wideGenerated), wideGenerated.error);
        Require((wideGenerated.lod->bounds.max.x - wideGenerated.lod->bounds.min.x) >
                (narrowGenerated.lod->bounds.max.x - narrowGenerated.lod->bounds.min.x),
                "clump radius did not expand ground attachment distribution");
    }
    {
        auto bush = MakeProceduralPreset(ProceduralPreset::Bush);
        std::string error;
        Require(bush.Validate(&error), error);
        const auto* stems = FindTestGroup(bush, "stems");
        Require(stems && stems->kind == ProceduralGroupKind::MultiStem, "bush preset has no multi-stem group");
        Require(!FindTestGroup(bush, "trunk"), "bush preset still uses a central trunk group");
        const auto generated = GenerateProceduralVariant(bush, 0);
        Require(bool(generated), generated.error);
        const auto& lod0 = generated.variant->lods[0];
        ValidateMeshVertices(lod0, MaxGroundEmbedding(bush));
        ValidateGeometryInvariants(bush, lod0);
        const auto& stats = lod0.groupStats.at("stems");
        Require(stats.stem && !stats.foliage && stats.instances >= 2,
                "multi-stem provenance or instance count is wrong");
        std::size_t baseLines = 0;
        std::set<std::pair<int, int>> basePositions;
        for (const auto& line : lod0.overlayLines) {
            if (line.group != "stems" || line.kind != 1) continue;
            if (line.start.z > 0.05f) continue;
            ++baseLines;
            basePositions.emplace(static_cast<int>(std::llround(line.start.x * 100.0f)),
                                  static_cast<int>(std::llround(line.start.y * 100.0f)));
        }
        Require(baseLines >= 2 && basePositions.size() >= 2,
                "multi-stem shrub stems do not originate from independent ground positions");
        for (const auto& line : lod0.overlayLines) {
            if (line.group != "stems" || line.kind != 1 || line.start.z > 0.05f) continue;
            const float radius = std::sqrt(line.start.x * line.start.x + line.start.y * line.start.y);
            Require(radius <= stems->clumpRadius * 1.2f + 0.05f, "multi-stem base lies outside its ground clump radius");
        }
    }
    {
        const auto root = fs::temp_directory_path() / ("crescendo-grove-ground-" + std::to_string(
            static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count())));
        fs::create_directories(root / "assets");
        auto& vfs = VirtualFileSystem::Get();
        vfs.SetProjectRoot(root.string());
        std::string error;
        Require(WritePresetPlaceholderTextures(ProceduralPreset::Grass, "assets/grove/textures", &error),
                "ground placeholder generation failed: " + error);
        auto grass = MakeProceduralPreset(ProceduralPreset::Grass, "assets/grove/textures");
        auto& clump = *FindTestGroup(grass, "clump");
        clump.texturedCards = true;
        Require(grass.Validate(&error), error);
        const auto generated = GenerateProceduralVariant(grass, 0);
        Require(bool(generated), generated.error);
        const auto& lod0 = generated.variant->lods[0];
        ValidateMeshVertices(lod0, MaxGroundEmbedding(grass));
        ValidateGeometryInvariants(grass, lod0);
        std::size_t regionCards = 0;
        for (const auto& [region, count] : lod0.foliageRegionCards) {
            (void)region;
            regionCards += count;
        }
        Require(regionCards > 0 && lod0.meshes.size() == 1 && lod0.meshes[0].material == "foliage",
                "textured grass cards did not select foliage atlas regions");
        std::vector<ProceduralMaterial> resolved;
        Require(ResolveProceduralFoliageMaterials(grass, grass.materials, resolved, &error),
                "textured grass atlas resolution failed: " + error);
        Require(resolved[0].alphaMasked && resolved[0].baseColorTexture ==
                clump.foliageAtlas.substr(0, clump.foliageAtlas.size() - std::string(".groveatlas.json").size()) + "_foliage.png",
                "textured grass atlas did not configure the foliage material");
        vfs.SetProjectRoot({});
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
}

void TestPhase11DSerializationLegacyAndRuntime() {
    std::string error;
    {
        for (const auto preset : {ProceduralPreset::Pine, ProceduralPreset::Birch, ProceduralPreset::Maple,
                                  ProceduralPreset::Broadleaf, ProceduralPreset::Bush, ProceduralPreset::Grass}) {
            const auto definition = MakeProceduralPreset(preset);
            Require(definition.Validate(&error), std::string(ProceduralPresetName(preset)) + ": " + error);
            const auto parsed = ProceduralTreeDefinition::Parse(definition.ToJson());
            Require(bool(parsed), parsed.error);
            Require(parsed.definition->ToJson() == definition.ToJson(),
                    std::string(ProceduralPresetName(preset)) + " Phase 11D schema did not round-trip");
        }
        const auto pine = MakeProceduralPreset(ProceduralPreset::Pine);
        const auto parsedPine = ProceduralTreeDefinition::Parse(pine.ToJson());
        Require(bool(parsedPine), parsedPine.error);
        Require(parsedPine.definition->canopy.shape == CanopyEnvelopeShape::Conical,
                "canopy envelope did not serialize");
        Require(FindTestGroup(*parsedPine.definition, "branches_lower")->branchDistribution == BranchDistribution::Whorled,
                "whorl branch distribution did not serialize");
        const auto grass = MakeProceduralPreset(ProceduralPreset::Grass);
        const auto parsedGrass = ProceduralTreeDefinition::Parse(grass.ToJson());
        Require(bool(parsedGrass) && FindTestGroup(*parsedGrass.definition, "clump")->kind == ProceduralGroupKind::GroundClump,
                "ground clump group kind did not serialize");
        const auto bush = MakeProceduralPreset(ProceduralPreset::Bush);
        const auto parsedBush = ProceduralTreeDefinition::Parse(bush.ToJson());
        Require(bool(parsedBush) && FindTestGroup(*parsedBush.definition, "stems")->kind == ProceduralGroupKind::MultiStem,
                "multi-stem group kind did not serialize");

        // Legacy Phase 11C documents omit every Phase 11D field and must keep working.
        Json legacy = Json::parse(pine.ToJson());
        const std::set<std::string> phase11dFields{
            "branch_distribution", "branches_per_whorl", "whorl_count", "vertical_spacing", "angular_offset",
            "azimuth_variation", "growth_direction", "length_curve", "thickness_curve", "angle_curve",
            "density_curve", "max_fork_depth", "fork_probability", "fork_angle", "child_radius_ratio",
            "child_length_ratio", "terminal_twig_formation", "terminal_twig_count", "outer_canopy_bias",
            "branch_tip_coverage", "interior_density", "foliage_clustering", "cluster_radius",
            "cluster_orientation", "card_scale_curve", "density_variation", "minimum_spacing",
            "clump_shape", "clump_radius", "ground_embedding", "base_spread", "lean_direction",
            "height_variation", "radial_arrangement", "blade_width", "blade_height", "textured_cards",
            "wind_flexibility"};
        legacy.erase("canopy");
        for (auto& group : legacy["groups"]) {
            for (const auto& field : phase11dFields) group.erase(field);
        }
        const auto legacyParsed = ProceduralTreeDefinition::Parse(legacy.dump());
        Require(bool(legacyParsed), "legacy Phase 11C definition failed to parse: " + legacyParsed.error);
        Require(legacyParsed.definition->canopy.shape == CanopyEnvelopeShape::None,
                "legacy definition did not default to a disabled canopy");
        for (const auto& group : legacyParsed.definition->groups)
            Require(group.branchDistribution == BranchDistribution::Random,
                    "legacy branch group did not default to random distribution");
        Require(legacyParsed.definition->Validate(&error), error);
        const auto legacyGenerated = GenerateProceduralLod(*legacyParsed.definition, 0, 0);
        Require(bool(legacyGenerated), "legacy definition generation failed: " + legacyGenerated.error);
    }
    {
        auto definition = MakeProceduralPreset(ProceduralPreset::Pine);
        auto bad = definition;
        FindTestGroup(bad, "needles")->branchDistribution = BranchDistribution::Whorled;
        Require(!bad.Validate(&error), "foliage group accepted a branch distribution pattern");
        bad = definition;
        FindTestGroup(bad, "branches_lower")->branchesPerWhorl = 0;
        Require(!bad.Validate(&error), "zero branches per whorl was accepted");
        bad = definition;
        FindTestGroup(bad, "branches_lower")->forkProbability = 1.5;
        Require(!bad.Validate(&error), "fork probability above one was accepted");
        bad = definition;
        bad.canopy.height = 0.0;
        Require(!bad.Validate(&error), "zero canopy height was accepted");
        bad = definition;
        bad.canopy.lowerClearance = bad.canopy.height + 1.0;
        Require(!bad.Validate(&error), "canopy lower clearance above crown height was accepted");
        auto grass = MakeProceduralPreset(ProceduralPreset::Grass);
        grass.groups.push_back(MakeTestBranchGroup("orphan", "clump"));
        Require(!grass.Validate(&error), "ground clump accepted a child group");
    }
    {
        const auto root = fs::temp_directory_path() / ("crescendo-grove-runtime-" + std::to_string(
            static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count())));
        fs::create_directories(root / "assets");
        auto& vfs = VirtualFileSystem::Get();
        vfs.SetProjectRoot(root.string());
        std::string error;
        Require(WritePresetPlaceholderTextures(ProceduralPreset::Bush, "assets/grove/textures", &error),
                "bush placeholder generation failed: " + error);
        Require(WritePresetPlaceholderTextures(ProceduralPreset::Grass, "assets/grove/textures", &error),
                "grass placeholder generation failed: " + error);
        for (const auto preset : {ProceduralPreset::Bush, ProceduralPreset::Grass}) {
            auto definition = MakeProceduralPreset(preset, "assets/grove/textures");
            if (preset == ProceduralPreset::Grass) FindTestGroup(definition, "clump")->texturedCards = true;
            Require(definition.Validate(&error), error);
            ProceduralCompileOptions options;
            options.runtimeTreePath = std::string("assets/species/") + std::string(ProceduralPresetName(preset)) + ".tree";
            options.bakedDirectory = "assets/grove/baked";
            const auto compiled = CompileProceduralRuntime(definition, options);
            Require(bool(compiled), std::string(ProceduralPresetName(preset)) + " compile failed: " + compiled.error);
            const auto tree = TreeAsset::Load(options.runtimeTreePath);
            Require(bool(tree), tree.error);
            const auto prepared = Prepare(*tree.asset);
            Require(bool(prepared), prepared.error);
            const auto cpu = GenerateProceduralVariant(definition, 0);
            Require(bool(cpu), std::string(ProceduralPresetName(preset)) + " CPU generation failed: " + cpu.error);
            for (std::size_t lod = 0; lod < cpu.variant->lods.size(); ++lod) {
                const auto& cpuLod = cpu.variant->lods[lod];
                const auto& runtimeLod = prepared.species->variants[0].lods[lod];
                Require(runtimeLod.meshes.size() == cpuLod.meshes.size(),
                        "compiled runtime material batch count differs from CPU generation");
                for (std::size_t m = 0; m < cpuLod.meshes.size(); ++m) {
                    Require(runtimeLod.meshes[m].vertices.size() == cpuLod.meshes[m].vertices.size() &&
                            runtimeLod.meshes[m].indices.size() == cpuLod.meshes[m].indices.size(),
                            "compiled runtime geometry topology differs from CPU generation");
                }
                Require(glm::length((runtimeLod.bounds.max - runtimeLod.bounds.min) -
                                    (cpuLod.bounds.max - cpuLod.bounds.min)) < 1e-4f,
                        "compiled runtime bounds differ from CPU generation");
                if (preset == ProceduralPreset::Grass) {
                    Require(runtimeLod.meshes.size() == 1,
                            "compiled grass runtime emitted unexpected material batches");
                }
            }
        }
        vfs.SetProjectRoot({});
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
}

void TestImportedMeshAttachment() {
    const auto root = fs::temp_directory_path() / ("crescendo-grove-procedural-mesh-" + std::to_string(
        static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count())));
    fs::create_directories(root / "assets");
    WriteTriangleGltf(root, "assets/triangle.gltf");
    auto& vfs = VirtualFileSystem::Get();
    vfs.SetProjectRoot(root.string());

    ProceduralTreeDefinition definition;
    definition.id = "hybrid_mesh_tree";
    definition.name = "Hybrid mesh tree";
    definition.variants = 1;
    definition.materials.push_back(ProceduralMaterial{}); // bark defaults
    ProceduralGroup tree;
    tree.id = "tree";
    tree.kind = ProceduralGroupKind::Tree;
    tree.material = "bark";
    definition.groups.push_back(tree);
    ProceduralGroup trunk;
    trunk.id = "trunk";
    trunk.kind = ProceduralGroupKind::Trunk;
    trunk.parent = "tree";
    trunk.length = {3.0, 3.0};
    trunk.baseRadius = 0.2;
    trunk.tipRadius = 0.05;
    trunk.radialResolution = 5;
    trunk.longitudinalResolution = 3;
    trunk.material = "bark";
    definition.groups.push_back(trunk);
    ProceduralGroup attachment;
    attachment.id = "imported_branch";
    attachment.kind = ProceduralGroupKind::Mesh;
    attachment.parent = "trunk";
    attachment.count = {2.0, 2.0};
    attachment.attachStart = 0.5;
    attachment.attachEnd = 0.9;
    attachment.azimuth = {0.0, 180.0};
    attachment.branchAngle = {50.0, 50.0};
    attachment.scaleVariation = {0.9, 1.1};
    attachment.pivot = "base";
    attachment.meshAssets = {"assets/triangle.gltf"};
    attachment.material = "bark";
    definition.groups.push_back(attachment);
    std::string error;
    Require(definition.Validate(&error), error);
    const auto generated = GenerateProceduralLod(definition, 0, 0);
    Require(bool(generated), generated.error);
    Require(generated.lod->groupBounds.count("imported_branch") == 1 &&
            generated.lod->stats.triangles >= 3 + 2 * 3,
            "imported mesh attachment did not contribute geometry to the hybrid tree");
    ValidateMeshVertices(*generated.lod);

    ProceduralCompileOptions options;
    options.runtimeTreePath = "assets/hybrid_mesh_tree.tree";
    options.bakedDirectory = "assets/baked";
    const auto compiled = CompileProceduralRuntime(definition, options);
    Require(bool(compiled), compiled.error);
    const auto treeAsset = TreeAsset::Load("assets/hybrid_mesh_tree.tree");
    Require(bool(treeAsset), treeAsset.error);
    const auto prepared = Prepare(*treeAsset.asset);
    Require(bool(prepared), prepared.error);
    Require(prepared.species->variants.size() == 1 &&
            prepared.species->variants[0].lods[0].meshes.size() == 1,
            "hybrid imported mesh did not prepare as a single material batch");

    vfs.SetProjectRoot({});
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

} // namespace

int main() {
    try {
        TestCurves();
        TestPresetsAndDeterminism();
        TestHierarchyAndIndependentStreams();
        TestInvalidAndBudgets();
        TestSerializationAndCompile();
        TestFoliageAtlasAndCards();
        TestPhase11DBranchDistributionAndForks();
        TestPhase11DCanopyAndFoliageCoverage();
        TestPhase11DGroundVegetation();
        TestPhase11DSerializationLegacyAndRuntime();
        TestImportedMeshAttachment();
        std::cout << "Grove procedural definitions, generation, validation and runtime compilation passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Grove procedural test failed: " << error.what() << '\n';
        return 1;
    }
}

#include <crescendo/PlanetChunk.hpp>
#include "modules/voxel/PlanetMeshExtractor.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace Crescendo;
using namespace Crescendo::Voxel;

namespace {
void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

PlanetDefinition TestPlanet() {
    PlanetDefinition definition;
    definition.id = PlanetAllocateId();
    definition.seed = 42;
    definition.radius = 1000.0f;
    definition.amplitude = 100.0f;
    definition.frequency = 0.08f;
    definition.octaves = 3;
    return definition;
}

PlanetChunkHierarchy TestHierarchy(int maxLevel = 3, int radialBands = 1) {
    PlanetChunkHierarchySettings settings;
    settings.cellsPerChunk = 4;
    settings.maxLevel = maxLevel;
    settings.radialBandCount = radialBands;
    return PlanetChunkHierarchy(TestPlanet(), settings);
}

bool ContainsKey(const std::vector<PlanetChunkKey>& keys, const PlanetChunkKey& key) {
    return std::find(keys.begin(), keys.end(), key) != keys.end();
}

bool AncestorOf(const PlanetChunkKey& ancestor, const PlanetChunkKey& key) {
    if (ancestor.planetId != key.planetId || ancestor.face != key.face ||
        ancestor.radialBand != key.radialBand || ancestor.level > key.level) return false;
    const int shift = key.level - ancestor.level;
    return ancestor.x == (key.x >> shift) && ancestor.y == (key.y >> shift);
}

void CheckCubeMapping() {
    for (int faceIndex = 0; faceIndex < PlanetCubeFaceCount; ++faceIndex) {
        const auto face = static_cast<PlanetCubeFace>(faceIndex);
        for (double u : {0.15, 0.5, 0.85}) {
            for (double v : {0.2, 0.5, 0.8}) {
                const glm::dvec3 direction = PlanetChunkHierarchy::FaceToDirectionUV(face, u, v);
                Require(std::isfinite(direction.x) && std::isfinite(direction.y) && std::isfinite(direction.z),
                        "cube-sphere mapping produced a non-finite direction");
                Require(std::abs(glm::length(direction) - 1.0) < 1e-9,
                        "cube-sphere direction is not normalized");
                PlanetCubeFace roundTripFace = face;
                double roundTripU = 0.0;
                double roundTripV = 0.0;
                Require(PlanetChunkHierarchy::DirectionToFaceUV(direction, roundTripFace,
                    roundTripU, roundTripV), "cube-sphere inverse mapping failed");
                Require(roundTripFace == face, "cube-sphere face mapping is not round-trippable");
                Require(std::abs(roundTripU - u) < 1e-9 && std::abs(roundTripV - v) < 1e-9,
                        "cube-sphere UV mapping is not round-trippable");
            }
        }
    }
}

void CheckCubeMappingInvalidInput() {
    PlanetCubeFace face = PlanetCubeFace::PositiveX;
    double u = 0.0;
    double v = 0.0;
    Require(!PlanetChunkHierarchy::DirectionToFaceUV({0.0, 0.0, 0.0}, face, u, v),
            "zero direction was accepted by cube-sphere inverse mapping");
}

void CheckHierarchyIdentityAndTopology() {
    const PlanetChunkHierarchy hierarchy = TestHierarchy(3);
    Require(hierarchy.Settings().maxLevel == 3, "hierarchy settings were not retained");
    Require(hierarchy.ShellOuterRadius() > hierarchy.ShellInnerRadius(),
            "radial shell envelope is invalid");

    for (int faceIndex = 0; faceIndex < PlanetCubeFaceCount; ++faceIndex) {
        const auto face = static_cast<PlanetCubeFace>(faceIndex);
        const PlanetChunkKey root = hierarchy.RootKey(face);
        Require(hierarchy.IsValid(root), "root chunk key is invalid");
        Require(root.Hash() != root.Hash() + 1, "chunk hash is degenerate");
        Require(!hierarchy.HasParent(root), "root chunk reported a parent");
        const auto children = hierarchy.Children(root);
        Require(children.size() == 4, "root chunk did not produce four children");
        for (const auto& child : children) {
            Require(hierarchy.IsValid(child), "child chunk key is invalid");
            Require(hierarchy.Parent(child) == root, "child parent did not round-trip");
            for (const auto& grandchild : hierarchy.Children(child)) {
                Require(hierarchy.Parent(grandchild) == child, "grandchild parent did not round-trip");
            }
        }
    }

    for (int level = 0; level <= 2; ++level) {
        const int resolution = 1 << level;
        for (int faceIndex = 0; faceIndex < PlanetCubeFaceCount; ++faceIndex) {
            const auto face = static_cast<PlanetCubeFace>(faceIndex);
            for (int y = 0; y < resolution; ++y) {
                for (int x = 0; x < resolution; ++x) {
                    const PlanetChunkKey key = hierarchy.MakeKey(face, level, x, y);
                    const auto neighbors = hierarchy.Neighbors(key);
                    Require(neighbors.size() == 4, "chunk did not report four neighbors");
                    for (const auto& neighbor : neighbors) {
                        Require(hierarchy.IsValid(neighbor), "neighbor chunk key is invalid");
                        Require(neighbor.level == key.level && neighbor.radialBand == key.radialBand,
                                "neighbor changed LOD or radial band");
                        const auto reverse = hierarchy.Neighbors(neighbor);
                        Require(ContainsKey(reverse, key), "neighbor relationship is not symmetric");
                        Require(neighbor != key, "chunk reported itself as a neighbor");
                    }
                }
            }
        }
    }

    PlanetChunkKey invalid = hierarchy.RootKey(PlanetCubeFace::PositiveX);
    invalid.planetId = InvalidPlanetId;
    Require(!hierarchy.IsValid(invalid), "foreign planet id was accepted");
}

void CheckBoundsAndBoundarySamples() {
    const PlanetChunkHierarchy hierarchy = TestHierarchy(3, 2);
    for (int radialBand = 0; radialBand < 2; ++radialBand) {
        for (int faceIndex = 0; faceIndex < PlanetCubeFaceCount; ++faceIndex) {
            const auto face = static_cast<PlanetCubeFace>(faceIndex);
            const PlanetChunkKey key = hierarchy.MakeKey(face, 2, 1, 2, radialBand);
            const PlanetChunkBounds bounds = hierarchy.Bounds(key);
            Require(bounds.max.x > bounds.min.x && bounds.max.y > bounds.min.y && bounds.max.z > bounds.min.z,
                    "chunk bounds are empty");
            for (int i = 0; i <= 4; ++i) {
                for (int j = 0; j <= 4; ++j) {
                    for (double radial : {0.0, 0.5, 1.0}) {
                        const glm::dvec3 point = hierarchy.SampleLocal(key, i / 4.0, j / 4.0, radial);
                        Require(point.x >= bounds.min.x - 1e-6 && point.x <= bounds.max.x + 1e-6 &&
                                point.y >= bounds.min.y - 1e-6 && point.y <= bounds.max.y + 1e-6 &&
                                point.z >= bounds.min.z - 1e-6 && point.z <= bounds.max.z + 1e-6,
                                "chunk bounds do not contain a sampled boundary point");
                    }
                }
            }
        }
    }

    for (int faceIndex = 0; faceIndex < PlanetCubeFaceCount; ++faceIndex) {
        const auto face = static_cast<PlanetCubeFace>(faceIndex);
        const PlanetChunkKey key = hierarchy.MakeKey(face, 1, 0, 0);
        const auto neighbors = hierarchy.Neighbors(key);
        for (int side = 0; side < 4; ++side) {
            const auto sideSamples = hierarchy.BoundarySamples(key, side, 5);
            std::vector<glm::dvec3> neighborSamples;
            for (int neighborSide = 0; neighborSide < 4; ++neighborSide) {
                const auto samples = hierarchy.BoundarySamples(
                    neighbors[static_cast<size_t>(side)], neighborSide, 5);
                neighborSamples.insert(neighborSamples.end(), samples.begin(), samples.end());
            }
            for (const glm::dvec3& sample : sideSamples) {
                double nearest = std::numeric_limits<double>::infinity();
                for (const glm::dvec3& other : neighborSamples)
                    nearest = std::min(nearest, glm::length(sample - other));
                Require(nearest < 1e-6, "neighbor boundary samples do not share a seam point");
            }
            Require(sideSamples.size() == 5, "boundary sample count is wrong");
        }
    }

    // Same-level face neighbors share exact boundary samples.
    const PlanetChunkKey left = hierarchy.MakeKey(PlanetCubeFace::PositiveX, 2, 0, 1);
    const PlanetChunkKey right = hierarchy.MakeKey(PlanetCubeFace::PositiveX, 2, 1, 1);
    Require(hierarchy.Neighbors(left)[1] == right, "same-face right neighbor is wrong");
    const auto leftEdge = hierarchy.BoundarySamples(left, 1, 5);
    const auto rightEdge = hierarchy.BoundarySamples(right, 0, 5);
    for (size_t i = 0; i < leftEdge.size(); ++i) {
        Require(glm::length(leftEdge[i] - rightEdge[i]) < 1e-9,
                "adjacent chunk boundary samples do not match");
    }
}

void CheckSelectionAndNeighborRestriction() {
    const PlanetChunkHierarchy hierarchy = TestHierarchy(4);
    PlanetChunkSelectionSettings selection;
    selection.cameraLocalPosition = {1000.0 * 1.25, 0.0, 0.0};
    selection.maxLevel = 4;
    selection.maxChunks = 40;
    selection.splitThreshold = 0.22f;
    selection.hysteresis = 0.1f;

    const auto selected = hierarchy.Select(selection);
    Require(selected.size() >= PlanetCubeFaceCount, "selection did not cover all cube faces");
    Require(selected.size() <= 40, "selection exceeded maxChunks");
    Require(std::is_sorted(selected.begin(), selected.end(), [](const PlanetChunkKey& a, const PlanetChunkKey& b) {
        return std::tie(a.face, a.radialBand, a.level, a.y, a.x) <
               std::tie(b.face, b.radialBand, b.level, b.y, b.x);
    }), "selection is not deterministically sorted");
    bool refined = false;
    for (const auto& key : selected) {
        Require(hierarchy.IsValid(key), "selection returned an invalid chunk");
        Require(key.level <= selection.maxLevel, "selection exceeded maxLevel");
        refined = refined || key.level > 0;
    }
    Require(refined, "camera near the surface did not refine any chunk");

    const auto repeat = hierarchy.Select(selection);
    Require(repeat.size() == selected.size(), "selection is not deterministic");
    for (size_t i = 0; i < selected.size(); ++i)
        Require(repeat[i] == selected[i], "selection order is not deterministic");

    const auto hysteresisRepeat = hierarchy.Select(selection, selected);
    Require(hysteresisRepeat.size() == selected.size(),
            "hysteresis changed a stationary selection");
    for (size_t i = 0; i < selected.size(); ++i)
        Require(hysteresisRepeat[i] == selected[i], "hysteresis selection changed at the same camera");

    // Restricted quadtree guarantee: no two adjacent selected leaves differ by
    // more than one LOD level.
    for (const auto& key : selected) {
        for (const auto& neighbor : hierarchy.Neighbors(key)) {
            if (!hierarchy.IsValid(neighbor)) continue;
            int neighborLevel = std::numeric_limits<int>::max();
            for (const auto& candidate : selected) {
                if (candidate.planetId != neighbor.planetId || candidate.face != neighbor.face ||
                    candidate.radialBand != neighbor.radialBand || candidate.level > key.level) continue;
                if (AncestorOf(candidate, neighbor)) neighborLevel = std::min(neighborLevel, candidate.level);
            }
            if (neighborLevel != std::numeric_limits<int>::max())
                Require(key.level - neighborLevel <= 1, "selection violated neighbor LOD restriction");
        }
    }

    // Every face direction is covered by exactly one selected leaf.
    const std::vector<std::pair<PlanetCubeFace, glm::dvec2>> probes = {
        {PlanetCubeFace::PositiveX, {0.37, 0.61}}, {PlanetCubeFace::NegativeX, {0.23, 0.77}},
        {PlanetCubeFace::PositiveY, {0.11, 0.13}}, {PlanetCubeFace::NegativeY, {0.89, 0.21}},
        {PlanetCubeFace::PositiveZ, {0.41, 0.83}}, {PlanetCubeFace::NegativeZ, {0.67, 0.29}}
    };
    for (const auto& probe : probes) {
        int coverCount = 0;
        for (const auto& key : selected) {
            if (key.face != probe.first) continue;
            const int resolution = 1 << key.level;
            const double minU = static_cast<double>(key.x) / resolution;
            const double maxU = static_cast<double>(key.x + 1) / resolution;
            const double minV = static_cast<double>(key.y) / resolution;
            const double maxV = static_cast<double>(key.y + 1) / resolution;
            if (probe.second.x >= minU && probe.second.x <= maxU &&
                probe.second.y >= minV && probe.second.y <= maxV) ++coverCount;
        }
        Require(coverCount == 1, "selected chunks do not cover the sphere exactly once");
    }
}

void CheckExtractedChunkSeams() {
    const PlanetDefinition definition = TestPlanet();
    const PlanetChunkHierarchy hierarchy(definition, {4, 2, 1});
    const PlanetDensityField field(definition);
    // Vertices are planet-local floats; compare within a few ULPs at this radius.
    constexpr double tolerance = 0.0005;
    using Segment = std::pair<glm::dvec3, glm::dvec3>;
    const auto boundary = [&](const PlanetChunkKey& key, const glm::dvec3& normal, int cells = 4,
                              uint8_t mask = 0) {
        const ChunkMesh mesh = PlanetMeshExtractor::ExtractChunk(field, hierarchy, key, cells, mask);
        std::vector<Segment> segments;
        for (size_t i = 0; i < mesh.indices.size(); i += 3) {
            for (size_t j = 0; j < 3; ++j) {
                const glm::dvec3 a(mesh.vertices[mesh.indices[i + j]].pos);
                const glm::dvec3 b(mesh.vertices[mesh.indices[i + (j + 1) % 3]].pos);
                if (std::abs(glm::dot(normal, a)) <= tolerance &&
                    std::abs(glm::dot(normal, b)) <= tolerance) {
                    segments.emplace_back(a, b);
                }
            }
        }
        return segments;
    };
    const auto sameSegments = [](const std::vector<Segment>& left, std::vector<Segment> right) {
        if (left.empty() || left.size() != right.size()) return false;
        const auto near = [](const glm::dvec3& x, const glm::dvec3& y) {
            return glm::length(x - y) <= tolerance;
        };
        for (const auto& [start, end] : left) {
            const auto match = std::find_if(right.begin(), right.end(), [&](const Segment& segment) {
                return (near(start, segment.first) && near(end, segment.second)) ||
                    (near(start, segment.second) && near(end, segment.first));
            });
            if (match == right.end()) return false;
            *match = right.back();
            right.pop_back();
        }
        return true;
    };
    const auto checkSeam = [&](const PlanetChunkKey& a, const PlanetChunkKey& b,
                               const glm::dvec3& normal, const std::string& label) {
        auto left = boundary(a, normal);
        Require(sameSegments(left, boundary(b, normal)), label + ": extracted boundary segments differ");
        return left;
    };
    const auto checkMixed = [&](const PlanetChunkKey& coarse, const std::vector<PlanetChunkKey>& cover,
                                const glm::dvec3& normal, int cells, bool checkUnstitched) {
        std::vector<uint8_t> masks;
        Require(hierarchy.TransitionMasks(cover, masks) && masks.front() != 0,
            "2:1 cover did not mark a transition on the coarse edge");
        std::vector<Segment> fine;
        for (size_t i = 1; i < cover.size(); ++i) {
            Require(masks[i] == 0, "fine side was marked for a coarse-side transition");
            const auto segments = boundary(cover[i], normal, cells);
            fine.insert(fine.end(), segments.begin(), segments.end());
        }
        if (checkUnstitched) {
            Require(!sameSegments(boundary(coarse, normal, cells), fine),
                "mixed LOD regression did not expose an unstitched crack");
        }
        Require(sameSegments(boundary(coarse, normal, cells, masks.front()), fine),
            "stitched 2:1 coarse/fine boundary segments differ");
    };

    // Use the noisy density fixture, not a boundary point or sphere sample comparison.
    const auto plusX = PlanetCubeFace::PositiveX;
    const auto plusY = PlanetCubeFace::PositiveY;
    checkSeam(hierarchy.MakeKey(plusX, 1, 0, 0), hierarchy.MakeKey(plusY, 1, 1, 1),
        glm::normalize(glm::dvec3(1, -1, 0)), "+X/+Y equal-LOD seam");

    for (int a = 0; a < PlanetCubeFaceCount; ++a) {
        const auto face = static_cast<PlanetCubeFace>(a);
        const auto axis = hierarchy.FaceToDirection(face, 0, 0);
        const auto left = hierarchy.MakeKey(face, 1, 0, 0);
        const auto right = hierarchy.MakeKey(face, 1, 1, 0);
        const auto plane = glm::normalize(glm::cross(hierarchy.SampleLocal(left, 1, 0, 1),
            hierarchy.SampleLocal(left, 1, 1, 1)));
        checkSeam(left, right, plane, "same-face seam " + std::to_string(a));
        auto sameFaceFine = hierarchy.Children(right);
        sameFaceFine.insert(sameFaceFine.begin(), left);
        checkMixed(left, sameFaceFine, plane, 3, false);

        for (int b = a + 1; b < PlanetCubeFaceCount; ++b) {
            const auto neighbor = static_cast<PlanetCubeFace>(b);
            const auto neighborAxis = hierarchy.FaceToDirection(neighbor, 0, 0);
            if (glm::dot(axis, neighborAxis) != 0.0) continue;
            const std::string label = "cube edge " + std::to_string(a) + "/" + std::to_string(b);
            const auto coarse = hierarchy.RootKey(face);
            const auto normal = glm::normalize(axis - neighborAxis);
            const auto segments = checkSeam(coarse, hierarchy.RootKey(neighbor), normal, label);
            auto crossFaceFine = hierarchy.Children(hierarchy.RootKey(neighbor));
            crossFaceFine.insert(crossFaceFine.begin(), coarse);
            checkMixed(coarse, crossFaceFine, normal, 6, face == plusX && neighbor == plusY);
            for (double sign : {-1.0, 1.0}) {
                const auto ray = glm::normalize(axis + neighborAxis + sign * glm::cross(axis, neighborAxis));
                const auto onCorner = [&](const glm::dvec3& point) {
                    return glm::dot(ray, point) > 0.0 && glm::length(glm::cross(ray, point)) <= tolerance;
                };
                Require(std::any_of(segments.begin(), segments.end(), [&](const Segment& segment) {
                    return onCorner(segment.first) || onCorner(segment.second);
                }), label + ": extracted segments do not reach cube corner");
            }
        }
    }

    const auto cornerRoot = hierarchy.RootKey(plusX);
    const auto plusZ = PlanetCubeFace::PositiveZ;
    const auto yChildren = hierarchy.Children(hierarchy.RootKey(plusY));
    const auto zChildren = hierarchy.Children(hierarchy.RootKey(plusZ));
    std::vector<PlanetChunkKey> cornerCover{cornerRoot};
    cornerCover.insert(cornerCover.end(), yChildren.begin(), yChildren.end());
    cornerCover.insert(cornerCover.end(), zChildren.begin(), zChildren.end());
    std::vector<uint8_t> cornerMasks;
    Require(hierarchy.TransitionMasks(cornerCover, cornerMasks) && cornerMasks.front() == 0x5,
        "cube corner did not mark both coarse edges");
    const auto cornerSide = [&](const auto& children, const glm::dvec3& normal) {
        std::vector<Segment> fine;
        for (const auto& child : children) {
            const auto segments = boundary(child, normal, 6);
            fine.insert(fine.end(), segments.begin(), segments.end());
        }
        Require(sameSegments(boundary(cornerRoot, normal, 6, cornerMasks.front()), fine),
            "transition with two split edges cracked at a cube corner");
    };
    cornerSide(yChildren, glm::normalize(glm::dvec3(1, -1, 0)));
    cornerSide(zChildren, glm::normalize(glm::dvec3(1, 0, -1)));
}

void CheckChunkExtractionAndPreview() {
    const PlanetDefinition definition = TestPlanet();
    const PlanetChunkHierarchy hierarchy(definition, {4, 2, 1});
    const PlanetDensityField field(definition);
    const PlanetChunkKey left = hierarchy.MakeKey(PlanetCubeFace::PositiveX, 1, 0, 0);
    const PlanetChunkKey right = hierarchy.MakeKey(PlanetCubeFace::PositiveX, 1, 1, 0);

    const ChunkMesh leftMesh = PlanetMeshExtractor::ExtractChunk(field, hierarchy, left, 4);
    const ChunkMesh rightMesh = PlanetMeshExtractor::ExtractChunk(field, hierarchy, right, 4);
    Require(leftMesh.hasGeometry && rightMesh.hasGeometry, "chunk extraction produced no geometry");
    Require(leftMesh.nonFiniteNormals == 0 && rightMesh.nonFiniteNormals == 0,
            "chunk extraction produced non-finite normals");
    Require(leftMesh.gridResolution == 4 && leftMesh.evaluatedCells == 64 &&
            leftMesh.triangleCount == leftMesh.vertices.size() / 3,
            "chunk extraction diagnostics are inconsistent");
    for (const ChunkMesh* mesh : {&leftMesh, &rightMesh}) {
        for (const Vertex& vertex : mesh->vertices) {
            Require(std::isfinite(vertex.pos.x) && std::isfinite(vertex.pos.y) && std::isfinite(vertex.pos.z),
                    "chunk vertex position is not finite");
            Require(std::isfinite(glm::length(vertex.normal)) && glm::length(vertex.normal) > 0.99f,
                    "chunk vertex normal is invalid");
            Require(vertex.texCoord.x >= 0.0f && vertex.texCoord.x <= 1.0f &&
                    vertex.texCoord.y >= 0.0f && vertex.texCoord.y <= 1.0f,
                    "chunk UV is outside [0, 1]");
        }
    }

    PlanetChunkSelectionSettings selection;
    selection.cameraLocalPosition = {1250.0, 0.0, 0.0};
    selection.maxLevel = 2;
    selection.maxChunks = 18;
    selection.splitThreshold = 0.22f;
    const PlanetChunkHierarchy hierarchyPreview(definition, {4, 2, 1});
    const auto selected = hierarchyPreview.Select(selection);
    const ChunkMesh previewNoSkirts = PlanetMeshExtractor::GenerateHierarchyPreview(
        definition, selection, {4, 2, 1}, 4, false, false);
    const ChunkMesh preview = PlanetMeshExtractor::GenerateHierarchyPreview(
        definition, selection, {4, 2, 1}, 4, false);
    Require(preview.hasGeometry && previewNoSkirts.hasGeometry,
            "hierarchy preview produced no geometry");
    Require(preview.vertices.size() > previewNoSkirts.vertices.size(),
            "hierarchy preview did not generate boundary skirts");
    Require(preview.chunkCount == selected.size() && preview.chunkCount > 0,
            "hierarchy preview chunk count does not match selection");
    Require(preview.indices.size() % 3 == 0, "hierarchy preview index layout is invalid");
    for (uint32_t index : preview.indices)
        Require(index < preview.vertices.size(), "hierarchy preview index is out of bounds");
    Require(preview.nonFiniteNormals == 0, "hierarchy preview has non-finite normals");
    Require(preview.triangleCount == preview.indices.size() / 3,
            "hierarchy preview triangle count is wrong");

    const ChunkMesh debugPreview = PlanetMeshExtractor::GenerateHierarchyPreview(
        definition, selection, {4, 2, 1}, 4, true);
    Require(debugPreview.hasGeometry, "debug hierarchy preview produced no geometry");
    bool variedColors = false;
    const glm::vec3 firstColor = debugPreview.vertices.front().color;
    for (const Vertex& vertex : debugPreview.vertices) {
        if (glm::length(vertex.color - firstColor) > 0.01f) {
            variedColors = true;
            break;
        }
    }
    Require(variedColors, "debug LOD preview did not color distinct LOD chunks");
}

void CheckVisibilityHelpers() {
    std::array<glm::vec4, 6> planes = {};
    planes[0] = glm::vec4(1.0f, 0.0f, 0.0f, -10.0f);
    Require(PlanetChunkSphereInFrustum(planes, {12.0f, 0.0f, 0.0f}, 2.0f),
            "sphere inside frustum was culled");
    Require(PlanetChunkSphereInFrustum(planes, {8.0f, 0.0f, 0.0f}, 5.0f),
            "sphere straddling frustum plane was culled");
    Require(!PlanetChunkSphereInFrustum(planes, {0.0f, 0.0f, 0.0f}, 5.0f),
            "sphere outside frustum was not culled");
    Require(PlanetChunkSphereInFrustum(planes, {0.0f, 0.0f, 0.0f}, 10.0f),
            "sphere touching frustum plane was culled");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    Require(PlanetChunkSphereInFrustum(planes, {nan, 0.0f, 0.0f}, 1.0f),
            "degenerate frustum test did not fail open");

    const glm::dvec3 planetCenter(0.0);
    const glm::dvec3 camera(1000.0, 0.0, 0.0);
    Require(PlanetChunkVisibleAboveHorizon(camera, planetCenter, 100.0, {100.0, 0.0, 0.0}, 10.0),
            "near-side chunk was horizon-culled");
    Require(!PlanetChunkVisibleAboveHorizon(camera, planetCenter, 100.0, {-100.0, 0.0, 0.0}, 10.0),
            "far-side chunk was not horizon-culled");
    Require(PlanetChunkVisibleAboveHorizon(camera, planetCenter, 100.0, {0.0, 100.0, 0.0}, 10.0),
            "limb chunk touching horizon was culled");
    Require(!PlanetChunkVisibleAboveHorizon(camera, planetCenter, 100.0, {0.0, 100.0, 0.0}, 1.0),
            "limb chunk below horizon was not culled");
    Require(PlanetChunkVisibleAboveHorizon({50.0, 0.0, 0.0}, planetCenter, 100.0,
            {-100.0, 0.0, 0.0}, 10.0), "inside-planet camera should fail open");
    Require(PlanetChunkVisibleAboveHorizon(camera, planetCenter, 0.0, {-100.0, 0.0, 0.0}, 10.0),
            "invalid planet radius should fail open");
    Require(PlanetChunkVisibleAboveHorizon(camera, planetCenter, 100.0,
            {std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0}, 10.0),
            "non-finite chunk center should fail open");
}

void CheckLodPolicy() {
    const PlanetChunkHierarchy hierarchy = TestHierarchy(4);
    const auto totalLevels = [](const std::vector<PlanetChunkKey>& keys) {
        size_t total = 0;
        for (const PlanetChunkKey& key : keys) total += static_cast<size_t>(key.level);
        return total;
    };

    PlanetChunkSelectionSettings selection;
    selection.cameraLocalPosition = {1250.0, 0.0, 0.0};
    selection.maxLevel = 4;
    selection.maxChunks = 1024;
    selection.splitThreshold = 0.22f;
    selection.hysteresis = 0.0f;
    const auto neutral = hierarchy.Select(selection);
    selection.lodBias = -3.0f;
    const auto coarser = hierarchy.Select(selection);
    selection.lodBias = 3.0f;
    const auto finer = hierarchy.Select(selection);
    Require(totalLevels(coarser) < totalLevels(neutral) &&
            totalLevels(neutral) < totalLevels(finer),
            "LOD bias did not coarsen/refine chunk selection: coarse=" +
            std::to_string(totalLevels(coarser)) + " neutral=" +
            std::to_string(totalLevels(neutral)) + " fine=" +
            std::to_string(totalLevels(finer)));

    PlanetChunkSelectionSettings pixel;
    pixel.cameraLocalPosition = selection.cameraLocalPosition;
    pixel.maxLevel = 4;
    pixel.maxChunks = 4096;
    pixel.splitThreshold = 1000.0f;
    const auto angularOnly = hierarchy.Select(pixel);
    Require(totalLevels(angularOnly) == 0,
            "high angular threshold unexpectedly refined the hierarchy");
    pixel.viewportHeight = 1000.0f;
    pixel.verticalFovDegrees = 60.0f;
    pixel.targetPixelSize = 256.0f;
    const auto coarsePixels = hierarchy.Select(pixel);
    pixel.targetPixelSize = 32.0f;
    const auto finePixels = hierarchy.Select(pixel);
    Require(totalLevels(coarsePixels) > 0 &&
            totalLevels(coarsePixels) < totalLevels(finePixels),
            "screen-space pixel policy did not drive chunk refinement: coarse=" +
            std::to_string(totalLevels(coarsePixels)) + " fine=" +
            std::to_string(totalLevels(finePixels)) + " angular=" +
            std::to_string(totalLevels(angularOnly)));

    PlanetChunkSelectionSettings live = pixel;
    live.targetPixelSize = 48.0f;
    live.viewportHeight = 10.0f;
    live.verticalFovDegrees = 10.0f;
    const auto resolvedLive = ResolvePlanetChunkSelectionPolicy(live, 1440, 75.0f);
    Require(resolvedLive.viewportHeight == 1440.0f &&
            resolvedLive.verticalFovDegrees == 75.0f,
            "live renderer viewport/FOV did not override pixel-budget policy");
    const auto resolvedAuthored = ResolvePlanetChunkSelectionPolicy(live, 0, 0.0f);
    Require(resolvedAuthored.viewportHeight == 10.0f &&
            resolvedAuthored.verticalFovDegrees == 10.0f,
            "invalid live viewport/FOV did not preserve authored fallback");
    live.targetPixelSize = 0.0f;
    const auto resolvedAngular = ResolvePlanetChunkSelectionPolicy(live, 1440, 75.0f);
    Require(resolvedAngular.viewportHeight == 10.0f &&
            resolvedAngular.verticalFovDegrees == 10.0f,
            "non-pixel policy was mutated by live viewport/FOV");

    constexpr int kBenchmarkFrames = 24;
    const auto selectionStart = std::chrono::steady_clock::now();
    size_t measuredChunks = 0;
    for (int frame = 0; frame < kBenchmarkFrames; ++frame) {
        PlanetChunkSelectionSettings moving = ResolvePlanetChunkSelectionPolicy(
            pixel, 1080, 60.0f);
        moving.maxChunks = 128;
        moving.targetPixelSize = 64.0f;
        const double angle = static_cast<double>(frame) * 0.015;
        moving.cameraLocalPosition = glm::dvec3(
            std::cos(angle) * 2000.0, std::sin(angle) * 2000.0, 1250.0);
        measuredChunks += hierarchy.Select(moving).size();
    }
    const auto selectionMicros = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - selectionStart).count();
    Require(measuredChunks > 0, "LOD policy benchmark selected no chunks");
    std::cout << "[planet-lod] frames=" << kBenchmarkFrames << " chunks=" << measuredChunks
              << " avgChunks=" << (static_cast<double>(measuredChunks) / kBenchmarkFrames)
              << " selectionMicros=" << selectionMicros << "\n";

    PlanetChunkSelectionSettings range;
    range.cameraLocalPosition = {5000.0, 0.0, 0.0};
    range.maxLevel = 0;
    range.maxChunks = 6;
    range.splitThreshold = 10.0f;
    const auto allRoots = hierarchy.Select(range);
    Require(allRoots.size() == PlanetCubeFaceCount,
            "disabled max view distance did not select every face root");
    range.maxViewDistance = 4000.0;
    const auto nearRoots = hierarchy.Select(range);
    const auto containsFace = [](const std::vector<PlanetChunkKey>& keys, PlanetCubeFace face) {
        return std::any_of(keys.begin(), keys.end(),
            [&](const PlanetChunkKey& key) { return key.face == face; });
    };
    Require(nearRoots.size() < allRoots.size() &&
            containsFace(nearRoots, PlanetCubeFace::PositiveX) &&
            !containsFace(nearRoots, PlanetCubeFace::NegativeX),
            "max view distance did not cull far-side chunk roots");
}

} // namespace

int main() {
    try {
        CheckCubeMapping();
        CheckCubeMappingInvalidInput();
        CheckHierarchyIdentityAndTopology();
        CheckBoundsAndBoundarySamples();
        CheckSelectionAndNeighborRestriction();
        CheckLodPolicy();
        CheckExtractedChunkSeams();
        CheckChunkExtractionAndPreview();
        CheckVisibilityHelpers();
        std::cout << "planet chunk hierarchy tests passed\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "planet chunk hierarchy test failed: " << exception.what() << "\n";
        return 1;
    }
}

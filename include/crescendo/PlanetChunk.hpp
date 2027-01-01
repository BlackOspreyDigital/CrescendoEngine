#pragma once
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif

#include <crescendo/Planet.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <vector>

namespace Crescendo {

    enum class PlanetCubeFace : uint8_t {
        PositiveX = 0,
        NegativeX = 1,
        PositiveY = 2,
        NegativeY = 3,
        PositiveZ = 4,
        NegativeZ = 5
    };
    inline constexpr int PlanetCubeFaceCount = 6;

    struct PlanetChunkKey {
        PlanetId planetId = InvalidPlanetId;
        PlanetCubeFace face = PlanetCubeFace::PositiveX;
        int level = 0;
        int x = 0;
        int y = 0;
        int radialBand = 0;

        bool operator==(const PlanetChunkKey& other) const {
            return planetId == other.planetId && face == other.face && level == other.level &&
                x == other.x && y == other.y && radialBand == other.radialBand;
        }
        bool operator!=(const PlanetChunkKey& other) const { return !(*this == other); }
        uint64_t Hash() const;
    };

    struct PlanetChunkBounds {
        glm::dvec3 min{0.0};
        glm::dvec3 max{0.0};

        glm::dvec3 Center() const { return (min + max) * 0.5; }
        glm::dvec3 HalfExtent() const { return (max - min) * 0.5; }
        double Radius() const { return glm::length(HalfExtent()); }
    };

    struct PlanetRenderStats {
        bool enabled = false;
        uint32_t residentChunks = 0;
        uint32_t visibleChunks = 0;
        uint32_t frustumCulled = 0;
        uint32_t horizonCulled = 0;
        uint32_t skippedNoFrame = 0;
        uint32_t drawCalls = 0;
        uint32_t shadowDraws = 0;
        uint32_t batchedChunks = 0;
        uint32_t batchDraws = 0;
        uint64_t submittedTriangles = 0;
        uint64_t residentBytes = 0;
    };

    // Conservative renderer visibility tests shared by RenderingServer and
    // deterministic unit coverage. Both fail open for degenerate/uncertain
    // inputs so missing/invalid data never hides a chunk.
    bool PlanetChunkSphereInFrustum(const std::array<glm::vec4, 6>& planes,
                                    const glm::vec3& renderCenter, float radius);
    bool PlanetChunkVisibleAboveHorizon(const glm::dvec3& cameraWorld,
                                        const glm::dvec3& planetCenter,
                                        double planetRadius,
                                        const glm::dvec3& chunkWorldCenter,
                                        double chunkRadius);

    struct PlanetChunkHierarchySettings {
        // Number of grid cells per chunk edge for extraction/debug previews.
        int cellsPerChunk = 8;
        // Maximum lateral quadtree level (level 0 = one chunk per cube face).
        int maxLevel = 6;
        // Number of radial shell bands spanning the terrain/cave depth envelope.
        int radialBandCount = 1;
    };

    struct PlanetChunkSelectionSettings {
        glm::dvec3 cameraLocalPosition{0.0};
        int minLevel = 0;
        int maxLevel = 4;
        int maxChunks = 64;
        // Split when projected chunk radius / camera distance exceeds this.
        float splitThreshold = 0.18f;
        // Previously selected detail is retained until score drops below
        // threshold * (1 - hysteresis).
        float hysteresis = 0.1f;
        // Exponent applied to the split threshold: positive values refine,
        // negative values coarsen (clamped to [-4, 4]).
        float lodBias = 0.0f;
        // Optional screen-space policy. When targetPixelSize and viewportHeight
        // are positive, projection through verticalFovDegrees replaces the
        // angular splitThreshold; a chunk splits while its projected diameter
        // exceeds targetPixelSize pixels.
        float targetPixelSize = 0.0f;
        float viewportHeight = 0.0f;
        float verticalFovDegrees = 60.0f;
        // Optional nearest-distance cutoff in planet-local units; 0 disables.
        // Chunks outside the cutoff are not selected.
        double maxViewDistance = 0.0;
        bool enforceNeighborLevelDifference = true;
    };

    // Applies live renderer viewport/FOV to a pixel-budget selection policy.
    // When targetPixelSize is zero the authored selection is returned unchanged;
    // when live dimensions are invalid the authored values remain as fallback.
    PlanetChunkSelectionSettings ResolvePlanetChunkSelectionPolicy(
        PlanetChunkSelectionSettings selection,
        uint32_t viewportHeight,
        float verticalFovDegrees);

    // Deterministic cube-sphere lateral quadtree plus radial shell bands.
    // Chunk keys are stable for a given planet id, face, level, grid index and
    // radial band. Face edge/pole neighbors are resolved through the cube map.
    class PlanetChunkHierarchy {
    public:
        explicit PlanetChunkHierarchy(const PlanetDefinition& definition,
                                      const PlanetChunkHierarchySettings& settings = {});

        const PlanetDefinition& Definition() const { return definition_; }
        const PlanetChunkHierarchySettings& Settings() const { return settings_; }
        double ShellInnerRadius() const { return shellInner_; }
        double ShellOuterRadius() const { return shellOuter_; }

        static glm::dvec3 FaceToDirection(PlanetCubeFace face, double s, double t);
        static glm::dvec3 FaceToDirectionUV(PlanetCubeFace face, double u, double v);
        static bool DirectionToFaceUV(glm::dvec3 direction, PlanetCubeFace& face,
                                      double& u, double& v);
        static glm::dvec3 FaceToLocal(PlanetCubeFace face, double s, double t, double radius);

        PlanetChunkKey RootKey(PlanetCubeFace face, int radialBand = 0) const;
        PlanetChunkKey MakeKey(PlanetCubeFace face, int level, int x, int y, int radialBand = 0) const;
        bool IsValid(const PlanetChunkKey& key) const;
        bool HasParent(const PlanetChunkKey& key) const;
        PlanetChunkKey Parent(const PlanetChunkKey& key) const;
        std::vector<PlanetChunkKey> Children(const PlanetChunkKey& key) const;

        // Same-level neighbors in face/right/top/bottom order. Returns one key
        // per side; duplicate keys at cube corners are possible and retained.
        std::vector<PlanetChunkKey> Neighbors(const PlanetChunkKey& key) const;

        // Local-space sample within a chunk: u/v in [0,1] across the face
        // patch, radialFraction in [0,1] across the radial band.
        glm::dvec3 SampleLocal(const PlanetChunkKey& key, double u, double v,
                               double radialFraction) const;
        std::vector<glm::dvec3> BoundarySamples(const PlanetChunkKey& key, int side,
                                                 int sampleCount,
                                                 double radialFraction = 0.5) const;
        PlanetChunkBounds Bounds(const PlanetChunkKey& key) const;

        // One mask per key (left, right, bottom, top in bits 0..3). Only the
        // coarse side of a 2:1 edge is marked. Returns false for an unbalanced cover.
        bool TransitionMasks(const std::vector<PlanetChunkKey>& cover, std::vector<uint8_t>& masks) const;

        // Deterministic bounded LOD selection. `previous` supplies hysteresis
        // from the previous frame/camera; the returned vector is sorted.
        std::vector<PlanetChunkKey> Select(const PlanetChunkSelectionSettings& selection,
                                           const std::vector<PlanetChunkKey>& previous = {}) const;

    private:
        PlanetDefinition definition_;
        PlanetChunkHierarchySettings settings_;
        double shellInner_ = 0.0;
        double shellOuter_ = 0.0;
    };

} // namespace Crescendo

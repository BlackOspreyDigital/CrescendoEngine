#include "AtmosphericClouds.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <crescendo/Planet.hpp>
#include <crescendo/PlanetChunk.hpp>
#include <glm/gtc/quaternion.hpp>
#include "scene/Scene.hpp"

namespace Crescendo {
    namespace {
        constexpr double cellMeters = 480.0;
        constexpr int gridRadius = 4;
        constexpr int gridSide = 2 * gridRadius + 1;
        constexpr float fadeStart = 2.65f * static_cast<float>(cellMeters);
        constexpr float fadeEnd = 4.25f * static_cast<float>(cellMeters);

        struct Lobe {
            glm::vec3 offset;
            glm::vec2 size;
            float shade;
        };

        constexpr std::array<Lobe, 5> lobes{{
            {{ 0.00f,  0.00f, -0.30f}, {1.00f, 0.87f}, 0.85f},
            {{-0.69f, -0.20f,  0.14f}, {0.75f, 0.82f}, 0.95f},
            {{ 0.21f,  0.41f,  0.62f}, {0.83f, 1.00f}, 1.05f},
            {{ 0.80f, -0.28f,  0.05f}, {0.66f, 0.68f}, 0.97f},
            {{-0.21f,  0.74f, -0.23f}, {0.72f, 0.63f}, 0.91f},
        }};
        static_assert(gridSide * gridSide * lobes.size() == AtmosphericCloudField::maxSprites);

        struct Style {
            glm::vec3 spread;
            glm::vec2 halfSize;
            glm::vec3 tint;
            float altitude;
            float altitudeJitter;
            float opacity;
            float roll;
            float coverage;
            std::size_t lobeCount;
            std::uint32_t lightingLayer;
        };

        // Broaden the lobe overlap without increasing vertical thickness or the sprite budget.
        // Both the visible cards and the lighting atlas use these same extents.
        constexpr Style cumulus {{168.0f, 136.0f, 60.0f}, {220.0f, 94.0f}, {0.92f, 0.94f, 0.99f},
                                 310.0f, 60.0f, 0.83f, 0.16f, 0.73f, lobes.size(), 1};
        constexpr Style stratus {{194.0f, 132.0f, 24.0f}, {325.0f, 60.0f}, {0.74f, 0.80f, 0.89f},
                                 248.0f, 35.0f, 0.73f, 0.08f, 0.85f, 4, 0};
        constexpr Style cirrus {{0.0f, 0.0f, 0.0f}, {360.0f, 82.0f}, {0.92f, 0.95f, 1.00f},
                                640.0f, 20.0f, 0.58f, 0.20f, 0.83f, 1, 2};
        constexpr Lobe cirrusSheet{{0.0f, 0.0f, 0.0f}, {1.0f, 1.0f}, 1.0f};
        constexpr Style overcast {{235.0f, 185.0f, 38.0f}, {402.0f, 118.0f}, {0.49f, 0.55f, 0.64f},
                                  275.0f, 34.0f, 0.86f, 0.10f, 1.00f, lobes.size(), 0};
        constexpr Style storm {{215.0f, 175.0f, 67.0f}, {380.0f, 135.0f}, {0.23f, 0.28f, 0.37f},
                               228.0f, 43.0f, 0.95f, 0.12f, 1.00f, lobes.size(), 0};

        const Style& CloudStyle(SkyCloudType type, float variation) {
            switch (type) {
                case SkyCloudType::Cumulus: return cumulus;
                case SkyCloudType::Stratus: return stratus;
                case SkyCloudType::Cirrus: return cirrus;
                case SkyCloudType::Overcast: return overcast;
                case SkyCloudType::Storm: return storm;
                case SkyCloudType::Mixed: break;
            }
            return variation < 0.66f ? cumulus : (variation < 0.88f ? stratus : cirrus);
        }

        std::uint32_t CellSeed(std::int64_t x, std::int64_t y) {
            std::uint64_t bits = static_cast<std::uint64_t>(x) * 0x9e3779b97f4a7c15ULL
                               + static_cast<std::uint64_t>(y) * 0x94d049bb133111ebULL
                               + 0x632be59bd9b4e019ULL;
            bits = (bits ^ (bits >> 30)) * 0xbf58476d1ce4e5b9ULL;
            bits = (bits ^ (bits >> 27)) * 0x94d049bb133111ebULL;
            return static_cast<std::uint32_t>(bits ^ (bits >> 31)) | 1u;
        }

        float RandomUnit(std::uint32_t& state) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
        }

        float RandomSigned(std::uint32_t& state) {
            return 2.0f * RandomUnit(state) - 1.0f;
        }

        bool OutsideFrustum(const glm::vec3& center, float radius, const std::array<glm::vec4, 6>& planes) {
            for (const auto& plane : planes) {
                if (glm::dot(glm::vec3(plane), center) + plane.w < -radius)
                    return true;
            }
            return false;
        }

        glm::dquat AxisAngleQuat(const glm::dvec3& axis, double angle) {
            return glm::dquat(std::cos(angle * 0.5), std::sin(angle * 0.5) * axis);
        }

        void PlanetTangentBasis(const glm::dvec3& dir, const glm::dvec3& reference,
                                glm::dvec3& tangent, glm::dvec3& bitangent) {
            tangent = reference - dir * glm::dot(reference, dir);
            if (!std::isfinite(glm::length(tangent)) || glm::length(tangent) <= 1e-8) {
                const glm::dvec3 fallback = std::abs(dir.z) < 0.9 ? glm::dvec3(0.0, 0.0, 1.0)
                    : glm::dvec3(1.0, 0.0, 0.0);
                tangent = fallback - dir * glm::dot(fallback, dir);
            }
            tangent = glm::normalize(tangent);
            bitangent = glm::normalize(glm::cross(dir, tangent));
        }
    }

    AtmosphericCloudFrame MakePlanarCloudFrame(const glm::dvec3& cameraWorld) {
        AtmosphericCloudFrame frame;
        frame.cameraChart = cameraWorld;
        return frame;
    }

    double CloudAltitudeShift(const AtmosphericCloudFrame& frame, const SkyCloudControls& controls) {
        // Style altitudes are authored relative to the default 245m base layer;
        // height moves that base layer above the local voxel floor.
        constexpr double referenceBaseHeight = 245.0;
        return frame.floorAltitude + static_cast<double>(controls.height) -
            referenceBaseHeight + static_cast<double>(controls.heightOffset);
    }

    bool MakePlanetCloudFrame(const PlanetReferenceFrame& frame, const glm::dvec3& cameraWorld,
                              double baseRadius, AtmosphericCloudFrame& out) {
        const glm::dvec3 local = frame.ToLocal(cameraWorld);
        const double localRadius = glm::length(local);
        const double scale = std::max({std::abs(frame.scale.x), std::abs(frame.scale.y), std::abs(frame.scale.z)});
        if (!std::isfinite(localRadius) || localRadius <= 1e-9 || !std::isfinite(scale) || scale <= 1e-9) {
            out = MakePlanarCloudFrame(cameraWorld);
            return false;
        }

        const glm::dvec3 radial = local / localRadius;
        glm::dvec3 axis(0.0, 1.0, 0.0);
        if (std::abs(glm::dot(radial, axis)) > 0.95) {
            axis = std::abs(radial.x) < std::abs(radial.z) ? glm::dvec3(1.0, 0.0, 0.0) : glm::dvec3(0.0, 0.0, 1.0);
        }
        glm::dvec3 eS = std::abs(axis.y) > 0.5 ? glm::dvec3(1.0, 0.0, 0.0) : glm::dvec3(0.0, 1.0, 0.0);
        eS = glm::normalize(eS - axis * glm::dot(eS, axis));
        const glm::dvec3 eT = glm::normalize(glm::cross(axis, eS));
        const double lon = std::atan2(glm::dot(local, eS), glm::dot(local, eT));
        const double lat = std::asin(std::clamp(glm::dot(local, axis) / localRadius, -1.0, 1.0));
        const double baseWorldRadius = std::max(0.0, baseRadius) * scale;
        const double chartRadius = std::max(baseWorldRadius > 0.0 ? baseWorldRadius : localRadius * scale, 1.0);

        glm::dvec3 up = frame.WorldUpAt(cameraWorld);
        if (!std::isfinite(glm::length(up)) || glm::length(up) <= 1e-9)
            up = glm::normalize(frame.orientation * radial);
        up = glm::normalize(up);
        const glm::dvec3 lonTangentLocal = glm::normalize(std::cos(lon) * eS - std::sin(lon) * eT);
        glm::dvec3 tangent = frame.orientation * (frame.scale * lonTangentLocal);
        tangent -= up * glm::dot(tangent, up);
        if (!std::isfinite(glm::length(tangent)) || glm::length(tangent) <= 1e-9) {
            out = MakePlanarCloudFrame(cameraWorld);
            return false;
        }
        tangent = glm::normalize(tangent);
        glm::dvec3 bitangent = glm::cross(up, tangent);
        if (!std::isfinite(glm::length(bitangent)) || glm::length(bitangent) <= 1e-9) {
            out = MakePlanarCloudFrame(cameraWorld);
            return false;
        }
        bitangent = glm::normalize(bitangent);

        out.planet = true;
        out.up = up;
        out.tangent = tangent;
        out.bitangent = bitangent;
        out.cameraWorld = cameraWorld;
        out.baseRadiusWorld = baseWorldRadius;
        out.planetFrame = frame;
        out.cameraChart = glm::dvec3(lon * chartRadius, -lat * chartRadius,
            glm::length(cameraWorld - frame.origin) - baseWorldRadius);
        return true;
    }

    std::uint32_t AtmosphericCloudField::Update(bool enabled, SkyCloudType type, float speed, const SkyCloudControls& controls,
                                                double elapsedSeconds, const AtmosphericCloudFrame& frame,
                                                const glm::vec3& direction,
                                                const std::array<glm::vec4, 6>& planes) {
        m_lightingCount = 0;
        m_lightingMask = 0;
        if (!enabled) {
            m_lastElapsedSeconds.reset();
            return 0;
        }

        // Integrate frame deltas, not absolute time times the current speed. A clock reset
        // starts a new interval without resetting the position of the field.
        const double delta = elapsedSeconds - m_lastElapsedSeconds.value_or(elapsedSeconds);
        m_lastElapsedSeconds = elapsedSeconds;
        if (delta > 0.0 && speed > 0.0f) {
            const double heading = glm::radians(double(controls.windHeading == SkyCloudControls::fullTurn ? 0.0f : controls.windHeading));
            m_windMeters += glm::dvec2(std::cos(heading), std::sin(heading)) * (static_cast<double>(speed) * delta);
        }
        if (controls.coverage == 0.0f || controls.opacity == 0.0f)
            return 0;
        const double cloudAltitudeShift = CloudAltitudeShift(frame, controls);

        if (frame.planet) {
            // Planet decks use cube-sphere cells anchored to the planet. Only the
            // bounded lighting atlas uses the camera-local tangent projection.
            const double baseRadius = std::max(frame.baseRadiusWorld, 1.0);
            const int level = std::clamp(
                static_cast<int>(std::llround(std::log2(2.0 * baseRadius / cellMeters))), 0, 20);
            const int grid = 1 << level;
            const double cellSize = 2.0 * baseRadius / grid;
            const double fadeStartSq = (2.65 * cellSize) * (2.65 * cellSize);
            const double fadeEndSq = (4.25 * cellSize) * (4.25 * cellSize);
            const glm::dvec3 planetOrigin = frame.planetFrame.origin;
            const glm::dquat inverseOrientation = glm::normalize(glm::inverse(frame.planetFrame.orientation));
            const glm::dvec3 cameraLocal = frame.planetFrame.ToLocal(frame.cameraWorld);
            const double cameraLocalLength = glm::length(cameraLocal);
            if (!std::isfinite(cameraLocalLength) || cameraLocalLength <= 1e-9) return 0;
            const glm::dvec3 cameraDirLocal = cameraLocal / cameraLocalLength;
            const glm::dvec3 cameraDirWorld = glm::normalize(frame.planetFrame.orientation * cameraDirLocal);

            const glm::dvec3 windWorld = frame.tangent * m_windMeters.x + frame.bitangent * m_windMeters.y;
            const double windMeters = glm::length(windWorld);
            glm::dquat windRotation(1.0, 0.0, 0.0, 0.0);
            if (windMeters > 1e-6) {
                glm::dvec3 windLocal = inverseOrientation * windWorld;
                windLocal -= cameraDirLocal * glm::dot(windLocal, cameraDirLocal);
                if (glm::length(windLocal) > 1e-9) {
                    const glm::dvec3 windAxis = glm::normalize(glm::cross(cameraDirLocal, glm::normalize(windLocal)));
                    const double windAngle = std::fmod(windMeters / baseRadius, 2.0 * 3.14159265358979323846);
                    windRotation = AxisAngleQuat(windAxis, windAngle);
                }
            }
            const glm::dvec3 sampleDirLocal = glm::conjugate(windRotation) * cameraDirLocal;
            PlanetCubeFace cameraFace = PlanetCubeFace::PositiveX;
            double cameraU = 0.5, cameraV = 0.5;
            if (!PlanetChunkHierarchy::DirectionToFaceUV(sampleDirLocal, cameraFace, cameraU, cameraV))
                return 0;
            const int cameraCellX = std::clamp(static_cast<int>(std::floor(cameraU * grid)), 0, grid - 1);
            const int cameraCellY = std::clamp(static_cast<int>(std::floor(cameraV * grid)), 0, grid - 1);

            std::vector<std::uint64_t> visited;
            visited.reserve((2 * gridRadius + 1) * (2 * gridRadius + 1));
            std::uint32_t count = 0;
            for (int y = -gridRadius; y <= gridRadius; ++y) {
                for (int x = -gridRadius; x <= gridRadius; ++x) {
                    const double s = ((static_cast<double>(cameraCellX + x) + 0.5) / grid) * 2.0 - 1.0;
                    const double t = ((static_cast<double>(cameraCellY + y) + 0.5) / grid) * 2.0 - 1.0;
                    const glm::dvec3 sampleCellDir = PlanetChunkHierarchy::FaceToDirection(cameraFace, s, t);
                    PlanetCubeFace cellFace = cameraFace;
                    double cellU = 0.5, cellV = 0.5;
                    if (!PlanetChunkHierarchy::DirectionToFaceUV(sampleCellDir, cellFace, cellU, cellV))
                        continue;
                    const int cellX = std::clamp(static_cast<int>(std::floor(cellU * grid)), 0, grid - 1);
                    const int cellY = std::clamp(static_cast<int>(std::floor(cellV * grid)), 0, grid - 1);
                    const std::uint64_t cellKey =
                        (static_cast<std::uint64_t>(cellFace) << 42) |
                        (static_cast<std::uint64_t>(cellX) << 21) |
                        static_cast<std::uint64_t>(cellY);
                    if (std::find(visited.begin(), visited.end(), cellKey) != visited.end()) continue;
                    visited.push_back(cellKey);

                    const double canonicalS = ((static_cast<double>(cellX) + 0.5) / grid) * 2.0 - 1.0;
                    const double canonicalT = ((static_cast<double>(cellY) + 0.5) / grid) * 2.0 - 1.0;
                    const glm::dvec3 patternDirLocal =
                        PlanetChunkHierarchy::FaceToDirection(cellFace, canonicalS, canonicalT);
                    const glm::dvec3 cellDirLocal = windRotation * patternDirLocal;
                    const glm::dvec3 cellDirWorld = glm::normalize(frame.planetFrame.orientation * cellDirLocal);
                    const double arc = std::acos(std::clamp(glm::dot(cellDirWorld, cameraDirWorld), -1.0, 1.0));
                    const double distance = arc * baseRadius;
                    const double distanceSq = distance * distance;
                    if (distanceSq >= fadeEndSq) continue;
                    const float edgeFade = 1.0f - glm::smoothstep(
                        static_cast<float>(fadeStartSq), static_cast<float>(fadeEndSq),
                        static_cast<float>(distanceSq));

                    std::uint32_t rng = CellSeed(
                        static_cast<std::int64_t>(cellFace) * grid + cellX, cellY);
                    const Style& style = CloudStyle(type, RandomUnit(rng));
                    if (RandomUnit(rng) >= style.coverage * controls.coverage) continue;

                    glm::dvec3 cellTangent, cellBitangent;
                    PlanetTangentBasis(cellDirWorld, frame.tangent, cellTangent, cellBitangent);
                    const double jitterX = 80.0 * RandomSigned(rng);
                    const double jitterY = 80.0 * RandomSigned(rng);
                    const double clusterAltitude = cloudAltitudeShift + style.altitude +
                        style.altitudeJitter * RandomSigned(rng);
                    const double clusterRadius = std::max(1.0, baseRadius + clusterAltitude);
                    const glm::dvec3 clusterDir = glm::normalize(cellDirWorld +
                        cellTangent * (jitterX / clusterRadius) +
                        cellBitangent * (jitterY / clusterRadius));
                    const float scale = (0.84f + 0.33f * RandomUnit(rng)) * controls.size;
                    const glm::vec3 spread = style.spread * glm::vec3(RandomUnit(rng) < 0.5f ? -scale : scale, scale, scale);
                    const float roll = style.roll * RandomSigned(rng);
                    const bool sheet = &style == &cirrus;
                    const float opacity = (sheet ? -style.opacity : style.opacity) * edgeFade *
                        (0.82f + 0.18f * RandomUnit(rng)) * controls.opacity;
                    const glm::vec3 tint = style.tint * (0.90f + 0.12f * RandomUnit(rng));

                    glm::dvec3 clusterTangent, clusterBitangent;
                    PlanetTangentBasis(clusterDir, frame.tangent, clusterTangent, clusterBitangent);
                    const double clusterRadiusSafe = std::max(clusterRadius, 1.0);
                    m_lightingMask |= 1u << style.lightingLayer;
                    for (std::size_t i = 0; i < style.lobeCount; ++i) {
                        const Lobe& lobe = sheet ? cirrusSheet : lobes[i];
                        const float seed = RandomUnit(rng);
                        const glm::vec3 lobeOffset = spread * lobe.offset;
                        const glm::dvec3 lobeDir = glm::normalize(clusterDir +
                            clusterTangent * (lobeOffset.x / clusterRadiusSafe) +
                            clusterBitangent * (lobeOffset.y / clusterRadiusSafe));
                        const double lobeRadius = std::max(1.0, clusterRadius + lobeOffset.z);
                        const glm::dvec3 centerRelative =
                            (planetOrigin + lobeDir * lobeRadius) - frame.cameraWorld;
                        const glm::vec2 halfSize = style.halfSize * lobe.size *
                            (scale * (0.88f + 0.24f * seed));
                        const float lobeRoll = roll + style.roll * (seed - 0.5f);
                        const glm::vec3 lobeTint = tint * lobe.shade;
                        const glm::vec3 localChart(
                            glm::dot(centerRelative, frame.tangent),
                            glm::dot(centerRelative, frame.bitangent),
                            glm::dot(centerRelative, frame.up));
                        m_lightingSprites[m_lightingCount++] = {
                            glm::vec4(localChart, lobeRoll),
                            glm::vec4(halfSize, seed, static_cast<float>(style.lightingLayer)),
                            glm::vec4(lobeTint, opacity),
                        };
                        if (count >= maxSprites) continue;

                        const float extent = sheet ? halfSize.y :
                            std::max(halfSize.y, glm::mix(halfSize.x, halfSize.y, 0.25f));
                        const float radius = glm::length(glm::vec2(halfSize.x, extent));
                        const glm::vec3 worldCenter{
                            static_cast<float>(centerRelative.x),
                            static_cast<float>(centerRelative.y),
                            static_cast<float>(centerRelative.z)};
                        const float depth = glm::dot(worldCenter, direction);
                        if (depth < -radius || OutsideFrustum(worldCenter, radius, planes)) continue;
                        const float nearFade = glm::smoothstep(32.0f * 32.0f, 120.0f * 120.0f,
                            glm::dot(worldCenter, worldCenter));
                        if (nearFade == 0.0f) continue;

                        m_sprites[count++] = {
                            glm::vec4(worldCenter, lobeRoll),
                            glm::vec4(halfSize, seed, depth),
                            glm::vec4(lobeTint, opacity * nearFade),
                        };
                    }
                }
            }

            std::sort(m_sprites.begin(), m_sprites.begin() + count,
                      [](const AtmosphericCloudSprite& a, const AtmosphericCloudSprite& b) {
                          if (a.halfSizeSeedDepth.w != b.halfSizeSeedDepth.w)
                              return a.halfSizeSeedDepth.w > b.halfSizeSeedDepth.w;
                          return a.halfSizeSeedDepth.z < b.halfSizeSeedDepth.z;
                      });
            return count;
        }

        // Address cells in the moving field's coordinate system, then form sprite positions
        // relative to the camera before narrowing to float for the renderer. Chart z is
        // the camera altitude above the cloud reference plane (planet sea level or world z).
        const glm::dvec2 windSpace = glm::dvec2(frame.cameraChart) - m_windMeters;
        const auto cellX = static_cast<std::int64_t>(std::floor(windSpace.x / cellMeters));
        const auto cellY = static_cast<std::int64_t>(std::floor(windSpace.y / cellMeters));
        const double withinX = windSpace.x - static_cast<double>(cellX) * cellMeters;
        const double withinY = windSpace.y - static_cast<double>(cellY) * cellMeters;

        std::uint32_t count = 0;
        for (int y = -gridRadius; y <= gridRadius; ++y) {
            for (int x = -gridRadius; x <= gridRadius; ++x) {
                const glm::vec2 cellCenter{
                    static_cast<float>((x + 0.5) * cellMeters - withinX),
                    static_cast<float>((y + 0.5) * cellMeters - withinY),
                };
                // Fade by the unjittered cell center so all lobes have reached zero before
                // a row or column can leave the window (at least 4.5 cells from the camera).
                const float distanceSquared = glm::dot(cellCenter, cellCenter);
                if (distanceSquared >= fadeEnd * fadeEnd)
                    continue;
                const float edgeFade = 1.0f - glm::smoothstep(fadeStart * fadeStart, fadeEnd * fadeEnd, distanceSquared);

                std::uint32_t rng = CellSeed(cellX + x, cellY + y);
                const Style& style = CloudStyle(type, RandomUnit(rng));
                if (RandomUnit(rng) >= style.coverage * controls.coverage)
                    continue;

                const glm::vec3 clusterCenter{
                    cellCenter.x + 80.0f * RandomSigned(rng),
                    cellCenter.y + 80.0f * RandomSigned(rng),
                    static_cast<float>(style.altitude + style.altitudeJitter * RandomSigned(rng) +
                        cloudAltitudeShift - frame.cameraChart.z),
                };
                const float scale = (0.84f + 0.33f * RandomUnit(rng)) * controls.size;
                const glm::vec3 spread = style.spread * glm::vec3(RandomUnit(rng) < 0.5f ? -scale : scale, scale, scale);
                const float roll = style.roll * RandomSigned(rng);
                const bool sheet = &style == &cirrus;
                const float opacity = (sheet ? -style.opacity : style.opacity) * edgeFade * (0.82f + 0.18f * RandomUnit(rng)) * controls.opacity;
                const glm::vec3 tint = style.tint * (0.90f + 0.12f * RandomUnit(rng));

                m_lightingMask |= 1u << style.lightingLayer;
                for (std::size_t i = 0; i < style.lobeCount; ++i) {
                    const Lobe& lobe = sheet ? cirrusSheet : lobes[i];
                    const float seed = RandomUnit(rng);
                    const glm::vec3 center = clusterCenter + spread * lobe.offset;
                    const glm::vec2 halfSize = style.halfSize * lobe.size * (scale * (0.88f + 0.24f * seed));
                    const glm::vec4 centerAndRoll(center, roll + style.roll * (seed - 0.5f));
                    const glm::vec3 lobeTint = tint * lobe.shade;
                    m_lightingSprites[m_lightingCount++] = {
                        centerAndRoll,
                        glm::vec4(halfSize, seed, static_cast<float>(style.lightingLayer)),
                        glm::vec4(lobeTint, opacity),
                    };

                    // Include the deeper horizontal card of a bank; a sheet already stores both XY extents.
                    const float extent = sheet ? halfSize.y : std::max(halfSize.y, glm::mix(halfSize.x, halfSize.y, 0.25f));
                    const float radius = glm::length(glm::vec2(halfSize.x, extent));
                    const glm::dvec3 worldCenterD =
                        frame.tangent * static_cast<double>(center.x) +
                        frame.bitangent * static_cast<double>(center.y) +
                        frame.up * static_cast<double>(center.z);
                    const glm::vec3 worldCenter{static_cast<float>(worldCenterD.x),
                        static_cast<float>(worldCenterD.y), static_cast<float>(worldCenterD.z)};
                    const float depth = glm::dot(worldCenter, direction);
                    if (depth < -radius || OutsideFrustum(worldCenter, radius, planes))
                        continue;

                    const float nearFade = glm::smoothstep(32.0f * 32.0f, 120.0f * 120.0f, glm::dot(worldCenter, worldCenter));
                    if (nearFade == 0.0f)
                        continue;

                    m_sprites[count++] = {
                        centerAndRoll,
                        glm::vec4(halfSize, seed, depth),
                        glm::vec4(lobeTint, opacity * nearFade),
                    };
                }
            }
        }

        std::sort(m_sprites.begin(), m_sprites.begin() + count,
                  [](const AtmosphericCloudSprite& a, const AtmosphericCloudSprite& b) {
                      if (a.halfSizeSeedDepth.w != b.halfSizeSeedDepth.w)
                          return a.halfSizeSeedDepth.w > b.halfSizeSeedDepth.w;
                      return a.halfSizeSeedDepth.z < b.halfSizeSeedDepth.z;
                  });
        return count;
    }
}

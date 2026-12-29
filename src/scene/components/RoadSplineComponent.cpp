#include "scene/components/RoadSplineComponent.hpp"
#include "IO/MaterialLibraryDetail.hpp"
#include "IO/VirtualFileSystem.hpp"
#include "modules/gltf/AssetLoader.hpp"
#include "scene/MaterialTextureBindings.hpp"
#include "scene/Scene.hpp"
#include "servers/physics/PhysicsServer.hpp"
#include "servers/rendering/IRenderer.hpp"
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <filesystem>
#include <iterator>

namespace Crescendo {
namespace {
    constexpr double minPointSpacing = 0.15;
    constexpr size_t maxSamples = 32000;

    struct TerrainOnly final : JPH::BodyFilter {
        explicit TerrainOnly(const Scene& scene) {
            for (const auto* ent : scene.entities) {
                if (!ent || !ent->roadTerrain || ent->className == "road_spline") continue;
                const auto found = scene.physics->entityBodyMap.find(ent->index);
                if (found != scene.physics->entityBodyMap.end() &&
                    scene.physics->bodyInterface->GetMotionType(found->second) == JPH::EMotionType::Static) {
                    bodies.push_back(found->second);
                }
            }
        }
        bool ShouldCollide(const JPH::BodyID& id) const override {
            return std::find(bodies.begin(), bodies.end(), id) != bodies.end();
        }
        std::vector<JPH::BodyID> bodies;
    };

    std::optional<glm::dvec3> terrainHit(const PhysicsServer& physics, const TerrainOnly& filter,
                                        glm::dvec3 start, glm::dvec3 displacement) {
        if (filter.bodies.empty()) return std::nullopt;
        const JPH::RRayCast ray(JPH::RVec3(start.x, start.y, start.z),
                              JPH::Vec3(displacement.x, displacement.y, displacement.z));
        JPH::RayCastResult hit;
        if (!physics.physicsSystem->GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, filter)) return std::nullopt;
        return start + displacement * double(hit.mFraction);
    }

    double crossXY(glm::vec3 a, glm::vec3 b) { return double(a.x) * b.y - double(a.y) * b.x; }

    const char* bakeRoad(const RoadSplineSettings& road, std::vector<RoadSample>& samples,
                         std::vector<Vertex>& vertices, std::vector<uint32_t>& indices) {
        if (!std::isfinite(road.width) || road.width < 0.5f || road.width > 100.0f ||
            !std::isfinite(road.metersPerTile) || road.metersPerTile < 0.1f || road.metersPerTile > 100.0f) {
            return "Use a width of 0.5–100 m and a tile size of 0.1–100 m.";
        }
        const auto& points = road.points;
        if (points.size() > maxSamples) return "Too many road points.";
        for (const auto& point : points) {
            const auto& p = point.position;
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return "Invalid point position.";
            if (!std::isfinite(point.bankDegrees) || std::abs(point.bankDegrees) > RoadSplinePoint::maxBankDegrees)
                return "Use a bank angle from -30 to 30 degrees.";
        }
        if (road.closedLoop && points.size() < 3) return "A circuit needs at least three points.";
        if (points.size() < 2) return nullptr;
        const size_t segments = road.closedLoop ? points.size() : points.size() - 1;

        std::vector<glm::dvec2> direction;
        direction.reserve(segments);
        double totalLength = 0.0;
        for (size_t i = 0; i < segments; ++i) {
            const auto delta = points[(i + 1) % points.size()].position - points[i].position;
            const double chord = glm::length(glm::dvec2(delta));
            if (chord < minPointSpacing) return "Separate adjacent points by at least 0.15 m in plan view.";
            totalLength += glm::length(delta);
            if (totalLength > maxSamples * 0.65) return "Road is too long; split it into shorter splines.";
            direction.emplace_back(glm::dvec2(delta) / chord);
        }
        const auto tangent = [&](size_t i) {
            if (!road.closedLoop) {
                if (i == 0) return direction.front();
                if (i == segments) return direction.back();
            }
            const auto sum = direction[(i + segments - 1) % segments] + direction[i];
            return glm::dot(sum, sum) > 1e-8 ? glm::normalize(sum) : glm::dvec2(0.0);
        };
        const size_t guess = static_cast<size_t>(totalLength / 0.65) + points.size();
        samples.reserve(guess);
        vertices.reserve(2 * guess);
        indices.reserve(6 * guess);
        double distance = 0.0;
        const auto& anchor = points.front().position;
        double crossfallStart = std::sin(glm::radians(points.front().bankDegrees));
        for (size_t i = 0; i < segments; ++i) {
            const size_t end = (i + 1) % points.size();
            const auto delta = points[end].position - points[i].position;
            const double crossfallEnd = std::sin(glm::radians(points[end].bankDegrees));
            const double chord = glm::length(glm::dvec2(delta));
            const auto m0 = tangent(i) * chord;
            const auto m1 = tangent(end) * chord;
            if (m0 == glm::dvec2(0) || m1 == glm::dvec2(0)) return "Use a wider turn instead of reversing at one point.";
            // The control polygon bounds curve length, so even long spans get intermediate samples.
            const double lengthBound = glm::length(glm::dvec3(m0, delta.z) / 3.0) +
                glm::length(glm::dvec3(glm::dvec2(delta) - (m0 + m1) / 3.0, delta.z / 3.0)) +
                glm::length(glm::dvec3(m1, delta.z) / 3.0);
            const auto steps = static_cast<unsigned>(std::max(4.0, std::ceil(lengthBound / 0.65)));
            if (samples.size() + steps + 1 > maxSamples) return "Road is too long; split it into shorter splines.";
            for (unsigned step = (i == 0 ? 0 : 1); step <= steps; ++step) {
                const double t = double(step) / steps;
                const double t2 = t * t;
                const auto xy = t2 * (3.0 - 2.0 * t) * glm::dvec2(delta) +
                    t * (1.0 - t) * ((1.0 - t) * m0 - t * m1);
                const auto derivative = 6.0 * t * (1.0 - t) * glm::dvec2(delta) +
                    (1.0 - 4.0 * t + 3.0 * t2) * m0 + (3.0 * t2 - 2.0 * t) * m1;
                if (glm::dot(derivative, derivative) < 1e-10) return "The bend has no usable tangent.";
                const auto center = step == steps ? points[end].position : points[i].position + glm::dvec3(xy, t * delta.z);
                if (!samples.empty()) distance += glm::length(center - samples.back().center);
                // Interpolate edge height, not angle, to match the linear centerline grade through a bank transition.
                const double crossfall = step == steps ? crossfallEnd : glm::mix(crossfallStart, crossfallEnd, t);
                const auto horizontalRight = glm::normalize(glm::dvec2(derivative.y, -derivative.x));
                const glm::dvec3 right(horizontalRight * std::sqrt(1.0 - crossfall * crossfall), crossfall);
                samples.push_back({center, right, i, distance});
                for (int side : {-1, 1}) {
                    Vertex v{};
                    v.pos = glm::vec3(center - anchor + (side * 0.5 * road.width) * right);
                    v.color = glm::vec3(1.0f);
                    v.bitangent = glm::vec3(right);
                    v.texCoord = {float(distance / road.metersPerTile), side < 0 ? 0.0f : road.width / road.metersPerTile};
                    v.texCoord1.x = static_cast<float>(distance);
                    vertices.push_back(v);
                }
                if (samples.size() == 1) continue;
                const auto a = static_cast<uint32_t>(vertices.size() - 4);
                const auto &l = vertices[a].pos, &r = vertices[a + 1].pos;
                const auto &nl = vertices[a + 2].pos, &nr = vertices[a + 3].pos;
                if (crossXY(r - l, nl - l) <= 0.0 || crossXY(nr - r, nl - r) <= 0.0)
                    return "Road edges fold at this bend. Widen the turn or narrow the road.";
                indices.insert(indices.end(), {a, a + 1, a + 2, a + 1, a + 3, a + 2});
            }
            crossfallStart = crossfallEnd;
        }
        // Stretch to a whole number of asphalt repeats on a circuit so the join doesn't show.
        const double tileScale = road.closedLoop ? std::max(1.0, std::round(distance / road.metersPerTile)) / distance : 0.0;
        for (size_t i = 0; i < vertices.size(); ++i) {
            const auto before = i < 2 ? (road.closedLoop ? vertices.size() - 4 + i : i) : i - 2;
            const auto after = i + 2 >= vertices.size() ? (road.closedLoop ? 2 + (i & 1) : i) : i + 2;
            auto& v = vertices[i];
            if (road.closedLoop) v.texCoord.x = static_cast<float>(samples[i / 2].distance * tileScale);
            v.tangent = glm::normalize(vertices[after].pos - vertices[before].pos);
            v.normal = glm::normalize(glm::cross(v.bitangent, v.tangent));
        }
        return nullptr;
    }

    void addTrackBands(const RoadSplineSettings& road, const std::vector<RoadSample>& samples,
                       std::vector<Vertex>& vertices, std::vector<uint32_t>& indices) {
        if (samples.empty() || (!road.edgeLines && !road.cornerCurbs)) return;
        const auto surface = std::move(vertices);
        const float width = road.width;
        const float curb = std::min(0.60f, width * 0.16f);
        const float inset = curb + std::min(0.10f, width * 0.025f);
        const float lineEnd = inset + std::min(0.16f, width * 0.035f);
        const float lanes[]{0.0f, curb * 0.5f, curb, inset, lineEnd,
                            width - lineEnd, width - inset, width - curb, width - curb * 0.5f, width};
        constexpr size_t bands = std::size(lanes) - 1;
        vertices.clear();
        vertices.reserve(samples.size() * bands * 2);
        indices.clear();
        indices.reserve((samples.size() - 1) * bands * 6);
        for (size_t band = 0; band < bands; ++band) {
            const bool onLeft = band < 2;
            const bool curbBand = road.cornerCurbs && (onLeft || band >= bands - 2);
            const bool paintBand = road.edgeLines && (band == 3 || band == 5);
            const auto first = static_cast<uint32_t>(vertices.size());
            for (size_t i = 0; i < samples.size(); ++i) {
                const auto& l = surface[2 * i];
                const auto& r = surface[2 * i + 1];
                // Inside = the low side of the bank. Blend in the curb as crossfall increases.
                const float weight = curbBand ? glm::smoothstep(0.035f, 0.12f,
                    static_cast<float>(samples[i].right.z) * (onLeft ? 1.0f : -1.0f)) : 0.0f;
                for (const size_t row : {band, band + 1}) {
                    Vertex v = l;
                    v.pos = glm::mix(l.pos, r.pos, lanes[row] / width);
                    if (row == 1 || row == bands - 1) v.pos.z += 0.07f * weight;
                    v.texCoord.y = lanes[row] / road.metersPerTile;
                    v.texCoord1.y = paintBand ? -1.0f : weight;
                    vertices.push_back(v);
                }
                if (i == 0) continue;
                const auto a = static_cast<uint32_t>(vertices.size() - 4);
                indices.insert(indices.end(), {a, a + 1, a + 2, a + 1, a + 3, a + 2});
            }
            const auto count = static_cast<uint32_t>(samples.size() * 2);
            for (uint32_t j = 0; j < count; ++j) {
                auto& v = vertices[first + j];
                const auto before = first + (j < 2 ? (road.closedLoop ? count - 4 + j : j) : j - 2);
                const auto after = first + (j + 2 >= count ? (road.closedLoop ? 2 + (j & 1u) : j) : j + 2);
                const auto left = first + (j & ~1u);
                v.bitangent = glm::normalize(vertices[left + 1].pos - vertices[left].pos);
                v.tangent = glm::normalize(vertices[after].pos - vertices[before].pos);
                v.normal = glm::normalize(glm::cross(v.bitangent, v.tangent));
            }
        }
    }

    RoadSample sampleAt(const std::vector<RoadSample>& samples, double station) {
        auto hi = std::lower_bound(samples.begin(), samples.end(), station,
            [](const RoadSample& sample, double d) { return sample.distance < d; });
        if (hi == samples.begin()) return samples.front();
        if (hi == samples.end()) return samples.back();
        const auto& lo = *std::prev(hi);
        const double t = (station - lo.distance) / (hi->distance - lo.distance);
        return {glm::mix(lo.center, hi->center, t), glm::mix(lo.right, hi->right, t), hi->segment, station};
    }

    constexpr size_t maxLightPoles = 256;
    using FixtureEntities = std::vector<std::unique_ptr<CBaseEntity>>;

    const char* buildLightFixtures(const Scene& model, const RoadSplineSettings& road,
                                   const std::vector<RoadSample>& samples, FixtureEntities& fixtures) {
        if (samples.empty()) return nullptr;
        const auto& lights = road.lights;
        const double length = samples.back().distance;
        const double count = std::max(1.0, std::round(length / lights.spacing));
        if (count > maxLightPoles) return "Use wider light spacing (at most 256 poles per road).";
        const size_t parts = std::count_if(model.entities.begin(), model.entities.end(),
            [](const CBaseEntity* part) { return part->modelIndex >= 0; });
        fixtures.reserve(static_cast<size_t>(count) * (parts + (lights.intensity > 0.0f)));

        for (size_t i = 0; i < static_cast<size_t>(count); ++i) {
            // Half-spacing at either end leaves the start/finish clear and closes a loop evenly.
            const auto sample = sampleAt(samples, (i + 0.5) * (length / count));
            const glm::dvec2 right = glm::normalize(glm::dvec2(sample.right));
            const glm::dvec3 base = sample.center + sample.right * (0.5 * road.width) +
                glm::dvec3(right * static_cast<double>(lights.setback), 0.0);
            const double yaw = std::atan2(right.y, right.x); // The fixture faces inward along local -X.
            const auto modelRotation = glm::angleAxis(yaw + glm::radians(double(lights.modelYaw)), glm::dvec3(0, 0, 1));
            for (const auto* part : model.entities) {
                if (part->modelIndex < 0) continue;
                auto fixture = std::make_unique<CBaseEntity>();
                fixture->modelIndex = part->modelIndex;
                fixture->origin = base + modelRotation * part->origin;
                fixture->angles = glm::degrees(glm::eulerAngles(modelRotation * glm::dquat(part->Rotation())));
                fixture->scale = part->scale;
                MaterialLibraryDetail::materialFields([&](const char*, const char*, auto field) {
                    fixture.get()->*field = part->*field;
                });
                for (const auto& binding : materialTextureBindings)
                    fixture.get()->*binding.id = part->*binding.id;
                fixtures.push_back(std::move(fixture));
            }
            if (lights.intensity > 0.0f) {
                auto emitter = std::make_unique<CBaseEntity>();
                emitter->className = "light_spot";
                emitter->origin = base + glm::dvec3(-0.5 * right, lights.height);
                emitter->angles = {0.0f, 40.0f, static_cast<float>(glm::degrees(yaw))};
                emitter->emission = lights.intensity;
                emitter->spotLight = {std::max(25.0f, lights.height * 4.0f), 32.0f, 55.0f};
                fixtures.push_back(std::move(emitter));
            }
        }
        return nullptr;
    }

    void addTurnBarriers(const RoadSplineSettings& road, const std::vector<RoadSample>& samples,
                         std::vector<Vertex>& vertices, std::vector<uint32_t>& indices) {
        if (!road.turnBarriers || samples.size() < 2) return;
        const double length = samples.back().distance;
        const size_t spans = samples.size() - 1;
        const auto rightAt = [&](double station) {
            if (road.closedLoop) {
                station = std::fmod(station, length);
                if (station < 0.0) station += length;
            }
            return glm::normalize(glm::dvec2(sampleAt(samples, station).right));
        };
        std::vector<int> sides(spans);
        for (size_t i = 0; i < spans; ++i) {
            const double mid = (samples[i].distance + samples[i + 1].distance) * 0.5;
            const auto a = rightAt(mid - 2.5);
            const auto b = rightAt(mid + 2.5);
            const double turn = a.x * b.y - a.y * b.x;
            sides[i] = turn > 0.12 ? 1 : turn < -0.12 ? -1 : 0;
        }

        // Keep barriers continuous across brief curvature dips within a bend, not across straights.
        const auto first = std::find_if(sides.begin(), sides.end(), [](int side) { return side != 0; });
        if (first == sides.end()) return;
        const size_t begin = static_cast<size_t>(first - sides.begin());
        const size_t stop = road.closedLoop ? begin + spans : spans - 1;
        size_t previous = begin;
        for (size_t i = begin + 1; i <= stop; ++i) {
            const int side = sides[i % spans];
            if (!side) continue;
            const auto station = [&](size_t j) { return samples[j % spans].distance + (j / spans) * length; };
            if (i > previous + 1 && side == sides[previous % spans] && station(i) - station(previous + 1) <= 8.0) {
                for (size_t j = previous + 1; j < i; ++j) sides[j % spans] = side;
            }
            previous = i;
        }

        using Ring = std::array<glm::vec3, 4>;
        const auto ring = [&](const RoadSample& sample, double side) -> Ring {
            const glm::dvec3 outward(glm::normalize(glm::dvec2(sample.right)) * side, 0.0);
            const glm::vec3 inside(sample.center - samples.front().center + side * (0.5 * road.width) * sample.right
                                   + outward * static_cast<double>(road.turnBarrierOffset) - glm::dvec3(0, 0, 0.22));
            const glm::vec3 outside = inside + glm::vec3(outward * 0.23);
            const glm::vec3 height(0, 0, 1.12f);
            return {inside, outside, outside + height, inside + height};
        };
        const auto quad = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, float startHeight, float endHeight, int side) {
            const auto n = glm::normalize(glm::cross(b - a, c - a)) * static_cast<float>(side);
            const auto first = static_cast<uint32_t>(vertices.size());
            const glm::vec3 positions[]{a, b, c, d};
            for (size_t j = 0; j < 4; ++j) {
                Vertex v{};
                v.pos = positions[j];
                v.normal = n;
                v.color = glm::vec3(1.0f);
                v.texCoord1 = {j < 2 ? startHeight : endHeight, -2.0f};
                vertices.push_back(v);
            }
            if (side > 0) indices.insert(indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
            else indices.insert(indices.end(), {first, first + 2, first + 1, first, first + 3, first + 2});
        };
        for (size_t i = 0; i < spans; ++i) {
            const int side = sides[i];
            if (!side) continue;
            const auto a = ring(samples[i], side), b = ring(samples[i + 1], side);
            for (size_t j = 0; j < 4; ++j) {
                const size_t next = (j + 1) % 4;
                quad(a[j], b[j], b[next], a[next], j >= 2 ? 1.0f : 0.0f, next >= 2 ? 1.0f : 0.0f, side);
            }
            if ((road.closedLoop || i > 0 ? sides[(i + spans - 1) % spans] : 0) != side)
                quad(a[0], a[1], a[2], a[3], 0.0f, 1.0f, side);
            if ((road.closedLoop || i + 1 < spans ? sides[(i + 1) % spans] : 0) != side)
                quad(b[0], b[1], b[2], b[3], 0.0f, 1.0f, -side);
        }
    }
}

RoadSplineComponent::RoadSplineComponent(IRenderer& renderer, Scene& scene) : renderer(renderer), scene(scene) {}

RoadSplineComponent::~RoadSplineComponent() {
    if (!scene.vegetation.ScatterRecipes().empty() && samples.size() >= 2) {
        std::vector<glm::dvec2> centerline;
        centerline.reserve(samples.size());
        for (const auto& sample : samples) centerline.emplace_back(sample.center.x, sample.center.y);
        scene.vegetation.MarkScatterRoadDirty(centerline, settings.closedLoop,
            static_cast<double>(settings.width) * 0.5, settings.turnBarrierOffset);
    }
    if (body) scene.physics->DestroyCollider(*body);
    if (owner->modelIndex >= 0) renderer.setProceduralMesh(owner->modelIndex, {}, {});
}

void RoadSplineComponent::SyncLighting(const EnvironmentSettings& environment) {
    const bool lightsOn = environment.skyType != SkyType::Procedural || !environment.enableTimeOfDay ||
        environment.timeOfDayHours >= 18.0f || environment.timeOfDayHours < 6.0f;
    if (lightFixturesLit == lightsOn || lightFixtures.size() != lightFixtureStates.size()) return;
    for (size_t i = 0; i < lightFixtures.size(); ++i) {
        auto& fixture = *lightFixtures[i];
        const auto& original = lightFixtureStates[i];
        fixture.emission = lightsOn ? original.emission : 0.0f;
        fixture.emissiveRadiance = lightsOn ? original.emissiveRadiance : glm::vec3(0.0f);
        fixture.emissiveTextureID = lightsOn ? original.emissiveTextureID : 0;
    }
    lightFixturesLit = lightsOn;
}

const char* RoadSplineComponent::Commit(RoadSplineSettings next) {
    std::vector<RoadSample> nextSamples;
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    if (const char* error = bakeRoad(next, nextSamples, vertices, indices)) return error;
    addTrackBands(next, nextSamples, vertices, indices);
    addTurnBarriers(next, nextSamples, vertices, indices);

    auto& lights = next.lights;
    if (!lights.model.empty()) {
        lights.model = VirtualFileSystem::Get().CanonicalProjectReference(lights.model);
        if (lights.model.empty()) return "Choose a light model inside the current project.";
        const auto ext = std::filesystem::path(lights.model).extension();
        if (ext != ".glb" && ext != ".gltf") return "Use a .glb or .gltf light model.";
        if (!std::isfinite(lights.spacing) || lights.spacing < 5.0f || lights.spacing > 500.0f ||
            !std::isfinite(lights.setback) || lights.setback < 0.0f || lights.setback > 50.0f ||
            !std::isfinite(lights.height) || lights.height < 0.0f || lights.height > 50.0f ||
            !std::isfinite(lights.modelYaw) ||
            !std::isfinite(lights.intensity) || lights.intensity < 0.0f || lights.intensity > 100.0f) {
            return "Use 5–500 m spacing, 0–50 m setback and height, and 0–100 intensity.";
        }
    }
    const bool modelChanged = lights.model != settings.lights.model;
    const bool fixturesChanged = modelChanged || (!lights.model.empty() &&
        (!(lights == settings.lights) || next.width != settings.width ||
         !std::equal(samples.begin(), samples.end(), nextSamples.begin(), nextSamples.end(),
            [](const RoadSample& a, const RoadSample& b) {
                return a.center == b.center && a.right == b.right && a.distance == b.distance;
            })));
    std::unique_ptr<Scene> nextModel;
    FixtureEntities nextFixtures;
    if (fixturesChanged && !lights.model.empty()) {
        try {
            if (modelChanged) {
                nextModel = std::make_unique<Scene>();
                AssetLoader::loadModel(&renderer, lights.model, nextModel.get());
                if (std::none_of(nextModel->entities.begin(), nextModel->entities.end(),
                        [](const CBaseEntity* part) { return part->modelIndex >= 0; }))
                    return "Could not load a mesh from the light model.";
            }
            if (const auto* error = buildLightFixtures(nextModel ? *nextModel : *lightModel, next, nextSamples, nextFixtures))
                return error;
        } catch (const std::exception& error) {
            std::cerr << "[Road lights] " << error.what() << '\n';
            return "Could not build the road lights.";
        }
    }

    JPH::BodyID nextBody;
    int texture = vertices.empty() ? 0 : owner->textureID;
    int mesh = owner->modelIndex;
    try {
        if (!vertices.empty()) {
            if (next.asphalt.empty()) texture = 0;
            else if (texture == 0 || next.asphalt != settings.asphalt) texture = renderer.acquireTexture(next.asphalt);
            if (scene.physics) {
                nextBody = scene.physics->CreateStaticMeshBody(vertices, indices, next.points.front().position,
                    glm::quat(1, 0, 0, 0), glm::vec3(1.0f), false, 1.0f);
                if (nextBody.IsInvalid()) return "Could not build the road collider.";
            }
            mesh = renderer.setProceduralMesh(mesh, vertices, indices);
            if (mesh < 0) {
                if (!nextBody.IsInvalid()) scene.physics->DestroyCollider(nextBody.GetIndexAndSequenceNumber());
                return "Could not upload the road mesh.";
            }
        } else if (mesh >= 0) {
            mesh = renderer.setProceduralMesh(mesh, {}, {});
        }
    } catch (const std::exception& error) {
        if (!nextBody.IsInvalid()) scene.physics->DestroyCollider(nextBody.GetIndexAndSequenceNumber());
        std::cerr << "[Road] " << error.what() << '\n';
        return "Could not upload the road surface.";
    }
    if (body) scene.physics->DestroyCollider(*body);
    if (nextBody.IsInvalid()) body.reset();
    else body = nextBody.GetIndexAndSequenceNumber();
    owner->modelIndex = mesh;
    owner->textureID = texture;
    if (!vertices.empty()) {
        owner->origin = next.points.front().position;
        owner->angles = glm::vec3(0.0f);
        owner->scale = glm::vec3(1.0f);
    }
    if (modelChanged) lightModel = std::move(nextModel);
    if (fixturesChanged) {
        lightFixtures = std::move(nextFixtures);
        lightFixtureStates.clear();
        lightFixtureStates.reserve(lightFixtures.size());
        for (const auto& fixture : lightFixtures) {
            lightFixtureStates.push_back({fixture->emission, fixture->emissiveRadiance, fixture->emissiveTextureID});
        }
        lightFixturesLit = true;
    }
    const bool hasScatterRecipes = !scene.vegetation.ScatterRecipes().empty();
    std::vector<glm::dvec2> oldCenterline;
    std::vector<glm::dvec2> newCenterline;
    if (hasScatterRecipes) {
        oldCenterline.reserve(samples.size());
        for (const auto& sample : samples) oldCenterline.emplace_back(sample.center.x, sample.center.y);
        newCenterline.reserve(nextSamples.size());
        for (const auto& sample : nextSamples) newCenterline.emplace_back(sample.center.x, sample.center.y);
    }
    const bool oldClosedLoop = settings.closedLoop;
    const double oldHalfWidth = static_cast<double>(settings.width) * 0.5;
    const double oldBarrierOffset = settings.turnBarrierOffset;
    settings = std::move(next);
    samples = std::move(nextSamples);
    SyncLighting(scene.environment);
    if (hasScatterRecipes) {
        if (oldCenterline.size() >= 2) {
            scene.vegetation.MarkScatterRoadDirty(oldCenterline, oldClosedLoop, oldHalfWidth, oldBarrierOffset);
        }
        if (newCenterline.size() >= 2) {
            scene.vegetation.MarkScatterRoadDirty(newCenterline, settings.closedLoop,
                static_cast<double>(settings.width) * 0.5, settings.turnBarrierOffset);
        }
    }
    return nullptr;
}

bool RoadSplineComponent::BuildGradingSurface(std::vector<Vertex>& vertices, std::vector<uint32_t>& indices) const {
    std::vector<RoadSample> builtSamples;
    if (bakeRoad(settings, builtSamples, vertices, indices) || indices.empty()) return false;
    addTrackBands(settings, builtSamples, vertices, indices);
    return true;
}

double RoadSplineComponent::FinishPaintLength() const {
    if (!settings.startFinish || samples.empty() || samples.back().distance < 12.0) return 0.0;
    return settings.closedLoop ? -samples.back().distance : samples.back().distance;
}

std::optional<RoadTrackLayout> RoadSplineComponent::TimingLayout() const {
    const double paintLength = FinishPaintLength();
    if (paintLength == 0.0) return std::nullopt;

    const auto gate = [&](double station) {
        const auto sample = sampleAt(samples, station);
        const glm::dvec2 right(sample.right);
        const double horizontal = glm::length(right);
        return RoadTrackGate{sample.center, glm::dvec2(-right.y, right.x) / horizontal,
                             0.5 * settings.width * horizontal};
    };

    if (!settings.closedLoop) {
        // Keep these two distances aligned with the marking in material.frag.
        return RoadTrackLayout{gate(2.5), {gate(4.0), gate(paintLength - 4.0)}};
    }
    const double length = -paintLength;
    const auto seam = gate(0.0);
    return RoadTrackLayout{gate(length - 3.5), {seam, gate(length * 0.25), gate(length * 0.5), gate(length * 0.75), seam}, true};
}

const char* RoadSplineComponent::FitToTerrain() {
    if (!scene.physics) return "There is no terrain collision in this scene.";
    if (settings.points.empty()) return "Place a road point first.";
    const TerrainOnly filter(scene);
    if (filter.bodies.empty()) return "Mark a static mesh as Road Terrain in its inspector first.";
    auto next = settings;
    const auto below = [&](glm::dvec3 p) {
        return terrainHit(*scene.physics, filter, p + glm::dvec3(0, 0, 2048), glm::dvec3(0, 0, -4096));
    };
    size_t section = 0;
    for (auto& point : next.points) {
        const auto centerHit = below(point.position);
        if (!centerHit) return "A road point has no marked terrain beneath it. Heights were not changed.";
        double height = centerHit->z;
        if (!samples.empty()) {
            const auto& sample = samples[section];
            if (point.bankDegrees != 0.0) {
                const auto offset = sample.right * (0.5 * next.width);
                height += std::abs(offset.z);
                for (double side : {-1.0, 1.0}) {
                    if (const auto edgeHit = below(point.position + side * offset)) {
                        height = std::max(height, edgeHit->z - side * offset.z);
                    }
                }
            }
            // The first sample is point 1. Each following point ends its preceding interval.
            if (section + 1 < samples.size()) {
                const size_t interval = samples[section + 1].segment;
                do { ++section; } while (section + 1 < samples.size() && samples[section + 1].segment == interval);
            }
        }
        point.position.z = height + RoadSplineSettings::terrainClearance;
    }
    return Commit(std::move(next));
}

std::optional<glm::dvec3> RoadSplineComponent::TerrainHit(const Scene& scene, glm::dvec3 start, glm::dvec3 displacement) {
    if (!scene.physics) return std::nullopt;
    return terrainHit(*scene.physics, TerrainOnly(scene), start, displacement);
}
}

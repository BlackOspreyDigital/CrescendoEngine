#include <crescendo/Surface.hpp>

#include "scene/Scene.hpp"
#include "scene/components/TerrainComponent.hpp"
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include <crescendo/PlanetSurface.hpp>

#include <algorithm>
#include <cmath>
#include <set>

namespace Crescendo {
namespace {
glm::dquat EulerDegreesQuat(glm::vec3 anglesDegrees) {
    const glm::dvec3 radians = glm::radians(glm::dvec3(anglesDegrees));
    const glm::dquat qx = glm::angleAxis(radians.x, glm::dvec3(1.0, 0.0, 0.0));
    const glm::dquat qy = glm::angleAxis(radians.y, glm::dvec3(0.0, 1.0, 0.0));
    const glm::dquat qz = glm::angleAxis(radians.z, glm::dvec3(0.0, 0.0, 1.0));
    return glm::normalize(qz * qy * qx);
}

std::pair<int, double> GridInterval(double position, double size, int cells) {
    int cell = std::clamp(static_cast<int>(position / size * cells), 0, cells - 1);
    const auto coordinate = [&](int gridIndex) {
        return double(HeightfieldGrid::Coordinate(size, cells, gridIndex));
    };
    if (cell > 0 && position < coordinate(cell)) --cell;
    else if (cell + 1 < cells && position >= coordinate(cell + 1)) ++cell;
    const double left = coordinate(cell);
    return {cell, (position - left) / (coordinate(cell + 1) - left)};
}

float InterpolateWeight(const Heightfield& field, size_t index, int component) {
    if (field.surfaceWeights.empty()) return 0.0f;
    return component == 0 ? field.surfaceWeights[index].x : field.surfaceWeights[index].y;
}
} // namespace

uint64_t SurfaceLayerIdOf(std::string_view name) {
    // FNV-1a 64-bit, stable across runs and platforms.
    uint64_t hash = 14695981039346656037ULL;
    for (const unsigned char ch : name) {
        hash ^= ch;
        hash *= 1099511628211ULL;
    }
    return hash;
}

bool SurfaceSample::HasLayer(SurfaceLayerId id) const {
    for (uint32_t i = 0; i < layerCount && i < layers.size(); ++i) {
        if (layers[i].id == id) return true;
    }
    return false;
}

float SurfaceSample::Weight(SurfaceLayerId id) const {
    float total = 0.0f;
    for (uint32_t i = 0; i < layerCount && i < layers.size(); ++i) {
        if (layers[i].id == id) total += layers[i].weight;
    }
    return total;
}

float SurfaceSample::TotalWeight() const {
    float total = 0.0f;
    for (uint32_t i = 0; i < layerCount && i < layers.size(); ++i) total += layers[i].weight;
    return total;
}

bool SurfaceSampler::HasLayer(std::string_view name) const {
    std::vector<std::string> names;
    LayerNames(names);
    return std::find(names.begin(), names.end(), name) != names.end();
}

SurfaceTransform SurfaceTransform::FromEntity(glm::dvec3 origin, glm::vec3 anglesDegrees, glm::vec3 scale) {
    SurfaceTransform transform;
    transform.origin = origin;
    transform.rotation = EulerDegreesQuat(anglesDegrees);
    transform.scale = glm::dvec3(scale);
    return transform;
}

glm::dvec3 SurfaceTransform::ToWorld(glm::dvec3 local) const {
    return origin + rotation * (scale * local);
}

glm::dvec3 SurfaceTransform::ToLocal(glm::dvec3 world) const {
    const glm::dvec3 rotated = glm::inverse(rotation) * (world - origin);
    return glm::dvec3(
        std::abs(scale.x) > 1e-12 ? rotated.x / scale.x : 0.0,
        std::abs(scale.y) > 1e-12 ? rotated.y / scale.y : 0.0,
        std::abs(scale.z) > 1e-12 ? rotated.z / scale.z : 0.0);
}

glm::dvec3 SurfaceTransform::ToWorldNormal(glm::dvec3 local) const {
    const glm::dvec3 inverseScale(
        std::abs(scale.x) > 1e-12 ? 1.0 / scale.x : 0.0,
        std::abs(scale.y) > 1e-12 ? 1.0 / scale.y : 0.0,
        std::abs(scale.z) > 1e-12 ? 1.0 / scale.z : 0.0);
    const glm::dvec3 normal = rotation * (local * inverseScale);
    const double length = glm::length(normal);
    return length > 1e-12 ? normal / length : glm::dvec3(0.0, 0.0, 1.0);
}

glm::vec3 SurfaceTransform::ToWorldDirection(glm::dvec3 local) const {
    const glm::dvec3 direction = rotation * (local * scale);
    const double length = glm::length(direction);
    return length > 1e-12 ? glm::vec3(direction / length) : glm::vec3(0.0f, 0.0f, 1.0f);
}

void HeightfieldSurfaceLayerNames(std::vector<std::string>& out) {
    out.push_back(std::string(SurfaceBaseLayerName));
    out.push_back(std::string(SurfaceGrassLayerName));
    out.push_back(std::string(SurfaceDirtLayerName));
}

bool HeightfieldSurfaceSampler::HasLayer(std::string_view name) const {
    return name == SurfaceBaseLayerName || name == SurfaceGrassLayerName || name == SurfaceDirtLayerName;
}

bool SampleHeightfieldSurface(const Heightfield& field, const SurfaceTransform& transform,
                              uint64_t revision, const SurfaceQuery& query, SurfaceSample& out) {
    out = {};
    if (!HeightfieldGrid::ValidLayout(field)) return false;
    if (!field.surfaceWeights.empty() && field.surfaceWeights.size() != field.heights.size()) return false;
    if (!std::isfinite(query.position.x) || !std::isfinite(query.position.y) || !std::isfinite(query.position.z))
        return false;
    if (std::abs(transform.scale.x) <= 1e-12 || std::abs(transform.scale.y) <= 1e-12)
        return false;

    const glm::dvec3 local = transform.ToLocal(query.position);
    const auto inside = [](double position, double size, int cells) {
        return position >= 0.0 && position <= double(HeightfieldGrid::Coordinate(size, cells, cells));
    };
    if (!inside(local.x, field.size.x, field.cells.x) || !inside(local.y, field.size.y, field.cells.y))
        return false;

    const auto [x, u] = GridInterval(local.x, field.size.x, field.cells.x);
    const auto [y, v] = GridInterval(local.y, field.size.y, field.cells.y);
    const int stride = field.cells.x + 1;
    const int i = y * stride + x;
    const size_t ia = static_cast<size_t>(i);
    const size_t ib = ia + 1;
    const size_t ic = ia + static_cast<size_t>(stride);
    const size_t id = ic + 1;
    const double ha = field.heights[ia];
    const double hb = field.heights[ib];
    const double hc = field.heights[ic];
    const double hd = field.heights[id];

    double height = 0.0;
    double dhdx = 0.0;
    double dhdy = 0.0;
    double grass = 0.0;
    double dirt = 0.0;
    const double stepX = field.size.x / field.cells.x;
    const double stepY = field.size.y / field.cells.y;
    if (u + v <= 1.0) {
        const double wa = 1.0 - u - v;
        height = wa * ha + u * hb + v * hc;
        dhdx = (hb - ha) / stepX;
        dhdy = (hc - ha) / stepY;
        grass = wa * InterpolateWeight(field, ia, 0) + u * InterpolateWeight(field, ib, 0) +
            v * InterpolateWeight(field, ic, 0);
        dirt = wa * InterpolateWeight(field, ia, 1) + u * InterpolateWeight(field, ib, 1) +
            v * InterpolateWeight(field, ic, 1);
    } else {
        const double wb = 1.0 - v;
        const double wd = u + v - 1.0;
        const double wc = 1.0 - u;
        height = wb * hb + wd * hd + wc * hc;
        dhdx = (hd - hc) / stepX;
        dhdy = (hd - hb) / stepY;
        grass = wb * InterpolateWeight(field, ib, 0) + wd * InterpolateWeight(field, id, 0) +
            wc * InterpolateWeight(field, ic, 0);
        dirt = wb * InterpolateWeight(field, ib, 1) + wd * InterpolateWeight(field, id, 1) +
            wc * InterpolateWeight(field, ic, 1);
    }

    const glm::dvec3 localNormal = glm::normalize(glm::dvec3(-dhdx, -dhdy, 1.0));
    const double base = std::max(0.0, 1.0 - grass - dirt);

    out.valid = true;
    out.position = transform.ToWorld(glm::dvec3(local.x, local.y, height));
    out.normal = glm::vec3(transform.ToWorldNormal(localNormal));
    const glm::dvec3 localUp = glm::normalize(transform.rotation * glm::dvec3(0.0, 0.0, 1.0));
    out.up = glm::vec3(localUp);
    out.revision = revision;
    out.layerCount = 3;
    out.layers[0] = {SurfaceLayerIdOf(SurfaceBaseLayerName), static_cast<float>(base)};
    out.layers[1] = {SurfaceLayerIdOf(SurfaceGrassLayerName), static_cast<float>(grass)};
    out.layers[2] = {SurfaceLayerIdOf(SurfaceDirtLayerName), static_cast<float>(dirt)};
    return true;
}

void CompositeSurfaceSampler::AddSampler(std::shared_ptr<SurfaceSampler> sampler) {
    if (sampler) samplers_.push_back(std::move(sampler));
}

bool CompositeSurfaceSampler::Sample(const SurfaceQuery& query, SurfaceSample& out) const {
    for (const auto& sampler : samplers_) {
        if (sampler && sampler->Sample(query, out)) return true;
    }
    out = {};
    return false;
}

uint64_t CompositeSurfaceSampler::Revision() const {
    uint64_t hash = 14695981039346656037ULL;
    for (const auto& sampler : samplers_) {
        const uint64_t revision = sampler ? sampler->Revision() : 0;
        for (int byte = 0; byte < 8; ++byte) {
            hash ^= (revision >> (byte * 8)) & 0xffu;
            hash *= 1099511628211ULL;
        }
    }
    return hash;
}

void CompositeSurfaceSampler::LayerNames(std::vector<std::string>& out) const {
    std::set<std::string> unique(out.begin(), out.end());
    for (const auto& sampler : samplers_) {
        if (!sampler) continue;
        std::vector<std::string> names;
        sampler->LayerNames(names);
        for (auto& name : names) {
            if (unique.insert(name).second) out.push_back(std::move(name));
        }
    }
}

bool CompositeSurfaceSampler::HasLayer(std::string_view name) const {
    for (const auto& sampler : samplers_) {
        if (sampler && sampler->HasLayer(name)) return true;
    }
    return false;
}

bool Scene::SampleSurface(const SurfaceQuery& query, SurfaceSample& out) const {
    for (auto* entity : entities) {
        if (!entity) continue;
        const auto* terrain = entity->GetComponent<TerrainComponent>();
        if (!terrain) continue;
        const auto transform = SurfaceTransform::FromEntity(entity->origin, entity->angles, entity->scale);
        if (SampleHeightfieldSurface(terrain->Data(), transform, terrain->SurfaceRevision(), query, out))
            return true;
    }
    for (auto* entity : entities) {
        if (!entity) continue;
        const auto* planet = entity->GetComponent<Voxel::VoxelPlanetComponent>();
        if (!planet) continue;
        const auto frame = PlanetReferenceFrame::FromEntity(*entity);
        if (SamplePlanetSurface(planet->settings, frame, query, out,
                PlanetSurfaceRevision(planet->settings, frame)))
            return true;
    }
    out = {};
    return false;
}

std::vector<std::string> Scene::SurfaceLayerNames() const {
    std::vector<std::string> names;
    for (auto* entity : entities) {
        if (!entity) continue;
        const auto* terrain = entity->GetComponent<TerrainComponent>();
        if (!terrain || !HeightfieldGrid::ValidLayout(terrain->Data())) continue;
        HeightfieldSurfaceLayerNames(names);
        break;
    }
    bool hasPlanet = false;
    for (auto* entity : entities) {
        if (entity && entity->GetComponent<Voxel::VoxelPlanetComponent>()) {
            hasPlanet = true;
            break;
        }
    }
    if (hasPlanet && std::find(names.begin(), names.end(), std::string(SurfacePlanetLayerName)) == names.end())
        names.emplace_back(SurfacePlanetLayerName);
    return names;
}

bool Scene::HasSurfaceLayer(std::string_view name) const {
    const auto names = SurfaceLayerNames();
    return std::find(names.begin(), names.end(), name) != names.end();
}

uint64_t Scene::SurfaceRevision() const {
    uint64_t hash = 14695981039346656037ULL;
    for (auto* entity : entities) {
        if (!entity) continue;
        const auto* terrain = entity->GetComponent<TerrainComponent>();
        if (!terrain) continue;
        const uint64_t revision = terrain->SurfaceRevision();
        for (int byte = 0; byte < 8; ++byte) {
            hash ^= (revision >> (byte * 8)) & 0xffu;
            hash *= 1099511628211ULL;
        }
    }
    for (auto* entity : entities) {
        if (!entity) continue;
        const auto* planet = entity->GetComponent<Voxel::VoxelPlanetComponent>();
        if (!planet) continue;
        const uint64_t revision = PlanetSurfaceRevision(
            planet->settings, PlanetReferenceFrame::FromEntity(*entity));
        for (int byte = 0; byte < 8; ++byte) {
            hash ^= (revision >> (byte * 8)) & 0xffu;
            hash *= 1099511628211ULL;
        }
    }
    return hash;
}

} // namespace Crescendo

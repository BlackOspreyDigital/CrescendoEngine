#include <crescendo/GroveVegetation.hpp>
#include <crescendo/VirtualFileSystem.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <unordered_set>
#include <utility>
#include <glm/gtc/constants.hpp>
#include <glm/trigonometric.hpp>

namespace Crescendo::Grove {

glm::dmat3 PlacementOrientationBasis(const Placement& placement) {
    glm::dvec3 up(placement.up);
    const double upLength = glm::length(up);
    if (!std::isfinite(upLength) || upLength <= 1e-6) up = glm::dvec3(0.0, 0.0, 1.0);
    else up /= upLength;
    const glm::dvec3 reference = std::abs(up.x) < 0.9 ? glm::dvec3(1.0, 0.0, 0.0)
        : glm::dvec3(0.0, 1.0, 0.0);
    glm::dvec3 right = reference - up * glm::dot(reference, up);
    const double rightLength = glm::length(right);
    if (!std::isfinite(rightLength) || rightLength <= 1e-12) right = glm::dvec3(1.0, 0.0, 0.0);
    else right /= rightLength;
    double yaw = glm::radians(static_cast<double>(placement.yawDegrees));
    if (!std::isfinite(yaw)) yaw = 0.0;
    const double c = std::cos(yaw);
    const double s = std::sin(yaw);
    const glm::dvec3 rotatedRight = right * c + glm::cross(up, right) * s;
    const glm::dvec3 forward = glm::cross(up, rotatedRight);
    return glm::dmat3(rotatedRight, forward, up);
}

glm::dmat4 PlacementModelMatrix(const Placement& placement, glm::dvec3 cameraWorldPosition) {
    return glm::translate(glm::dmat4(1.0), placement.position - cameraWorldPosition) *
        glm::dmat4(PlacementOrientationBasis(placement)) *
        glm::scale(glm::dmat4(1.0), glm::dvec3(placement.scale));
}
namespace {

bool Finite(const glm::dvec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool Finite(const glm::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool Finite(const glm::vec4& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
}

bool ValidPreparedBounds(const Bounds& bounds) {
    return Finite(bounds.min) && Finite(bounds.max) &&
        bounds.min.x <= bounds.max.x && bounds.min.y <= bounds.max.y && bounds.min.z <= bounds.max.z;
}

bool ValidateId(std::string_view id, bool socket = false) {
    if (id.empty() || id.size() > MaxPlacementIdLength) return false;
    for (char ch : id) {
        const bool alpha = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
        const bool digit = ch >= '0' && ch <= '9';
        if (!(alpha || digit || ch == '_' || ch == '-' || (socket && ch == '.'))) return false;
    }
    return !socket || id.rfind("socket_", 0) == 0;
}

bool ValidatePrepared(const PreparedSpecies& prepared, std::string& error) {
    if (prepared.id.empty() || prepared.generatorVersion == 0) {
        error = "prepared species has no ID or generator version";
        return false;
    }
    if (!std::isfinite(prepared.windStiffness) || prepared.windStiffness < 0.25f || prepared.windStiffness > 2.0f) {
        error = "prepared species wind stiffness is outside [0.25, 2.0]";
        return false;
    }
    if (prepared.variants.empty() || prepared.variants.size() > MaxTreeVariants) {
        error = "prepared species variant count is outside 1–" + std::to_string(MaxTreeVariants);
        return false;
    }
    if (prepared.sources.empty()) {
        error = "prepared species has no source material references";
        return false;
    }
    for (std::size_t v = 0; v < prepared.variants.size(); ++v) {
        const auto& variant = prepared.variants[v];
        if (variant.lods.empty() || variant.lods.size() > MaxTreeLods) {
            error = "variant " + std::to_string(v) + " has an invalid LOD count";
            return false;
        }
        for (std::size_t l = 0; l < variant.lods.size(); ++l) {
            const auto& lod = variant.lods[l];
            if (!ValidPreparedBounds(lod.bounds)) {
                error = "variant " + std::to_string(v) + " LOD " + std::to_string(l) + " has invalid bounds";
                return false;
            }
            for (const auto& mesh : lod.meshes) {
                if (mesh.materialSource >= prepared.sources.size() || mesh.vertices.empty() || mesh.indices.empty()) {
                    error = "variant " + std::to_string(v) + " LOD " + std::to_string(l) + " has an invalid prepared mesh";
                    return false;
                }
            }
        }
    }
    for (const auto& source : prepared.sources) {
        if (source.modelPath.empty() || source.mesh < 0 || source.primitive < 0) {
            error = "prepared species has an invalid source mesh reference";
            return false;
        }
    }
    return true;
}

double DistanceToAabb(const glm::dvec3& point, const WorldBounds& bounds) {
    const glm::dvec3 outside = glm::max(glm::max(bounds.min - point, point - bounds.max), glm::dvec3(0.0));
    return glm::length(outside);
}

void HashBytes(uint64_t& hash, const void* data, std::size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }
}

void HashString(uint64_t& hash, std::string_view text) {
    const uint64_t size = text.size();
    HashBytes(hash, &size, sizeof(size));
    HashBytes(hash, text.data(), text.size());
}

template<class T>
void HashValue(uint64_t& hash, const T& value) {
    HashBytes(hash, &value, sizeof(value));
}

void HashMatrix(uint64_t& hash, const glm::dmat4& matrix) {
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            const double value = matrix[column][row];
            HashValue(hash, value);
        }
    }
}

void HashPrepared(uint64_t& hash, const PreparedSpecies& prepared) {
    HashValue(hash, prepared.generatorVersion);
    HashString(hash, prepared.id);
    HashValue(hash, prepared.windStiffness);
    HashValue(hash, prepared.castShadows);
    const bool hasCollision = prepared.collision.has_value();
    HashValue(hash, hasCollision);
    if (hasCollision) {
        HashValue(hash, prepared.collision->radius);
        HashValue(hash, prepared.collision->height);
    }
    HashValue(hash, static_cast<uint64_t>(prepared.parts.size()));
    for (const auto& part : prepared.parts) {
        HashString(hash, part.id);
        HashValue(hash, static_cast<uint64_t>(part.sockets.size()));
        for (const auto& socket : part.sockets) {
            HashString(hash, socket.name);
            HashMatrix(hash, socket.socketToPart);
        }
    }
    HashValue(hash, static_cast<uint64_t>(prepared.sources.size()));
    for (const auto& source : prepared.sources) {
        HashString(hash, source.modelPath);
        HashValue(hash, source.mesh);
        HashValue(hash, source.primitive);
    }
    HashValue(hash, static_cast<uint64_t>(prepared.variants.size()));
    for (const auto& variant : prepared.variants) {
        HashValue(hash, static_cast<uint64_t>(variant.placements.size()));
        for (const auto& placement : variant.placements) {
            HashValue(hash, placement.part);
            HashValue(hash, placement.parent);
            HashMatrix(hash, placement.partToTree);
        }
        HashValue(hash, static_cast<uint64_t>(variant.lods.size()));
        for (const auto& lod : variant.lods) {
            HashValue(hash, lod.bounds.min);
            HashValue(hash, lod.bounds.max);
            HashValue(hash, static_cast<uint64_t>(lod.meshes.size()));
            HashValue(hash, lod.maxWindWeight);
            for (const auto& mesh : lod.meshes) {
                HashValue(hash, mesh.materialSource);
                HashValue(hash, mesh.materialColor);
                HashValue(hash, static_cast<uint64_t>(mesh.vertices.size()));
                for (const auto& vertex : mesh.vertices) {
                    HashValue(hash, vertex.position);
                    HashValue(hash, vertex.normal);
                    HashValue(hash, vertex.color);
                    HashValue(hash, vertex.tangent);
                    HashValue(hash, vertex.uv0);
                    HashValue(hash, vertex.uv1);
                    HashValue(hash, vertex.windWeight);
                }
                HashValue(hash, static_cast<uint64_t>(mesh.indices.size()));
                if (!mesh.indices.empty()) HashBytes(hash, mesh.indices.data(), mesh.indices.size() * sizeof(uint32_t));
            }
            HashValue(hash, static_cast<uint64_t>(lod.preview.size()));
            for (const auto& draw : lod.preview) {
                HashValue(hash, draw.source);
                HashMatrix(hash, draw.meshToTree);
            }
        }
    }
}

} // namespace

uint64_t HashPreparedSpecies(const PreparedSpecies& prepared) {
    uint64_t hash = 14695981039346656037ULL;
    HashPrepared(hash, prepared);
    return hash;
}

bool ValidateWindSettings(const WindSettings& wind, std::string* error) {
    const auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return false;
    };
    if (!std::isfinite(wind.direction.x) || !std::isfinite(wind.direction.y) ||
        glm::length(wind.direction) < 1e-5f)
        return fail("wind direction must be a nonzero finite XY vector");
    if (!std::isfinite(wind.strength) || !std::isfinite(wind.gustStrength) ||
        std::abs(wind.strength) > 1.2f || std::abs(wind.gustStrength) > 1.2f ||
        std::abs(wind.strength) + std::abs(wind.gustStrength) > 1.4f)
        return fail("wind bend angles must be finite and total at most 1.4 radians");
    if (!std::isfinite(wind.frequency) || wind.frequency < 0.0f || wind.frequency > 100.0f ||
        !std::isfinite(wind.flutterFrequency) || wind.flutterFrequency < 0.0f || wind.flutterFrequency > 100.0f)
        return fail("wind frequencies must be finite and between 0 and 100 Hz");
    if (!std::isfinite(wind.flutterAmplitude) || wind.flutterAmplitude < 0.0f || wind.flutterAmplitude > 10.0f)
        return fail("wind flutter amplitude must be finite and between 0 and 10 meters");
    return true;
}

Frustum Frustum::FromViewProjection(const glm::dmat4& worldViewProjection) {
    const auto row = [&](int r) {
        return glm::dvec4(worldViewProjection[0][r], worldViewProjection[1][r],
                          worldViewProjection[2][r], worldViewProjection[3][r]);
    };
    const glm::dvec4 row0 = row(0);
    const glm::dvec4 row1 = row(1);
    const glm::dvec4 row2 = row(2);
    const glm::dvec4 row3 = row(3);
    Frustum result;
    // Native clip volume: -w <= x/y <= w, 0 <= z <= w.
    result.planes = {row3 + row0, row3 - row0, row3 + row1, row3 - row1, row2, row3 - row2};
    for (auto& plane : result.planes) {
        const double length = glm::length(glm::dvec3(plane));
        if (length > 1e-12) plane /= length;
        else plane = glm::dvec4(0.0);
    }
    return result;
}

bool Frustum::ContainsPoint(const glm::dvec3& point) const {
    for (const auto& plane : planes) {
        if (glm::dot(glm::dvec3(plane), point) + plane.w < 0.0) return false;
    }
    return true;
}

bool Frustum::IntersectsAabb(const glm::dvec3& min, const glm::dvec3& max) const {
    for (const auto& plane : planes) {
        const glm::dvec3 normal(plane);
        const glm::dvec3 furthest{
            normal.x >= 0.0 ? max.x : min.x,
            normal.y >= 0.0 ? max.y : min.y,
            normal.z >= 0.0 ? max.z : min.z};
        if (glm::dot(normal, furthest) + plane.w < 0.0) return false;
    }
    return true;
}

bool Vegetation::LoadSpecies(std::string_view projectPath, std::string* error) {
    std::string localError;
    const auto canonical = VirtualFileSystem::Get().CanonicalProjectReference(projectPath, &localError);
    if (canonical.empty()) {
        if (error) *error = localError.empty() ? "invalid species project reference" : localError;
        return false;
    }
    const auto loaded = TreeAsset::Load(canonical);
    if (!loaded) {
        if (error) *error = loaded.error;
        return false;
    }
    const auto prepared = Prepare(*loaded.asset);
    if (!prepared) {
        if (error) *error = prepared.error;
        return false;
    }
    if (!AddSpecies(canonical, std::move(*prepared.species), error)) return false;
    std::string sidecar = canonical;
    if (sidecar.size() > 5 && sidecar.compare(sidecar.size() - 5, 5, ".tree") == 0)
        sidecar.resize(sidecar.size() - 5);
    sidecar += ".impostor.json";
    if (VirtualFileSystem::Get().Exists(sidecar) && !SetSpeciesImpostor(canonical, sidecar, error))
        return false;
    return true;
}

bool Vegetation::SetSpeciesImpostor(std::string_view speciesPath, std::string_view metadataPath,
                                    std::string* error) {
    const auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return false;
    };
    auto& vfs = VirtualFileSystem::Get();
    std::string localError;
    const auto canonicalMeta = vfs.CanonicalProjectReference(metadataPath, &localError);
    if (canonicalMeta.empty()) return fail(localError.empty() ? "invalid impostor metadata path" : localError);
    const auto bytes = vfs.ReadFile(canonicalMeta);
    if (bytes.empty()) return fail("could not read impostor metadata: " + canonicalMeta);
    const auto parsed = ParseImpostorMetadata(std::string_view(bytes.data(), bytes.size()));
    if (!parsed) return fail(parsed.error);
    ImpostorMetadata metadata = *parsed.metadata;
    std::string atlasReference = metadata.atlasPath;
    if (atlasReference.rfind("project://", 0) != 0) {
        const auto slash = canonicalMeta.find_last_of('/');
        const std::string directory = slash == std::string::npos ? std::string{} : canonicalMeta.substr(0, slash + 1);
        atlasReference = directory + atlasReference;
    }
    const auto atlasPath = vfs.CanonicalProjectReference(atlasReference, &localError);
    if (atlasPath.empty()) return fail(localError.empty() ? "invalid impostor atlas path" : localError);
    if (!vfs.Exists(atlasPath)) return fail("impostor atlas does not exist: " + atlasPath);
    metadata.atlasPath = atlasPath;
    for (auto& species : species_) {
        if (species.path != speciesPath) continue;
        species.impostor = std::move(metadata);
        species.impostorMetadataPath = canonicalMeta;
        cellsValid_ = false;
        ++revision_;
        return true;
    }
    return fail("impostor species is not loaded");
}

bool Vegetation::AddSpecies(std::string path, PreparedSpecies prepared, std::string* error) {
    if (path.empty() || path.size() > 512) {
        if (error) *error = "species path is empty or too long";
        return false;
    }
    std::string localError;
    if (!ValidatePrepared(prepared, localError)) {
        if (error) *error = localError;
        return false;
    }
    for (auto& variant : prepared.variants) {
        for (auto& lod : variant.lods) {
            float maxWindWeight = lod.maxWindWeight;
            for (const auto& mesh : lod.meshes) {
                for (const auto& vertex : mesh.vertices) {
                    maxWindWeight = std::max(maxWindWeight, vertex.windWeight);
                }
            }
            lod.maxWindWeight = maxWindWeight;
        }
    }
    const uint64_t hash = HashPreparedSpecies(prepared);
    for (auto& entry : species_) {
        if (entry.path != path) continue;
        if (entry.contentHash == hash) return true;
        entry.prepared = std::move(prepared);
        entry.contentHash = hash;
        for (auto& [id, layer] : scatterLayers_) {
            layer.initialized = false;
            layer.cells.clear();
        }
        cellsValid_ = false;
        ++revision_;
        return true;
    }
    species_.push_back({std::move(path), std::move(prepared), hash});
    cellsValid_ = false;
    ++revision_;
    return true;
}

bool Vegetation::ValidateManualPlacementBase(const Placement& placement, std::string* error) const {
    if (!placement.owner.empty()) {
        if (error) *error = "manual placement owner must be empty";
        return false;
    }
    if (!ValidateId(placement.id)) {
        if (error) *error = "placement id is invalid";
        return false;
    }
    const Species* species = FindSpecies(placement.species);
    if (!species) {
        if (error) *error = "placement '" + placement.id + "' references unknown species '" + placement.species + "'";
        return false;
    }
    if (placement.variant >= species->prepared.variants.size()) {
        if (error) *error = "placement '" + placement.id + "' variant is out of range";
        return false;
    }
    const glm::dvec3 up(placement.up);
    if (!Finite(placement.position) || !std::isfinite(placement.yawDegrees) ||
        !std::isfinite(placement.scale) || placement.scale <= 0.0f || !Finite(placement.tint) ||
        !std::isfinite(placement.windPhase) || !std::isfinite(up.x) ||
        !std::isfinite(up.y) || !std::isfinite(up.z) ||
        glm::length(up) <= 1e-6) {
        if (error) *error = "placement '" + placement.id + "' has invalid transform or tint";
        return false;
    }
    return true;
}

bool Vegetation::ValidateManualPlacement(const Placement& placement, std::string_view ignoreId,
                                         std::string* error) const {
    if (!ValidateManualPlacementBase(placement, error)) return false;
    if (ignoreId.empty() && placements_.size() >= MaxGrovePlacements) {
        if (error) *error = "placement count exceeds the Grove limit";
        return false;
    }
    for (const auto& existing : placements_) {
        if (existing.id == placement.id && existing.id != ignoreId) {
            if (error) *error = "duplicate placement id '" + placement.id + "'";
            return false;
        }
    }
    return true;
}

bool Vegetation::AddPlacement(Placement placement, std::string* error) {
    if (!ValidateManualPlacement(placement, {}, error)) return false;
    const glm::dvec2 point(placement.position.x, placement.position.y);
    placements_.push_back(std::move(placement));
    cellsValid_ = false;
    placementBounds_.clear();
    MarkScatterDirtyNear(point, 0.0);
    ++revision_;
    return true;
}

bool Vegetation::AddPlacements(std::vector<Placement> batch, std::string* error) {
    if (batch.empty()) return true;
    if (placements_.size() >= MaxGrovePlacements ||
        batch.size() > MaxGrovePlacements - placements_.size()) {
        if (error) *error = "placement count exceeds the Grove limit";
        return false;
    }
    std::unordered_set<std::string> ids;
    ids.reserve(placements_.size() + batch.size());
    for (const auto& existing : placements_) ids.insert(existing.id);
    for (const auto& placement : batch) {
        if (!ValidateManualPlacementBase(placement, error)) return false;
        if (!ids.insert(placement.id).second) {
            if (error) *error = "duplicate placement id '" + placement.id + "'";
            return false;
        }
    }
    placements_.reserve(placements_.size() + batch.size());
    for (auto& placement : batch) {
        const glm::dvec2 point(placement.position.x, placement.position.y);
        placements_.push_back(std::move(placement));
        MarkScatterDirtyNear(point, 0.0);
    }
    cellsValid_ = false;
    placementBounds_.clear();
    ++revision_;
    return true;
}

bool Vegetation::ReplaceProviderPlacements(std::string_view providerId,
                                           std::vector<Placement> placements,
                                           std::string* error) {
    if (providerId.empty() || providerId.size() > 64) {
        if (error) *error = "provider placement id must be 1-64 characters";
        return false;
    }
    const std::string provider(providerId);
    std::unordered_set<std::string> oldIds;
    if (const auto found = providerPlacements_.find(provider); found != providerPlacements_.end()) {
        for (const Placement& placement : found->second) oldIds.insert(placement.id);
    }
    std::unordered_set<std::string> ids;
    ids.reserve(placements_.size() + placements.size());
    for (const Placement& existing : placements_) {
        if (oldIds.find(existing.id) == oldIds.end()) ids.insert(existing.id);
    }
    std::vector<Placement> validated;
    validated.reserve(placements.size());
    for (Placement& placement : placements) {
        if (placement.owner.empty()) {
            if (error) *error = "provider placement '" + placement.id + "' must have a non-empty owner";
            return false;
        }
        Placement check = placement;
        check.owner.clear();
        if (!ValidateManualPlacementBase(check, error)) return false;
        if (!ids.insert(placement.id).second) {
            if (error) *error = "duplicate placement id '" + placement.id + "'";
            return false;
        }
        validated.push_back(std::move(placement));
    }
    std::size_t removedCount = 0;
    for (const Placement& existing : placements_)
        if (oldIds.find(existing.id) != oldIds.end()) ++removedCount;
    const std::size_t keptCount = placements_.size() - removedCount;
    if (keptCount > MaxGrovePlacements || validated.size() > MaxGrovePlacements - keptCount) {
        if (error) *error = "placement count exceeds the Grove limit";
        return false;
    }
    const bool hasProviderPlacements = !validated.empty();
    if (!hasProviderPlacements) providerPlacements_.erase(provider);
    else providerPlacements_[provider] = validated;
    std::vector<Placement> next;
    next.reserve(keptCount + validated.size());
    for (Placement& existing : placements_) {
        if (oldIds.find(existing.id) == oldIds.end()) next.push_back(std::move(existing));
    }
    for (Placement& placement : validated) next.push_back(std::move(placement));
    placements_ = std::move(next);
    cellsValid_ = false;
    placementBounds_.clear();
    ++revision_;
    return true;
}

bool Vegetation::RemoveProviderPlacements(std::string_view providerId, std::string* error) {
    return ReplaceProviderPlacements(providerId, {}, error);
}

std::size_t Vegetation::ProviderPlacementCount(std::string_view providerId) const {
    const auto found = providerPlacements_.find(std::string(providerId));
    return found == providerPlacements_.end() ? 0 : found->second.size();
}

bool Vegetation::RemovePlacement(std::string_view id, std::string* error) {
    const auto found = std::find_if(placements_.begin(), placements_.end(),
        [&](const Placement& placement) { return placement.id == id; });
    if (found == placements_.end()) {
        if (error) *error = "placement '" + std::string(id) + "' does not exist";
        return false;
    }
    const glm::dvec2 point(found->position.x, found->position.y);
    placements_.erase(found);
    cellsValid_ = false;
    placementBounds_.clear();
    MarkScatterDirtyNear(point, 0.0);
    ++revision_;
    return true;
}

bool Vegetation::UpdatePlacement(Placement placement, std::string* error) {
    if (!ValidateManualPlacement(placement, placement.id, error)) return false;
    const auto found = std::find_if(placements_.begin(), placements_.end(),
        [&](const Placement& existing) { return existing.id == placement.id; });
    if (found == placements_.end()) {
        if (error) *error = "placement '" + placement.id + "' does not exist";
        return false;
    }
    const glm::dvec2 oldPoint(found->position.x, found->position.y);
    const glm::dvec2 newPoint(placement.position.x, placement.position.y);
    *found = std::move(placement);
    cellsValid_ = false;
    placementBounds_.clear();
    MarkScatterDirtyNear(oldPoint, 0.0);
    MarkScatterDirtyNear(newPoint, 0.0);
    ++revision_;
    return true;
}

const Placement* Vegetation::FindPlacement(std::string_view id) const {
    const auto found = std::find_if(placements_.begin(), placements_.end(),
        [&](const Placement& placement) { return placement.id == id; });
    return found == placements_.end() ? nullptr : &*found;
}

void Vegetation::Clear() {
    StopAsyncStreaming();
    species_.clear();
    placements_.clear();
    cells_.clear();
    placementBounds_.clear();
    scatterRecipes_.clear();
    scatterLayers_.clear();
    providerPlacements_.clear();
    lastScatterStats_ = {};
    lastStreamingStats_ = {};
    streamingCameraValid_ = false;
    streamingVelocity_ = glm::dvec3(0.0);
    streamingApplied_ = false;
    appliedStreamingSettings_ = {};
    streamingSerial_ = 0;
    placementBoundsWind_ = settings.wind;
    cellsValid_ = false;
    ++revision_;
}

const Vegetation::Species* Vegetation::FindSpecies(std::string_view path) const {
    for (const auto& entry : species_) {
        if (entry.path == path) return &entry;
    }
    return nullptr;
}

std::size_t Vegetation::FindSpeciesIndex(std::string_view path) const {
    for (std::size_t i = 0; i < species_.size(); ++i) {
        if (species_[i].path == path) return i;
    }
    return static_cast<std::size_t>(-1);
}

bool Vegetation::ComputePlacementBounds(std::string* error) const {
    auto* self = const_cast<Vegetation*>(this);
    self->placementBounds_.assign(placements_.size(), {});
    const bool windActive = settings.wind.enabled;
    const double windAngle = windActive
        ? std::min(1.6, std::abs(static_cast<double>(settings.wind.strength)) +
                        std::abs(static_cast<double>(settings.wind.gustStrength)))
        : 0.0;
    const double windFlutter = windActive
        ? std::max(0.0, static_cast<double>(settings.wind.flutterAmplitude)) : 0.0;
    for (std::size_t i = 0; i < placements_.size(); ++i) {
        const auto& placement = placements_[i];
        const Species* species = FindSpecies(placement.species);
        if (!species || placement.variant >= species->prepared.variants.size()) {
            if (error) *error = "placement '" + placement.id + "' references a missing species or variant";
            return false;
        }
        const auto& variant = species->prepared.variants[placement.variant];
        const double windStiffness = std::max(0.25, static_cast<double>(species->prepared.windStiffness));
        const glm::dmat3 basis = PlacementOrientationBasis(placement);
        const double scale = placement.scale;
        glm::dvec3 minimum(std::numeric_limits<double>::infinity());
        glm::dvec3 maximum(-std::numeric_limits<double>::infinity());
        double windMargin = 0.0;
        for (const auto& lod : variant.lods) {
            if (!ValidPreparedBounds(lod.bounds)) {
                if (error) *error = "placement '" + placement.id + "' has invalid prepared bounds";
                return false;
            }
            const glm::dvec3 lo(lod.bounds.min);
            const glm::dvec3 hi(lod.bounds.max);
            double localRadius = 0.0;
            for (int corner = 0; corner < 8; ++corner) {
                const glm::dvec3 p{
                    (corner & 1) ? hi.x : lo.x,
                    (corner & 2) ? hi.y : lo.y,
                    (corner & 4) ? hi.z : lo.z};
                localRadius = std::max(localRadius, glm::length(p));
                const glm::dvec3 rotated = basis * (p * scale);
                const glm::dvec3 world = rotated + placement.position;
                minimum = glm::min(minimum, world);
                maximum = glm::max(maximum, world);
            }
            const double windWeight = std::clamp(static_cast<double>(lod.maxWindWeight), 0.0, 1.0);
            if (windWeight > 0.0 && (windAngle > 0.0 || windFlutter > 0.0)) {
                const double localMargin = (2.0 * localRadius * std::sin(windAngle * 0.5) + windFlutter) *
                    windWeight / windStiffness;
                windMargin = std::max(windMargin, localMargin * scale);
            }
        }
        if (!(std::isfinite(minimum.x) && std::isfinite(minimum.y) && std::isfinite(minimum.z) &&
              std::isfinite(maximum.x) && std::isfinite(maximum.y) && std::isfinite(maximum.z))) {
            if (error) *error = "placement '" + placement.id + "' has non-finite world bounds";
            return false;
        }
        if (windMargin > 0.0) {
            minimum -= glm::dvec3(windMargin);
            maximum += glm::dvec3(windMargin);
        }
        self->placementBounds_[i] = {minimum, maximum};
    }
    self->placementBoundsWind_ = settings.wind;
    return true;
}

bool Vegetation::RebuildCellsInternal(std::string* error) {
    if (!std::isfinite(settings.cellSize) || settings.cellSize <= 0.0 || settings.cellSize > 1'000'000.0) {
        if (error) *error = "vegetation cell size must be finite and positive";
        cellsValid_ = false;
        return false;
    }
    if (!ComputePlacementBounds(error)) {
        cellsValid_ = false;
        return false;
    }
    cells_.clear();
    std::map<std::pair<int32_t, int32_t>, std::size_t> cellIndices;
    for (std::size_t i = 0; i < placements_.size(); ++i) {
        const auto& placement = placements_[i];
        const double x = std::floor(placement.position.x / settings.cellSize);
        const double y = std::floor(placement.position.y / settings.cellSize);
        if (x < std::numeric_limits<int32_t>::min() || x > std::numeric_limits<int32_t>::max() ||
            y < std::numeric_limits<int32_t>::min() || y > std::numeric_limits<int32_t>::max()) {
            if (error) *error = "placement '" + placement.id + "' is outside the spatial cell range";
            cellsValid_ = false;
            return false;
        }
        const auto key = std::make_pair(static_cast<int32_t>(x), static_cast<int32_t>(y));
        auto [it, inserted] = cellIndices.emplace(key, cells_.size());
        if (inserted) {
            if (cells_.size() >= MaxGroveCells) {
                if (error) *error = "vegetation spatial cell count exceeds the Grove limit";
                cells_.clear();
                cellsValid_ = false;
                return false;
            }
            const auto& bounds = placementBounds_[i];
            cells_.push_back({key.first, key.second, bounds.min, bounds.max, {}});
        } else {
            auto& cell = cells_[it->second];
            cell.min = glm::min(cell.min, placementBounds_[i].min);
            cell.max = glm::max(cell.max, placementBounds_[i].max);
        }
        cells_[it->second].placements.push_back(static_cast<uint32_t>(i));
    }
    cellsValid_ = true;
    return true;
}

bool Vegetation::RebuildCells(std::string* error) {
    if (!RebuildCellsInternal(error)) return false;
    ++revision_;
    return true;
}

bool Vegetation::SetWindSettings(WindSettings wind, std::string* error) {
    if (!ValidateWindSettings(wind, error)) return false;
    if (settings.wind == wind) return true;
    settings.wind = wind;
    cellsValid_ = false;
    placementBounds_.clear();
    if (!placements_.empty() && !RebuildCellsInternal(error)) return false;
    return true;
}

Selection Vegetation::Select(const SelectionView& view, CullState* state) const {
    return Select(view, settings.cull, state);
}

bool Vegetation::PrepareSelectionData(std::string* error) const {
    if (!settings.enabled || placements_.empty()) return true;
    if (!cellsValid_ || placementBoundsWind_ != settings.wind) {
        auto* self = const_cast<Vegetation*>(this);
        if (!self->RebuildCellsInternal(error)) return false;
    }
    if (placementBounds_.size() != placements_.size()) {
        if (!ComputePlacementBounds(error)) return false;
    }
    return true;
}

Selection Vegetation::Select(const SelectionView& view, const CullSettings& config, CullState* state) const {
    return SelectResolved(view, config, state, nullptr);
}

Selection Vegetation::Select(const SelectionView& view, const CullSettings& config, CullState* state,
                             const std::vector<PlacementRenderOverride>& overrides) const {
    return SelectResolved(view, config, state, &overrides);
}

Selection Vegetation::SelectResolved(const SelectionView& view, const CullSettings& config, CullState* state,
                                     const std::vector<PlacementRenderOverride>* overrides) const {
    Selection result;
    result.stats.placements = static_cast<uint32_t>(placements_.size());
    if (!settings.enabled) return result;
    const bool useOverrides = overrides != nullptr;
    if (useOverrides && overrides->size() != placements_.size()) return result;
    result.stats.cellsTotal = static_cast<uint32_t>(cells_.size());
    if ((!cellsValid_ || placementBoundsWind_ != settings.wind) && !placements_.empty()) {
        auto* self = const_cast<Vegetation*>(this);
        if (!self->RebuildCellsInternal(nullptr)) return result;
        result.stats.cellsTotal = static_cast<uint32_t>(cells_.size());
    }
    if (!placements_.empty() && placementBounds_.size() != placements_.size()) {
        if (!ComputePlacementBounds(nullptr)) return result;
    }
    if (placements_.empty()) return result;

    if (placementSpeciesCache_.size() != placements_.size() ||
        placementSpeciesCacheRevision_ != revision_ ||
        placementSpeciesCacheSpeciesCount_ != species_.size()) {
        placementSpeciesCache_.assign(placements_.size(), std::numeric_limits<uint32_t>::max());
        for (std::size_t i = 0; i < placements_.size(); ++i) {
            const Species* found = FindSpecies(placements_[i].species);
            if (found) placementSpeciesCache_[i] = static_cast<uint32_t>(found - species_.data());
        }
        placementSpeciesCacheRevision_ = revision_;
        placementSpeciesCacheSpeciesCount_ = species_.size();
    }

    if (state && (state->revision != revision_ || state->lastLod.size() != placements_.size() ||
                  state->lastImpostor.size() != placements_.size())) {
        state->revision = revision_;
        state->lastLod.assign(placements_.size(), -1);
        state->lastImpostor.assign(placements_.size(), -1);
    }

    const double maxDistance = std::max(0.0, config.maxDistance);
    const double shadowDistance = config.castShadows ? std::max(0.0, config.shadowDistance) : -1.0;
    const double hysteresis = std::max(0.0, config.hysteresisMeters);
    const double crossfade = std::max(0.0, config.crossfadeMeters);
    const uint32_t visibleLimit = std::min<uint32_t>(config.maxVisibleInstances, MaxGroveInstances);
    const uint32_t shadowLimit = std::min<uint32_t>(config.maxShadowInstances, MaxGroveInstances);
    const uint32_t visibleRegionLimit = config.maxVisibleInstancesPerRegion;
    const uint32_t shadowRegionLimit = config.maxShadowInstancesPerRegion;
    {
        std::map<uint64_t, bool> regions;
        for (const auto& placement : placements_) {
            if (placement.regionId != 0) regions.emplace(placement.regionId, true);
        }
        result.stats.regions = static_cast<uint32_t>(regions.size());
    }

    struct Candidate {
        InstanceRef ref;
        double distance = 0.0;
    };
    std::vector<Candidate> visible;
    std::vector<Candidate> shadow;
    visible.reserve(std::min<uint32_t>(placements_.size(), visibleLimit));
    shadow.reserve(std::min<std::size_t>(placements_.size(), 1024));

    const auto threshold = [&](std::size_t boundary) {
        if (config.lodDistances.empty()) return 0.0;
        return boundary < config.lodDistances.size() ? config.lodDistances[boundary] : config.lodDistances.back();
    };

    // Renderer-resolved roots can move away from canonical spatial cells. Restore
    // correctness with a single broad-phase cell; the per-placement tests below
    // still perform exact frustum/distance/LOD selection using resolved bounds.
    std::vector<Cell> overrideCells;
    if (useOverrides) {
        Cell all;
        all.min = glm::dvec3(std::numeric_limits<double>::infinity());
        all.max = -all.min;
        for (uint32_t index = 0; index < placements_.size(); ++index) {
            if (!(*overrides)[index].drawable) continue;
            const WorldBounds& bounds = (*overrides)[index].bounds;
            all.min = glm::min(all.min, bounds.min);
            all.max = glm::max(all.max, bounds.max);
            all.placements.push_back(index);
        }
        if (!all.placements.empty()) overrideCells.push_back(std::move(all));
    }
    const auto& iterationCells = useOverrides ? overrideCells : cells_;

    for (const auto& cell : iterationCells) {
        const WorldBounds cellBounds{cell.min, cell.max};
        const double cellDistance = DistanceToAabb(view.cameraPosition, cellBounds);
        const bool cellInVisibleDistance = cellDistance <= maxDistance;
        const bool cellVisible = cellInVisibleDistance && view.frustum.IntersectsAabb(cell.min, cell.max);
        bool cellShadow = false;
        if (shadowDistance >= 0.0 && cellDistance <= shadowDistance) {
            if (view.shadowFrustumCount == 0) {
                cellShadow = true;
            } else {
                const uint32_t count = std::min<uint32_t>(view.shadowFrustumCount, MaxGroveShadowFrusta);
                for (uint32_t f = 0; f < count; ++f) {
                    if (view.shadowFrusta[f].IntersectsAabb(cell.min, cell.max)) {
                        cellShadow = true;
                        break;
                    }
                }
            }
        }
        if (!cellVisible && !cellShadow) {
            if (cellDistance > maxDistance && (shadowDistance < 0.0 || cellDistance > shadowDistance))
                ++result.stats.cellsCulledDistance;
            else
                ++result.stats.cellsCulledFrustum;
            continue;
        }
        ++result.stats.cellsTested;
        for (const uint32_t index : cell.placements) {
            if (index >= placements_.size()) continue;
            if (useOverrides && !(*overrides)[index].drawable) continue;
            ++result.stats.candidates;
            const auto& placement = placements_[index];
            const uint32_t speciesIndex = placementSpeciesCache_[index];
            if (speciesIndex >= species_.size()) continue;
            const Species* species = &species_[speciesIndex];
            if (placement.variant >= species->prepared.variants.size()) continue;
            const WorldBounds& bounds = useOverrides ? (*overrides)[index].bounds : placementBounds_[index];
            const glm::dvec3 position = useOverrides ? (*overrides)[index].position : placement.position;
            const double distance = glm::length(position - view.cameraPosition);

            bool inVisible = false;
            if (distance > maxDistance) {
                ++result.stats.culledDistance;
            } else if (!view.frustum.IntersectsAabb(bounds.min, bounds.max)) {
                ++result.stats.culledFrustum;
            } else {
                inVisible = true;
            }

            bool inShadow = false;
            if (config.castShadows && species->prepared.castShadows) {
                if (distance > shadowDistance) {
                    ++result.stats.culledShadow;
                } else if (view.shadowFrustumCount == 0) {
                    inShadow = true;
                } else {
                    const uint32_t count = std::min<uint32_t>(view.shadowFrustumCount, MaxGroveShadowFrusta);
                    for (uint32_t f = 0; f < count; ++f) {
                        if (view.shadowFrusta[f].IntersectsAabb(bounds.min, bounds.max)) {
                            inShadow = true;
                            break;
                        }
                    }
                    if (!inShadow) ++result.stats.culledShadow;
                }
            }

            if (!inVisible && !inShadow) continue;

            const uint32_t tiers = static_cast<uint32_t>(species->prepared.variants[placement.variant].lods.size());
            const double boundsHeight = std::max(0.1, static_cast<double>(bounds.max.z - bounds.min.z));
            const double referenceHeight = config.screenSpaceReferenceHeight > 0.01
                ? config.screenSpaceReferenceHeight : 5.0;
            const double lodDistance = config.screenSpaceLod
                ? distance * referenceHeight / boundsHeight : distance;
            uint32_t raw = 0;
            while (raw + 1 < tiers && lodDistance >= threshold(raw)) ++raw;

            uint32_t chosen = raw;
            if (state) {
                const int8_t previous = state->lastLod[index];
                if (previous >= 0 && static_cast<uint32_t>(previous) < tiers) {
                    chosen = static_cast<uint32_t>(previous);
                    while (chosen + 1 < tiers && lodDistance >= threshold(chosen) + hysteresis) ++chosen;
                    while (chosen > 0 && lodDistance < threshold(chosen - 1) - hysteresis) --chosen;
                }
                state->lastLod[index] = static_cast<int8_t>(chosen);
            }
            InstanceRef ref{index, speciesIndex, placement.variant, chosen};
            bool useImpostor = settings.impostorDistance > 0.0 &&
                lodDistance >= settings.impostorDistance && species->impostor.has_value();
            if (state && species->impostor.has_value()) {
                const int8_t previous = state->lastImpostor[index];
                const double boundary = settings.impostorDistance;
                const double impostorHysteresis = std::max(0.0, config.impostorHysteresisMeters);
                if (previous >= 0 && settings.impostorDistance > 0.0 && impostorHysteresis > 0.0) {
                    useImpostor = previous != 0 ? lodDistance >= boundary - impostorHysteresis
                                                : lodDistance >= boundary + impostorHysteresis;
                }
                state->lastImpostor[index] = useImpostor ? 1 : 0;
            }
            if (useImpostor) {
                ref.impostor = true;
                ref.lodBlend = 0.0f;
                ref.lodNext = ref.lod;
                inShadow = false; // Distant impostors use the shadowless shadow-tier policy.
            }
            if (crossfade > 0.0 && tiers >= 2 && !ref.impostor) {
               const double half = crossfade * 0.5;
               bool found = false;
               double bestDelta = half;
               uint32_t bestBoundary = 0;
               for (uint32_t tier = 0; tier + 1 < tiers; ++tier) {
                   const double delta = std::abs(lodDistance - threshold(tier));
                   if (delta < bestDelta) {
                       bestDelta = delta;
                       bestBoundary = tier;
                       found = true;
                   }
               }
               if (found) {
                   const double boundary = threshold(bestBoundary);
                   const double blend = (lodDistance - (boundary - half)) / crossfade;
                   if (blend > 0.0 && blend < 1.0) {
                       ref.lod = bestBoundary;
                       ref.lodNext = bestBoundary + 1;
                       ref.lodBlend = static_cast<float>(blend);
                   }
               }
           }
           if (inVisible) visible.push_back({ref, distance});
           if (inShadow) shadow.push_back({ref, distance});
        }
    }

    const auto byDistance = [](const Candidate& a, const Candidate& b) {
        if (a.distance != b.distance) return a.distance < b.distance;
        return a.ref.placement < b.ref.placement;
    };
    std::sort(visible.begin(), visible.end(), byDistance);
    std::sort(shadow.begin(), shadow.end(), byDistance);

    result.stats.visibleBeforeBudget = static_cast<uint32_t>(visible.size());
    result.stats.shadowBeforeBudget = static_cast<uint32_t>(shadow.size());
    const std::size_t visibleCount = std::min<std::size_t>(visible.size(), visibleLimit);
    const std::size_t shadowCount = std::min<std::size_t>(shadow.size(), shadowLimit);
    result.visible.reserve(visibleCount);
    result.shadow.reserve(shadowCount);
    std::map<uint64_t, uint32_t> visibleRegionCounts;
    std::map<uint64_t, uint32_t> shadowRegionCounts;
    for (std::size_t i = 0; i < visible.size() && result.visible.size() < visibleCount; ++i) {
        const InstanceRef& ref = visible[i].ref;
        const uint64_t region = placements_[ref.placement].regionId;
        if (region != 0 && visibleRegionLimit > 0) {
            uint32_t& used = visibleRegionCounts[region];
            if (used >= visibleRegionLimit) {
                ++result.stats.regionBudgetDroppedVisible;
                continue;
            }
            ++used;
        }
        result.visible.push_back(ref);
        if (ref.lod < result.stats.visibleLods.size()) ++result.stats.visibleLods[ref.lod];
        if (ref.lodBlend > 0.0f) ++result.stats.visibleCrossfade;
        if (ref.impostor) ++result.stats.visibleImpostors;
    }
    for (std::size_t i = 0; i < shadow.size() && result.shadow.size() < shadowCount; ++i) {
        const InstanceRef& ref = shadow[i].ref;
        const uint64_t region = placements_[ref.placement].regionId;
        if (region != 0 && shadowRegionLimit > 0) {
            uint32_t& used = shadowRegionCounts[region];
            if (used >= shadowRegionLimit) {
                ++result.stats.regionBudgetDroppedShadow;
                continue;
            }
            ++used;
        }
        result.shadow.push_back(ref);
        if (ref.lod < result.stats.shadowLods.size()) ++result.stats.shadowLods[ref.lod];
        if (ref.lodBlend > 0.0f) ++result.stats.shadowCrossfade;
    }
    result.stats.droppedVisible = static_cast<uint32_t>(
        visible.size() - result.visible.size());
    result.stats.droppedShadow = static_cast<uint32_t>(
        shadow.size() - result.shadow.size());
    result.stats.visible = static_cast<uint32_t>(result.visible.size());
    result.stats.shadow = static_cast<uint32_t>(result.shadow.size());
    return result;
}

} // namespace Crescendo::Grove

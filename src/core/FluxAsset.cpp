#include <crescendo/FluxAsset.hpp>
#include "IO/VirtualFileSystem.hpp"
#include "deps/json/json.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Crescendo::Flux {
namespace {
using json = nlohmann::ordered_json;

constexpr double TickTime = FixedStepClock::StepSeconds;

bool Fail(std::string& error, const std::string& path, const std::string& message) {
    error = path.empty() ? message : (path + ": " + message);
    return false;
}

bool ValidId(std::string_view id, std::string& reason) {
    if (id.empty()) { reason = "identifier must not be empty"; return false; }
    if (id.size() > 64) { reason = "identifier exceeds 64 characters"; return false; }
    for (unsigned char c : id) {
        if (!std::isalnum(c) && c != '_' && c != '-' && c != '.') {
            reason = "identifier contains an unsupported character (use letters, digits, '.', '_' or '-')";
            return false;
        }
    }
    return true;
}

bool ValidName(std::string_view name, std::size_t maxLength, std::string& reason) {
    if (name.size() > maxLength) {
        reason = "display name exceeds " + std::to_string(maxLength) + " characters";
        return false;
    }
    return true;
}

bool ValidFiniteFloat(double value, float& out) {
    out = static_cast<float>(value);
    return std::isfinite(value) && std::isfinite(out);
}

bool ValidVec3(const glm::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool ValidColor(const glm::vec4& c) {
    return std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b) && std::isfinite(c.a) &&
           c.r >= 0.0f && c.g >= 0.0f && c.b >= 0.0f && c.a >= 0.0f && c.a <= 1.0f;
}

bool ValidProjectPath(const std::string& path, std::string& error) {
    if (path.empty()) { error = "texture path must not be empty"; return false; }
    if (path.size() > 512) { error = "texture path exceeds 512 characters"; return false; }
    if (path.find('\0') != std::string::npos) { error = "texture path contains a NUL character"; return false; }
    if (path.find('\\') != std::string::npos) { error = "texture path must use forward slashes"; return false; }
    if (path.size() >= 2 && std::isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':') {
        error = "texture path must be project-relative, not a drive path";
        return false;
    }
    std::string relative = path;
    const auto scheme = path.find("://");
    if (scheme != std::string::npos) {
        if (path.substr(0, scheme) != "project") {
            error = "texture path must be project-relative or use project://";
            return false;
        }
        relative = path.substr(scheme + 3);
    }
    if (relative.empty() || relative.front() == '/') {
        error = "texture path must be project-relative";
        return false;
    }
    std::size_t start = 0;
    while (start < relative.size()) {
        auto end = relative.find('/', start);
        if (end == std::string::npos) end = relative.size();
        const auto segment = relative.substr(start, end - start);
        if (segment.empty() || segment == "." || segment == "..") {
            error = "texture path must not contain empty, '.' or '..' segments";
            return false;
        }
        start = end + 1;
    }
    return true;
}

const char* ModuleTypeName(ModuleType type) {
    switch (type) {
        case ModuleType::SpawnRate: return "spawn_rate";
        case ModuleType::Burst: return "burst";
        case ModuleType::InitialPosition: return "initial_position";
        case ModuleType::InitialVelocity: return "initial_velocity";
        case ModuleType::Lifetime: return "lifetime";
        case ModuleType::Gravity: return "gravity";
        case ModuleType::Drag: return "drag";
        case ModuleType::AngularVelocity: return "angular_velocity";
        case ModuleType::SizeOverLife: return "size_over_life";
        case ModuleType::ColorOverLife: return "color_over_life";
    }
    return "unknown";
}

bool ParseModuleType(std::string_view text, ModuleType& type) {
    static const std::pair<std::string_view, ModuleType> names[] = {
        {"spawn_rate", ModuleType::SpawnRate}, {"burst", ModuleType::Burst},
        {"initial_position", ModuleType::InitialPosition}, {"initial_velocity", ModuleType::InitialVelocity},
        {"lifetime", ModuleType::Lifetime}, {"gravity", ModuleType::Gravity}, {"drag", ModuleType::Drag},
        {"angular_velocity", ModuleType::AngularVelocity}, {"size_over_life", ModuleType::SizeOverLife},
        {"color_over_life", ModuleType::ColorOverLife}
    };
    for (const auto& [name, value] : names) {
        if (text == name) { type = value; return true; }
    }
    return false;
}

const char* MaterialKindName(AssetMaterialKind kind) {
    return kind == AssetMaterialKind::Procedural ? "procedural" : "texture";
}

const char* RoleName(MaterialTextureRole role) {
    return role == MaterialTextureRole::Data ? "data" : "color";
}

const char* SpaceName(SimulationSpace space) {
    return space == SimulationSpace::Local ? "local" : "world";
}

const char* ParameterTargetName(ExposedParameterTarget target) {
    switch (target) {
        case ExposedParameterTarget::TimeScale: return "time_scale";
        case ExposedParameterTarget::RateScale: return "rate_scale";
        case ExposedParameterTarget::Seed: return "seed";
    }
    return "unknown";
}

bool ParseTarget(std::string_view text, ExposedParameterTarget& target) {
    if (text == "time_scale") { target = ExposedParameterTarget::TimeScale; return true; }
    if (text == "rate_scale") { target = ExposedParameterTarget::RateScale; return true; }
    if (text == "seed") { target = ExposedParameterTarget::Seed; return true; }
    return false;
}

bool KnownFields(const json& object, std::initializer_list<const char*> allowed,
                 const std::string& path, std::string& error) {
    for (auto it = object.begin(); it != object.end(); ++it) {
        bool found = false;
        for (const auto* name : allowed) {
            if (it.key() == name) { found = true; break; }
        }
        if (!found) return Fail(error, path, "unknown field '" + it.key() + "'");
    }
    return true;
}

const json* RequiredField(const json& object, const char* key, const std::string& path, std::string& error) {
    const auto it = object.find(key);
    if (it == object.end()) {
        Fail(error, path, std::string("missing required field '") + key + "'");
        return nullptr;
    }
    return &*it;
}

bool ReadString(const json& value, const std::string& path, std::string& out, std::string& error) {
    if (!value.is_string()) return Fail(error, path, "expected a string");
    out = value.get<std::string>();
    return true;
}

bool ReadBool(const json& value, const std::string& path, bool& out, std::string& error) {
    if (!value.is_boolean()) return Fail(error, path, "expected a boolean");
    out = value.get<bool>();
    return true;
}

bool ReadNumber(const json& value, const std::string& path, double& out, std::string& error) {
    if (!value.is_number()) return Fail(error, path, "expected a finite number");
    out = value.get<double>();
    if (!std::isfinite(out)) return Fail(error, path, "number must be finite");
    return true;
}

bool ReadFloat(const json& value, const std::string& path, float& out, std::string& error) {
    double number = 0.0;
    if (!ReadNumber(value, path, number, error)) return false;
    if (!ValidFiniteFloat(number, out)) return Fail(error, path, "number must be finite and fit in a 32-bit float");
    return true;
}

bool ReadUint(const json& value, const std::string& path, std::uint64_t& out, std::string& error) {
    if (value.is_number_unsigned()) { out = value.get<std::uint64_t>(); return true; }
    if (value.is_number_integer()) {
        const auto v = value.get<std::int64_t>();
        if (v < 0) return Fail(error, path, "expected a nonnegative integer");
        out = static_cast<std::uint64_t>(v);
        return true;
    }
    return Fail(error, path, "expected a nonnegative integer");
}

bool ReadColor(const json& value, const std::string& path, glm::vec4& out, std::string& error) {
    if (!value.is_array() || value.size() != 4) return Fail(error, path, "expected an RGBA array of four numbers");
    float c[4];
    for (std::size_t i = 0; i < 4; ++i) {
        if (!ReadFloat(value[i], path + "[" + std::to_string(i) + "]", c[i], error)) return false;
    }
    out = {c[0], c[1], c[2], c[3]};
    return true;
}

bool ReadVec3(const json& value, const std::string& path, glm::vec3& out, std::string& error) {
    if (!value.is_array() || value.size() != 3) return Fail(error, path, "expected a three-number vector");
    float v[3];
    for (std::size_t i = 0; i < 3; ++i) {
        if (!ReadFloat(value[i], path + "[" + std::to_string(i) + "]", v[i], error)) return false;
    }
    out = {v[0], v[1], v[2]};
    return true;
}

bool OptionalString(const json& obj, const char* key, const std::string& path,
                    std::string& out, const std::string& fallback, std::string& error) {
    const auto it = obj.find(key);
    if (it == obj.end()) { out = fallback; return true; }
    return ReadString(*it, path + "." + key, out, error);
}

bool OptionalBool(const json& obj, const char* key, const std::string& path,
                  bool& out, bool fallback, std::string& error) {
    const auto it = obj.find(key);
    if (it == obj.end()) { out = fallback; return true; }
    return ReadBool(*it, path + "." + key, out, error);
}

bool OptionalNumber(const json& obj, const char* key, const std::string& path,
                    double& out, double fallback, std::string& error) {
    const auto it = obj.find(key);
    if (it == obj.end()) { out = fallback; return true; }
    return ReadNumber(*it, path + "." + key, out, error);
}

bool OptionalFloat(const json& obj, const char* key, const std::string& path,
                   float& out, float fallback, std::string& error) {
    const auto it = obj.find(key);
    if (it == obj.end()) { out = fallback; return true; }
    return ReadFloat(*it, path + "." + key, out, error);
}

bool OptionalUint(const json& obj, const char* key, const std::string& path,
                  std::uint64_t& out, std::uint64_t fallback, std::string& error) {
    const auto it = obj.find(key);
    if (it == obj.end()) { out = fallback; return true; }
    return ReadUint(*it, path + "." + key, out, error);
}

bool OptionalColor(const json& obj, const char* key, const std::string& path,
                   glm::vec4& out, const glm::vec4& fallback, std::string& error) {
    const auto it = obj.find(key);
    if (it == obj.end()) { out = fallback; return true; }
    return ReadColor(*it, path + "." + key, out, error);
}

std::string EmitterPath(std::size_t index, const AssetEmitter& emitter) {
    return "emitters[" + std::to_string(index) + "] (\"" + emitter.id + "\")";
}
std::string MaterialPath(std::size_t index, const AssetMaterial& material) {
    return "materials[" + std::to_string(index) + "] (\"" + material.id + "\")";
}

bool ValidateAsset(const Asset& asset, std::string& error) {
    if (asset.schemaVersion != VfxSchemaVersion)
        return Fail(error, "", "Unsupported .vfx schema_version " + std::to_string(asset.schemaVersion) +
                     " (supported version is " + std::to_string(VfxSchemaVersion) + ")");
    if (asset.name.empty()) return Fail(error, "name", "display name must not be empty");
    std::string reason;
    if (!ValidName(asset.name, 128, reason)) return Fail(error, "name", reason);
    if (!ValidName(asset.description, 4096, reason)) return Fail(error, "description", reason);
    if (!std::isfinite(asset.duration)) return Fail(error, "duration", "duration must be finite");
    if (asset.duration < 0.0) return Fail(error, "duration", "duration must be nonnegative");
    if (asset.looping && asset.duration < TickTime)
        return Fail(error, "duration", "a looping effect must be at least one fixed step (1/120 s)");
    if (!std::isfinite(asset.timeScale) || asset.timeScale < 0.0f)
        return Fail(error, "time_scale", "time_scale must be finite and nonnegative");
    if (!std::isfinite(asset.rateScale) || asset.rateScale < 0.0f)
        return Fail(error, "rate_scale", "rate_scale must be finite and nonnegative");
    if (asset.simulationSpace != SimulationSpace::Local && asset.simulationSpace != SimulationSpace::World)
        return Fail(error, "simulation_space", "expected 'local' or 'world'");

    if (asset.materials.size() > MaxVfxMaterials)
        return Fail(error, "materials", "too many materials (maximum " + std::to_string(MaxVfxMaterials) + ")");
    std::unordered_set<std::string> materialIds;
    materialIds.insert("procedural");
    for (std::size_t i = 0; i < asset.materials.size(); ++i) {
        const auto& m = asset.materials[i];
        const auto path = MaterialPath(i, m);
        if (!ValidId(m.id, reason)) return Fail(error, path, reason);
        if (m.id == "procedural") return Fail(error, path, "material id 'procedural' is reserved");
        if (!materialIds.insert(m.id).second) return Fail(error, path, "duplicate material identifier '" + m.id + "'");
        if (!ValidName(m.name, 128, reason)) return Fail(error, path, reason);
        if (!std::isfinite(m.emissiveIntensity) || m.emissiveIntensity < 0.0f)
            return Fail(error, path, "emissive_intensity must be finite and nonnegative");
        if (!ValidColor(m.tint)) return Fail(error, path, "tint must have finite nonnegative RGB and alpha in [0, 1]");
        if (m.kind == AssetMaterialKind::Procedural) {
            if (!m.texture.empty()) return Fail(error, path, "procedural material must not define a texture");
            if (m.atlas) return Fail(error, path, "procedural material must not define an atlas");
            if (m.role != MaterialTextureRole::Color)
                return Fail(error, path, "procedural material must not define a texture role");
        } else if (m.kind == AssetMaterialKind::Texture) {
            std::string pathError;
            if (!ValidProjectPath(m.texture, pathError)) return Fail(error, path, pathError);
            if (m.role != MaterialTextureRole::Color && m.role != MaterialTextureRole::Data)
                return Fail(error, path, "texture role must be 'color' or 'data' (Normal is not supported for billboards)");
            if (m.atlas) {
                if (m.atlas->columns == 0 || m.atlas->rows == 0)
                    return Fail(error, path, "atlas columns and rows must be at least 1");
                if (m.atlas->columns > 64 || m.atlas->rows > 64)
                    return Fail(error, path, "atlas columns and rows must not exceed 64");
                if (m.atlas->columns * m.atlas->rows > 256)
                    return Fail(error, path, "atlas frame count must not exceed 256");
                if (!std::isfinite(m.atlas->padding) || m.atlas->padding < 0.0f)
                    return Fail(error, path, "atlas padding must be finite and nonnegative");
                const float cellWidth = 1.0f / static_cast<float>(m.atlas->columns);
                const float cellHeight = 1.0f / static_cast<float>(m.atlas->rows);
                if (2.0f * m.atlas->padding >= std::min(cellWidth, cellHeight))
                    return Fail(error, path, "atlas padding must leave a positive sampled area in every cell");
            }
        } else {
            return Fail(error, path, "unknown material kind");
        }
    }

    if (asset.emitters.size() > MaxVfxEmitters)
        return Fail(error, "emitters", "too many emitters (maximum " + std::to_string(MaxVfxEmitters) + ")");
    std::unordered_set<std::string> emitterIds;
    std::size_t totalCapacity = 0;
    for (std::size_t i = 0; i < asset.emitters.size(); ++i) {
        const auto& e = asset.emitters[i];
        const auto path = EmitterPath(i, e);
        if (!ValidId(e.id, reason)) return Fail(error, path, reason);
        if (!emitterIds.insert(e.id).second) return Fail(error, path, "duplicate emitter identifier '" + e.id + "'");
        if (!ValidName(e.name, 128, reason)) return Fail(error, path, reason);
        if (materialIds.find(e.material) == materialIds.end())
            return Fail(error, path, "references unknown material '" + e.material + "'");
        if (!std::isfinite(e.startDelay) || e.startDelay < 0.0)
            return Fail(error, path, "start_delay must be finite and nonnegative");
        if (!std::isfinite(e.duration) || e.duration < 0.0)
            return Fail(error, path, "duration must be finite and nonnegative");
        if (e.startDelay + e.duration > asset.duration)
            return Fail(error, path, "start_delay + duration exceeds the effect duration");
        if (e.capacity == 0 || e.capacity > MaxVfxEmitterCapacity)
            return Fail(error, path, "capacity must be in [1, " + std::to_string(MaxVfxEmitterCapacity) + "]");
        if (e.capacity > MaxVfxTotalCapacity - totalCapacity)
            return Fail(error, path, "total emitter capacity exceeds " + std::to_string(MaxVfxTotalCapacity));
        totalCapacity += e.capacity;

        std::uint32_t frameCount = 1;
        if (e.material != "procedural") {
            const auto it = std::find_if(asset.materials.begin(), asset.materials.end(),
                [&](const auto& m) { return m.id == e.material; });
            if (it != asset.materials.end() && it->kind == AssetMaterialKind::Texture && it->atlas)
                frameCount = it->atlas->FrameCount();
        }
        if (e.atlasFrame >= frameCount)
            return Fail(error, path, "atlas_frame " + std::to_string(e.atlasFrame) +
                         " is outside material frame count " + std::to_string(frameCount));

        if (e.modules.size() > MaxVfxModulesPerEmitter)
            return Fail(error, path, "too many modules (maximum " + std::to_string(MaxVfxModulesPerEmitter) + ")");
        std::unordered_set<std::string> moduleIds;
        std::unordered_set<int> singletonTypes;
        std::size_t burstCount = 0;
        for (std::size_t j = 0; j < e.modules.size(); ++j) {
            const auto& m = e.modules[j];
            const auto mpath = path + ".modules[" + std::to_string(j) + "] (\"" + m.id + "\")";
            if (!ValidId(m.id, reason)) return Fail(error, mpath, reason);
            if (!moduleIds.insert(m.id).second) return Fail(error, mpath, "duplicate module identifier '" + m.id + "'");
            if (m.type == ModuleType::Burst) {
                if (++burstCount > MaxVfxBurstsPerEmitter)
                    return Fail(error, path, "too many burst modules (maximum " + std::to_string(MaxVfxBurstsPerEmitter) + ")");
            } else if (!singletonTypes.insert(static_cast<int>(m.type)).second) {
                return Fail(error, mpath, "duplicate module type '" + std::string(ModuleTypeName(m.type)) + "'");
            }
            switch (m.type) {
                case ModuleType::SpawnRate:
                    if (!std::isfinite(m.rate) || m.rate < 0.0f)
                        return Fail(error, mpath, "rate must be finite and nonnegative");
                    break;
                case ModuleType::Burst:
                    if (!std::isfinite(m.time) || m.time < 0.0 || m.time > e.duration)
                        return Fail(error, mpath, "burst time must be in [0, emitter duration]");
                    if (m.count > MaxVfxEmitterCapacity)
                        return Fail(error, mpath, "burst count must not exceed " + std::to_string(MaxVfxEmitterCapacity));
                    break;
                case ModuleType::InitialPosition:
                case ModuleType::InitialVelocity:
                    if (!ValidVec3(m.min) || !ValidVec3(m.max))
                        return Fail(error, mpath, "min and max must be finite");
                    if (m.min.x > m.max.x || m.min.y > m.max.y || m.min.z > m.max.z)
                        return Fail(error, mpath, "min must not exceed max on any axis");
                    break;
                case ModuleType::Lifetime:
                    if (!std::isfinite(m.minLifetime) || !std::isfinite(m.maxLifetime) ||
                        m.minLifetime <= 0.0f || m.minLifetime > m.maxLifetime)
                        return Fail(error, mpath, "lifetime requires 0 < min <= max");
                    break;
                case ModuleType::Gravity:
                    if (!ValidVec3(m.acceleration)) return Fail(error, mpath, "acceleration must be finite");
                    break;
                case ModuleType::Drag:
                    if (!std::isfinite(m.drag) || m.drag < 0.0f)
                        return Fail(error, mpath, "drag coefficient must be finite and nonnegative");
                    break;
                case ModuleType::AngularVelocity:
                    if (!std::isfinite(m.angularVelocity))
                        return Fail(error, mpath, "angular velocity must be finite");
                    break;
                case ModuleType::SizeOverLife:
                    if (!std::isfinite(m.startSize) || m.startSize <= 0.0f)
                        return Fail(error, mpath, "start size must be finite and positive");
                    if (!std::isfinite(m.endSize) || m.endSize < 0.0f)
                        return Fail(error, mpath, "end size must be finite and nonnegative");
                    if (!std::isfinite(m.aspectRatio) || m.aspectRatio <= 0.0f)
                        return Fail(error, mpath, "aspect ratio must be finite and positive");
                    break;
                case ModuleType::ColorOverLife:
                    if (m.colors.empty() || m.colors.size() > MaxVfxColorStops)
                        return Fail(error, mpath, "colors must contain 1 to " + std::to_string(MaxVfxColorStops) + " entries");
                    for (const auto& c : m.colors) {
                        if (!ValidColor(c))
                            return Fail(error, mpath, "colors must have finite nonnegative RGB and alpha in [0, 1]");
                    }
                    break;
                default:
                    return Fail(error, mpath, "unknown module type");
            }
        }
    }

    if (asset.exposedParameters.size() > MaxVfxExposedParameters)
        return Fail(error, "exposed_parameters", "too many exposed parameters (maximum " +
                     std::to_string(MaxVfxExposedParameters) + ")");
    std::unordered_set<std::string> parameterIds;
    std::unordered_set<int> parameterTargets;
    for (std::size_t i = 0; i < asset.exposedParameters.size(); ++i) {
        const auto& p = asset.exposedParameters[i];
        const auto path = "exposed_parameters[" + std::to_string(i) + "] (\"" + p.id + "\")";
        if (!ValidId(p.id, reason)) return Fail(error, path, reason);
        if (!parameterIds.insert(p.id).second)
            return Fail(error, path, "duplicate exposed parameter identifier '" + p.id + "'");
        if (!ValidName(p.name, 128, reason)) return Fail(error, path, reason);
        if (p.target != ExposedParameterTarget::TimeScale && p.target != ExposedParameterTarget::RateScale &&
            p.target != ExposedParameterTarget::Seed)
            return Fail(error, path, "unknown exposed parameter target");
        if (!parameterTargets.insert(static_cast<int>(p.target)).second)
            return Fail(error, path, "duplicate exposed parameter target '" + std::string(ParameterTargetName(p.target)) + "'");
        if (p.target != ExposedParameterTarget::Seed) {
            if (!std::isfinite(p.minValue) || !std::isfinite(p.maxValue) ||
                p.minValue < 0.0 || p.maxValue < p.minValue)
                return Fail(error, path, "min_value and max_value require 0 <= min <= max and finite values");
            const double defaultValue = p.target == ExposedParameterTarget::TimeScale
                ? static_cast<double>(asset.timeScale) : static_cast<double>(asset.rateScale);
            if (defaultValue < p.minValue || defaultValue > p.maxValue)
                return Fail(error, path, "the effect default lies outside the exposed parameter range");
        }
    }
    return true;
}

}

glm::vec4 AssetAtlas::UvRect(std::uint32_t frame) const {
    if (columns == 0 || rows == 0) return {0.0f, 0.0f, 1.0f, 1.0f};
    const std::uint32_t count = columns * rows;
    if (frame >= count) return {0.0f, 0.0f, 1.0f, 1.0f};
    const float cellWidth = 1.0f / static_cast<float>(columns);
    const float cellHeight = 1.0f / static_cast<float>(rows);
    const std::uint32_t column = frame % columns;
    const std::uint32_t row = frame / columns;
    const float u0 = static_cast<float>(column) * cellWidth;
    const float v0 = static_cast<float>(row) * cellHeight;
    return {u0 + padding, v0 + padding, u0 + cellWidth - padding, v0 + cellHeight - padding};
}

std::uint32_t CompiledMaterial::FrameCount() const {
    return atlas ? atlas->FrameCount() : 1u;
}

glm::vec4 CompiledMaterial::UvRect(std::uint32_t frame) const {
    return atlas ? atlas->UvRect(frame) : glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
}

std::optional<std::size_t> CompiledEffect::FindEmitter(std::string_view id) const {
    for (std::size_t i = 0; i < emitters.size(); ++i)
        if (emitters[i].id == id) return i;
    return std::nullopt;
}

const CompiledMaterial* CompiledEffect::FindMaterial(std::string_view id) const {
    for (const auto& m : materials)
        if (m.id == id) return &m;
    return nullptr;
}

namespace {

bool ParseAtlas(const json& value, const std::string& path, AssetAtlas& atlas, std::string& error) {
    if (!value.is_object()) return Fail(error, path, "expected an atlas object");
    if (!KnownFields(value, {"columns", "rows", "padding"}, path, error)) return false;
    std::uint64_t columns = 1, rows = 1;
    if (!OptionalUint(value, "columns", path, columns, 1, error) ||
        !OptionalUint(value, "rows", path, rows, 1, error)) return false;
    if (columns > std::numeric_limits<std::uint32_t>::max() ||
        rows > std::numeric_limits<std::uint32_t>::max())
        return Fail(error, path, "atlas dimensions are too large");
    atlas.columns = static_cast<std::uint32_t>(columns);
    atlas.rows = static_cast<std::uint32_t>(rows);
    return OptionalFloat(value, "padding", path, atlas.padding, 0.0f, error);
}

bool ParseMaterial(const json& value, std::size_t index, AssetMaterial& material, std::string& error) {
    auto path = "materials[" + std::to_string(index) + "]";
    if (!value.is_object()) return Fail(error, path, "expected an object");
    if (!KnownFields(value, {"id", "name", "kind", "texture", "role", "emissive_intensity", "tint", "atlas"},
                     path, error)) return false;
    const auto* id = RequiredField(value, "id", path, error);
    if (!id) return false;
    if (!ReadString(*id, path + ".id", material.id, error)) return false;
    if (!material.id.empty()) path += " (\"" + material.id + "\")";
    const auto* kind = RequiredField(value, "kind", path, error);
    if (!kind) return false;
    std::string kindName;
    if (!ReadString(*kind, path + ".kind", kindName, error)) return false;
    if (kindName == "procedural") {
        material.kind = AssetMaterialKind::Procedural;
        if (!KnownFields(value, {"id", "name", "kind", "emissive_intensity", "tint"}, path, error)) return false;
    } else if (kindName == "texture") {
        material.kind = AssetMaterialKind::Texture;
    } else {
        return Fail(error, path + ".kind", "expected 'procedural' or 'texture'");
    }
    material.name = material.id;
    if (!OptionalString(value, "name", path, material.name, material.id, error)) return false;
    if (!OptionalFloat(value, "emissive_intensity", path, material.emissiveIntensity, 1.0f, error)) return false;
    if (!OptionalColor(value, "tint", path, material.tint, glm::vec4(1.0f), error)) return false;
    if (material.kind == AssetMaterialKind::Texture) {
        const auto* texture = RequiredField(value, "texture", path, error);
        if (!texture || !ReadString(*texture, path + ".texture", material.texture, error)) return false;
        std::string roleName = "color";
        if (!OptionalString(value, "role", path, roleName, "color", error)) return false;
        if (roleName == "color") material.role = MaterialTextureRole::Color;
        else if (roleName == "data") material.role = MaterialTextureRole::Data;
        else if (roleName == "normal")
            return Fail(error, path + ".role", "'normal' texture role is not supported for billboard materials");
        else return Fail(error, path + ".role", "expected 'color' or 'data'");
        const auto atlasIt = value.find("atlas");
        if (atlasIt != value.end()) {
            AssetAtlas atlas;
            if (!ParseAtlas(*atlasIt, path + ".atlas", atlas, error)) return false;
            material.atlas = atlas;
        }
    }
    return true;
}

bool ParseModule(const json& value, const std::string& emitterPath, std::size_t index, AssetModule& module,
                 std::string& error) {
    auto path = emitterPath + ".modules[" + std::to_string(index) + "]";
    if (!value.is_object()) return Fail(error, path, "expected an object");
    const auto* id = RequiredField(value, "id", path, error);
    const auto* typeValue = RequiredField(value, "type", path, error);
    if (!id || !typeValue) return false;
    std::string typeName;
    if (!ReadString(*id, path + ".id", module.id, error) ||
        !ReadString(*typeValue, path + ".type", typeName, error)) return false;
    if (!module.id.empty()) path += " (\"" + module.id + "\")";
    if (!ParseModuleType(typeName, module.type))
        return Fail(error, path + ".type", "unsupported module type '" + typeName + "'");
    const auto requireFloat = [&](const char* key, float& out) {
        const auto* field = RequiredField(value, key, path, error);
        return field && ReadFloat(*field, path + "." + key, out, error);
    };
    const auto requireNumber = [&](const char* key, double& out) {
        const auto* field = RequiredField(value, key, path, error);
        return field && ReadNumber(*field, path + "." + key, out, error);
    };
    const auto requireVec = [&](const char* key, glm::vec3& out) {
        const auto* field = RequiredField(value, key, path, error);
        return field && ReadVec3(*field, path + "." + key, out, error);
    };
    switch (module.type) {
        case ModuleType::SpawnRate:
            if (!KnownFields(value, {"id", "type", "rate"}, path, error)) return false;
            return requireFloat("rate", module.rate);
        case ModuleType::Burst: {
            if (!KnownFields(value, {"id", "type", "time", "count"}, path, error)) return false;
            std::uint64_t count = 0;
            const auto* countField = RequiredField(value, "count", path, error);
            if (!requireNumber("time", module.time) || !countField ||
                !ReadUint(*countField, path + ".count", count, error)) return false;
            if (count > std::numeric_limits<std::size_t>::max())
                return Fail(error, path + ".count", "count is too large for this platform");
            module.count = static_cast<std::size_t>(count);
            return true;
        }
        case ModuleType::InitialPosition:
        case ModuleType::InitialVelocity:
            if (!KnownFields(value, {"id", "type", "min", "max"}, path, error)) return false;
            return requireVec("min", module.min) && requireVec("max", module.max);
        case ModuleType::Lifetime:
            if (!KnownFields(value, {"id", "type", "min", "max"}, path, error)) return false;
            return requireFloat("min", module.minLifetime) && requireFloat("max", module.maxLifetime);
        case ModuleType::Gravity:
            if (!KnownFields(value, {"id", "type", "acceleration"}, path, error)) return false;
            return requireVec("acceleration", module.acceleration);
        case ModuleType::Drag:
            if (!KnownFields(value, {"id", "type", "coefficient"}, path, error)) return false;
            return requireFloat("coefficient", module.drag);
        case ModuleType::AngularVelocity:
            if (!KnownFields(value, {"id", "type", "radians_per_second"}, path, error)) return false;
            return requireFloat("radians_per_second", module.angularVelocity);
        case ModuleType::SizeOverLife:
            if (!KnownFields(value, {"id", "type", "start", "end", "aspect"}, path, error)) return false;
            return requireFloat("start", module.startSize) && requireFloat("end", module.endSize) &&
                   OptionalFloat(value, "aspect", path, module.aspectRatio, 1.0f, error);
        case ModuleType::ColorOverLife: {
            if (!KnownFields(value, {"id", "type", "colors"}, path, error)) return false;
            const auto* colors = RequiredField(value, "colors", path, error);
            if (!colors) return false;
            if (!colors->is_array()) return Fail(error, path + ".colors", "expected an array of RGBA colors");
            if (colors->empty() || colors->size() > MaxVfxColorStops)
                return Fail(error, path + ".colors", "expected 1 to " + std::to_string(MaxVfxColorStops) + " colors");
            module.colors.reserve(colors->size());
            for (std::size_t k = 0; k < colors->size(); ++k) {
                glm::vec4 color;
                if (!ReadColor((*colors)[k], path + ".colors[" + std::to_string(k) + "]", color, error)) return false;
                module.colors.push_back(color);
            }
            return true;
        }
    }
    return Fail(error, path + ".type", "unsupported module type");
}

bool ParseEmitter(const json& value, std::size_t index, double effectDuration, AssetEmitter& emitter,
                  std::string& error) {
    auto path = "emitters[" + std::to_string(index) + "]";
    if (!value.is_object()) return Fail(error, path, "expected an object");
    if (!KnownFields(value, {"id", "name", "enabled", "material", "start_delay", "duration", "capacity",
                             "atlas_frame", "modules"}, path, error)) return false;
    const auto* id = RequiredField(value, "id", path, error);
    if (!id || !ReadString(*id, path + ".id", emitter.id, error)) return false;
    if (!emitter.id.empty()) path += " (\"" + emitter.id + "\")";
    emitter.name = emitter.id;
    if (!OptionalString(value, "name", path, emitter.name, emitter.id, error) ||
        !OptionalBool(value, "enabled", path, emitter.enabled, true, error) ||
        !OptionalString(value, "material", path, emitter.material, "procedural", error) ||
        !OptionalNumber(value, "start_delay", path, emitter.startDelay, 0.0, error)) return false;
    const auto duration = value.find("duration");
    if (duration != value.end()) {
        if (!ReadNumber(*duration, path + ".duration", emitter.duration, error)) return false;
    } else {
        emitter.duration = effectDuration - emitter.startDelay;
    }
    std::uint64_t capacity = 0;
    const auto* capacityField = RequiredField(value, "capacity", path, error);
    if (!capacityField || !ReadUint(*capacityField, path + ".capacity", capacity, error)) return false;
    if (capacity > std::numeric_limits<std::size_t>::max())
        return Fail(error, path + ".capacity", "capacity is too large for this platform");
    emitter.capacity = static_cast<std::size_t>(capacity);
    std::uint64_t atlasFrame = 0;
    if (!OptionalUint(value, "atlas_frame", path, atlasFrame, 0, error)) return false;
    if (atlasFrame > std::numeric_limits<std::uint32_t>::max())
        return Fail(error, path + ".atlas_frame", "atlas_frame is too large");
    emitter.atlasFrame = static_cast<std::uint32_t>(atlasFrame);
    const auto modules = value.find("modules");
    if (modules != value.end()) {
        if (!modules->is_array()) return Fail(error, path + ".modules", "expected an array of modules");
        if (modules->size() > MaxVfxModulesPerEmitter)
            return Fail(error, path + ".modules", "too many modules (maximum " +
                         std::to_string(MaxVfxModulesPerEmitter) + ")");
        emitter.modules.reserve(modules->size());
        for (std::size_t j = 0; j < modules->size(); ++j) {
            AssetModule module;
            if (!ParseModule((*modules)[j], path, j, module, error)) return false;
            emitter.modules.push_back(std::move(module));
        }
    }
    return true;
}

bool ParseExposedParameter(const json& value, std::size_t index, ExposedParameterDefinition& parameter,
                           std::string& error) {
    auto path = "exposed_parameters[" + std::to_string(index) + "]";
    if (!value.is_object()) return Fail(error, path, "expected an object");
    if (!KnownFields(value, {"id", "name", "target", "min_value", "max_value"}, path, error)) return false;
    const auto* id = RequiredField(value, "id", path, error);
    const auto* target = RequiredField(value, "target", path, error);
    if (!id || !target) return false;
    if (!ReadString(*id, path + ".id", parameter.id, error)) return false;
    if (!parameter.id.empty()) path += " (\"" + parameter.id + "\")";
    parameter.name = parameter.id;
    if (!OptionalString(value, "name", path, parameter.name, parameter.id, error)) return false;
    std::string targetName;
    if (!ReadString(*target, path + ".target", targetName, error)) return false;
    if (!ParseTarget(targetName, parameter.target))
        return Fail(error, path + ".target", "expected 'time_scale', 'rate_scale' or 'seed'");
    if (parameter.target == ExposedParameterTarget::Seed) {
        if (value.contains("min_value") || value.contains("max_value"))
            return Fail(error, path, "seed parameters do not accept min_value or max_value");
        return true;
    }
    return OptionalNumber(value, "min_value", path, parameter.minValue, 0.0, error) &&
           OptionalNumber(value, "max_value", path, parameter.maxValue, 100.0, error);
}

bool ParseAssetDocument(const json& root, Asset& asset, std::string& error) {
    if (!root.is_object()) return Fail(error, "asset", "expected a top-level JSON object");
    if (!KnownFields(root, {"schema_version", "name", "description", "duration", "looping", "seed",
                            "time_scale", "rate_scale", "simulation_space", "materials", "emitters",
                            "exposed_parameters"}, "asset", error)) return false;
    const auto* version = RequiredField(root, "schema_version", "asset", error);
    const auto* name = RequiredField(root, "name", "asset", error);
    const auto* duration = RequiredField(root, "duration", "asset", error);
    if (!version || !name || !duration) return false;
    std::uint64_t versionNumber = 0;
    if (!ReadUint(*version, "schema_version", versionNumber, error)) return false;
    if (versionNumber > std::numeric_limits<std::uint32_t>::max())
        return Fail(error, "schema_version", "schema version is too large");
    asset.schemaVersion = static_cast<std::uint32_t>(versionNumber);
    if (!ReadString(*name, "name", asset.name, error) ||
        !ReadNumber(*duration, "duration", asset.duration, error)) return false;
    if (!OptionalString(root, "description", "asset", asset.description, "", error) ||
        !OptionalBool(root, "looping", "asset", asset.looping, false, error) ||
        !OptionalFloat(root, "time_scale", "asset", asset.timeScale, 1.0f, error) ||
        !OptionalFloat(root, "rate_scale", "asset", asset.rateScale, 1.0f, error)) return false;
    std::uint64_t seed = 0;
    if (!OptionalUint(root, "seed", "asset", seed, 0, error)) return false;
    if (seed > std::numeric_limits<std::uint32_t>::max())
        return Fail(error, "seed", "seed must fit in a 32-bit unsigned integer");
    asset.seed = static_cast<std::uint32_t>(seed);
    std::string space = "local";
    if (!OptionalString(root, "simulation_space", "asset", space, "local", error)) return false;
    if (space == "local") asset.simulationSpace = SimulationSpace::Local;
    else if (space == "world") asset.simulationSpace = SimulationSpace::World;
    else return Fail(error, "simulation_space", "expected 'local' or 'world'");

    const auto materials = root.find("materials");
    if (materials != root.end()) {
        if (!materials->is_array()) return Fail(error, "materials", "expected an array of materials");
        if (materials->size() > MaxVfxMaterials)
            return Fail(error, "materials", "too many materials (maximum " + std::to_string(MaxVfxMaterials) + ")");
        asset.materials.reserve(materials->size());
        for (std::size_t i = 0; i < materials->size(); ++i) {
            AssetMaterial material;
            if (!ParseMaterial((*materials)[i], i, material, error)) return false;
            asset.materials.push_back(std::move(material));
        }
    }
    const auto* emitters = RequiredField(root, "emitters", "asset", error);
    if (!emitters) return false;
    if (!emitters->is_array()) return Fail(error, "emitters", "expected an array of emitters");
    if (emitters->size() > MaxVfxEmitters)
        return Fail(error, "emitters", "too many emitters (maximum " + std::to_string(MaxVfxEmitters) + ")");
    asset.emitters.reserve(emitters->size());
    for (std::size_t i = 0; i < emitters->size(); ++i) {
        AssetEmitter emitter;
        if (!ParseEmitter((*emitters)[i], i, asset.duration, emitter, error)) return false;
        asset.emitters.push_back(std::move(emitter));
    }
    const auto exposed = root.find("exposed_parameters");
    if (exposed != root.end()) {
        if (!exposed->is_array()) return Fail(error, "exposed_parameters", "expected an array");
        if (exposed->size() > MaxVfxExposedParameters)
            return Fail(error, "exposed_parameters", "too many exposed parameters (maximum " +
                         std::to_string(MaxVfxExposedParameters) + ")");
        asset.exposedParameters.reserve(exposed->size());
        for (std::size_t i = 0; i < exposed->size(); ++i) {
            ExposedParameterDefinition parameter;
            if (!ParseExposedParameter((*exposed)[i], i, parameter, error)) return false;
            asset.exposedParameters.push_back(std::move(parameter));
        }
    }
    return ValidateAsset(asset, error);
}

json ColorJson(const glm::vec4& color) {
    return json::array({color.r, color.g, color.b, color.a});
}

json Vec3Json(const glm::vec3& value) {
    return json::array({value.x, value.y, value.z});
}

json ModuleJson(const AssetModule& module) {
    json result;
    result["id"] = module.id;
    result["type"] = ModuleTypeName(module.type);
    switch (module.type) {
        case ModuleType::SpawnRate:
            result["rate"] = module.rate;
            break;
        case ModuleType::Burst:
            result["time"] = module.time;
            result["count"] = module.count;
            break;
        case ModuleType::InitialPosition:
        case ModuleType::InitialVelocity:
            result["min"] = Vec3Json(module.min);
            result["max"] = Vec3Json(module.max);
            break;
        case ModuleType::Lifetime:
            result["min"] = module.minLifetime;
            result["max"] = module.maxLifetime;
            break;
        case ModuleType::Gravity:
            result["acceleration"] = Vec3Json(module.acceleration);
            break;
        case ModuleType::Drag:
            result["coefficient"] = module.drag;
            break;
        case ModuleType::AngularVelocity:
            result["radians_per_second"] = module.angularVelocity;
            break;
        case ModuleType::SizeOverLife:
            result["start"] = module.startSize;
            result["end"] = module.endSize;
            result["aspect"] = module.aspectRatio;
            break;
        case ModuleType::ColorOverLife: {
            json colors = json::array();
            for (const auto& color : module.colors) colors.push_back(ColorJson(color));
            result["colors"] = std::move(colors);
            break;
        }
    }
    return result;
}

bool ApplyExposedValue(const ExposedParameterDefinition& definition, double value, EffectParameters& parameters,
                       std::string& error) {
    if (definition.target == ExposedParameterTarget::Seed) {
        if (!std::isfinite(value) || value < 0.0 || value > std::numeric_limits<std::uint32_t>::max() ||
            std::floor(value) != value) {
            error = "parameter '" + definition.id + "' requires an integer seed in [0, 4294967295]";
            return false;
        }
        parameters.seed = static_cast<std::uint32_t>(value);
        return true;
    }
    if (!std::isfinite(value) || value < definition.minValue || value > definition.maxValue) {
        error = "parameter '" + definition.id + "' must be finite and in [" +
                std::to_string(definition.minValue) + ", " + std::to_string(definition.maxValue) + "]";
        return false;
    }
    float floatValue = static_cast<float>(value);
    if (!std::isfinite(floatValue)) {
        error = "parameter '" + definition.id + "' does not fit in a 32-bit float";
        return false;
    }
    if (definition.target == ExposedParameterTarget::TimeScale) parameters.timeScale = floatValue;
    else parameters.rateScale = floatValue;
    return true;
}

const ExposedParameterDefinition* FindExposed(const CompiledEffect& effect, std::string_view id) {
    for (const auto& parameter : effect.exposedParameters)
        if (parameter.id == id) return &parameter;
    return nullptr;
}

double DefaultForTarget(ExposedParameterTarget target, const CompiledEffect& effect) {
    switch (target) {
        case ExposedParameterTarget::TimeScale: return effect.timeScale;
        case ExposedParameterTarget::RateScale: return effect.rateScale;
        case ExposedParameterTarget::Seed: return effect.seed;
    }
    return 0.0;
}

bool CompatibleDefinitions(const EffectDefinition& current, const EffectDefinition& next) {
    if (current.emitters.size() != next.emitters.size()) return false;
    for (std::size_t i = 0; i < current.emitters.size(); ++i) {
        if (current.emitters[i].capacity != next.emitters[i].capacity ||
            current.emitters[i].bursts.size() != next.emitters[i].bursts.size()) return false;
    }
    return true;
}

bool RegisterMaterialSet(IRenderer& renderer, const CompiledEffect& effect,
                         std::vector<BillboardMaterialId>& handles, std::string& error) {
    handles.assign(effect.materials.size(), 0);
    for (std::size_t i = 0; i < effect.materials.size(); ++i) {
        const auto& material = effect.materials[i];
        if (material.kind != AssetMaterialKind::Texture) continue;
        const auto result = renderer.RegisterBillboardMaterial(material.billboard);
        if (!result) {
            for (std::size_t j = 0; j < i; ++j)
                if (handles[j] != 0) renderer.ReleaseBillboardMaterial(handles[j]);
            error = "material '" + material.id + "': " + result.error;
            handles.clear();
            return false;
        }
        handles[i] = result.id;
    }
    return true;
}

} // namespace

bool Asset::Validate(std::string* error) const {
    std::string local;
    if (!ValidateAsset(*this, local)) {
        if (error) *error = local;
        return false;
    }
    if (error) error->clear();
    return true;
}

AssetParseResult Asset::Parse(std::string_view jsonText) {
    if (jsonText.size() > MaxVfxFileBytes)
        return {std::nullopt, "Malformed .vfx JSON: file exceeds " + std::to_string(MaxVfxFileBytes) + " bytes"};
    json root;
    try {
        root = json::parse(jsonText.begin(), jsonText.end());
    } catch (const json::parse_error& e) {
        return {std::nullopt, std::string("Malformed .vfx JSON: ") + e.what()};
    }
    Asset asset;
    std::string error;
    if (!ParseAssetDocument(root, asset, error)) return {std::nullopt, std::move(error)};
    return {std::move(asset), {}};
}

AssetLoadResult Asset::Load(std::string_view projectPath) {
    auto& vfs = VirtualFileSystem::Get();
    std::string error;
    const auto canonical = vfs.CanonicalProjectReference(projectPath, &error);
    if (canonical.empty()) {
        return {std::nullopt, "Could not resolve .vfx asset '" + std::string(projectPath) + "': " + error};
    }
    const auto size = vfs.FileSize(canonical);
    if (!size) return {std::nullopt, "Effect asset not found: " + canonical};
    if (*size == 0) return {std::nullopt, "Effect asset is empty: " + canonical};
    if (*size > MaxVfxFileBytes)
        return {std::nullopt, "Effect asset exceeds " + std::to_string(MaxVfxFileBytes) + " bytes: " + canonical};
    const auto bytes = vfs.ReadFile(canonical);
    if (bytes.size() != *size) return {std::nullopt, "Could not read complete .vfx asset: " + canonical};
    auto parsed = Parse(std::string_view(bytes.data(), bytes.size()));
    if (!parsed) return {std::nullopt, "In .vfx asset '" + canonical + "': " + parsed.error};
    Asset asset = std::move(*parsed.asset);
    for (std::size_t i = 0; i < asset.materials.size(); ++i) {
        auto& material = asset.materials[i];
        if (material.kind != AssetMaterialKind::Texture) continue;
        std::string referenceError;
        const auto texturePath = vfs.CanonicalProjectReference(material.texture, &referenceError);
        if (texturePath.empty() || !vfs.Exists(texturePath)) {
            return {std::nullopt, MaterialPath(i, material) + ": texture '" + material.texture + "' could not be resolved" +
                    (referenceError.empty() ? "" : ": " + referenceError)};
        }
        material.texture = texturePath;
    }
    return {std::move(asset), {}};
}

std::string Asset::ToJson() const {
    json root;
    root["schema_version"] = schemaVersion;
    root["name"] = name;
    if (!description.empty()) root["description"] = description;
    root["duration"] = duration;
    root["looping"] = looping;
    root["seed"] = seed;
    root["time_scale"] = timeScale;
    root["rate_scale"] = rateScale;
    root["simulation_space"] = SpaceName(simulationSpace);

    json materialArray = json::array();
    for (const auto& material : materials) {
        json item;
        item["id"] = material.id;
        item["name"] = material.name.empty() ? material.id : material.name;
        item["kind"] = MaterialKindName(material.kind);
        if (material.kind == AssetMaterialKind::Texture) {
            item["texture"] = material.texture;
            item["role"] = RoleName(material.role);
        }
        item["emissive_intensity"] = material.emissiveIntensity;
        item["tint"] = ColorJson(material.tint);
        if (material.atlas) {
            json atlas;
            atlas["columns"] = material.atlas->columns;
            atlas["rows"] = material.atlas->rows;
            atlas["padding"] = material.atlas->padding;
            item["atlas"] = std::move(atlas);
        }
        materialArray.push_back(std::move(item));
    }
    root["materials"] = std::move(materialArray);

    json emitterArray = json::array();
    for (const auto& emitter : emitters) {
        json item;
        item["id"] = emitter.id;
        item["name"] = emitter.name.empty() ? emitter.id : emitter.name;
        item["enabled"] = emitter.enabled;
        item["material"] = emitter.material;
        item["start_delay"] = emitter.startDelay;
        item["duration"] = emitter.duration;
        item["capacity"] = emitter.capacity;
        item["atlas_frame"] = emitter.atlasFrame;
        json modules = json::array();
        for (const auto& module : emitter.modules) modules.push_back(ModuleJson(module));
        item["modules"] = std::move(modules);
        emitterArray.push_back(std::move(item));
    }
    root["emitters"] = std::move(emitterArray);

    if (!exposedParameters.empty()) {
        json parameters = json::array();
        for (const auto& parameter : exposedParameters) {
            json item;
            item["id"] = parameter.id;
            item["name"] = parameter.name.empty() ? parameter.id : parameter.name;
            item["target"] = ParameterTargetName(parameter.target);
            if (parameter.target != ExposedParameterTarget::Seed) {
                item["min_value"] = parameter.minValue;
                item["max_value"] = parameter.maxValue;
            }
            parameters.push_back(std::move(item));
        }
        root["exposed_parameters"] = std::move(parameters);
    }
    return root.dump(2) + "\n";
}

bool Asset::Save(std::string_view projectPath, std::string* error) const {
    std::string localError;
    if (!Validate(&localError)) {
        if (error) *error = localError;
        return false;
    }
    auto& vfs = VirtualFileSystem::Get();
    const auto canonical = vfs.CanonicalProjectReference(projectPath, &localError);
    if (canonical.empty()) {
        if (error) *error = "Could not resolve .vfx destination '" + std::string(projectPath) + "': " + localError;
        return false;
    }
    const auto text = ToJson();
    if (!vfs.WriteFile(canonical, text.data(), text.size())) {
        if (error) *error = "Could not write .vfx asset: " + canonical;
        return false;
    }
    if (error) error->clear();
    return true;
}

CompileResult Asset::Compile(bool checkTextureResources) const {
    std::string error;
    if (!Validate(&error)) return {nullptr, error};

    auto compiled = std::make_shared<CompiledEffect>();
    compiled->name = name;
    compiled->description = description;
    compiled->seed = seed;
    compiled->timeScale = timeScale;
    compiled->rateScale = rateScale;
    compiled->simulationSpace = simulationSpace;
    compiled->exposedParameters = exposedParameters;

    CompiledMaterial procedural;
    procedural.id = "procedural";
    procedural.name = "Procedural Soft Sprite";
    procedural.kind = AssetMaterialKind::Procedural;
    procedural.tint = glm::vec4(1.0f);
    compiled->materials.push_back(procedural);

    std::unordered_map<std::string, std::size_t> materialIndices;
    materialIndices["procedural"] = 0;
    auto& vfs = VirtualFileSystem::Get();
    for (std::size_t i = 0; i < materials.size(); ++i) {
        const auto& source = materials[i];
        CompiledMaterial material;
        material.id = source.id;
        material.name = source.name.empty() ? source.id : source.name;
        material.kind = source.kind;
        material.tint = source.tint;
        material.atlas = source.atlas;
        material.billboard.texture.role = source.kind == AssetMaterialKind::Texture ? source.role : MaterialTextureRole::Color;
        material.billboard.emissiveIntensity = source.emissiveIntensity;
        if (source.kind == AssetMaterialKind::Texture) {
            material.billboard.texture.path = source.texture;
            if (checkTextureResources) {
                std::string pathError;
                const auto canonical = vfs.CanonicalProjectReference(source.texture, &pathError);
                if (canonical.empty() || !vfs.Exists(canonical)) {
                    return {nullptr, MaterialPath(i, source) + ": texture '" + source.texture +
                            "' could not be resolved" + (pathError.empty() ? "" : ": " + pathError)};
                }
                material.billboard.texture.path = canonical;
            }
        }
        materialIndices[material.id] = compiled->materials.size();
        compiled->materials.push_back(std::move(material));
    }

    compiled->emitters.reserve(emitters.size());
    std::vector<EmitterDefinition> definitions;
    definitions.reserve(emitters.size());
    for (std::size_t i = 0; i < emitters.size(); ++i) {
        const auto& source = emitters[i];
        CompiledEmitter compiledEmitter;
        compiledEmitter.id = source.id;
        compiledEmitter.name = source.name.empty() ? source.id : source.name;
        compiledEmitter.enabled = source.enabled;
        compiledEmitter.materialId = source.material;
        compiledEmitter.materialIndex = materialIndices.at(source.material);
        compiledEmitter.atlasFrame = source.atlasFrame;
        compiledEmitter.capacity = source.capacity;

        EmitterDefinition definition;
        std::vector<std::pair<double, std::size_t>> bursts;
        if (source.enabled) {
            definition.capacity = source.capacity;
            definition.startDelay = source.startDelay;
            definition.emissionEnd = source.startDelay + source.duration;
            for (const auto& module : source.modules) {
                switch (module.type) {
                    case ModuleType::SpawnRate: definition.rate = module.rate; break;
                    case ModuleType::Burst: bursts.emplace_back(definition.startDelay + module.time, module.count); break;
                    case ModuleType::InitialPosition:
                        definition.positionMin = module.min;
                        definition.positionMax = module.max;
                        break;
                    case ModuleType::InitialVelocity:
                        definition.velocityMin = module.min;
                        definition.velocityMax = module.max;
                        break;
                    case ModuleType::Lifetime:
                        definition.lifetimeMin = module.minLifetime;
                        definition.lifetimeMax = module.maxLifetime;
                        break;
                    case ModuleType::Gravity: definition.gravity = module.acceleration; break;
                    case ModuleType::Drag: definition.linearDrag = module.drag; break;
                    case ModuleType::AngularVelocity: definition.angularVelocity = module.angularVelocity; break;
                    case ModuleType::SizeOverLife:
                        definition.startSize = module.startSize;
                        definition.endSize = module.endSize;
                        compiledEmitter.aspectRatio = module.aspectRatio;
                        break;
                    case ModuleType::ColorOverLife: definition.colorOverLife = module.colors; break;
                }
            }
            std::stable_sort(bursts.begin(), bursts.end(),
                [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });
            definition.bursts.reserve(bursts.size());
            for (const auto& [time, count] : bursts) definition.bursts.push_back({time, count});
            compiled->totalCapacity += source.capacity;
        } else {
            definition.capacity = 0;
            definition.startDelay = 0.0;
            definition.emissionEnd = 0.0;
            definition.rate = 0.0;
        }
        definitions.push_back(definition);
        compiled->emitters.push_back(std::move(compiledEmitter));
    }
    compiled->definition = std::make_shared<const EffectDefinition>(duration, looping, std::move(definitions));
    return {std::static_pointer_cast<const CompiledEffect>(compiled), {}};
}

struct Instance::Impl {
    Runtime* runtime = nullptr;
    std::shared_ptr<const CompiledEffect> effect;
    EffectHandle handle{};
    Drive drive = Drive::Automatic;
    InstanceTransform transform{};
    EffectParameters parameters{};
    std::unordered_map<std::string, double> exposedValues;
    std::vector<std::uint32_t> atlasFrames;
    std::vector<BillboardMaterialId> materialHandles;
    IRenderer* renderer = nullptr;
    bool bound = false;
    mutable std::vector<ParticleRenderData> snapshot;
    mutable std::vector<Billboard> sprites;

    void ReleaseMaterials() {
        if (bound && renderer) {
            for (auto handle : materialHandles)
                if (handle != 0) renderer->ReleaseBillboardMaterial(handle);
        }
        materialHandles.clear();
        renderer = nullptr;
        bound = false;
    }

    void ReleaseAll() {
        ReleaseMaterials();
        if (runtime && handle) runtime->Destroy(handle);
        handle = {};
        runtime = nullptr;
        effect.reset();
        parameters = {};
        transform = {};
        exposedValues.clear();
        atlasFrames.clear();
        snapshot.clear();
        snapshot.shrink_to_fit();
        sprites.clear();
        sprites.shrink_to_fit();
    }
};

Instance::Instance() : impl_(std::make_unique<Impl>()) {}
Instance::~Instance() {
    if (impl_) impl_->ReleaseAll();
}
Instance::Instance(Instance&&) noexcept = default;
Instance& Instance::operator=(Instance&& other) noexcept {
    if (this != &other) {
        if (impl_) impl_->ReleaseAll();
        impl_ = std::move(other.impl_);
    }
    return *this;
}

bool Instance::Initialize(Runtime& runtime, std::shared_ptr<const CompiledEffect> effect, Drive drive,
                          std::string* error) {
    if (!impl_) impl_ = std::make_unique<Impl>();
    if (!effect || !effect->definition) {
        if (error) *error = "Cannot initialize a Flux instance from an empty compiled effect";
        return false;
    }
    EffectParameters parameters{effect->seed, effect->timeScale, effect->rateScale, glm::vec3(0.0f)};
    const auto handle = runtime.Create(effect->definition, parameters, drive);
    if (!handle) {
        if (error) *error = "Flux rejected the compiled effect instance parameters";
        return false;
    }
    impl_->ReleaseAll();
    impl_->runtime = &runtime;
    impl_->effect = std::move(effect);
    impl_->handle = handle;
    impl_->drive = drive;
    impl_->transform = {};
    impl_->parameters = parameters;
    for (const auto& parameter : impl_->effect->exposedParameters)
        impl_->exposedValues[parameter.id] = DefaultForTarget(parameter.target, *impl_->effect);
    impl_->atlasFrames.reserve(impl_->effect->emitters.size());
    for (const auto& emitter : impl_->effect->emitters) impl_->atlasFrames.push_back(emitter.atlasFrame);
    if (error) error->clear();
    return true;
}

bool Instance::Valid() const {
    return impl_ && impl_->runtime && impl_->effect && static_cast<bool>(impl_->handle);
}

bool Instance::Release() {
    if (!impl_) return false;
    const bool wasValid = Valid();
    impl_->ReleaseAll();
    return wasValid;
}

bool Instance::Play() { return Valid() && impl_->runtime->Play(impl_->handle); }
bool Instance::Pause() { return Valid() && impl_->runtime->Pause(impl_->handle); }
bool Instance::Resume() { return Valid() && impl_->runtime->Resume(impl_->handle); }
bool Instance::Stop() { return Valid() && impl_->runtime->Stop(impl_->handle); }
bool Instance::Restart() { return Valid() && impl_->runtime->Restart(impl_->handle); }

bool Instance::Tick(unsigned ticks) {
    if (!Valid() || impl_->drive != Drive::Manual) return false;
    if (ticks == 0) return impl_->runtime->Tick(impl_->handle, 0);
    unsigned remaining = ticks;
    while (remaining != 0) {
        const unsigned batch = std::min(remaining, FixedStepClock::MaxTicks);
        if (!impl_->runtime->Tick(impl_->handle, batch)) return false;
        remaining -= batch;
        const auto status = impl_->runtime->Status(impl_->handle);
        if (!status || status->playback != Playback::Playing) break;
    }
    return true;
}

std::optional<EffectStatus> Instance::Status() const {
    if (!Valid()) return std::nullopt;
    return impl_->runtime->Status(impl_->handle);
}

EffectHandle Instance::Handle() const {
    return impl_ ? impl_->handle : EffectHandle{};
}

const std::shared_ptr<const CompiledEffect>& Instance::Effect() const {
    static const std::shared_ptr<const CompiledEffect> empty;
    return impl_ ? impl_->effect : empty;
}

bool Instance::SetTransform(const InstanceTransform& transform) {
    if (!Valid()) return false;
    if (!std::isfinite(transform.translation.x) || !std::isfinite(transform.translation.y) ||
        !std::isfinite(transform.translation.z)) return false;
    impl_->transform = transform;
    return true;
}

InstanceTransform Instance::Transform() const {
    return impl_ ? impl_->transform : InstanceTransform{};
}

bool Instance::SetParameter(std::string_view id, double value, std::string* error) {
    if (!Valid()) {
        if (error) *error = "Cannot set a parameter on an inactive instance";
        return false;
    }
    const auto* definition = FindExposed(*impl_->effect, id);
    if (!definition) {
        if (error) *error = "Unknown or unexposed parameter '" + std::string(id) + "'";
        return false;
    }
    EffectParameters next = impl_->parameters;
    std::string localError;
    if (!ApplyExposedValue(*definition, value, next, localError) ||
        !impl_->runtime->SetParameters(impl_->handle, next)) {
        if (error) *error = localError.empty() ? "Flux rejected the parameter value" : localError;
        return false;
    }
    impl_->parameters = next;
    impl_->exposedValues[definition->id] = value;
    if (error) error->clear();
    return true;
}

std::optional<double> Instance::Parameter(std::string_view id) const {
    if (!impl_) return std::nullopt;
    const auto it = impl_->exposedValues.find(std::string(id));
    if (it == impl_->exposedValues.end()) return std::nullopt;
    return it->second;
}

bool Instance::SetAtlasFrame(std::string_view emitterId, std::uint32_t frame, std::string* error) {
    if (!impl_ || !impl_->effect) {
        if (error) *error = "No compiled effect is active";
        return false;
    }
    const auto index = impl_->effect->FindEmitter(emitterId);
    if (!index || *index >= impl_->effect->emitters.size()) {
        if (error) *error = "Unknown emitter '" + std::string(emitterId) + "'";
        return false;
    }
    const auto& emitter = impl_->effect->emitters[*index];
    if (emitter.materialIndex >= impl_->effect->materials.size()) {
        if (error) *error = "Emitter '" + std::string(emitterId) + "' has an invalid material";
        return false;
    }
    const auto& material = impl_->effect->materials[emitter.materialIndex];
    if (frame >= material.FrameCount()) {
        if (error) *error = "Atlas frame " + std::to_string(frame) + " is outside material '" +
                            material.id + "' frame count " + std::to_string(material.FrameCount());
        return false;
    }
    if (impl_->atlasFrames.size() != impl_->effect->emitters.size())
        impl_->atlasFrames.resize(impl_->effect->emitters.size());
    impl_->atlasFrames[*index] = frame;
    if (error) error->clear();
    return true;
}

bool Instance::BindMaterials(IRenderer& renderer, std::string* error) {
    if (!Valid()) {
        if (error) *error = "Cannot bind materials to an inactive instance";
        return false;
    }
    std::vector<BillboardMaterialId> handles;
    std::string registrationError;
    if (!RegisterMaterialSet(renderer, *impl_->effect, handles, registrationError)) {
        if (error) *error = registrationError;
        return false;
    }
    if (impl_->bound && impl_->renderer) {
        for (auto handle : impl_->materialHandles)
            if (handle != 0) impl_->renderer->ReleaseBillboardMaterial(handle);
    }
    impl_->materialHandles = std::move(handles);
    impl_->renderer = &renderer;
    impl_->bound = true;
    if (error) error->clear();
    return true;
}

void Instance::ReleaseMaterials() {
    if (impl_) impl_->ReleaseMaterials();
}

bool Instance::MaterialsBound() const {
    return impl_ && impl_->bound;
}

bool Instance::ApplyAsset(std::shared_ptr<const CompiledEffect> effect, std::string* error) {
    if (!Valid() || !effect || !effect->definition) {
        if (error) *error = "Cannot apply an asset to an inactive instance or empty compiled effect";
        return false;
    }
    if (effect.get() == impl_->effect.get()) {
        if (error) error->clear();
        return true;
    }
    const auto& current = *impl_->effect;
    const auto& next = *effect;
    const bool bound = impl_->bound && impl_->renderer;
    std::vector<BillboardMaterialId> newHandles;
    std::vector<bool> newOwned;
    std::vector<bool> reusedOld;
    if (bound) {
        newHandles.assign(next.materials.size(), 0);
        newOwned.assign(next.materials.size(), false);
        reusedOld.assign(current.materials.size(), false);
        for (std::size_t ni = 0; ni < next.materials.size(); ++ni) {
            const auto& nextMaterial = next.materials[ni];
            if (nextMaterial.kind != AssetMaterialKind::Texture) continue;
            std::size_t matched = current.materials.size();
            for (std::size_t oi = 0; oi < current.materials.size(); ++oi) {
                const auto& oldMaterial = current.materials[oi];
                if (reusedOld[oi] || oi >= impl_->materialHandles.size() || impl_->materialHandles[oi] == 0)
                    continue;
                if (oldMaterial.id == nextMaterial.id && oldMaterial.kind == AssetMaterialKind::Texture &&
                    oldMaterial.billboard.texture.path == nextMaterial.billboard.texture.path &&
                    oldMaterial.billboard.texture.role == nextMaterial.billboard.texture.role &&
                    oldMaterial.billboard.emissiveIntensity == nextMaterial.billboard.emissiveIntensity) {
                    matched = oi;
                    break;
                }
            }
            if (matched != current.materials.size()) {
                newHandles[ni] = impl_->materialHandles[matched];
                reusedOld[matched] = true;
            } else {
                const auto result = impl_->renderer->RegisterBillboardMaterial(nextMaterial.billboard);
                if (!result) {
                    for (std::size_t i = 0; i < newHandles.size(); ++i)
                        if (newHandles[i] != 0 && newOwned[i]) impl_->renderer->ReleaseBillboardMaterial(newHandles[i]);
                    if (error) *error = "material '" + nextMaterial.id + "': " + result.error;
                    return false;
                }
                newHandles[ni] = result.id;
                newOwned[ni] = true;
            }
        }
    }
    auto rollbackNewMaterials = [&]() {
        if (!bound) return;
        for (std::size_t i = 0; i < newHandles.size(); ++i)
            if (newHandles[i] != 0 && newOwned[i]) impl_->renderer->ReleaseBillboardMaterial(newHandles[i]);
    };

    EffectParameters newParameters{next.seed, next.timeScale, next.rateScale, glm::vec3(0.0f)};
    std::unordered_map<std::string, double> newExposed;
    for (const auto& parameter : next.exposedParameters) {
        double value = DefaultForTarget(parameter.target, next);
        const auto oldDefinition = FindExposed(current, parameter.id);
        const auto oldValue = impl_->exposedValues.find(parameter.id);
        if (oldDefinition && oldValue != impl_->exposedValues.end() && oldDefinition->target == parameter.target) {
            EffectParameters trial = newParameters;
            std::string ignored;
            if (ApplyExposedValue(parameter, oldValue->second, trial, ignored)) {
                newParameters = trial;
                value = oldValue->second;
            }
        }
        newExposed[parameter.id] = value;
    }

    const bool compatible = CompatibleDefinitions(*current.definition, *next.definition);
    if (compatible) {
        if (!impl_->runtime->SetParameters(impl_->handle, newParameters)) {
            rollbackNewMaterials();
            if (error) *error = "Flux rejected the updated asset parameters";
            return false;
        }
        if (!impl_->runtime->ReplaceDefinition(impl_->handle, next.definition)) {
            impl_->runtime->SetParameters(impl_->handle, impl_->parameters);
            rollbackNewMaterials();
            if (error) *error = "Flux rejected the updated asset definition";
            return false;
        }
    } else {
        const auto newHandle = impl_->runtime->Create(next.definition, newParameters, impl_->drive);
        if (!newHandle) {
            rollbackNewMaterials();
            if (error) *error = "Could not create a Flux instance for the updated asset";
            return false;
        }
        const auto oldStatus = impl_->runtime->Status(impl_->handle);
        if (oldStatus && oldStatus->playback == Playback::Playing) {
            impl_->runtime->Play(newHandle);
        } else if (oldStatus && oldStatus->playback == Playback::Paused) {
            impl_->runtime->Play(newHandle);
            impl_->runtime->Pause(newHandle);
        }
        impl_->runtime->Destroy(impl_->handle);
        impl_->handle = newHandle;
    }

    if (bound) {
        for (std::size_t i = 0; i < current.materials.size(); ++i) {
            if (!reusedOld[i] && i < impl_->materialHandles.size() && impl_->materialHandles[i] != 0)
                impl_->renderer->ReleaseBillboardMaterial(impl_->materialHandles[i]);
        }
        impl_->materialHandles = std::move(newHandles);
    } else {
        impl_->materialHandles.clear();
    }
    impl_->effect = std::move(effect);
    impl_->parameters = newParameters;
    impl_->exposedValues = std::move(newExposed);
    impl_->atlasFrames.clear();
    for (const auto& emitter : impl_->effect->emitters) impl_->atlasFrames.push_back(emitter.atlasFrame);
    impl_->snapshot.clear();
    impl_->sprites.clear();
    if (error) error->clear();
    return true;
}

void Instance::GatherBillboards(BillboardSink& sink) const {
    if (!Valid()) return;
    const auto total = impl_->runtime->Extract(impl_->handle, nullptr, 0).total;
    if (total == 0) return;
    impl_->snapshot.resize(total);
    const auto extracted = impl_->runtime->Extract(impl_->handle, impl_->snapshot.data(), impl_->snapshot.size());
    if (extracted.written == 0) return;
    impl_->sprites.resize(extracted.written);
    std::size_t count = 0;
    for (std::size_t i = 0; i < extracted.written; ++i) {
        const auto& particle = impl_->snapshot[i];
        if (particle.emitter >= impl_->effect->emitters.size()) continue;
        const auto& emitter = impl_->effect->emitters[particle.emitter];
        if (emitter.materialIndex >= impl_->effect->materials.size()) continue;
        const auto& material = impl_->effect->materials[emitter.materialIndex];

        BillboardMaterialId handle = 0;
        if (material.kind == AssetMaterialKind::Texture) {
            if (!impl_->bound || emitter.materialIndex >= impl_->materialHandles.size()) continue;
            handle = impl_->materialHandles[emitter.materialIndex];
            if (handle == 0) continue;
        }
        if (!std::isfinite(particle.position.x) || !std::isfinite(particle.position.y) ||
            !std::isfinite(particle.position.z) || !std::isfinite(particle.size) || particle.size <= 0.0f ||
            !std::isfinite(particle.rotation)) continue;
        const float width = particle.size * emitter.aspectRatio;
        if (!std::isfinite(width) || width <= 0.0f) continue;

        glm::vec4 color = particle.color * material.tint;
        if (material.kind == AssetMaterialKind::Procedural) {
            color.r *= material.billboard.emissiveIntensity;
            color.g *= material.billboard.emissiveIntensity;
            color.b *= material.billboard.emissiveIntensity;
        }
        const glm::dvec3 origin = impl_->effect->simulationSpace == SimulationSpace::Local
            ? impl_->transform.translation : glm::dvec3(0.0);
        const std::uint32_t frame = particle.emitter < impl_->atlasFrames.size()
            ? impl_->atlasFrames[particle.emitter] : emitter.atlasFrame;
        impl_->sprites[count++] = {
            origin + glm::dvec3(particle.position),
            {width, particle.size},
            particle.rotation,
            color,
            handle,
            material.UvRect(frame)
        };
    }
    if (count != 0) sink.Submit(impl_->sprites.data(), count);
}

} // namespace Crescendo::Flux

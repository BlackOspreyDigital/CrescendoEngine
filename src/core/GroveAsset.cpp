#include <crescendo/Grove.hpp>
#include "IO/VirtualFileSystem.hpp"
#include "deps/json/json.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <initializer_list>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Crescendo::Grove {
namespace {

using Json = nlohmann::json;
using OrderedJson = nlohmann::ordered_json;

constexpr uint32_t MaxPlacementCount = 32;

bool HasSuffix(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

bool IsIdChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-';
}

std::string_view Location(std::string_view path) {
    return path.empty() ? "$" : path;
}

bool Fail(std::string& error, std::string_view path, std::string_view message) {
    error = std::string(Location(path)) + ": ";
    error += message;
    return false;
}

void AppendField(std::string& path, std::string_view field) {
    if (!field.empty() && std::all_of(field.begin(), field.end(), IsIdChar)) {
        if (!path.empty()) path += '.';
        path += field;
    } else {
        path += '[';
        path += Json(field).dump();
        path += ']';
    }
}

std::string FieldPath(std::string_view parent, std::string_view field) {
    std::string path(parent);
    AppendField(path, field);
    return path;
}

void AppendIndex(std::string& path, std::size_t index) {
    path += '[';
    path += std::to_string(index);
    path += ']';
}

std::string IndexPath(std::string_view parent, std::size_t index) {
    std::string path(parent);
    AppendIndex(path, index);
    return path;
}

std::string RulePath(std::string_view partPath, std::size_t index) {
    return IndexPath(FieldPath(partPath, "attachments"), index);
}

struct InvalidJson {
    std::string path;
    const char* message;
};

// The JSON DOM would otherwise silently keep the last occurrence of a key.
class JsonKeys {
    struct Scope {
        std::unordered_set<std::string> keys;
        const std::string* key = nullptr;
        std::size_t index = 0;
    };

    std::deque<Scope> scopes;

    void CompleteValue() {
        if (!scopes.empty() && !scopes.back().key) ++scopes.back().index;
    }

public:
    std::string Path() const {
        std::string path;
        for (const auto& scope : scopes) {
            if (scope.key) AppendField(path, *scope.key);
            else AppendIndex(path, scope.index);
        }
        return path;
    }

    bool Event(Json::parse_event_t event, const Json& value) {
        switch (event) {
        case Json::parse_event_t::object_start:
        case Json::parse_event_t::array_start:
            if (scopes.size() == 12) throw InvalidJson{Path(), "JSON nesting exceeds the .tree limit"};
            scopes.emplace_back();
            break;
        case Json::parse_event_t::key: {
            auto& scope = scopes.back();
            const auto [key, inserted] = scope.keys.insert(value.get_ref<const std::string&>());
            scope.key = &*key;
            if (!inserted) throw InvalidJson{Path(), "duplicate field"};
            break;
        }
        case Json::parse_event_t::object_end:
        case Json::parse_event_t::array_end:
            scopes.pop_back();
            CompleteValue();
            break;
        case Json::parse_event_t::value:
            CompleteValue();
            break;
        }
        return true;
    }
};

bool ReadObject(const Json& value, std::string_view path,
                std::initializer_list<std::string_view> required,
                std::initializer_list<std::string_view> optional, std::string& error) {
    if (!value.is_object()) return Fail(error, path, "expected an object");
    for (auto it = value.begin(); it != value.end(); ++it) {
        if (std::find(required.begin(), required.end(), it.key()) == required.end() &&
            std::find(optional.begin(), optional.end(), it.key()) == optional.end()) {
            return Fail(error, FieldPath(path, it.key()), "unknown field");
        }
    }
    for (const auto field : required) {
        if (!value.contains(field)) return Fail(error, FieldPath(path, field), "required field is missing");
    }
    return true;
}

bool ValidateSize(std::size_t size, std::size_t min, std::size_t max, std::string_view path,
                  std::string& error) {
    if (size >= min && size <= max) return true;
    if (min == max) return Fail(error, path, "expected exactly " + std::to_string(min) + " elements");
    return Fail(error, path, "expected " + std::to_string(min) + " to " + std::to_string(max) + " elements");
}

bool ReadArray(const Json& value, std::size_t min, std::size_t max, std::string_view path,
               std::string& error) {
    if (!value.is_array()) return Fail(error, path, "expected an array");
    return ValidateSize(value.size(), min, max, path, error);
}

bool ReadString(Json& value, std::string_view path, std::string& result, std::string& error) {
    if (!value.is_string()) return Fail(error, path, "expected a string");
    result = std::move(value.get_ref<std::string&>());
    return true;
}

template <typename T>
bool ReadUint(const Json& value, std::string_view path, T& result, std::string& error) {
    if (!value.is_number_unsigned() || value.get<uint64_t>() > std::numeric_limits<T>::max()) {
        return Fail(error, path, "expected an unsigned " + std::to_string(std::numeric_limits<T>::digits) +
                                 "-bit JSON integer");
    }
    result = static_cast<T>(value.get<uint64_t>());
    return true;
}

bool ReadNumber(const Json& value, std::string_view path, double& result, std::string& error) {
    if (!value.is_number()) return Fail(error, path, "expected a number");
    result = value.get<double>();
    return true;
}

bool ReadRange(const Json& value, std::string_view path, Range& range, std::string& error) {
    return ReadArray(value, 2, 2, path, error) &&
           ReadNumber(value[0], IndexPath(path, 0), range.min, error) &&
           ReadNumber(value[1], IndexPath(path, 1), range.max, error);
}

bool ParseRule(Json& value, const std::string& path, Attachment& rule, std::string& error) {
    if (!ReadObject(value, path, {"id", "part"}, {"socket", "placement", "scale"}, error) ||
        !ReadString(value["id"], path + ".id", rule.id, error) ||
        !ReadString(value["part"], path + ".part", rule.part, error)) return false;

    const auto socket = value.find("socket");
    const auto placement = value.find("placement");
    if (socket != value.end() && placement != value.end())
        return Fail(error, path + ".placement", "cannot combine placement with socket");
    if (socket != value.end()) {
        if (!ReadString(*socket, path + ".socket", rule.socket, error)) return false;
        if (rule.socket.empty()) return Fail(error, path + ".socket", "socket name is required");
    } else if (placement != value.end()) {
        const auto placementPath = path + ".placement";
        if (!ReadObject(*placement, placementPath, {"count", "distance", "tilt_degrees"}, {}, error)) return false;
        const auto& count = (*placement)["count"];
        const auto countPath = placementPath + ".count";
        if (!ReadArray(count, 2, 2, countPath, error) ||
            !ReadUint(count[0], countPath + "[0]", rule.minCount, error) ||
            !ReadUint(count[1], countPath + "[1]", rule.maxCount, error) ||
            !ReadRange((*placement)["distance"], placementPath + ".distance", rule.distance, error) ||
            !ReadRange((*placement)["tilt_degrees"], placementPath + ".tilt_degrees", rule.tiltDegrees, error))
            return false;
    } else {
        return Fail(error, path, "exactly one of socket and placement is required");
    }

    const auto scale = value.find("scale");
    return scale == value.end() || ReadRange(*scale, path + ".scale", rule.scale, error);
}

bool ParsePart(Json& value, const std::string& path, Part& part, std::string& error) {
    if (!ReadObject(value, path, {"id", "lods"}, {"attachments", "variant_lods"}, error) ||
        !ReadString(value["id"], path + ".id", part.id, error)) return false;
    auto& lods = value["lods"];
    const auto lodPath = path + ".lods";
    if (!ReadArray(lods, 1, MaxTreeLods, lodPath, error)) return false;
    part.lods.resize(lods.size());
    for (std::size_t i = 0; i < lods.size(); ++i) {
        if (!ReadString(lods[i], IndexPath(lodPath, i), part.lods[i], error)) return false;
    }
    const auto variantLods = value.find("variant_lods");
    if (variantLods != value.end()) {
        const auto variantPath = path + ".variant_lods";
        if (!ReadArray(*variantLods, 1, MaxTreeVariants, variantPath, error)) return false;
        part.variantLods.resize(variantLods->size());
        for (std::size_t v = 0; v < variantLods->size(); ++v) {
            const auto innerPath = IndexPath(variantPath, v);
            auto& lods = part.variantLods[v];
            if (!ReadArray((*variantLods)[v], 1, MaxTreeLods, innerPath, error)) return false;
            lods.resize((*variantLods)[v].size());
            for (std::size_t i = 0; i < lods.size(); ++i) {
                if (!ReadString((*variantLods)[v][i], IndexPath(innerPath, i), lods[i], error)) return false;
            }
        }
    }
    const auto attachments = value.find("attachments");
    if (attachments == value.end()) return true;
    if (!ReadArray(*attachments, 0, MaxTreeRulesPerPart, path + ".attachments", error)) return false;
    part.attachments.resize(attachments->size());
    for (std::size_t i = 0; i < attachments->size(); ++i) {
        if (!ParseRule((*attachments)[i], RulePath(path, i), part.attachments[i], error)) return false;
    }
    return true;
}

bool ParseAsset(Json& value, TreeAsset& asset, std::string& error) {
    if (!ReadObject(value, {}, {"schema_version", "id", "seed", "variants", "root", "parts"}, {"collision", "wind_stiffness", "cast_shadows"}, error) ||
        !ReadUint(value["schema_version"], "schema_version", asset.schemaVersion, error)) return false;
    if (asset.schemaVersion != TreeSchemaVersion) return Fail(error, "schema_version", "unsupported schema version");
    if (!ReadString(value["id"], "id", asset.id, error) ||
        !ReadUint(value["seed"], "seed", asset.seed, error) ||
        !ReadUint(value["variants"], "variants", asset.variants, error) ||
        !ReadString(value["root"], "root", asset.root, error)) return false;

    auto& parts = value["parts"];
    if (!ReadArray(parts, 1, MaxTreeParts, "parts", error)) return false;
    asset.parts.resize(parts.size());
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (!ParsePart(parts[i], IndexPath("parts", i), asset.parts[i], error)) return false;
    }
    const auto stiffness = value.find("wind_stiffness");
    if (stiffness != value.end()) {
        double parsed = asset.windStiffness;
        if (!ReadNumber(*stiffness, "wind_stiffness", parsed, error)) return false;
        asset.windStiffness = static_cast<float>(parsed);
    }
    const auto castShadows = value.find("cast_shadows");
    if (castShadows != value.end()) {
        if (!castShadows->is_boolean()) return Fail(error, "cast_shadows", "expected a boolean");
        asset.castShadows = castShadows->get<bool>();
    }
    const auto collision = value.find("collision");
    if (collision == value.end()) return true;
    auto& capsule = asset.collision.emplace();
    return ReadObject(*collision, "collision", {"radius", "height"}, {}, error) &&
           ReadNumber((*collision)["radius"], "collision.radius", capsule.radius, error) &&
           ReadNumber((*collision)["height"], "collision.height", capsule.height, error);
}

bool ValidateId(std::string_view id, std::string_view path, std::string& error) {
    if (!id.empty() && id.size() <= 64 && std::all_of(id.begin(), id.end(), IsIdChar)) return true;
    return Fail(error, path, "expected 1 to 64 ASCII letters, digits, '_' or '-'");
}

bool ValidateSocket(std::string_view socket, std::string_view path, std::string& error) {
    constexpr std::string_view prefix = "socket_";
    if (socket.rfind(prefix, 0) == 0 && socket.size() > prefix.size() &&
        std::all_of(socket.begin() + prefix.size(), socket.end(), [](char c) { return IsIdChar(c) || c == '.'; }))
        return true;
    return Fail(error, path, "expected 'socket_' followed by ASCII letters, digits, '_', '-' or '.'");
}

bool ValidateModelPath(std::string_view model, std::string_view path, std::string& error) {
    constexpr std::string_view project = "project://";
    if (model.rfind(project, 0) == 0) model.remove_prefix(project.size());
    if (model.empty() || model.front() == '/' || model.find_first_of("\\:<>\"|?*") != std::string_view::npos ||
        std::any_of(model.begin(), model.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; })) {
        return Fail(error, path, "expected a portable project-relative path or project:// URI");
    }
    if (!HasSuffix(model, ".gltf") && !HasSuffix(model, ".glb"))
        return Fail(error, path, "expected a .gltf or .glb path");
    for (std::size_t start = 0; start < model.size();) {
        const auto slash = model.find('/', start);
        const auto segment = model.substr(start, slash == std::string_view::npos ? slash : slash - start);
        if (segment.empty() || segment.back() == '.' || segment.back() == ' ')
            return Fail(error, path, "path segments must be nonempty and cannot end with a dot or space");
        if (slash == std::string_view::npos) break;
        start = slash + 1;
    }
    return true;
}

bool ValidateRange(const Range& range, double min, double max, std::string_view path, std::string& error) {
    const auto badValue = [&](std::size_t index) {
        return Fail(error, IndexPath(path, index), "expected a finite number in [" + std::to_string(min) +
                                                  ", " + std::to_string(max) + "]");
    };
    if (!(range.min >= min && range.min <= max)) return badValue(0);
    if (!(range.max >= min && range.max <= max)) return badValue(1);
    if (range.min > range.max) return Fail(error, path, "minimum cannot exceed maximum");
    return true;
}

bool ValidateRule(const Attachment& rule, const std::string& path, std::string& error) {
    if (!ValidateId(rule.id, path + ".id", error) || !ValidateId(rule.part, path + ".part", error)) return false;
    if (rule.socket.empty()) {
        if (rule.minCount > MaxPlacementCount)
            return Fail(error, path + ".placement.count[0]", "expected an integer in [0, 32]");
        if (rule.maxCount == 0 || rule.maxCount > MaxPlacementCount)
            return Fail(error, path + ".placement.count[1]", "expected an integer in [1, 32]");
        if (rule.minCount > rule.maxCount)
            return Fail(error, path + ".placement.count", "minimum cannot exceed maximum");
        if (!ValidateRange(rule.distance, 0.0, 1000.0, path + ".placement.distance", error) ||
            !ValidateRange(rule.tiltDegrees, 0.0, 180.0, path + ".placement.tilt_degrees", error)) return false;
    } else {
        if (!ValidateSocket(rule.socket, path + ".socket", error)) return false;
        if (rule.minCount != 1 || rule.maxCount != 1 || rule.distance.min != 0.0 || rule.distance.max != 0.0 ||
            rule.tiltDegrees.min != 0.0 || rule.tiltDegrees.max != 0.0) {
            return Fail(error, path + ".placement", "socket rules must leave count, distance and tilt_degrees at their defaults");
        }
    }
    return ValidateRange(rule.scale, 0.0625, 4.0, path + ".scale", error);
}

using PartIds = std::unordered_map<std::string_view, std::size_t>;

bool ValidateGraph(const TreeAsset& asset, const PartIds& partIds, std::size_t root, std::string& error) {
    enum class State { Unvisited, Active, Complete };
    struct Limits {
        State state = State::Unvisited;
        uint32_t depth = 1;
        uint32_t instances = 1;
    };
    std::array<Limits, MaxTreeParts> limits;
    // Memoize each subtree's maximum height and expanded size; shared children still count per rule.
    const auto visit = [&](const auto& self, std::size_t index) -> bool {
        auto& current = limits[index];
        current.state = State::Active;
        const auto& rules = asset.parts[index].attachments;
        for (std::size_t i = 0; i < rules.size(); ++i) {
            const auto& rule = rules[i];
            const auto childIndex = partIds.find(rule.part)->second;
            const auto& child = limits[childIndex];
            const auto path = [&] { return RulePath(IndexPath("parts", index), i) + ".part"; };
            if (child.state == State::Active) return Fail(error, path(), "attachment cycle through '" + rule.part + "'");
            if (child.state == State::Unvisited && !self(self, childIndex)) return false;
            if (child.depth >= MaxTreeDepth)
                return Fail(error, path(), "tree exceeds maximum depth of " + std::to_string(MaxTreeDepth));
            current.depth = std::max(current.depth, 1 + child.depth);
            current.instances += rule.maxCount * child.instances;
            if (current.instances > MaxTreePartsPerVariant)
                return Fail(error, path(), "tree exceeds maximum instance count of " + std::to_string(MaxTreePartsPerVariant));
        }
        current.state = State::Complete;
        return true;
    };
    if (!visit(visit, root)) return false;
    for (std::size_t i = 0; i < asset.parts.size(); ++i) {
        if (limits[i].state == State::Unvisited)
            return Fail(error, IndexPath("parts", i) + ".id", "part '" + asset.parts[i].id + "' is not reachable from root");
    }
    return true;
}

bool ValidateAsset(const TreeAsset& asset, std::string& error) {
    if (asset.schemaVersion != TreeSchemaVersion) return Fail(error, "schema_version", "unsupported schema version");
    if (!ValidateId(asset.id, "id", error) || !ValidateId(asset.root, "root", error)) return false;
    if (asset.variants == 0 || asset.variants > MaxTreeVariants)
        return Fail(error, "variants", "expected an integer in [1, " + std::to_string(MaxTreeVariants) + "]");
    if (!(asset.windStiffness >= 0.25f && asset.windStiffness <= 2.0f))
        return Fail(error, "wind_stiffness", "expected a finite multiplier in [0.25, 2.0]");
    if (asset.collision) {
        const auto& capsule = *asset.collision;
        if (!(capsule.radius > 0.0 && capsule.radius <= 1000.0))
            return Fail(error, "collision.radius", "expected a finite radius greater than 0 and at most 1000");
        if (!(capsule.height >= 2.0 * capsule.radius && capsule.height <= 1000.0))
            return Fail(error, "collision.height", "full height must be at least twice the radius and at most 1000");
    }
    if (!ValidateSize(asset.parts.size(), 1, MaxTreeParts, "parts", error)) return false;

    PartIds partIds;
    partIds.reserve(asset.parts.size());
    for (std::size_t i = 0; i < asset.parts.size(); ++i) {
        const auto& part = asset.parts[i];
        const auto path = IndexPath("parts", i) + ".id";
        if (!ValidateId(part.id, path, error)) return false;
        if (!partIds.emplace(part.id, i).second) return Fail(error, path, "duplicate part id '" + part.id + "'");
    }
    const auto root = partIds.find(asset.root);
    if (root == partIds.end()) return Fail(error, "root", "unknown part '" + asset.root + "'");

    for (std::size_t i = 0; i < asset.parts.size(); ++i) {
        const auto& part = asset.parts[i];
        const auto path = IndexPath("parts", i);
        const auto lodPath = path + ".lods";
        if (!ValidateSize(part.lods.size(), 1, MaxTreeLods, lodPath, error) ||
            !ValidateSize(part.attachments.size(), 0, MaxTreeRulesPerPart, path + ".attachments", error)) return false;
        for (std::size_t j = 0; j < part.lods.size(); ++j) {
            if (!ValidateModelPath(part.lods[j], IndexPath(lodPath, j), error)) return false;
        }
        if (!part.variantLods.empty()) {
            if (part.variantLods.size() != asset.variants)
                return Fail(error, path + ".variant_lods", "variant_lods must contain exactly one entry per variant");
            for (std::size_t v = 0; v < part.variantLods.size(); ++v) {
                const auto variantPath = path + ".variant_lods[" + std::to_string(v) + "]";
                if (!ValidateSize(part.variantLods[v].size(), 1, MaxTreeLods, variantPath, error)) return false;
                for (std::size_t j = 0; j < part.variantLods[v].size(); ++j) {
                    if (!ValidateModelPath(part.variantLods[v][j], variantPath + "[" + std::to_string(j) + "]", error))
                        return false;
                }
            }
        }
        std::unordered_set<std::string_view> ruleIds;
        std::unordered_set<std::string_view> sockets;
        for (std::size_t j = 0; j < part.attachments.size(); ++j) {
            const auto& rule = part.attachments[j];
            const auto rulePath = RulePath(path, j);
            if (!ValidateRule(rule, rulePath, error)) return false;
            if (!ruleIds.insert(rule.id).second) return Fail(error, rulePath + ".id", "duplicate rule id '" + rule.id + "'");
            if (!rule.socket.empty() && !sockets.insert(rule.socket).second)
                return Fail(error, rulePath + ".socket", "socket '" + rule.socket + "' is already used on this part");
            if (partIds.find(rule.part) == partIds.end())
                return Fail(error, rulePath + ".part", "unknown part '" + rule.part + "'");
        }
    }
    return ValidateGraph(asset, partIds, root->second, error);
}

std::string ResolveTreePath(std::string_view path, std::string& error) {
    auto canonical = VirtualFileSystem::Get().CanonicalProjectReference(path, &error);
    if (!canonical.empty() && !HasSuffix(canonical, ".tree")) {
        error = "expected a .tree project path";
        canonical.clear();
    }
    return canonical;
}

template <typename T>
std::vector<const T*> IdOrder(const std::vector<T>& values) {
    std::vector<const T*> order;
    order.reserve(values.size());
    for (const auto& value : values) order.push_back(&value);
    std::sort(order.begin(), order.end(), [](const T* a, const T* b) { return a->id < b->id; });
    return order;
}

OrderedJson RangeJson(const Range& range) {
    return OrderedJson::array({range.min, range.max});
}

} // namespace

bool TreeAsset::Validate(std::string* error) const {
    std::string localError;
    const bool valid = ValidateAsset(*this, localError);
    if (error) *error = std::move(localError);
    return valid;
}

TreeAssetResult TreeAsset::Parse(std::string_view jsonText) {
    if (jsonText.size() > MaxTreeFileBytes)
        return {std::nullopt, ".tree JSON exceeds " + std::to_string(MaxTreeFileBytes) + " bytes"};
    if (const auto nul = jsonText.find('\0'); nul != std::string_view::npos)
        return {std::nullopt, "Malformed .tree JSON: NUL at byte " + std::to_string(nul + 1)};

    JsonKeys keys;
    Json document;
    try {
        document = Json::parse(jsonText.begin(), jsonText.end(),
                               [&](int, Json::parse_event_t event, Json& value) { return keys.Event(event, value); });
    } catch (const InvalidJson& invalid) {
        return {std::nullopt, invalid.path + ": " + invalid.message};
    } catch (const Json::exception& exception) {
        return {std::nullopt, "Malformed .tree JSON at " + std::string(Location(keys.Path())) + ": " + exception.what()};
    }
    TreeAsset asset;
    std::string error;
    if (!ParseAsset(document, asset, error) || !ValidateAsset(asset, error)) return {std::nullopt, std::move(error)};
    return {std::move(asset), {}};
}

std::string TreeAsset::ToJson() const {
    OrderedJson document = {{"schema_version", schemaVersion}, {"id", id}, {"seed", seed},
                            {"variants", variants}, {"root", root}};
    auto partArray = OrderedJson::array();
        for (const auto* part : IdOrder(parts)) {
            OrderedJson value = {{"id", part->id}, {"lods", part->lods}};
            if (!part->variantLods.empty()) value["variant_lods"] = part->variantLods;
        if (!part->attachments.empty()) {
            auto rules = OrderedJson::array();
            for (const auto* rule : IdOrder(part->attachments)) {
                OrderedJson item = {{"id", rule->id}, {"part", rule->part}};
                if (!rule->socket.empty()) {
                    item["socket"] = rule->socket;
                } else {
                    item["placement"] = {{"count", OrderedJson::array({rule->minCount, rule->maxCount})},
                                         {"distance", RangeJson(rule->distance)},
                                         {"tilt_degrees", RangeJson(rule->tiltDegrees)}};
                }
                if (rule->scale.min != 1.0 || rule->scale.max != 1.0) item["scale"] = RangeJson(rule->scale);
                rules.push_back(std::move(item));
            }
            value["attachments"] = std::move(rules);
        }
        partArray.push_back(std::move(value));
    }
    document["parts"] = std::move(partArray);
    if (windStiffness != 1.0f) document["wind_stiffness"] = windStiffness;
    if (!castShadows) document["cast_shadows"] = false;
    if (collision) document["collision"] = {{"radius", collision->radius}, {"height", collision->height}};
    return document.dump(2) + '\n';
}

TreeAssetResult TreeAsset::Load(std::string_view projectPath) {
    auto& vfs = VirtualFileSystem::Get();
    std::string error;
    const auto canonical = ResolveTreePath(projectPath, error);
    if (canonical.empty())
        return {std::nullopt, "Could not resolve .tree asset '" + std::string(projectPath) + "': " + error};
    const auto size = vfs.FileSize(canonical);
    if (!size) return {std::nullopt, "Tree asset not found: " + canonical};
    if (*size == 0) return {std::nullopt, "Tree asset is empty: " + canonical};
    if (*size > MaxTreeFileBytes)
        return {std::nullopt, "Tree asset exceeds " + std::to_string(MaxTreeFileBytes) + " bytes: " + canonical};
    const auto bytes = vfs.ReadFile(canonical);
    if (bytes.size() != *size) return {std::nullopt, "Could not read complete .tree asset: " + canonical};
    auto result = Parse(std::string_view(bytes.data(), bytes.size()));
    if (!result) return {std::nullopt, "In .tree asset '" + canonical + "': " + result.error};

    auto& parts = result.asset->parts;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        auto& lods = parts[i].lods;
        for (std::size_t j = 0; j < lods.size(); ++j) {
            auto model = vfs.CanonicalProjectReference(lods[j], &error);
            if (model.empty() || !vfs.FileSize(model)) {
                const auto path = IndexPath(IndexPath("parts", i) + ".lods", j);
                return {std::nullopt, path + ": source model '" + lods[j] + "' could not be resolved" +
                                      (error.empty() ? "" : ": " + error)};
            }
            lods[j] = std::move(model);
        }
        for (std::size_t v = 0; v < parts[i].variantLods.size(); ++v) {
            auto& variant = parts[i].variantLods[v];
            for (std::size_t j = 0; j < variant.size(); ++j) {
                auto model = vfs.CanonicalProjectReference(variant[j], &error);
                if (model.empty() || !vfs.FileSize(model)) {
                    const auto path = IndexPath(IndexPath("parts", i) + ".variant_lods[" + std::to_string(v) + "]", j);
                    return {std::nullopt, path + ": source model '" + variant[j] + "' could not be resolved" +
                                          (error.empty() ? "" : ": " + error)};
                }
                variant[j] = std::move(model);
            }
        }
    }
    return result;
}

bool TreeAsset::Save(std::string_view projectPath, std::string* error) const {
    std::string localError;
    const auto failure = [&](std::string message) {
        if (error) *error = std::move(message);
        return false;
    };
    if (!ValidateAsset(*this, localError)) return failure(std::move(localError));
    const auto canonical = ResolveTreePath(projectPath, localError);
    if (canonical.empty())
        return failure("Could not resolve .tree destination '" + std::string(projectPath) + "': " + localError);

    std::string text;
    try {
        text = ToJson();
    } catch (const Json::exception& exception) {
        return failure(std::string("Could not encode .tree asset: ") + exception.what());
    }
    if (text.size() > MaxTreeFileBytes)
        return failure("Tree asset exceeds " + std::to_string(MaxTreeFileBytes) + " bytes: " + canonical);
    if (!VirtualFileSystem::Get().WriteFile(canonical, text.data(), text.size()))
        return failure("Could not write .tree asset: " + canonical);
    if (error) error->clear();
    return true;
}

} // namespace Crescendo::Grove

#include <crescendo/Grove.hpp>
#include <crescendo/VirtualFileSystem.hpp>
#include "modules/gltf/GroveModel.hpp"

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <limits>
#include <map>
#include <utility>

namespace Crescendo::Grove {
namespace {

// SplitMix64 finalizer and FNV-1a identifier encoding. These are generator-v1
// constants, independent of std::hash, traversal order and random distributions.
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

class Random {
public:
    explicit Random(uint64_t seed) : state(seed) {}

    uint64_t Next() { return Mix(state += 0x9e3779b97f4a7c15ULL); }
    uint32_t Count(uint32_t min, uint32_t max) {
        return min + static_cast<uint32_t>(((Next() >> 32) * (max - min + 1)) >> 32);
    }
    double Within(Range range) {
        return range.min + (range.max - range.min) * ((Next() >> 11) * 0x1p-53);
    }

private:
    uint64_t state;
};

struct Counts {
    std::size_t vertices = 0;
    std::size_t indices = 0;
    std::size_t draws = 0;

    bool Add(std::size_t vertexCount, std::size_t indexCount, std::size_t drawCount) {
        if (vertexCount > MaxPreparedVertices - vertices || indexCount > MaxPreparedIndices - indices ||
            drawCount > MaxPreparedDraws - draws) return false;
        vertices += vertexCount;
        indices += indexCount;
        draws += drawCount;
        return true;
    }
};

struct Model {
    SourceModel source;
    std::vector<uint32_t> references; // Indexed by SourceModel::geometry.
};

struct Geometry {
    const SourceGeometry* source;
    uint32_t material;
};

struct PartPlan;
struct Rule {
    const Attachment* settings;
    const PartPlan* child;
    const glm::dmat4* socket;
    uint64_t key;
};

struct PartPlan {
    const Part* settings;
    uint32_t index = 0;
    std::vector<const Model*> lods;
    std::vector<std::vector<const Model*>> variantLods;
    std::vector<Rule> rules;
};

void Place(const PartPlan& plan, const glm::dmat4& partToTree, uint64_t key, int32_t parent,
           std::vector<PartPlacement>& instances) {
    const auto index = static_cast<int32_t>(instances.size());
    instances.push_back({plan.index, parent, partToTree});
    const bool root = parent == -1;
    const glm::dvec3 axis = root ? glm::dvec3(0, 0, 1) : glm::dvec3(0, 1, 0);
    for (const Rule& rule : plan.rules) {
        const Attachment& settings = *rule.settings;
        const uint64_t ruleSeed = Mix(key ^ rule.key);
        if (rule.socket) {
            Random random(ruleSeed);
            glm::dmat4 local = *rule.socket;
            const double scale = random.Within(settings.scale);
            for (int i = 0; i < 3; ++i) local[i] *= scale;
            Place(*rule.child, partToTree * local, ruleSeed, index, instances);
            continue;
        }

        Random layout(ruleSeed);
        const uint32_t count = layout.Count(settings.minCount, settings.maxCount);
        const double phase = layout.Within({0.0, glm::two_pi<double>()});
        for (uint32_t i = 0; i < count; ++i) {
            const uint64_t childSeed = Mix(ruleSeed ^ Mix(uint64_t(i) + 1));
            Random random(childSeed);
            const double distance = random.Within(settings.distance);
            const double tilt = glm::radians(random.Within(settings.tiltDegrees));
            const double scale = random.Within(settings.scale);
            const double angle = phase + glm::two_pi<double>() * i / count;
            const glm::dvec3 radial(std::cos(angle), root ? std::sin(angle) : 0.0,
                                    root ? 0.0 : -std::sin(angle));
            const glm::dvec3 x = glm::cross(radial, axis);
            const glm::dvec3 y = std::cos(tilt) * axis + std::sin(tilt) * radial;
            const glm::dvec3 z = glm::cross(x, y);
            const glm::dmat4 local{glm::dvec4(x * scale, 0.0), glm::dvec4(y * scale, 0.0),
                                   glm::dvec4(z * scale, 0.0), glm::dvec4(axis * distance, 1.0)};
            Place(*rule.child, partToTree * local, childSeed, index, instances);
        }
    }
}

bool BakeLod(const std::vector<PartPlacement>& instances, std::size_t tier, uint32_t variant,
             const std::vector<const PartPlan*>& parts, const std::vector<Geometry>& geometry,
             Counts& total, PreparedLod& result, std::string& error) {
    struct Batch {
        uint32_t material;
        glm::vec4 baseColor{1.0f};
        std::size_t vertices = 0;
        std::size_t indices = 0;
    };
    std::map<uint32_t, std::size_t> batchIndices;
    std::vector<Batch> batches;
    for (const auto& instance : instances) {
        const auto* plan = parts[instance.part];
        const auto& lods = plan->variantLods.empty() ? plan->lods : plan->variantLods[variant];
        const auto& model = *lods[std::min(tier, lods.size() - 1)];
        for (const auto& draw : model.source.draws) {
            const uint32_t ref = model.references[draw.geometry];
            const Geometry& binding = geometry[ref];
            const auto& source = *binding.source;
            if (!total.Add(source.vertices.size(), source.indices.size(), 1)) {
                error = "prepared species exceeds its vertex, index or preview draw budget";
                return false;
            }
            const auto [batch, inserted] = batchIndices.emplace(binding.material, batches.size());
            if (inserted) batches.push_back({binding.material, source.baseColorFactor});
            batches[batch->second].vertices += source.vertices.size();
            batches[batch->second].indices += source.indices.size();
            result.preview.push_back({ref, instance.partToTree * draw.meshToPart});
        }
    }

    result.meshes.resize(batches.size());
    for (std::size_t i = 0; i < batches.size(); ++i) {
        auto& mesh = result.meshes[i];
        mesh.materialSource = batches[i].material;
        mesh.materialColor = batches[i].baseColor;
        mesh.vertices.reserve(batches[i].vertices);
        mesh.indices.reserve(batches[i].indices);
    }
    result.bounds.min = glm::vec3(std::numeric_limits<float>::infinity());
    result.bounds.max = -result.bounds.min;
    for (const auto& draw : result.preview) {
        const auto& binding = geometry[draw.source];
        const auto& source = *binding.source;
        auto& mesh = result.meshes[batchIndices.at(binding.material)];
        const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
        const glm::dmat3 linear(draw.meshToTree);
        const glm::dmat3 normalMatrix = glm::transpose(glm::inverse(linear));
        for (MeshVertex vertex : source.vertices) {
            const glm::dvec3 position(draw.meshToTree * glm::dvec4(vertex.position, 1.0));
            const glm::dvec3 normal = glm::normalize(normalMatrix * glm::dvec3(vertex.normal));
            if (!(glm::all(glm::lessThanEqual(glm::abs(position), glm::dvec3(std::numeric_limits<float>::max()))) &&
                  glm::all(glm::lessThanEqual(glm::abs(normal), glm::dvec3(1.0 + 1e-12))))) {
                error = "a baked position or normal is outside the finite mesh range";
                return false;
            }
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
            result.bounds.min = glm::min(result.bounds.min, vertex.position);
            result.bounds.max = glm::max(result.bounds.max, vertex.position);
            mesh.vertices.push_back(vertex);
        }
        for (const uint32_t index : source.indices) mesh.indices.push_back(base + index);
    }
    return true;
}

} // namespace

PrepareResult Prepare(const TreeAsset& asset) {
    std::string error;
    if (!asset.Validate(&error)) return {std::nullopt, std::move(error)};

    PreparedSpecies result;
    result.id = asset.id;
    result.windStiffness = asset.windStiffness;
    result.castShadows = asset.castShadows;
    result.collision = asset.collision;
    std::map<std::string_view, PartPlan> plan;
    for (const auto& part : asset.parts) plan.emplace(part.id, PartPlan{&part, 0, {}, {}, {}});
    result.parts.reserve(plan.size());
    std::vector<const PartPlan*> parts;
    parts.reserve(plan.size());
    std::map<std::string, Model> models;
    std::vector<Geometry> geometry;
    std::map<std::pair<std::string_view, int>, uint32_t> materials;
    Counts sourceTotal;
    std::size_t tiers = 1;
    auto& vfs = VirtualFileSystem::Get();
    const auto loadLods = [&](const std::vector<std::string>& lods, const std::string& fieldPrefix,
                               std::vector<const Model*>& output) -> bool {
        tiers = std::max(tiers, lods.size());
        output.reserve(lods.size());
        for (std::size_t i = 0; i < lods.size(); ++i) {
            const auto path = vfs.CanonicalProjectReference(lods[i], &error);
            const auto field = [&] { return fieldPrefix + "[" + std::to_string(i) + "]: "; };
            if (path.empty()) {
                error = field() + error;
                return false;
            }
            const auto [entry, inserted] = models.try_emplace(path);
            auto& model = entry->second;
            if (inserted) {
                if (!LoadSourceModel(path, model.source, error)) {
                    error = field() + error;
                    return false;
                }
                if (!sourceTotal.Add(0, 0, model.source.draws.size())) {
                    error = field() + "source models exceed the preparation draw budget";
                    return false;
                }
                model.references.reserve(model.source.geometry.size());
                for (const auto& primitive : model.source.geometry) {
                    if (!sourceTotal.Add(primitive.vertices.size(), primitive.indices.size(), 0)) {
                        error = field() + "source models exceed the preparation geometry budget";
                        return false;
                    }
                    const auto index = static_cast<uint32_t>(result.sources.size());
                    const auto material = materials.emplace(std::make_pair(std::string_view(entry->first), primitive.material), index);
                    model.references.push_back(index);
                    result.sources.push_back({path, primitive.mesh, primitive.primitive});
                    geometry.push_back({&primitive, material.first->second});
                }
            }
            output.push_back(&model);
        }
        return true;
    };
    for (auto& [id, part] : plan) {
        if (!loadLods(part.settings->lods, "parts." + std::string(id) + ".lods", part.lods))
            return {std::nullopt, error};
        part.variantLods.resize(part.settings->variantLods.size());
        for (std::size_t v = 0; v < part.settings->variantLods.size(); ++v) {
            if (!loadLods(part.settings->variantLods[v],
                          "parts." + std::string(id) + ".variant_lods[" + std::to_string(v) + "]",
                          part.variantLods[v]))
                return {std::nullopt, error};
        }
        const auto& sockets = part.lods.front()->source.sockets;
        part.index = static_cast<uint32_t>(parts.size());
        parts.push_back(&part);
        auto& preparedPart = result.parts.emplace_back();
        preparedPart.id = id;
        preparedPart.sockets.reserve(sockets.size());
        for (const auto& [name, frame] : sockets) preparedPart.sockets.push_back({name, frame});
        part.rules.reserve(part.settings->attachments.size());
        for (const auto& attachment : part.settings->attachments) {
            const glm::dmat4* socket = nullptr;
            if (!attachment.socket.empty()) {
                const auto found = sockets.find(attachment.socket);
                if (found == sockets.end()) {
                    return {std::nullopt, "parts." + std::string(id) + ".attachments." + attachment.id +
                        ".socket: LOD0 has no socket named '" + attachment.socket + "'"};
                }
                socket = &found->second;
            }
            part.rules.push_back({&attachment, &plan.at(attachment.part), socket, Key(attachment.id)});
        }
        std::sort(part.rules.begin(), part.rules.end(), [](const Rule& a, const Rule& b) {
            return a.settings->id < b.settings->id;
        });
    }

    const PartPlan& root = plan.at(asset.root);
    const uint64_t speciesSeed = Mix(asset.seed ^ Key(asset.id));
    Counts total;
    result.variants.reserve(asset.variants);
    for (uint32_t variant = 0; variant < asset.variants; ++variant) {
        auto& prepared = result.variants.emplace_back();
        Place(root, glm::dmat4(1.0), Mix(speciesSeed ^ Mix(uint64_t(variant) + 1)), -1, prepared.placements);
        prepared.lods.resize(tiers);
        for (std::size_t tier = 0; tier < tiers; ++tier) {
            if (!BakeLod(prepared.placements, tier, variant, parts, geometry, total, prepared.lods[tier], error)) {
                return {std::nullopt, "variant " + std::to_string(variant) + ", LOD " + std::to_string(tier) + ": " + error};
            }
            float maxWindWeight = 0.0f;
            for (const auto& mesh : prepared.lods[tier].meshes) {
                for (const auto& vertex : mesh.vertices) maxWindWeight = std::max(maxWindWeight, vertex.windWeight);
            }
            prepared.lods[tier].maxWindWeight = maxWindWeight;
        }
    }
    return {std::move(result), {}};
}

} // namespace Crescendo::Grove

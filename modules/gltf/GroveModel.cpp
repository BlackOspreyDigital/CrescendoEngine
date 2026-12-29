#include "GroveModel.hpp"
#include "GltfDocument.hpp"
#include "deps/json/json.hpp"
#include "modules/image/ImageLoader.hpp"
#include "crescendo/VirtualFileSystem.hpp"
#include "tiny_gltf.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <limits>
#include <utility>

namespace Crescendo::Grove {
namespace {

constexpr std::size_t MaxSourceBytes = MaxPreparedVertices * 256;
constexpr std::size_t MaxSourceNodes = MaxPreparedDraws * 4;
constexpr std::size_t MaxSourceNodeDepth = 128;
constexpr double TransformTolerance = 1e-6;
constexpr std::string_view SocketPrefix = "socket_";
const glm::dmat4 Basis({1, 0, 0, 0}, {0, 0, 1, 0}, {0, -1, 0, 0}, {0, 0, 0, 1});

bool Fail(std::string& error, std::string message) {
    error = std::move(message);
    return false;
}

template <typename T>
bool HasIndex(const std::vector<T>& items, int index) {
    return static_cast<std::size_t>(index) < items.size();
}

uint32_t ReadUnsigned(const unsigned char* data, std::size_t bytes) {
    uint32_t value = 0;
    for (std::size_t i = 0; i < bytes; ++i) value |= uint32_t(data[i]) << (8 * i);
    return value;
}

bool ValidateMetadata(std::string_view bytes, bool binary, std::string& error) {
    if (binary) {
        constexpr std::size_t JsonOffset = 20;
        if (bytes.size() < JsonOffset || bytes.substr(0, 4) != "glTF")
            return Fail(error, "invalid GLB header");
        const auto* header = reinterpret_cast<const unsigned char*>(bytes.data());
        const auto length = ReadUnsigned(header + 12, 4);
        if (ReadUnsigned(header + 4, 4) != 2 || ReadUnsigned(header + 8, 4) != bytes.size() ||
            bytes.substr(16, 4) != "JSON" || length > bytes.size() - JsonOffset)
            return Fail(error, "invalid GLB JSON chunk");
        bytes = bytes.substr(JsonOffset, length);
    }

    // TinyGLTF intentionally defaults some malformed optional fields. Check the
    // metadata where those defaults could turn invalid transforms or offsets into valid ones.
    using Json = nlohmann::json;
    const auto document = Json::parse(bytes.begin(), bytes.end(), [](int depth, Json::parse_event_t event, Json& value) {
        return depth != 1 || event != Json::parse_event_t::key || value == "nodes" || value == "scene" ||
            value == "scenes" || value == "meshes" || value == "buffers" || value == "bufferViews" || value == "accessors";
    }, false);
    if (!document.is_object()) return Fail(error, "invalid glTF JSON document");

    const auto validIndex = [](const Json& value) {
        return value.is_number_unsigned() && value.get<uint64_t>() <= std::numeric_limits<int>::max();
    };
    const auto validNodeIndices = [&](const Json& item, const char* key) {
        const auto refs = item.find(key);
        return refs == item.end() || (refs->is_array() && std::all_of(refs->begin(), refs->end(), validIndex));
    };
    const auto scene = document.find("scene");
    if (scene != document.end() && !validIndex(*scene)) return Fail(error, "invalid glTF default scene");
    if (const auto scenes = document.find("scenes"); scenes != document.end() && scenes->is_array()) {
        for (const auto& item : *scenes) {
            if (!validNodeIndices(item, "nodes")) return Fail(error, "glTF scene has invalid root node indices");
        }
    }
    if (const auto nodes = document.find("nodes"); nodes != document.end()) {
        if (!nodes->is_array() || nodes->size() > MaxSourceNodes) return Fail(error, "invalid or too many glTF nodes");
        for (std::size_t i = 0; i < nodes->size(); ++i) {
            const auto& node = (*nodes)[i];
            const auto label = [&] { return "node " + std::to_string(i); };
            if (!node.is_object()) return Fail(error, label() + " is not an object");
            const auto checkTransform = [&](const char* key, std::size_t components) {
                const auto value = node.find(key);
                return value == node.end() || (value->is_array() && value->size() == components &&
                    std::all_of(value->begin(), value->end(), [](const Json& v) { return v.is_number(); }));
            };
            if (!checkTransform("matrix", 16) || !checkTransform("translation", 3) ||
                !checkTransform("rotation", 4) || !checkTransform("scale", 3) ||
                (node.contains("matrix") && (node.contains("translation") || node.contains("rotation") || node.contains("scale"))))
                return Fail(error, label() + " must specify either a matrix or valid TRS components");
            for (const char* key : {"mesh", "skin"}) {
                if (const auto ref = node.find(key); ref != node.end() && !validIndex(*ref))
                    return Fail(error, label() + " has an invalid " + key + " index");
            }
            if (!validNodeIndices(node, "children")) return Fail(error, label() + " has invalid child indices");
        }
    }
    if (const auto meshes = document.find("meshes"); meshes != document.end() && meshes->is_array()) {
        for (const auto& mesh : *meshes) {
            const auto primitives = mesh.find("primitives");
            if (primitives == mesh.end() || !primitives->is_array()) continue;
            for (const auto& primitive : *primitives) {
                for (const char* key : {"indices", "material", "mode"}) {
                    if (const auto value = primitive.find(key); value != primitive.end() && !validIndex(*value))
                        return Fail(error, std::string("invalid glTF primitive ") + key);
                }
            }
        }
    }

    for (const char* section : {"bufferViews", "accessors"}) {
        const auto entries = document.find(section);
        if (entries == document.end()) continue;
        if (!entries->is_array()) return Fail(error, std::string("invalid glTF ") + section);
        for (const auto& entry : *entries) {
            for (const char* key : {"byteOffset", "byteStride"}) {
                if (const auto value = entry.find(key); value != entry.end() && !value->is_number_unsigned())
                    return Fail(error, std::string("invalid glTF ") + section + " " + key);
            }
        }
    }

    // A GLB may have only one implicit BIN buffer. This also prevents malformed
    // files from allocating a separate copy of the same BIN chunk for each buffer.
    if (binary) {
        if (const auto buffers = document.find("buffers"); buffers != document.end() && buffers->is_array()) {
            for (std::size_t i = 0; i < buffers->size(); ++i) {
                const auto& buffer = (*buffers)[i];
                const auto uri = buffer.find("uri");
                if (uri != buffer.end() && uri->is_string() && !uri->get_ref<const std::string&>().empty()) continue;
                const auto length = buffer.find("byteLength");
                if (i != 0 || length == buffer.end() || !length->is_number_unsigned() || length->get<uint64_t>() == 0)
                    return Fail(error, "invalid GLB BIN buffer");
            }
        }
    }
    return true;
}

bool InspectImage(tinygltf::Image* image, int, std::string*, std::string*, int, int,
                  const unsigned char*, int size, void*) {
    // TinyGLTF does not invoke this callback when an external image cannot be read.
    // Leave image bytes to the stock material loader; mark only that the input exists.
    image->as_is = size > 0;
    return true;
}

bool IsCompressed(const tinygltf::BufferView& view) {
    return view.extensions.count("EXT_meshopt_compression") || view.extensions.count("KHR_meshopt_compression");
}

bool HasBufferRange(const tinygltf::Model& model, const tinygltf::BufferView& view) {
    if (!HasIndex(model.buffers, view.buffer)) return false;
    const auto size = model.buffers[view.buffer].data.size();
    return view.byteLength != 0 && view.byteOffset <= size && view.byteLength <= size - view.byteOffset;
}

bool ValidateDependencies(const tinygltf::Model& model, std::string& error) {
    if (model.asset.version != "2.0" || (!model.asset.minVersion.empty() && model.asset.minVersion != "2.0"))
        return Fail(error, "only glTF 2.0 sources are supported");
    for (const auto& ext : model.extensionsRequired) {
        // Only extensions supported by stock material binding are meaningful here.
        if (ext == "KHR_materials_emissive_strength" || ext == "KHR_materials_transmission" ||
            ext == "KHR_materials_volume" || ext == "KHR_materials_ior") continue;
#ifndef __EMSCRIPTEN__
        if (ext == "KHR_texture_basisu") continue;
#endif
        return Fail(error, "unsupported required glTF extension '" + ext + "'");
    }
    for (std::size_t i = 0; i < model.images.size(); ++i) {
        const auto& image = model.images[i];
        if (!image.as_is)
            return Fail(error, "glTF image " + std::to_string(i) + " is unavailable" +
                (image.uri.empty() ? std::string() : ": " + image.uri));
        if (image.bufferView != -1 && (!HasIndex(model.bufferViews, image.bufferView) ||
            !HasBufferRange(model, model.bufferViews[image.bufferView])))
            return Fail(error, "glTF image " + std::to_string(i) + " has an invalid buffer range");
    }
    return true;
}

struct AccessorView {
    const unsigned char* data = nullptr;
    std::size_t stride = 0;
    std::size_t width = 0;
    std::size_t count = 0;
    int components = 0;
    int componentType = 0;

    uint32_t Unsigned(std::size_t element) const {
        return ReadUnsigned(data + element * stride, width);
    }

    float Component(std::size_t element, int component, float fallback) const {
        if (!data || component >= components) return fallback;
        const uint32_t bits = ReadUnsigned(data + element * stride + component * width, width);
        switch (componentType) {
            case TINYGLTF_COMPONENT_TYPE_FLOAT: {
                float value;
                static_assert(sizeof(value) == sizeof(bits));
                std::memcpy(&value, &bits, sizeof(value));
                return value;
            }
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE: return static_cast<float>(bits) / 255.0f;
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT: return static_cast<float>(bits) / 65535.0f;
            default: return fallback;
        }
    }
};

bool ReadAccessor(const tinygltf::Model& model, int index, bool indices, AccessorView& result, std::string& error) {
    if (!HasIndex(model.accessors, index)) return Fail(error, "invalid accessor index");
    const auto& accessor = model.accessors[index];
    if (accessor.sparse.isSparse) return Fail(error, "sparse accessors are unsupported");
    if (!HasIndex(model.bufferViews, accessor.bufferView)) return Fail(error, "invalid accessor buffer view");
    const auto& view = model.bufferViews[accessor.bufferView];
    if (IsCompressed(view)) return Fail(error, "meshopt-compressed buffer views are unsupported");
    if (!HasBufferRange(model, view)) return Fail(error, "buffer view is outside its buffer");

    const int components = tinygltf::GetNumComponentsInType(accessor.type);
    const int componentBytes = tinygltf::GetComponentSizeInBytes(accessor.componentType);
    if (components <= 0 || componentBytes <= 0 || componentBytes > 4)
        return Fail(error, "unsupported component format");
    const auto width = static_cast<std::size_t>(componentBytes);
    const std::size_t matrixColumns = accessor.type == TINYGLTF_TYPE_MAT2 ? 2 :
        (accessor.type == TINYGLTF_TYPE_MAT3 ? 3 : (accessor.type == TINYGLTF_TYPE_MAT4 ? 4 : 1));
    const auto columnBytes = static_cast<std::size_t>(components) / matrixColumns * width;
    const auto columnStride = matrixColumns == 1 ? columnBytes : (columnBytes + 3) / 4 * 4;
    const auto elementBytes = columnStride * (matrixColumns - 1) + columnBytes;
    const auto stride = view.byteStride ? view.byteStride : columnStride * matrixColumns;
    if (view.byteStride && (indices || stride < columnStride * matrixColumns || stride % 4 || stride > 252))
        return Fail(error, "invalid buffer view stride");
    if (accessor.count == 0 || accessor.byteOffset % width || view.byteOffset % width ||
        accessor.byteOffset > view.byteLength || elementBytes > view.byteLength - accessor.byteOffset ||
        accessor.count - 1 > (view.byteLength - accessor.byteOffset - elementBytes) / stride)
        return Fail(error, "accessor range is empty, misaligned, or outside its buffer view");
    result = {model.buffers[view.buffer].data.data() + view.byteOffset + accessor.byteOffset,
        stride, width, accessor.count, components, accessor.componentType};
    return true;
}

enum class Attribute { Position, Normal, Tangent, Uv0, Uv1, Color, Wind };

bool ReadAttribute(const tinygltf::Model& model, const tinygltf::Primitive& primitive, const char* name,
                   Attribute attribute, AccessorView& result, std::string& error) {
    const auto ref = primitive.attributes.find(name);
    if (ref == primitive.attributes.end())
        return attribute != Attribute::Position || Fail(error, "missing POSITION attribute");
    std::string reason;
    if (!ReadAccessor(model, ref->second, false, result, reason))
        return Fail(error, std::string(name) + ": " + reason);

    const auto& accessor = model.accessors[ref->second];
    const bool floats = result.componentType == TINYGLTF_COMPONENT_TYPE_FLOAT && !accessor.normalized;
    const bool unorm = (result.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE ||
        result.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT) && accessor.normalized;
    bool valid = false;
    switch (attribute) {
        case Attribute::Position:
        case Attribute::Normal: valid = accessor.type == TINYGLTF_TYPE_VEC3 && floats; break;
        case Attribute::Tangent: valid = accessor.type == TINYGLTF_TYPE_VEC4 && floats; break;
        case Attribute::Uv0:
        case Attribute::Uv1: valid = accessor.type == TINYGLTF_TYPE_VEC2 && (floats || unorm); break;
        case Attribute::Color:
            valid = (accessor.type == TINYGLTF_TYPE_VEC3 || accessor.type == TINYGLTF_TYPE_VEC4) && (floats || unorm);
            break;
        case Attribute::Wind:
            valid = accessor.type == TINYGLTF_TYPE_SCALAR && (floats || unorm);
            break;
    }
    return valid || Fail(error, std::string(name) + ": unsupported attribute format");
}

template <glm::length_t N, typename T>
bool Finite(const glm::vec<N, T>& vector) {
    for (glm::length_t i = 0; i < N; ++i) if (!std::isfinite(vector[i])) return false;
    return true;
}

bool DecodePrimitive(const tinygltf::Model& model, const tinygltf::Primitive& primitive, SourceGeometry& geometry,
                     std::size_t& vertexCount, std::size_t& indexCount, bool& hasArea, std::string& error) {
    if (primitive.mode != TINYGLTF_MODE_TRIANGLES) return Fail(error, "only static triangle-list primitives are supported");
    if (!primitive.targets.empty()) return Fail(error, "morph targets are unsupported");
    if (primitive.extensions.count("KHR_draco_mesh_compression")) return Fail(error, "Draco-compressed meshes are unsupported");
    if (primitive.material != -1 && !HasIndex(model.materials, primitive.material)) return Fail(error, "invalid material index");

    AccessorView positions, normals, tangents, uv0, uv1, colors, wind, indices;
    if (!ReadAttribute(model, primitive, "POSITION", Attribute::Position, positions, error) ||
        !ReadAttribute(model, primitive, "NORMAL", Attribute::Normal, normals, error) ||
        !ReadAttribute(model, primitive, "TANGENT", Attribute::Tangent, tangents, error) ||
        !ReadAttribute(model, primitive, "TEXCOORD_0", Attribute::Uv0, uv0, error) ||
        !ReadAttribute(model, primitive, "TEXCOORD_1", Attribute::Uv1, uv1, error) ||
        !ReadAttribute(model, primitive, "COLOR_0", Attribute::Color, colors, error) ||
        !ReadAttribute(model, primitive, "_GROVE_WIND", Attribute::Wind, wind, error)) return false;
    for (const auto* attr : {&normals, &tangents, &uv0, &uv1, &colors, &wind}) {
        if (attr->data && attr->count != positions.count) return Fail(error, "attribute counts differ from POSITION");
    }
    for (const auto& [name, index] : primitive.attributes) {
        if (name == "POSITION" || name == "NORMAL" || name == "TANGENT" ||
            name == "TEXCOORD_0" || name == "TEXCOORD_1" || name == "COLOR_0" || name == "_GROVE_WIND") continue;
        AccessorView unused;
        std::string reason;
        if (!ReadAccessor(model, index, false, unused, reason)) return Fail(error, name + ": " + reason);
        if (unused.count != positions.count) return Fail(error, name + ": attribute count differs from POSITION");
    }

    if (primitive.indices != -1) {
        std::string reason;
        if (!ReadAccessor(model, primitive.indices, true, indices, reason)) return Fail(error, "indices: " + reason);
        const auto& accessor = model.accessors[primitive.indices];
        if (accessor.type != TINYGLTF_TYPE_SCALAR || accessor.normalized ||
            (indices.componentType != TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE &&
             indices.componentType != TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT &&
             indices.componentType != TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT))
            return Fail(error, "indices must be unsigned scalar components");
    }
    const auto count = indices.data ? indices.count : positions.count;
    if (count % 3 != 0) return Fail(error, "triangle list index count is not divisible by three");
    if (positions.count > MaxPreparedVertices - vertexCount || count > MaxPreparedIndices - indexCount)
        return Fail(error, "source geometry exceeds the preparation vertex or index budget");

    geometry.material = primitive.material;
    if (primitive.material >= 0) {
        const auto& factors = model.materials[primitive.material].pbrMetallicRoughness.baseColorFactor;
        if (factors.size() == 4) {
            geometry.baseColorFactor = glm::vec4(factors[0], factors[1], factors[2], factors[3]);
        }
    }
    geometry.vertices.reserve(positions.count);
    for (std::size_t i = 0; i < positions.count; ++i) {
        auto& vertex = geometry.vertices.emplace_back();
        vertex.position = {positions.Component(i, 0, 0), positions.Component(i, 1, 0), positions.Component(i, 2, 0)};
        vertex.normal = {normals.Component(i, 0, 0), normals.Component(i, 1, 0), normals.Component(i, 2, 1)};
        vertex.tangent = {tangents.Component(i, 0, 0), tangents.Component(i, 1, 0), tangents.Component(i, 2, 0), tangents.Component(i, 3, 0)};
        vertex.uv0 = {uv0.Component(i, 0, 0), uv0.Component(i, 1, 0)};
        vertex.uv1 = {uv1.Component(i, 0, 0), uv1.Component(i, 1, 0)};
        vertex.color = {colors.Component(i, 0, 1), colors.Component(i, 1, 1), colors.Component(i, 2, 1), colors.Component(i, 3, 1)};
        vertex.windWeight = wind.data ? wind.Component(i, 0, 0.0f) : 0.0f;
        if (!Finite(vertex.position) || !Finite(vertex.normal) || !Finite(vertex.tangent) ||
            !Finite(vertex.uv0) || !Finite(vertex.uv1) || !Finite(vertex.color) ||
            !std::isfinite(vertex.windWeight) || vertex.windWeight < 0.0f || vertex.windWeight > 1.0f)
            return Fail(error, "vertex attributes must be finite and wind weights must be in [0, 1]");
        if (vertex.normal == glm::vec3(0.0f)) return Fail(error, "NORMAL must be nonzero");
        if (tangents.data && vertex.tangent.w != 1.0f && vertex.tangent.w != -1.0f)
            return Fail(error, "TANGENT handedness must be +1 or -1");
    }
    geometry.indices.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto index = indices.data ? indices.Unsigned(i) : static_cast<uint32_t>(i);
        if (index >= positions.count) return Fail(error, "triangle index is outside POSITION");
        geometry.indices.push_back(index);
    }
    for (std::size_t i = 0; !hasArea && i < count; i += 3) {
        const glm::dvec3 a(geometry.vertices[geometry.indices[i]].position);
        const glm::dvec3 b(geometry.vertices[geometry.indices[i + 1]].position);
        const glm::dvec3 c(geometry.vertices[geometry.indices[i + 2]].position);
        hasArea = glm::cross(b - a, c - a) != glm::dvec3(0.0);
    }
    vertexCount += positions.count;
    indexCount += count;
    return true;
}

bool PositiveAffine(const glm::dmat4& matrix) {
    for (glm::length_t i = 0; i < 4; ++i) if (!Finite(matrix[i])) return false;
    if (matrix[0].w != 0.0 || matrix[1].w != 0.0 || matrix[2].w != 0.0 || matrix[3].w != 1.0) return false;
    const double determinant = glm::determinant(glm::dmat3(matrix));
    return std::isfinite(determinant) && determinant > 0.0;
}

bool TrsAxes(const glm::dmat4& matrix, glm::dmat3& axes, glm::dvec3& scale) {
    for (glm::length_t i = 0; i < 3; ++i) {
        scale[i] = std::hypot(matrix[i].x, matrix[i].y, matrix[i].z);
        if (!std::isfinite(scale[i]) || scale[i] == 0.0) return false;
        axes[i] = glm::dvec3(matrix[i]) / scale[i];
    }
    return std::abs(glm::dot(axes[0], axes[1])) <= TransformTolerance &&
           std::abs(glm::dot(axes[0], axes[2])) <= TransformTolerance &&
           std::abs(glm::dot(axes[1], axes[2])) <= TransformTolerance;
}

bool LocalTransform(const tinygltf::Node& node, glm::dmat4& result, std::string& error) {
    if (!node.matrix.empty()) {
        for (glm::length_t col = 0; col < 4; ++col) {
            for (glm::length_t row = 0; row < 4; ++row) result[col][row] = node.matrix[col * 4 + row];
        }
        glm::dmat3 axes;
        glm::dvec3 scale;
        if (!PositiveAffine(result) || !TrsAxes(result, axes, scale))
            return Fail(error, "matrix must be a finite affine TRS with positive determinant (no shear)");
        return true;
    }
    if (!node.rotation.empty()) {
        const auto& r = node.rotation;
        const double norm = std::hypot(std::hypot(r[0], r[1]), std::hypot(r[2], r[3]));
        if (!std::isfinite(norm) || std::abs(norm - 1.0) > TransformTolerance)
            return Fail(error, "rotation must be a finite unit quaternion");
        result = glm::mat4_cast(glm::dquat(r[3], r[0], r[1], r[2]) / norm);
    }
    if (!node.scale.empty()) {
        for (glm::length_t i = 0; i < 3; ++i) {
            if (!std::isfinite(node.scale[i]) || node.scale[i] <= 0.0) return Fail(error, "scale must be finite and positive");
            result[i] *= node.scale[i];
        }
    }
    if (!node.translation.empty()) result[3] = {node.translation[0], node.translation[1], node.translation[2], 1.0};
    return PositiveAffine(result) || Fail(error, "TRS must have a finite positive determinant and finite translation");
}

bool IsSocketName(std::string_view name) {
    return name.size() > SocketPrefix.size() &&
        std::all_of(name.begin() + SocketPrefix.size(), name.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        });
}

class SourceReader {
public:
    SourceReader(const tinygltf::Model& document, SourceModel& output)
        : document(document), output(output), visited(document.nodes.size()) {}

    bool Read(std::string& error) {
        const int scene = document.defaultScene == -1 ? 0 : document.defaultScene;
        if (!HasIndex(document.scenes, scene)) return Fail(error, "glTF has no valid default or first scene");
        for (const int root : document.scenes[scene].nodes) {
            if (!Visit(root, glm::dmat4(1.0), 0, error)) return false;
        }
        for (const auto& animation : document.animations) {
            for (const auto& channel : animation.channels) {
                if (HasIndex(visited, channel.target_node) && visited[channel.target_node])
                    return Fail(error, "animated nodes are unsupported in Grove sources");
            }
        }
        return hasArea || Fail(error, "glTF scene contains no renderable triangle geometry");
    }

private:
    bool Visit(int index, const glm::dmat4& parent, std::size_t depth, std::string& error) {
        if (depth >= MaxSourceNodeDepth) return Fail(error, "glTF node hierarchy is too deep");
        if (!HasIndex(document.nodes, index)) return Fail(error, "glTF scene refers to an invalid node index");
        const auto label = [&] { return "node " + std::to_string(index) + ": "; };
        if (visited[index]) return Fail(error, label() + "node hierarchy contains a cycle or duplicate reference");
        visited[index] = true;
        const auto& node = document.nodes[index];
        if (node.skin != -1 || !node.weights.empty()) return Fail(error, label() + "skinned or morphed nodes are unsupported");
        if (node.extensions.count("EXT_mesh_gpu_instancing")) return Fail(error, label() + "glTF GPU instancing is unsupported");

        glm::dmat4 local(1.0);
        if (!LocalTransform(node, local, error)) return Fail(error, label() + error);
        const glm::dmat4 world = parent * local;
        if (!PositiveAffine(world)) return Fail(error, label() + "world transform is not finite and positive affine");

        if (node.name.compare(0, SocketPrefix.size(), SocketPrefix) == 0) {
            if (!AddSocket(node, world, error)) return Fail(error, label() + error);
        } else if (node.mesh != -1) {
            if (!AddMesh(node.mesh, world, error)) return Fail(error, label() + error);
        }
        for (const int child : node.children) {
            if (!Visit(child, world, depth + 1, error)) return false;
        }
        return true;
    }

    bool AddSocket(const tinygltf::Node& node, glm::dmat4 world, std::string& error) {
        const std::string& name = node.name;
        if (!IsSocketName(name)) return Fail(error, "invalid socket name '" + name + "'");
        if (node.mesh != -1) return Fail(error, "socket '" + name + "' must be meshless");
        glm::dmat3 axes;
        glm::dvec3 scale;
        if (!TrsAxes(world, axes, scale) || glm::any(glm::greaterThan(glm::abs(scale - glm::dvec3(1.0)),
            glm::dvec3(TransformTolerance)))) return Fail(error, "socket '" + name + "' must have a rigid world transform");

        // Remove tolerated exporter roundoff rather than inheriting a tiny scale or shear.
        axes[1] = glm::normalize(axes[1] - glm::dot(axes[0], axes[1]) * axes[0]);
        axes[2] = glm::cross(axes[0], axes[1]);
        for (glm::length_t i = 0; i < 3; ++i) world[i] = glm::dvec4(axes[i], 0.0);
        const auto inserted = output.sockets.emplace(name, Basis * world * glm::transpose(Basis)).second;
        return inserted || Fail(error, "duplicate socket name '" + name + "'");
    }

    bool AddMesh(int meshIndex, const glm::dmat4& world, std::string& error) {
        if (!HasIndex(document.meshes, meshIndex)) return Fail(error, "invalid mesh index");
        const auto& mesh = document.meshes[meshIndex];
        if (mesh.primitives.empty() || !mesh.weights.empty()) return Fail(error, "mesh is empty or has morph weights");
        glm::dmat3 axes;
        glm::dvec3 scale;
        if (!TrsAxes(world, axes, scale)) return Fail(error, "mesh world transform has shear and cannot be represented as TRS");
        constexpr double MaxFloat = std::numeric_limits<float>::max();
        if (glm::any(glm::lessThan(scale, glm::dvec3(std::numeric_limits<float>::min()))) ||
            glm::any(glm::greaterThan(scale, glm::dvec3(MaxFloat))) ||
            glm::any(glm::greaterThan(glm::abs(glm::dvec3(world[3])), glm::dvec3(MaxFloat))))
            return Fail(error, "mesh world transform is outside the engine TRS range");
        if (mesh.primitives.size() > MaxPreparedDraws - output.draws.size())
            return Fail(error, "source mesh exceeds the preparation draw budget");

        const glm::dmat4 meshToPart = Basis * world;
        for (std::size_t p = 0; p < mesh.primitives.size(); ++p) {
            const int primitive = static_cast<int>(p);
            const auto [ref, inserted] = interned.try_emplace({meshIndex, primitive}, output.geometry.size());
            if (inserted) {
                auto& geometry = output.geometry.emplace_back();
                geometry.mesh = meshIndex;
                geometry.primitive = primitive;
                if (!DecodePrimitive(document, mesh.primitives[p], geometry, vertexCount, indexCount, hasArea, error)) {
                    return Fail(error, "mesh " + std::to_string(meshIndex) + " primitive " + std::to_string(p) + ": " + error);
                }
            }
            output.draws.push_back({ref->second, meshToPart});
        }
        return true;
    }

    const tinygltf::Model& document;
    SourceModel& output;
    std::vector<bool> visited;
    std::map<std::pair<int, int>, std::size_t> interned;
    std::size_t vertexCount = 0;
    std::size_t indexCount = 0;
    bool hasArea = false;
};

} // namespace

bool LoadSourceMaterialCapture(const MeshReference& source, SourceMaterialCapture& capture, std::string& error) {
    capture = {};
    const auto extension = source.modelPath.find_last_of('.');
    const auto suffix = std::string_view(source.modelPath).substr(
        extension == std::string::npos ? source.modelPath.size() : extension);
    if (suffix != ".gltf" && suffix != ".glb") return Fail(error, "expected a .gltf or .glb source model");
    tinygltf::Model document;
    std::string warnings;
    error.clear();
    if (!Gltf::LoadDocument(document, source.modelPath, suffix == ".glb", InspectImage, error, warnings,
                            MaxSourceBytes, ValidateMetadata) || !error.empty()) {
        if (error.empty()) error = warnings.empty() ? "cannot load glTF source material" : std::move(warnings);
        return false;
    }
    if (!ValidateDependencies(document, error)) return false;
    if (source.mesh < 0 || !HasIndex(document.meshes, source.mesh)) return Fail(error, "invalid source mesh index");
    const auto& mesh = document.meshes[source.mesh];
    if (source.primitive < 0 || !HasIndex(mesh.primitives, source.primitive))
        return Fail(error, "invalid source primitive index");
    const auto& primitive = mesh.primitives[source.primitive];
    if (primitive.material < 0) return true;
    if (!HasIndex(document.materials, primitive.material)) return Fail(error, "invalid source material index");
    const auto& material = document.materials[primitive.material];
    const auto& pbr = material.pbrMetallicRoughness;
    if (pbr.baseColorFactor.size() == 4) {
        capture.baseColor = glm::vec4(pbr.baseColorFactor[0], pbr.baseColorFactor[1],
                                      pbr.baseColorFactor[2], pbr.baseColorFactor[3]);
    }
    const int textureIndex = pbr.baseColorTexture.index;
    if (textureIndex < 0 || !HasIndex(document.textures, textureIndex)) return true;
    const auto& texture = document.textures[textureIndex];
    if (!HasIndex(document.images, texture.source)) return true;
    const auto& image = document.images[texture.source];
    std::vector<unsigned char> bytes;
    if (!image.uri.empty()) {
        std::string resolved = image.uri;
        if (resolved.rfind("project://", 0) != 0 && resolved.rfind("engine://", 0) != 0) {
            const auto slash = source.modelPath.find_last_of('/');
            const std::string directory = slash == std::string::npos ? std::string{} : source.modelPath.substr(0, slash + 1);
            std::string resolveError;
            resolved = VirtualFileSystem::Get().CanonicalProjectReference(directory + resolved, &resolveError);
            if (resolved.empty()) return true;
        }
        const auto file = VirtualFileSystem::Get().ReadFile(resolved);
        if (file.empty()) return true;
        bytes.assign(file.begin(), file.end());
    } else if (image.bufferView >= 0 && HasIndex(document.bufferViews, image.bufferView)) {
        const auto& view = document.bufferViews[image.bufferView];
        if (!HasBufferRange(document, view)) return true;
        const auto& buffer = document.buffers[view.buffer].data;
        bytes.assign(buffer.begin() + static_cast<std::ptrdiff_t>(view.byteOffset),
                     buffer.begin() + static_cast<std::ptrdiff_t>(view.byteOffset + view.byteLength));
    }
    if (bytes.empty()) return true;
    auto decoded = ImageLoader::decodeStandardTexture(bytes.data(), bytes.size());
    if (!decoded.pixels || decoded.width <= 0 || decoded.height <= 0) {
        decoded.free();
        return true;
    }
    capture.width = static_cast<uint32_t>(decoded.width);
    capture.height = static_cast<uint32_t>(decoded.height);
    capture.rgba.assign(decoded.pixels, decoded.pixels +
        static_cast<std::size_t>(decoded.width) * static_cast<std::size_t>(decoded.height) * 4);
    decoded.free();
    return true;
}

bool LoadSourceModel(const std::string& canonicalPath, SourceModel& model, std::string& error) {
    const auto extension = canonicalPath.find_last_of('.');
    const auto suffix = std::string_view(canonicalPath).substr(extension == std::string::npos ? canonicalPath.size() : extension);
    if (suffix != ".gltf" && suffix != ".glb") return Fail(error, "expected a .gltf or .glb source model");
    tinygltf::Model document;
    std::string warnings;
    error.clear();
    if (!Gltf::LoadDocument(document, canonicalPath, suffix == ".glb", InspectImage, error, warnings,
                            MaxSourceBytes, ValidateMetadata) || !error.empty()) {
        if (error.empty()) error = warnings.empty() ? "cannot load glTF source model" : std::move(warnings);
        return false;
    }
    if (!ValidateDependencies(document, error)) return false;
    SourceModel prepared;
    if (!SourceReader(document, prepared).Read(error)) return false;
    model = std::move(prepared);
    return true;
}

} // namespace Crescendo::Grove

#include <crescendo/GroveProcedural.hpp>

#include <crescendo/GroveImpostor.hpp>
#include "IO/VirtualFileSystem.hpp"
#include "deps/json/json.hpp"
#include "deps/stb/stb_image_write.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace Crescendo::Grove {
namespace {

using Json = nlohmann::json;

bool Fail(std::string& error, std::string message) {
    error = std::move(message);
    return false;
}

void PutU32(std::vector<unsigned char>& bytes, uint32_t value) {
    bytes.push_back(static_cast<unsigned char>(value & 0xffu));
    bytes.push_back(static_cast<unsigned char>((value >> 8) & 0xffu));
    bytes.push_back(static_cast<unsigned char>((value >> 16) & 0xffu));
    bytes.push_back(static_cast<unsigned char>((value >> 24) & 0xffu));
}

template<class T>
void AppendRaw(std::vector<unsigned char>& bytes, const std::vector<T>& values) {
    if (values.empty()) return;
    const auto offset = bytes.size();
    bytes.resize(offset + values.size() * sizeof(T));
    std::memcpy(bytes.data() + offset, values.data(), values.size() * sizeof(T));
}

glm::vec3 ToGltf(const glm::vec3& value) {
    return {value.x, value.z, -value.y};
}

std::string TrimProjectPrefix(std::string path) {
    constexpr std::string_view prefix = "project://";
    if (path.rfind(prefix, 0) == 0) path.erase(0, prefix.size());
    return path;
}

std::vector<std::string> PathParts(std::string_view path) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start < path.size()) {
        const std::size_t slash = path.find('/', start);
        const std::size_t end = slash == std::string_view::npos ? path.size() : slash;
        if (end > start) parts.emplace_back(path.substr(start, end - start));
        if (slash == std::string_view::npos) break;
        start = slash + 1;
    }
    return parts;
}

std::string RelativeTextureUri(const std::string& glbDirectory, const std::string& texturePath) {
    const auto from = PathParts(glbDirectory);
    const auto to = PathParts(texturePath);
    std::size_t common = 0;
    while (common < from.size() && common < to.size() && from[common] == to[common]) ++common;
    std::string result;
    for (std::size_t i = common; i < from.size(); ++i) {
        if (!result.empty()) result += '/';
        result += "..";
    }
    for (std::size_t i = common; i < to.size(); ++i) {
        if (!result.empty()) result += '/';
        result += to[i];
    }
    return result;
}

bool SafeRelativePath(std::string_view path, bool directory) {
    if (path.empty() || path.front() == '/' || path.find('\\') != std::string_view::npos) return false;
    std::string_view normalized = path;
    constexpr std::string_view project = "project://";
    if (normalized.rfind(project, 0) == 0) normalized.remove_prefix(project.size());
    if (normalized.empty() || normalized.front() == '/' || normalized.back() == '/') return false;
    if (!directory && normalized.back() == '.') return false;
    for (std::size_t start = 0; start < normalized.size();) {
        const auto slash = normalized.find('/', start);
        const auto segment = normalized.substr(start, slash == std::string_view::npos ? normalized.size() - start : slash - start);
        if (segment.empty() || segment == "." || segment == "..") return false;
        if (slash == std::string_view::npos) break;
        start = slash + 1;
    }
    return true;
}

bool EndsWith(std::string_view value, std::string_view suffix) {
    return value.size() >= suffix.size() && value.substr(value.size() - suffix.size()) == suffix;
}

struct GlbBuffer {
    std::vector<unsigned char> bytes;
    Json bufferViews = Json::array();
    Json accessors = Json::array();

    std::size_t Align() {
        while (bytes.size() % 4 != 0) bytes.push_back(0);
        return bytes.size();
    }

    std::size_t AddView(const void* data, std::size_t size, int target = 0) {
        const std::size_t offset = Align();
        bytes.resize(offset + size);
        if (size) std::memcpy(bytes.data() + offset, data, size);
        Json view = {{"buffer", 0}, {"byteOffset", offset}, {"byteLength", size}};
        if (target != 0) view["target"] = target;
        bufferViews.push_back(std::move(view));
        return bufferViews.size() - 1;
    }

    std::size_t AddFloatAccessor(const std::vector<float>& values, const char* type, int components,
                                 int target, bool positions = false, bool normalized = false) {
        const std::size_t view = AddView(values.data(), values.size() * sizeof(float), target);
        Json accessor = {
            {"bufferView", view}, {"componentType", 5126}, {"count", values.size() / static_cast<std::size_t>(components)},
            {"type", type},
        };
        if (normalized) accessor["normalized"] = true;
        if (positions && !values.empty()) {
            glm::vec3 min(std::numeric_limits<float>::max());
            glm::vec3 max(-std::numeric_limits<float>::max());
            for (std::size_t i = 0; i + 2 < values.size(); i += 3) {
                min = glm::min(min, glm::vec3(values[i], values[i + 1], values[i + 2]));
                max = glm::max(max, glm::vec3(values[i], values[i + 1], values[i + 2]));
            }
            accessor["min"] = {min.x, min.y, min.z};
            accessor["max"] = {max.x, max.y, max.z};
        }
        accessors.push_back(std::move(accessor));
        return accessors.size() - 1;
    }

    std::size_t AddIndexAccessor(const std::vector<uint32_t>& indices) {
        const std::size_t view = AddView(indices.data(), indices.size() * sizeof(uint32_t), 34963);
        accessors.push_back({
            {"bufferView", view}, {"componentType", 5125}, {"count", indices.size()}, {"type", "SCALAR"},
        });
        return accessors.size() - 1;
    }
};

bool ReadTextureBytes(const std::string& projectPath, std::vector<unsigned char>& bytes, std::string& error) {
    auto& vfs = VirtualFileSystem::Get();
    const auto canonical = vfs.CanonicalProjectReference(projectPath, &error);
    if (canonical.empty()) return Fail(error, "could not resolve texture '" + projectPath + "': " + error);
    const auto file = vfs.ReadFile(canonical);
    if (file.empty()) return Fail(error, "could not read texture '" + canonical + "'");
    bytes.assign(file.begin(), file.end());
    return true;
}

bool BuildGlb(const ProceduralTreeDefinition& definition, const ProceduralLodData& lod,
              const std::string& meshName, const std::string& glbDirectory,
              std::vector<unsigned char>& output, std::string& error) {
    GlbBuffer buffer;
    Json primitives = Json::array();
    std::map<std::string, std::size_t> materialIndices;
    for (std::size_t i = 0; i < definition.materials.size(); ++i)
        materialIndices.emplace(definition.materials[i].id, i);
    Json materials = Json::array();
    Json images = Json::array();
    Json textures = Json::array();
    std::map<std::string, std::size_t> textureIndices;
    for (const auto& material : definition.materials) {
        Json jsonMaterial = {
            {"name", material.id},
            {"pbrMetallicRoughness", {
                {"baseColorFactor", {material.baseColor.r, material.baseColor.g, material.baseColor.b, material.baseColor.a}},
                {"metallicFactor", material.metallic},
                {"roughnessFactor", material.roughness},
            }},
            {"doubleSided", material.doubleSided},
        };
        if (material.alphaMasked) {
            jsonMaterial["alphaMode"] = "MASK";
            jsonMaterial["alphaCutoff"] = material.alphaCutoff;
        }
        if (!material.baseColorTexture.empty()) {
            // Share the authored PNG/JPEG across variants and LODs instead of embedding a
            // duplicate copy in every GLB; the runtime material cache then reuses one slot.
            std::vector<unsigned char> textureBytes;
            if (!ReadTextureBytes(material.baseColorTexture, textureBytes, error)) return false;
            const auto canonicalTexture = VirtualFileSystem::Get().CanonicalProjectReference(
                material.baseColorTexture, &error);
            if (canonicalTexture.empty()) return Fail(error, "could not resolve texture '" + material.baseColorTexture + "'");
            const std::string trimmed = TrimProjectPrefix(canonicalTexture);
            const bool png = EndsWith(trimmed, ".png");
            const bool jpeg = EndsWith(trimmed, ".jpg") || EndsWith(trimmed, ".jpeg");
            if (!png && !jpeg) return Fail(error, "texture '" + material.baseColorTexture + "' must be PNG or JPEG");
            const std::string uri = RelativeTextureUri(glbDirectory, trimmed);
            const std::size_t imageIndex = images.size();
            images.push_back({{"uri", uri}, {"name", material.id + "_texture"}});
            const std::size_t textureIndex = textures.size();
            textures.push_back({{"source", imageIndex}, {"sampler", 0}});
            textureIndices.emplace(material.id, textureIndex);
            jsonMaterial["pbrMetallicRoughness"]["baseColorTexture"] = {{"index", textureIndex}};
        }
        materials.push_back(std::move(jsonMaterial));
    }

    for (const auto& mesh : lod.meshes) {
        if (mesh.vertices.empty() || mesh.indices.empty()) continue;
        if (mesh.vertices.size() > std::numeric_limits<uint32_t>::max())
            return Fail(error, "mesh exceeds the glTF vertex index range");
        const auto materialIt = materialIndices.find(mesh.material);
        if (materialIt == materialIndices.end())
            return Fail(error, "mesh references unknown material '" + mesh.material + "'");
        std::vector<float> positions;
        std::vector<float> normals;
        std::vector<float> tangents;
        std::vector<float> uvs;
        std::vector<float> colors;
        std::vector<float> winds;
        positions.reserve(mesh.vertices.size() * 3);
        normals.reserve(mesh.vertices.size() * 3);
        tangents.reserve(mesh.vertices.size() * 4);
        uvs.reserve(mesh.vertices.size() * 2);
        colors.reserve(mesh.vertices.size() * 4);
        winds.reserve(mesh.vertices.size());
        for (const auto& vertex : mesh.vertices) {
            const glm::vec3 position = ToGltf(vertex.position);
            const glm::vec3 normal = ToGltf(vertex.normal);
            glm::vec3 tangent = ToGltf(glm::vec3(vertex.tangent));
            float handedness = vertex.tangent.w;
            if (handedness != 1.0f && handedness != -1.0f) {
                const glm::vec3 normalEngine = vertex.normal == glm::vec3(0.0f) ? glm::vec3(0.0f, 0.0f, 1.0f) : vertex.normal;
                glm::vec3 fallback = glm::cross(normalEngine, std::abs(normalEngine.z) < 0.9f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(1.0f, 0.0f, 0.0f));
                if (glm::length(fallback) < 1e-6f) fallback = glm::vec3(1.0f, 0.0f, 0.0f);
                tangent = ToGltf(glm::normalize(fallback));
                handedness = 1.0f;
            }
            positions.insert(positions.end(), {position.x, position.y, position.z});
            normals.insert(normals.end(), {normal.x, normal.y, normal.z});
            tangents.insert(tangents.end(), {tangent.x, tangent.y, tangent.z, handedness});
            uvs.insert(uvs.end(), {vertex.uv0.x, vertex.uv0.y});
            colors.insert(colors.end(), {vertex.color.x, vertex.color.y, vertex.color.z, vertex.color.w});
            winds.push_back(vertex.windWeight);
        }
        Json attributes = {
            {"POSITION", buffer.AddFloatAccessor(positions, "VEC3", 3, 34962, true)},
            {"NORMAL", buffer.AddFloatAccessor(normals, "VEC3", 3, 34962)},
            {"TANGENT", buffer.AddFloatAccessor(tangents, "VEC4", 4, 34962)},
            {"TEXCOORD_0", buffer.AddFloatAccessor(uvs, "VEC2", 2, 34962)},
            {"COLOR_0", buffer.AddFloatAccessor(colors, "VEC4", 4, 34962)},
            {"_GROVE_WIND", buffer.AddFloatAccessor(winds, "SCALAR", 1, 34962)},
        };
        primitives.push_back({
            {"attributes", std::move(attributes)},
            {"indices", buffer.AddIndexAccessor(mesh.indices)},
            {"material", materialIt->second},
            {"mode", 4},
        });
    }
    if (primitives.empty()) return Fail(error, "compiled LOD contains no geometry");
    buffer.Align();

    Json document = {
        {"asset", {{"version", "2.0"}, {"generator", "Crescendo Grove procedural compiler"}}},
        {"scene", 0},
        {"scenes", {{{"nodes", {0}}}}},
        {"nodes", {{{"mesh", 0}, {"name", meshName}}}},
        {"meshes", {{{"name", meshName}, {"primitives", std::move(primitives)}}}},
        {"materials", std::move(materials)},
        {"accessors", std::move(buffer.accessors)},
        {"bufferViews", std::move(buffer.bufferViews)},
        {"buffers", {{{"byteLength", buffer.bytes.size()}}}},
    };
    if (!images.empty()) {
        document["images"] = std::move(images);
        document["textures"] = std::move(textures);
        document["samplers"] = {{{"magFilter", 9729}, {"minFilter", 9987}, {"wrapS", 10497}, {"wrapT", 10497}}};
    }

    const std::string jsonText = document.dump();
    std::vector<unsigned char> jsonBytes(jsonText.begin(), jsonText.end());
    while (jsonBytes.size() % 4 != 0) jsonBytes.push_back(' ');
    const std::size_t total = 12 + 8 + jsonBytes.size() + 8 + buffer.bytes.size();
    output.clear();
    output.reserve(total);
    output.insert(output.end(), {'g', 'l', 'T', 'F'});
    PutU32(output, 2);
    PutU32(output, static_cast<uint32_t>(total));
    PutU32(output, static_cast<uint32_t>(jsonBytes.size()));
    output.insert(output.end(), {'J', 'S', 'O', 'N'});
    output.insert(output.end(), jsonBytes.begin(), jsonBytes.end());
    PutU32(output, static_cast<uint32_t>(buffer.bytes.size()));
    output.insert(output.end(), {'B', 'I', 'N', '\0'});
    output.insert(output.end(), buffer.bytes.begin(), buffer.bytes.end());
    return true;
}

void AppendPngBytes(void* context, void* data, int size) {
    if (!context || !data || size <= 0) return;
    auto* bytes = static_cast<std::vector<unsigned char>*>(context);
    const auto* begin = static_cast<const unsigned char*>(data);
    bytes->insert(bytes->end(), begin, begin + size);
}

} // namespace

ProceduralCompileResult CompileProceduralRuntime(const ProceduralTreeDefinition& definition,
                                                 const ProceduralCompileOptions& options) {
    ProceduralCompileResult result;
    std::string error;
    if (!definition.Validate(&error)) {
        result.error = error;
        return result;
    }
    std::vector<ProceduralMaterial> resolvedMaterials;
    if (!ResolveProceduralFoliageMaterials(definition, definition.materials, resolvedMaterials, &error)) {
        result.error = error;
        return result;
    }
    ProceduralTreeDefinition compiledDefinition = definition;
    compiledDefinition.materials = std::move(resolvedMaterials);
    if (!SafeRelativePath(options.runtimeTreePath, false) || !EndsWith(options.runtimeTreePath, ".tree")) {
        result.error = "runtime tree path must be a project-relative .tree path";
        return result;
    }
    if (!SafeRelativePath(options.bakedDirectory, true)) {
        result.error = "baked directory must be a project-relative directory path";
        return result;
    }
    const std::string bakedDir = TrimProjectPrefix(options.bakedDirectory);
    const std::string treePath = TrimProjectPrefix(options.runtimeTreePath);
    if (options.impostor.enabled) {
        if (!SafeRelativePath(options.impostor.metadataPath, false) ||
            !EndsWith(options.impostor.metadataPath, ".json")) {
            result.error = "impostor metadata path must be a project-relative .json path";
            return result;
        }
    }

    std::vector<ProceduralVariantData> variants;
    variants.reserve(definition.variants);
    for (uint32_t variant = 0; variant < definition.variants; ++variant) {
        auto generated = GenerateProceduralVariant(definition, variant);
        if (!generated) {
            result.error = generated.error;
            return result;
        }
        for (const auto& warning : generated.warnings) result.warnings.push_back(warning);
        result.variantStats.push_back(generated.variant->stats);
        variants.push_back(std::move(*generated.variant));
    }

    std::vector<std::pair<std::string, std::vector<unsigned char>>> files;
    std::vector<std::vector<std::string>> variantLods(definition.variants);
    std::size_t textureBytes = 0;
    (void)textureBytes;
    for (uint32_t variant = 0; variant < definition.variants; ++variant) {
        for (uint32_t lod = 0; lod < definition.lod.count; ++lod) {
            const std::string relative = bakedDir + "/" + definition.id + "_v" + std::to_string(variant) +
                "_lod" + std::to_string(lod) + ".glb";
            std::vector<unsigned char> bytes;
            if (!BuildGlb(compiledDefinition, variants[variant].lods[lod],
                          compiledDefinition.id + "_v" + std::to_string(variant) + "_lod" + std::to_string(lod),
                          bakedDir, bytes, error)) {
                result.error = error;
                return result;
            }
            variantLods[variant].push_back(relative);
            files.emplace_back(relative, std::move(bytes));
        }
    }

    TreeAsset tree;
    tree.id = definition.id;
    tree.seed = definition.seed;
    tree.variants = definition.variants;
    tree.root = "tree";
    tree.windStiffness = definition.windStiffness;
    tree.castShadows = definition.castShadows;
    tree.collision = definition.collision;
    Part part;
    part.id = "tree";
    part.lods = variantLods.front();
    part.variantLods = variantLods;
    tree.parts.push_back(std::move(part));
    if (!tree.Validate(&error)) {
        result.error = "compiled .tree validation failed: " + error;
        return result;
    }
    const std::string treeText = tree.ToJson();
    files.emplace_back(treePath, std::vector<unsigned char>(treeText.begin(), treeText.end()));

    auto& vfs = VirtualFileSystem::Get();
    for (const auto& [path, bytes] : files) {
        if (!vfs.WriteFile(path, bytes.data(), bytes.size())) {
            result.error = "could not write compiled asset '" + path + "'";
            return result;
        }
        result.files.push_back(path);
    }

    if (options.impostor.enabled) {
        const auto loaded = TreeAsset::Load(treePath);
        if (!loaded) {
            result.error = "could not reload compiled .tree for impostor baking: " + loaded.error;
            return result;
        }
        const auto prepared = Prepare(*loaded.asset);
        if (!prepared) {
            result.error = "could not prepare compiled .tree for impostor baking: " + prepared.error;
            return result;
        }
        ImpostorSettings settings;
        settings.variant = options.impostor.variant;
        settings.lod = options.impostor.lod;
        settings.azimuthCount = options.impostor.azimuths;
        settings.viewResolution = options.impostor.resolution;
        settings.padding = options.impostor.padding;
        settings.alphaCutoff = options.impostor.alphaCutoff;
        const auto generated = GenerateImpostor(*prepared.species, settings);
        if (!generated) {
            result.error = "could not bake impostor atlas: " + generated.error;
            return result;
        }
        std::string metadataPath = TrimProjectPrefix(options.impostor.metadataPath);
        std::string atlasPath = metadataPath;
        if (!EndsWith(atlasPath, ".json")) {
            result.error = "impostor metadata path must end in .json";
            return result;
        }
        atlasPath.resize(atlasPath.size() - 5);
        atlasPath += ".png";
        std::vector<unsigned char> png;
        if (!stbi_write_png_to_func(AppendPngBytes, &png, static_cast<int>(generated.atlas.width),
                static_cast<int>(generated.atlas.height), 4, generated.atlas.rgba.data(),
                static_cast<int>(generated.atlas.width * 4)) || png.empty()) {
            result.error = "could not encode impostor PNG";
            return result;
        }
        const std::string metadata = ImpostorMetadataToJson(*generated.metadata, "project://" + atlasPath) + "\n";
        if (!vfs.WriteFile(atlasPath, png.data(), png.size()) ||
            !vfs.WriteFile(metadataPath, metadata.data(), metadata.size())) {
            result.error = "could not write impostor output files";
            return result;
        }
        result.files.push_back(atlasPath);
        result.files.push_back(metadataPath);
    }

    result.compiled = true;
    return result;
}

} // namespace Crescendo::Grove

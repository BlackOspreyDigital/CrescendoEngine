#include <crescendo/GroveImpostor.hpp>
#include <crescendo/GroveVegetation.hpp>

#include "deps/json/json.hpp"
#include "modules/gltf/GroveModel.hpp"
#include "modules/image/MaterialMipFilter.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>
#include <glm/gtc/constants.hpp>
#include <glm/trigonometric.hpp>

namespace Crescendo::Grove {
namespace {

using Json = nlohmann::json;

bool Finite(double value) { return std::isfinite(value); }

bool Finite3(const glm::vec3& value) {
    return Finite(value.x) && Finite(value.y) && Finite(value.z);
}

uint64_t HashBytes(uint64_t hash, const void* data, std::size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

template<class T>
uint64_t HashValue(uint64_t hash, const T& value) {
    return HashBytes(hash, &value, sizeof(value));
}

uint8_t EncodeSrgb(float value) {
    value = std::clamp(value, 0.0f, 1.0f);
    const float encoded = value <= 0.0031308f ? value * 12.92f : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
    return static_cast<uint8_t>(std::clamp(encoded * 255.0f + 0.5f, 0.0f, 255.0f));
}

double AtlasCoverage(const ImpostorAtlas& atlas) {
    if (atlas.rgba.empty()) return 0.0;
    std::size_t covered = 0;
    for (std::size_t i = 3; i < atlas.rgba.size(); i += 4) {
        if (atlas.rgba[i] >= 128) ++covered;
    }
    return static_cast<double>(covered) / static_cast<double>(atlas.rgba.size() / 4);
}

struct ProjectedVertex {
    glm::vec3 screen{0.0f};
    glm::vec4 color{1.0f};
    glm::vec2 uv{0.0f};
};

float DecodeSrgb(uint8_t value) {
    const float v = static_cast<float>(value) / 255.0f;
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

void RasterizeView(const PreparedLod& lod, const std::vector<const SourceMaterialCapture*>& meshTextures,
                   uint32_t azimuth, uint32_t columns, uint32_t resolution, uint32_t padding,
                   float elevationDegrees, float alphaCutoff, glm::vec3 center, float frameSize,
                   std::vector<uint8_t>& atlas) {
    const float elevation = glm::radians(elevationDegrees);
    const double az = glm::two_pi<double>() * static_cast<double>(azimuth) / static_cast<double>(columns);
    const glm::dvec3 dir(std::cos(elevation) * std::cos(az), std::cos(elevation) * std::sin(az), std::sin(elevation));
    const glm::dvec3 right(-std::sin(az), std::cos(az), 0.0);
    const glm::dvec3 up = glm::normalize(glm::cross(dir, right));
    const uint32_t inner = resolution - 2 * padding;
    if (inner == 0) return;

    std::vector<float> depth(static_cast<std::size_t>(inner) * inner, -std::numeric_limits<float>::infinity());
    const auto project = [&](const MeshVertex& vertex, const glm::vec4& color) {
        const glm::dvec3 q = glm::dvec3(vertex.position) - glm::dvec3(center);
        ProjectedVertex result;
        result.screen.x = static_cast<float>(padding) + static_cast<float>((glm::dot(q, right) / frameSize + 0.5) * inner);
        result.screen.y = static_cast<float>(padding) + static_cast<float>((0.5 - glm::dot(q, up) / frameSize) * inner);
        result.screen.z = static_cast<float>(glm::dot(q, dir));
        result.color = color;
        result.uv = vertex.uv0;
        return result;
    };

    const float minX = static_cast<float>(padding);
    const float maxX = static_cast<float>(padding + inner);
    const std::size_t atlasWidth = static_cast<std::size_t>(columns) * resolution;
    for (std::size_t meshIndex = 0; meshIndex < lod.meshes.size(); ++meshIndex) {
        const auto& mesh = lod.meshes[meshIndex];
        if (mesh.vertices.empty() || mesh.indices.size() < 3) continue;
        const glm::vec4 baseColor = mesh.materialColor;
        const SourceMaterialCapture* texture = meshIndex < meshTextures.size() ? meshTextures[meshIndex] : nullptr;
        for (std::size_t tri = 0; tri + 2 < mesh.indices.size(); tri += 3) {
            const uint32_t ia = mesh.indices[tri];
            const uint32_t ib = mesh.indices[tri + 1];
            const uint32_t ic = mesh.indices[tri + 2];
            if (ia >= mesh.vertices.size() || ib >= mesh.vertices.size() || ic >= mesh.vertices.size()) continue;
            const auto& va = mesh.vertices[ia];
            const auto& vb = mesh.vertices[ib];
            const auto& vc = mesh.vertices[ic];
            const ProjectedVertex a = project(va, baseColor * va.color);
            const ProjectedVertex b = project(vb, baseColor * vb.color);
            const ProjectedVertex c = project(vc, baseColor * vc.color);
            if (a.color.a < alphaCutoff && b.color.a < alphaCutoff && c.color.a < alphaCutoff) continue;
            const float area = (b.screen.x - a.screen.x) * (c.screen.y - a.screen.y) -
                (b.screen.y - a.screen.y) * (c.screen.x - a.screen.x);
            if (std::abs(area) < 1e-6f) continue;
            const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a.screen.x, b.screen.x, c.screen.x})) - padding));
            const int x1 = std::min(static_cast<int>(inner) - 1, static_cast<int>(std::ceil(std::max({a.screen.x, b.screen.x, c.screen.x})) - padding));
            const int y0 = std::max(0, static_cast<int>(std::floor(std::min({a.screen.y, b.screen.y, c.screen.y})) - padding));
            const int y1 = std::min(static_cast<int>(inner) - 1, static_cast<int>(std::ceil(std::max({a.screen.y, b.screen.y, c.screen.y})) - padding));
            if (x0 > x1 || y0 > y1) continue;
            for (int y = y0; y <= y1; ++y) {
                const float py = static_cast<float>(y) + 0.5f + static_cast<float>(padding);
                if (py < minX || py > maxX) continue;
                for (int x = x0; x <= x1; ++x) {
                    const float px = static_cast<float>(x) + 0.5f + static_cast<float>(padding);
                    if (px < minX || px > maxX) continue;
                    const float w0 = ((b.screen.x - px) * (c.screen.y - py) - (b.screen.y - py) * (c.screen.x - px)) / area;
                    const float w1 = ((c.screen.x - px) * (a.screen.y - py) - (c.screen.y - py) * (a.screen.x - px)) / area;
                    const float w2 = 1.0f - w0 - w1;
                    if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f) continue;
                    const float z = w0 * a.screen.z + w1 * b.screen.z + w2 * c.screen.z;
                    const std::size_t depthIndex = static_cast<std::size_t>(y) * inner + static_cast<std::size_t>(x);
                    if (z <= depth[depthIndex]) continue;
                    glm::vec4 color = w0 * a.color + w1 * b.color + w2 * c.color;
                    if (texture && texture->width > 0 && texture->height > 0 && !texture->rgba.empty()) {
                        const float u = w0 * a.uv.x + w1 * b.uv.x + w2 * c.uv.x;
                        const float v = w0 * a.uv.y + w1 * b.uv.y + w2 * c.uv.y;
                        const float wrappedU = u - std::floor(u);
                        const float wrappedV = v - std::floor(v);
                        const uint32_t tx = std::min(texture->width - 1,
                            static_cast<uint32_t>(wrappedU * static_cast<float>(texture->width)));
                        const uint32_t ty = std::min(texture->height - 1,
                            static_cast<uint32_t>(wrappedV * static_cast<float>(texture->height)));
                        const uint8_t* texel = texture->rgba.data() + (static_cast<std::size_t>(ty) * texture->width + tx) * 4;
                        color.r *= DecodeSrgb(texel[0]);
                        color.g *= DecodeSrgb(texel[1]);
                        color.b *= DecodeSrgb(texel[2]);
                        color.a *= static_cast<float>(texel[3]) / 255.0f;
                    }
                    if (color.a < alphaCutoff) continue;
                    depth[depthIndex] = z;
                    const std::size_t pixel = (static_cast<std::size_t>(padding + y) * atlasWidth +
                        static_cast<std::size_t>(azimuth) * resolution + static_cast<std::size_t>(padding + x)) * 4;
                    atlas[pixel + 0] = EncodeSrgb(color.r);
                    atlas[pixel + 1] = EncodeSrgb(color.g);
                    atlas[pixel + 2] = EncodeSrgb(color.b);
                    atlas[pixel + 3] = 255;
                }
            }
        }
    }
}

bool ReadNumber(const Json& object, const char* key, double& out, bool required, std::string& error) {
    const auto it = object.find(key);
    if (it == object.end()) {
        if (required) error = std::string("impostor field '") + key + "' is required";
        return !required;
    }
    if (!it->is_number() || !Finite(it->get<double>())) {
        error = std::string("impostor field '") + key + "' must be finite";
        return false;
    }
    out = it->get<double>();
    return true;
}

bool ReadUnsigned(const Json& object, const char* key, uint32_t& out, bool required, std::string& error) {
    const auto it = object.find(key);
    if (it == object.end()) {
        if (required) error = std::string("impostor field '") + key + "' is required";
        return !required;
    }
    if (!it->is_number_unsigned()) {
        error = std::string("impostor field '") + key + "' must be an unsigned integer";
        return false;
    }
    const uint64_t value = it->get<uint64_t>();
    if (value > std::numeric_limits<uint32_t>::max()) {
        error = std::string("impostor field '") + key + "' is out of range";
        return false;
    }
    out = static_cast<uint32_t>(value);
    return true;
}

} // namespace

bool ValidateImpostorSettings(const ImpostorSettings& settings, std::string* error) {
    const auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return false;
    };
    if (settings.azimuthCount < 1 || settings.azimuthCount > 32)
        return fail("impostor azimuth count must be between 1 and 32");
    if (settings.viewResolution < 32 || settings.viewResolution > 2048)
        return fail("impostor view resolution must be between 32 and 2048");
    if (settings.padding * 2 >= settings.viewResolution)
        return fail("impostor padding must leave at least one interior pixel");
    if (static_cast<uint64_t>(settings.azimuthCount) * settings.viewResolution > 16384)
        return fail("impostor atlas width exceeds the 16384 pixel limit");
    if (!Finite(settings.elevationDegrees) || settings.elevationDegrees < -80.0f || settings.elevationDegrees > 80.0f)
        return fail("impostor elevation must be between -80 and 80 degrees");
    if (!Finite(settings.framingPadding) || settings.framingPadding < 0.0f || settings.framingPadding > 2.0f)
        return fail("impostor framing padding must be between 0 and 2");
    if (!Finite(settings.alphaCutoff) || settings.alphaCutoff <= 0.0f || settings.alphaCutoff > 1.0f)
        return fail("impostor alpha cutoff must be in (0, 1]");
    return true;
}

ImpostorResult GenerateImpostor(const PreparedSpecies& species, const ImpostorSettings& settings) {
    ImpostorResult result;
    std::string error;
    if (!ValidateImpostorSettings(settings, &error)) {
        result.error = error;
        return result;
    }
    if (settings.variant >= species.variants.size()) {
        result.error = "impostor variant index is out of range";
        return result;
    }
    const auto& variant = species.variants[settings.variant];
    if (settings.lod >= variant.lods.size()) {
        result.error = "impostor LOD index is out of range";
        return result;
    }
    const auto& lod = variant.lods[settings.lod];
    if (!Finite3(lod.bounds.min) || !Finite3(lod.bounds.max) ||
        lod.bounds.min.x > lod.bounds.max.x || lod.bounds.min.y > lod.bounds.max.y || lod.bounds.min.z > lod.bounds.max.z) {
        result.error = "impostor bounds are invalid";
        return result;
    }

    const glm::vec3 center = (lod.bounds.min + lod.bounds.max) * 0.5f;
    const glm::vec3 extent = lod.bounds.max - lod.bounds.min;
    const float rawSize = std::max({extent.x, extent.y, extent.z, 0.01f});
    const float frameSize = rawSize * (1.0f + 2.0f * settings.framingPadding);
    const uint32_t resolution = settings.viewResolution;
    const uint32_t width = settings.azimuthCount * resolution;
    const uint32_t height = resolution;
    const uint64_t pixels = static_cast<uint64_t>(width) * height;
    if (pixels > 16'000'000u || pixels == 0) {
        result.error = "impostor atlas exceeds the pixel budget";
        return result;
    }

    ImpostorAtlas atlas;
    atlas.width = width;
    atlas.height = height;
    atlas.rgba.assign(static_cast<std::size_t>(pixels) * 4, 0);
    std::vector<SourceMaterialCapture> captures(species.sources.size());
    std::vector<bool> captured(species.sources.size(), false);
    std::vector<const SourceMaterialCapture*> meshTextures(lod.meshes.size(), nullptr);
    for (std::size_t meshIndex = 0; meshIndex < lod.meshes.size(); ++meshIndex) {
        const uint32_t sourceIndex = lod.meshes[meshIndex].materialSource;
        if (sourceIndex >= species.sources.size()) continue;
        if (!captured[sourceIndex]) {
            std::string captureError;
            LoadSourceMaterialCapture(species.sources[sourceIndex], captures[sourceIndex], captureError);
            captured[sourceIndex] = true;
        }
        if (captures[sourceIndex].width > 0) meshTextures[meshIndex] = &captures[sourceIndex];
    }
    for (uint32_t view = 0; view < settings.azimuthCount; ++view) {
        RasterizeView(lod, meshTextures, view, settings.azimuthCount, resolution, settings.padding,
            settings.elevationDegrees, settings.alphaCutoff, center, frameSize, atlas.rgba);
    }

    ImpostorMetadata metadata;
    metadata.schemaVersion = ImpostorSchemaVersion;
    metadata.speciesId = species.id;
    metadata.speciesHash = HashPreparedSpecies(species);
    metadata.variant = settings.variant;
    metadata.lod = settings.lod;
    metadata.azimuthCount = settings.azimuthCount;
    metadata.viewResolution = resolution;
    metadata.padding = settings.padding;
    metadata.columns = settings.azimuthCount;
    metadata.rows = 1;
    metadata.atlasWidth = width;
    metadata.atlasHeight = height;
    metadata.elevationDegrees = settings.elevationDegrees;
    metadata.framingPadding = settings.framingPadding;
    metadata.alphaCutoff = settings.alphaCutoff;
    metadata.frameCenter = center;
    metadata.frameSize = frameSize;
    metadata.alphaCoverage = AtlasCoverage(atlas);

    // Validate the alpha silhouette through a role-correct sRGB color mip chain.
    ImpostorAtlas mip = atlas;
    uint32_t mipLevels = 1;
    while (mip.width > 1 || mip.height > 1) {
        const uint32_t nextWidth = std::max(1u, mip.width / 2);
        const uint32_t nextHeight = std::max(1u, mip.height / 2);
        ImpostorAtlas next;
        next.width = nextWidth;
        next.height = nextHeight;
        next.rgba.resize(static_cast<std::size_t>(nextWidth) * nextHeight * 4);
        filterMaterialMip(mip.rgba.data(), mip.width, mip.height, next.rgba.data(), MaterialTextureRole::Color);
        mip = std::move(next);
        ++mipLevels;
    }
    metadata.mipLevels = mipLevels;
    metadata.deepestMipAlphaCoverage = AtlasCoverage(mip);

    uint64_t hash = 14695981039346656037ULL;
    hash = HashValue(hash, metadata.schemaVersion);
    hash = HashValue(hash, metadata.speciesHash);
    hash = HashValue(hash, metadata.variant);
    hash = HashValue(hash, metadata.lod);
    hash = HashValue(hash, metadata.azimuthCount);
    hash = HashValue(hash, metadata.viewResolution);
    hash = HashValue(hash, metadata.padding);
    hash = HashValue(hash, metadata.atlasWidth);
    hash = HashValue(hash, metadata.atlasHeight);
    hash = HashValue(hash, metadata.frameSize);
    hash = HashBytes(hash, atlas.rgba.data(), atlas.rgba.size());
    metadata.atlasHash = hash;

    result.metadata = std::move(metadata);
    result.atlas = std::move(atlas);
    return result;
}

std::string ImpostorMetadataToJson(const ImpostorMetadata& metadata, const std::string& atlasPath) {
    Json json;
    json["SchemaVersion"] = metadata.schemaVersion;
    json["SpeciesId"] = metadata.speciesId;
    json["SpeciesHash"] = metadata.speciesHash;
    json["Variant"] = metadata.variant;
    json["Lod"] = metadata.lod;
    json["AzimuthCount"] = metadata.azimuthCount;
    json["ViewResolution"] = metadata.viewResolution;
    json["Padding"] = metadata.padding;
    json["Columns"] = metadata.columns;
    json["Rows"] = metadata.rows;
    json["AtlasWidth"] = metadata.atlasWidth;
    json["AtlasHeight"] = metadata.atlasHeight;
    json["ElevationDegrees"] = metadata.elevationDegrees;
    json["FramingPadding"] = metadata.framingPadding;
    json["AlphaCutoff"] = metadata.alphaCutoff;
    json["FrameCenter"] = {metadata.frameCenter.x, metadata.frameCenter.y, metadata.frameCenter.z};
    json["FrameSize"] = metadata.frameSize;
    json["AtlasHash"] = metadata.atlasHash;
    json["AlphaCoverage"] = metadata.alphaCoverage;
    json["MipLevels"] = metadata.mipLevels;
    json["DeepestMipAlphaCoverage"] = metadata.deepestMipAlphaCoverage;
    json["Atlas"] = atlasPath;
    return json.dump(2);
}

ImpostorMetadataResult ParseImpostorMetadata(std::string_view jsonText) {
    ImpostorMetadataResult result;
    Json json;
    try {
        json = Json::parse(jsonText.begin(), jsonText.end());
    } catch (const std::exception& error) {
        result.error = std::string("invalid impostor JSON: ") + error.what();
        return result;
    }
    if (!json.is_object()) {
        result.error = "impostor metadata must be a JSON object";
        return result;
    }
    ImpostorMetadata metadata;
    std::string error;
    if (!ReadUnsigned(json, "SchemaVersion", metadata.schemaVersion, true, error) ||
        !ReadUnsigned(json, "Variant", metadata.variant, true, error) ||
        !ReadUnsigned(json, "Lod", metadata.lod, true, error) ||
        !ReadUnsigned(json, "AzimuthCount", metadata.azimuthCount, true, error) ||
        !ReadUnsigned(json, "ViewResolution", metadata.viewResolution, true, error) ||
        !ReadUnsigned(json, "Padding", metadata.padding, true, error) ||
        !ReadUnsigned(json, "Columns", metadata.columns, true, error) ||
        !ReadUnsigned(json, "Rows", metadata.rows, true, error) ||
        !ReadUnsigned(json, "AtlasWidth", metadata.atlasWidth, true, error) ||
        !ReadUnsigned(json, "AtlasHeight", metadata.atlasHeight, true, error) ||
        !ReadUnsigned(json, "MipLevels", metadata.mipLevels, true, error)) {
        result.error = error;
        return result;
    }
    if (metadata.schemaVersion != ImpostorSchemaVersion) {
        result.error = "unsupported impostor schema version";
        return result;
    }
    if (metadata.columns == 0 || metadata.rows == 0 || metadata.azimuthCount == 0 ||
        metadata.atlasWidth != metadata.columns * metadata.viewResolution ||
        metadata.atlasHeight != metadata.rows * metadata.viewResolution ||
        metadata.atlasWidth == 0 || metadata.atlasHeight == 0 ||
        metadata.columns * metadata.rows < metadata.azimuthCount) {
        result.error = "impostor atlas layout is inconsistent";
        return result;
    }
    double elevation = 0.0, framing = 0.0, cutoff = 0.5, frameSize = 0.0;
    if (!ReadNumber(json, "ElevationDegrees", elevation, true, error) ||
        !ReadNumber(json, "FramingPadding", framing, true, error) ||
        !ReadNumber(json, "AlphaCutoff", cutoff, true, error) ||
        !ReadNumber(json, "FrameSize", frameSize, true, error) ||
        !ReadNumber(json, "AlphaCoverage", metadata.alphaCoverage, true, error) ||
        !ReadNumber(json, "DeepestMipAlphaCoverage", metadata.deepestMipAlphaCoverage, true, error)) {
        result.error = error;
        return result;
    }
    metadata.elevationDegrees = static_cast<float>(elevation);
    metadata.framingPadding = static_cast<float>(framing);
    metadata.alphaCutoff = static_cast<float>(cutoff);
    metadata.frameSize = static_cast<float>(frameSize);
    if (metadata.frameSize <= 0.0f || metadata.alphaCutoff <= 0.0f || metadata.alphaCutoff > 1.0f) {
        result.error = "impostor framing or alpha cutoff is invalid";
        return result;
    }
    const auto center = json.find("FrameCenter");
    if (center != json.end() && center->is_array() && center->size() == 3 &&
        (*center)[0].is_number() && (*center)[1].is_number() && (*center)[2].is_number()) {
        metadata.frameCenter = {(*center)[0].get<float>(), (*center)[1].get<float>(), (*center)[2].get<float>()};
        if (!Finite3(metadata.frameCenter)) {
            result.error = "impostor frame center must be finite";
            return result;
        }
    } else {
        result.error = "impostor FrameCenter must be a three-number array";
        return result;
    }
    if (const auto species = json.find("SpeciesId"); species != json.end() && species->is_string())
        metadata.speciesId = species->get<std::string>();
    if (const auto hash = json.find("SpeciesHash"); hash != json.end() && hash->is_number_unsigned())
        metadata.speciesHash = hash->get<uint64_t>();
    if (const auto hash = json.find("AtlasHash"); hash != json.end() && hash->is_number_unsigned())
        metadata.atlasHash = hash->get<uint64_t>();
    if (const auto atlas = json.find("Atlas"); atlas != json.end() && atlas->is_string())
        metadata.atlasPath = atlas->get<std::string>();
    if (metadata.atlasPath.empty()) {
        result.error = "impostor Atlas path is required";
        return result;
    }
    if (!ValidateImpostorSettings({metadata.variant, metadata.lod, metadata.azimuthCount, metadata.viewResolution,
                                   metadata.padding, metadata.elevationDegrees, metadata.framingPadding,
                                   metadata.alphaCutoff}, &error)) {
        result.error = error;
        return result;
    }
    result.metadata = std::move(metadata);
    return result;
}

} // namespace Crescendo::Grove

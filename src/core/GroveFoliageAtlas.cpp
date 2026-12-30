#include <crescendo/GroveFoliageAtlas.hpp>

#include <crescendo/VirtualFileSystem.hpp>
#include "deps/json/json.hpp"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "deps/stb/stb_image.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <set>
#include <string>
#include <utility>

namespace Crescendo::Grove {
namespace {

using Json = nlohmann::json;
using OrderedJson = nlohmann::ordered_json;

bool Finite(double value) { return std::isfinite(value); }

bool LooksLikeId(std::string_view value) {
    if (value.empty() || value.size() > 64) return false;
    for (const char c : value) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

bool HasSuffix(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

bool LooksLikeProjectFile(std::string_view value, std::initializer_list<std::string_view> suffixes) {
    constexpr std::string_view project = "project://";
    if (value.rfind(project, 0) == 0) value.remove_prefix(project.size());
    if (value.empty() || value.front() == '/' || value.find_first_of("\\:<>\"|?*") != std::string_view::npos)
        return false;
    for (const unsigned char c : value) {
        if (c < 0x20 || c == 0x7f) return false;
    }
    bool matched = false;
    for (const auto suffix : suffixes) matched |= HasSuffix(value, suffix);
    if (!matched) return false;
    for (std::size_t start = 0; start < value.size();) {
        const auto slash = value.find('/', start);
        const auto segment = value.substr(start, slash == std::string_view::npos ? value.size() - start : slash - start);
        if (segment.empty() || segment.back() == '.' || segment.back() == ' ') return false;
        if (slash == std::string_view::npos) break;
        start = slash + 1;
    }
    return true;
}

bool LooksLikeAtlasTexture(std::string_view value) {
    constexpr std::string_view project = "project://";
    if (value.rfind(project, 0) == 0) value.remove_prefix(project.size());
    return HasSuffix(value, ".png") || HasSuffix(value, ".jpg") || HasSuffix(value, ".jpeg") ||
           LooksLikeProjectFile(value, {".jpeg"});
}

bool Fail(std::string& error, std::string_view path, std::string_view message) {
    error = std::string(path.empty() ? "$" : path) + ": " + std::string(message);
    return false;
}

bool CheckObject(const Json& value, const std::string& path, std::initializer_list<std::string_view> allowed,
                 std::initializer_list<std::string_view> required, std::string& error) {
    if (!value.is_object()) return Fail(error, path, "expected an object");
    for (const auto& [key, item] : value.items()) {
        (void)item;
        bool known = false;
        for (const auto name : allowed) known |= key == name;
        if (!known) return Fail(error, path + "." + key, "unknown field");
    }
    for (const auto name : required) {
        if (!value.contains(std::string(name))) return Fail(error, path + "." + std::string(name), "required field is missing");
    }
    return true;
}

bool ReadString(const Json& value, const std::string& path, std::string& out, std::string& error) {
    if (!value.is_string()) return Fail(error, path, "expected a string");
    out = value.get<std::string>();
    return true;
}

bool ReadBool(const Json& value, const std::string& path, bool& out, std::string& error) {
    if (!value.is_boolean()) return Fail(error, path, "expected a boolean");
    out = value.get<bool>();
    return true;
}

bool ReadNumber(const Json& value, const std::string& path, double& out, std::string& error) {
    if (!value.is_number() || !Finite(value.get<double>())) return Fail(error, path, "expected a finite number");
    out = value.get<double>();
    return true;
}

bool ReadUint(const Json& value, const std::string& path, uint32_t& out, std::string& error) {
    if (value.is_number_unsigned()) {
        const uint64_t number = value.get<uint64_t>();
        if (number > std::numeric_limits<uint32_t>::max()) return Fail(error, path, "integer is out of range");
        out = static_cast<uint32_t>(number);
        return true;
    }
    if (value.is_number_integer() && value.get<int64_t>() >= 0) {
        const uint64_t number = static_cast<uint64_t>(value.get<int64_t>());
        if (number > std::numeric_limits<uint32_t>::max()) return Fail(error, path, "integer is out of range");
        out = static_cast<uint32_t>(number);
        return true;
    }
    return Fail(error, path, "expected a non-negative integer");
}

uint64_t Mix64(uint64_t key) {
    key = (key ^ (key >> 30)) * 0xbf58476d1ce4e5b9ULL;
    key = (key ^ (key >> 27)) * 0x94d049bb133111ebULL;
    return key ^ (key >> 31);
}

bool ResolveAtlasPath(std::string_view path, std::string& error) {
    auto canonical = VirtualFileSystem::Get().CanonicalProjectReference(path, &error);
    if (!canonical.empty() && !HasSuffix(canonical, ".groveatlas.json")) {
        error = "expected a .groveatlas.json project path";
        canonical.clear();
    }
    return !canonical.empty();
}

bool ParseRegion(const Json& value, const std::string& path, FoliageAtlasRegion& region, std::string& error) {
    if (!CheckObject(value, path,
            {"id", "uv", "pivot", "width", "height", "weight", "allow_rotation", "allow_mirror", "enabled"},
            {"id", "uv"}, error)) return false;
    if (!ReadString(value["id"], path + ".id", region.id, error)) return false;
    const auto& uv = value["uv"];
    if (!uv.is_array() || uv.size() != 4) return Fail(error, path + ".uv", "expected [u0, v0, u1, v1]");
    if (!ReadNumber(uv[0], path + ".uv[0]", region.u0, error) ||
        !ReadNumber(uv[1], path + ".uv[1]", region.v0, error) ||
        !ReadNumber(uv[2], path + ".uv[2]", region.u1, error) ||
        !ReadNumber(uv[3], path + ".uv[3]", region.v1, error)) return false;
    if (const auto it = value.find("pivot"); it != value.end()) {
        if (!it->is_array() || it->size() != 2) return Fail(error, path + ".pivot", "expected [u, v]");
        if (!ReadNumber((*it)[0], path + ".pivot[0]", region.pivotU, error) ||
            !ReadNumber((*it)[1], path + ".pivot[1]", region.pivotV, error)) return false;
    }
    if (const auto it = value.find("width"); it != value.end() &&
        !ReadNumber(*it, path + ".width", region.width, error)) return false;
    if (const auto it = value.find("height"); it != value.end() &&
        !ReadNumber(*it, path + ".height", region.height, error)) return false;
    if (const auto it = value.find("weight"); it != value.end() &&
        !ReadNumber(*it, path + ".weight", region.weight, error)) return false;
    if (const auto it = value.find("allow_rotation"); it != value.end() &&
        !ReadBool(*it, path + ".allow_rotation", region.allowRotation, error)) return false;
    if (const auto it = value.find("allow_mirror"); it != value.end() &&
        !ReadBool(*it, path + ".allow_mirror", region.allowMirror, error)) return false;
    if (const auto it = value.find("enabled"); it != value.end() &&
        !ReadBool(*it, path + ".enabled", region.enabled, error)) return false;
    return true;
}

OrderedJson RegionJson(const FoliageAtlasRegion& region) {
    return OrderedJson{
        {"id", region.id},
        {"uv", OrderedJson::array({region.u0, region.v0, region.u1, region.v1})},
        {"pivot", OrderedJson::array({region.pivotU, region.pivotV})},
        {"width", region.width},
        {"height", region.height},
        {"weight", region.weight},
        {"allow_rotation", region.allowRotation},
        {"allow_mirror", region.allowMirror},
        {"enabled", region.enabled},
    };
}

bool ValidateRegion(const FoliageAtlasRegion& region, const std::string& path, const FoliageAtlas& atlas,
                    std::string& error) {
    if (!LooksLikeId(region.id)) return Fail(error, path + ".id", "expected 1 to 64 ASCII letters, digits, '_' or '-'");
    if (!Finite(region.u0) || !Finite(region.v0) || !Finite(region.u1) || !Finite(region.v1))
        return Fail(error, path + ".uv", "UV coordinates must be finite");
    if (region.u0 < 0.0 || region.v0 < 0.0 || region.u1 > 1.0 || region.v1 > 1.0)
        return Fail(error, path + ".uv", "UV coordinates must stay within normalized [0, 1] bounds");
    if (!(region.u1 > region.u0) || !(region.v1 > region.v0))
        return Fail(error, path + ".uv", "region must have positive width and height");
    if (atlas.uvInset < 0.0) return Fail(error, path, "atlas uv_inset is invalid");
    if (region.u1 - region.u0 <= 2.0 * atlas.uvInset + 1e-5 ||
        region.v1 - region.v0 <= 2.0 * atlas.uvInset + 1e-5)
        return Fail(error, path + ".uv", "region is too small for the configured UV inset");
    if (atlas.textureWidth > 0 && atlas.textureHeight > 0) {
        if ((region.u1 - region.u0) * static_cast<double>(atlas.textureWidth) < 1.0 ||
            (region.v1 - region.v0) * static_cast<double>(atlas.textureHeight) < 1.0)
            return Fail(error, path + ".uv", "region must cover at least one texture pixel");
    }
    if (!Finite(region.pivotU) || !Finite(region.pivotV) || region.pivotU < 0.0 || region.pivotU > 1.0 ||
        region.pivotV < 0.0 || region.pivotV > 1.0)
        return Fail(error, path + ".pivot", "pivot must stay within normalized [0, 1] bounds");
    if (!Finite(region.width) || region.width < 0.001 || region.width > 100.0)
        return Fail(error, path + ".width", "expected physical width in [0.001, 100] metres");
    if (!Finite(region.height) || region.height < 0.001 || region.height > 100.0)
        return Fail(error, path + ".height", "expected physical height in [0.001, 100] metres");
    if (!Finite(region.weight) || region.weight < 0.0 || region.weight > 1'000'000.0)
        return Fail(error, path + ".weight", "expected selection weight in [0, 1000000]");
    return true;
}

} // namespace

bool FoliageAtlas::Validate(std::string* error) const {
    std::string local;
    const auto fail = [&](std::string message) {
        if (error) *error = std::move(message);
        return false;
    };
    if (schemaVersion != FoliageAtlasSchemaVersion) return fail("$.schema_version: unsupported foliage atlas schema version");
    if (!LooksLikeId(id)) return fail("$.id: expected 1 to 64 ASCII letters, digits, '_' or '-'");
    if (name.size() > 128 || name.find('\0') != std::string::npos)
        return fail("$.name: expected at most 128 UTF-8 characters");
    if (!LooksLikeAtlasTexture(texture))
        return fail("$.texture: expected a project-relative .png/.jpg/.jpeg path");
    if ((textureWidth == 0) != (textureHeight == 0))
        return fail("$.texture_width: texture dimensions must be both set or both zero");
    if (textureWidth > 32768 || textureHeight > 32768)
        return fail("$.texture_width: texture dimensions exceed supported bounds");
    if (!std::isfinite(alphaCutoff) || alphaCutoff <= 0.0f || alphaCutoff > 1.0f)
        return fail("$.alpha_cutoff: expected a value in (0, 1]");
    if (paddingPixels > 64) return fail("$.padding_pixels: expected a value in [0, 64]");
    if (!Finite(uvInset) || uvInset < 0.0 || uvInset > 0.25)
        return fail("$.uv_inset: expected a value in [0, 0.25]");
    if (regions.empty() || regions.size() > MaxFoliageAtlasRegions)
        return fail("$.regions: expected 1 to 64 regions");
    std::set<std::string> ids;
    double totalWeight = 0.0;
    for (std::size_t i = 0; i < regions.size(); ++i) {
        const auto& region = regions[i];
        const std::string path = "regions[" + std::to_string(i) + "]";
        if (!ValidateRegion(region, path, *this, local)) return fail(local);
        if (!ids.insert(region.id).second) return fail(path + ".id: duplicate region id '" + region.id + "'");
        if (region.enabled) totalWeight += region.weight;
    }
    if (!(totalWeight > 0.0)) return fail("$.regions: at least one enabled region needs a positive weight");
    if (error) error->clear();
    return true;
}

std::string FoliageAtlas::ToJson() const {
    OrderedJson document{
        {"schema_version", schemaVersion},
        {"id", id},
        {"name", name},
        {"texture", texture},
        {"alpha_cutoff", alphaCutoff},
        {"double_sided", doubleSided},
        {"padding_pixels", paddingPixels},
        {"uv_inset", uvInset},
        {"regions", OrderedJson::array()},
    };
    if (textureWidth > 0 && textureHeight > 0) {
        document["texture_width"] = textureWidth;
        document["texture_height"] = textureHeight;
    }
    for (const auto& region : regions) document["regions"].push_back(RegionJson(region));
    return document.dump(2) + '\n';
}

FoliageAtlasResult ParseFoliageAtlas(std::string_view jsonText) {
    if (jsonText.size() > MaxFoliageAtlasBytes)
        return {std::nullopt, ".groveatlas.json exceeds " + std::to_string(MaxFoliageAtlasBytes) + " bytes"};
    if (jsonText.find('\0') != std::string_view::npos)
        return {std::nullopt, ".groveatlas.json contains a NUL byte"};
    Json document;
    try {
        document = Json::parse(jsonText.begin(), jsonText.end());
    } catch (const Json::exception& exception) {
        return {std::nullopt, std::string("Malformed .groveatlas.json: ") + exception.what()};
    }
    FoliageAtlas atlas;
    std::string error;
    if (!CheckObject(document, "$",
            {"schema_version", "id", "name", "texture", "texture_width", "texture_height", "alpha_cutoff",
             "double_sided", "padding_pixels", "uv_inset", "regions"},
            {"schema_version", "id", "texture", "regions"}, error))
        return {std::nullopt, error};
    if (!ReadUint(document["schema_version"], "$.schema_version", atlas.schemaVersion, error))
        return {std::nullopt, error};
    if (!ReadString(document["id"], "$.id", atlas.id, error)) return {std::nullopt, error};
    if (const auto it = document.find("name"); it != document.end() &&
        !ReadString(*it, "$.name", atlas.name, error)) return {std::nullopt, error};
    if (!ReadString(document["texture"], "$.texture", atlas.texture, error)) return {std::nullopt, error};
    if (const auto it = document.find("texture_width"); it != document.end() &&
        !ReadUint(*it, "$.texture_width", atlas.textureWidth, error)) return {std::nullopt, error};
    if (const auto it = document.find("texture_height"); it != document.end() &&
        !ReadUint(*it, "$.texture_height", atlas.textureHeight, error)) return {std::nullopt, error};
    if (const auto it = document.find("alpha_cutoff"); it != document.end()) {
        double cutoff = atlas.alphaCutoff;
        if (!ReadNumber(*it, "$.alpha_cutoff", cutoff, error)) return {std::nullopt, error};
        atlas.alphaCutoff = static_cast<float>(cutoff);
    }
    if (const auto it = document.find("double_sided"); it != document.end() &&
        !ReadBool(*it, "$.double_sided", atlas.doubleSided, error)) return {std::nullopt, error};
    if (const auto it = document.find("padding_pixels"); it != document.end() &&
        !ReadUint(*it, "$.padding_pixels", atlas.paddingPixels, error)) return {std::nullopt, error};
    if (const auto it = document.find("uv_inset"); it != document.end() &&
        !ReadNumber(*it, "$.uv_inset", atlas.uvInset, error)) return {std::nullopt, error};
    const auto& regions = document["regions"];
    if (!regions.is_array() || regions.empty() || regions.size() > MaxFoliageAtlasRegions)
        return {std::nullopt, "$.regions: expected 1 to 64 regions"};
    atlas.regions.resize(regions.size());
    for (std::size_t i = 0; i < regions.size(); ++i) {
        if (!ParseRegion(regions[i], "$.regions[" + std::to_string(i) + "]", atlas.regions[i], error))
            return {std::nullopt, error};
    }
    if (!atlas.Validate(&error)) return {std::nullopt, error};
    return {std::move(atlas), {}};
}

FoliageAtlasResult LoadFoliageAtlas(std::string_view projectPath) {
    auto& vfs = VirtualFileSystem::Get();
    std::string error;
    if (!ResolveAtlasPath(projectPath, error))
        return {std::nullopt, "Could not resolve .groveatlas.json asset '" + std::string(projectPath) + "': " + error};
    const auto canonical = vfs.CanonicalProjectReference(projectPath, &error);
    if (canonical.empty()) return {std::nullopt, "Could not resolve .groveatlas.json asset: " + error};
    const auto size = vfs.FileSize(canonical);
    if (!size) return {std::nullopt, "Foliage atlas not found: " + canonical};
    if (*size > MaxFoliageAtlasBytes)
        return {std::nullopt, "Foliage atlas exceeds " + std::to_string(MaxFoliageAtlasBytes) + " bytes: " + canonical};
    const auto bytes = vfs.ReadFile(canonical);
    if (bytes.size() != *size) return {std::nullopt, "Could not read complete foliage atlas: " + canonical};
    auto parsed = ParseFoliageAtlas(std::string_view(bytes.data(), bytes.size()));
    if (!parsed) return {std::nullopt, "In foliage atlas '" + canonical + "': " + parsed.error};
    return parsed;
}

bool FoliageAtlas::Save(std::string_view projectPath, std::string* error) const {
    const auto fail = [&](std::string message) {
        if (error) *error = std::move(message);
        return false;
    };
    std::string local;
    if (!Validate(&local)) return fail(local);
    if (!ResolveAtlasPath(projectPath, local))
        return fail("Could not resolve .groveatlas.json destination '" + std::string(projectPath) + "': " + local);
    std::string text;
    try {
        text = ToJson();
    } catch (const Json::exception& exception) {
        return fail(std::string("Could not encode foliage atlas: ") + exception.what());
    }
    if (text.size() > MaxFoliageAtlasBytes) return fail("Foliage atlas exceeds maximum encoded size");
    const auto canonical = VirtualFileSystem::Get().CanonicalProjectReference(projectPath, &local);
    if (canonical.empty()) return fail("Could not resolve foliage atlas destination: " + local);
    if (!VirtualFileSystem::Get().WriteFile(canonical, text.data(), text.size()))
        return fail("Could not write foliage atlas asset: " + canonical);
    if (error) error->clear();
    return true;
}

std::optional<FoliageAtlasUvRect> ResolveFoliageAtlasUv(const FoliageAtlas& atlas,
                                                         const FoliageAtlasRegion& region) {
    const double inset = std::max(0.0, atlas.uvInset);
    FoliageAtlasUvRect rect{region.u0 + inset, region.v0 + inset, region.u1 - inset, region.v1 - inset};
    if (!(rect.u1 > rect.u0) || !(rect.v1 > rect.v0)) return std::nullopt;
    if (rect.u0 < 0.0 || rect.v0 < 0.0 || rect.u1 > 1.0 || rect.v1 > 1.0) return std::nullopt;
    return rect;
}

const FoliageAtlasRegion* SelectFoliageAtlasRegion(const FoliageAtlas& atlas, uint64_t seed) {
    double total = 0.0;
    for (const auto& region : atlas.regions) {
        if (region.enabled && region.weight > 0.0) total += region.weight;
    }
    if (!(total > 0.0)) return nullptr;
    const uint64_t mixed = Mix64(seed ^ 0x9e3779b97f4a7c15ULL);
    const double unit = static_cast<double>(mixed >> 11) / 9007199254740992.0;
    double target = unit * total;
    const FoliageAtlasRegion* fallback = nullptr;
    for (const auto& region : atlas.regions) {
        if (!region.enabled || region.weight <= 0.0) continue;
        if (!fallback) fallback = &region;
        if (target < region.weight) return &region;
        target -= region.weight;
    }
    return fallback;
}

double FoliageAtlasRegionAspect(const FoliageAtlas& atlas, const FoliageAtlasRegion& region) {
    const double width = region.u1 - region.u0;
    const double height = region.v1 - region.v0;
    if (!(width > 0.0) || !(height > 0.0)) return 1.0;
    if (atlas.textureWidth > 0 && atlas.textureHeight > 0) {
        const double pixelAspect = (width * static_cast<double>(atlas.textureWidth)) /
                                   (height * static_cast<double>(atlas.textureHeight));
        if (pixelAspect > 0.0) return pixelAspect;
    }
    if (region.width > 0.0 && region.height > 0.0) return region.width / region.height;
    return 1.0;
}

bool ReadFoliageAtlasTextureInfo(std::string_view projectPath, uint32_t& width, uint32_t& height,
                                 std::string* error) {
    width = 0;
    height = 0;
    const auto fail = [&](std::string message) {
        if (error) *error = std::move(message);
        return false;
    };
    auto& vfs = VirtualFileSystem::Get();
    std::string local;
    const auto canonical = vfs.CanonicalProjectReference(projectPath, &local);
    if (canonical.empty()) return fail("Could not resolve texture '" + std::string(projectPath) + "': " + local);
    const auto bytes = vfs.ReadFile(canonical);
    if (bytes.empty()) return fail("Could not read texture: " + canonical);
    int decodedWidth = 0;
    int decodedHeight = 0;
    if (!stbi_info_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),
                               static_cast<int>(bytes.size()), &decodedWidth, &decodedHeight, nullptr))
        return fail("Could not decode texture header: " + canonical);
    if (decodedWidth <= 0 || decodedHeight <= 0) return fail("Texture has invalid dimensions: " + canonical);
    width = static_cast<uint32_t>(decodedWidth);
    height = static_cast<uint32_t>(decodedHeight);
    if (error) error->clear();
    return true;
}

} // namespace Crescendo::Grove

#pragma once

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Crescendo::Grove {

inline constexpr uint32_t FoliageAtlasSchemaVersion = 1;
inline constexpr std::size_t MaxFoliageAtlasRegions = 64;
inline constexpr std::size_t MaxFoliageAtlasBytes = 128 * 1024;

// Reusable foliage atlas source asset (.groveatlas.json). Regions are stored in
// normalized texture space with the origin at the top-left corner (u right,
// v down), matching existing card UVs. Pivots are normalized inside the region.
struct FoliageAtlasRegion {
    std::string id;
    double u0 = 0.0;
    double v0 = 0.0;
    double u1 = 1.0;
    double v1 = 1.0;
    double pivotU = 0.5;
    double pivotV = 1.0; // Default: bottom-center attachment.
    double width = 1.0;  // Reference physical card width in metres.
    double height = 1.0; // Reference physical card height in metres.
    double weight = 1.0; // Weighted random selection weight; zero disables selection.
    bool allowRotation = true;
    bool allowMirror = true;
    bool enabled = true;
};

struct FoliageAtlas {
    uint32_t schemaVersion = FoliageAtlasSchemaVersion;
    std::string id;
    std::string name;
    std::string texture; // Portable project-relative PNG/JPEG path.
    uint32_t textureWidth = 0;  // Optional cached pixel dimensions (0 = unknown).
    uint32_t textureHeight = 0;
    float alphaCutoff = 0.45f;
    bool doubleSided = true;
    uint32_t paddingPixels = 2; // Reserved gap guidance for slicing and mip bleeding.
    double uvInset = 0.0;       // Normalized safe inset applied when sampling regions.

    std::vector<FoliageAtlasRegion> regions;

    bool Validate(std::string* error = nullptr) const;
    std::string ToJson() const;
    bool Save(std::string_view projectPath, std::string* error = nullptr) const;
};

struct FoliageAtlasResult {
    std::optional<FoliageAtlas> atlas;
    std::string error;
    explicit operator bool() const { return atlas.has_value(); }
};

FoliageAtlasResult ParseFoliageAtlas(std::string_view jsonText);
FoliageAtlasResult LoadFoliageAtlas(std::string_view projectPath);

// Applies atlas sampling padding and UV inset, returning the effective sample rect.
struct FoliageAtlasUvRect {
    double u0 = 0.0;
    double v0 = 0.0;
    double u1 = 1.0;
    double v1 = 1.0;
};
std::optional<FoliageAtlasUvRect> ResolveFoliageAtlasUv(const FoliageAtlas& atlas,
                                                         const FoliageAtlasRegion& region);

// Deterministic weighted region selection. Returns nullptr when no enabled
// positive-weight region exists. Selection seed should be a stable per-card
// seed so unrelated geometry streams are not perturbed.
const FoliageAtlasRegion* SelectFoliageAtlasRegion(const FoliageAtlas& atlas, uint64_t seed);

double FoliageAtlasRegionAspect(const FoliageAtlas& atlas, const FoliageAtlasRegion& region);

// Reads image dimensions from the project VFS without uploading a GPU texture.
bool ReadFoliageAtlasTextureInfo(std::string_view projectPath, uint32_t& width, uint32_t& height,
                                 std::string* error = nullptr);

} // namespace Crescendo::Grove

#pragma once

#include <crescendo/Grove.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Crescendo::Grove {

inline constexpr uint32_t ImpostorSchemaVersion = 1;

struct ImpostorSettings {
    uint32_t variant = 0;
    uint32_t lod = 0;
    uint32_t azimuthCount = 8;
    uint32_t viewResolution = 256;
    uint32_t padding = 4;
    float elevationDegrees = 15.0f;
    float framingPadding = 0.08f;
    float alphaCutoff = 0.5f;
};

struct ImpostorMetadata {
    uint32_t schemaVersion = ImpostorSchemaVersion;
    std::string speciesId;
    uint64_t speciesHash = 0;
    uint32_t variant = 0;
    uint32_t lod = 0;
    uint32_t azimuthCount = 0;
    uint32_t viewResolution = 0;
    uint32_t padding = 0;
    uint32_t columns = 0;
    uint32_t rows = 0;
    uint32_t atlasWidth = 0;
    uint32_t atlasHeight = 0;
    float elevationDegrees = 0.0f;
    float framingPadding = 0.0f;
    float alphaCutoff = 0.5f;
    glm::vec3 frameCenter{0.0f};
    float frameSize = 1.0f;
    uint64_t atlasHash = 0;
    double alphaCoverage = 0.0;
    uint32_t mipLevels = 1;
    double deepestMipAlphaCoverage = 0.0;
    std::string atlasPath;
};

struct ImpostorAtlas {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;
};

struct ImpostorResult {
    std::optional<ImpostorMetadata> metadata;
    ImpostorAtlas atlas;
    std::string error;
    explicit operator bool() const { return metadata.has_value(); }
};

bool ValidateImpostorSettings(const ImpostorSettings& settings, std::string* error = nullptr);
ImpostorResult GenerateImpostor(const PreparedSpecies& species, const ImpostorSettings& settings);

std::string ImpostorMetadataToJson(const ImpostorMetadata& metadata, const std::string& atlasPath);
struct ImpostorMetadataResult {
    std::optional<ImpostorMetadata> metadata;
    std::string error;
    explicit operator bool() const { return metadata.has_value(); }
};
ImpostorMetadataResult ParseImpostorMetadata(std::string_view jsonText);

} // namespace Crescendo::Grove

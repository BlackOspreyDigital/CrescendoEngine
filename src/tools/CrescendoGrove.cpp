#include <crescendo/Grove.hpp>
#include <crescendo/GroveImpostor.hpp>
#include <crescendo/GroveProcedural.hpp>
#include <crescendo/VirtualFileSystem.hpp>
#include "deps/json/json.hpp"
#include "deps/stb/stb_image_write.h"
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/trigonometric.hpp>
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace Grove = Crescendo::Grove;
using Json = nlohmann::json;

constexpr auto Usage = "Usage: CrescendoGrove -project <root> <species.tree> "
                       "[--preview <project-relative .json> [--variant N] [--lod N]]\n"
                       "       [--instanced-preview <project-relative .json>]\n"
                       "       [--impostor <project-relative .impostor.json> [--variant N] [--lod N]\n"
                       "        [--impostor-azimuths N] [--impostor-resolution N] [--impostor-padding N]]\n"
                       "       CrescendoGrove -project <root> --preset <pine|birch|maple|broadleaf|bush|grass>\n"
                       "        --output <project-relative .gtree> [--texture-dir <project-relative dir>]\n"
                       "       CrescendoGrove -project <root> --compile <project-relative .gtree>\n"
                       "        --runtime <project-relative .tree> --baked-dir <project-relative dir>\n"
                       "        [--impostor <project-relative .json> [--impostor-variant N] [--impostor-lod N]\n"
                       "         [--impostor-azimuths N] [--impostor-resolution N] [--impostor-padding N]]\n"
                       "Preview and impostor indices are zero-based and default to 0. Existing preview and preset outputs are never overwritten.\n";

struct PreviewOptions {
    std::optional<std::string_view> path;
    std::optional<std::string_view> instancedPath;
    std::optional<std::string_view> impostorPath;
    std::optional<std::size_t> variant;
    std::optional<std::size_t> lod;
    std::size_t impostorAzimuths = 8;
    std::size_t impostorResolution = 256;
    std::size_t impostorPadding = 4;
};

std::size_t ParseIndex(std::string_view flag, std::string_view value) {
    std::size_t result = 0;
    const auto end = value.data() + value.size();
    const auto conversion = std::from_chars(value.data(), end, result);
    if (conversion.ec != std::errc{} || conversion.ptr != end)
        throw std::invalid_argument(std::string(flag) + " requires a non-negative integer, got '" + std::string(value) + "'");
    return result;
}

PreviewOptions ParsePreviewOptions(int argc, char** argv) {
    PreviewOptions options;
    for (int i = 4; i < argc; i += 2) {
        const std::string_view flag(argv[i]);
        if (flag != "--preview" && flag != "--instanced-preview" && flag != "--impostor" &&
            flag != "--variant" && flag != "--lod" && flag != "--impostor-azimuths" &&
            flag != "--impostor-resolution" && flag != "--impostor-padding")
            throw std::invalid_argument("Unknown option '" + std::string(flag) + "'");
        if (i + 1 == argc)
            throw std::invalid_argument("Missing value for " + std::string(flag));
        const std::string_view value(argv[i + 1]);
        if (flag == "--preview" || flag == "--instanced-preview" || flag == "--impostor") {
            auto& path = flag == "--preview" ? options.path :
                (flag == "--instanced-preview" ? options.instancedPath : options.impostorPath);
            if (path) throw std::invalid_argument("Duplicate " + std::string(flag) + " option");
            path = value;
        } else if (flag == "--impostor-azimuths") {
            options.impostorAzimuths = ParseIndex(flag, value);
        } else if (flag == "--impostor-resolution") {
            options.impostorResolution = ParseIndex(flag, value);
        } else if (flag == "--impostor-padding") {
            options.impostorPadding = ParseIndex(flag, value);
        } else {
            auto& index = flag == "--variant" ? options.variant : options.lod;
            if (index) throw std::invalid_argument("Duplicate " + std::string(flag) + " option");
            index = ParseIndex(flag, value);
        }
    }
    if (!options.path && !options.instancedPath && !options.impostorPath && (options.variant || options.lod))
        throw std::invalid_argument("--variant and --lod require --preview or --impostor");
    if (options.instancedPath && (options.variant || options.lod))
        throw std::invalid_argument("--variant and --lod apply only to --preview or --impostor");
    if (options.path && options.instancedPath || options.path && options.impostorPath ||
        options.instancedPath && options.impostorPath)
        throw std::invalid_argument("--preview, --instanced-preview and --impostor are mutually exclusive");
    if (!options.impostorPath && (options.impostorAzimuths != 8 || options.impostorResolution != 256 ||
                                  options.impostorPadding != 4))
        throw std::invalid_argument("--impostor-* options require --impostor");
    return options;
}

std::string PreviewPath(const VirtualFileSystem& vfs, std::string_view path, const char* flag = "--preview") {
    if (path.empty() || path.front() == '\\' || fs::path(path).has_root_path())
        throw std::invalid_argument(std::string(flag) + " requires a project-relative .json path");
    std::string error;
    auto canonical = vfs.CanonicalProjectReference(path, &error);
    if (canonical.empty()) throw std::invalid_argument(std::string("Invalid ") + flag + " path: " + error);
    if (fs::path(canonical).extension() != ".json")
        throw std::invalid_argument(std::string(flag) + " requires a project-relative .json path");
    return canonical;
}

std::string ProjectRelativePath(const VirtualFileSystem& vfs, std::string_view path, const char* flag,
                               std::string_view extension = {}) {
    if (path.empty() || path.front() == '/' || path.front() == '\\' || fs::path(path).has_root_path())
        throw std::invalid_argument(std::string(flag) + " requires a project-relative path");
    std::string error;
    const std::string canonical = vfs.CanonicalProjectReference(path, &error);
    if (canonical.empty()) throw std::invalid_argument(std::string("Invalid ") + flag + " path: " + error);
    if (!extension.empty() && fs::path(canonical).extension() != extension)
        throw std::invalid_argument(std::string(flag) + " requires a project-relative " + std::string(extension) + " path");
    return canonical;
}

void PrintProceduralStats(const Grove::ProceduralTreeDefinition& definition) {
    std::cout << definition.id << " (schema " << definition.schemaVersion << ", generator "
              << definition.generatorVersion << ", groups " << definition.groups.size() << ")\n";
    for (uint32_t v = 0; v < definition.variants; ++v) {
        const auto start = std::chrono::steady_clock::now();
        const auto generated = Grove::GenerateProceduralVariant(definition, v);
        const double elapsedMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        if (!generated) throw std::runtime_error(generated.error);
        const auto& variant = *generated.variant;
        for (std::size_t l = 0; l < variant.lods.size(); ++l) {
            const auto& lod = variant.lods[l];
            const auto& min = lod.bounds.min;
            const auto& max = lod.bounds.max;
            std::cout << "Variant " << v << " LOD " << l << ": triangles=" << lod.stats.triangles
                      << " vertices=" << lod.stats.vertices << " instances=" << lod.stats.instances
                      << " branches=" << lod.stats.branchInstances
                      << " foliage=" << lod.stats.foliageCards
                      << " overdraw=" << std::fixed << std::setprecision(2) << lod.stats.foliageOverdraw
                      << std::setprecision(6)
                      << " groups=" << lod.stats.groups << " depth=" << lod.stats.maxDepth
                      << " bounds=[(" << min.x << ", " << min.y << ", " << min.z << "), ("
                      << max.x << ", " << max.y << ", " << max.z << ")]";
            if (l == 0) std::cout << " variant_gen_ms=" << elapsedMs;
            std::cout << '\n';
        }
    }
}

int RunProceduralPreset(VirtualFileSystem& vfs, int argc, char** argv) {
    if (argc < 5) throw std::invalid_argument("--preset requires a preset name");
    const auto preset = Grove::ParseProceduralPreset(argv[4]);
    if (!preset)
        throw std::invalid_argument("Unknown procedural preset: " + std::string(argv[4]) +
                                    " (expected pine, birch, maple, broadleaf, bush or grass)");
    std::string output;
    std::string textureDirectory = "assets/grove/procedural/textures";
    for (int i = 5; i < argc; i += 2) {
        if (i + 1 >= argc) throw std::invalid_argument("Missing value for " + std::string(argv[i]));
        const std::string_view flag(argv[i]);
        if (flag == "--output") output = argv[i + 1];
        else if (flag == "--texture-dir") textureDirectory = argv[i + 1];
        else throw std::invalid_argument("Unknown --preset option: " + std::string(flag));
    }
    if (output.empty()) throw std::invalid_argument("--preset requires --output <project-relative .gtree>");
    const std::string outputPath = ProjectRelativePath(vfs, output, "--output", ".gtree");
    if (vfs.Exists(outputPath)) throw std::runtime_error("Preset output already exists: " + outputPath);
    const std::string texturePath = ProjectRelativePath(vfs, textureDirectory, "--texture-dir");
    std::string textureError;
    if (!Grove::WritePresetPlaceholderTextures(*preset, texturePath, &textureError))
        throw std::runtime_error("Could not write placeholder textures: " + textureError);
    const auto definition = Grove::MakeProceduralPreset(*preset, texturePath);
    std::string validationError;
    if (!definition.Validate(&validationError)) throw std::runtime_error(validationError);
    if (!definition.Save(outputPath, &validationError))
        throw std::runtime_error("Could not save procedural definition: " + validationError);
    PrintProceduralStats(definition);
    std::cout << "Source: " << outputPath << "\n"
              << "Textures: " << texturePath << " (missing placeholder PNGs generated; existing files preserved)\n"
              << "Compile with: CrescendoGrove -project <root> --compile " << outputPath
              << " --runtime <project-relative .tree> --baked-dir <project-relative dir>\n";
    return 0;
}

int RunProceduralCompile(VirtualFileSystem& vfs, int argc, char** argv) {
    if (argc < 5) throw std::invalid_argument("--compile requires a project-relative .gtree path");
    const std::string sourcePath = ProjectRelativePath(vfs, argv[4], "--compile", ".gtree");
    Grove::ProceduralCompileOptions options;
    for (int i = 5; i < argc; i += 2) {
        if (i + 1 >= argc) throw std::invalid_argument("Missing value for " + std::string(argv[i]));
        const std::string_view flag(argv[i]);
        const std::string_view value(argv[i + 1]);
        if (flag == "--runtime") options.runtimeTreePath = ProjectRelativePath(vfs, value, "--runtime", ".tree");
        else if (flag == "--baked-dir") options.bakedDirectory = ProjectRelativePath(vfs, value, "--baked-dir");
        else if (flag == "--impostor") {
            options.impostor.enabled = true;
            options.impostor.metadataPath = ProjectRelativePath(vfs, value, "--impostor", ".json");
        } else if (flag == "--impostor-variant") options.impostor.variant = static_cast<uint32_t>(ParseIndex(flag, value));
        else if (flag == "--impostor-lod") options.impostor.lod = static_cast<uint32_t>(ParseIndex(flag, value));
        else if (flag == "--impostor-azimuths") options.impostor.azimuths = static_cast<uint32_t>(ParseIndex(flag, value));
        else if (flag == "--impostor-resolution") options.impostor.resolution = static_cast<uint32_t>(ParseIndex(flag, value));
        else if (flag == "--impostor-padding") options.impostor.padding = static_cast<uint32_t>(ParseIndex(flag, value));
        else throw std::invalid_argument("Unknown --compile option: " + std::string(flag));
    }
    if (options.runtimeTreePath.empty())
        throw std::invalid_argument("--compile requires --runtime <project-relative .tree>");
    if (options.bakedDirectory.empty())
        throw std::invalid_argument("--compile requires --baked-dir <project-relative dir>");
    if (!options.impostor.enabled &&
        (options.impostor.variant != 0 || options.impostor.lod != 0 || options.impostor.azimuths != 8 ||
         options.impostor.resolution != 128 || options.impostor.padding != 2))
        throw std::invalid_argument("--impostor-* options require --impostor");
    const auto loaded = Grove::ProceduralTreeDefinition::Load(sourcePath);
    if (!loaded) throw std::runtime_error(loaded.error);
    const auto result = Grove::CompileProceduralRuntime(*loaded.definition, options);
    for (const auto& warning : result.warnings) std::cerr << "[Grove] warning: " << warning << '\n';
    if (!result) throw std::runtime_error(result.error);
    for (const auto& file : result.files) std::cout << "Wrote: " << file << '\n';
    std::cout << "Runtime: " << options.runtimeTreePath << "\n"
              << "Baked GLBs: " << options.bakedDirectory << "\n";
    if (options.impostor.enabled) std::cout << "Impostor: " << options.impostor.metadataPath << '\n';
    return 0;
}

void PrintSummary(const Grove::PreparedSpecies& species) {
    std::cout << species.id << " (generator " << species.generatorVersion << ")\n"
              << std::setprecision(std::numeric_limits<float>::max_digits10);
    for (std::size_t v = 0; v < species.variants.size(); ++v) {
        const auto& variant = species.variants[v];
        for (std::size_t l = 0; l < variant.lods.size(); ++l) {
            const auto& lod = variant.lods[l];
            std::size_t triangles = 0;
            for (const auto& mesh : lod.meshes) triangles += mesh.indices.size() / 3;
            const auto& min = lod.bounds.min;
            const auto& max = lod.bounds.max;
            std::cout << "Variant " << v << " LOD " << l << ": parts=" << variant.placements.size()
                      << " meshes=" << lod.meshes.size() << " triangles=" << triangles
                      << " bounds=[(" << min.x << ", " << min.y << ", " << min.z << "), ("
                      << max.x << ", " << max.y << ", " << max.z << ")]\n";
        }
    }
}

Json Transform(const glm::dvec3& origin, const glm::dvec3& angles = glm::dvec3(0),
               const glm::dvec3& scale = glm::dvec3(1)) {
    return {{"Position", {origin.x, origin.y, origin.z}},
            {"Rotation", {angles.x, angles.y, angles.z}},
            {"Scale", {scale.x, scale.y, scale.z}}};
}

Json DrawTransform(const glm::dmat4& matrix, std::size_t draw) {
    // Grove supplies right-handed TRS; Spectra stores world TRS with float scale and Euler angles.
    glm::dmat3 axes;
    glm::dvec3 scale;
    for (int i = 0; i < 3; ++i) {
        const glm::dvec3 column(matrix[i]);
        scale[i] = glm::length(column);
        if (!(scale[i] <= std::numeric_limits<float>::max()) || static_cast<float>(scale[i]) == 0.0f)
            throw std::runtime_error("Preview draw " + std::to_string(draw) + " scale is outside the Spectra scene range");
        axes[i] = column / scale[i];
    }
    axes[1] = glm::normalize(axes[1] - glm::dot(axes[0], axes[1]) * axes[0]);
    axes[2] = glm::cross(axes[0], axes[1]);

    // Invert glm::quat(glm::radians(angles)): Rz * Ry * Rx. At gimbal lock choose zero Z.
    const double cosineY = std::hypot(axes[0].x, axes[0].y);
    const double y = std::atan2(-axes[0].z, cosineY);
    const bool singular = cosineY <= 32 * std::numeric_limits<double>::epsilon();
    const double x = singular ? std::atan2(-axes[2].y, axes[1].y) : std::atan2(axes[1].z, axes[2].z);
    const double z = singular ? 0.0 : std::atan2(axes[0].y, axes[0].x);
    return Transform(glm::dvec3(matrix[3]), glm::degrees(glm::dvec3(x, y, z)), scale);
}

Json BuildInstancedPreview(const Grove::PreparedSpecies& species, const std::string& speciesPath) {
    auto entities = Json::array();
    entities.push_back({{"ClassName", "env_sky"}, {"TargetName", "Procedural Sky"},
                        {"Material", {{"Albedo", {0.38, 0.49, 0.60}}}},
                        {"Volume", {{"AttColor", {0.31, 0.30, 0.28}}}},
                        {"Transform", Transform(glm::dvec3(0))}});
    entities.push_back({{"ClassName", "light_directional"}, {"TargetName", "Preview Sun"},
                        {"Material", {{"Albedo", {1.0, 0.97, 0.90}}, {"Emission", 3.0}}},
                        {"Transform", Transform(glm::dvec3(0), glm::dvec3(50, 65, 0))}});

    const auto& firstLod = species.variants.front().lods.front();
    const glm::dvec3 min(firstLod.bounds.min);
    const glm::dvec3 max(firstLod.bounds.max);
    const glm::dvec3 extent = max - min;
    const double spacing = std::max({8.0, extent.x * 1.5, extent.y * 1.5});
    const double spread = spacing * 1.5;
    const glm::dvec3 center(0.0, 0.0, (min.z + max.z) * 0.5);
    const glm::dvec3 spawn = center - glm::dvec3(0.0, 2.0 * spread, 1.0);
    entities.push_back({{"ClassName", "spawn_point"}, {"TargetName", "SpawnPoint"},
                        {"Transform", Transform(spawn)}});

    Json placements = Json::array();
    std::size_t index = 0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const uint32_t variant = static_cast<uint32_t>(index % species.variants.size());
            placements.push_back({
                {"Id", "grove_" + std::to_string(index)},
                {"Species", speciesPath},
                {"Variant", variant},
                {"Position", {x * spacing, y * spacing, 0.0}},
                {"YawDegrees", static_cast<double>((index * 37u) % 360u)},
                {"Scale", 0.9 + 0.1 * static_cast<double>(index % 3u)},
                {"Tint", {1.0, 1.0, 1.0, 1.0}}
            });
            ++index;
        }
    }
    Json vegetation{
        {"SchemaVersion", 1},
        {"CellSize", 64.0},
        {"LodDistances", {35.0, 90.0}},
        {"MaxDistance", 500.0},
        {"ShadowDistance", 120.0},
        {"HysteresisMeters", 1.5},
        {"MaxVisibleInstances", 8192},
        {"MaxShadowInstances", 8192},
        {"CastShadows", true},
        {"Species", {speciesPath}},
        {"Placements", std::move(placements)}
    };
    return {{"SceneName", species.id + " - Grove instanced preview"},
            {"Entities", std::move(entities)},
            {"Vegetation", std::move(vegetation)}};
}

Json BuildPreview(const Grove::PreparedSpecies& species, const Grove::PreparedLod& lod,
                  std::size_t variantIndex, std::size_t lodIndex) {
    auto entities = Json::array();
    entities.get_ref<Json::array_t&>().reserve(lod.preview.size() + 3);
    entities.push_back({{"ClassName", "env_sky"}, {"TargetName", "Procedural Sky"},
                        {"Material", {{"Albedo", {0.38, 0.49, 0.60}}}},
                        {"Volume", {{"AttColor", {0.31, 0.30, 0.28}}}},
                        {"Transform", Transform(glm::dvec3(0))}});
    entities.push_back({{"ClassName", "light_directional"}, {"TargetName", "Preview Sun"},
                        {"Material", {{"Albedo", {1.0, 0.97, 0.90}}, {"Emission", 3.0}}},
                        {"Transform", Transform(glm::dvec3(0), glm::dvec3(50, 65, 0))}});

    const glm::dvec3 min(lod.bounds.min);
    const glm::dvec3 max(lod.bounds.max);
    const glm::dvec3 extent = max - min;
    const double distance = std::max({extent.x, extent.y, extent.z, 2.0});
    // Play adds one meter to SpawnPoint's Z; editor camera position is not part of scene JSON.
    const glm::dvec3 spawn = (min + max) * 0.5 - glm::dvec3(0.0, 2.0 * distance, 1.0);
    entities.push_back({{"ClassName", "spawn_point"}, {"TargetName", "SpawnPoint"},
                        {"Transform", Transform(spawn)}});

    for (std::size_t i = 0; i < lod.preview.size(); ++i) {
        const auto& draw = lod.preview[i];
        const auto& source = species.sources[draw.source];
        // Keep the source URI (including its logical directory for external glTF dependencies).
        // Each placement gets its own transform even when several draws alias the same primitive.
        entities.push_back({{"ClassName", "prop_static"}, {"TargetName", "Grove Draw " + std::to_string(i)},
                            {"ModelPath", source.modelPath}, {"Mesh", source.mesh}, {"Primitive", source.primitive},
                            {"Transform", DrawTransform(draw.meshToTree, i)}});
    }
    return {{"SceneName", species.id + " - Grove variant " + std::to_string(variantIndex) +
                          " LOD " + std::to_string(lodIndex)},
            {"Entities", std::move(entities)}};
}

void AppendPngBytes(void* context, void* data, int size) {
    if (!context || !data || size <= 0) return;
    auto* bytes = static_cast<std::vector<unsigned char>*>(context);
    const auto* begin = static_cast<const unsigned char*>(data);
    bytes->insert(bytes->end(), begin, begin + size);
}

void WriteExclusiveBytes(const VirtualFileSystem& vfs, const std::string& uri,
                         const std::vector<unsigned char>& bytes, const char* label) {
    const auto path = vfs.PrepareWriteFile(uri);
    if (path.empty()) throw std::runtime_error(std::string("Could not resolve ") + label + " destination: " + uri);
#ifdef _WIN32
    auto* file = _wfopen(path.c_str(), L"wbx");
#else
    auto* file = std::fopen(path.c_str(), "wbx");
#endif
    if (!file) {
        const int error = errno;
        if (error == EEXIST) throw std::runtime_error(std::string(label) + " already exists: " + uri);
        throw std::system_error(error, std::generic_category(), std::string("Could not create ") + label + " " + uri);
    }
    const bool written = fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    const bool closed = std::fclose(file) == 0;
    if (!written || !closed) {
        std::error_code ignored;
        fs::remove(path, ignored);
        throw std::runtime_error(std::string("Could not finish writing ") + label + ": " + uri);
    }
}

void WritePreview(const VirtualFileSystem& vfs, const std::string& uri, const Json& scene) {
    const auto path = vfs.PrepareWriteFile(uri);
    if (path.empty()) throw std::runtime_error("Could not resolve preview destination: " + uri);
    const auto text = scene.dump(2);
    // The VFS resolves the project path; exclusive file creation avoids check-then-truncate races.
#ifdef _WIN32
    auto* file = _wfopen(path.c_str(), L"wbx");
#else
    auto* file = std::fopen(path.c_str(), "wbx");
#endif
    if (!file) {
        const int error = errno;
        if (error == EEXIST) throw std::runtime_error("Preview already exists: " + uri);
        throw std::system_error(error, std::generic_category(), "Could not create preview " + uri);
    }
    const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size() && std::fputc('\n', file) != EOF;
    const bool closed = std::fclose(file) == 0;
    if (!written || !closed) {
        std::error_code ignored;
        fs::remove(path, ignored);
        throw std::runtime_error("Could not finish writing preview: " + uri);
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && (std::string_view(argv[1]) == "--help" || std::string_view(argv[1]) == "-h")) {
        std::cout << Usage;
        return 0;
    }
    if (argc < 4 || std::string_view(argv[1]) != "-project") {
        std::cerr << Usage;
        return 1;
    }

    try {
        auto& vfs = VirtualFileSystem::Get();
        const auto root = VirtualFileSystem::CanonicalizeProjectRoot(argv[2]);
        if (root.empty() || !fs::is_directory(root))
            throw std::invalid_argument("Project root does not exist or is not a directory: " + std::string(argv[2]));
        vfs.SetProjectRoot(root);
        const std::string_view command(argv[3]);
        if (command == "--preset") return RunProceduralPreset(vfs, argc, argv);
        if (command == "--compile") return RunProceduralCompile(vfs, argc, argv);
        const auto options = ParsePreviewOptions(argc, argv);
        const auto preview = options.path ? PreviewPath(vfs, *options.path) : std::string{};
        const auto instancedPreview = options.instancedPath
            ? PreviewPath(vfs, *options.instancedPath, "--instanced-preview") : std::string{};
        const auto impostorPath = options.impostorPath
            ? PreviewPath(vfs, *options.impostorPath, "--impostor") : std::string{};

        const auto loaded = Grove::TreeAsset::Load(argv[3]);
        if (!loaded) throw std::runtime_error(loaded.error);
        const auto prepared = Grove::Prepare(*loaded.asset);
        if (!prepared) throw std::runtime_error(prepared.error);
        const auto& species = *prepared.species;

        const std::size_t variant = options.variant.value_or(0);
        const std::size_t lod = options.lod.value_or(0);
        if (!preview.empty()) {
            if (variant >= species.variants.size())
                throw std::invalid_argument("--variant " + std::to_string(variant) + " is out of range (have " +
                                            std::to_string(species.variants.size()) + " variants)");
            const auto& tiers = species.variants[variant].lods;
            if (lod >= tiers.size())
                throw std::invalid_argument("--lod " + std::to_string(lod) + " is out of range (have " +
                                            std::to_string(tiers.size()) + " tiers)");
            WritePreview(vfs, preview, BuildPreview(species, tiers[lod], variant, lod));
        }

        if (!instancedPreview.empty()) {
            std::string referenceError;
            const std::string speciesPath = vfs.CanonicalProjectReference(argv[3], &referenceError);
            if (speciesPath.empty())
                throw std::invalid_argument("Species must be a project reference: " + referenceError);
            WritePreview(vfs, instancedPreview, BuildInstancedPreview(species, speciesPath));
        }

        if (!impostorPath.empty()) {
            Grove::ImpostorSettings settings;
            settings.variant = static_cast<uint32_t>(variant);
            settings.lod = static_cast<uint32_t>(lod);
            settings.azimuthCount = static_cast<uint32_t>(options.impostorAzimuths);
            settings.viewResolution = static_cast<uint32_t>(options.impostorResolution);
            settings.padding = static_cast<uint32_t>(options.impostorPadding);
            const auto generated = Grove::GenerateImpostor(species, settings);
            if (!generated) throw std::runtime_error(generated.error);
            std::string pngPath = impostorPath;
            if (pngPath.size() < 5 || pngPath.compare(pngPath.size() - 5, 5, ".json") != 0)
                throw std::invalid_argument("--impostor requires a .json path");
            pngPath.resize(pngPath.size() - 5);
            pngPath += ".png";
            if (vfs.Exists(impostorPath) || vfs.Exists(pngPath))
                throw std::runtime_error("Impostor output already exists: " + impostorPath + " / " + pngPath);
            std::vector<unsigned char> png;
            if (!stbi_write_png_to_func(AppendPngBytes, &png, static_cast<int>(generated.atlas.width),
                    static_cast<int>(generated.atlas.height), 4, generated.atlas.rgba.data(),
                    static_cast<int>(generated.atlas.width * 4)) || png.empty())
                throw std::runtime_error("Could not encode impostor PNG");
            WriteExclusiveBytes(vfs, pngPath, png, "impostor atlas");
            try {
                WritePreview(vfs, impostorPath, Json::parse(Grove::ImpostorMetadataToJson(*generated.metadata, pngPath)));
            } catch (...) {
                std::error_code ignored;
                const auto physical = vfs.PrepareWriteFile(pngPath);
                if (!physical.empty()) fs::remove(physical, ignored);
                throw;
            }
        }

        PrintSummary(species);
        if (!preview.empty()) {
            std::cout << "Preview: " << preview << '\n'
                      << "Spectra applies its usual mesh colliders when scene physics is enabled.\n";
        }
        if (!instancedPreview.empty()) {
            std::cout << "Instanced preview: " << instancedPreview << '\n';
        }
        if (!impostorPath.empty()) {
            std::cout << "Impostor: " << impostorPath << '\n';
        }
    } catch (const std::exception& error) {
        std::cerr << "[Grove] " << error.what() << '\n';
        return 1;
    }
    return 0;
}

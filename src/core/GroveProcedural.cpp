#include <crescendo/GroveProcedural.hpp>

#include "IO/VirtualFileSystem.hpp"
#include "deps/json/json.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace Crescendo::Grove {
namespace {

using Json = nlohmann::json;
using OrderedJson = nlohmann::ordered_json;

constexpr std::array<const char*, 9> GroupKinds{"tree", "trunk", "branch", "twig", "foliage", "mesh", "root",
                                               "ground_clump", "multi_stem"};
constexpr std::array<const char*, 4> Pivots{"origin", "base", "center", "tip"};
constexpr std::array<const char*, 5> CardModes{"single_quad", "bent_card", "crossed_cards",
                                               "triple_crossed_cards", "folded_card"};
constexpr std::array<const char*, 4> Arrangements{"random", "alternating", "spiral", "tip_clusters"};
constexpr std::array<const char*, 6> BranchDistributions{"random", "alternating", "opposite", "spiral",
                                                         "whorled", "forked"};
constexpr std::array<const char*, 5> GroundClumpShapes{"cluster", "tuft", "tall", "spreading", "fan"};
constexpr std::array<const char*, 8> CanopyShapes{"none", "conical", "rounded", "ellipsoidal", "columnar",
                                                  "spreading", "inverted_cone", "custom"};
constexpr double kPi = 3.14159265358979323846;

bool Finite(double value) { return std::isfinite(value); }

bool Finite3(const glm::dvec3& value) {
    return Finite(value.x) && Finite(value.y) && Finite(value.z);
}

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

bool Fail(std::string& error, std::string_view path, std::string_view message) {
    error = std::string(path.empty() ? "$" : path) + ": " + std::string(message);
    return false;
}

bool CheckObject(const Json& value, const std::string& path,
                 std::initializer_list<std::string_view> allowed,
                 std::initializer_list<std::string_view> required,
                 std::string& error) {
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

bool ReadFloat(const Json& value, const std::string& path, float& out, std::string& error) {
    double parsed = out;
    if (!ReadNumber(value, path, parsed, error)) return false;
    if (parsed < -std::numeric_limits<float>::max() || parsed > std::numeric_limits<float>::max())
        return Fail(error, path, "float is out of range");
    out = static_cast<float>(parsed);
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
    return Fail(error, path, "expected an unsigned 32-bit integer");
}

bool ReadU64(const Json& value, const std::string& path, uint64_t& out, std::string& error) {
    if (!value.is_number_unsigned()) return Fail(error, path, "expected an unsigned 64-bit integer");
    out = value.get<uint64_t>();
    return true;
}

bool ReadRange(const Json& value, const std::string& path, Range& out, std::string& error) {
    if (!value.is_array() || value.size() != 2) return Fail(error, path, "expected [min, max]");
    return ReadNumber(value[0], path + "[0]", out.min, error) &&
           ReadNumber(value[1], path + "[1]", out.max, error);
}

bool ReadVec3(const Json& value, const std::string& path, glm::dvec3& out, std::string& error) {
    if (!value.is_array() || value.size() != 3) return Fail(error, path, "expected [x, y, z]");
    return ReadNumber(value[0], path + "[0]", out.x, error) &&
           ReadNumber(value[1], path + "[1]", out.y, error) &&
           ReadNumber(value[2], path + "[2]", out.z, error);
}

bool ReadVec4(const Json& value, const std::string& path, glm::vec4& out, std::string& error) {
    if (!value.is_array() || value.size() != 4) return Fail(error, path, "expected [r, g, b, a]");
    double components[4]{out.x, out.y, out.z, out.w};
    for (std::size_t i = 0; i < 4; ++i) {
        if (!ReadNumber(value[i], path + "[" + std::to_string(i) + "]", components[i], error)) return false;
    }
    out = {static_cast<float>(components[0]), static_cast<float>(components[1]),
           static_cast<float>(components[2]), static_cast<float>(components[3])};
    return true;
}

bool ReadCurve(const Json& value, const std::string& path, DistributionCurve& curve, std::string& error) {
    if (!value.is_array()) return Fail(error, path, "expected an array of [x, y] curve points");
    if (value.size() < 2 || value.size() > MaxProceduralCurvePoints)
        return Fail(error, path, "expected 2 to 32 curve points");
    curve.points.clear();
    curve.points.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        const auto& point = value[i];
        if (!point.is_array() || point.size() != 2)
            return Fail(error, path + "[" + std::to_string(i) + "]", "expected [x, y]");
        glm::dvec2 parsed;
        if (!ReadNumber(point[0], path + "[" + std::to_string(i) + "][0]", parsed.x, error) ||
            !ReadNumber(point[1], path + "[" + std::to_string(i) + "][1]", parsed.y, error)) return false;
        curve.points.push_back(parsed);
    }
    return true;
}

bool ParseMaterial(const Json& value, const std::string& path, ProceduralMaterial& material, std::string& error) {
    if (!CheckObject(value, path,
            {"id", "base_color", "base_color_texture", "roughness", "metallic",
             "double_sided", "alpha_masked", "alpha_cutoff"},
            {"id"}, error) ||
        !ReadString(value["id"], path + ".id", material.id, error)) return false;
    if (const auto it = value.find("base_color"); it != value.end() &&
        !ReadVec4(*it, path + ".base_color", material.baseColor, error)) return false;
    if (const auto it = value.find("base_color_texture"); it != value.end() &&
        !ReadString(*it, path + ".base_color_texture", material.baseColorTexture, error)) return false;
    if (const auto it = value.find("roughness"); it != value.end() &&
        !ReadFloat(*it, path + ".roughness", material.roughness, error)) return false;
    if (const auto it = value.find("metallic"); it != value.end() &&
        !ReadFloat(*it, path + ".metallic", material.metallic, error)) return false;
    if (const auto it = value.find("double_sided"); it != value.end() &&
        !ReadBool(*it, path + ".double_sided", material.doubleSided, error)) return false;
    if (const auto it = value.find("alpha_masked"); it != value.end() &&
        !ReadBool(*it, path + ".alpha_masked", material.alphaMasked, error)) return false;
    if (const auto it = value.find("alpha_cutoff"); it != value.end() &&
        !ReadFloat(*it, path + ".alpha_cutoff", material.alphaCutoff, error)) return false;
    return true;
}

bool ParseGroup(const Json& value, const std::string& path, ProceduralGroup& group, std::string& error) {
    if (!CheckObject(value, path,
            {"id", "kind", "parent", "enabled", "seed", "length", "base_radius", "tip_radius", "taper",
             "radial_resolution", "longitudinal_resolution", "curvature", "directional_noise", "gravity",
             "count", "attach_start", "attach_end", "growth_curve", "branch_angle", "azimuth",
             "scale_variation", "orientation_variation", "foliage_density", "card_width", "card_height",
             "wind_start", "wind_end", "material", "mesh_assets", "pivot", "attachment_offset", "attachment_rotation",
             "foliage_atlas", "card_mode", "bend_amount", "fold_angle", "card_segments", "preserve_aspect",
             "random_rotation", "horizontal_mirror", "surface_alignment", "card_orientation",
            "attachment_pivot", "override_atlas_pivot", "arrangement", "tip_clustering", "radial_spread",
            "spacing_jitter", "upward_bias", "branch_distribution", "branches_per_whorl", "whorl_count",
            "vertical_spacing", "angular_offset", "azimuth_variation", "growth_direction", "length_curve",
            "thickness_curve", "angle_curve", "density_curve", "max_fork_depth", "fork_probability",
            "fork_angle", "child_radius_ratio", "child_length_ratio", "terminal_twig_formation",
            "terminal_twig_count", "outer_canopy_bias", "branch_tip_coverage", "interior_density",
            "foliage_clustering", "cluster_radius", "cluster_orientation", "card_scale_curve",
            "density_variation", "minimum_spacing", "clump_shape", "clump_radius", "ground_embedding",
            "base_spread", "lean_direction", "height_variation", "radial_arrangement", "blade_width",
            "blade_height", "textured_cards", "wind_flexibility"},
            {"id", "kind"}, error)) return false;
    if (!ReadString(value["id"], path + ".id", group.id, error)) return false;
    std::string kind;
    if (!ReadString(value["kind"], path + ".kind", kind, error)) return false;
    const auto parsedKind = ParseProceduralGroupKind(kind);
    if (!parsedKind) return Fail(error, path + ".kind", "unknown group kind '" + kind + "'");
    group.kind = *parsedKind;
    if (const auto it = value.find("parent"); it != value.end() &&
        !ReadString(*it, path + ".parent", group.parent, error)) return false;
    if (const auto it = value.find("enabled"); it != value.end() &&
        !ReadBool(*it, path + ".enabled", group.enabled, error)) return false;
    if (const auto it = value.find("seed"); it != value.end() &&
        !ReadU64(*it, path + ".seed", group.seed, error)) return false;
    if (const auto it = value.find("length"); it != value.end() &&
        !ReadRange(*it, path + ".length", group.length, error)) return false;
    if (const auto it = value.find("base_radius"); it != value.end() &&
        !ReadNumber(*it, path + ".base_radius", group.baseRadius, error)) return false;
    if (const auto it = value.find("tip_radius"); it != value.end() &&
        !ReadNumber(*it, path + ".tip_radius", group.tipRadius, error)) return false;
    if (const auto it = value.find("taper"); it != value.end() &&
        !ReadNumber(*it, path + ".taper", group.taper, error)) return false;
    if (const auto it = value.find("radial_resolution"); it != value.end() &&
        !ReadUint(*it, path + ".radial_resolution", group.radialResolution, error)) return false;
    if (const auto it = value.find("longitudinal_resolution"); it != value.end() &&
        !ReadUint(*it, path + ".longitudinal_resolution", group.longitudinalResolution, error)) return false;
    if (const auto it = value.find("curvature"); it != value.end() &&
        !ReadNumber(*it, path + ".curvature", group.curvature, error)) return false;
    if (const auto it = value.find("directional_noise"); it != value.end() &&
        !ReadNumber(*it, path + ".directional_noise", group.directionalNoise, error)) return false;
    if (const auto it = value.find("gravity"); it != value.end() &&
        !ReadNumber(*it, path + ".gravity", group.gravity, error)) return false;
    if (const auto it = value.find("count"); it != value.end() &&
        !ReadRange(*it, path + ".count", group.count, error)) return false;
    if (const auto it = value.find("attach_start"); it != value.end() &&
        !ReadNumber(*it, path + ".attach_start", group.attachStart, error)) return false;
    if (const auto it = value.find("attach_end"); it != value.end() &&
        !ReadNumber(*it, path + ".attach_end", group.attachEnd, error)) return false;
    if (const auto it = value.find("growth_curve"); it != value.end() &&
        !ReadCurve(*it, path + ".growth_curve", group.growthCurve, error)) return false;
    if (const auto it = value.find("branch_angle"); it != value.end() &&
        !ReadRange(*it, path + ".branch_angle", group.branchAngle, error)) return false;
    if (const auto it = value.find("azimuth"); it != value.end() &&
        !ReadRange(*it, path + ".azimuth", group.azimuth, error)) return false;
    if (const auto it = value.find("scale_variation"); it != value.end() &&
        !ReadRange(*it, path + ".scale_variation", group.scaleVariation, error)) return false;
    if (const auto it = value.find("orientation_variation"); it != value.end() &&
        !ReadNumber(*it, path + ".orientation_variation", group.orientationVariation, error)) return false;
    if (const auto it = value.find("foliage_density"); it != value.end() &&
        !ReadNumber(*it, path + ".foliage_density", group.foliageDensity, error)) return false;
    if (const auto it = value.find("card_width"); it != value.end() &&
        !ReadNumber(*it, path + ".card_width", group.cardWidth, error)) return false;
    if (const auto it = value.find("card_height"); it != value.end() &&
        !ReadNumber(*it, path + ".card_height", group.cardHeight, error)) return false;
    if (const auto it = value.find("foliage_atlas"); it != value.end() &&
        !ReadString(*it, path + ".foliage_atlas", group.foliageAtlas, error)) return false;
    if (const auto it = value.find("card_mode"); it != value.end()) {
        std::string modeName;
        if (!ReadString(*it, path + ".card_mode", modeName, error)) return false;
        const auto parsedMode = ParseFoliageCardMode(modeName);
        if (!parsedMode) return Fail(error, path + ".card_mode", "unknown card mode '" + modeName + "'");
        group.cardMode = *parsedMode;
    }
    if (const auto it = value.find("bend_amount"); it != value.end() &&
        !ReadNumber(*it, path + ".bend_amount", group.bendAmount, error)) return false;
    if (const auto it = value.find("fold_angle"); it != value.end() &&
        !ReadNumber(*it, path + ".fold_angle", group.foldAngle, error)) return false;
    if (const auto it = value.find("card_segments"); it != value.end() &&
        !ReadUint(*it, path + ".card_segments", group.cardSegments, error)) return false;
    if (const auto it = value.find("preserve_aspect"); it != value.end() &&
        !ReadBool(*it, path + ".preserve_aspect", group.preserveAspect, error)) return false;
    if (const auto it = value.find("random_rotation"); it != value.end() &&
        !ReadBool(*it, path + ".random_rotation", group.randomRotation, error)) return false;
    if (const auto it = value.find("horizontal_mirror"); it != value.end() &&
        !ReadBool(*it, path + ".horizontal_mirror", group.horizontalMirror, error)) return false;
    if (const auto it = value.find("surface_alignment"); it != value.end() &&
        !ReadNumber(*it, path + ".surface_alignment", group.surfaceAlignment, error)) return false;
    if (const auto it = value.find("card_orientation"); it != value.end() &&
        !ReadNumber(*it, path + ".card_orientation", group.cardOrientation, error)) return false;
    if (const auto it = value.find("attachment_pivot"); it != value.end()) {
        if (!it->is_array() || it->size() != 2) return Fail(error, path + ".attachment_pivot", "expected [u, v]");
        if (!ReadNumber((*it)[0], path + ".attachment_pivot[0]", group.attachmentPivotU, error) ||
            !ReadNumber((*it)[1], path + ".attachment_pivot[1]", group.attachmentPivotV, error)) return false;
    }
    if (const auto it = value.find("override_atlas_pivot"); it != value.end() &&
        !ReadBool(*it, path + ".override_atlas_pivot", group.overrideAtlasPivot, error)) return false;
    if (const auto it = value.find("arrangement"); it != value.end()) {
        std::string arrangementName;
        if (!ReadString(*it, path + ".arrangement", arrangementName, error)) return false;
        const auto parsedArrangement = ParseFoliageArrangement(arrangementName);
        if (!parsedArrangement)
            return Fail(error, path + ".arrangement", "unknown arrangement '" + arrangementName + "'");
        group.arrangement = *parsedArrangement;
    }
    if (const auto it = value.find("tip_clustering"); it != value.end() &&
        !ReadNumber(*it, path + ".tip_clustering", group.tipClustering, error)) return false;
    if (const auto it = value.find("radial_spread"); it != value.end() &&
        !ReadNumber(*it, path + ".radial_spread", group.radialSpread, error)) return false;
    if (const auto it = value.find("spacing_jitter"); it != value.end() &&
        !ReadNumber(*it, path + ".spacing_jitter", group.spacingJitter, error)) return false;
    if (const auto it = value.find("upward_bias"); it != value.end() &&
        !ReadNumber(*it, path + ".upward_bias", group.upwardBias, error)) return false;
    if (const auto it = value.find("branch_distribution"); it != value.end()) {
        std::string distributionName;
        if (!ReadString(*it, path + ".branch_distribution", distributionName, error)) return false;
        const auto parsed = ParseBranchDistribution(distributionName);
        if (!parsed) return Fail(error, path + ".branch_distribution", "unknown branch distribution '" + distributionName + "'");
        group.branchDistribution = *parsed;
    }
    if (const auto it = value.find("branches_per_whorl"); it != value.end() &&
        !ReadUint(*it, path + ".branches_per_whorl", group.branchesPerWhorl, error)) return false;
    if (const auto it = value.find("whorl_count"); it != value.end() &&
        !ReadUint(*it, path + ".whorl_count", group.whorlCount, error)) return false;
    if (const auto it = value.find("vertical_spacing"); it != value.end() &&
        !ReadNumber(*it, path + ".vertical_spacing", group.verticalSpacing, error)) return false;
    if (const auto it = value.find("angular_offset"); it != value.end() &&
        !ReadNumber(*it, path + ".angular_offset", group.angularOffset, error)) return false;
    if (const auto it = value.find("azimuth_variation"); it != value.end() &&
        !ReadNumber(*it, path + ".azimuth_variation", group.azimuthVariation, error)) return false;
    if (const auto it = value.find("growth_direction"); it != value.end() &&
        !ReadNumber(*it, path + ".growth_direction", group.growthDirection, error)) return false;
    if (const auto it = value.find("length_curve"); it != value.end() &&
        !ReadCurve(*it, path + ".length_curve", group.lengthCurve, error)) return false;
    if (const auto it = value.find("thickness_curve"); it != value.end() &&
        !ReadCurve(*it, path + ".thickness_curve", group.thicknessCurve, error)) return false;
    if (const auto it = value.find("angle_curve"); it != value.end() &&
        !ReadCurve(*it, path + ".angle_curve", group.angleCurve, error)) return false;
    if (const auto it = value.find("density_curve"); it != value.end() &&
        !ReadCurve(*it, path + ".density_curve", group.densityCurve, error)) return false;
    if (const auto it = value.find("max_fork_depth"); it != value.end() &&
        !ReadUint(*it, path + ".max_fork_depth", group.maxForkDepth, error)) return false;
    if (const auto it = value.find("fork_probability"); it != value.end() &&
        !ReadNumber(*it, path + ".fork_probability", group.forkProbability, error)) return false;
    if (const auto it = value.find("fork_angle"); it != value.end() &&
        !ReadNumber(*it, path + ".fork_angle", group.forkAngle, error)) return false;
    if (const auto it = value.find("child_radius_ratio"); it != value.end() &&
        !ReadNumber(*it, path + ".child_radius_ratio", group.childRadiusRatio, error)) return false;
    if (const auto it = value.find("child_length_ratio"); it != value.end() &&
        !ReadNumber(*it, path + ".child_length_ratio", group.childLengthRatio, error)) return false;
    if (const auto it = value.find("terminal_twig_formation"); it != value.end() &&
        !ReadBool(*it, path + ".terminal_twig_formation", group.terminalTwigFormation, error)) return false;
    if (const auto it = value.find("terminal_twig_count"); it != value.end() &&
        !ReadUint(*it, path + ".terminal_twig_count", group.terminalTwigCount, error)) return false;
    if (const auto it = value.find("outer_canopy_bias"); it != value.end() &&
        !ReadNumber(*it, path + ".outer_canopy_bias", group.outerCanopyBias, error)) return false;
    if (const auto it = value.find("branch_tip_coverage"); it != value.end() &&
        !ReadNumber(*it, path + ".branch_tip_coverage", group.branchTipCoverage, error)) return false;
    if (const auto it = value.find("interior_density"); it != value.end() &&
        !ReadNumber(*it, path + ".interior_density", group.interiorDensity, error)) return false;
    if (const auto it = value.find("foliage_clustering"); it != value.end() &&
        !ReadNumber(*it, path + ".foliage_clustering", group.foliageClustering, error)) return false;
    if (const auto it = value.find("cluster_radius"); it != value.end() &&
        !ReadNumber(*it, path + ".cluster_radius", group.clusterRadius, error)) return false;
    if (const auto it = value.find("cluster_orientation"); it != value.end() &&
        !ReadNumber(*it, path + ".cluster_orientation", group.clusterOrientation, error)) return false;
    if (const auto it = value.find("card_scale_curve"); it != value.end() &&
        !ReadCurve(*it, path + ".card_scale_curve", group.cardScaleCurve, error)) return false;
    if (const auto it = value.find("density_variation"); it != value.end() &&
        !ReadNumber(*it, path + ".density_variation", group.densityVariation, error)) return false;
    if (const auto it = value.find("minimum_spacing"); it != value.end() &&
        !ReadNumber(*it, path + ".minimum_spacing", group.minimumSpacing, error)) return false;
    if (const auto it = value.find("clump_shape"); it != value.end()) {
        std::string shapeName;
        if (!ReadString(*it, path + ".clump_shape", shapeName, error)) return false;
        const auto parsed = ParseGroundClumpShape(shapeName);
        if (!parsed) return Fail(error, path + ".clump_shape", "unknown clump shape '" + shapeName + "'");
        group.clumpShape = *parsed;
    }
    if (const auto it = value.find("clump_radius"); it != value.end() &&
        !ReadNumber(*it, path + ".clump_radius", group.clumpRadius, error)) return false;
    if (const auto it = value.find("ground_embedding"); it != value.end() &&
        !ReadNumber(*it, path + ".ground_embedding", group.groundEmbedding, error)) return false;
    if (const auto it = value.find("base_spread"); it != value.end() &&
        !ReadNumber(*it, path + ".base_spread", group.baseSpread, error)) return false;
    if (const auto it = value.find("lean_direction"); it != value.end() &&
        !ReadNumber(*it, path + ".lean_direction", group.leanDirection, error)) return false;
    if (const auto it = value.find("height_variation"); it != value.end() &&
        !ReadNumber(*it, path + ".height_variation", group.heightVariation, error)) return false;
    if (const auto it = value.find("radial_arrangement"); it != value.end() &&
        !ReadNumber(*it, path + ".radial_arrangement", group.radialArrangement, error)) return false;
    if (const auto it = value.find("blade_width"); it != value.end() &&
        !ReadRange(*it, path + ".blade_width", group.bladeWidth, error)) return false;
    if (const auto it = value.find("blade_height"); it != value.end() &&
        !ReadRange(*it, path + ".blade_height", group.bladeHeight, error)) return false;
    if (const auto it = value.find("textured_cards"); it != value.end() &&
        !ReadBool(*it, path + ".textured_cards", group.texturedCards, error)) return false;
    if (const auto it = value.find("wind_flexibility"); it != value.end() &&
        !ReadNumber(*it, path + ".wind_flexibility", group.windFlexibility, error)) return false;
    if (const auto it = value.find("wind_start"); it != value.end() &&
        !ReadNumber(*it, path + ".wind_start", group.windStart, error)) return false;
    if (const auto it = value.find("wind_end"); it != value.end() &&
        !ReadNumber(*it, path + ".wind_end", group.windEnd, error)) return false;
    if (const auto it = value.find("material"); it != value.end() &&
        !ReadString(*it, path + ".material", group.material, error)) return false;
    if (const auto it = value.find("mesh_assets"); it != value.end()) {
        if (!it->is_array() || it->size() > MaxProceduralMeshAssets)
            return Fail(error, path + ".mesh_assets", "expected an array of at most 16 asset paths");
        group.meshAssets.resize(it->size());
        for (std::size_t i = 0; i < it->size(); ++i) {
            if (!ReadString((*it)[i], path + ".mesh_assets[" + std::to_string(i) + "]", group.meshAssets[i], error))
                return false;
        }
    }
    if (const auto it = value.find("pivot"); it != value.end() &&
        !ReadString(*it, path + ".pivot", group.pivot, error)) return false;
    if (const auto it = value.find("attachment_offset"); it != value.end() &&
        !ReadVec3(*it, path + ".attachment_offset", group.attachmentOffset, error)) return false;
    if (const auto it = value.find("attachment_rotation"); it != value.end() &&
        !ReadVec3(*it, path + ".attachment_rotation", group.attachmentRotation, error)) return false;
    return true;
}

bool ParseLodPolicy(const Json& value, const std::string& path, ProceduralLodPolicy& lod, std::string& error) {
    if (!CheckObject(value, path,
            {"count", "branch_retain", "twig_retain", "foliage_retain", "min_radial", "min_longitudinal"},
            {}, error)) return false;
    if (const auto it = value.find("count"); it != value.end() &&
        !ReadUint(*it, path + ".count", lod.count, error)) return false;
    const auto readTriple = [&](const char* key, std::array<double, 3>& target) {
        const auto it = value.find(key);
        if (it == value.end()) return true;
        if (!it->is_array() || it->size() != 3) return Fail(error, path + "." + key, "expected 3 values");
        return ReadNumber((*it)[0], path + "." + key + "[0]", target[0], error) &&
               ReadNumber((*it)[1], path + "." + key + "[1]", target[1], error) &&
               ReadNumber((*it)[2], path + "." + key + "[2]", target[2], error);
    };
    const auto readUintTriple = [&](const char* key, std::array<uint32_t, 3>& target) {
        const auto it = value.find(key);
        if (it == value.end()) return true;
        if (!it->is_array() || it->size() != 3) return Fail(error, path + "." + key, "expected 3 values");
        return ReadUint((*it)[0], path + "." + key + "[0]", target[0], error) &&
               ReadUint((*it)[1], path + "." + key + "[1]", target[1], error) &&
               ReadUint((*it)[2], path + "." + key + "[2]", target[2], error);
    };
    return readTriple("branch_retain", lod.branchRetain) &&
           readTriple("twig_retain", lod.twigRetain) &&
           readTriple("foliage_retain", lod.foliageRetain) &&
           readUintTriple("min_radial", lod.minRadial) &&
           readUintTriple("min_longitudinal", lod.minLongitudinal);
}

bool ParseBudget(const Json& value, const std::string& path, ProceduralBudget& budget, std::string& error) {
    if (!CheckObject(value, path,
            {"max_triangles", "max_vertices", "max_groups", "max_instances", "max_depth"},
            {}, error)) return false;
    if (const auto it = value.find("max_triangles"); it != value.end() &&
        !ReadUint(*it, path + ".max_triangles", budget.maxTriangles, error)) return false;
    if (const auto it = value.find("max_vertices"); it != value.end() &&
        !ReadUint(*it, path + ".max_vertices", budget.maxVertices, error)) return false;
    if (const auto it = value.find("max_groups"); it != value.end() &&
        !ReadUint(*it, path + ".max_groups", budget.maxGroups, error)) return false;
    if (const auto it = value.find("max_instances"); it != value.end() &&
        !ReadUint(*it, path + ".max_instances", budget.maxInstances, error)) return false;
    if (const auto it = value.find("max_depth"); it != value.end() &&
        !ReadUint(*it, path + ".max_depth", budget.maxDepth, error)) return false;
    return true;
}

bool ValidateMaterial(const ProceduralMaterial& material, const std::string& path, std::string& error) {
    if (!LooksLikeId(material.id)) return Fail(error, path + ".id", "expected a stable ASCII id");
    const float color[4] = {material.baseColor.r, material.baseColor.g, material.baseColor.b, material.baseColor.a};
    for (std::size_t i = 0; i < 4; ++i) {
        if (!std::isfinite(color[i]) || color[i] < 0.0f || color[i] > 4.0f)
            return Fail(error, path + ".base_color", "components must be finite in [0, 4]");
    }
    if (!std::isfinite(material.roughness) || material.roughness < 0.0f || material.roughness > 1.0f)
        return Fail(error, path + ".roughness", "expected a value in [0, 1]");
    if (!std::isfinite(material.metallic) || material.metallic < 0.0f || material.metallic > 1.0f)
        return Fail(error, path + ".metallic", "expected a value in [0, 1]");
    if (!std::isfinite(material.alphaCutoff) || material.alphaCutoff <= 0.0f || material.alphaCutoff > 1.0f)
        return Fail(error, path + ".alpha_cutoff", "expected a value in (0, 1]");
    if (!material.baseColorTexture.empty() &&
        !LooksLikeProjectFile(material.baseColorTexture, {".png", ".jpg", ".jpeg"}))
        return Fail(error, path + ".base_color_texture", "expected a portable .png/.jpg project path");
    return true;
}

bool ValidateRange(const Range& range, double min, double max, const std::string& path, std::string& error) {
    if (!Finite(range.min) || !Finite(range.max) || range.min < min || range.max > max || range.min > range.max)
        return Fail(error, path, "expected finite bounds with min <= max within [" + std::to_string(min) + ", " +
                                      std::to_string(max) + "]");
    return true;
}

bool IsStemKind(ProceduralGroupKind kind) {
    return kind == ProceduralGroupKind::Trunk || kind == ProceduralGroupKind::Branch ||
           kind == ProceduralGroupKind::Twig || kind == ProceduralGroupKind::Root ||
           kind == ProceduralGroupKind::MultiStem;
}

bool IsLeafAttachment(ProceduralGroupKind kind) {
    return kind == ProceduralGroupKind::Foliage || kind == ProceduralGroupKind::Mesh ||
           kind == ProceduralGroupKind::GroundClump;
}

bool ValidateGroup(const ProceduralGroup& group, std::size_t index, const std::set<std::string>& materialIds,
                   std::string& error) {
    const std::string path = "groups[" + std::to_string(index) + "]";
    if (!LooksLikeId(group.id)) return Fail(error, path + ".id", "expected 1 to 64 ASCII letters, digits, '_' or '-'");
    if (!ValidateRange(group.length, 0.001, 200.0, path + ".length", error)) return false;
    if (!Finite(group.baseRadius) || group.baseRadius < 0.0 || group.baseRadius > 20.0)
        return Fail(error, path + ".base_radius", "expected a value in [0, 20]");
    if (!Finite(group.tipRadius) || group.tipRadius < 0.0 || group.tipRadius > group.baseRadius)
        return Fail(error, path + ".tip_radius", "expected a value in [0, base_radius]");
    if (!Finite(group.taper) || group.taper < 0.1 || group.taper > 8.0)
        return Fail(error, path + ".taper", "expected a value in [0.1, 8]");
    if (group.radialResolution < 3 || group.radialResolution > MaxProceduralResolution)
        return Fail(error, path + ".radial_resolution", "expected an integer in [3, 32]");
    if (group.longitudinalResolution < 1 || group.longitudinalResolution > MaxProceduralLongitudinalResolution)
        return Fail(error, path + ".longitudinal_resolution", "expected an integer in [1, 64]");
    if (!Finite(group.curvature) || group.curvature < 0.0 || group.curvature > 8.0)
        return Fail(error, path + ".curvature", "expected a value in [0, 8]");
    if (!Finite(group.directionalNoise) || group.directionalNoise < 0.0 || group.directionalNoise > 4.0)
        return Fail(error, path + ".directional_noise", "expected a value in [0, 4]");
    if (!Finite(group.gravity) || group.gravity < -8.0 || group.gravity > 8.0)
        return Fail(error, path + ".gravity", "expected a value in [-8, 8]");
    if (!ValidateRange(group.count, 0.0, MaxProceduralCount, path + ".count", error)) return false;
    if (std::floor(group.count.min) != group.count.min || std::floor(group.count.max) != group.count.max)
        return Fail(error, path + ".count", "count bounds must be integers");
    if (!Finite(group.attachStart) || !Finite(group.attachEnd) || group.attachStart < 0.0 ||
        group.attachEnd > 1.0 || group.attachStart > group.attachEnd)
        return Fail(error, path + ".attach_start", "attach range must be within [0, 1] with start <= end");
    std::string curveError;
    if (!group.growthCurve.Validate(&curveError)) return Fail(error, path + ".growth_curve", curveError);
    if (!ValidateRange(group.branchAngle, 0.0, 180.0, path + ".branch_angle", error)) return false;
    if (!ValidateRange(group.azimuth, 0.0, 360.0, path + ".azimuth", error)) return false;
    if (!ValidateRange(group.scaleVariation, 0.05, 5.0, path + ".scale_variation", error)) return false;
    if (!Finite(group.orientationVariation) || group.orientationVariation < 0.0 || group.orientationVariation > 180.0)
        return Fail(error, path + ".orientation_variation", "expected a value in [0, 180]");
    if (!Finite(group.foliageDensity) || group.foliageDensity < 0.0 || group.foliageDensity > 4.0)
        return Fail(error, path + ".foliage_density", "expected a value in [0, 4]");
    if (!Finite(group.cardWidth) || group.cardWidth < 0.01 || group.cardWidth > 20.0)
        return Fail(error, path + ".card_width", "expected a value in [0.01, 20]");
    if (!Finite(group.cardHeight) || group.cardHeight < 0.01 || group.cardHeight > 20.0)
        return Fail(error, path + ".card_height", "expected a value in [0.01, 20]");
    if (!Finite(group.windStart) || !Finite(group.windEnd) || group.windStart < 0.0 || group.windStart > 1.0 ||
        group.windEnd < 0.0 || group.windEnd > 1.0)
        return Fail(error, path + ".wind_start", "wind weights must be in [0, 1]");
    if (materialIds.find(group.material) == materialIds.end())
        return Fail(error, path + ".material", "unknown material '" + group.material + "'");
    if (group.kind == ProceduralGroupKind::Mesh) {
        if (group.meshAssets.empty() || group.meshAssets.size() > MaxProceduralMeshAssets)
            return Fail(error, path + ".mesh_assets", "mesh groups require 1 to 16 asset paths");
        for (std::size_t i = 0; i < group.meshAssets.size(); ++i) {
            if (!LooksLikeProjectFile(group.meshAssets[i], {".glb", ".gltf"}))
                return Fail(error, path + ".mesh_assets[" + std::to_string(i) + "]", "expected a portable .glb/.gltf path");
        }
    } else if (!group.meshAssets.empty()) {
        return Fail(error, path + ".mesh_assets", "only mesh groups may declare mesh_assets");
    }
    bool pivotKnown = false;
    for (const auto* pivot : Pivots) pivotKnown |= group.pivot == pivot;
    if (!pivotKnown) return Fail(error, path + ".pivot", "expected origin, base, center or tip");
    if (!Finite3(group.attachmentOffset) || !Finite3(group.attachmentRotation))
        return Fail(error, path + ".attachment_rotation", "attachment transform must be finite");
    if (!group.foliageAtlas.empty() &&
        !LooksLikeProjectFile(group.foliageAtlas, {".groveatlas.json"}))
        return Fail(error, path + ".foliage_atlas", "expected a project-relative .groveatlas.json path");
    if (!Finite(group.bendAmount) || group.bendAmount < 0.0 || group.bendAmount > 1.0)
        return Fail(error, path + ".bend_amount", "expected a value in [0, 1]");
    if (!Finite(group.foldAngle) || group.foldAngle < 0.0 || group.foldAngle > 180.0)
        return Fail(error, path + ".fold_angle", "expected a value in [0, 180] degrees");
    if (group.cardSegments < 1 || group.cardSegments > MaxProceduralCardSegments)
        return Fail(error, path + ".card_segments", "expected an integer in [1, 8]");
    if (!Finite(group.surfaceAlignment) || group.surfaceAlignment < 0.0 || group.surfaceAlignment > 1.0)
        return Fail(error, path + ".surface_alignment", "expected a value in [0, 1]");
    if (!Finite(group.cardOrientation) || group.cardOrientation < -180.0 || group.cardOrientation > 180.0)
        return Fail(error, path + ".card_orientation", "expected a value in [-180, 180] degrees");
    if (!Finite(group.attachmentPivotU) || group.attachmentPivotU < 0.0 || group.attachmentPivotU > 1.0 ||
        !Finite(group.attachmentPivotV) || group.attachmentPivotV < 0.0 || group.attachmentPivotV > 1.0)
        return Fail(error, path + ".attachment_pivot", "attachment pivot must stay within [0, 1]");
    if (!Finite(group.tipClustering) || group.tipClustering < 0.0 || group.tipClustering > 1.0)
        return Fail(error, path + ".tip_clustering", "expected a value in [0, 1]");
    if (!Finite(group.radialSpread) || group.radialSpread < 0.0 || group.radialSpread > 2.0)
        return Fail(error, path + ".radial_spread", "expected a value in [0, 2]");
    if (!Finite(group.spacingJitter) || group.spacingJitter < 0.0 || group.spacingJitter > 1.0)
        return Fail(error, path + ".spacing_jitter", "expected a value in [0, 1]");
    if (!Finite(group.upwardBias) || group.upwardBias < 0.0 || group.upwardBias > 1.0)
        return Fail(error, path + ".upward_bias", "expected a value in [0, 1]");
    if (group.branchDistribution != BranchDistribution::Random &&
        group.kind != ProceduralGroupKind::Branch && group.kind != ProceduralGroupKind::Twig)
        return Fail(error, path + ".branch_distribution", "branch distributions apply only to branch and twig groups");
    if (group.branchesPerWhorl < 1 || group.branchesPerWhorl > 64)
        return Fail(error, path + ".branches_per_whorl", "expected an integer in [1, 64]");
    if (group.whorlCount > 128)
        return Fail(error, path + ".whorl_count", "expected an integer in [0, 128]");
    if (!Finite(group.verticalSpacing) || group.verticalSpacing < 0.0 || group.verticalSpacing > 1.0)
        return Fail(error, path + ".vertical_spacing", "expected a value in [0, 1]");
    if (!Finite(group.angularOffset) || group.angularOffset < -3600.0 || group.angularOffset > 3600.0)
        return Fail(error, path + ".angular_offset", "expected degrees in [-3600, 3600]");
    if (!Finite(group.azimuthVariation) || group.azimuthVariation < 0.0 || group.azimuthVariation > 180.0)
        return Fail(error, path + ".azimuth_variation", "expected degrees in [0, 180]");
    if (!Finite(group.growthDirection) || group.growthDirection < -1.0 || group.growthDirection > 1.0)
        return Fail(error, path + ".growth_direction", "expected a value in [-1, 1]");
    if (!group.lengthCurve.Validate(&curveError)) return Fail(error, path + ".length_curve", curveError);
    if (!group.thicknessCurve.Validate(&curveError)) return Fail(error, path + ".thickness_curve", curveError);
    if (!group.angleCurve.Validate(&curveError)) return Fail(error, path + ".angle_curve", curveError);
    if (!group.densityCurve.Validate(&curveError)) return Fail(error, path + ".density_curve", curveError);
    if (group.maxForkDepth > 8) return Fail(error, path + ".max_fork_depth", "expected an integer in [0, 8]");
    if (!Finite(group.forkProbability) || group.forkProbability < 0.0 || group.forkProbability > 1.0)
        return Fail(error, path + ".fork_probability", "expected a value in [0, 1]");
    if (!Finite(group.forkAngle) || group.forkAngle < 0.0 || group.forkAngle > 180.0)
        return Fail(error, path + ".fork_angle", "expected a value in [0, 180] degrees");
    if (!Finite(group.childRadiusRatio) || group.childRadiusRatio < 0.05 || group.childRadiusRatio > 2.0)
        return Fail(error, path + ".child_radius_ratio", "expected a value in [0.05, 2]");
    if (!Finite(group.childLengthRatio) || group.childLengthRatio < 0.05 || group.childLengthRatio > 2.0)
        return Fail(error, path + ".child_length_ratio", "expected a value in [0.05, 2]");
    if (group.terminalTwigCount > 8)
        return Fail(error, path + ".terminal_twig_count", "expected an integer in [0, 8]");
    if (!Finite(group.outerCanopyBias) || group.outerCanopyBias < 0.0 || group.outerCanopyBias > 1.0)
        return Fail(error, path + ".outer_canopy_bias", "expected a value in [0, 1]");
    if (!Finite(group.branchTipCoverage) || group.branchTipCoverage < 0.0 || group.branchTipCoverage > 1.0)
        return Fail(error, path + ".branch_tip_coverage", "expected a value in [0, 1]");
    if (!Finite(group.interiorDensity) || group.interiorDensity < 0.0 || group.interiorDensity > 2.0)
        return Fail(error, path + ".interior_density", "expected a value in [0, 2]");
    if (!Finite(group.foliageClustering) || group.foliageClustering < 0.0 || group.foliageClustering > 1.0)
        return Fail(error, path + ".foliage_clustering", "expected a value in [0, 1]");
    if (!Finite(group.clusterRadius) || group.clusterRadius < 0.0 || group.clusterRadius > 4.0)
        return Fail(error, path + ".cluster_radius", "expected a value in [0, 4]");
    if (!Finite(group.clusterOrientation) || group.clusterOrientation < 0.0 || group.clusterOrientation > 1.0)
        return Fail(error, path + ".cluster_orientation", "expected a value in [0, 1]");
    if (!group.cardScaleCurve.Validate(&curveError)) return Fail(error, path + ".card_scale_curve", curveError);
    if (!Finite(group.densityVariation) || group.densityVariation < 0.0 || group.densityVariation > 1.0)
        return Fail(error, path + ".density_variation", "expected a value in [0, 1]");
    if (!Finite(group.minimumSpacing) || group.minimumSpacing < 0.0 || group.minimumSpacing > 1.0)
        return Fail(error, path + ".minimum_spacing", "expected a value in [0, 1]");
    if (!Finite(group.clumpRadius) || group.clumpRadius < 0.005 || group.clumpRadius > 20.0)
        return Fail(error, path + ".clump_radius", "expected a value in [0.005, 20]");
    if (!Finite(group.groundEmbedding) || group.groundEmbedding < 0.0 || group.groundEmbedding > 0.5)
        return Fail(error, path + ".ground_embedding", "expected a value in [0, 0.5]");
    if (!Finite(group.baseSpread) || group.baseSpread < 0.0 || group.baseSpread > 1.0)
        return Fail(error, path + ".base_spread", "expected a value in [0, 1]");
    if (!Finite(group.leanDirection) || group.leanDirection < 0.0 || group.leanDirection > 360.0)
        return Fail(error, path + ".lean_direction", "expected degrees in [0, 360]");
    if (!Finite(group.heightVariation) || group.heightVariation < 0.0 || group.heightVariation > 1.0)
        return Fail(error, path + ".height_variation", "expected a value in [0, 1]");
    if (!Finite(group.radialArrangement) || group.radialArrangement < 0.0 || group.radialArrangement > 1.0)
        return Fail(error, path + ".radial_arrangement", "expected a value in [0, 1]");
    if (!ValidateRange(group.bladeWidth, 0.005, 5.0, path + ".blade_width", error)) return false;
    if (!ValidateRange(group.bladeHeight, 0.02, 20.0, path + ".blade_height", error)) return false;
    if (!Finite(group.windFlexibility) || group.windFlexibility < 0.0 || group.windFlexibility > 1.0)
        return Fail(error, path + ".wind_flexibility", "expected a value in [0, 1]");
    if (!group.foliageAtlas.empty() && group.kind != ProceduralGroupKind::Foliage &&
        group.kind != ProceduralGroupKind::GroundClump)
        return Fail(error, path + ".foliage_atlas", "only foliage and ground clump groups may reference a foliage atlas");
    (void)IsLeafAttachment(group.kind);
    return true;
}

bool ValidateLodPolicy(const ProceduralLodPolicy& lod, std::string& error) {
    if (lod.count < 1 || lod.count > MaxTreeLods)
        return Fail(error, "lod.count", "expected an integer in [1, 3]");
    for (uint32_t i = 0; i < MaxTreeLods; ++i) {
        if (!Finite(lod.branchRetain[i]) || lod.branchRetain[i] < 0.0 || lod.branchRetain[i] > 1.0 ||
            !Finite(lod.twigRetain[i]) || lod.twigRetain[i] < 0.0 || lod.twigRetain[i] > 1.0 ||
            !Finite(lod.foliageRetain[i]) || lod.foliageRetain[i] < 0.0 || lod.foliageRetain[i] > 1.0)
            return Fail(error, "lod.retain", "LOD retain values must be within [0, 1]");
        if (lod.minRadial[i] < 3 || lod.minRadial[i] > MaxProceduralResolution)
            return Fail(error, "lod.min_radial", "expected radial minimums in [3, 32]");
        if (lod.minLongitudinal[i] < 1 || lod.minLongitudinal[i] > MaxProceduralLongitudinalResolution)
            return Fail(error, "lod.min_longitudinal", "expected longitudinal minimums in [1, 64]");
    }
    return true;
}

bool ValidateBudget(const ProceduralBudget& budget, std::string& error) {
    if (budget.maxTriangles < 1 || budget.maxTriangles > MaxProceduralBudgetTriangles)
        return Fail(error, "budget.max_triangles", "expected an integer in [1, 1000000]");
    if (budget.maxVertices < 1 || budget.maxVertices > MaxProceduralBudgetVertices)
        return Fail(error, "budget.max_vertices", "expected an integer in [1, 1000000]");
    if (budget.maxGroups < 1 || budget.maxGroups > MaxProceduralGroups)
        return Fail(error, "budget.max_groups", "expected an integer in [1, 128]");
    if (budget.maxInstances < 1 || budget.maxInstances > MaxProceduralInstances)
        return Fail(error, "budget.max_instances", "expected an integer in [1, 8192]");
    if (budget.maxDepth < 1 || budget.maxDepth > MaxProceduralDepth)
        return Fail(error, "budget.max_depth", "expected an integer in [1, 12]");
    return true;
}

bool ValidateDefinition(const ProceduralTreeDefinition& definition, std::string& error) {
    if (definition.schemaVersion != ProceduralSchemaVersion)
        return Fail(error, "schema_version", "unsupported schema version");
    if (definition.generatorVersion != ProceduralGeneratorVersion)
        return Fail(error, "generator_version", "unsupported generator version");
    if (!LooksLikeId(definition.id)) return Fail(error, "id", "expected 1 to 64 ASCII letters, digits, '_' or '-'");
    if (definition.name.size() > 128 || definition.name.find('\0') != std::string::npos)
        return Fail(error, "name", "expected at most 128 UTF-8 characters");
    if (definition.variants < 1 || definition.variants > MaxTreeVariants)
        return Fail(error, "variants", "expected an integer in [1, 16]");
    if (!(definition.windStiffness >= 0.25f && definition.windStiffness <= 2.0f))
        return Fail(error, "wind_stiffness", "expected a finite multiplier in [0.25, 2]");
    if (!ValidateLodPolicy(definition.lod, error) || !ValidateBudget(definition.budget, error)) return false;
    if (definition.collision) {
        const auto& capsule = *definition.collision;
        if (!(capsule.radius > 0.0 && capsule.radius <= 1000.0) ||
            !(capsule.height >= 2.0 * capsule.radius && capsule.height <= 1000.0))
            return Fail(error, "collision", "capsule must have radius > 0 and height >= 2 * radius");
    }
    if (definition.canopy.shape != CanopyEnvelopeShape::None || definition.canopy.startHeight != 2.0 ||
        definition.canopy.height != 6.0 || definition.canopy.radius != 2.5) {
        const auto& canopy = definition.canopy;
        if (!Finite(canopy.startHeight) || canopy.startHeight < 0.0 || canopy.startHeight > 200.0)
            return Fail(error, "canopy.start_height", "expected a value in [0, 200]");
        if (!Finite(canopy.height) || canopy.height <= 0.0 || canopy.height > 200.0)
            return Fail(error, "canopy.height", "expected a value in (0, 200]");
        if (!Finite(canopy.radius) || canopy.radius <= 0.0 || canopy.radius > 200.0)
            return Fail(error, "canopy.radius", "expected a value in (0, 200]");
        if (!Finite(canopy.lowerClearance) || canopy.lowerClearance < 0.0 || canopy.lowerClearance > canopy.height)
            return Fail(error, "canopy.lower_clearance", "expected a value in [0, canopy.height]");
        if (!Finite(canopy.density) || canopy.density < 0.0 || canopy.density > 4.0)
            return Fail(error, "canopy.density", "expected a value in [0, 4]");
        if (!Finite(canopy.irregularity) || canopy.irregularity < 0.0 || canopy.irregularity > 1.0)
            return Fail(error, "canopy.irregularity", "expected a value in [0, 1]");
        if (!Finite(canopy.branchExtension) || canopy.branchExtension < 0.0 || canopy.branchExtension > 2.0)
            return Fail(error, "canopy.branch_extension", "expected a value in [0, 2]");
        if (!Finite(canopy.outerVariation) || canopy.outerVariation < 0.0 || canopy.outerVariation > 1.0)
            return Fail(error, "canopy.outer_variation", "expected a value in [0, 1]");
        if (!Finite(canopy.asymmetry.x) || !Finite(canopy.asymmetry.y) ||
            canopy.asymmetry.x < -1.0 || canopy.asymmetry.x > 1.0 ||
            canopy.asymmetry.y < -1.0 || canopy.asymmetry.y > 1.0)
            return Fail(error, "canopy.asymmetry", "expected horizontal asymmetry in [-1, 1]");
        std::string curveError;
        if (!canopy.silhouette.Validate(&curveError)) return Fail(error, "canopy.silhouette", curveError);
    }
    if (definition.materials.empty() || definition.materials.size() > MaxProceduralMaterials)
        return Fail(error, "materials", "expected 1 to 16 materials");
    std::set<std::string> materialIds;
    for (std::size_t i = 0; i < definition.materials.size(); ++i) {
        const auto& material = definition.materials[i];
        if (!ValidateMaterial(material, "materials[" + std::to_string(i) + "]", error)) return false;
        if (!materialIds.insert(material.id).second)
            return Fail(error, "materials[" + std::to_string(i) + "].id", "duplicate material id '" + material.id + "'");
    }
    if (definition.groups.empty() || definition.groups.size() > MaxProceduralGroups)
        return Fail(error, "groups", "expected 1 to 128 groups");
    if (definition.groups.size() > definition.budget.maxGroups)
        return Fail(error, "budget.max_groups", "group count exceeds the configured max_groups budget");
    std::set<std::string> ids;
    std::set<std::string> kinds;
    std::size_t treeRoots = 0;
    for (std::size_t i = 0; i < definition.groups.size(); ++i) {
        const auto& group = definition.groups[i];
        if (!ValidateGroup(group, i, materialIds, error)) return false;
        if (!ids.insert(group.id).second)
            return Fail(error, "groups[" + std::to_string(i) + "].id", "duplicate group id '" + group.id + "'");
        if (group.kind == ProceduralGroupKind::Tree) {
            ++treeRoots;
            if (!group.parent.empty())
                return Fail(error, "groups[" + std::to_string(i) + "].parent", "tree root cannot have a parent");
            if (!group.enabled)
                return Fail(error, "groups[" + std::to_string(i) + "].enabled", "tree root must remain enabled");
        } else if (group.parent.empty()) {
            return Fail(error, "groups[" + std::to_string(i) + "].parent", "only the tree group may omit a parent");
        }
    }
    if (treeRoots != 1) return Fail(error, "groups", "definition requires exactly one tree group");

    std::map<std::string, const ProceduralGroup*> byId;
    for (const auto& group : definition.groups) byId.emplace(group.id, &group);
    const auto kindOf = [&](const std::string& id) { return byId.find(id)->second->kind; };
    for (std::size_t i = 0; i < definition.groups.size(); ++i) {
        const auto& group = definition.groups[i];
        const std::string path = "groups[" + std::to_string(i) + "]";
        if (group.kind == ProceduralGroupKind::Tree) continue;
        const auto parent = byId.find(group.parent);
        if (parent == byId.end())
            return Fail(error, path + ".parent", "unknown parent '" + group.parent + "'");
        if (parent->second == &group) return Fail(error, path + ".parent", "group cannot parent itself");
        if (IsLeafAttachment(parent->second->kind))
            return Fail(error, path + ".parent", "leaf, ground clump and mesh groups cannot have children");
        if ((group.kind == ProceduralGroupKind::Trunk || group.kind == ProceduralGroupKind::Root ||
             group.kind == ProceduralGroupKind::GroundClump || group.kind == ProceduralGroupKind::MultiStem) &&
            parent->second->kind != ProceduralGroupKind::Tree)
            return Fail(error, path + ".parent", "trunk, root, ground clump and multi-stem groups must be children of the tree root");
        if ((group.kind == ProceduralGroupKind::Branch || group.kind == ProceduralGroupKind::Twig ||
             group.kind == ProceduralGroupKind::Foliage) && parent->second->kind == ProceduralGroupKind::Tree)
            return Fail(error, path + ".parent", "branch, twig and foliage groups require a stem parent");
        if (group.kind == ProceduralGroupKind::Mesh && parent->second->kind == ProceduralGroupKind::Tree) {
            // Root-level imported trunk assets are permitted.
        } else if (group.kind == ProceduralGroupKind::Mesh && parent->second->kind != ProceduralGroupKind::Tree &&
                   !IsStemKind(parent->second->kind)) {
            return Fail(error, path + ".parent", "mesh groups require a tree or stem parent");
        }
        (void)kindOf;
    }

    // Reachability, cycles and configured depth.
    const auto tree = std::find_if(definition.groups.begin(), definition.groups.end(),
                                   [](const ProceduralGroup& group) { return group.kind == ProceduralGroupKind::Tree; });
    std::map<const ProceduralGroup*, std::vector<const ProceduralGroup*>> children;
    for (const auto& group : definition.groups) {
        if (group.kind != ProceduralGroupKind::Tree) children[byId.find(group.parent)->second].push_back(&group);
    }
    std::set<const ProceduralGroup*> visited;
    const auto visit = [&](const auto& self, const ProceduralGroup* group, uint32_t depth) -> bool {
        if (!visited.insert(group).second) return Fail(error, "groups", "parent-child cycle through '" + group->id + "'");
        if (depth > definition.budget.maxDepth || depth > MaxProceduralDepth)
            return Fail(error, "groups." + group->id, "group hierarchy exceeds max_depth");
        for (const auto* child : children[group]) {
            if (!self(self, child, depth + 1)) return false;
        }
        return true;
    };
    if (!visit(visit, &*tree, 0)) return false;
    if (visited.size() != definition.groups.size()) {
        for (const auto& group : definition.groups) {
            if (!visited.count(&group))
                return Fail(error, "groups", "group '" + group.id + "' is not reachable from the tree root");
        }
    }
    std::size_t enabled = 0;
    for (const auto& group : definition.groups) enabled += group.enabled ? 1u : 0u;
    if (enabled <= 1) return Fail(error, "groups", "at least one enabled geometry group is required");
    (void)kinds;
    return true;
}

bool ResolveDefinitionPath(std::string_view path, std::string& error) {
    auto canonical = VirtualFileSystem::Get().CanonicalProjectReference(path, &error);
    if (!canonical.empty() && !HasSuffix(canonical, ".gtree")) {
        error = "expected a .gtree project path";
        canonical.clear();
    }
    return !canonical.empty();
}

OrderedJson CurveJson(const DistributionCurve& curve) {
    OrderedJson result = OrderedJson::array();
    for (const auto& point : curve.points) result.push_back(OrderedJson::array({point.x, point.y}));
    return result;
}

OrderedJson RangeJson(const Range& range) {
    return OrderedJson::array({range.min, range.max});
}

OrderedJson MaterialJson(const ProceduralMaterial& material) {
    return OrderedJson{
        {"id", material.id},
        {"base_color", OrderedJson::array({material.baseColor.x, material.baseColor.y, material.baseColor.z, material.baseColor.w})},
        {"base_color_texture", material.baseColorTexture},
        {"roughness", material.roughness},
        {"metallic", material.metallic},
        {"double_sided", material.doubleSided},
        {"alpha_masked", material.alphaMasked},
        {"alpha_cutoff", material.alphaCutoff},
    };
}

OrderedJson GroupJson(const ProceduralGroup& group) {
    OrderedJson result{
        {"id", group.id},
        {"kind", std::string(ProceduralGroupKindName(group.kind))},
        {"parent", group.parent},
        {"enabled", group.enabled},
        {"seed", group.seed},
        {"length", RangeJson(group.length)},
        {"base_radius", group.baseRadius},
        {"tip_radius", group.tipRadius},
        {"taper", group.taper},
        {"radial_resolution", group.radialResolution},
        {"longitudinal_resolution", group.longitudinalResolution},
        {"curvature", group.curvature},
        {"directional_noise", group.directionalNoise},
        {"gravity", group.gravity},
        {"count", RangeJson(group.count)},
        {"attach_start", group.attachStart},
        {"attach_end", group.attachEnd},
        {"growth_curve", CurveJson(group.growthCurve)},
        {"branch_angle", RangeJson(group.branchAngle)},
        {"azimuth", RangeJson(group.azimuth)},
        {"scale_variation", RangeJson(group.scaleVariation)},
        {"orientation_variation", group.orientationVariation},
        {"foliage_density", group.foliageDensity},
        {"card_width", group.cardWidth},
        {"card_height", group.cardHeight},
        {"foliage_atlas", group.foliageAtlas},
        {"card_mode", std::string(FoliageCardModeName(group.cardMode))},
        {"bend_amount", group.bendAmount},
        {"fold_angle", group.foldAngle},
        {"card_segments", group.cardSegments},
        {"preserve_aspect", group.preserveAspect},
        {"random_rotation", group.randomRotation},
        {"horizontal_mirror", group.horizontalMirror},
        {"surface_alignment", group.surfaceAlignment},
        {"card_orientation", group.cardOrientation},
        {"attachment_pivot", OrderedJson::array({group.attachmentPivotU, group.attachmentPivotV})},
        {"override_atlas_pivot", group.overrideAtlasPivot},
        {"arrangement", std::string(FoliageArrangementName(group.arrangement))},
        {"tip_clustering", group.tipClustering},
        {"radial_spread", group.radialSpread},
        {"spacing_jitter", group.spacingJitter},
        {"upward_bias", group.upwardBias},
        {"branch_distribution", std::string(BranchDistributionName(group.branchDistribution))},
        {"branches_per_whorl", group.branchesPerWhorl},
        {"whorl_count", group.whorlCount},
        {"vertical_spacing", group.verticalSpacing},
        {"angular_offset", group.angularOffset},
        {"azimuth_variation", group.azimuthVariation},
        {"growth_direction", group.growthDirection},
        {"length_curve", CurveJson(group.lengthCurve)},
        {"thickness_curve", CurveJson(group.thicknessCurve)},
        {"angle_curve", CurveJson(group.angleCurve)},
        {"density_curve", CurveJson(group.densityCurve)},
        {"max_fork_depth", group.maxForkDepth},
        {"fork_probability", group.forkProbability},
        {"fork_angle", group.forkAngle},
        {"child_radius_ratio", group.childRadiusRatio},
        {"child_length_ratio", group.childLengthRatio},
        {"terminal_twig_formation", group.terminalTwigFormation},
        {"terminal_twig_count", group.terminalTwigCount},
        {"outer_canopy_bias", group.outerCanopyBias},
        {"branch_tip_coverage", group.branchTipCoverage},
        {"interior_density", group.interiorDensity},
        {"foliage_clustering", group.foliageClustering},
        {"cluster_radius", group.clusterRadius},
        {"cluster_orientation", group.clusterOrientation},
        {"card_scale_curve", CurveJson(group.cardScaleCurve)},
        {"density_variation", group.densityVariation},
        {"minimum_spacing", group.minimumSpacing},
        {"clump_shape", std::string(GroundClumpShapeName(group.clumpShape))},
        {"clump_radius", group.clumpRadius},
        {"ground_embedding", group.groundEmbedding},
        {"base_spread", group.baseSpread},
        {"lean_direction", group.leanDirection},
        {"height_variation", group.heightVariation},
        {"radial_arrangement", group.radialArrangement},
        {"blade_width", RangeJson(group.bladeWidth)},
        {"blade_height", RangeJson(group.bladeHeight)},
        {"textured_cards", group.texturedCards},
        {"wind_flexibility", group.windFlexibility},
        {"wind_start", group.windStart},
        {"wind_end", group.windEnd},
        {"material", group.material},
        {"mesh_assets", group.meshAssets},
        {"pivot", group.pivot},
        {"attachment_offset", OrderedJson::array({group.attachmentOffset.x, group.attachmentOffset.y, group.attachmentOffset.z})},
        {"attachment_rotation", OrderedJson::array({group.attachmentRotation.x, group.attachmentRotation.y, group.attachmentRotation.z})},
    };
    return result;
}

} // namespace

std::string_view ProceduralGroupKindName(ProceduralGroupKind kind) {
    switch (kind) {
        case ProceduralGroupKind::Tree: return "tree";
        case ProceduralGroupKind::Trunk: return "trunk";
        case ProceduralGroupKind::Branch: return "branch";
        case ProceduralGroupKind::Twig: return "twig";
        case ProceduralGroupKind::Foliage: return "foliage";
        case ProceduralGroupKind::Mesh: return "mesh";
        case ProceduralGroupKind::Root: return "root";
        case ProceduralGroupKind::GroundClump: return "ground_clump";
        case ProceduralGroupKind::MultiStem: return "multi_stem";
    }
    return "branch";
}

std::optional<ProceduralGroupKind> ParseProceduralGroupKind(std::string_view name) {
    for (std::size_t i = 0; i < GroupKinds.size(); ++i) {
        if (name == GroupKinds[i]) return static_cast<ProceduralGroupKind>(i);
    }
    return std::nullopt;
}

std::string_view BranchDistributionName(BranchDistribution distribution) {
    return BranchDistributions[static_cast<std::size_t>(distribution)];
}

std::optional<BranchDistribution> ParseBranchDistribution(std::string_view name) {
    for (std::size_t i = 0; i < BranchDistributions.size(); ++i) {
        if (name == BranchDistributions[i]) return static_cast<BranchDistribution>(i);
    }
    return std::nullopt;
}

std::string_view GroundClumpShapeName(GroundClumpShape shape) {
    return GroundClumpShapes[static_cast<std::size_t>(shape)];
}

std::optional<GroundClumpShape> ParseGroundClumpShape(std::string_view name) {
    for (std::size_t i = 0; i < GroundClumpShapes.size(); ++i) {
        if (name == GroundClumpShapes[i]) return static_cast<GroundClumpShape>(i);
    }
    return std::nullopt;
}

std::string_view CanopyEnvelopeShapeName(CanopyEnvelopeShape shape) {
    return CanopyShapes[static_cast<std::size_t>(shape)];
}

std::optional<CanopyEnvelopeShape> ParseCanopyEnvelopeShape(std::string_view name) {
    for (std::size_t i = 0; i < CanopyShapes.size(); ++i) {
        if (name == CanopyShapes[i]) return static_cast<CanopyEnvelopeShape>(i);
    }
    return std::nullopt;
}

double ProceduralCanopy::Profile(double normalizedHeight) const {
    const double t = std::clamp(normalizedHeight, 0.0, 1.0);
    switch (shape) {
        case CanopyEnvelopeShape::None: return 0.0;
        case CanopyEnvelopeShape::Conical: return std::pow(1.0 - t, 0.75);
        case CanopyEnvelopeShape::Rounded: return std::pow(std::max(0.0, std::sin(kPi * t)), 0.55);
        case CanopyEnvelopeShape::Ellipsoidal:
            return std::sqrt(std::max(0.0, 1.0 - (2.0 * t - 1.0) * (2.0 * t - 1.0)));
        case CanopyEnvelopeShape::Columnar: {
            const double core = std::sqrt(std::max(0.0, std::sin(kPi * t)));
            return 0.42 + 0.58 * core;
        }
        case CanopyEnvelopeShape::Spreading: {
            const double lowered = std::pow(t, 0.72);
            return std::pow(std::max(0.0, std::sin(kPi * lowered)), 0.7);
        }
        case CanopyEnvelopeShape::InvertedCone: return std::pow(t, 0.8);
        case CanopyEnvelopeShape::Custom: return std::clamp(silhouette.Evaluate(t), 0.0, 1.0);
    }
    return 0.0;
}

double ProceduralCanopy::RadiusAtHeight(double heightMeters) const {
    if (!Enabled() || height <= 0.0) return 0.0;
    const double t = (heightMeters - startHeight) / height;
    if (t < 0.0 || t > 1.0) return 0.0;
    const double profile = Profile(t);
    const double irregular = 1.0 + irregularity * 0.35 * std::sin(t * 13.7 + 0.6) +
                             outerVariation * 0.25 * std::sin(t * 7.9 + 1.9);
    return std::max(0.0, radius * profile * irregular);
}

glm::dvec2 ProceduralCanopy::CenterAtHeight(double heightMeters) const {
    if (!Enabled() || height <= 0.0) return {0.0, 0.0};
    const double t = std::clamp((heightMeters - startHeight) / height, 0.0, 1.0);
    const double localRadius = std::max(0.0, radius * Profile(t));
    return {asymmetry.x * localRadius * 0.5, asymmetry.y * localRadius * 0.5};
}

std::string_view FoliageCardModeName(FoliageCardMode mode) {
    return CardModes[static_cast<std::size_t>(mode)];
}

std::optional<FoliageCardMode> ParseFoliageCardMode(std::string_view name) {
    for (std::size_t i = 0; i < CardModes.size(); ++i) {
        if (name == CardModes[i]) return static_cast<FoliageCardMode>(i);
    }
    return std::nullopt;
}

std::string_view FoliageArrangementName(FoliageArrangement arrangement) {
    return Arrangements[static_cast<std::size_t>(arrangement)];
}

std::optional<FoliageArrangement> ParseFoliageArrangement(std::string_view name) {
    for (std::size_t i = 0; i < Arrangements.size(); ++i) {
        if (name == Arrangements[i]) return static_cast<FoliageArrangement>(i);
    }
    return std::nullopt;
}

namespace {
FoliageCardMode EffectiveFoliageCardMode(FoliageCardMode mode, uint32_t lod) {
    switch (mode) {
        case FoliageCardMode::TripleCrossedCards:
            if (lod == 0) return FoliageCardMode::TripleCrossedCards;
            if (lod == 1) return FoliageCardMode::CrossedCards;
            return FoliageCardMode::SingleQuad;
        case FoliageCardMode::CrossedCards:
            return lod >= 2 ? FoliageCardMode::SingleQuad : FoliageCardMode::CrossedCards;
        default:
            return mode;
    }
}
} // namespace

uint32_t EffectiveFoliageCardSegments(FoliageCardMode mode, uint32_t segments, uint32_t lod) {
    segments = std::clamp(segments, 1u, MaxProceduralCardSegments);
    if (mode == FoliageCardMode::BentCard || mode == FoliageCardMode::FoldedCard) {
        return segments > lod ? std::max(1u, segments - lod) : 1u;
    }
    return 1u;
}

uint32_t FoliageCardTriangleCount(FoliageCardMode mode, uint32_t segments, uint32_t lod) {
    const FoliageCardMode effective = EffectiveFoliageCardMode(mode, lod);
    const uint32_t effectiveSegments = EffectiveFoliageCardSegments(mode, segments, lod);
    switch (effective) {
        case FoliageCardMode::SingleQuad: return 2;
        case FoliageCardMode::BentCard: return 2 * effectiveSegments;
        case FoliageCardMode::CrossedCards: return 4;
        case FoliageCardMode::TripleCrossedCards: return 6;
        case FoliageCardMode::FoldedCard: return 4 * effectiveSegments;
    }
    return 2;
}

uint32_t FoliageCardVertexCount(FoliageCardMode mode, uint32_t segments, uint32_t lod) {
    const FoliageCardMode effective = EffectiveFoliageCardMode(mode, lod);
    const uint32_t effectiveSegments = EffectiveFoliageCardSegments(mode, segments, lod);
    switch (effective) {
        case FoliageCardMode::SingleQuad: return 4;
        case FoliageCardMode::BentCard: return 2 * (effectiveSegments + 1);
        case FoliageCardMode::CrossedCards: return 8;
        case FoliageCardMode::TripleCrossedCards: return 12;
        case FoliageCardMode::FoldedCard: return 3 * (effectiveSegments + 1);
    }
    return 4;
}

DistributionCurve DistributionCurve::Linear(double start, double end) {
    DistributionCurve curve;
    curve.points = {{0.0, start}, {1.0, end}};
    return curve;
}

double DistributionCurve::Evaluate(double t) const {
    if (points.empty()) return 0.0;
    t = std::clamp(t, 0.0, 1.0);
    if (t <= points.front().x) return points.front().y;
    if (t >= points.back().x) return points.back().y;
    for (std::size_t i = 1; i < points.size(); ++i) {
        if (t <= points[i].x) {
            const auto& a = points[i - 1];
            const auto& b = points[i];
            const double span = b.x - a.x;
            if (span <= 0.0) return b.y;
            return a.y + (b.y - a.y) * ((t - a.x) / span);
        }
    }
    return points.back().y;
}

bool DistributionCurve::Validate(std::string* error) const {
    const auto fail = [&](std::string message) {
        if (error) *error = std::move(message);
        return false;
    };
    if (points.size() < 2 || points.size() > MaxProceduralCurvePoints)
        return fail("curve requires 2 to " + std::to_string(MaxProceduralCurvePoints) + " points");
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (!Finite(points[i].x) || !Finite(points[i].y) || points[i].x < 0.0 || points[i].x > 1.0 ||
            points[i].y < 0.0 || points[i].y > 1.0)
            return fail("curve point " + std::to_string(i) + " must be finite within [0, 1]");
        if (i > 0 && !(points[i].x > points[i - 1].x))
            return fail("curve x values must be strictly increasing");
    }
    if (points.front().x != 0.0 || points.back().x != 1.0)
        return fail("curve must start at x=0 and end at x=1");
    if (error) error->clear();
    return true;
}

bool ProceduralTreeDefinition::Validate(std::string* error) const {
    std::string local;
    const bool valid = ValidateDefinition(*this, local);
    if (error) *error = std::move(local);
    return valid;
}

std::string ProceduralTreeDefinition::ToJson() const {
    OrderedJson document{
        {"schema_version", schemaVersion},
        {"generator_version", generatorVersion},
        {"id", id},
        {"name", name},
        {"seed", seed},
        {"variants", variants},
        {"wind_stiffness", windStiffness},
        {"cast_shadows", castShadows},
        {"materials", OrderedJson::array()},
        {"groups", OrderedJson::array()},
        {"lod", OrderedJson{
            {"count", lod.count},
            {"branch_retain", OrderedJson::array({lod.branchRetain[0], lod.branchRetain[1], lod.branchRetain[2]})},
            {"twig_retain", OrderedJson::array({lod.twigRetain[0], lod.twigRetain[1], lod.twigRetain[2]})},
            {"foliage_retain", OrderedJson::array({lod.foliageRetain[0], lod.foliageRetain[1], lod.foliageRetain[2]})},
            {"min_radial", OrderedJson::array({lod.minRadial[0], lod.minRadial[1], lod.minRadial[2]})},
            {"min_longitudinal", OrderedJson::array({lod.minLongitudinal[0], lod.minLongitudinal[1], lod.minLongitudinal[2]})},
        }},
        {"budget", OrderedJson{
            {"max_triangles", budget.maxTriangles},
            {"max_vertices", budget.maxVertices},
            {"max_groups", budget.maxGroups},
            {"max_instances", budget.maxInstances},
            {"max_depth", budget.maxDepth},
        }},
    };
    if (collision) document["collision"] = {{"radius", collision->radius}, {"height", collision->height}};
    if (canopy.Enabled()) {
        document["canopy"] = OrderedJson{
            {"shape", std::string(CanopyEnvelopeShapeName(canopy.shape))},
            {"start_height", canopy.startHeight},
            {"height", canopy.height},
            {"radius", canopy.radius},
            {"lower_clearance", canopy.lowerClearance},
            {"density", canopy.density},
            {"irregularity", canopy.irregularity},
            {"branch_extension", canopy.branchExtension},
            {"outer_variation", canopy.outerVariation},
            {"asymmetry", OrderedJson::array({canopy.asymmetry.x, canopy.asymmetry.y})},
            {"silhouette", CurveJson(canopy.silhouette)},
        };
    }
    for (const auto& material : materials) document["materials"].push_back(MaterialJson(material));
    for (const auto& group : groups) document["groups"].push_back(GroupJson(group));
    return document.dump(2) + '\n';
}

ProceduralTreeDefinitionResult ProceduralTreeDefinition::Parse(std::string_view jsonText) {
    if (jsonText.size() > MaxProceduralFileBytes)
        return {std::nullopt, ".gtree JSON exceeds " + std::to_string(MaxProceduralFileBytes) + " bytes"};
    if (jsonText.find('\0') != std::string_view::npos)
        return {std::nullopt, ".gtree JSON contains a NUL byte"};
    Json document;
    try {
        document = Json::parse(jsonText.begin(), jsonText.end());
    } catch (const Json::exception& exception) {
        return {std::nullopt, std::string("Malformed .gtree JSON: ") + exception.what()};
    }
    ProceduralTreeDefinition definition;
    std::string error;
    if (!CheckObject(document, "",
            {"schema_version", "generator_version", "id", "name", "seed", "variants", "wind_stiffness",
             "cast_shadows", "collision", "canopy", "materials", "groups", "lod", "budget"},
            {"schema_version", "id", "materials", "groups"}, error) ||
        !ReadUint(document["schema_version"], "schema_version", definition.schemaVersion, error)) {
        return {std::nullopt, error};
    }
    if (const auto it = document.find("generator_version"); it != document.end() &&
        !ReadUint(*it, "generator_version", definition.generatorVersion, error)) return {std::nullopt, error};
    if (!ReadString(document["id"], "id", definition.id, error)) return {std::nullopt, error};
    if (const auto it = document.find("name"); it != document.end() &&
        !ReadString(*it, "name", definition.name, error)) return {std::nullopt, error};
    if (const auto it = document.find("seed"); it != document.end() &&
        !ReadU64(*it, "seed", definition.seed, error)) return {std::nullopt, error};
    if (const auto it = document.find("variants"); it != document.end() &&
        !ReadUint(*it, "variants", definition.variants, error)) return {std::nullopt, error};
    if (const auto it = document.find("wind_stiffness"); it != document.end() &&
        !ReadFloat(*it, "wind_stiffness", definition.windStiffness, error)) return {std::nullopt, error};
    if (const auto it = document.find("cast_shadows"); it != document.end() &&
        !ReadBool(*it, "cast_shadows", definition.castShadows, error)) return {std::nullopt, error};
    if (const auto it = document.find("collision"); it != document.end()) {
        if (!CheckObject(*it, "collision", {"radius", "height"}, {"radius", "height"}, error)) return {std::nullopt, error};
        TrunkCapsule capsule;
        if (!ReadNumber((*it)["radius"], "collision.radius", capsule.radius, error) ||
            !ReadNumber((*it)["height"], "collision.height", capsule.height, error)) return {std::nullopt, error};
        definition.collision = capsule;
    }
    if (const auto it = document.find("canopy"); it != document.end()) {
        if (!CheckObject(*it, "canopy",
                {"shape", "start_height", "height", "radius", "lower_clearance", "density", "irregularity",
                 "branch_extension", "outer_variation", "asymmetry", "silhouette"},
                {"shape"}, error)) return {std::nullopt, error};
        auto& canopy = definition.canopy;
        std::string shapeName;
        if (!ReadString((*it)["shape"], "canopy.shape", shapeName, error)) return {std::nullopt, error};
        const auto parsedShape = ParseCanopyEnvelopeShape(shapeName);
        if (!parsedShape) return {std::nullopt, "canopy.shape: unknown canopy shape '" + shapeName + "'"};
        canopy.shape = *parsedShape;
        if (const auto field = it->find("start_height"); field != it->end() &&
            !ReadNumber(*field, "canopy.start_height", canopy.startHeight, error)) return {std::nullopt, error};
        if (const auto field = it->find("height"); field != it->end() &&
            !ReadNumber(*field, "canopy.height", canopy.height, error)) return {std::nullopt, error};
        if (const auto field = it->find("radius"); field != it->end() &&
            !ReadNumber(*field, "canopy.radius", canopy.radius, error)) return {std::nullopt, error};
        if (const auto field = it->find("lower_clearance"); field != it->end() &&
            !ReadNumber(*field, "canopy.lower_clearance", canopy.lowerClearance, error)) return {std::nullopt, error};
        if (const auto field = it->find("density"); field != it->end() &&
            !ReadNumber(*field, "canopy.density", canopy.density, error)) return {std::nullopt, error};
        if (const auto field = it->find("irregularity"); field != it->end() &&
            !ReadNumber(*field, "canopy.irregularity", canopy.irregularity, error)) return {std::nullopt, error};
        if (const auto field = it->find("branch_extension"); field != it->end() &&
            !ReadNumber(*field, "canopy.branch_extension", canopy.branchExtension, error)) return {std::nullopt, error};
        if (const auto field = it->find("outer_variation"); field != it->end() &&
            !ReadNumber(*field, "canopy.outer_variation", canopy.outerVariation, error)) return {std::nullopt, error};
        if (const auto field = it->find("asymmetry"); field != it->end()) {
            if (!field->is_array() || field->size() != 2 || !ReadNumber((*field)[0], "canopy.asymmetry[0]", canopy.asymmetry.x, error) ||
                !ReadNumber((*field)[1], "canopy.asymmetry[1]", canopy.asymmetry.y, error))
                return {std::nullopt, "canopy.asymmetry: expected [x, y]"};
        }
        if (const auto field = it->find("silhouette"); field != it->end() &&
            !ReadCurve(*field, "canopy.silhouette", canopy.silhouette, error)) return {std::nullopt, error};
    }
    const auto& materials = document["materials"];
    if (!materials.is_array() || materials.size() > MaxProceduralMaterials) {
        return {std::nullopt, "materials: expected an array of at most " + std::to_string(MaxProceduralMaterials) + " items"};
    }
    definition.materials.resize(materials.size());
    for (std::size_t i = 0; i < materials.size(); ++i) {
        if (!ParseMaterial(materials[i], "materials[" + std::to_string(i) + "]", definition.materials[i], error))
            return {std::nullopt, error};
    }
    const auto& groups = document["groups"];
    if (!groups.is_array() || groups.size() > MaxProceduralGroups) {
        return {std::nullopt, "groups: expected an array of at most " + std::to_string(MaxProceduralGroups) + " items"};
    }
    definition.groups.resize(groups.size());
    for (std::size_t i = 0; i < groups.size(); ++i) {
        if (!ParseGroup(groups[i], "groups[" + std::to_string(i) + "]", definition.groups[i], error))
            return {std::nullopt, error};
    }
    if (const auto it = document.find("lod"); it != document.end() &&
        !ParseLodPolicy(*it, "lod", definition.lod, error)) return {std::nullopt, error};
    if (const auto it = document.find("budget"); it != document.end() &&
        !ParseBudget(*it, "budget", definition.budget, error)) return {std::nullopt, error};
    if (!ValidateDefinition(definition, error)) return {std::nullopt, error};
    return {std::move(definition), {}};
}

ProceduralTreeDefinitionResult ProceduralTreeDefinition::Load(std::string_view projectPath) {
    auto& vfs = VirtualFileSystem::Get();
    std::string error;
    if (!ResolveDefinitionPath(projectPath, error))
        return {std::nullopt, "Could not resolve .gtree asset '" + std::string(projectPath) + "': " + error};
    const auto canonical = vfs.CanonicalProjectReference(projectPath, &error);
    if (canonical.empty()) return {std::nullopt, "Could not resolve .gtree asset: " + error};
    const auto size = vfs.FileSize(canonical);
    if (!size) return {std::nullopt, "Tree definition not found: " + canonical};
    if (*size == 0) return {std::nullopt, "Tree definition is empty: " + canonical};
    if (*size > MaxProceduralFileBytes)
        return {std::nullopt, "Tree definition exceeds " + std::to_string(MaxProceduralFileBytes) + " bytes: " + canonical};
    const auto bytes = vfs.ReadFile(canonical);
    if (bytes.size() != *size) return {std::nullopt, "Could not read complete .gtree asset: " + canonical};
    auto parsed = Parse(std::string_view(bytes.data(), bytes.size()));
    if (!parsed) return {std::nullopt, "In .gtree asset '" + canonical + "': " + parsed.error};
    return parsed;
}

bool ProceduralTreeDefinition::Save(std::string_view projectPath, std::string* error) const {
    std::string local;
    const auto fail = [&](std::string message) {
        if (error) *error = std::move(message);
        return false;
    };
    if (!ValidateDefinition(*this, local)) return fail(std::move(local));
    if (!ResolveDefinitionPath(projectPath, local))
        return fail("Could not resolve .gtree destination '" + std::string(projectPath) + "': " + local);
    std::string text;
    try {
        text = ToJson();
    } catch (const Json::exception& exception) {
        return fail(std::string("Could not encode .gtree asset: ") + exception.what());
    }
    if (text.size() > MaxProceduralFileBytes) return fail("Tree definition exceeds " + std::to_string(MaxProceduralFileBytes) + " bytes");
    const auto canonical = VirtualFileSystem::Get().CanonicalProjectReference(projectPath, &local);
    if (canonical.empty()) return fail("Could not resolve .gtree destination: " + local);
    if (!VirtualFileSystem::Get().WriteFile(canonical, text.data(), text.size()))
        return fail("Could not write .gtree asset: " + canonical);
    if (error) error->clear();
    return true;
}

std::string_view ProceduralPresetName(ProceduralPreset preset) {
    switch (preset) {
        case ProceduralPreset::Pine: return "pine";
        case ProceduralPreset::Birch: return "birch";
        case ProceduralPreset::Maple: return "maple";
        case ProceduralPreset::Broadleaf: return "broadleaf";
        case ProceduralPreset::Bush: return "bush";
        case ProceduralPreset::Grass: return "grass";
    }
    return "pine";
}

std::optional<ProceduralPreset> ParseProceduralPreset(std::string_view name) {
    if (name == "pine") return ProceduralPreset::Pine;
    if (name == "birch") return ProceduralPreset::Birch;
    if (name == "maple") return ProceduralPreset::Maple;
    if (name == "broadleaf") return ProceduralPreset::Broadleaf;
    if (name == "bush") return ProceduralPreset::Bush;
    if (name == "grass") return ProceduralPreset::Grass;
    return std::nullopt;
}

bool ResolveProceduralFoliageMaterials(const ProceduralTreeDefinition& definition,
                                       const std::vector<ProceduralMaterial>& sourceMaterials,
                                       std::vector<ProceduralMaterial>& resolvedMaterials,
                                       std::string* error) {
    resolvedMaterials = sourceMaterials;
    std::map<std::string, FoliageAtlas> atlases;
    for (const auto& group : definition.groups) {
        if (group.foliageAtlas.empty()) continue;
        if (group.kind == ProceduralGroupKind::GroundClump && !group.texturedCards) continue;
        std::string resolveError;
        const auto canonical = VirtualFileSystem::Get().CanonicalProjectReference(group.foliageAtlas, &resolveError);
        const std::string key = canonical.empty() ? group.foliageAtlas : canonical;
        auto found = atlases.find(key);
        if (found == atlases.end()) {
            auto loaded = LoadFoliageAtlas(group.foliageAtlas);
            if (!loaded) {
                if (error) *error = "foliage atlas '" + group.foliageAtlas + "': " + loaded.error;
                return false;
            }
            found = atlases.emplace(key, std::move(*loaded.atlas)).first;
        }
        const FoliageAtlas& atlas = found->second;
        bool materialFound = false;
        for (auto& material : resolvedMaterials) {
            if (material.id != group.material) continue;
            materialFound = true;
            material.baseColorTexture = atlas.texture;
            material.alphaMasked = true;
            material.alphaCutoff = atlas.alphaCutoff;
            material.doubleSided = atlas.doubleSided;
            break;
        }
        if (!materialFound) {
            if (error) *error = "unknown material '" + group.material + "' referenced by foliage atlas group '" + group.id + "'";
            return false;
        }
    }
    if (error) error->clear();
    return true;
}

} // namespace Crescendo::Grove

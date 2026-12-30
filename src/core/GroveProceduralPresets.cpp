#include <crescendo/GroveProcedural.hpp>

#include <crescendo/VirtualFileSystem.hpp>
#include "deps/stb/stb_image_write.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Crescendo::Grove {
namespace {

std::string TexturePath(std::string_view directory, std::string_view preset, std::string_view kind) {
    if (directory.empty()) return {};
    std::string path(directory);
    if (!path.empty() && path.back() == '/') path.pop_back();
    path += "/";
    path += preset;
    path += "_";
    path += kind;
    path += ".png";
    return path;
}

std::string AtlasPath(std::string_view directory, std::string_view preset) {
    if (directory.empty()) return {};
    std::string path(directory);
    if (!path.empty() && path.back() == '/') path.pop_back();
    path += "/";
    path += preset;
    path += ".groveatlas.json";
    return path;
}

FoliageAtlasRegion AtlasRegion(std::string id, double u0, double v0, double u1, double v1,
                               double width, double height, double weight) {
    FoliageAtlasRegion region;
    region.id = std::move(id);
    region.u0 = u0;
    region.v0 = v0;
    region.u1 = u1;
    region.v1 = v1;
    region.pivotU = 0.5;
    region.pivotV = 1.0;
    region.width = width;
    region.height = height;
    region.weight = weight;
    region.allowRotation = true;
    region.allowMirror = true;
    region.enabled = true;
    return region;
}

std::optional<FoliageAtlas> MakePresetFoliageAtlas(ProceduralPreset preset, std::string_view texturePath) {
    if (texturePath.empty()) return std::nullopt;
    const auto name = ProceduralPresetName(preset);
    if (preset == ProceduralPreset::Broadleaf) return std::nullopt;
    FoliageAtlas atlas;
    atlas.id = "preset_" + std::string(name) + "_foliage";
    atlas.name = std::string(name) + " foliage cards";
    atlas.texture = std::string(texturePath);
    atlas.alphaCutoff = 0.45f;
    atlas.doubleSided = true;
    atlas.paddingPixels = 4;
    atlas.uvInset = 0.012;
    double width = 1.0;
    double height = 1.0;
    std::array<double, 4> weights{{1.0, 1.0, 1.0, 1.0}};
    switch (preset) {
        case ProceduralPreset::Pine:
            width = 1.35; height = 1.50; weights = {{1.0, 1.25, 0.7, 0.9}};
            break;
        case ProceduralPreset::Birch:
            width = 1.00; height = 1.00; weights = {{1.0, 0.8, 1.2, 0.9}};
            break;
        case ProceduralPreset::Maple:
            width = 1.50; height = 1.35; weights = {{1.1, 0.9, 0.8, 1.2}};
            break;
        case ProceduralPreset::Bush:
            width = 1.10; height = 0.95; weights = {{1.2, 0.8, 1.0, 0.7}};
            break;
        case ProceduralPreset::Grass:
            width = 0.42; height = 0.78; weights = {{1.3, 0.7, 1.0, 0.9}};
            break;
        case ProceduralPreset::Broadleaf:
            return std::nullopt;
    }
    const std::string prefix = std::string(name) + "_";
    atlas.regions.push_back(AtlasRegion(prefix + "a", 0.0, 0.0, 0.5, 0.5, width, height, weights[0]));
    atlas.regions.push_back(AtlasRegion(prefix + "b", 0.5, 0.0, 1.0, 0.5, width, height, weights[1]));
    atlas.regions.push_back(AtlasRegion(prefix + "c", 0.0, 0.5, 0.5, 1.0, width, height, weights[2]));
    atlas.regions.push_back(AtlasRegion(prefix + "d", 0.5, 0.5, 1.0, 1.0, width, height, weights[3]));
    return atlas;
}

ProceduralGroup Group(ProceduralGroupKind kind, std::string id, std::string parent) {
    ProceduralGroup group;
    group.id = std::move(id);
    group.kind = kind;
    group.parent = std::move(parent);
    group.material = kind == ProceduralGroupKind::Foliage ? "foliage" : "bark";
    return group;
}

ProceduralMaterial Bark(std::string_view directory, std::string_view preset, glm::vec4 color) {
    ProceduralMaterial material;
    material.id = "bark";
    material.baseColor = color;
    material.baseColorTexture = TexturePath(directory, preset, "bark");
    material.roughness = 0.9f;
    material.metallic = 0.0f;
    material.doubleSided = false;
    material.alphaMasked = false;
    return material;
}

ProceduralMaterial Foliage(std::string_view directory, std::string_view preset, glm::vec4 color) {
    ProceduralMaterial material;
    material.id = "foliage";
    material.baseColor = color;
    material.baseColorTexture = TexturePath(directory, preset, "foliage");
    material.roughness = 0.85f;
    material.metallic = 0.0f;
    material.doubleSided = true;
    material.alphaMasked = true;
    material.alphaCutoff = 0.45f;
    return material;
}

ProceduralGroup MakeTrunk(double height, double radius, double tipRadius, double curvature, double noise) {
    auto trunk = Group(ProceduralGroupKind::Trunk, "trunk", "tree");
    trunk.length = {height, height};
    trunk.baseRadius = radius;
    trunk.tipRadius = tipRadius;
    trunk.taper = 0.85;
    trunk.radialResolution = 8;
    trunk.longitudinalResolution = 6;
    trunk.curvature = curvature;
    trunk.directionalNoise = noise;
    trunk.gravity = 0.0;
    trunk.count = {1.0, 1.0};
    trunk.scaleVariation = {0.98, 1.02};
    trunk.windStart = 0.02;
    trunk.windEnd = 0.22;
    return trunk;
}

ProceduralGroup MakeBranches(std::string id, std::string parent, double countMin, double countMax,
                             double attachStart, double attachEnd, double lengthMin, double lengthMax,
                             double baseRadius, double tipRadius, double angleMin, double angleMax,
                             double curvature, double gravity, double windStart, double windEnd,
                             ProceduralGroupKind kind = ProceduralGroupKind::Branch) {
    auto branches = Group(kind, std::move(id), std::move(parent));
    branches.length = {lengthMin, lengthMax};
    branches.baseRadius = baseRadius;
    branches.tipRadius = tipRadius;
    branches.taper = 0.8;
    branches.radialResolution = kind == ProceduralGroupKind::Twig ? 4 : 5;
    branches.longitudinalResolution = kind == ProceduralGroupKind::Twig ? 2 : 3;
    branches.curvature = curvature;
    branches.directionalNoise = 0.12;
    branches.gravity = gravity;
    branches.count = {countMin, countMax};
    branches.attachStart = attachStart;
    branches.attachEnd = attachEnd;
    branches.growthCurve = DistributionCurve::Linear(1.0, 0.9);
    branches.branchAngle = {angleMin, angleMax};
    branches.azimuth = {0.0, 360.0};
    branches.scaleVariation = {0.78, 1.22};
    branches.orientationVariation = 18.0;
    branches.windStart = windStart;
    branches.windEnd = windEnd;
    branches.material = "bark";
    return branches;
}

ProceduralGroup MakeFoliage(std::string id, std::string parent, double countMin, double countMax,
                            double attachStart, double attachEnd, double cardWidth, double cardHeight,
                            double density = 1.0) {
    auto foliage = Group(ProceduralGroupKind::Foliage, std::move(id), std::move(parent));
    foliage.count = {countMin, countMax};
    foliage.attachStart = attachStart;
    foliage.attachEnd = attachEnd;
    foliage.growthCurve = DistributionCurve::Linear(1.0, 0.8);
    foliage.azimuth = {0.0, 360.0};
    foliage.scaleVariation = {0.75, 1.25};
    foliage.orientationVariation = 35.0;
    foliage.foliageDensity = density;
    foliage.cardWidth = cardWidth;
    foliage.cardHeight = cardHeight;
    foliage.windStart = 0.62;
    foliage.windEnd = 1.0;
    foliage.material = "foliage";
    foliage.preserveAspect = true;
    foliage.randomRotation = true;
    foliage.horizontalMirror = true;
    foliage.surfaceAlignment = 0.85;
    foliage.cardOrientation = 0.0;
    foliage.attachmentPivotU = 0.5;
    foliage.attachmentPivotV = 1.0;
    foliage.overrideAtlasPivot = false;
    foliage.arrangement = FoliageArrangement::Random;
    foliage.tipClustering = 0.15;
    foliage.radialSpread = 0.15;
    foliage.spacingJitter = 0.20;
    foliage.upwardBias = 0.25;
    foliage.gravity = 0.10;
    return foliage;
}

ProceduralGroup MakeRoots(double lengthMin = 0.9, double lengthMax = 1.8,
                          double baseRadius = 0.11, double tipRadius = 0.02,
                          double countMin = 3.0, double countMax = 5.0,
                          uint32_t radialResolution = 5, uint32_t longitudinalResolution = 2) {
    auto roots = Group(ProceduralGroupKind::Root, "roots", "tree");
    roots.length = {lengthMin, lengthMax};
    roots.baseRadius = baseRadius;
    roots.tipRadius = tipRadius;
    roots.taper = 0.7;
    roots.radialResolution = radialResolution;
    roots.longitudinalResolution = longitudinalResolution;
    roots.curvature = 0.25;
    roots.directionalNoise = 0.25;
    roots.gravity = 0.35;
    roots.count = {countMin, countMax};
    roots.attachStart = 0.0;
    roots.attachEnd = 1.0;
    roots.azimuth = {0.0, 360.0};
    roots.scaleVariation = {0.75, 1.25};
    roots.windStart = 0.02;
    roots.windEnd = 0.18;
    roots.material = "bark";
    return roots;
}

void SetCommonLodAndBudget(ProceduralTreeDefinition& definition, uint32_t variants, uint32_t triangles) {
    definition.variants = variants;
    definition.lod.count = 3;
    definition.lod.branchRetain = {{1.0, 0.65, 0.35}};
    definition.lod.twigRetain = {{1.0, 0.55, 0.25}};
    definition.lod.foliageRetain = {{1.0, 0.6, 0.3}};
    definition.lod.minRadial = {{4, 3, 3}};
    definition.lod.minLongitudinal = {{2, 1, 1}};
    definition.budget.maxTriangles = triangles;
    definition.budget.maxVertices = triangles * 2;
    definition.budget.maxGroups = 48;
    definition.budget.maxInstances = 4096;
    definition.budget.maxDepth = 8;
}

} // namespace

ProceduralTreeDefinition MakeProceduralPreset(ProceduralPreset preset, std::string_view textureDirectory) {
    const std::string_view name = ProceduralPresetName(preset);
    ProceduralTreeDefinition definition;
    definition.id = "procedural_" + std::string(name);
    definition.name = std::string(name);
    definition.seed = 0x9e3779b97f4a7c15ULL ^ static_cast<uint64_t>(static_cast<uint32_t>(preset) + 1) * 0xbf58476d1ce4e5b9ULL;
    definition.groups.push_back(Group(ProceduralGroupKind::Tree, "tree", ""));
    definition.windStiffness = 1.0f;
    definition.castShadows = true;
    const std::string atlasPath = preset == ProceduralPreset::Broadleaf
        ? std::string{} : AtlasPath(textureDirectory, name);

    switch (preset) {
        case ProceduralPreset::Pine: {
            definition.materials = {Bark(textureDirectory, name, {0.48f, 0.35f, 0.24f, 1.0f}),
                                    Foliage(textureDirectory, name, {0.22f, 0.44f, 0.22f, 1.0f})};
            definition.windStiffness = 1.25f;
            definition.collision = TrunkCapsule{0.28, 12.0};
            SetCommonLodAndBudget(definition, 3, 2000);
            definition.groups.push_back(MakeTrunk(11.5, 0.26, 0.045, 0.12, 0.18));
            definition.groups.push_back(MakeRoots(0.7, 1.3, 0.08, 0.02, 3, 4, 5, 2));
            definition.groups.push_back(MakeBranches("branches", "trunk", 6, 7, 0.18, 0.56, 2.8, 3.6,
                                                     0.052, 0.013, 74, 98, 0.12, 0.24, 0.30, 0.62));
            definition.groups.push_back(MakeBranches("branches_upper", "trunk", 6, 7, 0.56, 0.94, 1.5, 2.5,
                                                     0.040, 0.009, 56, 84, 0.12, 0.20, 0.30, 0.62));
            definition.groups.push_back(MakeBranches("twigs", "branches", 2, 3, 0.35, 1.0, 0.65, 1.10,
                                                     0.016, 0.004, 38, 68, 0.1, 0.12, 0.52, 0.80,
                                                     ProceduralGroupKind::Twig));
            definition.groups.push_back(MakeBranches("twigs_upper", "branches_upper", 2, 3, 0.35, 1.0, 0.50, 0.90,
                                                     0.013, 0.003, 36, 64, 0.1, 0.10, 0.52, 0.80,
                                                     ProceduralGroupKind::Twig));
            auto needles = MakeFoliage("needles", "twigs", 2, 3, 0.25, 1.0, 1.15, 1.35, 1.0);
            needles.foliageAtlas = atlasPath;
            needles.cardMode = FoliageCardMode::CrossedCards;
            needles.bendAmount = 0.18;
            needles.foldAngle = 35.0;
            needles.surfaceAlignment = 0.78;
            needles.arrangement = FoliageArrangement::Spiral;
            needles.tipClustering = 0.55;
            needles.radialSpread = 0.18;
            needles.spacingJitter = 0.30;
            needles.upwardBias = 0.28;
            needles.gravity = 0.16;
            definition.groups.push_back(needles);
            auto upperNeedles = MakeFoliage("needles_upper", "twigs_upper", 2, 3, 0.25, 1.0, 1.00, 1.25, 1.0);
            upperNeedles.foliageAtlas = atlasPath;
            upperNeedles.cardMode = FoliageCardMode::CrossedCards;
            upperNeedles.bendAmount = 0.18;
            upperNeedles.surfaceAlignment = 0.78;
            upperNeedles.arrangement = FoliageArrangement::Spiral;
            upperNeedles.tipClustering = 0.55;
            upperNeedles.radialSpread = 0.16;
            upperNeedles.spacingJitter = 0.30;
            upperNeedles.upwardBias = 0.28;
            upperNeedles.gravity = 0.14;
            definition.groups.push_back(upperNeedles);
            auto crown = MakeFoliage("crown", "trunk", 3, 4, 0.84, 1.0, 1.20, 1.15, 1.0);
            crown.foliageAtlas = atlasPath;
            crown.cardMode = FoliageCardMode::BentCard;
            crown.cardSegments = 2;
            crown.bendAmount = 0.24;
            crown.arrangement = FoliageArrangement::Random;
            crown.tipClustering = 0.35;
            crown.radialSpread = 0.16;
            crown.upwardBias = 0.34;
            crown.gravity = 0.12;
            definition.groups.push_back(crown);
            break;
        }
        case ProceduralPreset::Birch: {
            definition.materials = {Bark(textureDirectory, name, {0.86f, 0.84f, 0.78f, 1.0f}),
                                    Foliage(textureDirectory, name, {0.38f, 0.57f, 0.22f, 1.0f})};
            definition.windStiffness = 0.85f;
            definition.collision = TrunkCapsule{0.16, 9.5};
            SetCommonLodAndBudget(definition, 3, 1500);
            definition.groups.push_back(MakeTrunk(9.5, 0.16, 0.035, 0.16, 0.20));
            definition.groups.push_back(MakeRoots(0.55, 1.1, 0.06, 0.015, 3, 4, 4, 2));
            definition.groups.push_back(MakeBranches("branches", "trunk", 8, 10, 0.28, 0.92, 1.5, 2.7,
                                                     0.032, 0.008, 30, 58, 0.16, 0.18, 0.30, 0.60));
            definition.groups.push_back(MakeBranches("twigs", "branches", 2, 3, 0.3, 1.0, 0.5, 0.95,
                                                     0.011, 0.003, 32, 58, 0.10, 0.10, 0.52, 0.80,
                                                     ProceduralGroupKind::Twig));
            auto leaves = MakeFoliage("leaves", "twigs", 3, 4, 0.30, 1.0, 0.90, 0.90, 1.0);
            leaves.foliageAtlas = atlasPath;
            leaves.cardMode = FoliageCardMode::BentCard;
            leaves.cardSegments = 2;
            leaves.bendAmount = 0.22;
            leaves.arrangement = FoliageArrangement::Alternating;
            leaves.tipClustering = 0.30;
            leaves.spacingJitter = 0.45;
            leaves.radialSpread = 0.15;
            leaves.upwardBias = 0.28;
            leaves.gravity = 0.18;
            definition.groups.push_back(leaves);
            auto crown = MakeFoliage("crown", "trunk", 4, 5, 0.58, 1.0, 0.95, 0.95, 1.0);
            crown.foliageAtlas = atlasPath;
            crown.cardMode = FoliageCardMode::BentCard;
            crown.cardSegments = 2;
            crown.bendAmount = 0.25;
            crown.arrangement = FoliageArrangement::Random;
            crown.spacingJitter = 0.35;
            crown.tipClustering = 0.45;
            crown.radialSpread = 0.18;
            crown.upwardBias = 0.30;
            crown.gravity = 0.16;
            definition.groups.push_back(crown);
            break;
        }
        case ProceduralPreset::Maple: {
            definition.materials = {Bark(textureDirectory, name, {0.42f, 0.34f, 0.25f, 1.0f}),
                                    Foliage(textureDirectory, name, {0.38f, 0.51f, 0.20f, 1.0f})};
            definition.windStiffness = 0.90f;
            definition.collision = TrunkCapsule{0.25, 8.5};
            SetCommonLodAndBudget(definition, 3, 2000);
            definition.groups.push_back(MakeTrunk(8.5, 0.24, 0.055, 0.20, 0.20));
            definition.groups.push_back(MakeRoots(0.7, 1.4, 0.08, 0.02, 3, 4, 5, 2));
            definition.groups.push_back(MakeBranches("branches", "trunk", 10, 12, 0.24, 0.90, 2.2, 3.9,
                                                     0.048, 0.012, 45, 76, 0.22, 0.22, 0.30, 0.60));
            definition.groups.push_back(MakeBranches("twigs", "branches", 2, 3, 0.25, 1.0, 0.7, 1.2,
                                                     0.015, 0.004, 35, 62, 0.12, 0.14, 0.52, 0.82,
                                                     ProceduralGroupKind::Twig));
            auto leaves = MakeFoliage("leaves", "twigs", 3, 4, 0.20, 1.0, 1.35, 1.20, 1.0);
            leaves.foliageAtlas = atlasPath;
            leaves.cardMode = FoliageCardMode::CrossedCards;
            leaves.arrangement = FoliageArrangement::Spiral;
            leaves.tipClustering = 0.35;
            leaves.radialSpread = 0.22;
            leaves.spacingJitter = 0.25;
            leaves.upwardBias = 0.26;
            leaves.gravity = 0.16;
            definition.groups.push_back(leaves);
            auto crown = MakeFoliage("crown", "trunk", 5, 7, 0.55, 1.0, 1.50, 1.35, 1.0);
            crown.foliageAtlas = atlasPath;
            crown.cardMode = FoliageCardMode::CrossedCards;
            crown.arrangement = FoliageArrangement::Random;
            crown.tipClustering = 0.35;
            crown.radialSpread = 0.25;
            crown.spacingJitter = 0.30;
            crown.upwardBias = 0.30;
            crown.gravity = 0.14;
            definition.groups.push_back(crown);
            break;
        }
        case ProceduralPreset::Broadleaf: {
            definition.materials = {Bark(textureDirectory, name, {0.39f, 0.31f, 0.23f, 1.0f}),
                                    Foliage(textureDirectory, name, {0.26f, 0.43f, 0.17f, 1.0f})};
            definition.windStiffness = 1.0f;
            definition.collision = TrunkCapsule{0.45, 14.0};
            SetCommonLodAndBudget(definition, 3, 14000);
            definition.groups.push_back(MakeTrunk(14.0, 0.45, 0.11, 0.26, 0.22));
            definition.groups.push_back(MakeRoots());
            definition.groups.push_back(MakeBranches("branches", "trunk", 14, 18, 0.22, 0.92, 3.0, 5.2,
                                                     0.085, 0.020, 38, 72, 0.24, 0.26, 0.30, 0.60));
            definition.groups.push_back(MakeBranches("twigs", "branches", 2, 3, 0.25, 1.0, 1.2, 2.2,
                                                     0.024, 0.007, 35, 68, 0.14, 0.16, 0.54, 0.84,
                                                     ProceduralGroupKind::Twig));
            definition.groups.push_back(MakeFoliage("leaves", "twigs", 3, 5, 0.2, 1.0, 2.2, 1.8, 1.0));
            definition.groups.push_back(MakeFoliage("crown", "trunk", 5, 7, 0.58, 1.0, 2.4, 2.0, 1.0));
            break;
        }
        case ProceduralPreset::Bush: {
            definition.materials = {Bark(textureDirectory, name, {0.36f, 0.29f, 0.21f, 1.0f}),
                                    Foliage(textureDirectory, name, {0.30f, 0.48f, 0.20f, 1.0f})};
            definition.windStiffness = 0.75f;
            definition.castShadows = false;
            SetCommonLodAndBudget(definition, 2, 400);
            auto trunk = MakeTrunk(0.78, 0.045, 0.015, 0.10, 0.08);
            trunk.radialResolution = 5;
            trunk.longitudinalResolution = 2;
            definition.groups.push_back(trunk);
            definition.groups.push_back(MakeRoots(0.18, 0.38, 0.022, 0.006, 2, 3, 4, 2));
            definition.groups.push_back(MakeBranches("branches", "trunk", 4, 5, 0.08, 0.72, 0.45, 0.85,
                                                     0.022, 0.006, 38, 68, 0.16, 0.12, 0.32, 0.62));
            auto leaves = MakeFoliage("leaves", "branches", 3, 4, 0.15, 1.0, 0.75, 0.65, 1.0);
            leaves.foliageAtlas = atlasPath;
            leaves.cardMode = FoliageCardMode::CrossedCards;
            leaves.arrangement = FoliageArrangement::Spiral;
            leaves.tipClustering = 0.35;
            leaves.radialSpread = 0.20;
            leaves.spacingJitter = 0.30;
            leaves.upwardBias = 0.35;
            leaves.gravity = 0.18;
            definition.groups.push_back(leaves);
            auto crown = MakeFoliage("crown", "trunk", 4, 5, 0.35, 0.85, 0.85, 0.75, 1.0);
            crown.foliageAtlas = atlasPath;
            crown.cardMode = FoliageCardMode::BentCard;
            crown.cardSegments = 2;
            crown.bendAmount = 0.30;
            crown.arrangement = FoliageArrangement::Random;
            crown.tipClustering = 0.35;
            crown.radialSpread = 0.20;
            crown.spacingJitter = 0.25;
            crown.upwardBias = 0.35;
            crown.gravity = 0.16;
            definition.groups.push_back(crown);
            break;
        }
        case ProceduralPreset::Grass: {
            definition.materials = {Bark(textureDirectory, name, {0.36f, 0.31f, 0.20f, 1.0f}),
                                    Foliage(textureDirectory, name, {0.38f, 0.55f, 0.20f, 1.0f})};
            definition.windStiffness = 0.65f;
            definition.castShadows = false;
            SetCommonLodAndBudget(definition, 2, 32);
            auto trunk = MakeTrunk(0.45, 0.014, 0.005, 0.08, 0.05);
            trunk.radialResolution = 3;
            trunk.longitudinalResolution = 1;
            definition.groups.push_back(trunk);
            auto blades = MakeFoliage("blades", "trunk", 3, 4, 0.1, 1.0, 0.22, 0.78, 1.0);
            blades.foliageAtlas = atlasPath;
            blades.cardMode = FoliageCardMode::FoldedCard;
            blades.cardSegments = 1;
            blades.bendAmount = 0.35;
            blades.foldAngle = 38.0;
            blades.preserveAspect = false;
            blades.surfaceAlignment = 0.5;
            blades.arrangement = FoliageArrangement::TipClusters;
            blades.tipClustering = 0.6;
            blades.radialSpread = 0.8;
            blades.spacingJitter = 0.4;
            blades.upwardBias = 0.65;
            blades.gravity = 0.12;
            definition.groups.push_back(blades);
            break;
        }
    }
    definition.groups.front().material = "bark";
    return definition;
}

namespace {

struct RGBA {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 0.0f;
};

uint32_t Hash2D(int x, int y, uint32_t seed) {
    uint32_t value = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + seed;
    value = (value ^ (value >> 13u)) * 1274126177u;
    return value ^ (value >> 16u);
}

void Plot(std::vector<uint8_t>& pixels, int width, int height, int x, int y, glm::vec4 color, float alpha) {
    if (x < 0 || y < 0 || x >= width || y >= height || alpha <= 0.01f) return;
    const std::size_t index = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4u;
    const float sourceAlpha = std::clamp(alpha, 0.0f, 1.0f);
    const float destinationAlpha = pixels[index + 3] / 255.0f;
    const float outAlpha = sourceAlpha + destinationAlpha * (1.0f - sourceAlpha);
    if (outAlpha <= 0.0001f) return;
    const float blend = sourceAlpha / outAlpha;
    const auto channel = [&](float source, uint8_t destination) {
        const float value = source * blend + (destination / 255.0f) * (1.0f - blend);
        return static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    pixels[index + 0] = channel(color.r, pixels[index + 0]);
    pixels[index + 1] = channel(color.g, pixels[index + 1]);
    pixels[index + 2] = channel(color.b, pixels[index + 2]);
    pixels[index + 3] = static_cast<uint8_t>(std::clamp(outAlpha, 0.0f, 1.0f) * 255.0f + 0.5f);
}

void DrawLine(std::vector<uint8_t>& pixels, int width, int height, float x0, float y0, float x1, float y1,
              float thickness, glm::vec4 color, float alpha) {
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const int steps = std::max(1, static_cast<int>(std::ceil(std::sqrt(dx * dx + dy * dy) * 1.5f)));
    const float radius = std::max(0.5f, thickness * 0.5f);
    for (int step = 0; step <= steps; ++step) {
        const float t = static_cast<float>(step) / static_cast<float>(steps);
        const float cx = x0 + dx * t;
        const float cy = y0 + dy * t;
        const int minX = static_cast<int>(std::floor(cx - radius));
        const int maxX = static_cast<int>(std::ceil(cx + radius));
        const int minY = static_cast<int>(std::floor(cy - radius));
        const int maxY = static_cast<int>(std::ceil(cy + radius));
        for (int y = minY; y <= maxY; ++y) {
            for (int x = minX; x <= maxX; ++x) {
                const float ddx = static_cast<float>(x) + 0.5f - cx;
                const float ddy = static_cast<float>(y) + 0.5f - cy;
                const float distance = std::sqrt(ddx * ddx + ddy * ddy);
                if (distance <= radius) Plot(pixels, width, height, x, y, color, alpha * std::clamp(radius - distance + 0.5f, 0.0f, 1.0f));
            }
        }
    }
}

void DrawEllipse(std::vector<uint8_t>& pixels, int width, int height, float cx, float cy, float rx, float ry,
                 float angle, glm::vec4 color, float alpha) {
    const float cosAngle = std::cos(angle);
    const float sinAngle = std::sin(angle);
    const int minX = static_cast<int>(std::floor(cx - std::max(rx, ry)));
    const int maxX = static_cast<int>(std::ceil(cx + std::max(rx, ry)));
    const int minY = static_cast<int>(std::floor(cy - std::max(rx, ry)));
    const int maxY = static_cast<int>(std::ceil(cy + std::max(rx, ry)));
    for (int y = minY; y <= maxY; ++y) {
        for (int x = minX; x <= maxX; ++x) {
            const float dx = static_cast<float>(x) + 0.5f - cx;
            const float dy = static_cast<float>(y) + 0.5f - cy;
            const float localX = dx * cosAngle + dy * sinAngle;
            const float localY = -dx * sinAngle + dy * cosAngle;
            const float normalized = (localX * localX) / (rx * rx) + (localY * localY) / (ry * ry);
            if (normalized <= 1.0f) {
                const float edge = std::clamp((1.0f - normalized) * 3.0f + 0.35f, 0.0f, 1.0f);
                Plot(pixels, width, height, x, y, color, alpha * edge);
            }
        }
    }
}

glm::vec4 Shade(glm::vec4 color, float factor) {
    return {std::clamp(color.r * factor, 0.0f, 1.0f), std::clamp(color.g * factor, 0.0f, 1.0f),
            std::clamp(color.b * factor, 0.0f, 1.0f), 1.0f};
}

std::vector<uint8_t> MakeBarkTexture(glm::vec4 baseColor, uint32_t seed) {
    constexpr int width = 64;
    constexpr int height = 64;
    std::vector<uint8_t> pixels(static_cast<std::size_t>(width * height * 4), 0);
    const glm::vec4 dark = Shade(baseColor, 0.66f);
    const glm::vec4 light = Shade(baseColor, 1.18f);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const float vertical = static_cast<float>(Hash2D(x / 2, y / 7, seed) & 255u) / 255.0f;
            const float grain = static_cast<float>(Hash2D(x, y / 3, seed + 17u) & 255u) / 255.0f;
            const float noise = std::clamp((vertical * 0.62f + grain * 0.38f - 0.5f) * 1.2f + 0.5f, 0.0f, 1.0f);
            const glm::vec4 color = noise < 0.5f ? glm::mix(dark, baseColor, noise * 2.0f)
                                                 : glm::mix(baseColor, light, (noise - 0.5f) * 2.0f);
            const std::size_t index = (static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)) * 4u;
            pixels[index + 0] = static_cast<uint8_t>(std::clamp(color.r, 0.0f, 1.0f) * 255.0f + 0.5f);
            pixels[index + 1] = static_cast<uint8_t>(std::clamp(color.g, 0.0f, 1.0f) * 255.0f + 0.5f);
            pixels[index + 2] = static_cast<uint8_t>(std::clamp(color.b, 0.0f, 1.0f) * 255.0f + 0.5f);
            pixels[index + 3] = 255;
        }
    }
    return pixels;
}

std::vector<uint8_t> MakeFoliageTexture(ProceduralPreset preset, glm::vec4 baseColor, uint32_t seed) {
    constexpr int width = 128;
    constexpr int height = 128;
    std::vector<uint8_t> pixels(static_cast<std::size_t>(width * height * 4), 0);
    const bool needles = preset == ProceduralPreset::Pine;
    const bool grass = preset == ProceduralPreset::Grass;
    const float centerX = width * 0.5f;

    if (grass) {
        for (int blade = 0; blade < 26; ++blade) {
            const float t = static_cast<float>(blade) / 25.0f;
            const float angle = -1.15f + t * 2.3f + (static_cast<float>(Hash2D(blade, 3, seed) & 255u) / 255.0f - 0.5f) * 0.32f;
            const float length = 44.0f + static_cast<float>(Hash2D(blade, 9, seed) & 63u) * 0.55f;
            const float x0 = centerX + (t - 0.5f) * 20.0f;
            const float y0 = height - 3.0f;
            const float x1 = x0 + std::sin(angle) * length * 0.55f + (t - 0.5f) * 18.0f;
            const float y1 = y0 - length;
            const glm::vec4 color = Shade(baseColor, 0.78f + (blade % 5) * 0.085f);
            DrawLine(pixels, width, height, x0, y0, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, 4.2f, Shade(color, 0.82f), 1.0f);
            DrawLine(pixels, width, height, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, x1, y1, 2.0f, color, 1.0f);
        }
    } else if (needles) {
        for (int branch = 0; branch < 7; ++branch) {
            const float t = static_cast<float>(branch) / 6.0f;
            const float rootX = centerX + (t - 0.5f) * 16.0f;
            const float rootY = height - 4.0f;
            const float tipX = centerX + (t - 0.5f) * 108.0f;
            const float tipY = 10.0f + static_cast<float>(Hash2D(branch, 11, seed) & 31u);
            DrawLine(pixels, width, height, rootX, rootY, tipX, tipY, 2.6f, Shade(baseColor, 0.58f), 1.0f);
            for (int needle = 0; needle < 44; ++needle) {
                const float u = 0.12f + (static_cast<float>(needle) / 43.0f) * 0.86f;
                const float bx = rootX + (tipX - rootX) * u;
                const float by = rootY + (tipY - rootY) * u;
                const float side = (needle & 1) ? 1.0f : -1.0f;
                const float angle = std::atan2(tipY - rootY, tipX - rootX) + side * (0.68f + static_cast<float>(Hash2D(needle, branch, seed) & 31u) / 100.0f);
                const float length = 12.0f + static_cast<float>(Hash2D(needle, branch + 7, seed) & 15u) * 0.65f;
                const glm::vec4 color = Shade(baseColor, 0.78f + static_cast<float>((needle + branch) % 5) * 0.08f);
                DrawLine(pixels, width, height, bx, by, bx + std::cos(angle) * length, by + std::sin(angle) * length,
                         1.8f, color, 1.0f);
            }
        }
    } else {
        for (int branch = 0; branch < 3; ++branch) {
            const float lean = (static_cast<float>(branch) - 1.0f) * 0.42f;
            const float bx = centerX + lean * 28.0f;
            DrawLine(pixels, width, height, centerX, height - 4.0f, bx, 18.0f + branch * 13.0f, 2.4f,
                     Shade(baseColor, 0.55f), 1.0f);
        }
        const int leaves = preset == ProceduralPreset::Bush ? 58 : 44;
        for (int leaf = 0; leaf < leaves; ++leaf) {
            const float t = static_cast<float>(leaf) / static_cast<float>(leaves - 1);
            const float goldenAngle = static_cast<float>(leaf) * 2.39996323f;
            const float clusterRadius = 12.0f + std::sqrt(t) * 47.0f;
            const float x = centerX + std::cos(goldenAngle) * clusterRadius * 0.78f;
            const float y = 37.0f + std::sin(goldenAngle) * clusterRadius * 0.70f
                            + (static_cast<float>(Hash2D(leaf, 5, seed) & 15u) - 7.5f) * 0.7f;
            const float rx = 6.0f + static_cast<float>(Hash2D(leaf, 13, seed) & 7u) * 0.55f;
            const float ry = rx * (0.42f + static_cast<float>(Hash2D(leaf, 23, seed) & 7u) * 0.035f);
            const float angle = goldenAngle + (static_cast<float>(Hash2D(leaf, 31, seed) & 255u) / 255.0f - 0.5f) * 1.5f;
            const glm::vec4 color = Shade(baseColor, 0.72f + (leaf % 7) * 0.075f);
            DrawEllipse(pixels, width, height, x, y, rx, ry, angle, color, 1.0f);
            DrawLine(pixels, width, height, x - std::cos(angle) * rx * 0.8f, y - std::sin(angle) * rx * 0.8f,
                     x + std::cos(angle) * rx * 0.8f, y + std::sin(angle) * rx * 0.8f, 1.0f, Shade(color, 0.72f), 0.8f);
        }
    }
    return pixels;
}

std::vector<uint8_t> MakeFoliageAtlasTexture(ProceduralPreset preset, glm::vec4 baseColor, uint32_t seed) {
    constexpr int cellSize = 128;
    constexpr int width = 256;
    constexpr int height = 256;
    std::vector<uint8_t> pixels(static_cast<std::size_t>(width * height * 4), 0);
    for (int quadrant = 0; quadrant < 4; ++quadrant) {
        const std::vector<uint8_t> cell = MakeFoliageTexture(
            preset, baseColor, seed + static_cast<uint32_t>(quadrant) * 7919u + 17u);
        const int offsetX = (quadrant % 2) * cellSize;
        const int offsetY = (quadrant / 2) * cellSize;
        for (int y = 0; y < cellSize; ++y) {
            const std::size_t source = static_cast<std::size_t>(y * cellSize) * 4u;
            const std::size_t target = (static_cast<std::size_t>(offsetY + y) * width +
                                        static_cast<std::size_t>(offsetX)) * 4u;
            std::copy(cell.begin() + static_cast<std::ptrdiff_t>(source),
                      cell.begin() + static_cast<std::ptrdiff_t>(source + cellSize * 4u),
                      pixels.begin() + static_cast<std::ptrdiff_t>(target));
        }
    }
    return pixels;
}

} // namespace

bool WritePresetPlaceholderTextures(ProceduralPreset preset, std::string_view textureDirectory,
                                    std::string* error) {
    if (textureDirectory.empty()) {
        if (error) *error = "preset texture directory is empty";
        return false;
    }
    const ProceduralTreeDefinition definition = MakeProceduralPreset(preset, textureDirectory);
    auto& vfs = VirtualFileSystem::Get();
    std::string foliageTexture;
    for (const auto& material : definition.materials) {
        if (material.id == "foliage") foliageTexture = material.baseColorTexture;
    }
    const auto atlas = MakePresetFoliageAtlas(preset, foliageTexture);
    for (const auto& material : definition.materials) {
        if (material.baseColorTexture.empty()) continue;
        if (!vfs.Exists(material.baseColorTexture)) {
            const bool foliage = material.id == "foliage" || material.alphaMasked || material.doubleSided;
            const uint32_t seed = static_cast<uint32_t>(preset) * 7919u + (foliage ? 104729u : 1299709u);
            const bool atlasTexture = foliage && atlas.has_value();
            const std::vector<uint8_t> pixels = foliage
                ? (atlasTexture ? MakeFoliageAtlasTexture(preset, material.baseColor, seed)
                                : MakeFoliageTexture(preset, material.baseColor, seed))
                : MakeBarkTexture(material.baseColor, seed);
            const int width = foliage ? (atlasTexture ? 256 : 128) : 64;
            const int height = width;
            std::vector<unsigned char> png;
            const auto writeCallback = [](void* context, void* data, int size) {
                auto* output = static_cast<std::vector<unsigned char>*>(context);
                const auto* bytes = static_cast<const unsigned char*>(data);
                output->insert(output->end(), bytes, bytes + size);
            };
            if (!stbi_write_png_to_func(writeCallback, &png, width, height, 4, pixels.data(), width * 4)) {
                if (error) *error = "failed to encode preset texture: " + material.baseColorTexture;
                return false;
            }
            if (!vfs.WriteFile(material.baseColorTexture, png.data(), png.size())) {
                if (error) *error = "failed to write preset texture: " + material.baseColorTexture;
                return false;
            }
        }
    }
    if (atlas) {
        const std::string atlasPath = AtlasPath(textureDirectory, ProceduralPresetName(preset));
        if (!vfs.Exists(atlasPath)) {
            if (!atlas->Save(atlasPath, error)) return false;
        }
    }
    return true;
}

} // namespace Crescendo::Grove

#include <crescendo/GroveProcedural.hpp>

#include <crescendo/VirtualFileSystem.hpp>
#include "deps/stb/stb_image_write.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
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
    return foliage;
}

ProceduralGroup MakeRoots() {
    auto roots = Group(ProceduralGroupKind::Root, "roots", "tree");
    roots.length = {0.9, 1.8};
    roots.baseRadius = 0.11;
    roots.tipRadius = 0.02;
    roots.taper = 0.7;
    roots.radialResolution = 5;
    roots.longitudinalResolution = 2;
    roots.curvature = 0.25;
    roots.directionalNoise = 0.25;
    roots.gravity = 0.35;
    roots.count = {3.0, 5.0};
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

    switch (preset) {
        case ProceduralPreset::Pine: {
            definition.materials = {Bark(textureDirectory, name, {0.48f, 0.35f, 0.24f, 1.0f}),
                                    Foliage(textureDirectory, name, {0.22f, 0.44f, 0.22f, 1.0f})};
            definition.windStiffness = 1.25f;
            definition.collision = TrunkCapsule{0.28, 12.0};
            SetCommonLodAndBudget(definition, 3, 6000);
            definition.groups.push_back(MakeTrunk(11.5, 0.28, 0.055, 0.18, 0.22));
            definition.groups.push_back(MakeRoots());
            definition.groups.push_back(MakeBranches("branches", "trunk", 14, 18, 0.18, 0.94, 2.0, 3.8,
                                                     0.055, 0.014, 62, 96, 0.16, 0.26, 0.30, 0.62));
            definition.groups.push_back(MakeBranches("twigs", "branches", 2, 3, 0.35, 1.0, 0.7, 1.3,
                                                     0.018, 0.006, 40, 72, 0.1, 0.12, 0.52, 0.80,
                                                     ProceduralGroupKind::Twig));
            definition.groups.push_back(MakeFoliage("needles", "twigs", 3, 4, 0.25, 1.0, 2.0, 1.45, 1.0));
            definition.groups.push_back(MakeFoliage("crown", "trunk", 5, 7, 0.66, 1.0, 2.4, 2.0, 1.0));
            break;
        }
        case ProceduralPreset::Birch: {
            definition.materials = {Bark(textureDirectory, name, {0.86f, 0.84f, 0.78f, 1.0f}),
                                    Foliage(textureDirectory, name, {0.38f, 0.57f, 0.22f, 1.0f})};
            definition.windStiffness = 0.85f;
            definition.collision = TrunkCapsule{0.16, 9.5};
            SetCommonLodAndBudget(definition, 3, 8000);
            definition.groups.push_back(MakeTrunk(9.5, 0.16, 0.04, 0.42, 0.30));
            definition.groups.push_back(MakeRoots());
            definition.groups.push_back(MakeBranches("branches", "trunk", 8, 12, 0.28, 0.94, 1.6, 3.0,
                                                     0.035, 0.009, 38, 70, 0.24, 0.28, 0.30, 0.60));
            definition.groups.push_back(MakeBranches("twigs", "branches", 2, 3, 0.3, 1.0, 0.6, 1.1,
                                                     0.012, 0.004, 35, 65, 0.12, 0.16, 0.52, 0.80,
                                                     ProceduralGroupKind::Twig));
            definition.groups.push_back(MakeFoliage("leaves", "twigs", 3, 5, 0.25, 1.0, 1.35, 1.15, 1.0));
            definition.groups.push_back(MakeFoliage("crown", "trunk", 5, 7, 0.62, 1.0, 1.45, 1.25, 1.0));
            break;
        }
        case ProceduralPreset::Maple: {
            definition.materials = {Bark(textureDirectory, name, {0.42f, 0.34f, 0.25f, 1.0f}),
                                    Foliage(textureDirectory, name, {0.38f, 0.51f, 0.20f, 1.0f})};
            definition.windStiffness = 0.90f;
            definition.collision = TrunkCapsule{0.25, 8.5};
            SetCommonLodAndBudget(definition, 3, 9000);
            definition.groups.push_back(MakeTrunk(8.5, 0.25, 0.06, 0.32, 0.25));
            definition.groups.push_back(MakeRoots());
            definition.groups.push_back(MakeBranches("branches", "trunk", 10, 14, 0.24, 0.92, 2.0, 3.5,
                                                     0.05, 0.013, 36, 68, 0.22, 0.24, 0.30, 0.60));
            definition.groups.push_back(MakeBranches("twigs", "branches", 2, 3, 0.3, 1.0, 0.8, 1.3,
                                                     0.016, 0.005, 35, 65, 0.12, 0.14, 0.52, 0.82,
                                                     ProceduralGroupKind::Twig));
            definition.groups.push_back(MakeFoliage("leaves", "twigs", 3, 4, 0.2, 1.0, 1.65, 1.35, 1.0));
            definition.groups.push_back(MakeFoliage("crown", "trunk", 4, 6, 0.60, 1.0, 1.75, 1.45, 1.0));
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
            SetCommonLodAndBudget(definition, 2, 6000);
            definition.groups.push_back(MakeTrunk(0.8, 0.045, 0.015, 0.15, 0.1));
            definition.groups.push_back(MakeRoots());
            definition.groups.push_back(MakeBranches("branches", "trunk", 5, 8, 0.0, 0.75, 0.8, 1.35,
                                                     0.025, 0.008, 35, 68, 0.18, 0.18, 0.32, 0.62));
            definition.groups.push_back(MakeFoliage("leaves", "branches", 3, 5, 0.2, 1.0, 1.25, 1.05, 1.0));
            definition.groups.push_back(MakeFoliage("crown", "trunk", 4, 6, 0.35, 1.0, 1.35, 1.15, 1.0));
            break;
        }
        case ProceduralPreset::Grass: {
            definition.materials = {Bark(textureDirectory, name, {0.36f, 0.31f, 0.20f, 1.0f}),
                                    Foliage(textureDirectory, name, {0.38f, 0.55f, 0.20f, 1.0f})};
            definition.windStiffness = 0.65f;
            definition.castShadows = false;
            SetCommonLodAndBudget(definition, 2, 2000);
            definition.groups.push_back(MakeTrunk(0.45, 0.014, 0.005, 0.08, 0.05));
            definition.groups.push_back(MakeFoliage("blades", "trunk", 8, 12, 0.1, 1.0, 0.62, 0.78, 1.0));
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

} // namespace

bool WritePresetPlaceholderTextures(ProceduralPreset preset, std::string_view textureDirectory,
                                    std::string* error) {
    if (textureDirectory.empty()) {
        if (error) *error = "preset texture directory is empty";
        return false;
    }
    const ProceduralTreeDefinition definition = MakeProceduralPreset(preset, textureDirectory);
    auto& vfs = VirtualFileSystem::Get();
    for (const auto& material : definition.materials) {
        if (material.baseColorTexture.empty()) continue;
        if (vfs.Exists(material.baseColorTexture)) continue;
        const bool foliage = material.id == "foliage" || material.alphaMasked || material.doubleSided;
        const uint32_t seed = static_cast<uint32_t>(preset) * 7919u + (foliage ? 104729u : 1299709u);
        const std::vector<uint8_t> pixels = foliage ? MakeFoliageTexture(preset, material.baseColor, seed)
                                                     : MakeBarkTexture(material.baseColor, seed);
        const int width = foliage ? 128 : 64;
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
    return true;
}

} // namespace Crescendo::Grove

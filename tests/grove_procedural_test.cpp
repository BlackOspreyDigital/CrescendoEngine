#include <crescendo/Grove.hpp>
#include <crescendo/GroveImpostor.hpp>
#include <crescendo/GroveProcedural.hpp>
#include <crescendo/VirtualFileSystem.hpp>

#include "deps/json/json.hpp"
#include "deps/stb/stb_image_write.h"
#include "modules/gltf/GroveModel.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;
using namespace Crescendo::Grove;
using Json = nlohmann::json;

namespace {

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void WriteBytes(const fs::path& path, const void* data, std::size_t size) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    Require(bool(out), "could not write " + path.string());
}

void AppendPng(void* context, void* data, int size) {
    auto* bytes = static_cast<std::vector<unsigned char>*>(context);
    const auto* begin = static_cast<const unsigned char*>(data);
    bytes->insert(bytes->end(), begin, begin + size);
}

void WriteTestPng(const fs::path& path, bool foliage) {
    constexpr int size = 16;
    std::vector<unsigned char> rgba(static_cast<std::size_t>(size) * size * 4, 0);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * size + x) * 4;
            const bool inside = foliage ? ((x - 8) * (x - 8) + (y - 8) * (y - 8) <= 36) : true;
            rgba[offset + 0] = foliage ? (inside ? 70 : 20) : 120;
            rgba[offset + 1] = foliage ? (inside ? 145 : 30) : 90;
            rgba[offset + 2] = foliage ? (inside ? 55 : 20) : 60;
            rgba[offset + 3] = inside ? 255 : 0;
        }
    }
    std::vector<unsigned char> png;
    Require(stbi_write_png_to_func(AppendPng, &png, size, size, 4, rgba.data(), size * 4) != 0 && !png.empty(),
            "could not encode test PNG");
    WriteBytes(path, png.data(), png.size());
}

void WriteTriangleGltf(const fs::path& root, const std::string& relative) {
    // Three vertices, a simple triangle with normal/UV/tangent/color/wind attributes.
    const float positions[] = {0, 0, 0, 0.2f, 0, 0, 0, 0.5f, 0};
    const float normals[] = {0, 0, 1, 0, 0, 1, 0, 0, 1};
    const float tangents[] = {1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1};
    const float uvs[] = {0, 0, 1, 0, 0, 1};
    const uint16_t indices[] = {0, 1, 2};
    std::string buffer;
    auto append = [&](const void* data, std::size_t size) {
        const auto offset = buffer.size();
        buffer.append(static_cast<const char*>(data), size);
        return offset;
    };
    const auto pOff = append(positions, sizeof(positions));
    const auto nOff = append(normals, sizeof(normals));
    const auto tOff = append(tangents, sizeof(tangents));
    const auto uOff = append(uvs, sizeof(uvs));
    const auto iOff = append(indices, sizeof(indices));
    const auto modelPath = root / relative;
    WriteBytes(root / "assets" / "triangle.bin", buffer.data(), buffer.size());
    Json doc = {
        {"asset", {{"version", "2.0"}}},
        {"scene", 0},
        {"scenes", {{{"nodes", {0}}}}},
        {"nodes", {{{"name", "ImportedTriangle"}, {"mesh", 0}}}},
        {"buffers", {{{"uri", "triangle.bin"}, {"byteLength", buffer.size()}}}},
        {"bufferViews", {
            {{"buffer", 0}, {"byteOffset", pOff}, {"byteLength", sizeof(positions)}},
            {{"buffer", 0}, {"byteOffset", nOff}, {"byteLength", sizeof(normals)}},
            {{"buffer", 0}, {"byteOffset", tOff}, {"byteLength", sizeof(tangents)}},
            {{"buffer", 0}, {"byteOffset", uOff}, {"byteLength", sizeof(uvs)}},
            {{"buffer", 0}, {"byteOffset", iOff}, {"byteLength", sizeof(indices)}},
        }},
        {"accessors", {
            {{"bufferView", 0}, {"componentType", 5126}, {"count", 3}, {"type", "VEC3"}, {"min", {0, 0, 0}}, {"max", {0.2, 0.5, 0}}},
            {{"bufferView", 1}, {"componentType", 5126}, {"count", 3}, {"type", "VEC3"}},
            {{"bufferView", 2}, {"componentType", 5126}, {"count", 3}, {"type", "VEC4"}},
            {{"bufferView", 3}, {"componentType", 5126}, {"count", 3}, {"type", "VEC2"}},
            {{"bufferView", 4}, {"componentType", 5123}, {"count", 3}, {"type", "SCALAR"}},
        }},
        {"meshes", {{{"primitives", {{{"attributes", {{"POSITION", 0}, {"NORMAL", 1}, {"TANGENT", 2}, {"TEXCOORD_0", 3}}},
                                      {"indices", 4}, {"material", 0}}}}}}},
        {"materials", {{{"name", "Imported"}}}},
    };
    const auto text = doc.dump(2);
    WriteBytes(modelPath, text.data(), text.size());
}

bool SameMesh(const ProceduralLodData& a, const ProceduralLodData& b) {
    if (a.meshes.size() != b.meshes.size() || a.stats.vertices != b.stats.vertices ||
        a.stats.indices != b.stats.indices) return false;
    for (std::size_t i = 0; i < a.meshes.size(); ++i) {
        const auto& ma = a.meshes[i];
        const auto& mb = b.meshes[i];
        if (ma.material != mb.material || ma.vertices.size() != mb.vertices.size() ||
            ma.indices != mb.indices) return false;
        for (std::size_t j = 0; j < ma.vertices.size(); ++j) {
            const auto& va = ma.vertices[j];
            const auto& vb = mb.vertices[j];
            if (va.position != vb.position || va.normal != vb.normal || va.uv0 != vb.uv0 ||
                va.tangent != vb.tangent || va.windWeight != vb.windWeight) return false;
        }
    }
    return true;
}

bool SameBounds(const Bounds& a, const Bounds& b) {
    return a.min == b.min && a.max == b.max;
}

void ValidateMeshVertices(const ProceduralLodData& lod) {
    Require(lod.meshes.size() == 1 || lod.meshes.size() == 2, "unexpected material batch count");
    for (const auto& mesh : lod.meshes) {
        Require(!mesh.vertices.empty() && !mesh.indices.empty() && mesh.indices.size() % 3 == 0,
                "mesh geometry is empty or not triangles");
        Require(mesh.indices.size() / 3 == lod.stats.triangles ||
                lod.meshes.size() > 1, "single mesh triangle stat mismatch");
        for (const auto& index : mesh.indices) Require(index < mesh.vertices.size(), "index out of range");
        for (const auto& vertex : mesh.vertices) {
            Require(std::isfinite(vertex.position.x) && std::isfinite(vertex.position.y) && std::isfinite(vertex.position.z),
                    "non-finite position");
            Require(std::isfinite(vertex.normal.x) && std::isfinite(vertex.normal.y) && std::isfinite(vertex.normal.z),
                    "non-finite normal");
            Require(std::fabs(glm::length(vertex.normal) - 1.0f) < 1e-3f, "normal is not normalized");
            Require(std::isfinite(vertex.tangent.w) && (vertex.tangent.w == 1.0f || vertex.tangent.w == -1.0f),
                    "tangent handedness is invalid");
            Require(std::isfinite(vertex.windWeight) && vertex.windWeight >= 0.0f && vertex.windWeight <= 1.0f,
                    "wind weight is outside [0, 1]");
            Require(vertex.position.z >= -1e-5f, "generated geometry extends below ground");
        }
    }
}

void TestCurves() {
    DistributionCurve curve = DistributionCurve::Linear(1.0, 0.0);
    Require(std::fabs(curve.Evaluate(0.0) - 1.0) < 1e-9 && std::fabs(curve.Evaluate(0.5) - 0.5) < 1e-9 &&
            std::fabs(curve.Evaluate(1.0)) < 1e-9, "linear curve did not evaluate correctly");
    std::string error;
    Require(curve.Validate(&error), "linear curve did not validate");
    DistributionCurve bad;
    bad.points = {{0.5, 0.0}, {1.0, 1.0}};
    Require(!bad.Validate(&error), "curve not starting at x=0 was accepted");
    bad.points = {{0.0, 0.0}, {0.5, 0.3}, {0.5, 0.4}, {1.0, 1.0}};
    Require(!bad.Validate(&error), "non-increasing curve was accepted");
}

void TestPresetsAndDeterminism() {
    for (const auto preset : {ProceduralPreset::Pine, ProceduralPreset::Birch, ProceduralPreset::Maple,
                              ProceduralPreset::Broadleaf, ProceduralPreset::Bush, ProceduralPreset::Grass}) {
        auto definition = MakeProceduralPreset(preset);
        std::string error;
        Require(definition.Validate(&error), std::string(ProceduralPresetName(preset)) + ": " + error);
        const auto first = GenerateProceduralVariant(definition, 0);
        Require(bool(first), std::string(ProceduralPresetName(preset)) + " generation failed: " + first.error);
        Require(first.variant->lods.size() == definition.lod.count, "preset did not generate all LODs");
        const auto again = GenerateProceduralVariant(definition, 0);
        Require(bool(again), "second generation failed");
        for (std::size_t l = 0; l < first.variant->lods.size(); ++l) {
            Require(SameMesh(first.variant->lods[l], again.variant->lods[l]), "procedural generation is not deterministic");
            ValidateMeshVertices(first.variant->lods[l]);
            Require(first.variant->lods[l].stats.triangles <= definition.budget.maxTriangles,
                    "preset exceeded its triangle budget");
        }
        Require(first.variant->lods[0].stats.triangles >= first.variant->lods[1].stats.triangles &&
                first.variant->lods[1].stats.triangles >= first.variant->lods.back().stats.triangles,
                "preset LODs do not reduce triangle count");
        if (definition.variants > 1) {
            const auto second = GenerateProceduralVariant(definition, 1);
            Require(bool(second), "variant 1 generation failed");
            Require(!SameMesh(first.variant->lods[0], second.variant->lods[0]),
                    "procedural variants are identical");
        }
    }
}

void TestHierarchyAndIndependentStreams() {
    auto definition = MakeProceduralPreset(ProceduralPreset::Pine);
    const auto base = GenerateProceduralLod(definition, 0, 0);
    Require(bool(base), base.error);

    // Editing the foliage group must not change stem bounds.
    auto edited = definition;
    auto& needles = *std::find_if(edited.groups.begin(), edited.groups.end(),
                                  [](const ProceduralGroup& g) { return g.id == "needles"; });
    needles.orientationVariation = 95.0;
    needles.cardWidth = 1.4;
    needles.seed = 77;
    const auto changed = GenerateProceduralLod(edited, 0, 0);
    Require(bool(changed), changed.error);
    Require(SameBounds(base.lod->groupBounds.at("trunk"), changed.lod->groupBounds.at("trunk")),
            "editing foliage changed trunk geometry bounds");
    Require(SameBounds(base.lod->groupBounds.at("branches"), changed.lod->groupBounds.at("branches")),
            "editing foliage changed branch geometry bounds");
    Require(!SameBounds(base.lod->groupBounds.at("needles"), changed.lod->groupBounds.at("needles")),
            "editing foliage did not change foliage geometry");

    // Changing the branch group seed must not change the trunk stream.
    auto branchSeedChanged = definition;
    auto& branches = *std::find_if(branchSeedChanged.groups.begin(), branchSeedChanged.groups.end(),
                                   [](const ProceduralGroup& g) { return g.id == "branches"; });
    branches.seed = 12345;
    const auto branchChanged = GenerateProceduralLod(branchSeedChanged, 0, 0);
    Require(bool(branchChanged), branchChanged.error);
    Require(SameBounds(base.lod->groupBounds.at("trunk"), branchChanged.lod->groupBounds.at("trunk")),
            "changing a branch seed randomised the unrelated trunk");
    Require(!SameBounds(base.lod->groupBounds.at("branches"), branchChanged.lod->groupBounds.at("branches")),
            "changing a branch seed did not change branch geometry");

    // Disabling a parent removes its generated children.
    auto disabled = definition;
    auto& disabledBranches = *std::find_if(disabled.groups.begin(), disabled.groups.end(),
                                           [](const ProceduralGroup& g) { return g.id == "branches"; });
    disabledBranches.enabled = false;
    const auto pruned = GenerateProceduralLod(disabled, 0, 0);
    Require(bool(pruned), pruned.error);
    Require(pruned.lod->groupBounds.count("trunk") == 1 && pruned.lod->groupBounds.count("branches") == 0 &&
            pruned.lod->groupBounds.count("needles") == 0,
            "disabling a parent group did not prune its child geometry");
    Require(pruned.lod->stats.triangles < base.lod->stats.triangles,
            "disabled branch group did not reduce triangle count");

    // LOD retention and radial reduction.
    const auto lod2 = GenerateProceduralLod(definition, 0, 2);
    Require(bool(lod2), lod2.error);
    Require(lod2.lod->stats.triangles < base.lod->stats.triangles, "LOD2 did not reduce triangles");
    Require(lod2.lod->stats.instances < base.lod->stats.instances, "LOD2 did not reduce instances");
    Require(lod2.lod->stats.vertices < base.lod->stats.vertices, "LOD2 did not reduce vertices");
}

void TestInvalidAndBudgets() {
    auto definition = MakeProceduralPreset(ProceduralPreset::Pine);
    std::string error;
    {
        auto bad = definition;
        bad.groups[1].id = bad.groups[2].id;
        Require(!bad.Validate(&error), "duplicate group id was accepted");
    }
    {
        auto bad = definition;
        bad.groups[2].parent = "missing_parent";
        Require(!bad.Validate(&error), "unknown parent was accepted");
    }
    {
        auto bad = definition;
        bad.groups[1].parent = "twigs"; // trunk under twig creates a cycle/disallowed parent
        Require(!bad.Validate(&error), "invalid trunk parent was accepted");
    }
    {
        auto bad = definition;
        auto& foliage = *std::find_if(bad.groups.begin(), bad.groups.end(),
                                      [](const ProceduralGroup& g) { return g.id == "needles"; });
        foliage.material = "missing_material";
        Require(!bad.Validate(&error), "unknown material was accepted");
    }
    {
        auto bad = definition;
        bad.groups[2].count = {2.5, 4.0};
        Require(!bad.Validate(&error), "non-integer count range was accepted");
    }
    {
        auto bad = definition;
        bad.groups[2].growthCurve.points = {{0.0, 0.0}};
        Require(!bad.Validate(&error), "invalid growth curve was accepted");
    }
    {
        auto bad = definition;
        bad.budget.maxTriangles = 20;
        const auto result = GenerateProceduralLod(bad, 0, 0);
        Require(!result && result.error.find("max_triangles") != std::string::npos,
                "triangle budget overflow was not rejected");
    }
    {
        auto bad = definition;
        bad.budget.maxInstances = 1;
        const auto result = GenerateProceduralLod(bad, 0, 0);
        Require(!result && result.error.find("max_instances") != std::string::npos,
                "instance budget overflow was not rejected");
    }
    {
        auto bad = definition;
        bad.budget.maxDepth = 2;
        const auto result = GenerateProceduralLod(bad, 0, 0);
        Require(!result, "depth budget overflow was not rejected");
    }
    {
        auto bad = definition;
        bad.groups.resize(1);
        Require(!bad.Validate(&error), "tree with only root group was accepted");
    }
}

void TestSerializationAndCompile() {
    const auto root = fs::temp_directory_path() / ("crescendo-grove-procedural-" + std::to_string(
        static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count())));
    fs::create_directories(root / "assets");
    auto& vfs = VirtualFileSystem::Get();
    vfs.SetProjectRoot(root.string());

    {
        const std::string textureDirectory = "assets/grove/placeholder_textures";
        const auto generatedPreset = MakeProceduralPreset(ProceduralPreset::Pine, textureDirectory);
        std::string textureError;
        Require(WritePresetPlaceholderTextures(ProceduralPreset::Pine, textureDirectory, &textureError),
                "placeholder texture generation failed: " + textureError);
        for (const auto& material : generatedPreset.materials) {
            Require(!material.baseColorTexture.empty() &&
                    fs::is_regular_file(root / material.baseColorTexture),
                    "placeholder texture was not written: " + material.baseColorTexture);
        }
        const fs::path barkPath = root / "assets/grove/placeholder_textures/pine_bark.png";
        const std::string marker = "artist-replacement-marker";
        WriteBytes(barkPath, marker.data(), marker.size());
        Require(WritePresetPlaceholderTextures(ProceduralPreset::Pine, textureDirectory, &textureError),
                "placeholder texture regeneration failed: " + textureError);
        const auto preserved = VirtualFileSystem::Get().ReadFile("assets/grove/placeholder_textures/pine_bark.png");
        Require(std::string(preserved.begin(), preserved.end()) == marker,
                "placeholder texture generation overwrote an existing texture");
    }

    auto definition = MakeProceduralPreset(ProceduralPreset::Pine, "assets/grove/textures");
    definition.name = "Procedural Pine";
    definition.variants = 2;
    definition.budget.maxTriangles = 12000;
    definition.budget.maxVertices = 24000;
    WriteTestPng(root / "assets/grove/textures/pine_bark.png", false);
    WriteTestPng(root / "assets/grove/textures/pine_foliage.png", true);
    std::string error;
    Require(definition.Validate(&error), error);
    Require(definition.Save("assets/species/pine.gtree", &error), error);
    const auto loaded = ProceduralTreeDefinition::Load("assets/species/pine.gtree");
    Require(bool(loaded), loaded.error);
    Require(loaded.definition->ToJson() == definition.ToJson(), "procedural Save/Load did not round-trip");

    const auto badJson = Json::parse(definition.ToJson());
    auto unknown = badJson;
    unknown["unknown_top_field"] = 1;
    Require(!ProceduralTreeDefinition::Parse(unknown.dump()), "unknown top-level field was accepted");
    auto badVersion = badJson;
    badVersion["schema_version"] = 99;
    Require(!ProceduralTreeDefinition::Parse(badVersion.dump()), "unsupported schema version was accepted");

    ProceduralCompileOptions options;
    options.runtimeTreePath = "assets/species/procedural_pine.tree";
    options.bakedDirectory = "assets/grove/baked";
    options.impostor.enabled = true;
    options.impostor.metadataPath = "assets/species/procedural_pine.impostor.json";
    options.impostor.azimuths = 4;
    options.impostor.resolution = 32;
    options.impostor.padding = 2;
    const auto compiled = CompileProceduralRuntime(definition, options);
    Require(bool(compiled), compiled.error);
    Require(compiled.files.size() == 1 + 2 * 3 + 2, "compile did not report all runtime files");
    Require(fs::is_regular_file(root / "assets/species/procedural_pine.tree"), "runtime .tree was not written");
    Require(fs::is_regular_file(root / "assets/grove/baked/procedural_pine_v0_lod0.glb"), "compiled GLB was not written");
    Require(fs::is_regular_file(root / "assets/species/procedural_pine.impostor.json"), "impostor metadata was not written");
    Require(fs::is_regular_file(root / "assets/species/procedural_pine.impostor.png"), "impostor atlas was not written");

    const auto tree = TreeAsset::Load("assets/species/procedural_pine.tree");
    Require(bool(tree), tree.error);
    Require(tree.asset->variants == 2 && tree.asset->parts.size() == 1 &&
            tree.asset->parts[0].variantLods.size() == 2,
            "compiled .tree did not preserve variant_lods");
    const auto parsedTree = TreeAsset::Parse(tree.asset->ToJson());
    Require(parsedTree && parsedTree.asset->parts[0].variantLods.size() == 2,
            "compiled .tree variant_lods did not round-trip");
    Require(parsedTree.asset->parts[0].variantLods[1][0].find("_v1_lod0.glb") != std::string::npos,
            "compiled variant LOD path is wrong");

    const auto prepared = Prepare(*tree.asset);
    Require(bool(prepared), prepared.error);
    Require(prepared.species->variants.size() == 2, "prepared species did not have two procedural variants");
    Require(prepared.species->variants[0].lods.size() == 3 && prepared.species->variants[1].lods.size() == 3,
            "prepared species did not have three LODs per variant");
    Require(prepared.species->variants[0].lods[0].meshes.size() == 2,
            "compiled procedural LOD did not contain bark and foliage batches");
    Require(prepared.species->variants[0].lods[2].meshes.size() <= 2 &&
            prepared.species->variants[0].lods[2].meshes[0].indices.size() <
            prepared.species->variants[0].lods[0].meshes[0].indices.size(),
            "compiled LOD2 did not reduce the trunk/bark geometry");
    const auto& variantA = prepared.species->variants[0].lods.front();
    const auto& variantB = prepared.species->variants[1].lods.front();
    bool variantsDiffer = !SameBounds(variantA.bounds, variantB.bounds);
    if (!variantsDiffer && variantA.meshes.size() == variantB.meshes.size()) {
        variantsDiffer = variantA.meshes.front().vertices.front().position !=
                         variantB.meshes.front().vertices.front().position;
    }
    Require(variantsDiffer, "compiled procedural variants are identical");

    int texturedSources = 0;
    bool foundFoliageAlpha = false;
    for (const auto& source : prepared.species->sources) {
        SourceMaterialCapture capture;
        std::string captureError;
        if (!LoadSourceMaterialCapture(source, capture, captureError)) continue;
        if (capture.width == 0 || capture.height == 0 || capture.rgba.empty()) continue;
        ++texturedSources;
        bool transparent = false;
        bool opaque = false;
        for (std::size_t i = 3; i < capture.rgba.size(); i += 4) {
            transparent |= capture.rgba[i] < 128;
            opaque |= capture.rgba[i] >= 200;
        }
        foundFoliageAlpha |= transparent && opaque;
    }
    Require(texturedSources >= 2 && foundFoliageAlpha,
            "compiled GLB materials did not preserve embedded bark/alpha foliage textures");

    auto badTree = *tree.asset;
    badTree.parts[0].variantLods.resize(1);
    Require(!badTree.Validate(&error), "mismatched variant_lods count was accepted");

    const auto impostorText = [&] {
        std::ifstream input(root / "assets/species/procedural_pine.impostor.json", std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    }();
    const auto impostor = ParseImpostorMetadata(impostorText);
    Require(bool(impostor), impostor.error);
    Require(impostor.metadata->speciesId == "procedural_pine" && impostor.metadata->variant == 0 &&
            impostor.metadata->lod == 0 && impostor.metadata->azimuthCount == 4 &&
            impostor.metadata->viewResolution == 32 && impostor.metadata->atlasWidth == 128,
            "compiled impostor metadata is incorrect");

    auto missingTexture = definition;
    missingTexture.materials[1].baseColorTexture = "assets/grove/textures/does_not_exist.png";
    missingTexture.id = "procedural_missing_texture";
    const auto failedCompile = CompileProceduralRuntime(missingTexture, options);
    Require(!failedCompile && failedCompile.error.find("texture") != std::string::npos,
            "missing material texture was not rejected by the compiler");

    vfs.SetProjectRoot({});
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

void TestImportedMeshAttachment() {
    const auto root = fs::temp_directory_path() / ("crescendo-grove-procedural-mesh-" + std::to_string(
        static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count())));
    fs::create_directories(root / "assets");
    WriteTriangleGltf(root, "assets/triangle.gltf");
    auto& vfs = VirtualFileSystem::Get();
    vfs.SetProjectRoot(root.string());

    ProceduralTreeDefinition definition;
    definition.id = "hybrid_mesh_tree";
    definition.name = "Hybrid mesh tree";
    definition.variants = 1;
    definition.materials.push_back(ProceduralMaterial{}); // bark defaults
    ProceduralGroup tree;
    tree.id = "tree";
    tree.kind = ProceduralGroupKind::Tree;
    tree.material = "bark";
    definition.groups.push_back(tree);
    ProceduralGroup trunk;
    trunk.id = "trunk";
    trunk.kind = ProceduralGroupKind::Trunk;
    trunk.parent = "tree";
    trunk.length = {3.0, 3.0};
    trunk.baseRadius = 0.2;
    trunk.tipRadius = 0.05;
    trunk.radialResolution = 5;
    trunk.longitudinalResolution = 3;
    trunk.material = "bark";
    definition.groups.push_back(trunk);
    ProceduralGroup attachment;
    attachment.id = "imported_branch";
    attachment.kind = ProceduralGroupKind::Mesh;
    attachment.parent = "trunk";
    attachment.count = {2.0, 2.0};
    attachment.attachStart = 0.5;
    attachment.attachEnd = 0.9;
    attachment.azimuth = {0.0, 180.0};
    attachment.branchAngle = {50.0, 50.0};
    attachment.scaleVariation = {0.9, 1.1};
    attachment.pivot = "base";
    attachment.meshAssets = {"assets/triangle.gltf"};
    attachment.material = "bark";
    definition.groups.push_back(attachment);
    std::string error;
    Require(definition.Validate(&error), error);
    const auto generated = GenerateProceduralLod(definition, 0, 0);
    Require(bool(generated), generated.error);
    Require(generated.lod->groupBounds.count("imported_branch") == 1 &&
            generated.lod->stats.triangles >= 3 + 2 * 3,
            "imported mesh attachment did not contribute geometry to the hybrid tree");
    ValidateMeshVertices(*generated.lod);

    ProceduralCompileOptions options;
    options.runtimeTreePath = "assets/hybrid_mesh_tree.tree";
    options.bakedDirectory = "assets/baked";
    const auto compiled = CompileProceduralRuntime(definition, options);
    Require(bool(compiled), compiled.error);
    const auto treeAsset = TreeAsset::Load("assets/hybrid_mesh_tree.tree");
    Require(bool(treeAsset), treeAsset.error);
    const auto prepared = Prepare(*treeAsset.asset);
    Require(bool(prepared), prepared.error);
    Require(prepared.species->variants.size() == 1 &&
            prepared.species->variants[0].lods[0].meshes.size() == 1,
            "hybrid imported mesh did not prepare as a single material batch");

    vfs.SetProjectRoot({});
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

} // namespace

int main() {
    try {
        TestCurves();
        TestPresetsAndDeterminism();
        TestHierarchyAndIndependentStreams();
        TestInvalidAndBudgets();
        TestSerializationAndCompile();
        TestImportedMeshAttachment();
        std::cout << "Grove procedural definitions, generation, validation and runtime compilation passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Grove procedural test failed: " << error.what() << '\n';
        return 1;
    }
}

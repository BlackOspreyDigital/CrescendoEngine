#include <crescendo/Grove.hpp>
#include <crescendo/VirtualFileSystem.hpp>
#include "deps/json/json.hpp"
#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace Crescendo::Grove;
using Json = nlohmann::json;
namespace fs = std::filesystem;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void Text(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out.write(text.data(), text.size());
    Require(bool(out), "cannot write test input " + path.string());
}

template<class T, std::size_t N>
void Append(std::string& bytes, const std::array<T, N>& values) {
    bytes.append(reinterpret_cast<const char*>(values.data()), sizeof(values));
}

void U32(std::string& bytes, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) bytes.push_back(static_cast<char>(value >> (8 * i)));
}

void Glb(const fs::path& path, Json doc, std::string data) {
    doc["buffers"][0].erase("uri");
    auto text = doc.dump();
    text.append((4 - text.size() % 4) % 4, ' ');
    data.append((4 - data.size() % 4) % 4, '\0');
    std::string bytes = "glTF";
    U32(bytes, 2);
    U32(bytes, static_cast<uint32_t>(28 + text.size() + data.size()));
    U32(bytes, static_cast<uint32_t>(text.size()));
    bytes += "JSON";
    bytes += text;
    U32(bytes, static_cast<uint32_t>(data.size()));
    bytes.append("BIN\0", 4);
    bytes += data;
    Text(path, bytes);
}

constexpr char TreeJson[] = R"({
    "schema_version": 1, "id": "test_oak", "seed": 18446744073709551615, "variants": 3,
    "root": "trunk", "collision": {"radius": 0.25, "height": 3.0}, "cast_shadows": false,
    "parts": [
        {"id":"trunk", "lods":["assets/root.gltf","assets/far.gltf"], "attachments":[
            {"id":"socket_branch", "part":"limb", "socket":"socket_branch_a"},
            {"id":"procedural_limbs", "part":"limb", "placement":{
                "count":[2,2], "distance":[1,2], "tilt_degrees":[60,80]}, "scale":[0.8,1.2]}
        ]},
        {"id":"limb", "lods":["project://assets/limb.glb"], "attachments":[
            {"id":"tip", "part":"card", "socket":"socket_leaf_tip"}
        ]},
        {"id":"card", "lods":["assets/card.gltf"]}
    ]
})";

void WriteFixture(const fs::path& root) {
    fs::create_directories(root / "assets");
    std::string buffer;
    Append(buffer, std::array<float, 9>{0,0,0, 1,0,0, 0,0,-1});
    Append(buffer, std::array<float, 9>{0,1,0, 0,1,0, 0,1,0});
    Append(buffer, std::array<float, 12>{1,0,0,-1, 1,0,0,-1, 1,0,0,-1});
    Append(buffer, std::array<float, 6>{0,0, 1,0, 0,1});
    Append(buffer, std::array<uint8_t, 12>{255,128,0,64, 255,128,0,64, 255,128,0,64});
    Append(buffer, std::array<uint16_t, 3>{0,1,2});
    Text(root / "assets/data.bin", buffer);
    Json doc = Json::parse(R"({
        "asset":{"version":"2.0"}, "scene":0, "scenes":[{"nodes":[0]}],
        "nodes":[{"name":"Trunk", "mesh":0, "children":[1]},
                 {"name":"Pivot", "translation":[2,3,-4],"children":[2]},
                 {"name":"socket_branch_a", "translation":[1,1,-1],
                  "rotation":[0,0.7071067811865476,0,0.7071067811865476]}],
        "buffers":[{"uri":"data.bin","byteLength":162}],
        "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},
                       {"buffer":0,"byteOffset":36,"byteLength":36},
                       {"buffer":0,"byteOffset":72,"byteLength":48},
                       {"buffer":0,"byteOffset":120,"byteLength":24},
                       {"buffer":0,"byteOffset":144,"byteLength":12},
                       {"buffer":0,"byteOffset":156,"byteLength":6}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",
                       "min":[0,0,-1],"max":[1,0,0]},
                     {"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},
                     {"bufferView":2,"componentType":5126,"count":3,"type":"VEC4"},
                     {"bufferView":3,"componentType":5126,"count":3,"type":"VEC2"},
                     {"bufferView":4,"componentType":5121,"normalized":true,"count":3,"type":"VEC4"},
                     {"bufferView":5,"componentType":5123,"count":3,"type":"SCALAR"}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TANGENT":2,
                        "TEXCOORD_0":3,"TEXCOORD_1":3,"COLOR_0":4},"indices":5,"material":0}]}],
        "materials":[{"name":"Bark"}]
    })");
    const auto primitive = doc["meshes"][0]["primitives"][0];
    doc["meshes"][0]["primitives"].push_back(primitive);
    Text(root / "assets/root.gltf", doc.dump());
    auto duplicate = doc;
    duplicate["nodes"].push_back(duplicate["nodes"][2]);
    duplicate["nodes"][1]["children"].push_back(3);
    Text(root / "assets/duplicate.gltf", duplicate.dump());
    auto shortView = doc;
    shortView["bufferViews"][0]["byteLength"] = 12;
    Text(root / "assets/short.gltf", shortView.dump());

    doc["nodes"] = Json::parse(R"([{"mesh":0}])");
    doc["meshes"][0]["primitives"].erase(1);
    Text(root / "assets/far.gltf", doc.dump());
    doc["meshes"][0]["primitives"][0].erase("indices");
    doc["materials"][0].update(Json{{"alphaMode","MASK"},{"alphaCutoff",0.6},{"doubleSided",true}});
    Text(root / "assets/card.gltf", doc.dump());
    doc["meshes"][0]["primitives"][0] = primitive;
    doc["materials"][0] = Json{{"name","Branch"}};
    doc["nodes"] = Json::parse(R"([{"mesh":0,"children":[1]},
        {"name":"socket_leaf_tip","translation":[0,0,-1]}])");
    Glb(root / "assets/limb.glb", doc, buffer);
    Text(root / "species.tree", TreeJson);
    Text(root / "project.crescendo", "[Project]\nname = \"Grove regression\"\n");
}

bool Near(glm::dvec3 actual, glm::dvec3 expected) {
    return glm::length(actual - expected) < 1e-6;
}

bool Same(const PreparedSpecies& a, const PreparedSpecies& b) {
    if (a.variants.size() != b.variants.size()) return false;
    for (std::size_t v = 0; v < a.variants.size(); ++v) {
        const auto& x = a.variants[v];
        const auto& y = b.variants[v];
        if (x.placements.size() != y.placements.size() || x.lods.size() != y.lods.size()) return false;
        for (std::size_t i = 0; i < x.placements.size(); ++i) {
            const auto& p = x.placements[i];
            const auto& q = y.placements[i];
            if (p.part != q.part || p.parent != q.parent || p.partToTree != q.partToTree) return false;
        }
        for (std::size_t l = 0; l < x.lods.size(); ++l) {
            const auto& p = x.lods[l];
            const auto& q = y.lods[l];
            if (p.bounds.min != q.bounds.min || p.bounds.max != q.bounds.max || p.meshes.size() != q.meshes.size()) return false;
            for (std::size_t m = 0; m < p.meshes.size(); ++m) {
                const auto& r = p.meshes[m];
                const auto& s = q.meshes[m];
                if (r.materialSource != s.materialSource || r.indices != s.indices || r.vertices.size() != s.vertices.size()) return false;
                for (std::size_t k = 0; k < r.vertices.size(); ++k) {
                    const auto& u = r.vertices[k];
                    const auto& w = s.vertices[k];
                    if (u.position != w.position || u.normal != w.normal || u.tangent != w.tangent ||
                        u.color != w.color || u.uv0 != w.uv0 || u.uv1 != w.uv1) return false;
                }
            }
        }
    }
    return true;
}

void Reject(Json bad, const std::string& field) {
    const auto parsed = TreeAsset::Parse(bad.dump());
    Require(!parsed && parsed.error.find(field) != std::string::npos, "expected error for " + field + ": " + parsed.error);
}

void CheckAsset(const fs::path& root) {
    const auto input = TreeAsset::Load("species.tree");
    Require(bool(input), input.error);
    Require(input.asset->seed == UINT64_MAX && input.asset->collision && input.asset->collision->height == 3.0,
            "species load lost its uint64 seed or capsule recipe");
    std::string error;
    Require(input.asset->Save("roundtrip.tree", &error), error);
    const auto loaded = TreeAsset::Load("project://roundtrip.tree");
    Require(input.asset->castShadows == false, ".tree cast_shadows flag was not parsed");
    Require(loaded && loaded.asset->castShadows == false &&
                    Json::parse(loaded.asset->ToJson()) == Json::parse(input.asset->ToJson()),
            "species save/reload changed authoring data");

    const Json good = Json::parse(TreeJson);
    auto bad = good;
    bad["schema_version"] = 2;
    Reject(bad, "schema_version");
    bad = good;
    bad["seed"] = -1;
    Reject(bad, "seed");
    bad = good;
    bad["parts"][0]["lods"][0] = "../outside.glb";
    Reject(bad, "lods");
    bad = good;
    bad["parts"][0]["attachments"][1]["id"] = "socket_branch";
    Reject(bad, "attachments");
    bad = good;
    bad["parts"][1]["attachments"][0]["part"] = "trunk";
    Reject(bad, "attachments");
    bad = good;
    bad["parts"][0]["attachments"][1]["placement"]["count"] = {32,32};
    auto& limb = bad["parts"][1]["attachments"][0];
    limb.erase("socket");
    limb["placement"] = {{"count", {32,32}}, {"distance", {0,1}}, {"tilt_degrees", {0,20}}};
    Reject(bad, "parts");
    bad = good;
    bad["collision"]["height"] = 0.1;
    Reject(bad, "collision");
    const auto duplicate = TreeAsset::Parse(R"({"schema_version":1,"schema_version":2})");
    Require(!duplicate && duplicate.error.find("schema_version") != std::string::npos &&
            duplicate.error.find("duplicate") != std::string::npos, "duplicate versions must not silently override a field");
    const auto nested = TreeAsset::Parse(std::string(20, '[') + std::string(20, ']'));
    Require(!nested && nested.error.find("nesting") != std::string::npos, "deep JSON must stop before building an unbounded DOM");

    Text(root / "oversized.tree", std::string(MaxTreeFileBytes + 1, ' '));
    const auto tooLarge = TreeAsset::Load("oversized.tree");
    Require(!tooLarge && !tooLarge.error.empty(), "oversized files should fail before parsing");
    bad = good;
    bad["parts"][0]["lods"][0] = "assets/missing.gltf";
    Text(root / "missing.tree", bad.dump());
    const auto missing = TreeAsset::Load("missing.tree");
    Require(!missing && missing.error.find("missing.gltf") != std::string::npos, "missing model must identify the dependency");
}

void CheckPreparation() {
    const auto loaded = TreeAsset::Load("species.tree");
    Require(bool(loaded), loaded.error);
    const auto& asset = *loaded.asset;
    const auto baked = Prepare(asset);
    Require(bool(baked), baked.error);
    const auto& species = *baked.species;
    Require(species.generatorVersion == TreeGeneratorVersion && species.id == "test_oak" &&
            species.collision && species.collision->radius == 0.25 && species.variants.size() == 3,
            "prepared library lost species metadata, collision recipe or finite variants");
    const auto& a = species.variants.front();
    Require(a.placements.size() == 7 && a.lods.size() == 2, "expected root, three limbs and three cards in both tiers");
    auto trunk = std::find_if(species.parts.begin(), species.parts.end(), [](const auto& part) { return part.id == "trunk"; });
    Require(trunk != species.parts.end() && trunk->sockets.size() == 1 && trunk->sockets.front().name == "socket_branch_a" &&
            Near(glm::dvec3(trunk->sockets.front().socketToPart[3]), {3,5,4}), "named nested Empty did not retain the engine-space frame");
    const auto& socketLimb = a.placements[5]; // Stable rule order: procedural_limbs, then socket_branch.
    const auto& socketCard = a.placements[6];
    Require(socketLimb.parent == 0 && species.parts[socketLimb.part].id == "limb" &&
            Near(glm::dvec3(socketLimb.partToTree[3]), {3,5,4}) && Near(glm::dvec3(socketLimb.partToTree[0]), {0,1,0}) &&
            socketCard.parent == 5 && Near(glm::dvec3(socketCard.partToTree[3]), {2,5,4}),
            "named attachment did not carry socket rotation into a nested child");
    Require(a.placements[1].partToTree != species.variants[1].placements[1].partToTree,
            "different variants produced identical procedural placement");
    const auto& lod0 = a.lods[0];
    const auto& lod1 = a.lods[1];
    Require(lod0.preview.size() == 8 && lod1.preview.size() == 7 && lod0.meshes.size() == 3 && lod1.meshes.size() == 3,
            "material batching, LOD substitution or last-tier fallback is incorrect");
    const auto& merged = lod0.meshes.front();
    Require(merged.vertices.size() == 6 && merged.indices == std::vector<uint32_t>{0,1,2,3,4,5}, "material merge did not rebase indices");
    const auto& vertex = merged.vertices[1];
    Require(Near(vertex.position, {1,0,0}) && Near(vertex.normal, {0,0,1}) &&
            vertex.tangent.w == -1.0f && vertex.uv0 == glm::vec2(1,0) && vertex.uv0 == vertex.uv1 &&
            std::abs(vertex.color.a - 64.0f / 255.0f) < 1e-6f && lod0.bounds.max.z >= 4.0f,
            "bake dropped source attributes, basis or transformed bounds");

    auto reordered = asset;
    std::reverse(reordered.parts.begin(), reordered.parts.end());
    for (auto& part : reordered.parts) std::reverse(part.attachments.begin(), part.attachments.end());
    const auto replay = Prepare(reordered);
    Require(replay && Same(species, *replay.species), "reordering declarations changed deterministic geometry");
    --reordered.seed;
    const auto changed = Prepare(reordered);
    Require(changed && !Same(species, *changed.species) &&
            changed.species->variants[0].placements[5].partToTree == socketLimb.partToTree,
            "seed change failed to vary procedural placement or moved a fixed socket");

    auto broken = asset;
    auto& part = *std::find_if(broken.parts.begin(), broken.parts.end(), [](const auto& p) { return p.id == "trunk"; });
    auto& socketRule = *std::find_if(part.attachments.begin(), part.attachments.end(), [](const auto& r) { return !r.socket.empty(); });
    socketRule.socket = "socket_absent";
    auto rejected = Prepare(broken);
    Require(!rejected && rejected.error.find("socket_absent") != std::string::npos, "unknown socket must not yield a partial tree");
    socketRule.socket = "socket_branch_a";
    part.lods.front() = "assets/duplicate.gltf";
    rejected = Prepare(broken);
    Require(!rejected && rejected.error.find("socket_branch_a") != std::string::npos, "duplicate nested socket names must be rejected");
    part.lods.front() = "assets/short.gltf";
    rejected = Prepare(broken);
    Require(!rejected && rejected.error.find("lods[0]") != std::string::npos, "short geometry accessor must fail preparation");
}

struct Scratch {
    fs::path root = fs::temp_directory_path() / ("crescendo-grove-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ~Scratch() {
        VirtualFileSystem::Get().ClearProjectRoot();
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};
} // namespace

int main(int argc, char** argv) try {
    if (argc == 3 && std::string_view(argv[1]) == "--fixture") {
        WriteFixture(argv[2]);
        return 0;
    }
    Scratch scratch;
    WriteFixture(scratch.root);
    VirtualFileSystem::Get().SetProjectRoot(scratch.root.string());
    CheckAsset(scratch.root);
    CheckPreparation();
    std::cout << "Grove schema, glTF/GLB sockets, and deterministic preparation passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "Grove regression failed: " << error.what() << '\n';
    return 1;
}

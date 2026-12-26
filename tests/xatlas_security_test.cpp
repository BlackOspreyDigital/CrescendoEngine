// Phase 5 xatlas security/regression tests: public xatlas API plus Crescendo's
// glTF GenerateLightmapUVs integration.

#include "deps/xatlas.h"

#ifdef CRESCENDO_XATLAS_TEST_WITH_ASSET_LOADER
#include "modules/gltf/AssetLoader.hpp"
#include <crescendo/Vertex.hpp>
#endif

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << "\n";
    } else {
        std::cout << "PASS: " << message << "\n";
    }
}

struct P3 {
    float x;
    float y;
    float z;
};

std::vector<P3> quadPositions() {
    return {
        {0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
        {0.0f, 1.0f, 0.0f},
    };
}

std::vector<uint32_t> quadIndices() {
    return {0, 1, 2, 0, 2, 3};
}

std::vector<P3> cubePositions() {
    return {
        {-0.5f, -0.5f, -0.5f}, {0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, -0.5f}, {-0.5f, 0.5f, -0.5f},
        {-0.5f, -0.5f,  0.5f}, {0.5f, -0.5f,  0.5f}, {0.5f, 0.5f,  0.5f}, {-0.5f, 0.5f,  0.5f},
    };
}

std::vector<uint32_t> cubeIndices() {
    return {
        0, 2, 1, 0, 3, 2, // back
        4, 5, 6, 4, 6, 7, // front
        0, 1, 5, 0, 5, 4, // bottom
        3, 7, 6, 3, 6, 2, // top
        0, 4, 7, 0, 7, 3, // left
        1, 2, 6, 1, 6, 5, // right
    };
}

xatlas::MeshDecl makeDecl(const std::vector<P3>& positions, const std::vector<uint32_t>& indices) {
    xatlas::MeshDecl decl;
    decl.vertexCount = static_cast<uint32_t>(positions.size());
    decl.vertexPositionData = positions.empty() ? nullptr : positions.data();
    decl.vertexPositionStride = sizeof(P3);
    decl.indexCount = static_cast<uint32_t>(indices.size());
    decl.indexData = indices.empty() ? nullptr : indices.data();
    decl.indexFormat = xatlas::IndexFormat::UInt32;
    return decl;
}

bool validateAtlasOutput(const xatlas::Atlas* atlas, uint32_t inputVertexCount,
                         uint32_t expectedIndexCount, const std::string& label) {
    if (!atlas) {
        expect(false, label + ": atlas exists");
        return false;
    }
    expect(atlas->meshCount == 1 && atlas->meshes != nullptr, label + ": one output mesh");
    if (atlas->meshCount != 1 || atlas->meshes == nullptr) return false;
    const xatlas::Mesh& mesh = atlas->meshes[0];
    expect(atlas->width > 0 && atlas->height > 0, label + ": positive atlas dimensions");
    expect(mesh.vertexCount > 0 && mesh.vertexArray != nullptr, label + ": output vertices present");
    expect(mesh.indexCount > 0 && mesh.indexArray != nullptr, label + ": output indices present");
    if (expectedIndexCount != 0) {
        expect(mesh.indexCount == expectedIndexCount, label + ": output index count preserved");
    }
    bool valid = true;
    for (uint32_t i = 0; i < mesh.indexCount; ++i) {
        if (mesh.indexArray[i] >= mesh.vertexCount) {
            valid = false;
            break;
        }
    }
    expect(valid, label + ": output indices reference output vertices");
    bool uvOk = true;
    for (uint32_t i = 0; i < mesh.vertexCount; ++i) {
        const xatlas::Vertex& v = mesh.vertexArray[i];
        if (v.xref >= inputVertexCount || !std::isfinite(v.uv[0]) || !std::isfinite(v.uv[1]) ||
            v.uv[0] < -1e-3f || v.uv[1] < -1e-3f ||
            v.uv[0] > static_cast<float>(atlas->width) + 1e-2f ||
            v.uv[1] > static_cast<float>(atlas->height) + 1e-2f) {
            uvOk = false;
            break;
        }
    }
    expect(uvOk, label + ": output vertices have valid xrefs and finite in-range UVs");
    return valid && uvOk;
}

void test_valid_meshes() {
    {
        const auto positions = quadPositions();
        const auto indices = quadIndices();
        xatlas::Atlas* atlas = xatlas::Create();
        expect(atlas != nullptr, "quad: atlas creation");
        const xatlas::AddMeshError error =
            xatlas::AddMesh(atlas, makeDecl(positions, indices), 1);
        expect(error == xatlas::AddMeshError::Success, "quad: AddMesh succeeds");
        xatlas::Generate(atlas);
        validateAtlasOutput(atlas, static_cast<uint32_t>(positions.size()),
                            static_cast<uint32_t>(indices.size()), "quad");
        xatlas::Destroy(atlas);
    }
    {
        const auto positions = cubePositions();
        const auto indices = cubeIndices();
        xatlas::Atlas* atlas = xatlas::Create();
        const xatlas::AddMeshError error =
            xatlas::AddMesh(atlas, makeDecl(positions, indices), 1);
        expect(error == xatlas::AddMeshError::Success, "cube: AddMesh succeeds");
        xatlas::Generate(atlas);
        validateAtlasOutput(atlas, static_cast<uint32_t>(positions.size()),
                            static_cast<uint32_t>(indices.size()), "cube");
        xatlas::Destroy(atlas);
    }

    // Fixed-resolution packing with debug image generation.
    {
        const auto positions = quadPositions();
        const auto indices = quadIndices();
        xatlas::Atlas* atlas = xatlas::Create();
        expect(xatlas::AddMesh(atlas, makeDecl(positions, indices), 1) == xatlas::AddMeshError::Success,
               "fixed-resolution: AddMesh succeeds");
        xatlas::ComputeCharts(atlas);
        xatlas::PackOptions options;
        options.resolution = 256;
        options.texelsPerUnit = 1.0f;
        options.createImage = true;
        xatlas::PackCharts(atlas, options);
        expect(atlas->width > 0 && atlas->height > 0 && atlas->width <= 256 && atlas->height <= 256,
               "fixed-resolution: atlas packed within requested resolution");
        expect(atlas->image != nullptr, "fixed-resolution: atlas image created");
        validateAtlasOutput(atlas, static_cast<uint32_t>(positions.size()),
                            static_cast<uint32_t>(indices.size()), "fixed-resolution");
        xatlas::Destroy(atlas);
    }

    // Padding, bilinear expansion, rotation, and debug image copy.
    {
        const auto positions = quadPositions();
        const auto indices = quadIndices();
        xatlas::Atlas* atlas = xatlas::Create();
        expect(xatlas::AddMesh(atlas, makeDecl(positions, indices), 1) == xatlas::AddMeshError::Success,
               "padded-rotated: AddMesh succeeds");
        xatlas::ComputeCharts(atlas);
        xatlas::PackOptions options;
        options.resolution = 128;
        options.texelsPerUnit = 16.0f;
        options.padding = 4;
        options.bilinear = true;
        options.rotateCharts = true;
        options.createImage = true;
        xatlas::PackCharts(atlas, options);
        expect(atlas->width > 0 && atlas->height > 0 && atlas->width <= 136 && atlas->height <= 136,
               "padded-rotated: atlas packed within resolution plus padding");
        bool chartPixels = false;
        if (atlas->image) {
            const size_t pixelCount = static_cast<size_t>(atlas->width) * atlas->height * atlas->atlasCount;
            for (size_t i = 0; i < pixelCount && !chartPixels; ++i)
                chartPixels = (atlas->image[i] & xatlas::kImageHasChartIndexBit) != 0;
        }
        expect(chartPixels, "padded-rotated: atlas image contains chart pixels");
        validateAtlasOutput(atlas, static_cast<uint32_t>(positions.size()),
                            static_cast<uint32_t>(indices.size()), "padded-rotated");
        xatlas::Destroy(atlas);
    }
}

void test_degenerate_and_empty_meshes() {
    // Collinear triangle: valid indices, all faces degenerate.
    {
        const std::vector<P3> positions = {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f}};
        const std::vector<uint32_t> indices = {0, 1, 2};
        xatlas::Atlas* atlas = xatlas::Create();
        expect(xatlas::AddMesh(atlas, makeDecl(positions, indices), 1) == xatlas::AddMeshError::Success,
               "degenerate: AddMesh succeeds");
        xatlas::Generate(atlas);
        expect(atlas->width == 0 || atlas->height == 0,
               "degenerate: no usable atlas dimensions are reported");
        if (atlas->meshCount > 0 && atlas->meshes != nullptr) {
            const xatlas::Mesh& mesh = atlas->meshes[0];
            expect(mesh.indexCount == 0 || (mesh.indexArray != nullptr && mesh.vertexArray != nullptr),
                   "degenerate: emitted output arrays are valid");
        }
        xatlas::Destroy(atlas);
    }

    // Duplicate-index triangle: ignored degenerate face.
    {
        const std::vector<P3> positions = {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 0.0f}};
        const std::vector<uint32_t> indices = {0, 0, 1};
        xatlas::Atlas* atlas = xatlas::Create();
        expect(xatlas::AddMesh(atlas, makeDecl(positions, indices), 1) == xatlas::AddMeshError::Success,
               "duplicate-index: AddMesh succeeds");
        xatlas::Generate(atlas);
        expect(atlas->width == 0 || atlas->height == 0,
               "duplicate-index: no usable atlas dimensions are reported");
        if (atlas->meshCount > 0 && atlas->meshes != nullptr) {
            const xatlas::Mesh& mesh = atlas->meshes[0];
            expect(mesh.indexCount == 0 || (mesh.indexArray != nullptr && mesh.vertexArray != nullptr),
                   "duplicate-index: emitted output arrays are valid");
        }
        xatlas::Destroy(atlas);
    }

    // Empty mesh.
    {
        xatlas::Atlas* atlas = xatlas::Create();
        const xatlas::MeshDecl decl;
        const xatlas::AddMeshError error = xatlas::AddMesh(atlas, decl, 1);
        expect(error == xatlas::AddMeshError::Success, "empty: AddMesh succeeds");
        if (error == xatlas::AddMeshError::Success)
            xatlas::Generate(atlas);
        if (atlas->meshCount > 0 && atlas->meshes != nullptr) {
            const xatlas::Mesh& mesh = atlas->meshes[0];
            expect(mesh.indexCount == 0 && mesh.vertexCount == 0,
                   "empty: output mesh has no vertices or indices");
        }
        xatlas::Destroy(atlas);
    }
}

void test_invalid_geometry() {
    const auto positions = quadPositions();
    const auto indices = quadIndices();

    {
        xatlas::Atlas* atlas = xatlas::Create();
        const std::vector<uint32_t> bad = {0, 1, 99};
        expect(xatlas::AddMesh(atlas, makeDecl(positions, bad), 1) == xatlas::AddMeshError::IndexOutOfRange,
               "invalid index rejected with IndexOutOfRange");
        xatlas::Destroy(atlas);
    }
    {
        xatlas::Atlas* atlas = xatlas::Create();
        const std::vector<uint32_t> bad = {0, 1, 2, 3};
        expect(xatlas::AddMesh(atlas, makeDecl(positions, bad), 1) == xatlas::AddMeshError::InvalidIndexCount,
               "index count not divisible by three rejected");
        xatlas::Destroy(atlas);
    }
    {
        xatlas::Atlas* atlas = xatlas::Create();
        const std::vector<uint32_t> bad = {0, 1, 2};
        xatlas::MeshDecl decl = makeDecl(positions, bad);
        decl.indexOffset = -1;
        expect(xatlas::AddMesh(atlas, decl, 1) == xatlas::AddMeshError::IndexOutOfRange,
               "negative index offset wrap rejected");
        xatlas::Destroy(atlas);
    }
    {
        xatlas::Atlas* atlas = xatlas::Create();
        const std::vector<uint32_t> faces = {0, 1, 2};
        xatlas::MeshDecl decl = makeDecl(positions, faces);
        const uint8_t faceVertexCount = 2;
        decl.faceVertexCount = &faceVertexCount;
        decl.faceCount = 1;
        expect(xatlas::AddMesh(atlas, decl, 1) == xatlas::AddMeshError::InvalidFaceVertexCount,
               "polygon with fewer than three vertices rejected");
        xatlas::Destroy(atlas);
    }
    {
        xatlas::Atlas* atlas = xatlas::Create();
        const std::vector<uint32_t> faces = {0, 1, 2};
        xatlas::MeshDecl decl = makeDecl(positions, faces);
        const uint8_t faceVertexCount = 6;
        decl.faceVertexCount = &faceVertexCount;
        decl.faceCount = 1;
        expect(xatlas::AddMesh(atlas, decl, 1) == xatlas::AddMeshError::InvalidIndexCount,
               "polygon vertex total exceeding indexCount rejected");
        xatlas::Destroy(atlas);
    }
    {
        xatlas::Atlas* atlas = xatlas::Create();
        xatlas::MeshDecl decl = makeDecl(positions, indices);
        decl.vertexPositionData = nullptr;
        expect(xatlas::AddMesh(atlas, decl, 1) == xatlas::AddMeshError::Error,
               "null position data rejected");
        xatlas::Destroy(atlas);
    }
    {
        xatlas::Atlas* atlas = xatlas::Create();
        xatlas::MeshDecl decl = makeDecl(positions, indices);
        decl.indexData = nullptr;
        expect(xatlas::AddMesh(atlas, decl, 1) == xatlas::AddMeshError::Error,
               "null index data rejected");
        xatlas::Destroy(atlas);
    }
    {
        xatlas::Atlas* atlas = xatlas::Create();
        const std::vector<P3> tri = {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 0.0f}};
        xatlas::MeshDecl decl;
        decl.vertexCount = 3;
        decl.vertexPositionData = tri.data();
        decl.vertexPositionStride = sizeof(P3);
        decl.indexCount = 0;
        decl.indexData = nullptr;
        const uint8_t faceVertexCount = 6;
        decl.faceVertexCount = &faceVertexCount;
        decl.faceCount = 1;
        expect(xatlas::AddMesh(atlas, decl, 1) == xatlas::AddMeshError::IndexOutOfRange,
               "non-indexed polygon generating out-of-range vertex indices rejected");
        xatlas::Destroy(atlas);
    }
}

// Faults are scoped to the caller thread; async workers keep their normal allocator.
thread_local size_t g_allocationLimit = std::numeric_limits<size_t>::max();
thread_local size_t g_allocationRequests = 0;
thread_local size_t g_failAllocation = 0;

void* limitedRealloc(void* ptr, size_t size) {
    ++g_allocationRequests;
    if (size > g_allocationLimit || g_allocationRequests == g_failAllocation)
        return nullptr;
    return std::realloc(ptr, size);
}

void limitedFree(void* ptr) {
    std::free(ptr);
}

void restoreUnlimitedAllocator() {
    g_allocationLimit = std::numeric_limits<size_t>::max();
    g_allocationRequests = 0;
    g_failAllocation = 0;
}

using AtlasPtr = std::unique_ptr<xatlas::Atlas, decltype(&xatlas::Destroy)>;

void test_all_ignored_faces() {
    const std::vector<P3> positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    const std::vector<uint32_t> indices = {0, 1, 2};
    const bool ignored[] = {true};
    xatlas::MeshDecl decl = makeDecl(positions, indices);
    decl.faceIgnoreData = ignored;
    AtlasPtr atlas(xatlas::Create(), xatlas::Destroy);
    if (!atlas || xatlas::AddMesh(atlas.get(), decl) != xatlas::AddMeshError::Success) {
        expect(false, "all-ignored faces: submit valid ignored triangle");
        return;
    }
    xatlas::ComputeCharts(atlas.get());
    for (const bool createImage : {false, true}) {
        xatlas::PackOptions options;
        options.createImage = createImage;
        xatlas::PackCharts(atlas.get(), options);
        const std::string label = createImage ? "all-ignored faces with image requested" : "all-ignored faces without image";
        expect(atlas->atlasCount == 0 && atlas->chartCount == 0 && !atlas->image, label + ": no atlas tiles needed");
        const xatlas::Mesh* mesh = atlas->meshCount == 1 ? atlas->meshes : nullptr;
        if (!mesh || mesh->indexCount != indices.size() || !mesh->indexArray ||
            mesh->vertexCount != positions.size() || !mesh->vertexArray) {
            expect(false, label + ": triangle retained in output");
            continue;
        }
        bool preserved = true;
        for (size_t i = 0; i < indices.size(); ++i) {
            const uint32_t vertexIndex = mesh->indexArray[i];
            if (vertexIndex >= mesh->vertexCount) {
                preserved = false;
                break;
            }
            const xatlas::Vertex& vertex = mesh->vertexArray[vertexIndex];
            preserved = preserved && vertex.xref == indices[i] && vertex.atlasIndex == -1 &&
                        vertex.chartIndex == -1 && vertex.uv[0] == 0.0f && vertex.uv[1] == 0.0f;
        }
        expect(preserved, label + ": triangle winding, xrefs, and uncharted UVs preserved");
    }
}

void test_add_mesh_allocation_rollback() {
    const auto positions = quadPositions();
    const auto indices = quadIndices();
    const auto decl = makeDecl(positions, indices);
    size_t requests = 0;
    {
        AtlasPtr atlas(xatlas::Create(), xatlas::Destroy);
        if (!atlas || xatlas::AddMesh(atlas.get(), decl, 2) != xatlas::AddMeshError::Success) {
            expect(false, "mesh rollback: submit first reference mesh");
            return;
        }
        g_allocationRequests = 0;
        const auto result = xatlas::AddMesh(atlas.get(), decl, 2);
        requests = g_allocationRequests;
        if (result != xatlas::AddMeshError::Success || requests < 4) {
            expect(false, "mesh rollback: measure allocation sequence for second submission");
            return;
        }
    }

    // The second submission grows both context lists, the parameterizer list, then
    // the active task queue. Calibrate against the public allocator on this build.
    const char* stages[] = {"context mesh list", "context polygon list", "parameterizer mesh list", "task queue"};
    for (size_t stage = 0; stage < 4; ++stage) {
        const std::string label = std::string("mesh rollback at ") + stages[stage];
        AtlasPtr atlas(xatlas::Create(), xatlas::Destroy);
        if (!atlas || xatlas::AddMesh(atlas.get(), decl, 2) != xatlas::AddMeshError::Success) {
            expect(false, label + ": submit first mesh");
            return;
        }
        g_allocationRequests = 0;
        g_failAllocation = requests - 3 + stage;
        const auto denied = xatlas::AddMesh(atlas.get(), decl, 2);
        const bool injected = g_allocationRequests >= g_failAllocation;
        restoreUnlimitedAllocator();
        expect(injected && denied == xatlas::AddMeshError::Error, label + ": second submission rejected at injected failure");

        // A failed submission must not poison future use or leave a hidden mesh.
        const auto retry = xatlas::AddMesh(atlas.get(), decl, 2);
        expect(retry == xatlas::AddMeshError::Success, label + ": retry on same atlas succeeds");
        if (retry != xatlas::AddMeshError::Success)
            continue;
        xatlas::Generate(atlas.get());
        bool complete = atlas->width > 0 && atlas->height > 0 && atlas->meshCount == 2 && atlas->meshes;
        if (complete) {
            for (uint32_t i = 0; i < atlas->meshCount; ++i) {
                const auto& mesh = atlas->meshes[i];
                complete = complete && mesh.indexCount == indices.size() && mesh.indexArray &&
                           mesh.vertexCount == positions.size() && mesh.vertexArray;
            }
        }
        expect(complete, label + ": exactly the two accepted meshes are charted");
    }
}

bool failOutputAllocation(xatlas::ProgressCategory category, int progress, void* userData) {
    if (category == xatlas::ProgressCategory::BuildOutputMeshes && progress == 0) {
        g_allocationRequests = 0;
        g_failAllocation = *static_cast<const size_t*>(userData);
    }
    return true;
}

void test_pack_allocation_rollback() {
    const auto positions = quadPositions();
    const auto indices = quadIndices();
    AtlasPtr atlas(xatlas::Create(), xatlas::Destroy);
    if (!atlas || xatlas::AddMesh(atlas.get(), makeDecl(positions, indices)) != xatlas::AddMeshError::Success) {
        expect(false, "pack rollback: submit valid quad");
        return;
    }
    xatlas::ComputeCharts(atlas.get());
    xatlas::PackOptions options;
    options.createImage = true;
    const char* stages[] = {"meshes", "vertices", "indices", "charts", "chart faces"};
    xatlas::PackCharts(atlas.get(), options);
    for (size_t ordinal = 1; ordinal <= 5; ++ordinal) {
        const std::string label = std::string("pack rollback at ") + stages[ordinal - 1];
        xatlas::SetProgressCallback(atlas.get(), failOutputAllocation, &ordinal);
        xatlas::PackCharts(atlas.get(), options);
        const bool injected = g_failAllocation == ordinal && g_allocationRequests >= ordinal;
        restoreUnlimitedAllocator();
        xatlas::SetProgressCallback(atlas.get(), nullptr);
        expect(injected && !atlas->atlasCount && !atlas->chartCount && !atlas->meshCount &&
               !atlas->width && !atlas->height && atlas->texelsPerUnit == 0.0f &&
               !atlas->meshes && !atlas->utilization && !atlas->image, label + ": no partial result published");
        xatlas::PackCharts(atlas.get(), options);
        const xatlas::Mesh* mesh = atlas->meshCount == 1 ? atlas->meshes : nullptr;
        expect(atlas->atlasCount > 0 && atlas->image && atlas->utilization &&
               mesh && mesh->indexCount == indices.size() && mesh->indexArray &&
               mesh->chartCount == 1 && mesh->chartArray && mesh->chartArray[0].faceCount == 2 &&
               mesh->chartArray[0].faceArray, label + ": same atlas repacks with complete output");
    }
}

void test_allocation_boundaries() {
    xatlas::SetAlloc(limitedRealloc, limitedFree);

    // Failure at the first AddMesh allocation.
    {
        xatlas::Atlas* atlas = xatlas::Create();
        const auto positions = quadPositions();
        const auto indices = quadIndices();
        g_allocationLimit = 0;
        g_allocationRequests = 0;
        const xatlas::AddMeshError error = xatlas::AddMesh(atlas, makeDecl(positions, indices), 1);
        const size_t allocationRequests = g_allocationRequests;
        restoreUnlimitedAllocator();
        expect(error == xatlas::AddMeshError::Error, "first AddMesh allocation failure rejected");
        expect(allocationRequests > 0, "allocation boundary check observed an allocation request");
        expect(atlas->meshCount == 0, "failed AddMesh leaves no partial mesh");
        xatlas::Destroy(atlas);
    }

    // Failure while reserving Mesh storage for a moderate but limited mesh.
    {
        xatlas::Atlas* atlas = xatlas::Create();
        const P3 single = {0.0f, 0.0f, 0.0f};
        xatlas::MeshDecl decl;
        decl.vertexCount = 1002;
        decl.vertexPositionData = &single;
        decl.vertexPositionStride = sizeof(P3);
        decl.indexCount = 0;
        decl.indexData = nullptr;
        g_allocationLimit = 4096;
        const xatlas::AddMeshError error = xatlas::AddMesh(atlas, decl, 1);
        restoreUnlimitedAllocator();
        expect(error == xatlas::AddMeshError::Error, "mesh storage allocation failure rejected");
        expect(atlas->meshCount == 0, "mesh storage failure leaves no partial mesh");
        xatlas::Destroy(atlas);
    }

    // Oversized vertex count: must fail allocation/validation without reading the
    // caller's pointer or iterating billions of vertices.
    {
        xatlas::Atlas* atlas = xatlas::Create();
        const P3 single = {0.0f, 0.0f, 0.0f};
        xatlas::MeshDecl decl;
        decl.vertexCount = 0xFFFFFFFFu;
        decl.vertexPositionData = &single;
        decl.vertexPositionStride = sizeof(P3);
        decl.indexCount = 0;
        decl.indexData = nullptr;
        g_allocationLimit = 1024 * 1024;
        const xatlas::AddMeshError error = xatlas::AddMesh(atlas, decl, 1);
        restoreUnlimitedAllocator();
        expect(error == xatlas::AddMeshError::Error, "oversized vertexCount rejected without overflow");
        expect(atlas->meshCount == 0, "oversized mesh leaves no partial mesh");
        xatlas::Destroy(atlas);
    }

    // Packing option boundary: resolution/padding overflow must fail cleanly.
    {
        const auto positions = quadPositions();
        const auto indices = quadIndices();
        xatlas::Atlas* atlas = xatlas::Create();
        expect(xatlas::AddMesh(atlas, makeDecl(positions, indices), 1) == xatlas::AddMeshError::Success,
               "pack-boundary: AddMesh succeeds");
        xatlas::ComputeCharts(atlas);
        xatlas::PackOptions options;
        options.resolution = 0xFFFFFFFFu;
        options.texelsPerUnit = 1.0f;
        xatlas::PackCharts(atlas, options);
        expect(atlas->width == 0 && atlas->height == 0,
               "packing resolution overflow fails gracefully with empty atlas dimensions");
        xatlas::Destroy(atlas);
    }
    {
        const auto positions = quadPositions();
        const auto indices = quadIndices();
        xatlas::Atlas* atlas = xatlas::Create();
        expect(xatlas::AddMesh(atlas, makeDecl(positions, indices), 1) == xatlas::AddMeshError::Success,
               "pack-padding-boundary: AddMesh succeeds");
        xatlas::ComputeCharts(atlas);
        xatlas::PackOptions options;
        options.resolution = 1;
        options.padding = 0xFFFFFFFFu;
        options.texelsPerUnit = 1.0f;
        xatlas::PackCharts(atlas, options);
        expect(atlas->width == 0 && atlas->height == 0,
               "packing padding overflow fails gracefully with empty atlas dimensions");
        xatlas::Destroy(atlas);
    }
    {
        const auto positions = quadPositions();
        const auto indices = quadIndices();
        xatlas::Atlas* atlas = xatlas::Create();
        expect(xatlas::AddMesh(atlas, makeDecl(positions, indices), 1) == xatlas::AddMeshError::Success,
               "pack-multiplication-boundary: AddMesh succeeds");
        xatlas::ComputeCharts(atlas);
        xatlas::PackOptions options;
        options.resolution = 1000000;
        options.texelsPerUnit = 1.0f;
        xatlas::PackCharts(atlas, options);
        expect(atlas->width == 0 && atlas->height == 0,
               "packing dimension multiplication overflow fails gracefully");
        xatlas::Destroy(atlas);
    }
}

#ifdef CRESCENDO_XATLAS_TEST_WITH_ASSET_LOADER
void test_gltf_lightmap_integration() {
    {
        std::vector<Vertex> vertices(4);
        const float positions[4][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
        for (int i = 0; i < 4; ++i) {
            vertices[i].pos = glm::vec3(positions[i][0], positions[i][1], positions[i][2]);
            vertices[i].normal = glm::vec3(0.0f, 0.0f, 1.0f);
            vertices[i].texCoord = glm::vec2(0.0f, 0.0f);
            vertices[i].lightmapUV = glm::vec2(0.0f, 0.0f);
        }
        std::vector<uint32_t> indices = {0, 1, 2, 0, 2, 3};
        const std::vector<Vertex> originalVertices = vertices;
        Crescendo::GenerateLightmapUVs(vertices, indices);
        expect(indices.size() == 6, "gltf lightmap: index count preserved for valid quad");
        expect(!vertices.empty(), "gltf lightmap: output vertices present for valid quad");
        bool indicesValid = true;
        for (uint32_t index : indices) {
            if (index >= vertices.size()) {
                indicesValid = false;
                break;
            }
        }
        expect(indicesValid, "gltf lightmap: output indices in range");
        bool uvValid = true;
        bool positionsPreserved = true;
        bool hasNonZeroUv = false;
        for (const Vertex& vertex : vertices) {
            hasNonZeroUv = hasNonZeroUv || vertex.lightmapUV.x != 0.0f || vertex.lightmapUV.y != 0.0f;
            if (!std::isfinite(vertex.lightmapUV.x) || !std::isfinite(vertex.lightmapUV.y) ||
                vertex.lightmapUV.x < -1e-4f || vertex.lightmapUV.y < -1e-4f ||
                vertex.lightmapUV.x > 1.0f + 1e-3f || vertex.lightmapUV.y > 1.0f + 1e-3f) {
                uvValid = false;
            }
            bool matched = false;
            for (const Vertex& original : originalVertices) {
                if (vertex.pos == original.pos) {
                    matched = true;
                    break;
                }
            }
            positionsPreserved = positionsPreserved && matched;
        }
        expect(uvValid, "gltf lightmap: lightmapUV values are normalized and finite");
        expect(positionsPreserved, "gltf lightmap: output positions come from source vertices");
        expect(hasNonZeroUv, "gltf lightmap: valid quad receives non-trivial lightmap UVs");
    }
    {
        std::vector<Vertex> emptyVertices;
        std::vector<uint32_t> emptyIndices;
        Crescendo::GenerateLightmapUVs(emptyVertices, emptyIndices);
        expect(emptyVertices.empty() && emptyIndices.empty(),
               "gltf lightmap: empty mesh fails gracefully without modification");
    }
    {
        std::vector<Vertex> vertices(3);
        for (int i = 0; i < 3; ++i)
            vertices[i].pos = glm::vec3(static_cast<float>(i), 0.0f, 0.0f);
        std::vector<uint32_t> indices = {0, 1, 2};
        const std::vector<Vertex> originalVertices = vertices;
        const std::vector<uint32_t> originalIndices = indices;
        Crescendo::GenerateLightmapUVs(vertices, indices);
        expect(vertices.size() == originalVertices.size() && indices == originalIndices,
               "gltf lightmap: degenerate mesh leaves input unchanged");
    }
    {
        std::vector<Vertex> vertices(4);
        const float positions[4][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
        for (int i = 0; i < 4; ++i)
            vertices[i].pos = glm::vec3(positions[i][0], positions[i][1], positions[i][2]);
        std::vector<uint32_t> indices = {0, 1, 99};
        const std::vector<Vertex> originalVertices = vertices;
        const std::vector<uint32_t> originalIndices = indices;
        Crescendo::GenerateLightmapUVs(vertices, indices);
        expect(vertices.size() == originalVertices.size() && indices == originalIndices,
               "gltf lightmap: invalid indices rejected without modifying input");
    }
}
#endif

} // namespace

int main() {
    test_valid_meshes();
    test_degenerate_and_empty_meshes();
    test_invalid_geometry();
    test_all_ignored_faces();
    test_allocation_boundaries();
    test_add_mesh_allocation_rollback();
    test_pack_allocation_rollback();
#ifdef CRESCENDO_XATLAS_TEST_WITH_ASSET_LOADER
    test_gltf_lightmap_integration();
#endif

    if (failures != 0) {
        std::cerr << failures << " xatlas security check(s) failed.\n";
        return 1;
    }
    std::cout << "All xatlas security checks passed.\n";
    return 0;
}

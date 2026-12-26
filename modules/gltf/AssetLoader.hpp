#pragma once
#include <crescendo/AssetLoader.hpp>

namespace Crescendo {
// Internal xatlas integration point, exposed for regression testing.
void GenerateLightmapUVs(std::vector<Vertex>& vertices, std::vector<uint32_t>& indices);
}

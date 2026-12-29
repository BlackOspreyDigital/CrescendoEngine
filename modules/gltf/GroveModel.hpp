#pragma once

#include <crescendo/Grove.hpp>
#include <map>

namespace Crescendo::Grove {

struct SourceGeometry {
    int mesh = -1;
    int primitive = -1;
    int material = -1;
    glm::vec4 baseColorFactor{1.0f};
    std::vector<MeshVertex> vertices;
    std::vector<uint32_t> indices;
};

struct SourceDraw {
    std::size_t geometry = 0;
    glm::dmat4 meshToPart{1.0}; // glTF local vertices -> engine-space part coordinates.
};

struct SourceModel {
    std::vector<SourceGeometry> geometry;
    std::vector<SourceDraw> draws;
    std::map<std::string, glm::dmat4> sockets; // Authored engine-space part frame -> socket frame transform.
};

struct SourceMaterialCapture {
    glm::vec4 baseColor{1.0f};
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba; // sRGB RGBA8 base-color texture, if authored.
};

bool LoadSourceModel(const std::string& canonicalPath, SourceModel& model, std::string& error);
bool LoadSourceMaterialCapture(const MeshReference& source, SourceMaterialCapture& capture, std::string& error);

} // namespace Crescendo::Grove

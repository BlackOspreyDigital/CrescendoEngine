#pragma once
#include <crescendo/Component.hpp>
#include <glm/glm.hpp>

namespace Crescendo {

    class MeshRendererComponent : public Component {
    public:
        std::string GetName() const override { return "Mesh Renderer"; }

        // glTF POSITION bounds, in the primitive's native vertex space.
        glm::vec3 meshMin{0.0f};
        glm::vec3 meshMax{0.0f};
    };
}
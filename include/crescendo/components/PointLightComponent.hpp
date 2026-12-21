#pragma once
#include <crescendo/Component.hpp>
#include <glm/glm.hpp>

namespace Crescendo {

    class PointLightComponent : public Component {
    public:
        glm::vec3 color = glm::vec3(1.0f, 0.4f, 0.1f);
        float intensity = 25.0f;
        float radius = 15.0f;

        std::string GetName() const override { return "Point Light"; }
    };
}
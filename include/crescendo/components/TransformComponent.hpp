#pragma once
#include <crescendo/Component.hpp>

namespace Crescendo {

    class TransformComponent : public Component {
    public:
        std::string GetName() const override { return "Transform"; }
    };
}
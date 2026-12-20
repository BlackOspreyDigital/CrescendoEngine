#pragma once

#include "deps/json/json.hpp"
#include <string>
#include <vector>

namespace Crescendo {
    class CBaseEntity;
    class IRenderer;

    bool WriteMaterial(nlohmann::json& record, const CBaseEntity& entity, std::string* error = nullptr);
    bool RestoreMaterial(const nlohmann::json& record, CBaseEntity& entity, IRenderer& renderer);

    namespace MaterialLibrary {
        std::vector<std::string> List(std::string& error);
        std::string Save(const std::string& name, const CBaseEntity& entity);
        std::string Apply(const std::string& name, CBaseEntity& entity, IRenderer& renderer);
    }
}

#pragma once

#include "deps/toml.hpp"
#include <string>
#include <string_view>

namespace Crescendo::ConfigManagerDetail {
    inline constexpr std::string_view projectConfigUri = "project://project.crescendo";
    toml::table readProjectConfig(const std::string& projectRoot);
}

#pragma once

#include <imgui.h>

namespace SpectraLauncher {

struct LauncherPalette {
    ImVec4 background;
    ImVec4 panel;
    ImVec4 raised;
    ImVec4 border;
    ImVec4 primaryText;
    ImVec4 secondaryText;
    ImVec4 accent;
    ImVec4 accentDim;
    ImVec4 warning;
    ImVec4 success;
    ImVec4 error;
};

const LauncherPalette& Palette();
void ApplyTheme();

} // namespace SpectraLauncher

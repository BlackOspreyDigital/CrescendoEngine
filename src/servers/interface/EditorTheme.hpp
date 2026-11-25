#pragma once

#include <imgui.h>

namespace Crescendo {

    enum class EditorTheme {
        Classic,
        Phosphor
    };

    struct EditorThemePalette {
        ImVec4 background;
        ImVec4 panelBackground;
        ImVec4 raisedSurface;
        ImVec4 border;
        ImVec4 primaryText;
        ImVec4 secondaryText;
        ImVec4 selected;
        ImVec4 hovered;
        ImVec4 warning;
        ImVec4 success;
    };

    class EditorThemeSystem {
    public:
        static void Apply(EditorTheme theme);
        static const EditorThemePalette& GetPalette(EditorTheme theme);
        static const char* GetName(EditorTheme theme);
    };

}

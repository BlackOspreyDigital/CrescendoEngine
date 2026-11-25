#include "servers/interface/EditorTheme.hpp"

namespace Crescendo {
namespace {

    ImVec4 WithAlpha(ImVec4 color, float alpha) {
        color.w = alpha;
        return color;
    }

    const EditorThemePalette kClassicPalette = {
        ImVec4(0.10f, 0.10f, 0.11f, 1.00f),
        ImVec4(0.10f, 0.10f, 0.11f, 1.00f),
        ImVec4(0.15f, 0.15f, 0.16f, 1.00f),
        ImVec4(0.15f, 0.15f, 0.16f, 1.00f),
        ImVec4(1.00f, 0.65f, 0.00f, 1.00f),
        ImVec4(0.60f, 0.60f, 0.62f, 1.00f),
        ImVec4(1.00f, 0.65f, 0.00f, 1.00f),
        ImVec4(1.00f, 0.80f, 0.30f, 1.00f),
        ImVec4(1.00f, 0.40f, 0.40f, 1.00f),
        ImVec4(0.20f, 1.00f, 0.20f, 1.00f)
    };

    const EditorThemePalette kPhosphorPalette = {
        ImVec4(0.0471f, 0.0510f, 0.0549f, 1.00f), // #0C0D0E
        ImVec4(0.0745f, 0.0706f, 0.0588f, 1.00f), // #13120F
        ImVec4(0.1137f, 0.0980f, 0.0706f, 1.00f), // #1D1912
        ImVec4(0.3490f, 0.2510f, 0.1176f, 1.00f), // #59401E
        ImVec4(0.9098f, 0.6745f, 0.3294f, 1.00f), // #E8AC54
        ImVec4(0.5804f, 0.4196f, 0.2118f, 1.00f), // #946B36
        ImVec4(0.0000f, 0.7882f, 0.7176f, 1.00f), // #00C9B7
        ImVec4(0.2235f, 0.1647f, 0.0863f, 1.00f), // #392A16
        ImVec4(0.8745f, 0.4078f, 0.2706f, 1.00f), // #DF6845
        ImVec4(0.4706f, 0.7216f, 0.4784f, 1.00f)  // #78B87A
    };

    void ResetStyle(ImGuiStyle& style) {
        const float fontSizeBase = style.FontSizeBase;
        const float fontScaleMain = style.FontScaleMain;
        const float fontScaleDpi = style.FontScaleDpi;
        style = ImGuiStyle();
        style.FontSizeBase = fontSizeBase;
        style.FontScaleMain = fontScaleMain;
        style.FontScaleDpi = fontScaleDpi;
        ImGui::StyleColorsDark(&style);
    }

    void ApplyClassic() {
        ImGuiStyle& style = ImGui::GetStyle();
        ResetStyle(style);
        ImVec4* colors = style.Colors;
        const EditorThemePalette& palette = kClassicPalette;

        colors[ImGuiCol_WindowBg] = palette.background;
        colors[ImGuiCol_ChildBg] = palette.background;
        colors[ImGuiCol_PopupBg] = palette.background;
        colors[ImGuiCol_MenuBarBg] = palette.raisedSurface;
        colors[ImGuiCol_TitleBg] = palette.background;
        colors[ImGuiCol_TitleBgActive] = palette.raisedSurface;
        colors[ImGuiCol_TitleBgCollapsed] = palette.background;
        colors[ImGuiCol_Header] = palette.raisedSurface;
        colors[ImGuiCol_HeaderHovered] = palette.selected;
        colors[ImGuiCol_HeaderActive] = palette.selected;
        colors[ImGuiCol_Text] = palette.primaryText;
        colors[ImGuiCol_TextSelectedBg] = WithAlpha(palette.selected, 0.35f);
        colors[ImGuiCol_FrameBg] = palette.raisedSurface;
        colors[ImGuiCol_FrameBgHovered] = ImVec4(0.20f, 0.20f, 0.22f, 1.00f);
        colors[ImGuiCol_FrameBgActive] = ImVec4(0.20f, 0.20f, 0.22f, 1.00f);
        colors[ImGuiCol_Button] = palette.raisedSurface;
        colors[ImGuiCol_ButtonHovered] = palette.hovered;
        colors[ImGuiCol_ButtonActive] = palette.selected;
        colors[ImGuiCol_SliderGrab] = palette.selected;
        colors[ImGuiCol_SliderGrabActive] = palette.hovered;
        colors[ImGuiCol_CheckMark] = palette.selected;
        colors[ImGuiCol_Tab] = palette.background;
        colors[ImGuiCol_TabHovered] = palette.hovered;
        colors[ImGuiCol_TabSelected] = palette.raisedSurface;
        colors[ImGuiCol_TabDimmed] = palette.background;
        colors[ImGuiCol_TabDimmedSelected] = palette.raisedSurface;
        colors[ImGuiCol_DockingPreview] = WithAlpha(palette.selected, 0.70f);
        colors[ImGuiCol_Border] = palette.border;
        colors[ImGuiCol_Separator] = palette.border;

        style.WindowRounding = 5.0f;
        style.FrameRounding = 3.0f;
        style.PopupRounding = 5.0f;
    }

    void ApplyPhosphor() {
        ImGuiStyle& style = ImGui::GetStyle();
        ResetStyle(style);
        ImVec4* colors = style.Colors;
        const EditorThemePalette& palette = kPhosphorPalette;
        const ImVec4 transparent(0.0f, 0.0f, 0.0f, 0.0f);

        colors[ImGuiCol_Text] = palette.primaryText;
        colors[ImGuiCol_TextDisabled] = palette.secondaryText;
        colors[ImGuiCol_WindowBg] = palette.panelBackground;
        colors[ImGuiCol_ChildBg] = palette.background;
        colors[ImGuiCol_PopupBg] = palette.raisedSurface;
        colors[ImGuiCol_Border] = palette.border;
        colors[ImGuiCol_BorderShadow] = transparent;
        colors[ImGuiCol_FrameBg] = palette.raisedSurface;
        colors[ImGuiCol_FrameBgHovered] = palette.hovered;
        colors[ImGuiCol_FrameBgActive] = WithAlpha(palette.selected, 0.32f);
        colors[ImGuiCol_TitleBg] = palette.background;
        colors[ImGuiCol_TitleBgActive] = palette.raisedSurface;
        colors[ImGuiCol_TitleBgCollapsed] = palette.background;
        colors[ImGuiCol_MenuBarBg] = palette.background;
        colors[ImGuiCol_ScrollbarBg] = palette.background;
        colors[ImGuiCol_ScrollbarGrab] = palette.border;
        colors[ImGuiCol_ScrollbarGrabHovered] = palette.secondaryText;
        colors[ImGuiCol_ScrollbarGrabActive] = palette.selected;
        colors[ImGuiCol_CheckMark] = palette.selected;
        colors[ImGuiCol_SliderGrab] = palette.primaryText;
        colors[ImGuiCol_SliderGrabActive] = palette.selected;
        colors[ImGuiCol_Button] = palette.raisedSurface;
        colors[ImGuiCol_ButtonHovered] = palette.hovered;
        colors[ImGuiCol_ButtonActive] = WithAlpha(palette.selected, 0.55f);
        colors[ImGuiCol_Header] = palette.raisedSurface;
        colors[ImGuiCol_HeaderHovered] = palette.hovered;
        colors[ImGuiCol_HeaderActive] = WithAlpha(palette.selected, 0.48f);
        colors[ImGuiCol_Separator] = palette.border;
        colors[ImGuiCol_SeparatorHovered] = palette.secondaryText;
        colors[ImGuiCol_SeparatorActive] = palette.selected;
        colors[ImGuiCol_ResizeGrip] = WithAlpha(palette.border, 0.45f);
        colors[ImGuiCol_ResizeGripHovered] = palette.secondaryText;
        colors[ImGuiCol_ResizeGripActive] = palette.selected;
        colors[ImGuiCol_InputTextCursor] = palette.selected;
        colors[ImGuiCol_TabHovered] = palette.hovered;
        colors[ImGuiCol_Tab] = palette.panelBackground;
        colors[ImGuiCol_TabSelected] = palette.raisedSurface;
        colors[ImGuiCol_TabSelectedOverline] = palette.selected;
        colors[ImGuiCol_TabDimmed] = palette.background;
        colors[ImGuiCol_TabDimmedSelected] = palette.panelBackground;
        colors[ImGuiCol_TabDimmedSelectedOverline] = palette.border;
        colors[ImGuiCol_DockingPreview] = WithAlpha(palette.selected, 0.70f);
        colors[ImGuiCol_DockingEmptyBg] = palette.background;
        colors[ImGuiCol_PlotLines] = palette.primaryText;
        colors[ImGuiCol_PlotLinesHovered] = palette.selected;
        colors[ImGuiCol_PlotHistogram] = palette.primaryText;
        colors[ImGuiCol_PlotHistogramHovered] = palette.warning;
        colors[ImGuiCol_TableHeaderBg] = palette.raisedSurface;
        colors[ImGuiCol_TableBorderStrong] = palette.border;
        colors[ImGuiCol_TableBorderLight] = WithAlpha(palette.border, 0.55f);
        colors[ImGuiCol_TableRowBg] = transparent;
        colors[ImGuiCol_TableRowBgAlt] = WithAlpha(palette.hovered, 0.26f);
        colors[ImGuiCol_TextLink] = palette.selected;
        colors[ImGuiCol_TextSelectedBg] = WithAlpha(palette.selected, 0.35f);
        colors[ImGuiCol_TreeLines] = palette.border;
        colors[ImGuiCol_DragDropTarget] = palette.selected;
        colors[ImGuiCol_DragDropTargetBg] = WithAlpha(palette.selected, 0.12f);
        colors[ImGuiCol_UnsavedMarker] = palette.warning;
        colors[ImGuiCol_NavCursor] = palette.selected;
        colors[ImGuiCol_NavWindowingHighlight] = palette.selected;
        colors[ImGuiCol_NavWindowingDimBg] = WithAlpha(palette.background, 0.78f);
        colors[ImGuiCol_ModalWindowDimBg] = WithAlpha(palette.background, 0.82f);

        style.WindowPadding = ImVec2(8.0f, 6.0f);
        style.FramePadding = ImVec2(7.0f, 3.0f);
        style.CellPadding = ImVec2(6.0f, 4.0f);
        style.ItemSpacing = ImVec2(7.0f, 4.0f);
        style.ItemInnerSpacing = ImVec2(5.0f, 4.0f);
        style.IndentSpacing = 16.0f;
        style.ScrollbarSize = 12.0f;
        style.ScrollbarPadding = 1.0f;
        style.GrabMinSize = 8.0f;
        style.WindowBorderSize = 1.0f;
        style.ChildBorderSize = 1.0f;
        style.PopupBorderSize = 1.0f;
        style.FrameBorderSize = 1.0f;
        style.TabBorderSize = 1.0f;
        style.TabBarBorderSize = 1.0f;
        style.TabBarOverlineSize = 2.0f;
        style.DockingSeparatorSize = 1.0f;
        style.SeparatorTextBorderSize = 1.0f;
        style.WindowRounding = 0.0f;
        style.ChildRounding = 0.0f;
        style.PopupRounding = 0.0f;
        style.FrameRounding = 0.0f;
        style.ScrollbarRounding = 0.0f;
        style.GrabRounding = 0.0f;
        style.TabRounding = 0.0f;
        style.TreeLinesRounding = 0.0f;
        style.DragDropTargetRounding = 0.0f;
        style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
        style.ButtonTextAlign = ImVec2(0.5f, 0.5f);
        style.SelectableTextAlign = ImVec2(0.0f, 0.5f);
        style.SeparatorTextAlign = ImVec2(0.0f, 0.5f);
        style.SeparatorTextPadding = ImVec2(7.0f, 3.0f);
    }

}

    void EditorThemeSystem::Apply(EditorTheme theme) {
        if (theme == EditorTheme::Phosphor) {
            ApplyPhosphor();
        } else {
            ApplyClassic();
        }
    }

    const EditorThemePalette& EditorThemeSystem::GetPalette(EditorTheme theme) {
        return theme == EditorTheme::Phosphor ? kPhosphorPalette : kClassicPalette;
    }

    const char* EditorThemeSystem::GetName(EditorTheme theme) {
        return theme == EditorTheme::Phosphor ? "Phosphor" : "Classic";
    }

}

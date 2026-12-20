#include "servers/interface/EditorTheme.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/color_space.hpp>

namespace Crescendo {
namespace {
    ImVec4 displayColor(int r, int g, int b) {
        // ImGui's Vulkan pipeline writes linear colors to the sRGB swapchain.
        const glm::vec3 rgb = glm::convertSRGBToLinear(glm::vec3(r, g, b) / 255.0f);
        return ImVec4(rgb.x, rgb.y, rgb.z, 1.0f);
    }

    ImVec4 alpha(ImVec4 color, float opacity) {
        color.w = opacity;
        return color;
    }
}

const EditorThemePalette& EditorThemeSystem::GetPalette() {
    static const EditorThemePalette palette = {
        displayColor(28, 32, 36), displayColor(35, 39, 44), displayColor(45, 51, 58),
        displayColor(70, 79, 89), displayColor(231, 234, 238), displayColor(165, 175, 184),
        displayColor(111, 224, 238), displayColor(52, 66, 75), displayColor(238, 171, 107),
        displayColor(127, 216, 158)
    };
    return palette;
}

void EditorThemeSystem::Apply() {
    // The editor has one theme. Dock layout and font preferences remain independent of it.
    auto& style = ImGui::GetStyle();
    ImGui::StyleColorsDark(&style);
    const auto& p = GetPalette();
    const auto selection = displayColor(44, 70, 79);
    const auto active = displayColor(44, 88, 98);
    const ImVec4 transparent(0, 0, 0, 0);
    auto* c = style.Colors;
    c[ImGuiCol_Text] = p.primaryText;
    c[ImGuiCol_TextDisabled] = p.secondaryText;
    c[ImGuiCol_WindowBg] = p.panelBackground;
    c[ImGuiCol_ChildBg] = transparent;
    c[ImGuiCol_PopupBg] = p.panelBackground;
    c[ImGuiCol_Border] = p.border;
    c[ImGuiCol_BorderShadow] = transparent;
    c[ImGuiCol_MenuBarBg] = p.background;
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgCollapsed] = p.background;
    c[ImGuiCol_TitleBgActive] = p.raisedSurface;
    c[ImGuiCol_FrameBg] = c[ImGuiCol_Button] = p.raisedSurface;
    c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_ButtonHovered] = c[ImGuiCol_HeaderHovered] = p.hovered;
    c[ImGuiCol_FrameBgActive] = c[ImGuiCol_ButtonActive] = c[ImGuiCol_HeaderActive] = active;
    c[ImGuiCol_Header] = selection;
    c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrabActive] = p.selected;
    c[ImGuiCol_SliderGrab] = p.secondaryText;
    c[ImGuiCol_Separator] = c[ImGuiCol_TreeLines] = p.border;
    c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_ResizeGripHovered] = p.secondaryText;
    c[ImGuiCol_SeparatorActive] = c[ImGuiCol_ResizeGripActive] = p.selected;
    c[ImGuiCol_ResizeGrip] = alpha(p.border, 0.65f);
    c[ImGuiCol_ScrollbarBg] = p.background;
    c[ImGuiCol_ScrollbarGrab] = p.border;
    c[ImGuiCol_ScrollbarGrabHovered] = p.secondaryText;
    c[ImGuiCol_ScrollbarGrabActive] = p.selected;
    c[ImGuiCol_Tab] = c[ImGuiCol_TabDimmedSelected] = p.panelBackground;
    c[ImGuiCol_TabDimmed] = p.background;
    c[ImGuiCol_TabHovered] = p.hovered;
    c[ImGuiCol_TabSelected] = p.raisedSurface;
    c[ImGuiCol_TabSelectedOverline] = p.selected;
    c[ImGuiCol_TabDimmedSelectedOverline] = p.border;
    c[ImGuiCol_DockingPreview] = alpha(p.selected, 0.70f);
    c[ImGuiCol_DockingEmptyBg] = p.background;
    c[ImGuiCol_TextLink] = c[ImGuiCol_InputTextCursor] = c[ImGuiCol_NavCursor] = p.selected;
    c[ImGuiCol_TextSelectedBg] = alpha(p.selected, 0.27f);
    c[ImGuiCol_DragDropTarget] = c[ImGuiCol_NavWindowingHighlight] = p.selected;
    c[ImGuiCol_DragDropTargetBg] = alpha(p.selected, 0.12f);
    c[ImGuiCol_NavWindowingDimBg] = c[ImGuiCol_ModalWindowDimBg] = alpha(p.background, 0.78f);
    c[ImGuiCol_TableHeaderBg] = p.raisedSurface;
    c[ImGuiCol_TableBorderStrong] = p.border;
    c[ImGuiCol_TableBorderLight] = alpha(p.border, 0.55f);
    c[ImGuiCol_TableRowBgAlt] = alpha(p.hovered, 0.26f);
    c[ImGuiCol_PlotLines] = c[ImGuiCol_PlotHistogram] = p.primaryText;
    c[ImGuiCol_PlotLinesHovered] = c[ImGuiCol_PlotHistogramHovered] = p.selected;
    c[ImGuiCol_UnsavedMarker] = p.warning;

    style.WindowPadding = ImVec2(10, 8);
    style.FramePadding = ImVec2(6, 4);
    style.ItemSpacing = ImVec2(6, 4);
    style.IndentSpacing = 17.0f;
    style.ScrollbarSize = 12.0f;
    style.FrameBorderSize = 0.0f;
    style.FrameRounding = 3.0f;
    style.PopupRounding = 4.0f;
    style.TabRounding = 3.0f;
    style.TabBarOverlineSize = 2.0f;
    style.DockingSeparatorSize = 1.0f;
}
}

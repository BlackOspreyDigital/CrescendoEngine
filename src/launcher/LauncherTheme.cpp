#include "LauncherTheme.hpp"

namespace SpectraLauncher {

const LauncherPalette& Palette() {
    static const LauncherPalette palette = {
        ImVec4(0.027f, 0.035f, 0.045f, 1.0f),
        ImVec4(0.045f, 0.055f, 0.065f, 1.0f),
        ImVec4(0.075f, 0.090f, 0.105f, 1.0f),
        ImVec4(0.16f, 0.21f, 0.25f, 1.0f),
        ImVec4(0.90f, 0.93f, 0.95f, 1.0f),
        ImVec4(0.56f, 0.63f, 0.68f, 1.0f),
        ImVec4(0.25f, 0.82f, 0.89f, 1.0f),
        ImVec4(0.15f, 0.42f, 0.47f, 1.0f),
        ImVec4(0.93f, 0.67f, 0.42f, 1.0f),
        ImVec4(0.50f, 0.85f, 0.62f, 1.0f),
        ImVec4(0.95f, 0.42f, 0.42f, 1.0f)
    };
    return palette;
}

void ApplyTheme() {
    auto& style = ImGui::GetStyle();
    ImGui::StyleColorsDark(&style);
    const auto& p = Palette();

    style.WindowPadding = ImVec2(20.0f, 16.0f);
    style.FramePadding = ImVec2(10.0f, 7.0f);
    style.ItemSpacing = ImVec2(10.0f, 8.0f);
    style.ItemInnerSpacing = ImVec2(8.0f, 5.0f);
    style.ScrollbarSize = 12.0f;
    style.FrameRounding = 6.0f;
    style.PopupRounding = 6.0f;
    style.WindowRounding = 0.0f;
    style.ChildRounding = 6.0f;
    style.GrabRounding = 4.0f;
    style.TabRounding = 4.0f;
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;

    auto* c = style.Colors;
    c[ImGuiCol_Text] = p.primaryText;
    c[ImGuiCol_TextDisabled] = p.secondaryText;
    c[ImGuiCol_WindowBg] = p.background;
    c[ImGuiCol_ChildBg] = p.panel;
    c[ImGuiCol_PopupBg] = p.panel;
    c[ImGuiCol_Border] = p.border;
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_MenuBarBg] = p.background;
    c[ImGuiCol_TitleBg] = p.background;
    c[ImGuiCol_TitleBgActive] = p.raised;
    c[ImGuiCol_FrameBg] = p.raised;
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.12f, 0.16f, 0.19f, 1.0f);
    c[ImGuiCol_FrameBgActive] = p.accentDim;
    c[ImGuiCol_Button] = p.raised;
    c[ImGuiCol_ButtonHovered] = p.accentDim;
    c[ImGuiCol_ButtonActive] = p.accent;
    c[ImGuiCol_Header] = p.accentDim;
    c[ImGuiCol_HeaderHovered] = p.accentDim;
    c[ImGuiCol_HeaderActive] = p.accent;
    c[ImGuiCol_Separator] = p.border;
    c[ImGuiCol_ScrollbarBg] = p.background;
    c[ImGuiCol_ScrollbarGrab] = p.border;
    c[ImGuiCol_ScrollbarGrabHovered] = p.secondaryText;
    c[ImGuiCol_ScrollbarGrabActive] = p.accent;
    c[ImGuiCol_CheckMark] = p.accent;
    c[ImGuiCol_TableHeaderBg] = p.raised;
    c[ImGuiCol_TableBorderStrong] = p.border;
    c[ImGuiCol_TableBorderLight] = ImVec4(p.border.x, p.border.y, p.border.z, 0.55f);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(p.raised.x, p.raised.y, p.raised.z, 0.30f);
    c[ImGuiCol_TextSelectedBg] = ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.27f);
    c[ImGuiCol_NavHighlight] = p.accent;
}

} // namespace SpectraLauncher

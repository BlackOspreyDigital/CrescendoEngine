#ifndef __EMSCRIPTEN__
#include "servers/interface/EditorUI.hpp"
#include "IO/MaterialLibrary.hpp"
#include "servers/rendering/RenderingServer.hpp"

#include <algorithm>

namespace Crescendo {
    void EditorUI::DrawMaterialLibrary(CBaseEntity& material) {
        if (projectRoot.empty()) {
            ImGui::TextDisabled("Open a project to use its material library.");
            return;
        }
        ImGui::PushID(&material);
        if (ImGui::Button("Material Library...", {-1, 0})) {
            materialPresets = MaterialLibrary::List(materialLibraryStatus);
            materialPresetPreviews.clear();
            selectedMaterialPreset = -1;
            materialPresetName[0] = '\0';
            ImGui::OpenPopup("##MaterialLibrary");
        }

        if (ImGui::BeginPopup("##MaterialLibrary")) {
            const float width = std::min(320.0f, ImGui::GetMainViewport()->WorkSize.x - 40.0f);
            ImGui::TextUnformatted("Project Material Library");
            ImGui::Separator();
            constexpr auto slots = RenderingServer::materialThumbnailSlots;
            constexpr float thumbnail = 56.0f;
            constexpr float padding = 4.0f;
            constexpr float rowHeight = thumbnail + 2 * padding;
            const float rowPitch = rowHeight + ImGui::GetStyle().ItemSpacing.y;
            // Four full rows plus at most one partially visible row while scrolling.
            const float listHeight = materialPresets.empty() ? ImGui::GetTextLineHeightWithSpacing() * 3
                : std::min<std::size_t>(materialPresets.size(), slots - 1) * rowPitch;
            if (ImGui::BeginListBox("##Presets", {width, listHeight})) {
                if (materialPresets.empty()) ImGui::TextDisabled("No saved materials");
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(materialPresets.size()), rowPitch);
                while (clipper.Step()) {
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                        const auto& name = materialPresets[i];
                        ImGui::PushID(i);
                        const ImVec2 row = ImGui::GetCursorScreenPos();
                        if (ImGui::Selectable("##Preset", i == selectedMaterialPreset, ImGuiSelectableFlags_NoAutoClosePopups,
                                {0, rowHeight})) selectedMaterialPreset = i;
                        if (ImGui::IsItemVisible()) {
                            auto [entry, inserted] = materialPresetPreviews.try_emplace(name);
                            auto& preview = entry->second;
                            if (inserted) {
                                preview.material = std::make_unique<CBaseEntity>();
                                preview.error = MaterialLibrary::Apply(name, *preview.material, *rendererRef);
                                if (!preview.error.empty()) preview.material.reset();
                            }

                            auto* draw = ImGui::GetWindowDrawList();
                            const ImVec2 imageMin{row.x + padding, row.y + padding};
                            const ImVec2 imageMax{imageMin.x + thumbnail, imageMin.y + thumbnail};
                            if (preview.material) {
                                const auto image = rendererRef->requestMaterialThumbnail(*preview.material, i % slots);
                                draw->AddImage((ImTextureID)image, imageMin, imageMax);
                            } else {
                                draw->AddRectFilled(imageMin, imageMax, ImGui::GetColorU32(ImGuiCol_FrameBg),
                                    ImGui::GetStyle().FrameRounding);
                            }

                            const float labelX = imageMax.x + 2 * padding;
                            const float lineHeight = ImGui::GetTextLineHeight();
                            const float labelY = row.y + (rowHeight - lineHeight * (preview.material ? 1 : 2)) * .5f;
                            draw->AddText({labelX, labelY}, ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
                            if (!preview.material)
                                draw->AddText({labelX, labelY + lineHeight}, ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                    "Preview unavailable");
                            ImGui::SetItemTooltip("%s%s%s", name.c_str(), preview.error.empty() ? "" : "\n", preview.error.c_str());
                        }
                        ImGui::PopID();
                    }
                }
                ImGui::EndListBox();
            }
            ImGui::BeginDisabled(selectedMaterialPreset < 0);
            if (ImGui::Button("Apply to Selected", {width, 0})) {
                const auto& name = materialPresets[selectedMaterialPreset];
                materialLibraryStatus = MaterialLibrary::Apply(name, material, *rendererRef);
                if (materialLibraryStatus.empty()) ImGui::CloseCurrentPopup();
            }
            ImGui::SetItemTooltip("Copy the preset into this primitive. Save the scene to keep it.");
            ImGui::EndDisabled();

            ImGui::Separator();
            ImGui::SetNextItemWidth(width);
            ImGui::InputTextWithHint("##PresetName", "Name for the current material", materialPresetName, sizeof(materialPresetName));
            ImGui::BeginDisabled(materialPresetName[0] == '\0');
            if (ImGui::Button("Save as New", {width, 0})) {
                materialLibraryStatus = MaterialLibrary::Save(materialPresetName, material);
                if (materialLibraryStatus.empty()) {
                    materialPresets = MaterialLibrary::List(materialLibraryStatus);
                    const auto added = std::find(materialPresets.begin(), materialPresets.end(), materialPresetName);
                    selectedMaterialPreset = added == materialPresets.end() ? -1 : static_cast<int>(added - materialPresets.begin());
                    materialPresetName[0] = '\0';
                }
            }
            ImGui::EndDisabled();
            if (!materialLibraryStatus.empty()) {
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
                ImGui::TextUnformatted(materialLibraryStatus.c_str());
                ImGui::PopTextWrapPos();
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
}
#endif

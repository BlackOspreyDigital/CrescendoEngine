#ifndef __EMSCRIPTEN__
#include "servers/interface/EditorUI.hpp"
#include "IO/VirtualFileSystem.hpp"

#include "scene/MaterialTextureBindings.hpp"
#include "servers/rendering/MaterialTexturePreview.hpp"
#include "servers/rendering/RenderingServer.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>

namespace Crescendo {
    namespace {
        using Channels = std::array<const char*, 5>;

        Channels channelLabels(const CBaseEntity& material, const MaterialTextureBinding& binding, int textureID) {
            constexpr const char* unusedR = "R - Unused";
            constexpr const char* unusedG = "G - Unused";
            constexpr const char* unusedB = "B - Unused";
            constexpr const char* unusedA = "A - Unused";
            constexpr const char* data = "RGB - Raw data";
            constexpr const char* ao = "R - Ambient occlusion";
            if (binding.id == &CBaseEntity::textureID) {
                using AlphaMode = CBaseEntity::AlphaMode;
                const char* alpha = unusedA;
                if (material.alphaMode == AlphaMode::Blend || material.alphaMode == AlphaMode::DepthBlend)
                    alpha = "A - Opacity";
                else if (material.alphaMode == AlphaMode::Mask) alpha = "A - Cutout mask";
                else if (material.alphaMode == AlphaMode::Legacy) {
                    const bool blended = material.fastGlass || material.transmission > 0.0f || material.alpha < 1.0f;
                    alpha = blended ? "A - Opacity (legacy)" : "A - Cutout mask (legacy)";
                }
                return {"RGB - Base color", "R - Base color red", "G - Base color green", "B - Base color blue", alpha};
            }
            if (binding.id == &CBaseEntity::normalTextureID) {
                return {data, "R - Normal X", "G - Normal Y", "B - Normal Z", unusedA};
            }
            if (binding.id == &CBaseEntity::ormTextureID) {
                const bool sharesUv = ((material.materialUV1 & 16u) != 0u) == ((material.materialUV1 & 32u) != 0u);
                const bool packedAO = (!material.gltfOptics && material.occlusionTextureID <= 0) ||
                    (textureID == material.occlusionTextureID && sharesUv);
                return {data, packedAO ? ao : unusedR, "G - Roughness", "B - Metallic", unusedA};
            }
            if (binding.id == &CBaseEntity::occlusionTextureID) return {data, ao, unusedG, unusedB, unusedA};
            if (binding.id == &CBaseEntity::emissiveTextureID) {
                return {"RGB - Emissive color", "R - Emissive red", "G - Emissive green", "B - Emissive blue", unusedA};
            }
            if (binding.id == &CBaseEntity::transmissionTextureID) {
                return {data, "R - Transmission", unusedG, unusedB, unusedA};
            }
            return {data, unusedR, "G - Thickness", unusedB, unusedA};
        }

        ImVec2 fitPreview(const MaterialTexturePreview& preview, ImVec2 bounds) {
            const float width = static_cast<float>(preview.sourceExtent.width);
            const float height = static_cast<float>(preview.sourceExtent.height);
            const float scale = std::min(bounds.x / width, bounds.y / height);
            return {std::max(1.0f, width * scale), std::max(1.0f, height * scale)};
        }

        bool thumbnailButton(const MaterialTexturePreview& preview, float width) {
            const ImVec2 tile(width, std::min(width, ImGui::GetFrameHeight() * 2.4f));
            const bool clicked = ImGui::InvisibleButton("##thumbnail", tile, ImGuiButtonFlags_EnableNav);
            if (ImGui::IsItemVisible()) {
                const auto& style = ImGui::GetStyle();
                const ImVec2 min = ImGui::GetItemRectMin();
                const ImVec2 max = ImGui::GetItemRectMax();
                const ImGuiCol fill = ImGui::IsItemActive() ? ImGuiCol_ButtonActive :
                    ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered : ImGuiCol_Button;
                auto* draw = ImGui::GetWindowDrawList();
                draw->AddRectFilled(min, max, ImGui::GetColorU32(fill), style.FrameRounding);
                const ImVec2 size = fitPreview(preview, {std::max(1.0f, tile.x - style.FramePadding.x * 2.0f),
                    std::max(1.0f, tile.y - style.FramePadding.y * 2.0f)});
                const ImVec2 p0(min.x + (tile.x - size.x) * 0.5f, min.y + (tile.y - size.y) * 0.5f);
                draw->AddImage((ImTextureID)preview.texture, p0, {p0.x + size.x, p0.y + size.y},
                    {preview.u0, preview.v0}, {preview.u1, preview.v1});
            }
            ImGui::SetItemTooltip("Inspect channels or replace this texture");
            return clicked;
        }
    }

    void EditorUI::DrawMaterialTextures(CBaseEntity& material) {
        if (material.modelIndex < 0 || !ImGui::CollapsingHeader("Textures", ImGuiTreeNodeFlags_DefaultOpen)) return;
        ImGui::PushID(&material);
        const float minTwoColumnWidth = 2.0f * (ImGui::CalcTextSize("Metallic / Roughness").x + ImGui::GetStyle().CellPadding.x * 2.0f);
        const int columns = ImGui::GetContentRegionAvail().x >= minTwoColumnWidth ? 2 : 1;
        if (ImGui::BeginTable("##textureSlots", columns, ImGuiTableFlags_SizingStretchSame)) {
            for (std::size_t slot = 0; slot < materialTextureBindings.size(); ++slot) {
                if (!ImGui::TableNextColumn()) continue;
                const auto& binding = materialTextureBindings[slot];
                int id = binding.id == &CBaseEntity::textureID ? rendererRef->boundBaseColorTexture(material) : material.*binding.id;
                const bool color = binding.role == MaterialTextureRole::Color;
                const auto thumbnail = rendererRef->requestMaterialTexturePreview(id, slot, MaterialTextureChannel::RGB, color);
                ImGui::PushID(binding.key);
                ImGui::TextUnformatted(binding.label);
                if (thumbnail.texture) ImGui::TextDisabled("%u %s", thumbnail.mipLevels, thumbnail.mipLevels == 1 ? "mip" : "mips");
                const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
                const bool open = thumbnail.texture ? thumbnailButton(thumbnail, width) : ImGui::Button("Assign texture", {width, 0.0f});
                if (open) {
                    std::snprintf(materialTexturePath, sizeof(materialTexturePath), "%s", material.materialTextureOverrides[slot].c_str());
                    materialTextureChannel = 0;
                    materialTextureMip = 0;
                    materialTextureError = nullptr;
                    ImGui::OpenPopup("##textureDetails");
                }
                if (ImGui::BeginPopup("##textureDetails")) {
                    const auto* viewport = ImGui::GetMainViewport();
                    const float popupWidth = std::clamp(viewport->WorkSize.x - 42.0f, 140.0f, 320.0f);
                    ImGui::TextUnformatted(binding.label);
                    ImGui::SetNextItemWidth(popupWidth);
                    if (ImGui::InputTextWithHint("##texturePath", "Project-relative image path", materialTexturePath,
                            sizeof(materialTexturePath))) materialTextureError = nullptr;
                    if (ImGui::Button(thumbnail.texture ? "Replace" : "Assign")) {
                        std::string error;
                        const std::string canonical = VirtualFileSystem::Get().CanonicalProjectReference(
                            materialTexturePath, &error);
                        if (canonical.empty()) {
                            materialTextureError = "Enter a project-relative path or project:// reference inside the active project.";
                        } else {
                            const int replacement = rendererRef->acquireMaterialTexture(canonical, binding.role);
                            if (replacement <= 0) {
                                materialTextureError = "Could not load this image for the slot. Check the path and format.";
                            } else {
                                material.*binding.id = id = replacement;
                                materialTextureMip = 0;
                                material.materialTextureOverrides[slot] = canonical;
                                if (auto& source = material.materialTextureSource; source) {
                                    source->slots &= ~(1u << slot);
                                    if (source->slots == 0) source.emplace();
                                }
                                materialTextureError = nullptr;
                            }
                        }
                    }
                    if (materialTextureError) {
                        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + popupWidth);
                        ImGui::TextUnformatted(materialTextureError);
                        ImGui::PopTextWrapPos();
                    }
                    if (id > 0) {
                        const Channels labels = channelLabels(material, binding, id);
                        ImGui::Separator();
                        ImGui::SetNextItemWidth(popupWidth);
                        ImGui::Combo("##channel", &materialTextureChannel, labels.data(), static_cast<int>(labels.size()));
                        ImGui::SetItemTooltip("RGB uses the slot's color or data interpretation. Individual channels show raw values.");
                        const int lastMip = std::max(0, static_cast<int>(rendererRef->materialTextureMipLevels(id)) - 1);
                        materialTextureMip = std::clamp(materialTextureMip, 0, lastMip);
                        ImGui::SetNextItemWidth(popupWidth);
                        ImGui::BeginDisabled(lastMip == 0);
                        ImGui::SliderInt("##mip", &materialTextureMip, 0, lastMip, "Mip %d", ImGuiSliderFlags_AlwaysClamp);
                        ImGui::EndDisabled();
                        ImGui::SetItemTooltip("Inspect an exact mip level without changing the material sampler.");
                        const auto preview = rendererRef->requestMaterialTexturePreview(id, materialTextureBindings.size(),
                            static_cast<MaterialTextureChannel>(materialTextureChannel), color, materialTextureMip);
                        if (preview.texture) {
                            const float height = std::min(320.0f, viewport->WorkSize.y * 0.55f);
                            ImGui::Image((ImTextureID)preview.texture, fitPreview(preview, {popupWidth, height}),
                                {preview.u0, preview.v0}, {preview.u1, preview.v1});
                            ImGui::TextDisabled("%u x %u  |  %u %s", preview.sourceExtent.width, preview.sourceExtent.height,
                                preview.mipLevels, preview.mipLevels == 1 ? "mip" : "mips");
                        }
                    }
                    ImGui::EndPopup();
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::PopID();
    }
}
#endif

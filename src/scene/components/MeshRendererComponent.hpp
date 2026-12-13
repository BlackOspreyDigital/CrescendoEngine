#pragma once
#include "scene/Component.hpp"
#include "scene/BaseEntity.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>

namespace Crescendo {

    class MeshRendererComponent : public Component {
    public:
        std::string GetName() const override { return "Mesh Renderer"; }

        void DrawInspectorUI() override {
            if (owner) DrawMaterialInspector(*owner);
        }

        static void DrawMaterialInspector(CBaseEntity& material) {
            ImGui::ColorEdit3("Albedo", glm::value_ptr(material.albedoColor));
            ImGui::SliderFloat("Roughness", &material.roughness, 0.0f, 1.0f);
            ImGui::SliderFloat("Metallic", &material.metallic, 0.0f, 1.0f);
            ImGui::SliderFloat("Emission", &material.emission, 0.0f, 20.0f);
            ImGui::SliderFloat("Clearcoat", &material.clearcoat, 0.0f, 1.0f);
            ImGui::SliderFloat("Coat Roughness", &material.clearcoatRoughness, 0.0f, 1.0f);
            ImGui::SliderFloat("Sheen", &material.sheen, 0.0f, 1.0f);
            ImGui::SliderFloat("Specular Weight", &material.specularWeight, 0.0f, 1.0f);
            ImGui::SliderFloat("Specular Tint", &material.specularTint, 0.0f, 1.0f);
            ImGui::SliderFloat("Subsurface", &material.subsurface, 0.0f, 1.0f);
            ImGui::SliderFloat("Anisotropy", &material.anisotropic, 0.0f, 1.0f);
            ImGui::BeginDisabled(material.normalTextureID <= 0);
            ImGui::SliderFloat("Normal Strength", &material.normalStrength, 0.0f, 5.0f);
            ImGui::EndDisabled();
            if (material.normalTextureID <= 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("Requires a normal map");
            }

            ImGui::Separator();
            ImGui::TextDisabled("Transparency & Volume");
            const char* modes[] = {"Legacy", "Opaque", "Mask", "Blend"};
            int mode = static_cast<int>(material.alphaMode);
            if (ImGui::Combo("Alpha Mode", &mode, modes, IM_ARRAYSIZE(modes))) {
                material.alphaMode = static_cast<CBaseEntity::AlphaMode>(mode);
            }
            const bool masked = material.alphaMode == CBaseEntity::AlphaMode::Mask;
            ImGui::SliderFloat(masked ? "Mask Alpha Factor" : "Alpha (Opacity)", &material.alpha, 0.0f, 1.0f,
                "%.3f", ImGuiSliderFlags_AlwaysClamp);
            if (masked) ImGui::DragFloat("Alpha Cutoff", &material.alphaCutoff, 0.01f, 0.0f, 0.0f, "%.3f");
            ImGui::Checkbox("Double Sided", &material.doubleSided);
            ImGui::SliderFloat("Transmission (Glass)", &material.transmission, 0.0f, 1.0f,
                "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetItemTooltip("How much light passes through the dielectric surface.");
            if (material.transmission > 0.0f) {
                ImGui::Indent();
                ImGui::ColorEdit3("Volume Tint", glm::value_ptr(material.attenuationColor));
                ImGui::DragFloat("Attenuation Distance", &material.attenuationDistance, 0.1f, 0.0f, 10000.0f,
                    "%.3f", ImGuiSliderFlags_AlwaysClamp);
                ImGui::SetItemTooltip("World-space distance. Zero disables absorption.");
                ImGui::DragFloat("Thickness", &material.thickness, 0.01f, 0.0f, 10.0f,
                    "%.3f", ImGuiSliderFlags_AlwaysClamp);
                ImGui::SliderFloat("Index of Refraction", &material.ior, 1.0f, 2.5f,
                    "%.3f", ImGuiSliderFlags_AlwaysClamp);
                ImGui::Unindent();
            }
        }
    };
}
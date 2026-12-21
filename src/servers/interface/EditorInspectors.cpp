#include "servers/interface/EditorInspectors.hpp"

#include <crescendo/BaseEntity.hpp>
#include <crescendo/components/PointLightComponent.hpp>
#include <crescendo/components/TransformComponent.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>
#include <typeinfo>

namespace Crescendo {
namespace {
    void DrawTransformInspector(TransformComponent& component) {
        auto* owner = component.owner;
        if (!owner) return;

        // ImGui edits a float copy of the owner's double-precision position.
        glm::vec3 tempOrigin = glm::vec3(owner->origin);
        if (ImGui::DragFloat3("Position", glm::value_ptr(tempOrigin), 0.1f)) {
            owner->origin = glm::dvec3(tempOrigin);
        }
        ImGui::DragFloat3("Rotation", glm::value_ptr(owner->angles), 1.0f);
        ImGui::DragFloat3("Scale", glm::value_ptr(owner->scale), 0.1f);
    }

    void DrawPointLightInspector(PointLightComponent& component) {
        ImGui::ColorEdit3("Color", glm::value_ptr(component.color));
        ImGui::SliderFloat("Intensity", &component.intensity, 0.0f, 100.0f);
        ImGui::SliderFloat("Radius", &component.radius, 1.0f, 100.0f);
    }
}

    void DrawComponentInspector(Component& component) {
        // Only exact built-ins are handled here; custom types keep their virtual override.
        const auto& type = typeid(component);
        if (type == typeid(TransformComponent)) {
            DrawTransformInspector(static_cast<TransformComponent&>(component));
        } else if (type == typeid(PointLightComponent)) {
            DrawPointLightInspector(static_cast<PointLightComponent&>(component));
        } else {
            component.DrawInspectorUI();
        }
    }

    void DrawMaterialInspector(CBaseEntity& material) {
        const auto field = [](const char* label, auto&& control) {
            const float labelWidth = ImGui::CalcTextSize(label).x + ImGui::GetStyle().ItemSpacing.x;
            const float width = ImGui::GetContentRegionAvail().x;
            ImGui::PushID(label);
            if (width < labelWidth + 110.0f) {
                ImGui::TextWrapped("%s", label);
                ImGui::SetNextItemWidth(-1.0f);
                control("##Value");
            } else {
                ImGui::SetNextItemWidth(width - labelWidth);
                control(label);
            }
            ImGui::PopID();
        };
        const auto slider = [&](const char* label, float& value, float upper = 1.0f, float lower = 0.0f) {
            field(label, [&](const char* id) {
                ImGui::SliderFloat(id, &value, lower, upper, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            });
        };
        ImGui::SeparatorText("Surface Parameters");
        field("Albedo", [&](const char* id) { ImGui::ColorEdit3(id, glm::value_ptr(material.albedoColor)); });
        slider("Roughness", material.roughness);
        slider("Metallic", material.metallic);
        if (material.ormTextureID > 0) {
            ImGui::TextWrapped("Texture multiplies Roughness (G) and Metallic (B).");
        }
        slider("Emission", material.emission, 20.0f);
        slider("Clearcoat", material.clearcoat);
        slider("Coat Roughness", material.clearcoatRoughness);
        slider("Sheen", material.sheen);
        slider("Specular Weight", material.specularWeight);
        slider("Specular Tint", material.specularTint);
        slider("Subsurface", material.subsurface);
        slider("Anisotropy", material.anisotropic);
        ImGui::BeginDisabled(material.normalTextureID <= 0);
        slider("Normal Strength", material.normalStrength, 5.0f);
        ImGui::EndDisabled();
        if (material.normalTextureID <= 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("Requires a normal map");
        }

        ImGui::Separator();
        ImGui::TextDisabled("Transparency & Volume");
        const char* modes[] = {"Legacy", "Opaque", "Mask", "Blend", "Depth + Blend"};
        int mode = static_cast<int>(material.alphaMode);
        field("Alpha Mode", [&](const char* id) {
            if (ImGui::Combo(id, &mode, modes, IM_ARRAYSIZE(modes)))
                material.alphaMode = static_cast<CBaseEntity::AlphaMode>(mode);
        });
        const bool masked = material.alphaMode == CBaseEntity::AlphaMode::Mask;
        slider(masked ? "Mask Alpha Factor" : "Alpha (Opacity)", material.alpha);
        if (masked) slider("Alpha Cutoff", material.alphaCutoff);
        ImGui::Checkbox("Double Sided", &material.doubleSided);
        if (material.alphaMode == CBaseEntity::AlphaMode::DepthBlend) {
            ImGui::TextWrapped("Solid texels write depth; partial opacity blends. Use Blend for glass.");
            return;
        }
        ImGui::Checkbox("Fast Glass", &material.fastGlass);
        ImGui::SetItemTooltip("Blended albedo tint and environment reflection. No distortion, frosted blur, or volume.");
        slider("Transmission (Glass)", material.transmission);
        ImGui::SetItemTooltip("How much light passes through the dielectric surface.");
        if (material.fastGlass || material.transmission > 0.0f) {
            ImGui::Indent();
            if (!material.fastGlass) {
                field("Volume Tint", [&](const char* id) { ImGui::ColorEdit3(id, glm::value_ptr(material.attenuationColor)); });
                field("Attenuation Distance", [&](const char* id) {
                    ImGui::DragFloat(id, &material.attenuationDistance, 0.1f, 0.0f, 10000.0f,
                        "%.3f", ImGuiSliderFlags_AlwaysClamp);
                });
                ImGui::SetItemTooltip("World-space distance. Zero disables absorption.");
                field("Thickness", [&](const char* id) {
                    ImGui::DragFloat(id, &material.thickness, 0.01f, 0.0f, 10.0f,
                        "%.3f", ImGuiSliderFlags_AlwaysClamp);
                });
            }
            slider("Index of Refraction", material.ior, 2.5f, 1.0f);
            ImGui::Unindent();
        }
    }
}

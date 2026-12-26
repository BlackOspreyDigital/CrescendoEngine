#include "servers/interface/EditorInspectors.hpp"

#include <crescendo/BaseEntity.hpp>
#include <crescendo/PhysicsServer.hpp>
#include <crescendo/components/PointLightComponent.hpp>
#include <crescendo/components/TransformComponent.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>
#include <typeinfo>

namespace Crescendo {
namespace {
    JPH::BodyID FindBody(const CBaseEntity& entity, const PhysicsServer* physics) {
        if (!physics || !physics->bodyInterface) return {};
        const auto body = physics->entityBodyMap.find(entity.index);
        return body == physics->entityBodyMap.end() ? JPH::BodyID() : body->second;
    }

    JPH::RVec3 BodyPosition(const CBaseEntity& entity) {
        return JPH::RVec3(entity.origin.x, entity.origin.y, entity.origin.z);
    }

    glm::dquat WorldRotation(const glm::vec3& angles) {
        return glm::dquat(glm::radians(glm::dvec3(angles)));
    }

    void SyncBodyTransform(const CBaseEntity& entity, const glm::vec3& oldScale, PhysicsServer* physics) {
        const auto body = FindBody(entity, physics);
        if (body.IsInvalid()) return;
        if (entity.scale != oldScale) physics->SetMeshColliderScale(body, entity.scale);
        const glm::quat q(WorldRotation(entity.angles));
        physics->bodyInterface->SetPositionAndRotation(body, BodyPosition(entity),
            JPH::Quat(q.x, q.y, q.z, q.w), JPH::EActivation::DontActivate);
    }
}

    void TranslateEntityHierarchy(CBaseEntity& entity, const glm::dvec3& delta, PhysicsServer* physics) {
        if (delta == glm::dvec3(0.0)) return;

        // Imported nodes and their bodies store world positions, not parent-relative ones.
        entity.origin += delta;
        const auto body = FindBody(entity, physics);
        if (!body.IsInvalid())
            physics->bodyInterface->SetPosition(body, BodyPosition(entity), JPH::EActivation::DontActivate);
        for (auto* child : entity.children) {
            TranslateEntityHierarchy(*child, delta, physics);
        }
    }

    void SetEntityHierarchyRotationScale(CBaseEntity& entity, const glm::vec3& angles,
                                         glm::vec3 scale, PhysicsServer* physics) {
        const auto oldScale = entity.scale;
        const bool rotated = angles != entity.angles;
        if (scale != oldScale) {
            const auto safeScale = PhysicsServer::NonSingularScale(scale);
            for (int axis = 0; axis < 3; ++axis) {
                if (scale[axis] != oldScale[axis]) scale[axis] = safeScale[axis];
            }
        }
        if (!rotated && scale == oldScale) return;

        const auto oldRotation = WorldRotation(entity.angles);
        const auto newRotation = WorldRotation(angles);
        entity.angles = angles;
        entity.scale = scale;
        SyncBodyTransform(entity, oldScale, physics);
        if (entity.children.empty()) return;

        glm::dvec3 ratio(1.0);
        for (int axis = 0; axis < 3; ++axis) {
            if (scale[axis] != oldScale[axis]) {
                const double previous = oldScale[axis] == 0.0f ? PhysicsServer::MinimumMeshScale : oldScale[axis];
                ratio[axis] = static_cast<double>(scale[axis]) / previous;
            }
        }
        const auto rotationDelta = newRotation * glm::conjugate(oldRotation);
        const bool uniform = ratio.x > 0.0 && ratio.x == ratio.y && ratio.y == ratio.z;
        const glm::dmat3 delta = [&] {
            if (uniform) return glm::mat3_cast(rotationDelta) * ratio.x;
            const glm::dmat3 basis = glm::mat3_cast(newRotation);
            return glm::dmat3(basis[0] * ratio.x, basis[1] * ratio.y, basis[2] * ratio.z)
                * glm::transpose(glm::mat3_cast(oldRotation));
        }();
        const glm::dvec3 pivot = entity.origin;
        const auto transformChild = [&](auto&& self, CBaseEntity& child) -> void {
            const auto previousScale = child.scale;
            child.origin = pivot + delta * (child.origin - pivot);
            if (uniform) {
                if (rotated) child.angles = glm::degrees(glm::eulerAngles(rotationDelta * WorldRotation(child.angles)));
                child.scale *= static_cast<float>(ratio.x);
            } else {
                const glm::dmat3 basis = delta * glm::mat3_cast(WorldRotation(child.angles));
                // World TRS cannot store shear. Keep the orthogonal basis and its signed diagonal scale.
                const auto x = glm::normalize(basis[0]);
                const auto z = glm::normalize(glm::cross(basis[0], basis[1]));
                const auto y = glm::cross(z, x);
                child.angles = glm::degrees(glm::eulerAngles(glm::quat_cast(glm::dmat3(x, y, z))));
                child.scale *= glm::vec3(glm::dot(x, basis[0]), glm::dot(y, basis[1]), glm::dot(z, basis[2]));
            }
            SyncBodyTransform(child, previousScale, physics);
            for (auto* descendant : child.children) self(self, *descendant);
        };
        for (auto* child : entity.children) transformChild(transformChild, *child);
    }

    void DrawEntityTransformInspector(CBaseEntity& entity, PhysicsServer* physics, bool showScale) {
        const glm::vec3 displayed(entity.origin);
        glm::vec3 edited = displayed;
        if (ImGui::DragFloat3("Position", glm::value_ptr(edited), 0.1f)) {
            glm::dvec3 delta(0.0);
            for (int axis = 0; axis < 3; ++axis) {
                if (edited[axis] != displayed[axis])
                    delta[axis] = static_cast<double>(edited[axis]) - entity.origin[axis];
            }
            TranslateEntityHierarchy(entity, delta, physics);
        }

        glm::vec3 angles = entity.angles;
        if (ImGui::DragFloat3("Rotation", glm::value_ptr(angles), 1.0f))
            SetEntityHierarchyRotationScale(entity, angles, entity.scale, physics);
        if (showScale) {
            glm::vec3 scale = entity.scale;
            if (ImGui::DragFloat3("Scale", glm::value_ptr(scale), 0.1f))
                SetEntityHierarchyRotationScale(entity, entity.angles, scale, physics);
        }
    }

namespace {

    void DrawPointLightInspector(PointLightComponent& component) {
        ImGui::ColorEdit3("Color", glm::value_ptr(component.color));
        ImGui::SliderFloat("Intensity", &component.intensity, 0.0f, 100.0f);
        ImGui::SliderFloat("Radius", &component.radius, 1.0f, 100.0f);
    }
}

    void DrawComponentInspector(Component& component, PhysicsServer* physics) {
        // Only exact built-ins are handled here; custom types keep their virtual override.
        const auto& type = typeid(component);
        if (type == typeid(TransformComponent)) {
            if (auto* owner = component.owner) DrawEntityTransformInspector(*owner, physics, true);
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

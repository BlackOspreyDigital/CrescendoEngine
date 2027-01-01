#include "servers/interface/EditorInspectors.hpp"

#include <crescendo/BaseEntity.hpp>
#include <crescendo/Camera.hpp>
#include <crescendo/PhysicsServer.hpp>
#include <crescendo/PlanetCamera.hpp>
#include <crescendo/PlanetBiome.hpp>
#include <crescendo/components/PointLightComponent.hpp>
#include <crescendo/components/TransformComponent.hpp>
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include <algorithm>
#include <cmath>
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

    void DrawPlanetBiomeAssetInspector(Voxel::VoxelPlanetComponent& planet) {
        ImGui::SeparatorText("Planet Biome Asset");
        char pathBuffer[256]{};
        const std::string trimmed = planet.biomeAssetPath.substr(0, sizeof(pathBuffer) - 1);
        std::copy(trimmed.begin(), trimmed.end(), pathBuffer);
        if (ImGui::InputText("Biome Asset Path", pathBuffer, sizeof(pathBuffer))) {
            planet.biomeAssetPath = pathBuffer;
            planet.biomeAssetHash = 0;
        }
        char idBuffer[128]{};
        const std::string idTrimmed = planet.biomeAssetId.substr(0, sizeof(idBuffer) - 1);
        std::copy(idTrimmed.begin(), idTrimmed.end(), idBuffer);
        if (ImGui::InputText("Biome Asset ID", idBuffer, sizeof(idBuffer)))
            planet.biomeAssetId = idBuffer;
        static std::string feedback;
        if (ImGui::Button("Create Biome Asset")) {
            std::string error;
            feedback = planet.CreateBiomeAsset(pathBuffer, idBuffer, &error) ?
                "Biome asset created" : error;
        }
        ImGui::SameLine();
        if (ImGui::Button("Load Biome Asset")) {
            std::string error;
            feedback = planet.LoadBiomeAsset(pathBuffer, &error) ? "Biome asset loaded" : error;
        }
        ImGui::SameLine();
        if (ImGui::Button("Save Biome Asset")) {
            std::string error;
            feedback = planet.SaveBiomeAsset(&error) ? "Biome asset saved" : error;
        }
        ImGui::SameLine();
        if (ImGui::Button("Reload Biome Asset")) {
            std::string error;
            feedback = planet.RefreshBiomeAsset(true, &error) ? "Biome asset reloaded" : error;
        }
        const ImGuiColorEditFlags swatchFlags = ImGuiColorEditFlags_NoTooltip |
            ImGuiColorEditFlags_NoDragDrop | ImGuiColorEditFlags_NoAlpha;
        glm::vec3 lowland = planet.appearance.lowlandColor;
        glm::vec3 rock = planet.appearance.rockColor;
        glm::vec3 highland = planet.appearance.highlandColor;
        ImGui::TextDisabled("Palette preview:");
        ImGui::ColorButton("##lowland", ImVec4(lowland.r, lowland.g, lowland.b, 1.0f),
            swatchFlags, ImVec2(24.0f, 24.0f));
        ImGui::SameLine();
        ImGui::ColorButton("##rock", ImVec4(rock.r, rock.g, rock.b, 1.0f),
            swatchFlags, ImVec2(24.0f, 24.0f));
        ImGui::SameLine();
        ImGui::ColorButton("##highland", ImVec4(highland.r, highland.g, highland.b, 1.0f),
            swatchFlags, ImVec2(24.0f, 24.0f));
        ImGui::SameLine();
        ImGui::TextDisabled("lowland / rock / highland");
        if (!planet.biomeAssetPath.empty()) {
            ImGui::TextDisabled("Bound: %s | ID: %s | hash %llu", planet.biomeAssetPath.c_str(),
                planet.biomeAssetId.empty() ? "(derived)" : planet.biomeAssetId.c_str(),
                static_cast<unsigned long long>(planet.biomeAssetHash));
        }
        std::string validationError;
        if (planet.Validate(&validationError)) {
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.55f, 1.0f), "Planet settings valid");
        } else {
            ImGui::TextWrapped("Planet settings invalid: %s", validationError.c_str());
        }
        if (!feedback.empty()) ImGui::TextWrapped("%s", feedback.c_str());
    }

    void DrawPlanetScatterInspector(Voxel::VoxelPlanetComponent& planet,
                                    const Grove::Vegetation& vegetation) {
        const auto& recipes = vegetation.ScatterRecipes();
        ImGui::SeparatorText("Planet Grove Scatter");
        if (ImGui::Button("Add Scatter Layer")) {
            Voxel::PlanetGroveScatterLayer layer;
            if (!recipes.empty()) layer.recipe = recipes.front().id;
            planet.planetScatterLayers.push_back(std::move(layer));
        }
        if (recipes.empty())
            ImGui::TextDisabled("No Grove scatter recipes are defined in scene vegetation.");
        if (planet.planetScatterLayers.empty()) {
            ImGui::TextDisabled("No planet scatter layers configured.");
            return;
        }
        int removeIndex = -1;
        for (int index = 0; index < static_cast<int>(planet.planetScatterLayers.size()); ++index) {
            auto& layer = planet.planetScatterLayers[static_cast<std::size_t>(index)];
            ImGui::PushID(index);
            ImGui::SeparatorText(("Scatter Layer " + std::to_string(index + 1)).c_str());
            ImGui::Checkbox("Enabled", &layer.enabled);
            ImGui::SameLine();
            if (ImGui::Button("Remove Layer")) removeIndex = index;
            const char* current = layer.recipe.empty() ? "(select recipe)" : layer.recipe.c_str();
            if (ImGui::BeginCombo("Recipe", current)) {
                for (const Grove::ScatterRecipe& recipe : recipes) {
                    const bool selected = recipe.id == layer.recipe;
                    if (ImGui::Selectable(recipe.id.c_str(), selected))
                        layer.recipe = recipe.id;
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            auto& settings = layer.streaming;
            ImGui::TextDisabled("Edit the recipe in Grove Scatter for seed, density, spacing, scale and surface filters.");
            auto& placement = settings.placement;
            float alignment = static_cast<float>(placement.normalAlignment);
            if (ImGui::SliderFloat("Terrain Normal Alignment", &alignment, 0.0f, 1.0f))
                placement.normalAlignment = alignment;
            ImGui::Checkbox("Random Yaw", &placement.randomYaw);
            if (placement.presets.empty()) ImGui::TextDisabled("Using recipe species");
            int removePreset = -1;
            for (std::size_t i = 0; i < placement.presets.size(); ++i) {
                ImGui::PushID(static_cast<int>(i) + 100);
                auto& preset = placement.presets[i];
                ImGui::TextUnformatted(preset.species.c_str());
                if (ImGui::InputDouble("Weight", &preset.weight, 0.1, 1.0, "%.2f"))
                    preset.weight = std::max(0.0, preset.weight);
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove Preset")) removePreset = static_cast<int>(i);
                ImGui::PopID();
            }
            if (removePreset >= 0) placement.presets.erase(placement.presets.begin() + removePreset);
            if (placement.presets.size() < PlanetGrovePlacementSettings::MaxPresets &&
                ImGui::BeginCombo("Add Preset", "(loaded Grove species)")) {
                for (const auto& species : vegetation.SpeciesList()) {
                    const bool used = std::any_of(placement.presets.begin(), placement.presets.end(),
                        [&](const auto& preset) { return preset.species == species.path; });
                    if (!used && ImGui::Selectable(species.path.c_str()))
                        placement.presets.push_back({species.path});
                }
                ImGui::EndCombo();
            }
            if (ImGui::InputDouble("Load Radius", &settings.loadRadius, 16.0, 64.0, "%.0f"))
                settings.loadRadius = std::max(0.0, settings.loadRadius);
            if (ImGui::InputDouble("Unload Radius", &settings.unloadRadius, 16.0, 64.0, "%.0f"))
                settings.unloadRadius = std::max(settings.loadRadius, settings.unloadRadius);
            int cells = static_cast<int>(std::clamp<uint32_t>(settings.maxResidentCells, 1, 1024));
            if (ImGui::SliderInt("Resident Cells", &cells, 1, 64))
                settings.maxResidentCells = static_cast<uint32_t>(cells);
            int instances = static_cast<int>(std::clamp<uint32_t>(settings.maxResidentInstances, 1, 65536));
            if (ImGui::SliderInt("Resident Instances", &instances, 1, 16384))
                settings.maxResidentInstances = static_cast<uint32_t>(instances);
            ImGui::Checkbox("Async", &settings.async);
            if (settings.async) {
                ImGui::SliderInt("Workers", &settings.workerThreads, 1, 4);
                ImGui::SliderInt("Pending Jobs", &settings.maxPendingJobs, 1, 64);
            }
            ImGui::Checkbox("Require Resident Terrain", &settings.requireResidentTerrain);
            if (layer.active) {
                const auto& stats = layer.stats;
                ImGui::TextDisabled("Provider: %s | %u placements",
                    layer.providerId.c_str(), layer.providerPlacements);
                ImGui::TextDisabled("Active cells %u (loaded %u, unloaded %u) | Placements %u | Pending %u",
                    stats.residentCells, stats.loadedCells, stats.unloadedCells,
                    stats.placements, stats.pendingJobs);
                ImGui::TextDisabled("Generated %u | Skipped %u | Discarded %llu | Cancelled %llu",
                    stats.generatedCells, stats.skippedCells,
                    static_cast<unsigned long long>(stats.discardedStaleResults),
                    static_cast<unsigned long long>(stats.cancelledJobs));
                ImGui::TextDisabled("Terrain gating %s | Resident terrain %u | Evicted cells %llu | Ignored %llu",
                    stats.terrainGating ? "on" : "off", stats.terrainResidentChunks,
                    static_cast<unsigned long long>(stats.terrainEvictedCells),
                    static_cast<unsigned long long>(stats.terrainIgnoredEvents));
            } else {
                ImGui::TextDisabled("Scatter layer inactive");
            }
            if (!layer.error.empty())
                ImGui::TextWrapped("Scatter layer error: %s", layer.error.c_str());
            ImGui::PopID();
        }
        if (removeIndex >= 0 && static_cast<std::size_t>(removeIndex) < planet.planetScatterLayers.size())
            planet.planetScatterLayers.erase(planet.planetScatterLayers.begin() + removeIndex);
        if (!planet.planetScatterError.empty())
            ImGui::TextWrapped("Scatter error: %s", planet.planetScatterError.c_str());
    }

    void DrawPlanetCameraInspector(const Voxel::VoxelPlanetComponent& planet,
                                   PlanetOrbitController& controller, Camera& camera) {
        ImGui::SeparatorText("Planet Camera");
        controller.SetTarget(planet.settings, planet.ReferenceFrame());
        if (!controller.HasTarget()) {
            ImGui::TextDisabled("Planet camera target is invalid.");
            return;
        }
        PlanetViewCoordinates view = controller.Coordinates();
        bool changed = false;
        if (ImGui::InputDouble("Orbit Altitude", &view.altitude, 16.0, 64.0, "%.1f"))
            changed = true;
        if (ImGui::SliderFloat("Orbit Heading", &view.headingDegrees, -180.0f, 180.0f, "%.0f"))
            changed = true;
        if (ImGui::SliderFloat("Orbit Pitch", &view.pitchDegrees, -89.0f, 89.0f, "%.0f"))
            changed = true;
        if (changed) controller.SetCoordinates(view);
        static std::string feedback;
        if (ImGui::Button("Apply Planet Camera")) {
            PlanetCameraPose pose;
            feedback = controller.Apply(camera, &pose) ?
                "Planet camera applied" : "Planet camera pose is invalid";
        }
        ImGui::SameLine();
        if (ImGui::Button("Orbit +15deg")) {
            controller.Orbit(15.0f, 0.0f);
            feedback = controller.Apply(camera) ? "Planet camera orbited" : "Planet camera pose is invalid";
        }
        ImGui::SameLine();
        if (ImGui::Button("Orbit -15deg")) {
            controller.Orbit(-15.0f, 0.0f);
            feedback = controller.Apply(camera) ? "Planet camera orbited" : "Planet camera pose is invalid";
        }
        if (ImGui::Button("Surface View")) {
            view = controller.Coordinates();
            view.altitude = 2.0;
            controller.SetCoordinates(view);
            feedback = controller.Apply(camera) ? "Surface camera view applied" : "Surface camera view failed";
        }
        ImGui::SameLine();
        if (ImGui::Button("Orbit View")) {
            view = controller.Coordinates();
            view.altitude = std::max(2.0, static_cast<double>(planet.settings.radius));
            controller.SetCoordinates(view);
            feedback = controller.Apply(camera) ? "Orbit camera view applied" : "Orbit camera view failed";
        }
        ImGui::SameLine();
        if (ImGui::Button("Zoom In")) {
            controller.Zoom(1.0);
            feedback = controller.Apply(camera) ? "Zoomed in" : "Planet camera pose is invalid";
        }
        ImGui::SameLine();
        if (ImGui::Button("Zoom Out")) {
            controller.Zoom(-1.0);
            feedback = controller.Apply(camera) ? "Zoomed out" : "Planet camera pose is invalid";
        }
        const auto& resolved = controller.Coordinates();
        PlanetCameraPose pose;
        if (controller.Resolve(pose)) {
            ImGui::TextDisabled("Altitude %.2f | Heading %.0f | Pitch %.0f | Near %.2f | Far %.0f",
                resolved.altitude, resolved.headingDegrees, resolved.pitchDegrees,
                pose.nearClip, pose.farClip);
        }
        if (!feedback.empty()) ImGui::TextWrapped("%s", feedback.c_str());
    }

    void DrawPlanetSurfaceAndBiomeInspector(Voxel::VoxelPlanetComponent& planet) {
        auto& appearance = planet.appearance;
        auto& biome = planet.settings.biome;
        const auto clampColor = [](glm::vec3& color) {
            color.r = std::max(0.0f, color.r);
            color.g = std::max(0.0f, color.g);
            color.b = std::max(0.0f, color.b);
        };
        ImGui::SeparatorText("Planet Surface Appearance");
        if (ImGui::Button("Reset Surface & Biome Defaults")) {
            appearance = {};
            biome = {};
        }
        if (ImGui::ColorEdit3("Lowland Color", glm::value_ptr(appearance.lowlandColor)))
            clampColor(appearance.lowlandColor);
        if (ImGui::ColorEdit3("Rock Color", glm::value_ptr(appearance.rockColor)))
            clampColor(appearance.rockColor);
        if (ImGui::ColorEdit3("Highland Color", glm::value_ptr(appearance.highlandColor)))
            clampColor(appearance.highlandColor);
        ImGui::SliderFloat("Surface Detail", &appearance.detailStrength, 0.0f, 2.0f, "%.3f",
                           ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Atmosphere Rim", &appearance.atmosphereRimStrength, 0.0f, 4.0f, "%.3f",
                           ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Surface Roughness", &appearance.roughness, 0.04f, 1.0f, "%.3f",
                           ImGuiSliderFlags_AlwaysClamp);

        ImGui::SeparatorText("Planet Biome Layers");
        if (ImGui::SliderFloat("Rock Slope Start", &biome.rockSlopeStart, 0.0f, 1.0f, "%.2f",
                               ImGuiSliderFlags_AlwaysClamp)) {
            biome.rockSlopeStart = std::min(biome.rockSlopeStart,
                                            biome.rockSlopeEnd - 0.01f);
            biome.rockSlopeStart = std::max(0.0f, biome.rockSlopeStart);
        }
        if (ImGui::SliderFloat("Rock Slope End", &biome.rockSlopeEnd, 0.0f, 1.0f, "%.2f",
                               ImGuiSliderFlags_AlwaysClamp)) {
            biome.rockSlopeEnd = std::max(biome.rockSlopeEnd, biome.rockSlopeStart + 0.01f);
            biome.rockSlopeEnd = std::min(1.0f, biome.rockSlopeEnd);
        }
        ImGui::SliderFloat("Rock Noise Influence", &biome.rockNoiseInfluence, 0.0f, 1.0f, "%.2f",
                           ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Rock Highland Reduction", &biome.rockHighlandReduction, 0.0f, 1.0f,
                           "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::SliderFloat("Highland Altitude Start", &biome.highlandAltitudeStart,
                               -1.0f, 2.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
            biome.highlandAltitudeStart = std::min(biome.highlandAltitudeStart,
                                                   biome.highlandAltitudeEnd - 0.01f);
            biome.highlandAltitudeStart = std::max(-1.0f, biome.highlandAltitudeStart);
        }
        if (ImGui::SliderFloat("Highland Altitude End", &biome.highlandAltitudeEnd,
                               -1.0f, 2.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
            biome.highlandAltitudeEnd = std::max(biome.highlandAltitudeEnd,
                                                 biome.highlandAltitudeStart + 0.01f);
            biome.highlandAltitudeEnd = std::min(2.0f, biome.highlandAltitudeEnd);
        }
        ImGui::SeparatorText("Biome Sample Preview");
        if (ImGui::DragFloat3("Preview Direction", &planet.biomePreviewDirection.x, 0.05f,
                              -1.0f, 1.0f, "%.2f")) {
            if (glm::length(planet.biomePreviewDirection) <= 1e-6f)
                planet.biomePreviewDirection = {0.0f, 0.0f, 1.0f};
            planet.biomePreviewDirection = glm::normalize(planet.biomePreviewDirection);
        }
        const PlanetReferenceFrame previewFrame = planet.ReferenceFrame();
        glm::dvec3 previewDirection = glm::dvec3(planet.biomePreviewDirection);
        if (glm::length(previewDirection) <= 1e-6)
            previewDirection = {0.0, 0.0, 1.0};
        previewDirection = glm::normalize(previewDirection);
        const PlanetBiomeSample preview = SamplePlanetBiome(
            planet.settings, previewFrame,
            previewFrame.ToWorld(previewDirection * std::max<double>(planet.settings.radius, 1.0)));
        if (preview.valid) {
            const char* dominant = preview.dominant == PlanetBiomeKind::Rock ? "Rock" :
                (preview.dominant == PlanetBiomeKind::Highland ? "Highland" : "Lowland");
            ImGui::TextDisabled("Weights: lowland %.2f | rock %.2f | highland %.2f",
                preview.lowlandWeight, preview.rockWeight, preview.highlandWeight);
            ImGui::TextDisabled("Climate: temperature %.2f | moisture %.2f | dominant %s",
                preview.temperature, preview.moisture, dominant);
        } else {
            ImGui::TextDisabled("Biome preview sample is invalid.");
        }
        // Keep this final widget order stable for headless inspector interaction tests.
        ImGui::SliderFloat("Highland Noise Influence", &biome.highlandNoiseInfluence, 0.0f, 1.0f,
                           "%.2f", ImGuiSliderFlags_AlwaysClamp);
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

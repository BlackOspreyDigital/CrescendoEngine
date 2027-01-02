#include "servers/interface/EditorUI.hpp"
#include "servers/interface/GroveTreeEditor.hpp"
#include "servers/interface/EditorTheme.hpp"
#include "servers/interface/EditorInspectors.hpp"
#include "servers/interface/FluxWorkspace.hpp"

#include "IO/SceneSerializer.hpp"

#include "modules/gltf/AssetLoader.hpp"
#include "core/ProjectSession.hpp"
#include "IO/VirtualFileSystem.hpp"
#include "servers/audio/AudioServer.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include "scene/BaseEntity.hpp"
#include "scene/components/PointLightComponent.hpp"
#include "scene/components/TransformComponent.hpp"    
#include "scene/components/MeshRendererComponent.hpp" 
#include "scene/components/RoadSplineComponent.hpp"
#include "scene/components/TerrainComponent.hpp"
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include "modules/voxel/VoxelGenerator.hpp"
#include "servers/rendering/RenderingServer.hpp"
#include "servers/networking/NetworkingServer.hpp"
#include "servers/physics/PhysicsServer.hpp"
#include "scene/Scene.hpp"
#include "src/IO/SceneManager.hpp"
#include "servers/camera/Camera.hpp"
#include "backends/imgui_impl_sdl2.h"
#include "backends/imgui_impl_vulkan.h"
#include "include/portable-file-dialogs.h" 
#include "IO/SceneSerializer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <streambuf>
#include <filesystem>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/matrix_decompose.hpp>
#include <vulkan/vulkan_core.h>

namespace Crescendo {
namespace {

    ImVec4 WithAlpha(ImVec4 color, float alpha) {
        color.w = alpha;
        return color;
    }

    ImU32 ToImU32(ImVec4 color, float alpha = 1.0f) {
        color.w = alpha;
        return ImGui::ColorConvertFloat4ToU32(color);
    }

    void UpdatePlanetDiagnostics(Crescendo::Voxel::VoxelPlanetComponent& planet,
                                 const Crescendo::Voxel::ChunkMesh& mesh) {
        planet.diagnostics.generatorVersion = mesh.generatorVersion;
        planet.diagnostics.rings = mesh.rings;
        planet.diagnostics.sectors = mesh.sectors;
        planet.diagnostics.gridResolution = mesh.gridResolution;
        planet.diagnostics.seed = mesh.seed;
        planet.diagnostics.evaluatedCells = mesh.evaluatedCells;
        planet.diagnostics.chunkCount = mesh.chunkCount;
        planet.diagnostics.vertexCount = static_cast<uint32_t>(mesh.vertices.size());
        planet.diagnostics.indexCount = static_cast<uint32_t>(mesh.indices.size());
        planet.diagnostics.triangleCount = mesh.triangleCount;
        planet.diagnostics.skippedDegenerateTriangles = mesh.skippedDegenerateTriangles;
        planet.diagnostics.normalFallbacks = mesh.normalFallbacks;
        planet.diagnostics.nonFiniteNormals = mesh.nonFiniteNormals;
    }

    const char* HierarchyLabel(const CBaseEntity& entity) {
        if (!entity.targetName.empty()) return entity.targetName.c_str();
        if (entity.className == "prop_submesh") return "Mesh surface";
        return entity.className.c_str();
    }

    void DrawHierarchyIcon(const CBaseEntity& entity, ImVec2 center) {
        auto* draw = ImGui::GetWindowDrawList();
        const float r = ImGui::GetFontSize() * 0.41f;
        const auto pt = [&](float x, float y) { return ImVec2(center.x + r * x, center.y + r * y); };
        const auto& type = entity.className;
        const ImU32 accent = ImGui::GetColorU32(ImGuiCol_CheckMark);
        const ImU32 neutral = ImGui::GetColorU32(ImGuiCol_TextDisabled);
        if (type == "road_spline") {
            draw->AddLine(pt(-.85f, .8f), pt(0, -.55f), accent, 1.5f);
            draw->AddLine(pt(0, -.55f), pt(.85f, -.2f), accent, 1.5f);
            draw->AddCircleFilled(pt(-.85f, .8f), 1.9f, accent);
            draw->AddCircleFilled(pt(.85f, -.2f), 1.9f, accent);
        } else if (type == "landscape_terrain" || entity.roadTerrain) {
            draw->AddTriangle(pt(-1, .65f), pt(-.1f, -.8f), pt(1, .65f), accent);
        } else if (type == "light_probe") {
            draw->AddQuad(pt(0, -1), pt(1, 0), pt(0, 1), pt(-1, 0), accent);
            draw->AddCircleFilled(center, 1.35f, accent);
        } else if (type.compare(0, 6, "light_") == 0 || type == "env_sky") {
            draw->AddCircle(center, r * .46f, accent);
            for (const auto& ray : {ImVec2(1, 0), ImVec2(0, 1), ImVec2(-1, 0), ImVec2(0, -1)})
                draw->AddLine(pt(ray.x * .67f, ray.y * .67f), pt(ray.x, ray.y), accent);
        } else if (entity.modelIndex >= 0) {
            draw->AddRect(pt(-.83f, -.75f), pt(.83f, .75f), neutral, 1.0f);
            draw->AddLine(pt(-.8f, .38f), pt(.43f, -.74f), neutral);
        } else {
            draw->AddCircle(center, r * .7f, neutral);
            draw->AddCircleFilled(center, 1.2f, neutral);
        }
    }

    void DrawSpawnMarker(const CBaseEntity& spawn, const Camera& camera, const glm::mat4& view,
                         const glm::mat4& projection, ImVec2 pos, ImVec2 size, ImVec4 color) {
        const glm::vec3 relative = glm::vec3(spawn.origin - camera.Position);
        const glm::vec4 clip = projection * view * glm::vec4(relative, 1.0f);
        if (clip.w <= 0.0001f) return;
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        if (ndc.z < -1.0f || ndc.z > 1.0f) return;
        const ImVec2 center(pos.x + (0.5f + 0.5f * ndc.x) * size.x,
                            pos.y + (0.5f - 0.5f * ndc.y) * size.y);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImU32 tint = ImGui::ColorConvertFloat4ToU32(color);
        constexpr float radius = 9.0f;
        draw->AddLine(ImVec2(center.x - radius, center.y), ImVec2(center.x + radius, center.y), tint, 2.0f);
        draw->AddLine(ImVec2(center.x, center.y - radius), ImVec2(center.x, center.y + radius), tint, 2.0f);
        draw->AddCircle(center, radius, tint, 12, 1.5f);
    }

    void DrawLightGuide(const CBaseEntity& light, const Camera& camera, const glm::mat4& view,
                        ImVec2 pos, ImVec2 size, ImVec4 color) {
        const glm::vec3 origin(light.origin - camera.Position);
        const glm::quat orientation = light.Rotation();
        const glm::vec3 right = orientation * glm::vec3(1, 0, 0);
        const glm::vec3 up = orientation * glm::vec3(0, 1, 0);
        const glm::vec3 axis = orientation * glm::vec3(0, 0, -1);
        const glm::mat4 viewProj = camera.GetProjectionMatrix(size.x / size.y) * view;
        ImDrawList* draw = ImGui::GetWindowDrawList();

        const auto project = [&](const glm::vec4& clip) {
            return ImVec2(pos.x + (0.5f + 0.5f * clip.x / clip.w) * size.x,
                          pos.y + (0.5f - 0.5f * clip.y / clip.w) * size.y);
        };
        const auto line = [&](glm::vec4 a, glm::vec4 b, ImU32 tint) {
            if (a.w < camera.nearClip && b.w < camera.nearClip) return;
            if (a.w < camera.nearClip) a = glm::mix(a, b, (camera.nearClip - a.w) / (b.w - a.w));
            if (b.w < camera.nearClip) b = glm::mix(b, a, (camera.nearClip - b.w) / (a.w - b.w));
            draw->AddLine(project(a), project(b), tint);
        };

        constexpr int segments = 24;
        const glm::vec4 apex = viewProj * glm::vec4(origin, 1.0f);
        const auto ring = [&](float degrees, ImU32 tint, bool spokes) {
            const float halfAngle = glm::radians(degrees);
            const float radius = light.spotLight.range * glm::sin(halfAngle);
            const glm::vec3 center = origin + axis * (light.spotLight.range * glm::cos(halfAngle));
            glm::vec4 previous = viewProj * glm::vec4(center + radius * right, 1.0f);
            for (int i = 1; i <= segments; ++i) {
                const float angle = glm::two_pi<float>() * i / segments;
                const glm::vec3 point = center + radius * (right * glm::cos(angle) + up * glm::sin(angle));
                const glm::vec4 next = viewProj * glm::vec4(point, 1.0f);
                line(previous, next, tint);
                if (spokes && i % (segments / 4) == 0) line(apex, next, tint);
                previous = next;
            }
        };

        draw->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
        if (light.className == "light_probe") {
            const glm::vec3 halfSize = glm::abs(light.scale) * 0.5f;
            const auto box = [&](glm::vec3 extent, ImU32 tint) {
                glm::vec4 corners[8];
                for (int i = 0; i < 8; ++i) {
                    const glm::vec3 offset(i & 1 ? extent.x : -extent.x,
                                           i & 2 ? extent.y : -extent.y,
                                           i & 4 ? extent.z : -extent.z);
                    corners[i] = viewProj * glm::vec4(origin + orientation * offset, 1.0f);
                }
                for (int i = 0; i < 8; ++i) {
                    for (int mask : {1, 2, 4}) {
                        if (!(i & mask)) line(corners[i], corners[i | mask], tint);
                    }
                }
            };
            const auto tint = ToImU32(color, light.ambientProbe.enabled ? 0.8f : 0.3f);
            box(halfSize, tint);
            const float blend = std::min({light.ambientProbe.blendDistance, halfSize.x, halfSize.y, halfSize.z});
            if (light.ambientProbe.enabled && blend > 0.0f && glm::all(glm::greaterThan(halfSize, glm::vec3(blend)))) {
                box(halfSize - glm::vec3(blend), ToImU32(color, 0.45f));
            }
            if (apex.w >= camera.nearClip) draw->AddCircle(project(apex), 8.0f, tint, 16, 1.5f);
        } else if (light.className == "light_area_rect") {
            const auto x = right * (light.scale.x * 0.5f);
            const auto y = up * (light.scale.y * 0.5f);
            const glm::vec3 corners[] = {origin - x - y, origin + x - y, origin + x + y, origin - x + y};
            const auto tint = ToImU32(color, 0.8f);
            for (int i = 0; i < 4; ++i) {
                line(viewProj * glm::vec4(corners[i], 1), viewProj * glm::vec4(corners[(i + 1) % 4], 1), tint);
            }
            line(apex, viewProj * glm::vec4(origin + axis, 1), tint);
        } else {
            ring(light.spotLight.outerCone, ToImU32(color, 0.8f), true);
            if (light.spotLight.innerCone > 0.0f && light.spotLight.innerCone < light.spotLight.outerCone) {
                ring(light.spotLight.innerCone, ToImU32(color, 0.45f), false);
            }
        }
        draw->PopClipRect();
    }

}


    std::vector<ConsoleMessage> consoleLog;
    std::unordered_map<std::string, float*> floatConVars;

    void AddLog(const std::string& message, ImVec4 color) {
        consoleLog.push_back({ message, color });
    }

    class ConsoleOutStream : public std::streambuf {
    public:
        ConsoleOutStream(std::streambuf* original) : originalStream(original) {}
    protected:
        virtual int_type overflow(int_type c) override {
            if (c != traits_type::eof()) {
                char ch = static_cast<char>(c);
                if (ch == '\n') {
                    AddLog(buffer, EditorThemeSystem::GetPalette().secondaryText);
                    buffer.clear();
                } else {
                    buffer += ch;
                }
                if (originalStream) originalStream->sputc(ch);
            }
            return c;
        }
    private:
        std::string buffer;
        std::streambuf* originalStream;

    };

    // Global pointers to hold our streams
    static std::streambuf* g_OriginalCount = nullptr;
    static ConsoleOutStream* g_ConsoleStream = nullptr;

    // --- HELPER FUNCTIONS ---
    static void check_vk_result(VkResult err) {
        if (err == 0) return;
        std::cerr << "[ImGui] Vulkan Error: VkResult = " << err << std::endl;
        if (err < 0) abort();
    }

    void Console::AddLog(const char* fmt, ...) {
        int old_size = Buf.size();
        va_list args;
        va_start(args, fmt);
        Buf.appendfv(fmt, args);
        va_end(args);
        for (int new_size = Buf.size(); old_size < new_size; old_size++)
            if (Buf[old_size] == '\n') LineOffsets.push_back(old_size + 1);

        if (AutoScroll) ScrollToBottom = true;
    }

    void Console::Draw(const char* title, bool* p_open) {
        ImGui::SetNextWindowSize(ImVec2(520, 600), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin(title, p_open)) {
            ImGui::End();
            return;
        }

        if (ImGui::BeginPopup("Options")) {
            ImGui::Checkbox("Auto-scroll", &AutoScroll);
            if (ImGui::Button("Clear")) Clear();
            ImGui::EndPopup();
        }

        if (ImGui::Button("Options")) ImGui::OpenPopup("Options");
        ImGui::SameLine();
        bool clear = ImGui::Button("Clear");
        if (clear) Clear();
        ImGui::SameLine();
        bool copy = ImGui::Button("Copy");

        ImGui::Separator();
        ImGui::BeginChild("ScrollingRegion", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);

        if (clear) Clear();
        if (copy) ImGui::LogToClipboard();

        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4, 1));
        const char* buf = Buf.begin();
        const char* buf_end = Buf.end();

        if (Filter.IsActive()) {
            for (int line_no = 0; line_no < LineOffsets.Size; line_no++) {
                const char* line_start = buf + LineOffsets[line_no];
                const char* line_end = (line_no + 1 < LineOffsets.Size) ? (buf + LineOffsets[line_no + 1] - 1) : buf_end;
                if (Filter.PassFilter(line_start, line_end))
                    ImGui::TextUnformatted(line_start, line_end);
            }
        } else {
            ImGuiListClipper clipper;
            clipper.Begin(LineOffsets.Size);
            while (clipper.Step()) {
                for (int line_no = clipper.DisplayStart; line_no < clipper.DisplayEnd; line_no++) {
                    const char* line_start = buf + LineOffsets[line_no];
                    const char* line_end = (line_no + 1 < LineOffsets.Size) ? (buf + LineOffsets[line_no + 1] - 1) : buf_end;
                    ImGui::TextUnformatted(line_start, line_end);
                }
            }
            clipper.End();
        }
        ImGui::PopStyleVar();

        if (ScrollToBottom && ImGui::GetScrollY() >= ImGui::GetScrollMaxY())
            ImGui::SetScrollHereY(1.0f);

        ScrollToBottom = false;
        ImGui::EndChild();
        ImGui::End();
    }

    // --- CONSTRUCTOR / DESTRUCTOR ---
    EditorUI::EditorUI(bool standaloneGame) : runtimeOnly(standaloneGame) {
        fluxWorkspace = std::make_unique<FluxWorkspace>();
        groveTreeEditor = std::make_unique<GroveTreeEditor>();
        mCurrentGizmoOperation = ImGuizmo::TRANSLATE;
        mCurrentGizmoMode = ImGuizmo::WORLD;
        activeSynthParams = SoundSynth::GetPresetCannon();
        std::snprintf(synthTargetFilepath, sizeof(synthTargetFilepath), "%s", activeSynthParams.targetFilepath.c_str());
        sequencerNotes = {
            {60, 0, 1}, {60, 1, 1}, {67, 2, 1}, {67, 3, 1},
            {69, 4, 1}, {69, 5, 1}, {67, 6, 1},
            {65, 8, 1}, {65, 9, 1}, {64, 10, 1}, {64, 11, 1},
            {62, 12, 1}, {62, 13, 1}, {60, 14, 1}
        };
        synthWaveformDirty = true;
    }

    EditorUI::~EditorUI() = default;


    // --- GUI SHUTDOWN ---
    void EditorUI::Initialize(RenderingServer* renderer, SDL_Window* window, VkInstance instance, VkPhysicalDevice physicalDevice, VkDevice device, VkQueue graphicsQueue, uint32_t queueFamilyIndex, VkRenderPass renderPass, uint32_t imageCount) {
        this->rendererRef = renderer;
        if (fluxWorkspace) fluxWorkspace->SetRenderer(renderer);
        sceneManager = std::make_unique<SceneManager>(renderer);

        VkDescriptorPoolSize pool_sizes[] = {
            { VK_DESCRIPTOR_TYPE_SAMPLER, 1000 },
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1000 },
            { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1000 },
            { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1000 },
            { VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1000 },
            { VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1000 },
            { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1000 },
            { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1000 },
            { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1000 },
            { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1000 },
            { VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1000 }
        };

        VkDescriptorPoolCreateInfo pool_info = {};
        pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
        pool_info.maxSets = 1000 * 11;
        pool_info.poolSizeCount = (uint32_t)std::size(pool_sizes);
        pool_info.pPoolSizes = pool_sizes;

        if (vkCreateDescriptorPool(device, &pool_info, nullptr, &imguiPool) != VK_SUCCESS) {
            throw std::runtime_error("Failed to create ImGui Descriptor Pool");
        }

        g_OriginalCount = std::cout.rdbuf();
        g_ConsoleStream = new ConsoleOutStream(g_OriginalCount);
        std::cout.rdbuf(g_ConsoleStream);

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
#ifndef __EMSCRIPTEN__
        iniPath = VirtualFileSystem::PrepareUserFile("spectra/imgui.ini").string();
        io.IniFilename = iniPath.empty() ? nullptr : iniPath.c_str();
#endif
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

        EditorThemeSystem::Apply();

        ImGui_ImplSDL2_InitForVulkan(window);
        
        ImGui_ImplVulkan_InitInfo init_info = {};
        init_info.Instance = instance;
        init_info.PhysicalDevice = physicalDevice;
        init_info.Device = device;
        init_info.QueueFamily = queueFamilyIndex;
        init_info.Queue = graphicsQueue;
        init_info.PipelineCache = VK_NULL_HANDLE;
        init_info.DescriptorPool = imguiPool;
        init_info.MinImageCount = 2;
        init_info.ImageCount = imageCount;
        init_info.Allocator = nullptr;
        init_info.CheckVkResultFn = check_vk_result;

        init_info.PipelineInfoMain.RenderPass = renderPass; 
        init_info.PipelineInfoMain.Subpass = 0;
        init_info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT; 

        ImGui_ImplVulkan_Init(&init_info);

        // --- LOAD ASSET BROWSER ICONS ---
        // Make sure these files are placed inside your assets/icons/ folder!
    
    }

    void EditorUI::Shutdown(VkDevice device) {
        ResetEditHistory();
        historyScene = nullptr;
        if (fluxWorkspace) fluxWorkspace->SetRenderer(nullptr);
        sceneManager.reset();
        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplSDL2_Shutdown(); 
        if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
        if (imguiPool != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device, imguiPool, nullptr);
            imguiPool = VK_NULL_HANDLE;
        }

        // RESTORE STD::COUT
        if (g_OriginalCount) {
            std::cout.rdbuf(g_OriginalCount);
            delete g_ConsoleStream;
            g_ConsoleStream = nullptr;
            g_OriginalCount = nullptr;
        }
    }
    
    VkDescriptorSet EditorUI::RegisterTexture(VkSampler sampler, VkImageView view) {
        return ImGui_ImplVulkan_AddTexture(sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }

    void EditorUI::UnregisterTexture(VkDescriptorSet descriptor) {
        ImGui_ImplVulkan_RemoveTexture(descriptor);
    }

    void EditorUI::DrawMaterialSphere(const CBaseEntity& material) {
        const float size = std::clamp(ImGui::GetContentRegionAvail().x, 1.0f, 256.0f);
        if (!ImGui::IsRectVisible(ImVec2(size, size))) {
            ImGui::Dummy(ImVec2(size, size));
            return;
        }
        ImGui::InvisibleButton("##MaterialOrbit", ImVec2(size, size));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
            const auto delta = ImGui::GetIO().MouseDelta;
            materialYaw = std::remainder(materialYaw - delta.x * .012f, glm::two_pi<float>());
            materialPitch = std::clamp(materialPitch + delta.y * .012f, -1.4f, 1.4f);
        }
        const auto image = rendererRef->requestMaterialSphere(material, materialYaw, materialPitch);
        if (image) {
            ImGui::GetWindowDrawList()->AddImage((ImTextureID)image, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        } else {
            ImGui::GetWindowDrawList()->AddText(ImGui::GetItemRectMin(), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                               "Preview unavailable");
        }
        ImGui::SetItemTooltip("Drag to orbit the studio preview.");
    }

    void EditorUI::DrawChildMaterials(const CBaseEntity& entity) {
        const auto* parent = entity.moveParent;
        // Once a primitive is selected, keep its siblings accessible without selecting the parent again.
        const auto& group = parent && (parent->modelPath.empty() || parent->modelPath == entity.modelPath)
            ? *parent : entity;
        if (group.children.empty()) return;
        ImGui::SetNextItemWidth(-1.0f);
        if (!ImGui::BeginCombo("##ChildMaterials", "Child Materials")) return;
        const auto visitDraws = [&](auto&& visit, const CBaseEntity& owner) -> void {
            for (const auto* child : owner.children) {
                if (child->modelIndex >= 0) {
                    ImGui::PushID(child->index);
                    const auto& name = child->targetName.empty() ? owner.targetName : child->targetName;
                    auto label = name.empty() ? child->className : name;
                    if (child->modelMesh >= 0) {
                        label += " - mesh " + std::to_string(child->modelMesh)
                            + " / primitive " + std::to_string(child->modelPrimitive);
                    }
                    if (ImGui::Selectable(label.c_str(), child == &entity)) selectedObjectIndex = child->index;
                    ImGui::PopID();
                }
                visit(visit, *child);
            }
        };
        visitDraws(visitDraws, group);
        ImGui::EndCombo();
    }

    void EditorUI::PrepareProjectChange() {
        CancelTerrainStroke();
        ResetEditHistory();
        historyScene = nullptr;
        treeAssetPath[0] = '\0';
        groveSpeciesPath[0] = '\0';
        grovePlacementId[0] = '\0';
        grovePlacementSpecies = 0;
        grovePlacementVariant = 0;
        grovePlacementYaw = 0.0f;
        grovePlacementScale = 1.0f;
        grovePlacementWindPhase = 0.0f;
        groveSelectedManualId.clear();
        groveManualEditPosition = glm::dvec3(0.0);
        groveManualEditYaw = 0.0f;
        groveManualEditScale = 1.0f;
        groveManualEditWindPhase = 0.0f;
        groveSelectedRecipe = -1;
        groveRecipeDraft = {};
        groveRecipeId[0] = '\0';
        groveStatus.clear();
        groveStatusError = false;
        activeTagPath.clear();
        activeTagData.clear();
        materialPresetPreviews.clear();
        materialPresets.clear();
        selectedMaterialPreset = -1;
        materialPresetName[0] = '\0';
        materialLibraryStatus.clear();
        materialTexturePath[0] = '\0';
        materialTextureError = nullptr;
        retroSettingsError = shadowSettingsError = false;
        pendingRetroHeight = 0;
        textureFilteringError = nullptr;
        if (fluxWorkspace) fluxWorkspace->Reset();
        if (groveTreeEditor) groveTreeEditor->Reset();
    }

    void EditorUI::ReleaseProjectResources() {
        sceneManager->Clear();
    }

    void EditorUI::SetProjectRoot(const std::string& root) {
        PrepareProjectChange();
        projectRoot = root;
        assetRoot = root.empty() ? std::string{} : "project://assets";
        currentAssetDirectory = assetRoot;
        if (fluxWorkspace) fluxWorkspace->SetProjectRoot(projectRoot);
    }

    void EditorUI::OpenFluxWorkspaceAsset(const std::string& assetPath) {
        showFluxWorkspace = true;
        if (fluxWorkspace) fluxWorkspace->RequestOpenAsset(assetPath);
    }

    bool EditorUI::SetFluxWorkspacePreviewEnabled(bool enabled) {
        return fluxWorkspace && fluxWorkspace->SetPreviewEnabled(enabled);
    }

    void EditorUI::GatherBillboards(BillboardSink& sink) {
        if (fluxWorkspace) fluxWorkspace->GatherPreviewBillboards(sink);
    }

    void EditorUI::ResetEditHistory() {
        editHistory.Clear();
        SelectRoad(nullptr);
        SelectTerrain(nullptr);
        terrainHistoryTargets.clear();
        gradeTarget = nullptr;
        selectedObjectIndex = -1;
        grovePlacementSpecies = 0;
        grovePlacementVariant = 0;
        grovePlacementWindPhase = 0.0f;
        groveSelectedRecipe = -1;
        groveRecipeDraft = {};
        groveRecipeId[0] = '\0';
    }

    void EditorUI::ApplyEditHistory(EditorCommandHistory::Direction direction) {
        CancelTerrainStroke();
        if (direction == EditorCommandHistory::Direction::Undo) {
            if (editHistory.CanUndo() && !editHistory.Undo())
                AddLog("Could not undo the last edit.");
        } else {
            if (editHistory.CanRedo() && !editHistory.Redo())
                AddLog("Could not redo the next edit.");
        }
    }

    void EditorUI::DrawPlayToolbar(EngineState& engineState) {
        const auto& palette = EditorThemeSystem::GetPalette();
        const auto* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + viewport->Size.x * 0.5f, viewport->Pos.y + 25.0f),
                                ImGuiCond_Always, ImVec2(0.5f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, WithAlpha(palette.raisedSurface, 0.98f));
        ImGui::Begin("Toolbar", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);

        const ImVec4 active = WithAlpha(palette.selected, 0.45f);
        const bool playing = engineState == EngineState::Playing;
        const bool paused = engineState == EngineState::Paused;
        const bool stopped = engineState == EngineState::Editor;
        const ImVec2 size(82.0f, 0.0f);

        if (playing) ImGui::PushStyleColor(ImGuiCol_Button, active);
        ImGui::BeginDisabled(playing);
        if (ImGui::Button(playing ? "Playing" : (paused ? "Resume" : "Play"), size))
            engineState = EngineState::Playing;
        ImGui::EndDisabled();
        if (playing) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(playing ? "Simulation running" : (paused ? "Resume simulation" : "Start simulation"));

        ImGui::SameLine(0.0f, 4.0f);
        if (paused) ImGui::PushStyleColor(ImGuiCol_Button, active);
        ImGui::BeginDisabled(!playing);
        if (ImGui::Button("Pause", size)) engineState = EngineState::Paused;
        ImGui::EndDisabled();
        if (paused) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(paused ? "Simulation paused" : "Pause simulation");

        ImGui::SameLine(0.0f, 4.0f);
        if (stopped) ImGui::PushStyleColor(ImGuiCol_Button, active);
        ImGui::BeginDisabled(stopped);
        if (ImGui::Button("Stop", size)) engineState = EngineState::Editor;
        ImGui::EndDisabled();
        if (stopped) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(stopped ? "Simulation stopped" : "Stop and return to editor");

        ImGui::End();
        ImGui::PopStyleColor();
    }

    void EditorUI::Prepare(Scene* scene, Camera& camera, VkDescriptorSet viewportDescriptor,
                           EngineState& engineState, const ProjectFrame& projectFrame) {
        if (historyScene != scene) {
            ResetEditHistory();
            historyScene = scene;
        }
        if (!scene) return;

        
        ImGui_ImplVulkan_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        
        ImGuizmo::BeginFrame();

        ImGuiIO& io = ImGui::GetIO();
        const EditorThemePalette& themePalette = EditorThemeSystem::GetPalette();

        auto* project = projectFrame.project;
        const auto* policy = projectFrame.policy;
        auto* session = engineState == EngineState::Editor || !policy ? nullptr : project;
        const bool projectFullscreen = session && policy->fullscreen;
        const auto leavePlay = [&] {
            if (runtimeOnly) {
                SDL_Event event{};
                event.type = SDL_QUIT;
                SDL_PushEvent(&event);
            } else {
                engineState = EngineState::Editor;
            }
        };

        if (projectFullscreen || runtimeOnly) {
            io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
            selectedObjectIndex = -1;
            SelectRoad(nullptr);
            SelectTerrain(nullptr);
            const auto* viewport = ImGui::GetMainViewport();
            const glm::vec2 position(viewport->Pos.x, viewport->Pos.y);
            const glm::vec2 size(viewport->Size.x, viewport->Size.y);
            ImGui::SetNextWindowPos(viewport->Pos);
            ImGui::SetNextWindowSize(viewport->Size);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
            ImGui::Begin("##RuntimeView", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking |
                                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs);
            // This backdrop must stay behind the toolbar when switching from the editor.
            ImGui::BringWindowToDisplayBack(ImGui::GetCurrentWindow());
            lastViewportSize = size;
            ImGui::Image((ImTextureID)viewportDescriptor, viewport->Size);
            if (session) session->DrawViewportOverlay(position, size, *ImGui::GetWindowDrawList());
            ImGui::End();
            ImGui::PopStyleVar();

            if (!projectFullscreen && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) leavePlay();
            if (session && engineState == EngineState::Playing &&
                session->DrawInterface(*scene, projectRoot, position, size, runtimeOnly)) leavePlay();
            if (!runtimeOnly && engineState != EngineState::Editor) DrawPlayToolbar(engineState);
            if (projectFrame.sceneVfx) projectFrame.sceneVfx->SetWorkspacePreviewEntity(nullptr);
            ImGui::Render();
            return;
        }

        if (engineState == EngineState::Playing && session && policy->captureMouse)
            io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
        else
            io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;

        // --- HOTKEYS & STATE MANAGEMENT ---
        

        // Toggle Console with '~'
        if (ImGui::IsKeyPressed(ImGuiKey_GraveAccent, false)) {
            showConsole = !showConsole;
            // Auto-pause if we open the console while playing
            if (showConsole && engineState == EngineState::Playing) {
                engineState = EngineState::Paused;
            }
        }

        // Toggle Pause Menu with 'ESC'
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            CancelTerrainStroke();
            terrainSampling = false;
            if (terrainTool == TerrainTool::Extend) terrainTool = TerrainTool::Sculpt;
            if (engineState == EngineState::Playing) {
                engineState = EngineState::Paused;
            } else if (engineState == EngineState::Paused) {
                engineState = EngineState::Playing;
                showConsole = false; // Close console when resuming
            }
        } 

        // --- EDITOR CAMERA INPUT ---
        // ONLY allow camera movement if we are actually in Editor Mode!
        if (engineState == EngineState::Editor) {
            if (!io.WantCaptureKeyboard || ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
                if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
                    if (io.MouseWheel != 0.0f) {
                        camera.MovementSpeed *= std::pow(1.25f, io.MouseWheel);
                        camera.MovementSpeed = glm::clamp(camera.MovementSpeed, 1.0f, 10000000.0f);
                    }

                    camera.Rotate(-io.MouseDelta.x, -io.MouseDelta.y); 
                    
                    // CLAMP THE DELTA TIME: Never allow a frame step larger than 50ms
                    float safeDelta = io.DeltaTime;
                    if (safeDelta > 0.05f) safeDelta = 0.05f;
                    float moveSpeed = camera.MovementSpeed * safeDelta; 
                    if (ImGui::IsKeyDown(ImGuiKey_LeftShift)) moveSpeed *= 3.0f; 
                    if (ImGui::IsKeyDown(ImGuiKey_W)) camera.Position += camera.Front * moveSpeed;
                    if (ImGui::IsKeyDown(ImGuiKey_S)) camera.Position -= camera.Front * moveSpeed;
                    if (ImGui::IsKeyDown(ImGuiKey_D)) camera.Position += camera.Right * moveSpeed;
                    if (ImGui::IsKeyDown(ImGuiKey_A)) camera.Position -= camera.Right * moveSpeed;
                    if (ImGui::IsKeyDown(ImGuiKey_Q)) camera.Position += camera.WorldUp * moveSpeed; 
                    if (ImGui::IsKeyDown(ImGuiKey_E)) camera.Position -= camera.WorldUp * moveSpeed; 
                }
            }
        }

        const bool canUseHistory = engineState == EngineState::Editor && !io.WantTextInput;
        using EditDirection = EditorCommandHistory::Direction;
        if (engineState == EngineState::Editor) {
            constexpr auto route = ImGuiInputFlags_RouteGlobal;
            const bool undo = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, route);
            const bool redo = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, route);
            const bool redoAlt = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, route);
            if (canUseHistory) {
                if (undo) ApplyEditHistory(EditDirection::Undo);
                else if (redo || redoAlt) ApplyEditHistory(EditDirection::Redo);
            }
        }

        // CTRL + A Add Menu
        if (!io.WantTextInput && ImGui::IsKeyDown(ImGuiKey_LeftCtrl) && ImGui::IsKeyPressed(ImGuiKey_A)) {
            ImGui::OpenPopup("AddEntityPopup");
        }

        if (ImGui::BeginPopup("AddEntityPopup")) {
            ImGui::TextDisabled("Add Entity...");
            ImGui::Separator();

            if (ImGui::MenuItem("Road Spline", nullptr, false, engineState == EngineState::Editor)) {
                auto* ent = scene->CreateEntity("road_spline");
                ent->targetName = "Road Spline";
                ent->roughness = 1.0f;
                ent->specularWeight = 0.2f;
                ent->albedoColor = glm::vec3(0.65f);
                ent->alphaMode = CBaseEntity::AlphaMode::Opaque;
                selectedObjectIndex = ent->index;
                SelectRoad(ent->AddComponent<RoadSplineComponent>(*rendererRef, *scene));
                roadTool = RoadTool::Place;
            }
            if (ImGui::MenuItem("Landscape Terrain", nullptr, false, engineState == EngineState::Editor)) {
                AddLandscapeTerrain(*scene, camera);
            }

            if (ImGui::MenuItem("Empty Prop")) {
                CBaseEntity* ent = scene->CreateEntity("prop_dynamic");
                ent->targetName = "New Prop";
                ent->origin = camera.Position + glm::dvec3(camera.Front * 5.0f);
                
                // Auto-attach core components
                ent->AddComponent<TransformComponent>();
                ent->AddComponent<MeshRendererComponent>();
                selectedObjectIndex = scene->entities.size() - 1; 
            }

            if (ImGui::MenuItem("Voxel Planet")) {
                CBaseEntity* planet = scene->CreateEntity("prop_dynamic");
                planet->targetName = "Voxel Planet";

                planet->AddComponent<TransformComponent>();
                planet->AddComponent<MeshRendererComponent>();
                planet->AddComponent<Crescendo::Voxel::VoxelPlanetComponent>();

                auto planetComp = planet->GetComponent<Crescendo::Voxel::VoxelPlanetComponent>();
                planetComp->settings.radius = 25000.0f;
                planetComp->settings.amplitude = 1500.0f;
                planetComp->settings.frequency = 0.00005f;
                planetComp->settings.seed = 0;
                planetComp->settings.revision = 0;
                planetComp->previewResolution = 64;

                Crescendo::Voxel::ChunkMesh planetMesh =
                    Crescendo::Voxel::VoxelGenerator::GeneratePlanetMesh(planetComp->settings, planetComp->previewResolution);
                UpdatePlanetDiagnostics(*planetComp, planetMesh);
                int modelIdx = sceneManager->GetRenderer()->acquireMesh("PROCEDURAL", "VoxelPlanet", planetMesh.vertices, planetMesh.indices);
                planet->modelIndex = modelIdx;

                float safeDistance = planetComp->settings.radius + 5000.0f;
                planet->origin = camera.Position + glm::dvec3(camera.Front * safeDistance);
                planet->albedoColor = glm::vec3(0.36f, 0.38f, 0.34f);
                planet->roughness = 0.92f;
                planet->metallic = 0.0f;
                planet->emission = 0.0f;
                scene->RefreshCaches();
                selectedObjectIndex = scene->entities.size() - 1;
            }

            if (ImGui::MenuItem("Point Light")) {
                CBaseEntity* point = scene->CreateEntity("light_point");
                point->targetName = "Point Light";
                point->albedoColor = glm::vec3(1.0f, 0.4f, 0.1f);               // Warm fire orange
                point->emission = 25.0f;  // Intensity
                point->scale.x = 15.0f;   // RADIUS: How far the light reaches!
                selectedObjectIndex = scene->entities.size() - 1;
            }
            
            if (ImGui::MenuItem("Spot Light")) {
                CBaseEntity* spot = scene->CreateEntity("light_spot");
                spot->targetName = "Spot Light";
                spot->origin = camera.Position + glm::dvec3(camera.Front * 5.0f);
                spot->emission = 12.0f;
                selectedObjectIndex = spot->index;
                mCurrentGizmoOperation = ImGuizmo::ROTATE;
            }

            if (ImGui::MenuItem("Rectangular Area Light")) {
                auto* light = scene->CreateEntity("light_area_rect");
                light->targetName = "Rectangular Area Light";
                light->origin = camera.Position + glm::dvec3(camera.Front * 5.0f);
                light->scale = glm::vec3(4.0f, 0.35f, 1.0f);
                light->emission = 8.0f;
                selectedObjectIndex = light->index;
                mCurrentGizmoOperation = ImGuizmo::TRANSLATE;
            }

            if (ImGui::MenuItem("Ambient Light Probe")) {
                auto* probe = scene->CreateEntity("light_probe");
                probe->targetName = "Ambient Light Probe";
                probe->origin = camera.Position + glm::dvec3(camera.Front * 5.0f);
                probe->scale = glm::vec3(6.0f, 6.0f, 4.0f);
                selectedObjectIndex = probe->index;
                mCurrentGizmoOperation = ImGuizmo::TRANSLATE;
            }

            if (ImGui::MenuItem("Directional Light (Sun)")) {
                CBaseEntity* sun = scene->CreateEntity("light_directional");
                sun->targetName = "Sun Light";
                sun->angles = glm::vec3(45.0f, -30.0f, 0.0f);
                sun->albedoColor = glm::vec3(1.0f, 0.95f, 0.9f); // Warm sunlight
                sun->emission = 5.0f; // Intensity
                selectedObjectIndex = scene->entities.size() - 1;
            }
            
            if (ImGui::MenuItem("Atmosphere (Skybox)")) {
                CBaseEntity* sky = scene->CreateEntity("env_sky");
                sky->targetName = "Sky Environment";
                selectedObjectIndex = scene->entities.size() - 1;
            }

            if (ImGui::MenuItem("Player Spawn Point")) {
                CBaseEntity* spawner = scene->CreateEntity("spawn_point");
                spawner->targetName = "SpawnPoint";
                spawner->origin = camera.Position + glm::dvec3(camera.Front * 5.0f);
                spawner->scale = glm::vec3(1.0f);
                selectedObjectIndex = spawner->index;
                mCurrentGizmoOperation = ImGuizmo::TRANSLATE;
            }

            if (ImGui::MenuItem("VFX Effect")) {
                CBaseEntity* effect = scene->CreateEntity("env_vfx");
                effect->targetName = "VFX Effect";
                effect->origin = camera.Position + glm::dvec3(camera.Front * 5.0f);
                selectedObjectIndex = effect->index;
                mCurrentGizmoOperation = ImGuizmo::TRANSLATE;
            }

            if (project && engineState == EngineState::Editor) {
                if (auto* entity = project->DrawAddEntityMenu(*scene, *rendererRef))
                    selectedObjectIndex = entity->index;
            }

            if (ImGui::MenuItem("Network Manager")) {
                CBaseEntity* netNode = scene->CreateEntity("node_network");
                netNode->targetName = "Network Manager";

                // Set default network values
                netNode->isHost = true;
                netNode->networkPort = 7777;
                netNode->networkIP = "127.0.0.1";

                selectedObjectIndex = scene->entities.size() -1; // Auto-Select
            }
            
            ImGui::EndPopup();
        }

        // 2. DOCKSPACE & MENU
        const ImGuiID dockSpaceId = ImGui::GetID("MainDockSpace");
        const auto* mainViewport = ImGui::GetMainViewport();
        if (!ImGui::DockBuilderGetNode(dockSpaceId)) {
            ImGui::DockBuilderAddNode(dockSpaceId, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(dockSpaceId, mainViewport->WorkSize);
            ImGuiID center = dockSpaceId;
            ImGuiID inspector = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.26f, nullptr, &center);
            const ImGuiID hierarchy = ImGui::DockBuilderSplitNode(inspector, ImGuiDir_Up, 0.42f, nullptr, &inspector);
            const ImGuiID assets = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.22f, nullptr, &center);
            ImGui::DockBuilderDockWindow("Viewport", center);
            ImGui::DockBuilderDockWindow("Scene Hierarchy", hierarchy);
            ImGui::DockBuilderDockWindow("Inspector", inspector);
            ImGui::DockBuilderDockWindow("Project", assets);
            ImGui::DockBuilderFinish(dockSpaceId);
        }
        ImGui::DockSpaceOverViewport(dockSpaceId, mainViewport, ImGuiDockNodeFlags_PassthruCentralNode);

        const std::string dialogDirectory = projectRoot.empty() ? std::string(".") : projectRoot;
        const auto requestProjectChange = [&](ProjectRequest request) {
            if (fluxWorkspace && fluxWorkspace->IsDirty()) {
                pendingWorkspaceProjectRequest = std::move(request);
                showWorkspaceProjectConfirm = true;
            } else {
                projectFrame.request = std::move(request);
            }
        };
        const auto loadSky = [&]() {
            auto selection = pfd::open_file("Load Sky", dialogDirectory, {"HDR Files", "*.hdr"}).result();
            if (!selection.empty()) rendererRef->loadSkybox(selection[0], scene);
        };

        if (ImGui::BeginMainMenuBar()) {
            if (ImGui::BeginMenu("File")) {
                if (ImGui::MenuItem("Import Model")) {
                    auto selection = pfd::open_file("Select a file", dialogDirectory, std::vector<std::string>{ "All Models", "*.obj *.gltf *.glb", "GLTF", "*.gltf *.glb", "OBJ", "*.obj" }).result();
                    
                    if (!selection.empty() && rendererRef) {
                        std::string path = selection[0];
                        Crescendo::AssetLoader::loadModel(rendererRef, path, scene);
                    }
                }

                if (ImGui::MenuItem("Load Sky...", nullptr, false, rendererRef && scene)) loadSky();

                // Save Project
                if (ImGui::MenuItem("Save Project", "Ctrl+S")) {
                    // Use pfd::save_file instead of open_file, and declare the 'destination' string!
                    std::string destination = pfd::save_file("Choose file", dialogDirectory, std::vector<std::string>{ "JSON Files", "*.json" }).result();
                    
                    if (!destination.empty()) {
                        // Ensure it ends in json
                        if (destination.find(".json") == std::string::npos) destination += ".json";

                        SceneSerializer serializer(scene, rendererRef);
                        serializer.Serialize(destination);
                    }
                }

                // Load Project
                if (ImGui::MenuItem("Load Project", "Ctrl+O", false, engineState == EngineState::Editor)) {
        auto selection = pfd::open_file("Load Project", dialogDirectory, std::vector<std::string>{ "JSON Map Files", "*.json" }).result();
        if (!selection.empty()) {
            const std::string selectedScene = selection[0];
            std::string selectedRoot = VirtualFileSystem::DiscoverProjectRootForScene(selectedScene);
            if (!projectRoot.empty() && VirtualFileSystem::IsPathContained(projectRoot, selectedScene))
                selectedRoot = projectRoot;
            requestProjectChange({ProjectRequest::Action::Open, selectedScene, selectedRoot});
        }
                }

                ImGui::Separator();

                // Clear Scene
                if (ImGui::MenuItem("Clear Scene", nullptr, false, engineState == EngineState::Editor)) {
                    ResetEditHistory();
                    if (scene->physics) scene->physics->ClearEntityBodies();
                    scene->Clear(/*keepSky=*/true);
                }

                ImGui::Separator();

                if (ImGui::MenuItem("Close Project", nullptr, false,
                                    engineState == EngineState::Editor && !projectRoot.empty())) {
                    requestProjectChange({ProjectRequest::Action::Close, {}, {}});
                }

                if (ImGui::MenuItem("Exit", "Alt+F4")) {
                    SDL_Event quit_event; quit_event.type = SDL_QUIT; SDL_PushEvent(&quit_event);
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Edit")) {
                if (ImGui::MenuItem("Undo", "Ctrl+Z", false, canUseHistory && editHistory.CanUndo()))
                    ApplyEditHistory(EditDirection::Undo);
                if (ImGui::MenuItem("Redo", "Ctrl+Y / Ctrl+Shift+Z", false, canUseHistory && editHistory.CanRedo()))
                    ApplyEditHistory(EditDirection::Redo);
                ImGui::Separator();
                ImGui::MenuItem("Project Settings", nullptr, &showProjectSettingsWindow);
                if (ImGui::MenuItem("Deselect All", "Esc")) { selectedObjectIndex = -1; }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Window")) {
                ImGui::MenuItem("Engine Settings", nullptr, &showSettingsWindow);
                ImGui::MenuItem("Console", nullptr, &showConsole);
                ImGui::MenuItem("Audio Synthesizer", nullptr, &showAudioSynthWindow);
                ImGui::MenuItem("Flux Workspace", nullptr, &showFluxWorkspace,
                                engineState == EngineState::Editor);
                ImGui::MenuItem("Grove Vegetation", nullptr, &showGroveVegetationWindow,
                                engineState == EngineState::Editor);
                ImGui::MenuItem("Grove Studio", nullptr, &showGroveTreeEditorWindow,
                                engineState == EngineState::Editor);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Help")) {
                ImGui::MenuItem("About", NULL, &showAboutWindow);
                ImGui::EndMenu();
            }

            static float fpsTimer = 0.0f;
            static float displayFps = 0.0f;
            
            fpsTimer += io.DeltaTime;
            if (fpsTimer >= 0.1f) { 
                displayFps = io.Framerate;
                fpsTimer = 0.0f;
            }

            ImGui::SameLine(ImGui::GetWindowWidth() - 205.0f);
            ImGui::TextColored(themePalette.primaryText, "FPS %4.0f", displayFps);
            ImGui::SameLine();
            ImGui::TextDisabled("|");
            ImGui::SameLine();

            bool isConnected = false;
            if (scene) {
                for (auto* ent : scene->entities) {
                    if (ent && ent->className == "node_network" && ent->netServer) {
                        isConnected = ent->netServer->IsConnected();
                        break;
                    }
                }
            }

            const ImVec4 statusColor = isConnected ? themePalette.success : themePalette.warning;
            const float indicatorSize = 6.0f;
            ImVec2 indicatorMin = ImGui::GetCursorScreenPos();
            indicatorMin.y += (ImGui::GetTextLineHeight() - indicatorSize) * 0.5f;
            ImGui::GetWindowDrawList()->AddRectFilled(
                indicatorMin,
                ImVec2(indicatorMin.x + indicatorSize, indicatorMin.y + indicatorSize),
                ImGui::ColorConvertFloat4ToU32(statusColor));
            ImGui::Dummy(ImVec2(indicatorSize, ImGui::GetTextLineHeight()));
            ImGui::SameLine(0.0f, 4.0f);
            ImGui::TextColored(statusColor, "NET %s", isConnected ? "ONLINE" : "OFFLINE");

            ImGui::EndMainMenuBar();
        }

        DrawPlayToolbar(engineState);

        // --- 3. VIEWPORT WINDOW ---
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        ImVec2 viewportSize = ImGui::GetContentRegionAvail();
        ImVec2 viewportPos = ImGui::GetCursorScreenPos();
        this->lastViewportSize = glm::vec2(viewportSize.x, viewportSize.y);

        if (viewportDescriptor != VK_NULL_HANDLE) {
            ImGui::Image((ImTextureID)viewportDescriptor, viewportSize);
        }

        // Keep the rendered scene alive through this frame if its tab closes.
        std::shared_ptr<Scene> closingRenderedScene;
        if (ImGui::BeginTabBar("SceneTabs", ImGuiTabBarFlags_Reorderable | ImGuiTabBarFlags_AutoSelectNewTabs)) {

            // Loop through all currently open scenes
            auto openScenes = sceneManager->GetOpenScenes();
            for (auto& openScene : openScenes) {
            
                bool isOpen = true; 
                ImGuiTabItemFlags flags = (sceneManager->GetActiveScene() == openScene) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            
                if (ImGui::BeginTabItem(openScene->name.c_str(), &isOpen, flags)) {
                    if (sceneManager->GetActiveScene() != openScene) {
                        sceneManager->SetActiveScene(openScene);
                        ResetEditHistory();
                    }
                    ImGui::EndTabItem();
                }
            
                if (!isOpen) {
                    if (openScene.get() == scene) closingRenderedScene = openScene;
                    if (sceneManager->GetActiveScene() == openScene || closingRenderedScene == openScene)
                        ResetEditHistory();
                    sceneManager->CloseScene(openScene);
                }
            }
        
            // "+" button at the end to quickly make a new scene
            if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip)) {
                auto newTab = sceneManager->CreateScene("New Prefab");
                sceneManager->SetActiveScene(newTab);
                ResetEditHistory();
            }
        
            ImGui::EndTabBar();
        }

        // --- NEW SCENE MODAL ---
        /* 

        // Need to refactor this, putting a pin in it for now its not important
        // We will need to modularize this into its own component or module system 
        // Refactor the dynamic rendering before squashing this...
        
        if (showNewSceneModal) {
            ImGui::OpenPopup("Create New Scene");
        }

        if (ImGui::BeginPopupModal("Create New Scene", &showNewSceneModal, ImGuiWindowFlags_AlwaysAutoResize)) {
            static char sceneNameBuf[128] = "Untitled Scene";
            ImGui::InputText("Scene Name", sceneNameBuf, IM_ARRAYSIZE(sceneNameBuf));

            ImGui::Spacing();

            if (ImGui::Button("Create", ImVec2(120, 0))) {
                auto newScene = sceneManager->CreateScene(sceneNameBuf);

                // Bootstrap with default lighting so we don't spawn into a black void
                CBaseEntity* sky = newScene->CreateEntity("env_sky");
                sky->targetName = "Procedural Sky";
                sky->albedoColor = glm::vec3(0.5f, 0.7f, 1.0f);

                CBaseEntity* sun = newScene->CreateEntity("light_directional");
                sun->targetName = "Sun Light";
                sun->angles = glm::vec3(45.0f, -30.0f, 0.0f);
                sun->albedoColor = glm::vec3(1.0f, 0.95f, 0.9f);
                sun->emission = 5.0f;

                sceneManager->SetActiveScene(newScene);
                selectedObjectIndex = -1; // Deselect the old scene's objects

                showNewSceneModal = false;
                ImGui::CloseCurrentPopup();
                
                // Reset buffer for the next time we open it
                strcpy(sceneNameBuf, "Untitled Scene"); 
            }

            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(120, 0))) {
                showNewSceneModal = false;
                ImGui::CloseCurrentPopup();
            }

            ImGui::EndPopup();
        }
        */

        // --- GIZMOS ---
        // Hide authoring handles entirely if we are playtesting.
        const auto selectedEntity = [&]() -> CBaseEntity* {
            if (engineState != EngineState::Editor || selectedObjectIndex < 0 ||
                selectedObjectIndex >= static_cast<int>(scene->entities.size())) return nullptr;
            return scene->entities[selectedObjectIndex];
        };
        const auto syncTerrainSelection = [&]() {
            auto* entity = selectedEntity();
            SelectTerrain(entity ? entity->GetComponent<TerrainComponent>() : nullptr);
        };
        auto* viewportEntity = selectedEntity();
        SelectTerrain(viewportEntity ? viewportEntity->GetComponent<TerrainComponent>() : nullptr);
        auto* viewportRoad = viewportEntity ? viewportEntity->GetComponent<RoadSplineComponent>() : nullptr;
        SelectRoad(viewportRoad);
        if (viewportSize.x <= 0 || viewportSize.y <= 0) {
            CancelTerrainStroke();
        } else if (viewportRoad) {
            DrawRoadViewport(*viewportRoad, *scene, camera, viewportPos, viewportSize);
        } else if (selectedTerrain) {
            DrawTerrainViewport(*scene, *selectedTerrain, camera, viewportPos, viewportSize);
        } else if (engineState == EngineState::Editor) {
            ImGuizmo::SetOrthographic(false);
            ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
            ImGuizmo::SetRect(viewportPos.x, viewportPos.y, viewportSize.x, viewportSize.y);
                
            // 1. Grab your camera's exact RTE View Matrix
            glm::mat4 view = camera.GetViewMatrix();
            float aspect = viewportSize.x / viewportSize.y;
            
            // 2. Feed ImGuizmo a localized projection matrix to prevent 32-bit jitter
            glm::mat4 gizmoProj = glm::perspective(glm::radians(camera.fov), aspect, 1000.0f, 0.1f);
            for (CBaseEntity* entity : scene->entities) {
                if (!entity || entity->className != "spawn_point") continue;
                DrawSpawnMarker(*entity, camera, view, gizmoProj, viewportPos, viewportSize,
                                entity->index == selectedObjectIndex ? themePalette.selected
                                                                     : themePalette.primaryText);
            }
            
            if (selectedObjectIndex >= 0 && selectedObjectIndex < (int)scene->entities.size()) {
                CBaseEntity* ent = scene->entities[selectedObjectIndex];
                
                // 3. Hide the physical gizmo for global entities that don't need a transform
                if (ent && ent->className != "env_sky" && ent->className != "node_network") {
                    const bool isSpot = ent->className == "light_spot";
                    
                    // 4. Calculate 64-bit camera-relative position before downcasting
                    glm::vec3 relativePos = glm::vec3(ent->origin - camera.Position);
                    
                    glm::mat4 model = glm::mat4(1.0f);
                    model = glm::translate(model, relativePos);
                    model = glm::rotate(model, glm::radians(ent->angles.z), glm::vec3(0, 0, 1));
                    model = glm::rotate(model, glm::radians(ent->angles.y), glm::vec3(0, 1, 0));
                    model = glm::rotate(model, glm::radians(ent->angles.x), glm::vec3(1, 0, 0));
                    if (mCurrentGizmoOperation == ImGuizmo::SCALE)
                        model = glm::scale(model, glm::abs(PhysicsServer::NonSingularScale(ent->scale)));

                    if ((!isSpot || mCurrentGizmoOperation != ImGuizmo::SCALE) &&
                        ImGuizmo::Manipulate(glm::value_ptr(view), glm::value_ptr(gizmoProj),
                                            mCurrentGizmoOperation, mCurrentGizmoMode, glm::value_ptr(model))) {
                        if (mCurrentGizmoOperation == ImGuizmo::TRANSLATE) {
                            const glm::dvec3 delta = glm::dvec3(model[3]) - glm::dvec3(relativePos);
                            TranslateEntityHierarchy(*ent, delta, scene->physics);
                        } else if (mCurrentGizmoOperation == ImGuizmo::ROTATE) {
                            float translation[3], rotation[3], scale[3];
                            ImGuizmo::DecomposeMatrixToComponents(glm::value_ptr(model), translation, rotation, scale);
                            SetEntityHierarchyRotationScale(*ent, glm::make_vec3(rotation), ent->scale, scene->physics);
                        } else {
                            glm::vec3 scale;
                            for (int axis = 0; axis < 3; ++axis)
                                scale[axis] = std::copysign(glm::length(glm::vec3(model[axis])), ent->scale[axis]);
                            SetEntityHierarchyRotationScale(*ent, ent->angles, scale, scene->physics);
                        }
                    }
                    const bool isArea = ent->className == "light_area_rect";
                    if (isSpot || isArea || ent->className == "light_probe") {
                        DrawLightGuide(*ent, camera, view, viewportPos, viewportSize, themePalette.selected);
                    }
                }
            } 
        }

        // --- ADD THIS: DRAG TARGET ---
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")) {
                const char* path = (const char*)payload->Data;
                std::string ext = std::filesystem::path(path).extension().string();
            
                if (ext == ".glb" || ext == ".gltf" || ext == ".obj") {
                    size_t priorCount = scene->entities.size();
                    Crescendo::AssetLoader::loadModel(rendererRef, path, scene);

                    if (scene->entities.size() > priorCount) {
                        selectedObjectIndex = priorCount;
                        // Move the whole import, including lights, by the same offset.
                        const glm::dvec3 offset = camera.Position + glm::dvec3(camera.Front * 5.0f)
                            - scene->entities[priorCount]->origin;
                        for (size_t i = priorCount; i < scene->entities.size(); ++i) {
                            auto* imported = scene->entities[i];
                            imported->origin += offset;
                            if (scene->physics) {
                                scene->physics->ResetBody(imported->index, imported->origin, imported->angles);
                            }
                        }
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }
        const glm::vec2 position(viewportPos.x, viewportPos.y);
        const glm::vec2 size(viewportSize.x, viewportSize.y);
        if (engineState == EngineState::Editor && showGroveSurfaceOverlay && scene &&
            viewportSize.x > 0.0f && viewportSize.y > 0.0f) {
            DrawGroveSurfaceEligibilityOverlay(*scene, camera, viewportPos, viewportSize);
        }
        if (engineState == EngineState::Editor && showPlanetDiagnosticsOverlay && scene &&
            selectedObjectIndex >= 0 &&
            selectedObjectIndex < static_cast<int>(scene->entities.size())) {
            if (CBaseEntity* selected = scene->entities[static_cast<size_t>(selectedObjectIndex)]) {
                if (const auto* planet = selected->GetComponent<Crescendo::Voxel::VoxelPlanetComponent>()) {
                    ImDrawList* overlayDraw = ImGui::GetWindowDrawList();
                    const ImVec2 origin(viewportPos.x + 16.0f, viewportPos.y + 16.0f);
                    const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);
                    const auto& diagnostics = planet->diagnostics;
                    char firstLine[192];
                    char secondLine[192];
                    std::snprintf(firstLine, sizeof(firstLine),
                        "Planet preview  seed=%llu  gen=v%d  res=%d  grid=%d  cells=%u",
                        static_cast<unsigned long long>(planet->settings.seed),
                        diagnostics.generatorVersion,
                        planet->previewResolution,
                        diagnostics.gridResolution,
                        diagnostics.evaluatedCells);
                    std::snprintf(secondLine, sizeof(secondLine),
                        "verts=%u  tris=%u  skipped=%u  fallbacks=%u  badNormals=%u",
                        diagnostics.vertexCount,
                        diagnostics.triangleCount,
                        diagnostics.skippedDegenerateTriangles,
                        diagnostics.normalFallbacks,
                        diagnostics.nonFiniteNormals);
                    overlayDraw->AddText(origin, textColor, firstLine);
                    overlayDraw->AddText(ImVec2(origin.x, origin.y + 18.0f), textColor, secondLine);
                }
            }
        }
        if (session && engineState != EngineState::Editor)
            session->DrawViewportOverlay(position, size, *ImGui::GetWindowDrawList());

        ImGui::End(); // Closes "Viewport"
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        if (session && engineState != EngineState::Editor &&
            session->DrawInterface(*scene, projectRoot, position, size, runtimeOnly)) leavePlay();

        // --- 4. HIERARCHY & INSPECTOR ---
        
        if (ImGui::Begin("Scene Hierarchy")) {
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputTextWithHint("##HierarchySearch", "Search objects...", hierarchyFilter.InputBuf,
                                         IM_ARRAYSIZE(hierarchyFilter.InputBuf),
                                         ImGuiInputTextFlags_EscapeClearsAll)) {
                hierarchyFilter.Build();
            }
            ImGui::Separator();
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6, 1));
            const bool showRows = ImGui::BeginChild("Hierarchy Rows");
            if (scene && showRows) {
            const bool searching = hierarchyFilter.IsActive();
            const size_t entityCount = scene->entities.size();
            std::vector<bool> matches;
            if (searching) {
                matches.resize(entityCount);
                for (auto* entity : scene->entities) {
                    if (!entity || !hierarchyFilter.PassFilter(HierarchyLabel(*entity))) continue;
                    for (auto* ancestor = entity; ancestor && !matches[ancestor->index]; ancestor = ancestor->moveParent)
                        matches[ancestor->index] = true;
                }
                // Opening search results must not overwrite the ordinary tree's expansion state.
                ImGui::PushID("Search results");
            }
            const auto visible = [&](const CBaseEntity* entity) { return !searching || matches[entity->index]; };
            int deleteIndex = -1;
            const auto drawEntity = [&](const auto& self, CBaseEntity* ent) -> void {
                const int i = ent->index;
                const char* displayLabel = HierarchyLabel(*ent);
                ImGui::PushID(ent);
                const bool branch = std::any_of(ent->children.begin(), ent->children.end(), visible);
                constexpr auto rowFlags = ImGuiTreeNodeFlags_SpanFullWidth | ImGuiTreeNodeFlags_OpenOnArrow |
                    ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_FramePadding;
                auto flags = rowFlags | (branch ? 0 : ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen);
                if (selectedObjectIndex == i) flags |= ImGuiTreeNodeFlags_Selected;
                if (searching && branch) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
                const ImVec2 start = ImGui::GetCursorScreenPos();
                const bool open = ImGui::TreeNodeEx("Object", flags, "   %s", displayLabel);
                const auto padding = ImGui::GetStyle().FramePadding;
                const float font = ImGui::GetFontSize();
                const float iconSpace = ImGui::CalcTextSize("   ").x;
                DrawHierarchyIcon(*ent, {start.x + font + 2 * padding.x + iconSpace * .4f,
                                         start.y + padding.y + font * .5f});
                if ((ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) ||
                    (ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter, false)))
                    selectedObjectIndex = i;
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                    ImGui::SetTooltip("%s\n%s  #%d", displayLabel, ent->className.c_str(), i);

                // --- RIGHT-CLICK CONTEXT MENU ---
                if (ImGui::BeginPopupContextItem()) {
                    selectedObjectIndex = (int)i;
                    ImGui::TextDisabled("%s", displayLabel);
                    ImGui::Separator();

                    if (ImGui::MenuItem("Duplicate", "Ctrl+D", false,
                                        ent->className != "road_spline" && !ent->HasComponent<TerrainComponent>())) {
                        CBaseEntity* orig = scene->entities[i];
                        CBaseEntity* clone = scene->CreateEntity(orig->className);
                        clone->targetName = orig->targetName + " (Copy)";
                        clone->modelIndex = orig->modelIndex;
                        clone->modelPath = orig->modelPath;
                        clone->modelMesh = orig->modelMesh;
                        clone->modelPrimitive = orig->modelPrimitive;
                        clone->textureID  = orig->textureID;
                        clone->materialTextureOverrides = orig->materialTextureOverrides;
                        clone->materialTextureSource = orig->materialTextureSource;
                        clone->assetPath  = orig->assetPath;
                        clone->vfxPath = orig->vfxPath;
                        clone->origin = orig->origin;
                        clone->angles = orig->angles;
                        clone->scale  = orig->scale;
                        clone->albedoColor = orig->albedoColor;
                        clone->emission    = orig->emission;
                        clone->spotLight = orig->spotLight;
                        clone->ambientProbe = orig->ambientProbe;
                        clone->areaLightCastsShadow = orig->areaLightCastsShadow;
                        clone->areaLightRange = orig->areaLightRange;
                        clone->roughness   = orig->roughness;
                        clone->metallic    = orig->metallic;
                        clone->alpha       = orig->alpha;
                        clone->alphaMode = orig->alphaMode;
                        clone->alphaCutoff = orig->alphaCutoff;
                        clone->doubleSided = orig->doubleSided;
                        clone->gltfOptics = orig->gltfOptics;
                        clone->materialUV1 = orig->materialUV1;
                        clone->transmissionTextureID = orig->transmissionTextureID;
                        clone->thicknessTextureID = orig->thicknessTextureID;
                        clone->emissiveRadiance = orig->emissiveRadiance;
                        clone->emissiveTextureID = orig->emissiveTextureID;
                        clone->transmission = orig->transmission;
                        clone->fastGlass = orig->fastGlass;
                        clone->thickness = orig->thickness;
                        clone->ior         = orig->ior;
                        clone->attenuationColor = orig->attenuationColor;
                        clone->attenuationDistance = orig->attenuationDistance;
                        clone->normalStrength = orig->normalStrength;
                        clone->normalTextureID = orig->normalTextureID;
                        clone->ormTextureID = orig->ormTextureID;
                        clone->occlusionTextureID = orig->occlusionTextureID;
                        clone->occlusionStrength = orig->occlusionStrength;
                        clone->clearcoat = orig->clearcoat;
                        clone->clearcoatRoughness = orig->clearcoatRoughness;
                        clone->sheen = orig->sheen;
                        clone->specularWeight = orig->specularWeight;
                        clone->specularTint = orig->specularTint;
                        clone->subsurface = orig->subsurface;
                        clone->anisotropic = orig->anisotropic;
                        if (orig->HasComponent<TransformComponent>()) clone->AddComponent<TransformComponent>();
                        if (orig->HasComponent<MeshRendererComponent>()) clone->AddComponent<MeshRendererComponent>();
                        if (orig->HasComponent<PointLightComponent>()) clone->AddComponent<PointLightComponent>();
                        selectedObjectIndex = clone->index; 
                    }
                    
                    ImGui::PushStyleColor(ImGuiCol_Text, themePalette.warning);
                    if (ImGui::MenuItem("Delete", nullptr)) deleteIndex = static_cast<int>(i);
                    ImGui::PopStyleColor();

                    ImGui::EndPopup();
                }

                if (open && branch) {
                    for (auto* child : ent->children) {
                        if (visible(child)) self(self, child);
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            };

            bool any = false;
            for (size_t i = 0; i < entityCount; ++i) {
                auto* ent = scene->entities[i];
                if (!ent || ent->moveParent || !visible(ent)) continue;
                drawEntity(drawEntity, ent);
                any = true;
            }
            if (!any) ImGui::TextDisabled("%s", searching ? "No matching objects" : "No scene objects");
            if (searching) ImGui::PopID();

            // Deleting compacts entity indices, so wait until the tree has been drawn.
            if (deleteIndex >= 0) {
                SelectRoad(nullptr);
                SelectTerrain(nullptr);
                auto* target = scene->entities[deleteIndex];
                if (gradeTarget == target) gradeTarget = nullptr;
                if (auto* terrain = target->GetComponent<TerrainComponent>()) {
                    DeleteTerrainTile(*scene, *terrain, true);
                } else {
                    editHistory.ForgetTarget(target);
                    scene->DeleteEntity(deleteIndex);
                }
                selectedObjectIndex = -1;
            }
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
        }
        ImGui::End();

        // --- THE NEW COMPONENT-STYLE INSPECTOR ---
        ImGui::Begin("Inspector");
        syncTerrainSelection();
        FinishTerrainStroke();

        if (selectedObjectIndex >= 0 && scene && selectedObjectIndex < (int)scene->entities.size()) {
            CBaseEntity* ent = scene->entities[selectedObjectIndex];
            auto* road = ent ? ent->GetComponent<RoadSplineComponent>() : nullptr;
            auto* terrain = ent ? ent->GetComponent<TerrainComponent>() : nullptr;
            if (terrain) {
                if (engineState == EngineState::Editor)
                    DrawTerrainInspector(*terrain, camera);
            } else if (road && engineState == EngineState::Editor) {
                SelectRoad(road);
                DrawRoadInspector(*road, *scene, camera);
            } else if (ent && !road) {
                // --- 1. ENTITY HEADER ---
                bool active = true; 
                ImGui::Checkbox("##Active", &active);
                ImGui::SameLine();
                
                char nameBuf[256];
                strncpy(nameBuf, ent->targetName.c_str(), sizeof(nameBuf));
                nameBuf[sizeof(nameBuf) - 1] = '\0';
                
                ImGui::PushItemWidth(-1);
                if (ImGui::InputText("##Name", nameBuf, sizeof(nameBuf))) {
                    ent->targetName = nameBuf;
                }
                ImGui::PopItemWidth();
                if (!ent->vfxPath.empty()) {
                    ImGui::TextDisabled("Flux VFX: %s", ent->vfxPath.c_str());
                    if (ImGui::Button("Open VFX in Flux Workspace"))
                        OpenFluxWorkspaceAsset(ent->vfxPath);
                }

                DrawChildMaterials(*ent);
                ImGui::Separator();
                ImGui::Spacing();

                // =========================================================
                // 1. THE NETWORK MANAGER UI
                // =========================================================

                if (ent->className == "node_network") {
                    ImGui::Text("Network Manager Settings");

                    ImGui::Checkbox("Host Server", &ent->isHost);

                    // IP Address requires a char buffer for ImGui
                    char ipBuffer[64];
                    strncpy(ipBuffer, ent->networkIP.c_str(), sizeof(ipBuffer));
                    ipBuffer[sizeof(ipBuffer) -1] = '\0';
                    if (ImGui::InputText("IP Address", ipBuffer, sizeof(ipBuffer))) {
                        ent->networkIP = ipBuffer;
                    }

                    ImGui::InputInt("Port", &ent->networkPort);

                    ImGui::Spacing();

                    // Connection Controls
                    if (ent->netServer == nullptr || !ent->netServer->IsConnected()) {
                        if (ImGui::Button(ent->isHost? "Start Host": "Connected to server", ImVec2(-1, 0))) {
                            if (ent->netServer == nullptr) {
                                ent->netServer = new NetworkingServer();
                            }
                            ent->netServer->Initialize(ent->isHost, ent->networkPort, ent->networkIP);
                        }
                    } else {
                        ImGui::TextColored(themePalette.success, "Status: Online");
                        if (ImGui::Button("Disconnect", ImVec2(-1, 0))) {
                            ent->netServer->Shutdown();
                            delete ent->netServer;
                            ent->netServer = nullptr;
                        }
                    }
                }

                // =========================================================
                // 2. THE MULTIPLAYER SYNC UI
                // =========================================================
                else {
                    ImGui::Text("Multiplayer Synchronization");
                    ImGui::Checkbox("Sync Transform over Network", &ent->syncTransform);

                    if (ent->syncTransform) {
                        // Cast to int for ImGui, but ensure it stays positive for the uint32_t
                        int tempNetID = static_cast<int>(ent->networkID);
                        
                        if (ImGui::InputInt("Network ID", &tempNetID)) {
                            // YOU ARE MISSING THIS LINE:
                            ent->networkID = static_cast<uint32_t>(std::max(0, tempNetID));
                        }
                        
                        ImGui::TextDisabled("Note: Network ID must match on both clients.");
                    }
                }
                if (engineState == EngineState::Editor && scene->physics && ent->modelIndex >= 0) {
                    const auto body = scene->physics->entityBodyMap.find(ent->index);
                    if (body != scene->physics->entityBodyMap.end() &&
                        scene->physics->bodyInterface->GetMotionType(body->second) == JPH::EMotionType::Static) {
                        ImGui::Checkbox("Road Terrain", &ent->roadTerrain);
                        ImGui::SetItemTooltip("Allow road placement and Fit to Terrain to sample this static mesh.");
                        if (ent->roadTerrain) DrawFlatGroundConversion(*ent, *scene);
                    }
                }
                // --- TRANSFORM (Fallback if no TransformComponent attached) ---
                auto* editorPhysics = engineState == EngineState::Editor ? scene->physics : nullptr;
                if (!ent->HasComponent<TransformComponent>() && !ent->HasComponent<TerrainComponent>()) {
                    if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed)) {
                        const bool showScale = ent->className != "light_spot" && ent->className != "light_area_rect" &&
                            ent->className != "light_probe";
                        DrawEntityTransformInspector(*ent, editorPhysics, showScale);
                        ImGui::Spacing();
                    }
                }

                // Sky settings belong to the atmosphere inspector, not the mesh BSDF.
                if (ent->className == "light_spot") {
                    if (ImGui::CollapsingHeader("Spot Light", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed)) {
                        auto& spot = ent->spotLight;
                        ImGui::ColorEdit3("Color", glm::value_ptr(ent->albedoColor));
                        ImGui::DragFloat("Intensity", &ent->emission, 0.1f, 0.0f, FLT_MAX, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                        ImGui::DragFloat("Range", &spot.range, 0.1f, SpotLightSettings::minRange, FLT_MAX,
                                         "%.2f", ImGuiSliderFlags_AlwaysClamp);
                        ImGui::SliderFloat("Inner Cone", &spot.innerCone, 0.0f, spot.outerCone,
                                           "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
                        ImGui::SliderFloat("Outer Cone", &spot.outerCone,
                                           std::max(spot.innerCone, SpotLightSettings::minOuterCone),
                                           SpotLightSettings::maxOuterCone, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
                    }
                } else if (ent->className == "light_area_rect") {
                    if (ImGui::CollapsingHeader("Rectangular Area Light",
                                              ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed)) {
                        ImGui::ColorEdit3("Color", glm::value_ptr(ent->albedoColor));
                        ImGui::DragFloat("Intensity", &ent->emission, 0.1f, 0.0f, FLT_MAX,
                                         "%.2f", ImGuiSliderFlags_AlwaysClamp);
                        ImGui::DragFloat("Width", &ent->scale.x, 0.02f, 0.01f, FLT_MAX,
                                         "%.2f", ImGuiSliderFlags_AlwaysClamp);
                        ImGui::DragFloat("Height", &ent->scale.y, 0.02f, 0.01f, FLT_MAX,
                                         "%.2f", ImGuiSliderFlags_AlwaysClamp);
                        ImGui::DragFloat("Influence Range", &ent->areaLightRange, 0.1f, 0.0f, FLT_MAX,
                                         "%.2f m", ImGuiSliderFlags_AlwaysClamp);
                        ImGui::SetItemTooltip("Distance from the emitter center. Zero keeps legacy unbounded lighting. Bounded lights with shadows do not light receivers outside shadow coverage.");
                        ImGui::Checkbox("Cast Shadows", &ent->areaLightCastsShadow);
                        ImGui::SetItemTooltip("Uses visibility from this emitter's center.");
                        if (ImGui::Button("Enable Shadows on All Rectangles")) {
                            for (auto* other : scene->entities) {
                                if (other && other->className == "light_area_rect") other->areaLightCastsShadow = true;
                            }
                        }
                    }
                } else if (ent->className == "light_probe") {
                    if (ImGui::CollapsingHeader("Ambient Light Probe",
                                              ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed)) {
                        auto& probe = ent->ambientProbe;
                        ImGui::Checkbox("Enabled", &probe.enabled);
#ifndef __EMSCRIPTEN__
                        ImGui::Checkbox("Shelter from Weather", &probe.weatherShelter);
                        ImGui::SetItemTooltip("Blocks rain and keeps surfaces dry inside this box, independent of ambient lighting.");
#endif
                        ImGui::ColorEdit3("Diffuse Tint", glm::value_ptr(ent->albedoColor));
                        ImGui::DragFloat("Diffuse Intensity", &probe.intensity, 0.01f, 0.0f, 4.0f,
                                         "%.2f", ImGuiSliderFlags_AlwaysClamp);
                        ImGui::DragFloat("Sky Reflection", &probe.skyReflection, 0.01f, 0.0f, 2.0f,
                                         "%.2f", ImGuiSliderFlags_AlwaysClamp);
                        ImGui::SetItemTooltip("1 keeps the sky reflection unchanged. Direct lights are unaffected.");
                        ImGui::DragFloat3("Box Size", glm::value_ptr(ent->scale), 0.1f, 0.01f, FLT_MAX,
                                          "%.2f", ImGuiSliderFlags_AlwaysClamp);
                        const glm::vec3 halfSize = glm::abs(ent->scale) * 0.5f;
                        const float maxBlend = std::min({halfSize.x, halfSize.y, halfSize.z});
                        float blend = std::min(probe.blendDistance, maxBlend);
                        ImGui::BeginDisabled(maxBlend == 0.0f);
                        if (ImGui::DragFloat("Edge Fade", &blend, 0.05f, 0.0f, maxBlend,
                                             "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
                            probe.blendDistance = blend;
                        }
                        ImGui::EndDisabled();
                        ImGui::SetItemTooltip("Distance to fade inward from each face. Zero makes a hard edge.");
                        int active = 0;
#ifndef __EMSCRIPTEN__
                        int shelters = 0;
#endif
                        for (const auto* other : scene->entities) {
                            if (!other || other->className != "light_probe" ||
                                !glm::all(glm::greaterThan(glm::abs(other->scale), glm::vec3(0.0f)))) continue;
                            active += other->ambientProbe.enabled;
#ifndef __EMSCRIPTEN__
                            shelters += other->ambientProbe.weatherShelter;
#endif
                            if (other != ent) continue;
                            if (probe.enabled && active > AmbientProbeSettings::maxActive)
                                ImGui::TextUnformatted("Ambient probe limit reached; this probe does not affect lighting.");
#ifndef __EMSCRIPTEN__
                            if (probe.weatherShelter && shelters > AmbientProbeSettings::maxShelters)
                                ImGui::TextUnformatted("Weather shelter limit reached; this box does not block weather.");
#endif
                            break;
                        }
                        ImGui::TextDisabled("Uses the current sky; no cubemap bake.");
                    }
                } else if (ent->className != "env_sky" &&
                           (ent->modelIndex >= 0 || ent->HasComponent<Crescendo::Voxel::VoxelPlanetComponent>())) {
                    if (ImGui::CollapsingHeader("Material (BSDF & PBR)", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed)) {
                        if (ent->modelMesh >= 0) {
                            ImGui::TextDisabled("Mesh %d / primitive %d", ent->modelMesh, ent->modelPrimitive);
                            ImGui::SetItemTooltip("Edits this draw only. Surfaces baked into the same primitive share these values.");
                        }
                        if (ent->modelIndex >= 0) {
                            if (ent->modelMesh >= 0) DrawMaterialLibrary(*ent);
                            DrawMaterialSphere(*ent);
                        }
                        DrawMaterialTextures(*ent);
                        DrawMaterialInspector(*ent);
                        ImGui::Spacing();
                    }
                }

                // --- 3. DYNAMIC COMPONENTS ---
                for (auto& comp : ent->components) {
                    if (comp->GetName() == "Procedural Planet" ||
                        dynamic_cast<const MeshRendererComponent*>(comp.get())) continue;
                    
                    ImGui::PushID(comp.get());
                    
                    if (ImGui::CollapsingHeader(comp->GetName().c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed)) {
                        DrawComponentInspector(*comp, editorPhysics);
                        ImGui::Spacing();
                    }
                    
                    ImGui::PopID();
                }
                
                
                // Atmosphere & Skybox
                if (ent->className == "env_sky") {
                    if (ImGui::CollapsingHeader("Atmosphere (Skybox)", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed)) {
                        const char* skyTypes[] = {"Solid Color", "Procedural", "HDR Map"};
                        int skyType = static_cast<int>(scene->environment.skyType);
                        if (ImGui::Combo("Sky Type", &skyType, skyTypes, IM_ARRAYSIZE(skyTypes))) {
                            if (skyType == static_cast<int>(SkyType::HDRMap)) {
                                if (rendererRef) loadSky();
                            } else {
                                scene->environment.skyType = static_cast<SkyType>(skyType);
                            }
                        }

                        if (scene->environment.skyType == SkyType::SolidColor) {
                            ImGui::ColorEdit3("Background Color", glm::value_ptr(ent->albedoColor));
                        }
                        else if (scene->environment.skyType == SkyType::Procedural) {
                            auto& env = scene->environment;
                            ImGui::ColorEdit3("Zenith Color", glm::value_ptr(ent->albedoColor));
                            ImGui::ColorEdit3("Horizon Color", glm::value_ptr(ent->attenuationColor));
                            ImGui::SliderFloat("Sun Intensity", &env.sunIntensity, 0.0f, 10.0f);
#ifndef __EMSCRIPTEN__
                            ImGui::Checkbox("Time of Day Lighting", &env.enableTimeOfDay);
                            if (env.enableTimeOfDay) {
                                ImGui::SliderFloat("Time of Day", &env.timeOfDayHours, 0.0f, 24.0f, "%.2f h");
                                ImGui::TextDisabled("Sunset near 18 h");
                            }
                            if (!scene->planets.empty()) {
                                std::string primaryLabel = "Automatic (Nearest)";
                                for (auto* planetEntity : scene->planets) {
                                    if (!planetEntity) continue;
                                    const auto* planetComponent =
                                        planetEntity->GetComponent<Crescendo::Voxel::VoxelPlanetComponent>();
                                    if (planetComponent && planetComponent->settings.id == env.primaryPlanetId) {
                                        primaryLabel = !planetEntity->targetName.empty()
                                            ? planetEntity->targetName
                                            : "Planet " + std::to_string(planetComponent->settings.id);
                                        break;
                                    }
                                }
                                if (ImGui::BeginCombo("Primary Planet", primaryLabel.c_str())) {
                                    if (ImGui::Selectable("Automatic (Nearest)", env.primaryPlanetId == 0))
                                        env.primaryPlanetId = 0;
                                    for (auto* planetEntity : scene->planets) {
                                        if (!planetEntity) continue;
                                        const auto* planetComponent =
                                            planetEntity->GetComponent<Crescendo::Voxel::VoxelPlanetComponent>();
                                        if (!planetComponent) continue;
                                        const std::string label = (!planetEntity->targetName.empty()
                                            ? planetEntity->targetName
                                            : "Planet " + std::to_string(planetComponent->settings.id));
                                        const bool selected = env.primaryPlanetId == planetComponent->settings.id;
                                        if (ImGui::Selectable(label.c_str(), selected))
                                            env.primaryPlanetId = planetComponent->settings.id;
                                        if (selected) ImGui::SetItemDefaultFocus();
                                    }
                                    ImGui::EndCombo();
                                }
                                ImGui::SetItemTooltip("Planet used for the time-of-day sun path, shadows and local cloud frame. Automatic chooses the nearest planet.");
                            }
                            ImGui::Checkbox("Star Map", &env.enableStarMap);
                            ImGui::SetItemTooltip("Adds a deterministic procedural star field to the procedural sky.");
                            if (env.enableStarMap)
                                ImGui::SliderFloat("Star Map Intensity", &env.starMapIntensity, 0.0f, 5.0f, "%.2f");
                            ImGui::Checkbox("Scrolling Clouds", &env.enableSkyClouds);
                            ImGui::SetItemTooltip("Cloud layers follow the local sky frame, including planet-local up when a planet is active.");
                            if (env.enableSkyClouds) {
                                const char* types[] = {"Mixed", "Cumulus", "Stratus", "Cirrus", "Overcast", "Storm"};
                                int type = static_cast<int>(env.skyCloudType);
                                if (ImGui::Combo("Cloud Type", &type, types, IM_ARRAYSIZE(types)))
                                    env.skyCloudType = static_cast<SkyCloudType>(type);
                                auto& clouds = env.skyCloudControls;
                                constexpr auto clampSlider = ImGuiSliderFlags_AlwaysClamp;
                                ImGui::SliderFloat("Cloud Coverage", &clouds.coverage, 0.0f, SkyCloudControls::maxCoverage, "%.2fx", clampSlider);
                                ImGui::SetItemTooltip("Controls how much of the sky is occupied relative to the preset.");
                                ImGui::SliderFloat("Cloud Opacity", &clouds.opacity, 0.0f, 1.0f, "%.2f", clampSlider);
                                ImGui::SetItemTooltip("Fades clouds and their shadows and reflections without changing rain intensity.");
                                ImGui::SliderFloat("Cloud Size", &clouds.size, SkyCloudControls::minSize, SkyCloudControls::maxSize, "%.2fx", clampSlider);
                                ImGui::SliderFloat("Cloud Height (from floor)", &clouds.height,
                                    SkyCloudControls::minCloudHeight, SkyCloudControls::maxCloudHeight, "%.0f m", clampSlider);
                                ImGui::SetItemTooltip("Base cloud layer height above the local voxel floor. Higher layers keep their relative spacing.");
                                ImGui::SliderFloat("Cloud Height Offset", &clouds.heightOffset,
                                    SkyCloudControls::minHeightOffset, SkyCloudControls::maxHeightOffset, "%.0f m", clampSlider);
                                ImGui::SliderFloat("Cloud Speed", &env.skyCloudSpeed, 0.0f, 40.0f, "%.1f m/s");
                                ImGui::SliderFloat("Cloud Wind Direction", &clouds.windHeading, 0.0f, SkyCloudControls::fullTurn, "%.0f deg", clampSlider);
                                ImGui::SetItemTooltip("Direction the clouds move: 0 degrees is +X, 90 degrees is +Y.");
                                if (ImGui::SmallButton("Reset Cloud Adjustments"))
                                    clouds = {};
                                if (env.skyCloudType == SkyCloudType::Storm) {
                                    ImGui::SliderFloat("Rain Intensity", &env.rainIntensity, 0.0f, 1.0f, "%.2f");
                                    ImGui::SetItemTooltip("Wets exposed roads and terrain. 0 keeps the ground dry.");
                                }
                            }
#endif
                        }
                        if (rendererRef && ImGui::Button("Load Sky...")) loadSky();
                        
                        ImGui::Separator();
                        
                        ImGui::SliderFloat("Ambient HDR Bounce", &scene->environment.ambientIntensity, 0.0f, 2.0f, "%.2f");

                        ImGui::Checkbox("Enable Fog", &scene->environment.enableFog);
                        if (scene->environment.enableFog) {
                            ImGui::ColorEdit4("Color/Density", glm::value_ptr(scene->environment.fogColor));
                            ImGui::SliderFloat("Max Opacity", &scene->environment.fogParams.y, 0.0f, 1.0f);
                            ImGui::SliderFloat("Start Dist", &scene->environment.fogParams.z, 0.0f, 100.0f); 
                            ImGui::SliderFloat("Falloff", &scene->environment.fogParams.x, 0.0f, 1.0f);
                            ImGui::SliderFloat("Height", &scene->environment.fogParams.w, -50.0f, 50.0f);  
                        }
                        ImGui::Spacing();
                    }
                }
                // --- Voxel Planet Settings ---
                if (ent->HasComponent<Crescendo::Voxel::VoxelPlanetComponent>()) {
                    if (ImGui::CollapsingHeader("Voxel Planet & Atmosphere", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed)) {
                        auto planet = ent->GetComponent<Crescendo::Voxel::VoxelPlanetComponent>();
                        ImGui::DragFloat("Radius", &planet->settings.radius, 100.0f, 100.0f, 1000000.0f);
                        ImGui::DragFloat("Amplitude", &planet->settings.amplitude, 10.0f, 0.0f, 10000.0f);
                        ImGui::SliderInt("Octaves", &planet->settings.octaves, 1, 8);
                        ImGui::InputScalar("Seed", ImGuiDataType_U64, &planet->settings.seed);
                        ImGui::SliderInt("Preview Resolution", &planet->previewResolution, 16, 128);
                        if (ImGui::Button("Regenerate Preview")) {
                            if (auto* rendererRef = sceneManager ? sceneManager->GetRenderer() : nullptr;
                                rendererRef && ent->modelIndex >= 0) {
                                Crescendo::Voxel::ChunkMesh planetMesh =
                                    Crescendo::Voxel::VoxelGenerator::GeneratePlanetMesh(
                                        planet->settings, planet->previewResolution);
                                UpdatePlanetDiagnostics(*planet, planetMesh);
                                planet->settings.revision++;
                                ent->modelIndex = rendererRef->setProceduralMesh(
                                    ent->modelIndex, planetMesh.vertices, planetMesh.indices);
                            }
                        }
                        ImGui::TextDisabled("Id %llu  Revision %llu",
                            static_cast<unsigned long long>(planet->settings.id),
                            static_cast<unsigned long long>(planet->settings.revision));
                        ImGui::TextDisabled("Generator v%d  Seed %llu  grid=%d  cells=%u",
                            planet->diagnostics.generatorVersion,
                            static_cast<unsigned long long>(planet->settings.seed),
                            planet->diagnostics.gridResolution,
                            planet->diagnostics.evaluatedCells);
                        ImGui::TextDisabled("Mesh: %u verts, %u tris, %u skipped degenerate, %u fallbacks, %u bad normals",
                            planet->diagnostics.vertexCount,
                            planet->diagnostics.triangleCount,
                            planet->diagnostics.skippedDegenerateTriangles,
                            planet->diagnostics.normalFallbacks,
                            planet->diagnostics.nonFiniteNormals);
                        ImGui::Checkbox("Planet Diagnostics Overlay", &showPlanetDiagnosticsOverlay);

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        ImGui::TextColored(themePalette.selected, "Atmosphere Shading");
                        ImGui::DragFloat("Atmo Ceiling", &planet->atmosphereCeiling, 0.001f, 1.001f, 2.0f, "%.3f");
                        ImGui::DragFloat("Atmo Floor", &planet->atmosphereFloor, 10.0f, -5000.0f, 5000.0f);
                        ImGui::SliderFloat("Atmo Intensity", &planet->atmosphereIntensity, 1.0f, 50.0f, "%.1f");
                        ImGui::ColorEdit3("Rayleigh (RGB)", glm::value_ptr(planet->rayleigh), ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
                        ImGui::DragFloat("Mie (Haze)", &planet->mie, 0.00001f, 0.0f, 0.02f, "%.6f");

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();
                        DrawPlanetBiomeAssetInspector(*planet);
                        DrawPlanetSurfaceAndBiomeInspector(*planet);
                        if (Camera* camera = sceneManager && sceneManager->GetRenderer()
                                ? sceneManager->GetRenderer()->GetMainCamera() : nullptr)
                            DrawPlanetCameraInspector(*planet, planetOrbitController, *camera);

                        ImGui::Spacing();
                        ImGui::SeparatorText("Planet Chunk Streaming");
                        ImGui::Checkbox("Enable Planet Streaming", &planet->streaming.enabled);
                        if (planet->streaming.enabled) {
                            ImGui::Checkbox("Generate Planet Collision", &planet->streaming.generateCollision);
                            if (ImGui::IsItemHovered())
                                ImGui::SetTooltip("Creates Jolt static mesh colliders for streamed planet chunks.");
                            ImGui::SliderInt("Stream Workers", &planet->streaming.workerThreads, 1, 8);
                            ImGui::SliderInt("Stream Pending Jobs", &planet->streaming.maxPendingJobs, 1, 64);
                            ImGui::SliderInt("Hierarchy Cells Per Chunk", &planet->streamingHierarchy.cellsPerChunk, 1, 16);
                            ImGui::SliderInt("Hierarchy Max Level", &planet->streamingHierarchy.maxLevel, 0, 10);
                            ImGui::SliderInt("Radial Bands", &planet->streamingHierarchy.radialBandCount, 1, 4);
                            ImGui::SliderInt("Selection Max Level", &planet->streamingSelection.maxLevel, 0, 10);
                            ImGui::SliderInt("Max Chunks", &planet->streamingSelection.maxChunks, 1, 256);
                            ImGui::SliderFloat("Split Threshold", &planet->streamingSelection.splitThreshold, 0.01f, 1.0f, "%.2f",
                                               ImGuiSliderFlags_AlwaysClamp);
                            ImGui::SliderFloat("Selection Hysteresis", &planet->streamingSelection.hysteresis, 0.0f, 1.0f, "%.2f",
                                               ImGuiSliderFlags_AlwaysClamp);
                            ImGui::SliderFloat("Selection LOD Bias", &planet->streamingSelection.lodBias, -4.0f, 4.0f, "%.2f",
                                               ImGuiSliderFlags_AlwaysClamp);
                            ImGui::SliderFloat("Target Pixel Size", &planet->streamingSelection.targetPixelSize, 0.0f, 256.0f, "%.1f",
                                               ImGuiSliderFlags_AlwaysClamp);
                            ImGui::SliderFloat("Selection Viewport Height", &planet->streamingSelection.viewportHeight, 0.0f, 4320.0f, "%.0f",
                                               ImGuiSliderFlags_AlwaysClamp);
                            ImGui::SliderFloat("Selection Vertical FOV", &planet->streamingSelection.verticalFovDegrees, 10.0f, 170.0f, "%.0f",
                                               ImGuiSliderFlags_AlwaysClamp);
                            ImGui::InputDouble("Selection Max View Distance", &planet->streamingSelection.maxViewDistance, 0.0, 100.0, "%.0f");
                            if (planet->streamingSelection.maxViewDistance < 0.0)
                                planet->streamingSelection.maxViewDistance = 0.0;
                            ImGui::TextDisabled("Target Pixel Size / Viewport Height enable pixel-budget LOD; Max View Distance 0 disables cutoff.");
                            ImGui::SliderInt("Resident Chunk Budget", &planet->streaming.maxResidentChunks, 1, 256);
                            int maxResidentMiB = static_cast<int>(
                                std::clamp<uint64_t>(planet->streaming.maxResidentBytes / (1024ULL * 1024ULL), 1, 1024));
                            if (ImGui::SliderInt("Resident MiB", &maxResidentMiB, 1, 512))
                                planet->streaming.maxResidentBytes = static_cast<uint64_t>(maxResidentMiB) * 1024ULL * 1024ULL;
                            ImGui::SliderInt("Uploads Per Frame", &planet->streaming.maxUploadsPerUpdate, 1, 32);
                            ImGui::SliderFloat("Teleport Distance", &planet->streaming.teleportDistance, 0.0f, 1.0f, "%.2f",
                                               ImGuiSliderFlags_AlwaysClamp);
                            if (planet->streamingSelection.maxLevel < planet->streamingSelection.minLevel)
                                planet->streamingSelection.maxLevel = planet->streamingSelection.minLevel;
                            const IRenderer* rendererRef = sceneManager ? sceneManager->GetRenderer() : nullptr;
                            const PlanetStreamingStats streamingStats = rendererRef
                                ? rendererRef->GetPlanetStreamingStats(planet->settings.id)
                                : PlanetStreamingStats{};
                            ImGui::TextDisabled("Resident %u | Colliders %u | Pending %u | Uploaded %llu | Rev %llu",
                                streamingStats.residentChunks, streamingStats.collisionChunks,
                                streamingStats.pendingJobs,
                                static_cast<unsigned long long>(streamingStats.uploadedChunks),
                                static_cast<unsigned long long>(streamingStats.revision));
                        }
                        DrawPlanetScatterInspector(*planet, scene->vegetation);
                    }
                }

                // --- 4. LEGACY COMPONENTS (To be refactored) ---
                // --- 4. LEGACY COMPONENTS (To be refactored) ---
                if (ent->className == "env_sound") {
                    if (ImGui::CollapsingHeader("Audio Source", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed)) {
                        char audioBuf[256];
                        strncpy(audioBuf, ent->assetPath.c_str(), sizeof(audioBuf));
                        audioBuf[sizeof(audioBuf) - 1] = '\0';
                        
                        ImGui::TextDisabled("Audio File Path");
                        if (ImGui::InputText("##AudioPath", audioBuf, sizeof(audioBuf))) {
                            ent->assetPath = audioBuf;
                        }
                        ImGui::SliderFloat("Volume", &ent->emission, 0.0f, 5.0f);
                        ImGui::Spacing();
                    }
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                // --- 5. ADD COMPONENT MENU ---
                if (!ent->HasComponent<TerrainComponent>() && ImGui::Button("Add Component", ImVec2(-1, 30))) {
                    ImGui::OpenPopup("AddComponentPopup");
                }

                if (ImGui::BeginPopup("AddComponentPopup")) {
                    ImGui::TextDisabled("Available Components");
                    ImGui::Separator();
                    
                    if (ImGui::MenuItem("Point Light", nullptr, false, !ent->HasComponent<PointLightComponent>())) {
                        ent->AddComponent<PointLightComponent>();
                    }

                    if (ImGui::MenuItem("Mesh Renderer", nullptr, false, !ent->HasComponent<MeshRendererComponent>())) {
                        ent->AddComponent<MeshRendererComponent>();
                    }
                    
                    if (ImGui::MenuItem("Audio Source", nullptr, false, ent->className != "env_sound")) {
                        ent->className = "env_sound";
                        ent->emission = 1.0f;
                        ent->assetPath.clear();
                    }

                    ImGui::EndPopup();
                }
            } // Closes 'if (ent)'
        } 

        // --- GIZMOS & POST PROCESSING ---
        if (ImGui::CollapsingHeader("Editor Tools", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Checkbox("Show Selection Outline", &showSelectionOutline);
            ImGui::Separator();
            ImGui::Text("Gizmo Mode");
            if (ImGui::RadioButton("Translate", mCurrentGizmoOperation == ImGuizmo::TRANSLATE)) mCurrentGizmoOperation = ImGuizmo::TRANSLATE;
            ImGui::SameLine();
            if (ImGui::RadioButton("Rotate", mCurrentGizmoOperation == ImGuizmo::ROTATE)) mCurrentGizmoOperation = ImGuizmo::ROTATE;
            ImGui::SameLine();
            if (ImGui::RadioButton("Scale", mCurrentGizmoOperation == ImGuizmo::SCALE)) mCurrentGizmoOperation = ImGuizmo::SCALE;
        }

        if (ImGui::CollapsingHeader("Post Processing")) {
            ImGui::DragFloat("Bloom Strength", &rendererRef->postProcessSettings.bloomStrength, 0.01f, 0.0f, 5.0f);
            ImGui::DragFloat("Bloom Threshold", &rendererRef->postProcessSettings.bloomThreshold, 0.01f, 0.0f, 10.0f);
            ImGui::DragFloat("Exposure", &rendererRef->postProcessSettings.exposure, 0.01f, 0.1f, 5.0f);
            ImGui::DragFloat("Gamma", &rendererRef->postProcessSettings.gamma, 0.01f, 0.1f, 3.0f);
            ImGui::DragFloat("Blur Radius", &rendererRef->postProcessSettings.blurRadius, 0.1f, 0.0f, 10.0f);
        }

        ImGui::End(); // Close Inspector
        syncTerrainSelection();

        //-----------------------------
        //     ASSET BROWSER DRAWER 
        //-----------------------------

        ImGui::Begin("Project");

        // Top bar for navigation
        if (currentAssetDirectory != assetRoot) {
            if (ImGui::Button("Back")) {
                const auto slash = currentAssetDirectory.rfind('/');
                if (slash == std::string::npos || slash < std::string("project://").size())
                    currentAssetDirectory = assetRoot;
                else
                    currentAssetDirectory.erase(slash);
            }
            ImGui::SameLine();
        }
        if (projectRoot.empty()) ImGui::TextDisabled("No project open");
        else ImGui::TextUnformatted(currentAssetDirectory.c_str());
        ImGui::Separator();

        // Calculate a responsive grid
        float padding = 16.0f;
        float thumbnailSize = 64.0f;
        float cellSize = thumbnailSize + padding;

        float panelWidth = ImGui::GetContentRegionAvail().x;
        int columnCount = (int)(panelWidth / cellSize);
        if (columnCount < 1) columnCount = 1;

        std::string assetError;
        if (!currentAssetDirectory.empty() && ImGui::BeginTable("AssetBrowserGrid", columnCount)) {
            const auto entries = VirtualFileSystem::Get().ListDirectory(currentAssetDirectory, false, &assetError);
            for (const auto& directoryEntry : entries) {
                ImGui::TableNextColumn();
                
                const auto& path = directoryEntry.physicalPath;
                std::string filenameString = path.filename().string();
                
                ImGui::PushID(filenameString.c_str());

                VkDescriptorSet displayIcon = VK_NULL_HANDLE;
                bool isModel = false;
                bool isVfx = false;

                // --- 1. DETERMINE THE CORRECT ICON ---
                if (directoryEntry.isDirectory) {
                    displayIcon = icons.folderIcon;
                } else {
                    std::string ext = path.extension().string();
                    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

                    if (ext == ".glb" || ext == ".gltf" || ext == ".obj") {
                        displayIcon = icons.modelIcon; // Or fallback to a generic mesh icon if you make one
                        isModel = true;
                    } else if (ext == ".wav" || ext == ".mp3" || ext == ".ogg") {
                        // Use spatial for audio!
                        displayIcon = icons.spatialAudioIcon ? icons.spatialAudioIcon : icons.audioIcon; 
                    } else if (ext == ".frag" || ext == ".vert" || ext == ".spv" || ext == ".glsl") {
                        displayIcon = icons.shaderIcon;
                    } else if (ext == ".cpp" || ext == ".hpp" || ext == ".h" || ext == ".lua" || ext == ".py") {
                        displayIcon = icons.scriptIcon;
                    } else if (ext == ".json" || ext == ".scene") { 
                        displayIcon = icons.projectFolderIcon;
                    } else if (ext == ".vfx") {
                        displayIcon = icons.fileIcon;
                        isVfx = true;
                    } else {
                        displayIcon = icons.fileIcon; // Generic file fallback
                    }
                }

                // --- 2. DRAW THE THUMBNAIL BUTTON ---
                if (directoryEntry.isDirectory) {
                    ImGui::PushStyleColor(ImGuiCol_Button, WithAlpha(themePalette.background, 0.0f));
                    
                    if (icons.folderIcon) {
                        if (ImGui::ImageButton("##folder", (ImTextureID)icons.folderIcon, ImVec2(thumbnailSize, thumbnailSize))) {
                            currentAssetDirectory = directoryEntry.resourceId;
                        }
                    } else {
                        if (ImGui::Button("DIR", ImVec2(thumbnailSize, thumbnailSize))) currentAssetDirectory = directoryEntry.resourceId;
                    }
                    ImGui::PopStyleColor();
                } else {
                    ImGui::PushStyleColor(ImGuiCol_Button, WithAlpha(themePalette.background, 0.0f));
                    
                    if (displayIcon) {
                        
                        if (ImGui::ImageButton("##file", (ImTextureID)displayIcon, ImVec2(thumbnailSize, thumbnailSize))) {
                            if (isVfx) {
                                OpenFluxWorkspaceAsset(directoryEntry.resourceId);
                            } else if (isModel) {
                                Crescendo::AssetLoader::loadModel(rendererRef, directoryEntry.resourceId, scene);
                            }
                        }
                    } else {
                        if (ImGui::Button("FILE", ImVec2(thumbnailSize, thumbnailSize))) {
                            if (isVfx) {
                                OpenFluxWorkspaceAsset(directoryEntry.resourceId);
                            } else if (isModel) {
                                Crescendo::AssetLoader::loadModel(rendererRef, directoryEntry.resourceId, scene);
                            }
                        }
                    }
                    ImGui::PopStyleColor();

                    // --- 3. DRAG AND DROP SOURCE (Files Only) ---
                    if (!directoryEntry.isDirectory) {
                        if (ImGui::BeginDragDropSource()) {
                            std::string pathStr = directoryEntry.resourceId;
                            ImGui::SetDragDropPayload("ASSET_PATH", pathStr.c_str(), pathStr.size() + 1);
                            ImGui::Text("Import %s", filenameString.c_str());
                            ImGui::EndDragDropSource();
                        }
                    }
                } 
                
                ImGui::TextWrapped("%s", filenameString.c_str());
                ImGui::PopID();
            } 
            ImGui::EndTable();
        }

        if (!assetError.empty() || (projectRoot.empty() && currentAssetDirectory.empty()))
            ImGui::TextDisabled("No assets directory available");
        ImGui::End(); // Close Project Browser

        if (showProjectSettingsWindow) {
            ImGui::SetNextWindowSize(ImVec2(450, 465), ImGuiCond_FirstUseEver);
            if (ImGui::Begin("Project Settings", &showProjectSettingsWindow) &&
                ImGui::CollapsingHeader("Rendering", ImGuiTreeNodeFlags_DefaultOpen)) {
                if (projectRoot.empty()) ImGui::TextDisabled("No project open");
                ImGui::BeginDisabled(projectRoot.empty());
                ImGui::SeparatorText("Texture Filtering");

                const auto filtering = rendererRef->GetMaterialTextureFiltering();
                const char* options[] = {"Linear", "Nearest"};
                int texture = static_cast<int>(filtering.texture);
                int mip = static_cast<int>(filtering.mip);
                const bool textureChanged = ImGui::Combo("Texture Filter", &texture, options, IM_ARRAYSIZE(options));
                const bool mipChanged = ImGui::Combo("Mip Filter", &mip, options, IM_ARRAYSIZE(options));
                if (textureChanged || mipChanged) {
                    const TextureFiltering next{static_cast<TextureFilter>(texture), static_cast<TextureFilter>(mip)};
                    if (!rendererRef->SetMaterialTextureFiltering(next)) {
                        textureFilteringError = "Could not apply texture filtering.";
                    } else if (!ConfigManager::saveTextureFiltering(projectRoot, next)) {
                        textureFilteringError = "Applied, but could not save to project.crescendo.";
                    } else {
                        textureFilteringError = nullptr;
                    }
                }
                if (textureFilteringError) ImGui::TextWrapped("%s", textureFilteringError);

                ImGui::SeparatorText("Shadows");
                auto shadows = rendererRef->GetShadowSettings();
                int resolution = shadows.atlasResolution == 4096 ? 2 : shadows.atlasResolution == 1024 ? 0 : 1;
                const char* shadowSizes[] = {"512 rectangle / 1024 sun", "1024 rectangle / 2048 sun",
                                             "2048 rectangle / 4096 sun"};
                const bool resolutionChanged = ImGui::Combo("Resolution", &resolution, shadowSizes, IM_ARRAYSIZE(shadowSizes));
                if (resolutionChanged) shadows.atlasResolution = 1024 << resolution;
                ImGui::SetItemTooltip("Resolution per rectangle or sun cascade. Takes effect after restarting Spectra.");
                const bool distanceChanged = ImGui::DragFloat("Rectangle Distance", &shadows.rectangleDistance, 1.0f,
                    1.0f, 1000.0f, "%.0f m", ImGuiSliderFlags_AlwaysClamp);
                const bool distanceEdited = ImGui::IsItemDeactivatedAfterEdit();
                ImGui::SetItemTooltip("Far bound of the rectangle's shadow projection. Beyond it, the light is unshadowed.");
                const bool blendChanged = ImGui::SliderFloat("Rectangle Edge Blend", &shadows.rectangleEdgeBlend,
                    0.0f, 0.5f, "%.2f texels", ImGuiSliderFlags_AlwaysClamp);
                const bool blendEdited = ImGui::IsItemDeactivatedAfterEdit();
                ImGui::SetItemTooltip("Smooths the outside of the shadow footprint without reopening wall contacts.");
                if (resolutionChanged || distanceChanged || blendChanged) rendererRef->SetShadowSettings(shadows);
                if (resolutionChanged || distanceEdited || blendEdited) {
                    shadowSettingsError = !ConfigManager::saveShadowSettings(projectRoot, shadows);
                }
                if (rendererRef->GetActiveShadowAtlasResolution() != rendererRef->GetShadowSettings().atlasResolution) {
                    ImGui::TextDisabled("Restart Spectra to apply the new resolution.");
                }
                if (shadowSettingsError) ImGui::TextWrapped("Applied, but could not save shadow settings to project.crescendo.");

                ImGui::SeparatorText("Retro Rendering");
                auto retro = rendererRef->GetRetroRendering();
                const bool toggled = ImGui::Checkbox("Enable PSX Profile", &retro.enabled);
                ImGui::BeginDisabled(!retro.enabled);
                int height = pendingRetroHeight > 0 ? pendingRetroHeight : retro.renderHeight;
                if (ImGui::SliderInt("Internal Height", &height, 120, 1080, "%d px", ImGuiSliderFlags_AlwaysClamp)) {
                    pendingRetroHeight = height;
                }
                const bool resized = ImGui::IsItemDeactivatedAfterEdit();
                if (resized) {
                    retro.renderHeight = height;
                    pendingRetroHeight = 0;
                }
                const bool nearest = ImGui::Checkbox("Nearest Upscaling", &retro.nearestUpscaling);
                const bool dither = ImGui::Checkbox("Ordered Dithering", &retro.orderedDither);
                const bool quantize = ImGui::Checkbox("5-bit Color", &retro.quantize5Bit);
                ImGui::EndDisabled();
                if (toggled || resized || nearest || dither || quantize) {
                    rendererRef->SetRetroRendering(retro);
                    retroSettingsError = !ConfigManager::saveRetroRendering(projectRoot, retro);
                }
                if (retroSettingsError) ImGui::TextWrapped("Applied, but could not save retro settings to project.crescendo.");
                ImGui::EndDisabled();
            }
            ImGui::End();
        }

        // --- ENGINE GRAPHICS SETTINGS ---
        if (showSettingsWindow) {
            ImGui::Begin("Engine Settings", &showSettingsWindow);
            
            if (ImGui::CollapsingHeader("Graphics & Performance", ImGuiTreeNodeFlags_DefaultOpen)) {
                
                ImGui::Checkbox("Enable SSAO", &rendererRef->renderSettings.enableSSAO);
                if (rendererRef->renderSettings.enableSSAO) {
                    ImGui::Indent();
                    ImGui::Checkbox("Half-Resolution SSAO", &rendererRef->renderSettings.halfResSSAO);
                    ImGui::Unindent();
                }

                ImGui::Separator();

                ImGui::Checkbox("Enable SSR", &rendererRef->renderSettings.enableSSR);
                if (rendererRef->renderSettings.enableSSR) {
                    ImGui::Indent();
                    ImGui::Checkbox("Half-Resolution SSR", &rendererRef->renderSettings.halfResSSR);
                    ImGui::Unindent();
                }

                const char* const views[] = {
                    "Off", "Probe Weight", "Probe Diffuse", "Probe Specular Added", "Probe Specular Suppressed",
                    "Global Diffuse", "Global Specular", "Local Direct", "Rect. Shadow Loss", "Rect. Outside Coverage"
                };
                static_assert(IM_ARRAYSIZE(views) == static_cast<int>(LightingDebugView::Count));
                int debugView = static_cast<int>(rendererRef->renderSettings.lightingDebugView);
                ImGui::TextUnformatted("Lighting Debug View");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::Combo("##LightingDebugView", &debugView, views, IM_ARRAYSIZE(views))) {
                    rendererRef->renderSettings.lightingDebugView = static_cast<LightingDebugView>(debugView);
                }
                ImGui::SetItemTooltip("Isolates opaque material lighting before fog, SSR and post-processing. Not saved to the project.");
            }

            // --- ENGINE GRAPHICS SETTINGS ---
            if (ImGui::CollapsingHeader("Engine Graphics")) {
                ImGui::Spacing();

                const char* msaaItems[] = { "Off (1x)", "2x", "4x", "8x" };

                // Use rendererRef instead of renderer
                int currentMSAA = 0;
                if (rendererRef->msaaSamples == VK_SAMPLE_COUNT_2_BIT) currentMSAA = 1;
                if (rendererRef->msaaSamples == VK_SAMPLE_COUNT_4_BIT) currentMSAA = 2;
                if (rendererRef->msaaSamples == VK_SAMPLE_COUNT_8_BIT) currentMSAA = 3;

                if (ImGui::Combo("Anti-Aliasing", &currentMSAA, msaaItems, IM_ARRAYSIZE(msaaItems))) {
                    VkSampleCountFlagBits newMSAA = VK_SAMPLE_COUNT_1_BIT;

                    if (currentMSAA == 0) newMSAA = VK_SAMPLE_COUNT_1_BIT;
                    if (currentMSAA == 1) newMSAA = VK_SAMPLE_COUNT_2_BIT;
                    if (currentMSAA == 2) newMSAA = VK_SAMPLE_COUNT_4_BIT;
                    if (currentMSAA == 3) newMSAA = VK_SAMPLE_COUNT_8_BIT;

                    // Trigger the rebuild using rendererRef!
                    rendererRef->pendingMsaaSamples = newMSAA; 
                    rendererRef->msaaNeedsRebuild = true;
                }

                ImGui::Spacing();
                ImGui::TextDisabled("Changing MSAA recompiles pipelines.");
            }
            ImGui::End();
        }

        // --- ABOUT WINDOW ---
        if (showAboutWindow) {
            ImGui::Begin("About", &showAboutWindow, ImGuiWindowFlags_AlwaysAutoResize);
            ImGui::TextColored(themePalette.primaryText, "Crescendo Engine — Spectra Editor");
            ImGui::Separator();
            ImGui::Text("Developed by Yan Nett");
            ImGui::Text("Powered by Vulkan & SDL2");
            ImGui::Spacing();
            ImGui::TextWrapped("A lightweight, high-performance 3D engine built for scalability.");
            ImGui::End();
        }

        // --- DEVELOPER CONSOLE WINDOW (rebuild2)
        if (showConsole) {
            ImGui::SetNextWindowSize(ImVec2(520, 300), ImGuiCond_FirstUseEver);
            

            ImGui::Begin("Developer Console", &showConsole);

            ImGui::BeginChild("ScrollingRegion", ImVec2(0, -ImGui::GetFrameHeightWithSpacing()), false, ImGuiWindowFlags_HorizontalScrollbar);

            for (const auto& msg : consoleLog) {
                // Check if the message starts with a bracket
                size_t startBracket = msg.text.find('[');
                size_t endBracket = msg.text.find(']');

                if (startBracket == 0 && endBracket != std::string::npos) {
                    // Split the string into "[Tag]" and " The rest of the message"
                    std::string tag = msg.text.substr(0, endBracket + 1);
                    std::string rest = msg.text.substr(endBracket + 1);

                    ImGui::TextColored(themePalette.selected, "%s", tag.c_str());
                    
                    // Tell ImGui to stay on the same line (0 pixel offset)
                    ImGui::SameLine(0.0f, 0.0f);
                    
                    // Draw the rest of the message in the originally assigned color
                    ImGui::TextColored(msg.color, "%s", rest.c_str());
                } else {
                    // If there are no brackets, just draw the whole line normally
                    ImGui::TextColored(msg.color, "%s", msg.text.c_str());
                }
            }

            if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
                ImGui::SetScrollHereY(1.0f);
            }
            ImGui::EndChild();

            ImGui::Separator();

            static char inputBuf[256] = "";
            bool reclaim_focus = false;

            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputText("##Input", inputBuf, IM_ARRAYSIZE(inputBuf), ImGuiInputTextFlags_EnterReturnsTrue)) {
                std::string command = inputBuf;
                if (!command.empty()) {
                    AddLog("] " + command, themePalette.primaryText);

                    // --- COMMAND PARSING LOGIC ---
                    size_t spacePos = command.find(" ");
                    
                    if (spacePos != std::string::npos) {
                        // We have a space, meaning they are trying to SET a value
                        std::string cmdName = command.substr(0, spacePos);
                        std::string cmdArg = command.substr(spacePos + 1);

                        if (floatConVars.find(cmdName) != floatConVars.end()) {
                            try {
                                float newVal = std::stof(cmdArg);
                                *floatConVars[cmdName] = newVal; // Update the actual game variable
                                AddLog(cmdName + " set to " + std::to_string(newVal), themePalette.success);
                            } catch (...) {
                                AddLog("Usage: " + cmdName + " <float>", themePalette.warning);
                            }
                        } else {
                            AddLog("Unknown command: " + cmdName, themePalette.warning);
                        }
                    } else {
                        // No space, meaning they are checking a value or running a single command
                        if (command == "clear") {
                            consoleLog.clear();
                        } else if (floatConVars.find(command) != floatConVars.end()) {
                            // Print current value
                            AddLog(command + " = " + std::to_string(*floatConVars[command]), themePalette.secondaryText);
                        } else {
                            AddLog("Unknown command: " + command, themePalette.warning);
                        }
                    }

                    inputBuf[0] = '\0'; // Clear Input
                    reclaim_focus = true;
                }
            }
            
            ImGui::SetItemDefaultFocus();
            if (reclaim_focus) ImGui::SetKeyboardFocusHere(-1);

            ImGui::End(); // Close Developer Console
        } // Closes if (showConsole)
        if (showAudioSynthWindow) {
            DrawAudioSynthesizerWindow();
        }
        if (showGroveVegetationWindow && engineState == EngineState::Editor) {
            DrawGroveVegetationWindow(*scene, camera);
        }
        if (showGroveTreeEditorWindow && engineState == EngineState::Editor && rendererRef && groveTreeEditor) {
            groveTreeEditor->Draw(*rendererRef, projectRoot, &showGroveTreeEditorWindow);
        }
        if (fluxWorkspace) fluxWorkspace->SetScene(scene, selectedObjectIndex);
        if (showFluxWorkspace && engineState == EngineState::Editor && fluxWorkspace) {
            fluxWorkspace->Draw(&showFluxWorkspace);
        }
        if (fluxWorkspace && rendererRef) {
            fluxWorkspace->PreparePreview(*rendererRef, io.DeltaTime, engineState == EngineState::Editor,
                                         showFluxWorkspace && engineState == EngineState::Editor);
        }
        if (showWorkspaceProjectConfirm && fluxWorkspace) {
            ImGui::SetNextWindowSize(ImVec2(460.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
            bool open = true;
            if (ImGui::Begin("Unsaved Flux workspace", &open,
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoDocking)) {
                ImGui::TextWrapped("The Flux workspace has unsaved changes in %s.",
                                   fluxWorkspace->CurrentPath().c_str());
                ImGui::TextWrapped("Save or discard them before changing projects.");
                ImGui::Separator();
                if (ImGui::Button("Save Effect")) {
                    if (fluxWorkspace->SaveAsset()) {
                        projectFrame.request = pendingWorkspaceProjectRequest;
                        pendingWorkspaceProjectRequest = {};
                        showWorkspaceProjectConfirm = false;
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("Discard Changes")) {
                    projectFrame.request = pendingWorkspaceProjectRequest;
                    pendingWorkspaceProjectRequest = {};
                    showWorkspaceProjectConfirm = false;
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel")) {
                    pendingWorkspaceProjectRequest = {};
                    showWorkspaceProjectConfirm = false;
                }
                if (!fluxWorkspace->Status().empty())
                    ImGui::TextWrapped("%s", fluxWorkspace->Status().c_str());
                if (!fluxWorkspace->Diagnostics().empty())
                    ImGui::TextWrapped("%s", fluxWorkspace->Diagnostics().c_str());
            }
            ImGui::End();
            if (!open) {
                pendingWorkspaceProjectRequest = {};
                showWorkspaceProjectConfirm = false;
            }
        }

        if (projectFrame.sceneVfx) {
            if (fluxWorkspace) {
                const std::string reloadedPath = fluxWorkspace->TakePendingSceneReload();
                if (!reloadedPath.empty()) {
                    std::string reloadError;
                    if (!projectFrame.sceneVfx->ReloadAsset(reloadedPath, &reloadError) && !reloadError.empty())
                        std::cerr << "[SceneVfx] " << reloadError << '\n';
                }
            }
            const CBaseEntity* workspacePreviewEntity = nullptr;
            if (engineState == EngineState::Editor && fluxWorkspace && fluxWorkspace->PreviewAttachedVisible()) {
                const int attachedIndex = fluxWorkspace->AttachedEntityIndex();
                if (attachedIndex >= 0 && static_cast<std::size_t>(attachedIndex) < scene->entities.size())
                    workspacePreviewEntity = scene->entities[static_cast<std::size_t>(attachedIndex)];
            }
            projectFrame.sceneVfx->SetWorkspacePreviewEntity(workspacePreviewEntity);
        }

        ImGui::Render(); 
    } // Closes EditorUI::Prepare()

    bool EditorUI::RaycastGroveTerrain(Scene& scene, const Camera& camera, glm::dvec3& hit) const {
        if (!scene.physics || !scene.physics->physicsSystem) return false;
        glm::dvec3 direction = glm::dvec3(camera.Front);
        const double length = glm::length(direction);
        if (!(length > 1e-9) || !std::isfinite(length)) return false;
        direction /= length;
        const glm::dvec3 displacement = direction * 100000.0;
        bool found = false;
        double nearest = 0.0;
        glm::dvec3 nearestHit{0.0};
        for (CBaseEntity* entity : scene.entities) {
            if (!entity) continue;
            auto* terrain = entity->GetComponent<TerrainComponent>();
            if (!terrain || terrain->Data().heights.empty()) continue;
            const auto sample = terrain->RayHit(camera.Position, displacement);
            if (!sample) continue;
            const double distance = glm::length(*sample - camera.Position);
            if (!found || distance < nearest) {
                found = true;
                nearest = distance;
                nearestHit = *sample;
            }
        }
        if (!found) return false;
        hit = nearestHit;
        return true;
    }

    void EditorUI::RecordGrovePlacementAdded(const Grove::Placement& placement) {
        if (!historyScene) return;
        editHistory.RecordApplied(&historyScene->vegetation,
            [this, placement](EditorCommandHistory::Direction direction) {
                Scene* scene = historyScene;
                if (!scene) return false;
                std::string error;
                const bool applied = direction == EditorCommandHistory::Direction::Undo
                    ? scene->vegetation.RemovePlacement(placement.id, &error)
                    : scene->vegetation.AddPlacement(placement, &error);
                if (!applied) {
                    groveStatus = error.empty() ? "Could not change Grove placement." : error;
                    groveStatusError = true;
                    return false;
                }
                scene->SyncGroveCollision();
                return true;
            });
    }

    void EditorUI::RecordGrovePlacementUpdated(const Grove::Placement& before, const Grove::Placement& after) {
        if (!historyScene) return;
        editHistory.RecordApplied(&historyScene->vegetation,
            [this, before, after](EditorCommandHistory::Direction direction) {
                Scene* scene = historyScene;
                if (!scene) return false;
                std::string error;
                const Grove::Placement& target = direction == EditorCommandHistory::Direction::Undo ? before : after;
                if (!scene->vegetation.UpdatePlacement(target, &error)) {
                    groveStatus = error.empty() ? "Could not update Grove placement." : error;
                    groveStatusError = true;
                    return false;
                }
                scene->SyncGroveCollision();
                return true;
            });
    }

    void EditorUI::RecordGrovePlacementRemoved(const Grove::Placement& placement) {
        if (!historyScene) return;
        editHistory.RecordApplied(&historyScene->vegetation,
            [this, placement](EditorCommandHistory::Direction direction) {
                Scene* scene = historyScene;
                if (!scene) return false;
                std::string error;
                const bool applied = direction == EditorCommandHistory::Direction::Undo
                    ? scene->vegetation.AddPlacement(placement, &error)
                    : scene->vegetation.RemovePlacement(placement.id, &error);
                if (!applied) {
                    groveStatus = error.empty() ? "Could not change Grove placement." : error;
                    groveStatusError = true;
                    return false;
                }
                scene->SyncGroveCollision();
                return true;
            });
    }

    void EditorUI::ResetGroveRecipeDraft(const Scene& scene) {
        groveRecipeDraft = {};
        groveSelectedRecipe = -1;
        groveRecipeId[0] = '\0';
        const auto& species = scene.vegetation.SpeciesList();
        if (!species.empty()) groveRecipeDraft.species = species.front().path;
    }

    void EditorUI::DrawGroveVegetationWindow(Scene& scene, Camera& camera) {
        const EditorThemePalette& palette = EditorThemeSystem::GetPalette();
        ImGui::SetNextWindowSize(ImVec2(480.0f, 760.0f), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin("Grove Vegetation", &showGroveVegetationWindow)) {
            ImGui::End();
            return;
        }

        auto& vegetation = scene.vegetation;
        const auto& speciesList = vegetation.SpeciesList();
        const auto setStatus = [this](std::string message, bool error) {
            groveStatus = std::move(message);
            groveStatusError = error;
        };

        if (!groveStatus.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, groveStatusError ? palette.warning : palette.success);
            ImGui::TextWrapped("%s", groveStatus.c_str());
            ImGui::PopStyleColor();
            ImGui::Spacing();
        }

        if (speciesList.empty()) {
            grovePlacementSpecies = 0;
            grovePlacementVariant = 0;
        } else {
            grovePlacementSpecies = std::clamp(grovePlacementSpecies, 0, static_cast<int>(speciesList.size()) - 1);
        }

        bool vegetationEnabled = vegetation.settings.enabled;
        if (ImGui::Checkbox("Enable Grove Vegetation", &vegetationEnabled)) {
            vegetation.settings.enabled = vegetationEnabled;
            Grove::ScatterStats stats;
            std::string error;
            if (!vegetation.RebuildScatter(scene, true, &stats, &error)) {
                setStatus(error.empty() ? "Could not toggle Grove vegetation." : error, true);
            } else {
                setStatus(vegetationEnabled ? "Grove vegetation enabled." : "Grove vegetation disabled.", false);
            }
            scene.SyncGroveCollision();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("Disable to compare the scene without vegetation.");
        ImGui::Spacing();

        // --- SPECIES ---
        if (ImGui::CollapsingHeader("Species", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SetNextItemWidth(std::max(80.0f, ImGui::GetContentRegionAvail().x - 92.0f));
            ImGui::InputTextWithHint("##GroveSpeciesPath", "assets/species/oak.tree", groveSpeciesPath,
                                     IM_ARRAYSIZE(groveSpeciesPath));
            ImGui::SameLine();
            if (ImGui::Button("Load .tree")) {
                const std::size_t before = speciesList.size();
                std::string error;
                if (vegetation.LoadSpecies(groveSpeciesPath, &error)) {
                    const auto& updated = vegetation.SpeciesList();
                    if (updated.size() > before) {
                        grovePlacementSpecies = static_cast<int>(updated.size()) - 1;
                        grovePlacementVariant = 0;
                        setStatus("Loaded species '" + updated.back().path + "'.", false);
                    } else {
                        setStatus("Species loaded.", false);
                    }
                    if (groveRecipeDraft.species.empty() && !updated.empty())
                        groveRecipeDraft.species = updated.front().path;
                } else {
                    setStatus(error.empty() ? "Could not load species." : error, true);
                }
            }
            ImGui::SetItemTooltip("Load a .tree species from a project-relative or project:// path.");
            if (speciesList.empty()) {
                ImGui::TextDisabled("No species loaded.");
            } else {
                for (const auto& species : speciesList) {
                    ImGui::BulletText("%s  (%zu variants)", species.path.c_str(), species.prepared.variants.size());
                }
            }
        }

        // --- MANUAL PLACEMENTS ---
        if (ImGui::CollapsingHeader("Manual Placements", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (speciesList.empty()) {
                ImGui::TextDisabled("Load a .tree species before placing trees.");
            } else {
                const auto& selectedSpecies = speciesList[static_cast<std::size_t>(grovePlacementSpecies)];
                if (ImGui::BeginCombo("Species", selectedSpecies.path.c_str())) {
                    for (int i = 0; i < static_cast<int>(speciesList.size()); ++i) {
                        const bool selected = i == grovePlacementSpecies;
                        if (ImGui::Selectable(speciesList[static_cast<std::size_t>(i)].path.c_str(), selected)) {
                            grovePlacementSpecies = i;
                            grovePlacementVariant = 0;
                        }
                        if (selected) ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
                const int variantCount = static_cast<int>(selectedSpecies.prepared.variants.size());
                if (variantCount > 0) {
                    grovePlacementVariant = std::clamp(grovePlacementVariant, 0, variantCount - 1);
                    ImGui::InputInt("Variant", &grovePlacementVariant, 1, 1);
                    grovePlacementVariant = std::clamp(grovePlacementVariant, 0, variantCount - 1);
                }
                ImGui::InputTextWithHint("ID", "manual_tree_01", grovePlacementId, IM_ARRAYSIZE(grovePlacementId));
                ImGui::InputFloat("Yaw (deg)", &grovePlacementYaw, 1.0f, 15.0f, "%.1f");
                ImGui::InputFloat("Scale", &grovePlacementScale, 0.05f, 0.25f, "%.2f");
                ImGui::InputFloat("Wind Phase (rad)", &grovePlacementWindPhase, 0.1f, 1.0f, "%.2f");

                if (ImGui::Button("Place at Terrain (Camera Ray)")) {
                    glm::dvec3 hit;
                    if (!RaycastGroveTerrain(scene, camera, hit)) {
                        setStatus("Camera ray did not hit any terrain.", true);
                    } else {
                        Grove::Placement placement;
                        placement.id = grovePlacementId;
                        placement.species = selectedSpecies.path;
                        placement.variant = static_cast<uint32_t>(std::max(0, grovePlacementVariant));
                        placement.position = hit;
                        placement.yawDegrees = grovePlacementYaw;
                        placement.scale = grovePlacementScale;
                        placement.windPhase = grovePlacementWindPhase;
                        placement.tint = glm::vec4(1.0f);
                        std::string error;
                        if (vegetation.AddPlacement(placement, &error)) {
                            RecordGrovePlacementAdded(placement);
                            scene.SyncGroveCollision();
                            setStatus("Placed '" + placement.id + "' at terrain hit.", false);
                        } else {
                            setStatus(error.empty() ? "Could not place tree." : error, true);
                        }
                    }
                }
                ImGui::SetItemTooltip("Casts a ray from the editor camera through the viewport centre to the nearest terrain hit.");
            }

            ImGui::Separator();
            ImGui::TextDisabled("Manual placement list");
            std::string pendingRemoveId;
            int manualIndex = 0;
            for (const auto& placement : vegetation.Placements()) {
                if (!placement.owner.empty()) continue;
                ImGui::PushID(manualIndex++);
                char entryLabel[512];
                std::snprintf(entryLabel, sizeof(entryLabel), "%s  (%s, variant %u)  [%.1f, %.1f, %.1f]",
                              placement.id.c_str(), placement.species.c_str(), placement.variant,
                              placement.position.x, placement.position.y, placement.position.z);
                if (ImGui::Selectable(entryLabel, groveSelectedManualId == placement.id)) {
                    groveSelectedManualId = placement.id;
                    groveManualEditPosition = placement.position;
                    groveManualEditYaw = placement.yawDegrees;
                    groveManualEditScale = placement.scale;
                    groveManualEditWindPhase = placement.windPhase;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove")) pendingRemoveId = placement.id;
                ImGui::PopID();
            }
            if (manualIndex == 0) ImGui::TextDisabled("No manual placements.");
            if (pendingRemoveId.empty() && !groveSelectedManualId.empty()) {
                if (const auto* selected = vegetation.FindPlacement(groveSelectedManualId)) {
                    ImGui::Separator();
                    ImGui::TextColored(palette.secondaryText, "Editing '%s'", selected->id.c_str());
                    float position[3] = {static_cast<float>(groveManualEditPosition.x),
                                         static_cast<float>(groveManualEditPosition.y),
                                         static_cast<float>(groveManualEditPosition.z)};
                    if (ImGui::DragFloat3("Edit Position", position, 0.1f)) {
                        groveManualEditPosition = glm::dvec3(position[0], position[1], position[2]);
                    }
                    ImGui::InputFloat("Edit Yaw (deg)", &groveManualEditYaw, 1.0f, 15.0f, "%.1f");
                    ImGui::InputFloat("Edit Scale", &groveManualEditScale, 0.05f, 0.25f, "%.2f");
                    ImGui::InputFloat("Edit Wind Phase", &groveManualEditWindPhase, 0.1f, 1.0f, "%.2f");
                    if (ImGui::Button("Apply Manual Edit")) {
                        Grove::Placement before = *selected;
                        Grove::Placement after = before;
                        after.position = groveManualEditPosition;
                        after.yawDegrees = groveManualEditYaw;
                        after.scale = groveManualEditScale;
                        after.windPhase = groveManualEditWindPhase;
                        std::string error;
                        if (vegetation.UpdatePlacement(after, &error)) {
                            RecordGrovePlacementUpdated(before, after);
                            scene.SyncGroveCollision();
                            setStatus("Updated manual placement '" + after.id + "'.", false);
                        } else {
                            setStatus(error.empty() ? "Could not update placement." : error, true);
                        }
                    }
                } else {
                    groveSelectedManualId.clear();
                }
            }
            if (!pendingRemoveId.empty()) {
                Grove::Placement removed;
                if (const auto* found = vegetation.FindPlacement(pendingRemoveId)) removed = *found;
                std::string error;
                if (vegetation.RemovePlacement(pendingRemoveId, &error)) {
                    if (groveSelectedManualId == pendingRemoveId) groveSelectedManualId.clear();
                    RecordGrovePlacementRemoved(removed);
                    scene.SyncGroveCollision();
                    setStatus("Removed manual placement '" + pendingRemoveId + "'.", false);
                } else {
                    setStatus(error.empty() ? "Could not remove placement." : error, true);
                }
            }
        }

        // --- SCATTER RECIPES ---
        if (ImGui::CollapsingHeader("Scatter Recipes", ImGuiTreeNodeFlags_DefaultOpen)) {
            const auto& recipes = vegetation.ScatterRecipes();
            if (groveSelectedRecipe >= static_cast<int>(recipes.size())) groveSelectedRecipe = -1;
            if (groveRecipeDraft.species.empty() && !speciesList.empty())
                groveRecipeDraft.species = speciesList.front().path;

            const bool dirty = vegetation.HasDirtyScatter();
            if (dirty)
                ImGui::TextColored(palette.warning, "Scatter state: DIRTY");
            else
                ImGui::TextColored(palette.success, "Scatter state: clean");
            ImGui::SameLine();
            ImGui::TextDisabled("(%zu recipes)", recipes.size());

            for (int i = 0; i < static_cast<int>(recipes.size()); ++i) {
                const auto& recipe = recipes[static_cast<std::size_t>(i)];
                char label[768];
                std::snprintf(label, sizeof(label), "%s  [%s, %.1f/ha, %s]", recipe.id.c_str(),
                              recipe.species.c_str(), recipe.densityPerHectare,
                              recipe.enabled ? "enabled" : "disabled");
                ImGui::PushID(i);
                if (ImGui::Selectable(label, groveSelectedRecipe == i)) {
                    groveSelectedRecipe = i;
                    groveRecipeDraft = recipe;
                    std::snprintf(groveRecipeId, sizeof(groveRecipeId), "%s", recipe.id.c_str());
                }
                ImGui::PopID();
            }
            if (recipes.empty()) ImGui::TextDisabled("No scatter recipes.");

            if (ImGui::Button("New Recipe")) ResetGroveRecipeDraft(scene);
            ImGui::SameLine();
            if (ImGui::Button("Add Recipe")) {
                Grove::ScatterRecipe recipe = groveRecipeDraft;
                recipe.id = groveRecipeId;
                std::string error;
                if (vegetation.AddScatterRecipe(recipe, &error)) {
                    groveSelectedRecipe = static_cast<int>(vegetation.ScatterRecipes().size()) - 1;
                    groveRecipeDraft = vegetation.ScatterRecipes().back();
                    scene.SyncGroveCollision();
                    setStatus("Added scatter recipe '" + groveRecipeDraft.id + "'.", false);
                } else {
                    setStatus(error.empty() ? "Could not add scatter recipe." : error, true);
                }
            }
            const bool hasSelection = groveSelectedRecipe >= 0 &&
                groveSelectedRecipe < static_cast<int>(recipes.size());
            ImGui::SameLine();
            ImGui::BeginDisabled(!hasSelection);
            if (ImGui::Button("Update Recipe")) {
                Grove::ScatterRecipe recipe = groveRecipeDraft;
                recipe.id = groveRecipeId;
                std::string error;
                if (vegetation.UpdateScatterRecipe(static_cast<std::size_t>(groveSelectedRecipe), recipe, &error)) {
                    groveRecipeDraft = vegetation.ScatterRecipes()[static_cast<std::size_t>(groveSelectedRecipe)];
                    std::snprintf(groveRecipeId, sizeof(groveRecipeId), "%s", groveRecipeDraft.id.c_str());
                    scene.SyncGroveCollision();
                    setStatus("Updated scatter recipe '" + groveRecipeDraft.id + "'.", false);
                } else {
                    setStatus(error.empty() ? "Could not update scatter recipe." : error, true);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Remove Recipe")) {
                const std::string removedId = recipes[static_cast<std::size_t>(groveSelectedRecipe)].id;
                std::string error;
                if (vegetation.RemoveScatterRecipe(static_cast<std::size_t>(groveSelectedRecipe), &error)) {
                    ResetGroveRecipeDraft(scene);
                    scene.SyncGroveCollision();
                    setStatus("Removed scatter recipe '" + removedId + "'.", false);
                } else {
                    setStatus(error.empty() ? "Could not remove scatter recipe." : error, true);
                }
            }
            ImGui::EndDisabled();

            ImGui::Separator();
            const bool editingRecipe = groveSelectedRecipe >= 0 &&
                groveSelectedRecipe < static_cast<int>(vegetation.ScatterRecipes().size());
            if (editingRecipe)
                ImGui::TextColored(palette.secondaryText, "Editing '%s'",
                                   vegetation.ScatterRecipes()[static_cast<std::size_t>(groveSelectedRecipe)].id.c_str());
            else
                ImGui::TextDisabled("New recipe draft");

            ImGui::InputText("Recipe ID", groveRecipeId, IM_ARRAYSIZE(groveRecipeId));
            const char* speciesPreview = groveRecipeDraft.species.empty()
                ? "(select species)" : groveRecipeDraft.species.c_str();
            if (ImGui::BeginCombo("Recipe Species", speciesPreview)) {
                for (const auto& species : speciesList) {
                    const bool selected = species.path == groveRecipeDraft.species;
                    if (ImGui::Selectable(species.path.c_str(), selected))
                        groveRecipeDraft.species = species.path;
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                if (speciesList.empty()) ImGui::TextDisabled("No species loaded.");
                ImGui::EndCombo();
            }

            const uint64_t seedStep = 1;
            const uint64_t seedFastStep = 100;
            ImGui::InputScalar("Seed", ImGuiDataType_U64, &groveRecipeDraft.seed, &seedStep, &seedFastStep);
            ImGui::InputDouble("Density (/ha)", &groveRecipeDraft.densityPerHectare, 1.0, 10.0, "%.2f");
            ImGui::InputDouble("Cell Size (m)", &groveRecipeDraft.cellSize, 1.0, 8.0, "%.2f");
            ImGui::InputDouble("Min Spacing (m)", &groveRecipeDraft.minSpacing, 0.25, 1.0, "%.2f");
            ImGui::InputDouble("Max Slope (deg)", &groveRecipeDraft.maxSlopeDegrees, 1.0, 5.0, "%.1f");
            ImGui::InputDouble("Min Height (m)", &groveRecipeDraft.minHeight, 1.0, 10.0, "%.1f");
            ImGui::InputDouble("Max Height (m)", &groveRecipeDraft.maxHeight, 1.0, 10.0, "%.1f");
            ImGui::InputDouble("Road Shoulder (m)", &groveRecipeDraft.roadShoulder, 0.25, 1.0, "%.2f");
            ImGui::InputDouble("Road Safety Setback (m)", &groveRecipeDraft.roadSafetySetback, 0.25, 1.0, "%.2f");
            ImGui::InputDouble("Tree Radius (m)", &groveRecipeDraft.treeRadius, 0.1, 0.5, "%.2f");
            ImGui::InputDouble("Scale Min", &groveRecipeDraft.scaleMin, 0.05, 0.1, "%.2f");
            ImGui::InputDouble("Scale Max", &groveRecipeDraft.scaleMax, 0.05, 0.1, "%.2f");
            ImGui::Checkbox("Include Road Barriers", &groveRecipeDraft.includeRoadBarriers);
            ImGui::SameLine();
            ImGui::Checkbox("Enabled", &groveRecipeDraft.enabled);

            ImGui::Separator();
            ImGui::TextDisabled("Surface Filtering");
            ImGui::Checkbox("Enable Surface Filtering", &groveRecipeDraft.surface.enabled);
            ImGui::SetItemTooltip("Require candidates to lie on permitted landscape material layers. Filtered recipes reject missing or invalid surface data.");
            const std::vector<std::string> sceneLayers = scene.SurfaceLayerNames();
            const auto listedIn = [](const std::vector<std::string>& list, const std::string& name) {
                return std::find(list.begin(), list.end(), name) != list.end();
            };
            auto& surfaceFilter = groveRecipeDraft.surface;
            const auto warningText = [&](const char* fmt, const auto&... args) {
                ImGui::PushStyleColor(ImGuiCol_Text, palette.warning);
                ImGui::TextWrapped(fmt, args...);
                ImGui::PopStyleColor();
            };
            if (sceneLayers.empty()) {
                warningText("No landscape surface layers in this scene; enabled surface filters reject every candidate.");
            } else {
                ImGui::TextDisabled("Stable layers come from the scene landscape (base = terrain base material).");
                for (const auto& layerName : sceneLayers) {
                    ImGui::PushID(layerName.c_str());
                    bool allowed = listedIn(surfaceFilter.allowedLayers, layerName);
                    if (ImGui::Checkbox("Allowed", &allowed)) {
                        auto found = std::find(surfaceFilter.allowedLayers.begin(),
                                               surfaceFilter.allowedLayers.end(), layerName);
                        if (allowed) {
                            if (found == surfaceFilter.allowedLayers.end())
                                surfaceFilter.allowedLayers.push_back(layerName);
                            auto excludedFound = std::find(surfaceFilter.excludedLayers.begin(),
                                                          surfaceFilter.excludedLayers.end(), layerName);
                            if (excludedFound != surfaceFilter.excludedLayers.end())
                                surfaceFilter.excludedLayers.erase(excludedFound);
                        } else if (found != surfaceFilter.allowedLayers.end()) {
                            surfaceFilter.allowedLayers.erase(found);
                        }
                    }
                    ImGui::SameLine();
                    bool excluded = listedIn(surfaceFilter.excludedLayers, layerName);
                    if (ImGui::Checkbox("Excluded", &excluded)) {
                        auto found = std::find(surfaceFilter.excludedLayers.begin(),
                                               surfaceFilter.excludedLayers.end(), layerName);
                        if (excluded) {
                            if (found == surfaceFilter.excludedLayers.end())
                                surfaceFilter.excludedLayers.push_back(layerName);
                            auto allowedFound = std::find(surfaceFilter.allowedLayers.begin(),
                                                          surfaceFilter.allowedLayers.end(), layerName);
                            if (allowedFound != surfaceFilter.allowedLayers.end())
                                surfaceFilter.allowedLayers.erase(allowedFound);
                        } else if (found != surfaceFilter.excludedLayers.end()) {
                            surfaceFilter.excludedLayers.erase(found);
                        }
                    }
                    ImGui::SameLine();
                    ImGui::TextUnformatted(layerName.c_str());
                    ImGui::PopID();
                }
            }
            for (const auto& layer : surfaceFilter.allowedLayers) {
                if (!listedIn(sceneLayers, layer))
                    warningText("Missing allowed layer '%s': candidates will be rejected until this landscape layer exists.",
                        layer.c_str());
            }
            for (const auto& layer : surfaceFilter.excludedLayers) {
                if (!listedIn(sceneLayers, layer))
                    warningText("Excluded layer '%s' is not present in this scene; the exclusion has no effect.",
                        layer.c_str());
            }
            if (ImGui::InputDouble("Min Allowed Weight", &surfaceFilter.minAllowedWeight, 0.05, 0.1, "%.2f"))
                surfaceFilter.minAllowedWeight = std::clamp(surfaceFilter.minAllowedWeight, 0.0, 1.0);
            if (ImGui::InputDouble("Excluded Weight Threshold", &surfaceFilter.excludedThreshold, 0.01, 0.05, "%.2f"))
                surfaceFilter.excludedThreshold = std::clamp(surfaceFilter.excludedThreshold, 0.0, 1.0);
            if (ImGui::InputDouble("Density From Layer Weight", &surfaceFilter.densityFromWeight, 0.05, 0.1, "%.2f"))
                surfaceFilter.densityFromWeight = std::clamp(surfaceFilter.densityFromWeight, 0.0, 1.0);
            if (ImGui::InputDouble("Surface Edge Clearance (m)", &surfaceFilter.edgeClearance, 0.25, 1.0, "%.2f"))
                surfaceFilter.edgeClearance = std::clamp(surfaceFilter.edgeClearance, 0.0, 1000000.0);
            ImGui::Checkbox("Surface Eligibility Overlay", &showGroveSurfaceOverlay);
            ImGui::SetItemTooltip("Draws green/red/amber sample points in the viewport for the selected recipe's surface filter.");

            ImGui::Separator();
            ImGui::TextDisabled("Circle Exclusions");
            if (ImGui::Button("Add Circle Exclusion")) {
                Grove::ScatterExclusion exclusion;
                exclusion.shape = Grove::ScatterExclusion::Shape::Circle;
                exclusion.center = glm::dvec2(0.0, 0.0);
                exclusion.radius = 10.0;
                exclusion.margin = 0.0;
                groveRecipeDraft.exclusions.push_back(exclusion);
            }
            int pendingExclusion = -1;
            int circleIndex = 0;
            for (int i = 0; i < static_cast<int>(groveRecipeDraft.exclusions.size()); ++i) {
                auto& exclusion = groveRecipeDraft.exclusions[static_cast<std::size_t>(i)];
                ImGui::PushID(i);
                if (exclusion.shape == Grove::ScatterExclusion::Shape::Circle) {
                    ++circleIndex;
                    ImGui::Separator();
                    ImGui::Text("Circle Exclusion %d", circleIndex);
                    ImGui::InputDouble("Center X", &exclusion.center.x, 1.0, 10.0, "%.2f");
                    ImGui::InputDouble("Center Y", &exclusion.center.y, 1.0, 10.0, "%.2f");
                    ImGui::InputDouble("Radius (m)", &exclusion.radius, 1.0, 10.0, "%.2f");
                    ImGui::InputDouble("Margin (m)", &exclusion.margin, 0.5, 5.0, "%.2f");
                    if (ImGui::SmallButton("Remove Exclusion")) pendingExclusion = i;
                } else {
                    ImGui::TextDisabled("Polygon exclusion (%zu points)", exclusion.points.size());
                    if (ImGui::SmallButton("Remove Polygon")) pendingExclusion = i;
                }
                ImGui::PopID();
            }
            if (pendingExclusion >= 0 &&
                pendingExclusion < static_cast<int>(groveRecipeDraft.exclusions.size())) {
                groveRecipeDraft.exclusions.erase(
                    groveRecipeDraft.exclusions.begin() + pendingExclusion);
            }

            ImGui::Separator();
            if (ImGui::Button("Rebuild Dirty")) {
                Grove::ScatterStats stats;
                std::string error;
                if (vegetation.RebuildScatter(scene, false, &stats, &error)) {
                    scene.SyncGroveCollision();
                    setStatus("Rebuilt dirty scatter cells (" + std::to_string(stats.placed) + " placed).", false);
                } else {
                    setStatus(error.empty() ? "Could not rebuild scatter." : error, true);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Rebuild All")) {
                Grove::ScatterStats stats;
                std::string error;
                if (vegetation.RebuildScatter(scene, true, &stats, &error)) {
                    scene.SyncGroveCollision();
                    setStatus("Rebuilt all scatter cells (" + std::to_string(stats.placed) + " placed).", false);
                } else {
                    setStatus(error.empty() ? "Could not rebuild scatter." : error, true);
                }
            }
        }

        // --- WIND & LOD CROSSFADE ---
        if (ImGui::CollapsingHeader("Wind & LOD Crossfade", ImGuiTreeNodeFlags_DefaultOpen)) {
            Grove::WindSettings wind = vegetation.settings.wind;
            bool windChanged = false;
            windChanged |= ImGui::Checkbox("Enable Wind", &wind.enabled);
            glm::vec2 windDirection = wind.direction;
            if (ImGui::InputFloat2("Wind Direction", glm::value_ptr(windDirection), "%.2f")) {
                wind.direction = windDirection;
                windChanged = true;
            }
            windChanged |= ImGui::InputFloat("Steady Bend (rad)", &wind.strength, 0.005f, 0.02f, "%.3f");
            windChanged |= ImGui::InputFloat("Gust Bend (rad)", &wind.gustStrength, 0.005f, 0.02f, "%.3f");
            windChanged |= ImGui::InputFloat("Gust Frequency (Hz)", &wind.frequency, 0.05f, 0.2f, "%.2f");
            windChanged |= ImGui::InputFloat("Flutter Frequency (Hz)", &wind.flutterFrequency, 0.1f, 0.5f, "%.2f");
            windChanged |= ImGui::InputFloat("Flutter Amplitude (m)", &wind.flutterAmplitude, 0.01f, 0.05f, "%.3f");
            if (windChanged) {
                std::string error;
                if (vegetation.SetWindSettings(wind, &error)) {
                    setStatus("Updated Grove wind settings.", false);
                } else {
                    setStatus(error.empty() ? "Invalid Grove wind settings." : error, true);
                }
            }
            double crossfade = vegetation.settings.cull.crossfadeMeters;
            if (ImGui::InputDouble("LOD Crossfade Width (m)", &crossfade, 0.5, 2.0, "%.2f")) {
                vegetation.settings.cull.crossfadeMeters = std::clamp(crossfade, 0.0, 10000.0);
            }
            ImGui::Checkbox("Screen-Space LOD Scaling", &vegetation.settings.cull.screenSpaceLod);
            if (vegetation.settings.cull.screenSpaceLod) {
                double reference = vegetation.settings.cull.screenSpaceReferenceHeight;
                if (ImGui::InputDouble("Reference Canopy Height (m)", &reference, 0.5, 2.0, "%.2f")) {
                    vegetation.settings.cull.screenSpaceReferenceHeight = std::clamp(reference, 0.1, 1000.0);
                }
            }
            ImGui::TextDisabled("Crossfade uses complementary screen-space dither on both tiers and shadows.");
        }

        // --- IMPOSTORS & FOREST STREAMING ---
        if (ImGui::CollapsingHeader("Impostors & Forest Streaming", ImGuiTreeNodeFlags_DefaultOpen)) {
            double impostorDistance = vegetation.settings.impostorDistance;
            if (ImGui::InputDouble("Impostor Distance (m)", &impostorDistance, 1.0, 10.0, "%.1f")) {
                vegetation.settings.impostorDistance = std::clamp(impostorDistance, 0.0, 1000000.0);
            }
            double impostorHysteresis = vegetation.settings.cull.impostorHysteresisMeters;
            if (ImGui::InputDouble("Impostor Hysteresis (m)", &impostorHysteresis, 0.5, 2.0, "%.1f")) {
                vegetation.settings.cull.impostorHysteresisMeters = std::clamp(impostorHysteresis, 0.0, 10000.0);
            }
            ImGui::TextDisabled("%s", vegetation.settings.impostorDistance > 0.0
                ? "Species with a matching .impostor.json sidecar use discrete-azimuth billboards beyond this distance (shadowless)."
                : "Impostor distance 0 keeps geometric LOD tiers only. Generate sidecars with CrescendoGrove --impostor.");
            bool streamingEnabled = vegetation.settings.streaming.enabled;
            if (ImGui::Checkbox("Enable Scatter Cell Streaming", &streamingEnabled)) {
                vegetation.settings.streaming.enabled = streamingEnabled;
                if (streamingEnabled) {
                    std::string error;
                    if (!vegetation.UpdateStreaming(scene, camera.Position, nullptr, &error))
                        setStatus(error.empty() ? "Could not stream scatter cells." : error, true);
                } else if (!vegetation.RebuildScatter(scene, true, nullptr, nullptr)) {
                    setStatus("Could not rebuild full scatter after disabling streaming.", true);
                }
                scene.SyncGroveCollision();
            }
            if (vegetation.settings.streaming.enabled) {
                auto& streaming = vegetation.settings.streaming;
                ImGui::Checkbox("Async Worker Rebuild", &streaming.async);
                ImGui::SetItemTooltip("Prepares scatter candidates on a worker thread and publishes them at the next safe frame.");
                ImGui::InputDouble("Predictive Lookahead (s)", &streaming.predictiveSeconds, 0.1, 0.5, "%.2f");
                streaming.predictiveSeconds = std::clamp(streaming.predictiveSeconds, 0.0, 10.0);
                ImGui::InputDouble("Load Radius (m)", &streaming.loadRadius, 5.0, 25.0, "%.1f");
                ImGui::InputDouble("Unload Radius (m)", &streaming.unloadRadius, 5.0, 25.0, "%.1f");
                if (streaming.unloadRadius < streaming.loadRadius) streaming.unloadRadius = streaming.loadRadius;
                int residentCells = static_cast<int>(streaming.maxResidentCells);
                int residentInstances = static_cast<int>(streaming.maxResidentInstances);
                if (ImGui::InputInt("Max Resident Cells", &residentCells, 1, 8))
                    streaming.maxResidentCells = static_cast<uint32_t>(std::clamp(residentCells, 1, 1000000));
                if (ImGui::InputInt("Max Resident Instances", &residentInstances, 64, 512))
                    streaming.maxResidentInstances = static_cast<uint32_t>(std::clamp(residentInstances, 1, 1000000));
                if (ImGui::Button("Update Streaming Around Camera")) {
                    std::string error;
                    if (vegetation.UpdateStreaming(scene, camera.Position, nullptr, &error)) {
                        scene.SyncGroveCollision();
                        setStatus("Updated streamed scatter cells.", false);
                    } else {
                        setStatus(error.empty() ? "Streaming update failed." : error, true);
                    }
                }
                const auto& stream = vegetation.LastStreamingStats();
                ImGui::BulletText("Streamed: %u cells, %u instances | loaded %u, unloaded %u, skipped %u",
                                  stream.residentCells, stream.residentInstances, stream.loadedThisUpdate,
                                  stream.unloadedThisUpdate, stream.skippedBudget);
                ImGui::BulletText("Mode: %s | pending jobs %u | dirty cells %u",
                                  stream.async ? "async" : "sync", stream.pendingJobs, stream.pendingDirtyCells);
            }
        }

        // --- GPU CULLING & FOREST OVERVIEW ---
        if (ImGui::CollapsingHeader("GPU Culling & Forest Overview", ImGuiTreeNodeFlags_DefaultOpen)) {
            bool gpuCulling = vegetation.settings.cull.gpuCulling;
            if (ImGui::Checkbox("GPU-Driven Instance Culling", &gpuCulling)) {
                vegetation.settings.cull.gpuCulling = gpuCulling;
            }
            ImGui::SetItemTooltip("Compute shader compacts per-batch instances and writes indirect draw counts for color and shadow passes.");
            bool hiZOcclusion = vegetation.settings.cull.hiZOcclusion;
            if (ImGui::Checkbox("Hi-Z Occlusion Culling", &hiZOcclusion))
                vegetation.settings.cull.hiZOcclusion = hiZOcclusion;
            ImGui::SetItemTooltip("Builds a per-frame reversed-Z Hi-Z pyramid after opaque geometry and conservatively culls GPU-driven resident instances. Requires GPU-driven selection.");
            bool residentEnabled = vegetation.settings.gpuResident.enabled;
            if (ImGui::Checkbox("GPU-Resident Instance Storage", &residentEnabled))
                vegetation.settings.gpuResident.enabled = residentEnabled;
            ImGui::SetItemTooltip("Persistent device-local instance records with dirty-range staging updates. Requires GPU culling.");
            if (vegetation.settings.gpuResident.enabled) {
                bool gpuDriven = vegetation.settings.gpuResident.gpuDrivenSelection;
                if (ImGui::Checkbox("GPU-Driven Selection & Compaction", &gpuDriven))
                    vegetation.settings.gpuResident.gpuDrivenSelection = gpuDriven;
                ImGui::SetItemTooltip("Classifies and compacts resident placements in compute. Falls back to CPU selection when budgets, capacity or impostors require CPU ordering/state.");
                int maxResident = static_cast<int>(vegetation.settings.gpuResident.maxResidentInstances);
                if (ImGui::InputInt("Max Resident Instances", &maxResident, 1024, 8192))
                    vegetation.settings.gpuResident.maxResidentInstances =
                        static_cast<uint32_t>(std::clamp(maxResident, 1, static_cast<int>(Grove::MaxGroveInstances)));
                double maxMiB = static_cast<double>(vegetation.settings.gpuResident.maxResidentBytes) / (1024.0 * 1024.0);
                if (ImGui::InputDouble("Max Resident Budget (MiB)", &maxMiB, 1.0, 8.0, "%.1f"))
                    vegetation.settings.gpuResident.maxResidentBytes = static_cast<uint64_t>(
                        std::clamp(maxMiB, 0.1, 1024.0) * 1024.0 * 1024.0);
            }
            const auto& layers = vegetation.ScatterLayers();
            if (layers.empty()) {
                ImGui::TextDisabled("No scatter cells yet. Rebuild scatter to populate forest residency.");
            } else {
                ImGui::TextColored(palette.secondaryText, "Forest cells");
                for (const auto& [id, layer] : layers) {
                    uint32_t total = 0, resident = 0, dirty = 0;
                    for (const auto& [key, cell] : layer.cells) {
                        ++total;
                        resident += cell.resident ? 1u : 0u;
                        dirty += (cell.dirty || cell.acceptedValid) ? 1u : 0u;
                    }
                    ImGui::BulletText("%s: %u cells, %u resident, %u dirty",
                                      id.c_str(), total, resident, dirty);
                }
            }
            const auto& render = rendererRef ? rendererRef->GetGroveStats() : Grove::RenderStats{};
            const auto& rendererStats = rendererRef ? rendererRef->GetGroveStats() : Grove::RenderStats{};
            ImGui::BulletText("GPU culling: %s%s | dispatches %u (%u finalize) | indirect draws %u",
                              render.gpuCulling ? "active" : "inactive",
                              render.gpuCullFallback ? " (fallback)" : "",
                              render.gpuCullDispatches, render.gpuCullFinalizeDispatches, render.gpuCullDraws);
            if (vegetation.settings.gpuResident.enabled) {
                ImGui::BulletText("GPU residency: %s%s | %u/%u records | pending retire %u | overflow %u | evictions %u",
                                  rendererStats.gpuResident ? "active" : "inactive",
                                  rendererStats.gpuResidentFallback ? " (fallback)" : "",
                                  rendererStats.residentInstances, rendererStats.residentCapacity,
                                  rendererStats.residentPendingRetirees, rendererStats.residentOverflow,
                                  rendererStats.residentEvictions);
                ImGui::BulletText("Resident upload: %u bytes in %u ranges/frame | selection %u bytes | batch params %u bytes | memory %.2f MiB",
                                  rendererStats.uploadedResidentBytes, rendererStats.residentUploadRanges,
                                  rendererStats.uploadedSelectionBytes, rendererStats.uploadedGpuBatchParamsBytes,
                                  static_cast<double>(rendererStats.residentBytes) / (1024.0 * 1024.0));
                if (vegetation.settings.gpuResident.gpuDrivenSelection) {
                    ImGui::BulletText("GPU-driven selection: %s%s | %u candidates | %u batches | metadata %.2f MiB",
                                      rendererStats.gpuDrivenSelection ? "active" : "inactive",
                                      rendererStats.gpuDrivenFallback ? " (fallback)" : "",
                                      rendererStats.gpuDrivenCandidates, rendererStats.gpuDrivenBatches,
                                      static_cast<double>(rendererStats.residentMetadataBytes +
                                          rendererStats.residentBatchParamBytes) / (1024.0 * 1024.0));
                }
            }
            if (vegetation.settings.cull.hiZOcclusion) {
                ImGui::BulletText("Hi-Z occlusion: %s%s | %u levels | %u build dispatches | %u culled candidate-batch tests (prev frame)",
                                  rendererStats.hiZOcclusion ? "active" : "inactive",
                                  rendererStats.hiZOcclusionFallback ? " (fallback)" : "",
                                  rendererStats.hiZPyramidLevels, rendererStats.hiZBuildDispatches,
                                  rendererStats.hiZCulledCandidates);
            }
        }

        // --- COLLISION & STATS ---
        if (ImGui::CollapsingHeader("Collision & Stats", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (ImGui::Checkbox("Enable Grove Collision", &vegetation.settings.enableCollision))
                scene.SyncGroveCollision();
            ImGui::TextDisabled("Collision bodies: %zu", scene.GroveCollisionBodyCount());

            ImGui::Separator();
            const auto& scatter = vegetation.LastScatterStats();
            ImGui::TextColored(palette.secondaryText, "Scatter Stats");
            ImGui::BulletText("Cells: %u considered, %u rebuilt | Disabled recipes skipped: %u",
                              scatter.cellsConsidered, scatter.cellsRebuilt, scatter.skippedDisabled);
            ImGui::BulletText("Candidates: %u | Placed: %u", scatter.candidates, scatter.placed);
            ImGui::BulletText("Rejected: terrain %u, height %u, slope %u, road %u, exclusion %u, spacing %u",
                              scatter.rejectedTerrain, scatter.rejectedHeight, scatter.rejectedSlope,
                              scatter.rejectedRoad, scatter.rejectedExclusion, scatter.rejectedSpacing);
            ImGui::BulletText("Surface rejected: %u (missing %u, edge %u, density %u)",
                              scatter.rejectedSurface, scatter.rejectedSurfaceMissing,
                              scatter.rejectedSurfaceEdge, scatter.rejectedSurfaceDensity);

            ImGui::Separator();
            const Grove::RenderStats render = rendererRef ? rendererRef->GetGroveStats() : Grove::RenderStats{};
            ImGui::TextColored(palette.secondaryText, "Renderer Stats");
            ImGui::BulletText("Enabled: %s | Species: %u | Materials: %u%s",
                              render.enabled ? "yes" : "no", render.speciesCount, render.materialCount,
                              render.materialOverflow ? " | MATERIAL OVERFLOW" : "");
            if (render.gpuDrivenSelection) {
                ImGui::BulletText("Visible (GPU-resolved): draws %u | Shadow draws: %u",
                                  render.visibleDraws, render.shadowDraws);
            } else {
                ImGui::BulletText("Visible: %u (%u draws) | Shadow: %u (%u draws)",
                                  render.visibleInstances, render.visibleDraws,
                                  render.shadowInstances, render.shadowDraws);
            }
            ImGui::BulletText("Legacy instance upload: visible %u, shadow %u bytes",
                              render.uploadedVisibleBytes, render.uploadedShadowBytes);
            ImGui::BulletText("GPU resident upload: %u bytes in %u ranges | selection %u bytes",
                              render.uploadedResidentBytes, render.residentUploadRanges, render.uploadedSelectionBytes);
            ImGui::BulletText("GPU culling: %s%s | dispatches %u (%u finalize) | indirect draws %u",
                              render.gpuCulling ? "active" : "inactive",
                              render.gpuCullFallback ? " (fallback)" : "",
                              render.gpuCullDispatches, render.gpuCullFinalizeDispatches, render.gpuCullDraws);
            ImGui::BulletText("CPU measurements: selection %.3f ms, preparation %.3f ms, render+present %.3f ms",
                              render.lastSelectionMs, render.lastPreparationMs, render.completeFrameMs);
            if (render.gpuTimingAvailable) {
                ImGui::BulletText("GPU timing (Grove phases): upload %.3f, shadow cull %.3f, shadow finalize %.3f, shadow draws %.3f ms",
                                  render.gpuUploadMs, render.gpuShadowCullMs, render.gpuShadowFinalizeMs,
                                  render.gpuShadowRenderMs);
                ImGui::BulletText("GPU timing (Grove phases): color cull %.3f, color finalize %.3f, color draws %.3f, impostor %.3f, Grove total %.3f ms",
                                  render.gpuColorCullMs, render.gpuColorFinalizeMs, render.gpuColorRenderMs,
                                  render.gpuImpostorMs, render.gpuTotalMs);
                ImGui::BulletText("GPU timing (frame): opaque %.3f, Hi-Z build %.3f, full frame %.3f ms",
                                  render.gpuOpaqueMs, render.gpuHiZBuildMs, render.gpuFrameMs);
            } else {
                ImGui::TextDisabled("GPU timestamps unavailable on this queue/device.");
            }
            ImGui::BulletText("Wind: %s | Crossfade visible %u, shadow %u",
                              render.windEnabled ? "enabled" : "disabled",
                              render.visibleCrossfade, render.shadowCrossfade);
            ImGui::BulletText("Impostors: %u instances, %u draws, %u bytes | Cull impostors %u",
                              render.impostorInstances, render.impostorDraws, render.uploadedImpostorBytes,
                              render.culling.visibleImpostors);
            ImGui::BulletText("Culling: %u placements, %u cells (%u tested), %u candidates",
                              render.culling.placements, render.culling.cellsTotal,
                              render.culling.cellsTested, render.culling.candidates);
            ImGui::BulletText("Cull visibility: %u visible, %u shadow, %u visible dropped, %u shadow dropped",
                              render.culling.visible, render.culling.shadow,
                              render.culling.droppedVisible, render.culling.droppedShadow);
        }

        ImGui::End();
    }

    void EditorUI::Render(VkCommandBuffer cmd) {
        ImDrawData* draw_data = ImGui::GetDrawData();
        if (draw_data) {
            ImGui_ImplVulkan_RenderDrawData(draw_data, cmd);
        }
    }

    void EditorUI::HandleInput(SDL_Event& event) {
        if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
            CancelTerrainStroke();
            terrainSampling = false;
        }
        ImGui_ImplSDL2_ProcessEvent(&event);
    }

    void EditorUI::DrawAudioSynthesizerWindow() {
        ImGuiViewport* audioViewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(
            ImVec2(audioViewport->Pos.x + audioViewport->Size.x * 0.5f,
                   audioViewport->Pos.y + audioViewport->Size.y * 0.5f),
            ImGuiCond_Appearing,
            ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(880, 680), ImGuiCond_FirstUseEver);

        const EditorThemePalette& audioPalette = EditorThemeSystem::GetPalette();
        if (!ImGui::Begin("Audio Synthesizer & Sound Lab", &showAudioSynthWindow)) {
            ImGui::End();
            return;
        }

        const ImVec4 audioAccent = audioPalette.selected;
        ImDrawList* audioDrawList = ImGui::GetWindowDrawList();
        ImVec2 audioPanelMin = ImGui::GetCursorScreenPos();
        ImVec2 audioPanelMax(audioPanelMin.x + ImGui::GetContentRegionAvail().x,
                             audioPanelMin.y + ImGui::GetContentRegionAvail().y);
        audioDrawList->AddRectFilledMultiColor(
            audioPanelMin,
            audioPanelMax,
            ToImU32(audioPalette.panelBackground),
            ToImU32(audioPalette.panelBackground),
            ToImU32(audioPalette.background),
            ToImU32(audioPalette.background));
        audioDrawList->AddRect(
            audioPanelMin,
            audioPanelMax,
            ToImU32(audioPalette.border),
            0.0f,
            0,
            1.0f);
        audioDrawList->AddRectFilledMultiColor(
            audioPanelMin,
            ImVec2(audioPanelMax.x, audioPanelMin.y + 46.0f),
            ToImU32(audioPalette.primaryText, 0.10f),
            ToImU32(audioPalette.primaryText, 0.10f),
            ToImU32(audioPalette.primaryText, 0.0f),
            ToImU32(audioPalette.primaryText, 0.0f));
        ImGui::BeginChild("SynthControls", ImVec2(0.0f, -238.0f), false);

        auto MidiToFrequency = [](int midiNote) {
            return 440.0f * std::pow(2.0f, (static_cast<float>(midiNote) - 69.0f) / 12.0f);
        };

        auto PlaySequencerLoop = [&]() {
            constexpr size_t sequencerStepCount = 16;
            if (!AudioServer::Get()) return;

            constexpr uint32_t sampleRate = 44100;
            float stepDuration = 60.0f / static_cast<float>(std::max(1, sequencerBpm)) / 4.0f;
            size_t stepSamples = std::max<size_t>(1, static_cast<size_t>(stepDuration * sampleRate));
            std::vector<int16_t> sequence(stepSamples * sequencerStepCount, 0);

            for (const SequencerNote& note : sequencerNotes) {
                if (note.midiNote < 0 || note.startStep < 0 || note.startStep >= static_cast<int>(sequencerStepCount)) continue;

                SynthSoundParams noteParams = activeSynthParams;
                noteParams.baseFreq = MidiToFrequency(note.midiNote);
                noteParams.targetFreq = noteParams.baseFreq;
                noteParams.pitchSlideDuration = 0.0f;
                noteParams.pitchJumpEnabled = false;
                noteParams.vibratoRate = 0.0f;
                noteParams.vibratoDepth = 0.0f;
                noteParams.vibratoDelay = 0.0f;

                float noteDuration = stepDuration * static_cast<float>(std::max(1, note.lengthSteps));
                float minimumSustain = noteDuration - noteParams.attackTime - noteParams.decayTime - noteParams.releaseTime;
                noteParams.sustainTime = std::max(noteParams.sustainTime, std::max(0.0f, minimumSustain));

                std::vector<int16_t> notePcm = SoundSynth::GeneratePCM(noteParams, sampleRate);
                size_t destinationOffset = static_cast<size_t>(note.startStep) * stepSamples;
                size_t copyCount = std::min(notePcm.size(), sequence.size() - destinationOffset);
                for (size_t i = 0; i < copyCount; ++i) {
                    int mixed = static_cast<int>(sequence[destinationOffset + i]) + static_cast<int>(notePcm[i]);
                    sequence[destinationOffset + i] = static_cast<int16_t>(std::clamp(mixed, -32768, 32767));
                }
            }

            AudioServer::Get()->PlaySequencerPcm(sequence, sampleRate, activeSynthParams.masterVolume);
        };

        if (sequencerPlaying) {
            constexpr float stepsPerBeat = 4.0f;
            float stepDuration = 60.0f / static_cast<float>(std::max(1, sequencerBpm)) / stepsPerBeat;
            float loopDuration = stepDuration * 16.0f;
            sequencerStepTimer += ImGui::GetIO().DeltaTime;
            while (sequencerStepTimer >= loopDuration) {
                sequencerStepTimer -= loopDuration;
                PlaySequencerLoop();
            }
            sequencerCurrentStep = std::min(
                static_cast<int>(sequencerStepTimer / stepDuration),
                15);
        }

        // Cache / update downsampled waveform for real-time visualization
        if (synthWaveformDirty || cachedWaveformPlot.empty()) {
            auto floatBuf = SoundSynth::GenerateFloat(activeSynthParams, 44100);
            cachedWaveformPlot.resize(512);
            if (floatBuf.empty()) {
                std::fill(cachedWaveformPlot.begin(), cachedWaveformPlot.end(), 0.0f);
            } else {
                float step = (float)floatBuf.size() / 512.0f;
                for (size_t i = 0; i < 512; i++) {
                    size_t idx = (size_t)(i * step);
                    if (idx >= floatBuf.size()) idx = floatBuf.size() - 1;
                    cachedWaveformPlot[i] = floatBuf[idx];
                }
            }
            synthWaveformDirty = false;
        }

        auto DirtySliderFloat = [&](const char* label, float* v, float v_min, float v_max, const char* format = "%.3f") {
            if (ImGui::SliderFloat(label, v, v_min, v_max, format)) {
                synthWaveformDirty = true;
            }
        };

        auto DirtySliderInt = [&](const char* label, int* v, int v_min, int v_max) {
            if (ImGui::SliderInt(label, v, v_min, v_max)) {
                synthWaveformDirty = true;
            }
        };

        auto DirtyCheckbox = [&](const char* label, bool* v) {
            if (ImGui::Checkbox(label, v)) {
                synthWaveformDirty = true;
            }
        };

        // --- TOP TOOLBAR ---
        std::vector<std::string> presetNames = SoundSynth::GetPresetNames();
        presetNames.push_back("Custom / User");

        if (ImGui::BeginCombo("Sound Preset", presetNames[selectedSynthPresetIndex < (int)presetNames.size() ? selectedSynthPresetIndex : 0].c_str())) {
            for (int i = 0; i < (int)presetNames.size(); i++) {
                bool isSelected = (selectedSynthPresetIndex == i);
                if (ImGui::Selectable(presetNames[i].c_str(), isSelected)) {
                    selectedSynthPresetIndex = i;
                    if (i < (int)presetNames.size() - 1) {
                        activeSynthParams = SoundSynth::GetPresetByName(presetNames[i]);
                        std::snprintf(synthTargetFilepath, sizeof(synthTargetFilepath), "%s", activeSynthParams.targetFilepath.c_str());
                        synthStatusMessage = "Loaded preset: " + activeSynthParams.name;
                    } else {
                        activeSynthParams.name = "Custom Sound";
                        synthStatusMessage = "Custom preset mode";
                    }
                    synthWaveformDirty = true;
                }
                if (isSelected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        ImGui::Spacing();

        // Action Buttons Row
        ImGui::PushStyleColor(ImGuiCol_Button, WithAlpha(audioPalette.success, 0.55f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, WithAlpha(audioPalette.success, 0.75f));
        if (ImGui::Button(" > Play / Audition ", ImVec2(160, 32))) {
            if (AudioServer::Get()) {
                AudioServer::Get()->PlaySynthSound(activeSynthParams);
            }
            synthStatusMessage = "Auditioning: " + activeSynthParams.name;
        }
        ImGui::PopStyleColor(2);

        ImGui::SameLine();
        if (ImGui::Button("Save to File", ImVec2(120, 32))) {
            activeSynthParams.targetFilepath = synthTargetFilepath;
            auto pcm = SoundSynth::GeneratePCM(activeSynthParams);
            if (SoundSynth::WriteWavFile(activeSynthParams.targetFilepath, pcm)) {
                synthStatusMessage = "Saved sound to: " + activeSynthParams.targetFilepath;
            } else {
                synthStatusMessage = "Failed to write: " + activeSynthParams.targetFilepath;
            }
        }

        ImGui::SameLine();
        if (ImGui::Button("Regenerate All Sounds", ImVec2(180, 32))) {
            AudioServer::GenerateProceduralSounds(true);
            synthStatusMessage = "Regenerated all 11 procedural engine sounds in assets/audio/!";
        }

        ImGui::SameLine();
        if (ImGui::Button("Mutate", ImVec2(90, 32))) {
            SoundSynth::MutateParams(activeSynthParams, 0.25f);
            synthWaveformDirty = true;
            synthStatusMessage = "Mutated sound parameters";
        }

        ImGui::SameLine();
        if (ImGui::Button("Randomize", ImVec2(100, 32))) {
            activeSynthParams = SoundSynth::GenerateRandom(activeSynthParams.waveform);
            std::snprintf(synthTargetFilepath, sizeof(synthTargetFilepath), "%s", activeSynthParams.targetFilepath.c_str());
            synthWaveformDirty = true;
            synthStatusMessage = "Generated random procedural sound";
        }

        ImGui::Spacing();

        // --- WAVEFORM & TELEMETRY ---
        ImGui::PlotLines("##WaveformPlot", cachedWaveformPlot.data(), (int)cachedWaveformPlot.size(), 0, nullptr, -1.05f, 1.05f, ImVec2(-1, 90));

        float peak = 0.0f;
        for (float s : cachedWaveformPlot) peak = std::max(peak, std::abs(s));
        float peakDb = (peak > 0.00001f) ? 20.0f * std::log10(peak) : -96.0f;

        ImGui::Text("Duration: %.3f s (%d samples) | Peak: %.1f dBFS | File: %s",
            activeSynthParams.GetTotalDuration(),
            (int)(activeSynthParams.GetTotalDuration() * 44100.0f),
            peakDb,
            synthTargetFilepath);

        if (!synthStatusMessage.empty()) {
            ImGui::SameLine();
            const bool synthStatusFailed = synthStatusMessage.find("Failed") != std::string::npos;
            ImGui::TextColored(synthStatusFailed ? audioPalette.warning : audioPalette.success,
                               "  [%s]", synthStatusMessage.c_str());
        }

        ImGui::Separator();
        ImGui::Spacing();

        // --- TAB BAR ---
        if (ImGui::BeginTabBar("SynthTabs")) {

            // TAB 1: OSCILLATOR & NOISE
            if (ImGui::BeginTabItem("Oscillator & Noise")) {
                ImGui::Spacing();

                const char* waveItems[] = { "Sine", "Triangle", "Sawtooth", "Square", "White Noise", "Pink Noise", "Brown Noise", "FM (Chirp)" };
                int currentWave = (int)activeSynthParams.waveform;
                if (ImGui::Combo("Primary Waveform", &currentWave, waveItems, IM_ARRAYSIZE(waveItems))) {
                    activeSynthParams.waveform = (WaveformType)currentWave;
                    synthWaveformDirty = true;
                }

                DirtySliderFloat("Base Frequency (Hz)", &activeSynthParams.baseFreq, 20.0f, 8000.0f, "%.1f Hz");
                if (activeSynthParams.waveform == WaveformType::Square) {
                    DirtySliderFloat("Pulse Width (PWM)", &activeSynthParams.pulseWidth, 0.05f, 0.95f);
                }
                DirtySliderFloat("Oscillator Mix", &activeSynthParams.oscMix, 0.0f, 1.0f);

                ImGui::Separator();
                ImGui::TextColored(audioAccent, "Sub-Oscillator Layer");
                DirtyCheckbox("Enable Sub-Oscillator", &activeSynthParams.subOscEnabled);
                if (activeSynthParams.subOscEnabled) {
                    const char* subWaves[] = { "Sine", "Triangle", "Sawtooth", "Square" };
                    int currentSub = (int)activeSynthParams.subWaveform;
                    if (currentSub > 3) currentSub = 0;
                    if (ImGui::Combo("Sub Waveform", &currentSub, subWaves, IM_ARRAYSIZE(subWaves))) {
                        activeSynthParams.subWaveform = (WaveformType)currentSub;
                        synthWaveformDirty = true;
                    }
                    const char* octaves[] = { "-2 Octaves", "-1 Octave", "Same (0)", "+1 Octave" };
                    int octIdx = activeSynthParams.subOctave + 2;
                    if (octIdx < 0 || octIdx > 3) octIdx = 1;
                    if (ImGui::Combo("Sub Octave", &octIdx, octaves, IM_ARRAYSIZE(octaves))) {
                        activeSynthParams.subOctave = octIdx - 2;
                        synthWaveformDirty = true;
                    }
                    DirtySliderFloat("Sub Mix", &activeSynthParams.subMix, 0.0f, 1.0f);
                }

                ImGui::Separator();
                ImGui::TextColored(audioAccent, "Noise Layer");
                DirtyCheckbox("Enable Noise Layer", &activeSynthParams.noiseEnabled);
                if (activeSynthParams.noiseEnabled) {
                    const char* noiseTypes[] = { "White (Flat)", "Pink (1/f)", "Brown (1/f^2)" };
                    int currentNoise = (int)activeSynthParams.noiseType;
                    if (ImGui::Combo("Noise Type", &currentNoise, noiseTypes, IM_ARRAYSIZE(noiseTypes))) {
                        activeSynthParams.noiseType = (NoiseType)currentNoise;
                        synthWaveformDirty = true;
                    }
                    DirtySliderFloat("Noise Mix", &activeSynthParams.noiseMix, 0.0f, 1.0f);
                    DirtySliderFloat("Noise Decay Rate", &activeSynthParams.noiseDecay, 0.1f, 5.0f);
                }

                ImGui::Separator();
                ImGui::TextColored(audioAccent, "Frequency Modulation (FM)");
                DirtyCheckbox("Enable FM", &activeSynthParams.fmEnabled);
                if (activeSynthParams.fmEnabled) {
                    DirtySliderFloat("Modulator Frequency Ratio", &activeSynthParams.fmRatio, 0.1f, 10.0f, "%.2fx");
                    DirtySliderFloat("Modulation Index / Depth", &activeSynthParams.fmDepth, 0.0f, 10.0f);
                }

                ImGui::EndTabItem();
            }

            // TAB 2: PITCH & GLIDE
            if (ImGui::BeginTabItem("Pitch & Glide")) {
                ImGui::Spacing();

                DirtySliderFloat("Target / End Frequency", &activeSynthParams.targetFreq, 20.0f, 8000.0f, "%.1f Hz");
                DirtySliderFloat("Pitch Slide Duration (0 = Full)", &activeSynthParams.pitchSlideDuration, 0.0f, 2.0f, "%.3f s");

                const char* curves[] = { "Linear", "Exponential", "S-Curve" };
                int currentCurve = (int)activeSynthParams.pitchSlideCurve;
                if (ImGui::Combo("Slide Curve", &currentCurve, curves, IM_ARRAYSIZE(curves))) {
                    activeSynthParams.pitchSlideCurve = (PitchSlideType)currentCurve;
                    synthWaveformDirty = true;
                }

                ImGui::Separator();
                ImGui::TextColored(audioAccent, "Pitch Jump (2-Stage Attack)");
                DirtyCheckbox("Enable Pitch Jump", &activeSynthParams.pitchJumpEnabled);
                if (activeSynthParams.pitchJumpEnabled) {
                    DirtySliderFloat("Jump Trigger Time", &activeSynthParams.pitchJumpTime, 0.001f, 0.5f, "%.3f s");
                    DirtySliderFloat("Jump Amount (Hz)", &activeSynthParams.pitchJumpAmount, -2000.0f, 2000.0f, "%.1f Hz");
                }

                ImGui::Separator();
                ImGui::TextColored(audioAccent, "Vibrato (Pitch LFO)");
                DirtySliderFloat("Vibrato Rate (Speed)", &activeSynthParams.vibratoRate, 0.0f, 40.0f, "%.1f Hz");
                DirtySliderFloat("Vibrato Depth", &activeSynthParams.vibratoDepth, 0.0f, 100.0f, "%.1f Hz");
                DirtySliderFloat("Vibrato Delay", &activeSynthParams.vibratoDelay, 0.0f, 1.0f, "%.3f s");

                ImGui::EndTabItem();
            }

            // TAB 3: AMPLITUDE ENVELOPE (ADSR)
            if (ImGui::BeginTabItem("Envelope (ADSR)")) {
                ImGui::Spacing();

                DirtySliderFloat("Attack Time", &activeSynthParams.attackTime, 0.001f, 1.0f, "%.3f s");
                DirtySliderFloat("Decay Time", &activeSynthParams.decayTime, 0.001f, 2.0f, "%.3f s");
                DirtySliderFloat("Sustain Level", &activeSynthParams.sustainLevel, 0.0f, 1.0f);
                DirtySliderFloat("Sustain Time", &activeSynthParams.sustainTime, 0.0f, 3.0f, "%.3f s");
                DirtySliderFloat("Release Time", &activeSynthParams.releaseTime, 0.001f, 2.0f, "%.3f s");
                DirtySliderFloat("Transient Attack Punch Boost", &activeSynthParams.punch, 0.0f, 1.0f);

                ImGui::Separator();
                DirtySliderFloat("Master Volume Gain", &activeSynthParams.masterVolume, 0.0f, 2.0f);
                DirtyCheckbox("Enable Soft Limiter / Clipper", &activeSynthParams.limiterEnabled);

                ImGui::EndTabItem();
            }

            // TAB 4: EFFECTS RACK
            if (ImGui::BeginTabItem("Effects Rack")) {
                ImGui::Spacing();
                ImGui::TextColored(audioAccent, "DSP Signal Chain: [Oscillators] -> [Filter] -> [Distortion] -> [Bitcrusher] -> [Delay] -> [Reverb] -> [Limiter]");
                ImGui::Separator();

                // 1. BIQUAD FILTER
                if (ImGui::CollapsingHeader("Biquad Filter", ImGuiTreeNodeFlags_DefaultOpen)) {
                    DirtyCheckbox("Enable Filter", &activeSynthParams.filterEnabled);
                    if (activeSynthParams.filterEnabled) {
                        const char* filterTypes[] = { "None", "LowPass", "HighPass", "BandPass", "Notch" };
                        int currentFilter = (int)activeSynthParams.filterType;
                        if (ImGui::Combo("Filter Type", &currentFilter, filterTypes, IM_ARRAYSIZE(filterTypes))) {
                            activeSynthParams.filterType = (FilterType)currentFilter;
                            synthWaveformDirty = true;
                        }
                        DirtySliderFloat("Cutoff Frequency (Hz)", &activeSynthParams.filterCutoff, 20.0f, 18000.0f, "%.1f Hz");
                        DirtySliderFloat("Resonance (Q)", &activeSynthParams.filterResonance, 0.1f, 10.0f);
                        DirtySliderFloat("Cutoff Sweep (+/- Hz)", &activeSynthParams.filterCutoffSweep, -5000.0f, 5000.0f, "%.1f Hz");
                    }
                }

                // 2. DISTORTION / SATURATION
                if (ImGui::CollapsingHeader("Distortion & Saturation", ImGuiTreeNodeFlags_DefaultOpen)) {
                    DirtyCheckbox("Enable Distortion", &activeSynthParams.distortionEnabled);
                    if (activeSynthParams.distortionEnabled) {
                        const char* distTypes[] = { "Soft Tanh (Tape Saturation)", "Hard Clip (Fuzz)", "Foldback (Wavefolder)" };
                        int currentDist = (int)activeSynthParams.distortionType;
                        if (ImGui::Combo("Distortion Type", &currentDist, distTypes, IM_ARRAYSIZE(distTypes))) {
                            activeSynthParams.distortionType = (DistortionType)currentDist;
                            synthWaveformDirty = true;
                        }
                        DirtySliderFloat("Drive", &activeSynthParams.distortionDrive, 1.0f, 20.0f, "%.1fx");
                        DirtySliderFloat("Distortion Wet Mix", &activeSynthParams.distortionMix, 0.0f, 1.0f);
                    }
                }

                // 3. BITCRUSHER
                if (ImGui::CollapsingHeader("Bitcrusher (Lo-Fi)")) {
                    DirtyCheckbox("Enable Bitcrusher", &activeSynthParams.bitcrushEnabled);
                    if (activeSynthParams.bitcrushEnabled) {
                        DirtySliderInt("Bit Depth", &activeSynthParams.bitcrushBits, 2, 16);
                        DirtySliderInt("Downsample Factor", &activeSynthParams.bitcrushDownsample, 1, 32);
                        DirtySliderFloat("Bitcrusher Wet Mix", &activeSynthParams.bitcrushMix, 0.0f, 1.0f);
                    }
                }

                // 4. DELAY / ECHO
                if (ImGui::CollapsingHeader("Delay & Echo")) {
                    DirtyCheckbox("Enable Delay", &activeSynthParams.delayEnabled);
                    if (activeSynthParams.delayEnabled) {
                        DirtySliderFloat("Delay Time (ms)", &activeSynthParams.delayTimeMs, 10.0f, 1000.0f, "%.1f ms");
                        DirtySliderFloat("Feedback", &activeSynthParams.delayFeedback, 0.0f, 0.95f);
                        DirtySliderFloat("High Frequency Damping", &activeSynthParams.delayDamping, 0.0f, 0.95f);
                        DirtySliderFloat("Delay Wet Mix", &activeSynthParams.delayMix, 0.0f, 1.0f);
                    }
                }

                // 5. REVERB / SPACE
                if (ImGui::CollapsingHeader("Reverb & Space")) {
                    DirtyCheckbox("Enable Reverb", &activeSynthParams.reverbEnabled);
                    if (activeSynthParams.reverbEnabled) {
                        DirtySliderFloat("Room Size", &activeSynthParams.reverbRoomSize, 0.0f, 1.0f);
                        DirtySliderFloat("Damping", &activeSynthParams.reverbDamping, 0.0f, 1.0f);
                        DirtySliderFloat("Reverb Wet Mix", &activeSynthParams.reverbMix, 0.0f, 1.0f);
                    }
                }

                // 6. FUTURE DSP EXPANSION ARCHITECTURE
                if (ImGui::CollapsingHeader("+ Add Effect (DSP Chain Extensibility)")) {
                    ImGui::TextWrapped("The synth uses the modular ISynthEffect interface. Any custom effect implementing Process(std::vector<float>& buffer, uint32_t sampleRate) can be linked into the engine pipeline.");
                    ImGui::TextDisabled("Future effect targets: Phaser, Pitch Shifter, Multi-band EQ, Stereo Chorus, Compressor.");
                }

                ImGui::EndTabItem();
            }

            // TAB 5: PRESET FILE I/O
            if (ImGui::BeginTabItem("Preset File Manager")) {
                ImGui::Spacing();

                char nameBuf[128];
                std::snprintf(nameBuf, sizeof(nameBuf), "%s", activeSynthParams.name.c_str());
                if (ImGui::InputText("Preset Name", nameBuf, sizeof(nameBuf))) {
                    activeSynthParams.name = nameBuf;
                }

                ImGui::InputText("Export Filepath", synthTargetFilepath, sizeof(synthTargetFilepath));
                activeSynthParams.targetFilepath = synthTargetFilepath;

                ImGui::Spacing();
                static char jsonFilepath[256] = "tags/audio/my_preset.json";
                ImGui::InputText("Preset JSON Path", jsonFilepath, sizeof(jsonFilepath));

                if (ImGui::Button("Save JSON Preset")) {
                    if (SoundSynth::SavePresetFile(jsonFilepath, activeSynthParams)) {
                        synthStatusMessage = "Preset saved to " + std::string(jsonFilepath);
                    } else {
                        synthStatusMessage = "Failed to save JSON preset";
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("Load JSON Preset")) {
                    if (SoundSynth::LoadPresetFile(jsonFilepath, activeSynthParams)) {
                        std::snprintf(synthTargetFilepath, sizeof(synthTargetFilepath), "%s", activeSynthParams.targetFilepath.c_str());
                        synthWaveformDirty = true;
                        synthStatusMessage = "Preset loaded from " + std::string(jsonFilepath);
                    } else {
                        synthStatusMessage = "Failed to load JSON preset";
                    }
                }

                ImGui::Separator();
                ImGui::Text("JSON Output Preview:");
                std::string jsonStr = SoundSynth::ToJson(activeSynthParams);
                ImGui::InputTextMultiline("##JsonPreview", const_cast<char*>(jsonStr.c_str()), jsonStr.size() + 1, ImVec2(-1, 200), ImGuiInputTextFlags_ReadOnly);

                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }
        ImGui::EndChild();

        ImGui::Separator();
        ImGui::Spacing();
        ImGui::TextColored(audioAccent, "NOTE SEQUENCER");
        ImGui::SameLine();
        ImGui::TextDisabled("16-step MIDI piano roll");

        if (ImGui::Button(sequencerPlaying ? "Stop Sequence" : "Play Sequence", ImVec2(132.0f, 26.0f))) {
            if (sequencerPlaying) {
                sequencerPlaying = false;
                if (AudioServer::Get()) AudioServer::Get()->StopSequencer();
            } else {
                sequencerPlaying = true;
                sequencerCurrentStep = 0;
                sequencerStepTimer = 0.0f;
                PlaySequencerLoop();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear Notes", ImVec2(96.0f, 26.0f))) {
            sequencerNotes.clear();
            sequencerPlaying = false;
            if (AudioServer::Get()) AudioServer::Get()->StopSequencer();
            sequencerCurrentStep = 0;
            sequencerStepTimer = 0.0f;
        }
        ImGui::SameLine();
        auto TransposeSequencer = [&](int semitones) {
            bool canTranspose = true;
            for (SequencerNote& note : sequencerNotes) {
                if (note.midiNote >= 0 && (note.midiNote + semitones < 0 || note.midiNote + semitones > 127)) {
                    canTranspose = false;
                    break;
                }
            }
            if (!canTranspose) return;

            for (SequencerNote& note : sequencerNotes) {
                if (note.midiNote >= 0) note.midiNote += semitones;
            }
            sequencerTransposeOctaves += semitones / 12;
            sequencerViewOctave = std::clamp(sequencerViewOctave + semitones / 12, -5, 3);
        };
        if (ImGui::Button("Octave -", ImVec2(82.0f, 26.0f))) {
            TransposeSequencer(-12);
        }
        ImGui::SameLine();
        if (ImGui::Button("Octave +", ImVec2(82.0f, 26.0f))) {
            TransposeSequencer(12);
        }
        ImGui::SameLine();
        ImGui::TextDisabled("View: C%d-B%d", 4 + sequencerViewOctave, 5 + sequencerViewOctave);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160.0f);
        ImGui::SliderInt("BPM", &sequencerBpm, 40, 240);
        ImGui::SameLine();
        ImGui::TextDisabled("Left-click: place/remove  Right-click: clear  Wheel: change octave view");

        ImGui::BeginChild("MidiPianoRoll", ImVec2(0.0f, 178.0f), true,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        const int pianoLowestMidi = 60 + sequencerViewOctave * 12;
        const int pianoHighestMidi = pianoLowestMidi + 23;
        const int pianoRowCount = pianoHighestMidi - pianoLowestMidi + 1;
        constexpr float pianoRowHeight = 7.0f;
        constexpr float pianoLabelWidth = 44.0f;

        ImVec2 pianoMin = ImGui::GetCursorScreenPos();
        float pianoWidth = ImGui::GetContentRegionAvail().x;
        float gridWidth = std::max(1.0f, pianoWidth - pianoLabelWidth);
        float pianoHeight = pianoRowHeight * static_cast<float>(pianoRowCount);
        ImVec2 gridMin(pianoMin.x + pianoLabelWidth, pianoMin.y);
        ImVec2 gridMax(pianoMin.x + pianoWidth, pianoMin.y + pianoHeight);
        ImDrawList* pianoDrawList = ImGui::GetWindowDrawList();

        pianoDrawList->AddRectFilled(pianoMin, gridMax, ToImU32(audioPalette.background), 0.0f);

        auto IsBlackKey = [](int midiNote) {
            int pitchClass = midiNote % 12;
            return pitchClass == 1 || pitchClass == 3 || pitchClass == 6 ||
                   pitchClass == 8 || pitchClass == 10;
        };


        for (int row = 0; row < pianoRowCount; ++row) {
            int midiNote = pianoHighestMidi - row;
            float y0 = pianoMin.y + row * pianoRowHeight;
            float y1 = y0 + pianoRowHeight;
            bool blackKey = IsBlackKey(midiNote);

            pianoDrawList->AddRectFilled(
                ImVec2(pianoMin.x, y0),
                ImVec2(gridMin.x, y1),
                ToImU32(blackKey ? audioPalette.background : audioPalette.raisedSurface));
            pianoDrawList->AddLine(
                ImVec2(pianoMin.x, y1),
                ImVec2(gridMax.x, y1),
                ToImU32(audioPalette.border, 0.45f));

            if (midiNote % 12 == 0) {
                int octave = midiNote / 12 - 1;
                char label[8];
                std::snprintf(label, sizeof(label), "C%d", octave);
                pianoDrawList->AddText(
                    ImVec2(pianoMin.x + 7.0f, y0 - 1.0f),
                    ToImU32(audioPalette.primaryText),
                    label);
            }
        }

        constexpr int sequencerStepCount = 16;
        float stepWidth = gridWidth / static_cast<float>(sequencerStepCount);
        for (int step = 0; step < sequencerStepCount; ++step) {
            float x0 = gridMin.x + step * stepWidth;
            if (sequencerPlaying && step == sequencerCurrentStep) {
                pianoDrawList->AddRectFilled(
                    ImVec2(x0, gridMin.y),
                    ImVec2(x0 + stepWidth, gridMax.y),
                    ToImU32(audioPalette.selected, 0.16f));
            }
            pianoDrawList->AddLine(
                ImVec2(x0, gridMin.y),
                ImVec2(x0, gridMax.y),
                ToImU32(audioPalette.border, step % 4 == 0 ? 0.85f : 0.38f));
        }

        for (size_t noteIndex = 0; noteIndex < sequencerNotes.size(); ++noteIndex) {
            const SequencerNote& note = sequencerNotes[noteIndex];
            if (note.startStep < 0 || note.startStep >= sequencerStepCount ||
                note.midiNote < pianoLowestMidi || note.midiNote > pianoHighestMidi) {
                continue;
            }

            int endStep = std::clamp(note.startStep + std::max(1, note.lengthSteps), note.startStep + 1, sequencerStepCount);
            int row = pianoHighestMidi - note.midiNote;
            float x0 = gridMin.x + note.startStep * stepWidth + 2.0f;
            float x1 = gridMin.x + endStep * stepWidth - 2.0f;
            float y0 = pianoMin.y + row * pianoRowHeight + 1.0f;
            float y1 = y0 + pianoRowHeight - 2.0f;
            bool active = sequencerPlaying &&
                          sequencerCurrentStep >= note.startStep &&
                          sequencerCurrentStep < endStep;

            pianoDrawList->AddRectFilled(
                ImVec2(x0, y0),
                ImVec2(x1, y1),
                ToImU32(active ? audioPalette.selected : audioPalette.primaryText),
                0.0f);
            pianoDrawList->AddLine(
                ImVec2(x1 - 3.0f, y0 + 1.0f),
                ImVec2(x1 - 3.0f, y1 - 1.0f),
                ToImU32(audioPalette.background, 0.90f),
                2.0f);
        }
        pianoDrawList->AddLine(gridMax, ImVec2(gridMin.x, gridMax.y), ToImU32(audioPalette.border));

        ImGui::InvisibleButton("##MidiPianoRollCanvas", ImVec2(pianoWidth, pianoHeight));
        if (ImGui::IsItemHovered()) {
            ImVec2 mousePos = ImGui::GetIO().MousePos;
            float wheelDelta = ImGui::GetIO().MouseWheel;
            if (std::abs(wheelDelta) > 0.0f) {
                sequencerViewOctave = std::clamp(
                    sequencerViewOctave + (wheelDelta > 0.0f ? 1 : -1),
                    -5,
                    3);
            }
            int hoveredRow = (mousePos.y >= gridMin.y && mousePos.y < gridMax.y)
                ? std::clamp(static_cast<int>((mousePos.y - gridMin.y) / pianoRowHeight), 0, pianoRowCount - 1)
                : -1;
            int hoveredMidi = hoveredRow >= 0 ? pianoHighestMidi - hoveredRow : -1;
            int hoveredStep = (mousePos.x >= gridMin.x && mousePos.x < gridMax.x)
                ? std::clamp(static_cast<int>((mousePos.x - gridMin.x) / stepWidth), 0, sequencerStepCount - 1)
                : -1;

            int edgeNoteIndex = -1;
            if (hoveredMidi >= 0 && hoveredStep >= 0) {
                for (size_t i = 0; i < sequencerNotes.size(); ++i) {
                    const SequencerNote& note = sequencerNotes[i];
                    int endStep = std::clamp(note.startStep + std::max(1, note.lengthSteps), note.startStep + 1, sequencerStepCount);
                    float noteEndX = gridMin.x + endStep * stepWidth;
                    if (note.midiNote == hoveredMidi &&
                        mousePos.x >= noteEndX - 7.0f &&
                        mousePos.x <= noteEndX + 2.0f &&
                        hoveredStep >= note.startStep &&
                        hoveredStep < endStep) {
                        edgeNoteIndex = static_cast<int>(i);
                        break;
                    }
                }
            }

            if (edgeNoteIndex >= 0) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            }

            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                if (edgeNoteIndex >= 0) {
                    sequencerResizingNote = edgeNoteIndex;
                } else if (hoveredMidi >= 0 && hoveredStep >= 0) {
                    int existingNote = -1;
                    for (size_t i = 0; i < sequencerNotes.size(); ++i) {
                        const SequencerNote& note = sequencerNotes[i];
                        if (note.midiNote == hoveredMidi &&
                            hoveredStep >= note.startStep &&
                            hoveredStep < note.startStep + std::max(1, note.lengthSteps)) {
                            existingNote = static_cast<int>(i);
                            break;
                        }
                    }

                    if (existingNote >= 0) {
                        sequencerNotes.erase(sequencerNotes.begin() + existingNote);
                    } else {
                        sequencerNotes.push_back({ hoveredMidi, hoveredStep, 1 });
                    }
                }
            }

            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hoveredMidi >= 0 && hoveredStep >= 0) {
                for (auto it = sequencerNotes.begin(); it != sequencerNotes.end(); ++it) {
                    if (it->midiNote == hoveredMidi &&
                        hoveredStep >= it->startStep &&
                        hoveredStep < it->startStep + std::max(1, it->lengthSteps)) {
                        sequencerNotes.erase(it);
                        break;
                    }
                }
            }
        }

        if (sequencerResizingNote >= 0) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
                sequencerResizingNote < static_cast<int>(sequencerNotes.size())) {
                const SequencerNote& note = sequencerNotes[sequencerResizingNote];
                float mouseX = ImGui::GetIO().MousePos.x;
                int endStep = std::clamp(
                    static_cast<int>(std::ceil((mouseX - gridMin.x) / stepWidth)),
                    note.startStep + 1,
                    sequencerStepCount);
                sequencerNotes[sequencerResizingNote].lengthSteps = endStep - note.startStep;
            } else {
                sequencerResizingNote = -1;
            }
        }

        ImGui::EndChild();

        ImGui::End();

    }
}

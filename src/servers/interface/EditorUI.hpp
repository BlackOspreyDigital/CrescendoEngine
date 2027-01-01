#pragma once

#include <vulkan/vulkan.h>
#include <SDL2/SDL.h>
#include <imgui.h>
#include "deps/imgui/ImGuizmo.h"
#include <glm/glm.hpp>
#include "core/EngineState.hpp"
#include "core/ProjectSession.hpp"
#include "scene/Heightfield.hpp"
#include "servers/camera/Camera.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <filesystem>
#include <optional>
#include <memory>
#include <vulkan/vulkan_core.h>
#include "deps/json/json.hpp"
#include "servers/audio/SoundSynth.hpp"
#include "servers/interface/EditorTheme.hpp"
#include "servers/interface/EditorCommandHistory.hpp"
#include "servers/rendering/NativePresentation.hpp"
#include <crescendo/GroveVegetation.hpp>
#include <crescendo/PlanetCamera.hpp>

namespace Crescendo {
    
    class RenderingServer;
    struct ProjectFrame;
    class Scene;
    class CBaseEntity;
    class RoadSplineComponent;
    class TerrainComponent;
    struct RoadSplineSettings;
    class SceneManager;
    class Camera;
    class FluxWorkspace;
    class GroveTreeEditor;

    void UpdateEditorCamera(Crescendo::Camera& editorCam, float deltaTime);

    // --- DEV CONSOLE ---
    struct ConsoleMessage {
        std::string text;
        ImVec4 color;
    };
   
    extern std::vector<ConsoleMessage> consoleLog;
    extern std::unordered_map<std::string, float*> floatConVars;

    extern std::vector<ConsoleMessage> consoleLog;
    void AddLog(const std::string& message, ImVec4 color = EditorThemeSystem::GetPalette().warning);

    struct Console {
        ImGuiTextBuffer     Buf;
        ImGuiTextFilter     Filter; 

        ImVector<int>       LineOffsets;
        bool                AutoScroll = true;
        bool                ScrollToBottom = false;

        void Clear() { Buf.clear(); LineOffsets.clear(); LineOffsets.push_back(0); }
        void AddLog(const char* fmt, ...);
        void Draw(const char* title, bool* p_open = nullptr);
    };

    

    class EditorUI final : public NativePresentation {
    public:
        explicit EditorUI(bool standaloneGame = false);
        ~EditorUI() override;

        void Initialize(RenderingServer* renderer, SDL_Window* window, VkInstance instance, VkPhysicalDevice physicalDevice, VkDevice device, VkQueue graphicsQueue, uint32_t queueFamilyIndex, VkRenderPass renderPass, uint32_t imageCount) override;
        void Shutdown(VkDevice device) override;

        void Prepare(Scene* scene, Camera& camera, VkDescriptorSet viewportDescriptor,
                     EngineState& engineState, const ProjectFrame& projectFrame) override;
        void Render(VkCommandBuffer cmd) override;
        void GatherBillboards(BillboardSink& sink) override;
        VkDescriptorSet RegisterTexture(VkSampler sampler, VkImageView view) override;
        void UnregisterTexture(VkDescriptorSet descriptor) override;

        void HandleInput(SDL_Event& event);

        // Accessors
        glm::vec2 GetViewportSize() const override { return lastViewportSize; }
        Console& Getconsole() { return gameConsole; }
        int GetOutlinedEntityIndex() const override {
            return showSelectionOutline && !selectedRoad && !selectedTerrain ? selectedObjectIndex : -1;
        }

        void SetTagEditorMode(bool mode) override { isTagEditor = mode; }
        void PrepareProjectChange() override;
        void ReleaseProjectResources() override;
        void SetProjectRoot(const std::string& root) override;
        void DrawLemurLayout();
        void DrawAudioSynthesizerWindow();
        void OpenFluxWorkspaceAsset(const std::string& assetPath);
        bool SetFluxWorkspacePreviewEnabled(bool enabled);

    private:
        void DrawPlayToolbar(EngineState& engineState);
        void DrawMaterialLibrary(CBaseEntity& material);
        char materialPresetName[65]{};
        std::vector<std::string> materialPresets;
        struct MaterialPresetPreview {
            std::unique_ptr<CBaseEntity> material;
            std::string error;
        };
        std::unordered_map<std::string, MaterialPresetPreview> materialPresetPreviews;
        int selectedMaterialPreset = -1;
        std::string materialLibraryStatus;
        void DrawMaterialTextures(CBaseEntity& material);
        void DrawMaterialSphere(const CBaseEntity& material);
        void DrawChildMaterials(const CBaseEntity& entity);
        float materialYaw = 0.45f;
        float materialPitch = 0.18f;
        PlanetOrbitController planetOrbitController;
        char materialTexturePath[4096]{};
        const char* materialTextureError = nullptr;
        int materialTextureChannel = 0;
        int materialTextureMip = 0;
        enum class RoadTool { Select, Place, Insert };
        void SelectRoad(RoadSplineComponent* road);
        void ResetEditHistory();
        RoadSplineComponent* FindHistoryRoad(const CBaseEntity* target) const;
        void ApplyEditHistory(EditorCommandHistory::Direction direction);
        void CommitRoad(RoadSplineComponent& road, RoadSplineSettings next, int nextPoint);
        void RecordRoadChange(RoadSplineComponent& road, RoadSplineSettings before, int nextPoint);
        void DeleteRoadPoint(RoadSplineComponent& road);
        void DrawRoadViewport(RoadSplineComponent& road, const Scene& scene, const Camera& camera,
                              ImVec2 pos, ImVec2 size);
        void DrawRoadInspector(RoadSplineComponent& road, const Scene& scene, Camera& camera);
        void DrawRoadGrade(RoadSplineComponent& road, const Scene& scene);

        struct ViewportProjection {
            ViewportProjection(const Camera& camera, ImVec2 pos, ImVec2 size);
            glm::dvec3 ray(ImVec2 mouse) const;
            std::optional<glm::dvec3> onPlane(const glm::dvec3& dir, double z) const;
            struct Projected { ImVec2 pixel; float depth; };
            std::optional<Projected> project(const glm::dvec3& world) const;
            const Camera& camera;
            ImVec2 pos, size;
            glm::mat4 viewProj;
        };

        void SelectTerrain(TerrainComponent* terrain);
        void CancelTerrainStroke();
        void FinishTerrainStroke();
        // A placement command can rebind this handle to the recreated tile on redo.
        using TerrainTarget = std::shared_ptr<TerrainComponent*>;
        struct TerrainChange {
            TerrainTarget target;
            Heightfield before, after;
        };
        TerrainTarget TerrainHistoryTarget(TerrainComponent& terrain);
        const char* ApplyTerrainChanges(const std::vector<TerrainChange>& changes, EditorCommandHistory::Direction direction);
        void RecordTerrainChanges(std::vector<TerrainChange> changes);
        void RecordTerrainChange(TerrainComponent& terrain, Heightfield before);
        void DeleteTerrainTile(Scene& scene, TerrainComponent& terrain, bool forgetHistory);
        void ExtendTerrainTile(Scene& scene, TerrainComponent& source, glm::ivec2 direction);
        void DrawTerrainExtension(Scene& scene, TerrainComponent& terrain, const ViewportProjection& view);
        void DrawTerrainViewport(Scene& scene, TerrainComponent& terrain, const Camera& camera, ImVec2 pos, ImVec2 size);
        void DrawGroveSurfaceEligibilityOverlay(Scene& scene, const Camera& camera, ImVec2 pos, ImVec2 size);
        void DrawTerrainInspector(TerrainComponent& terrain, Camera& camera);
        void DrawFlatGroundConversion(CBaseEntity& entity, Scene& scene);
        void AddLandscapeTerrain(Scene& scene, const Camera& camera);
        void DrawGroveVegetationWindow(Scene& scene, Camera& camera);
        bool RaycastGroveTerrain(Scene& scene, const Camera& camera, glm::dvec3& hit) const;
        void RecordGrovePlacementAdded(const Grove::Placement& placement);
        void RecordGrovePlacementRemoved(const Grove::Placement& placement);
        void RecordGrovePlacementUpdated(const Grove::Placement& before, const Grove::Placement& after);
        void ResetGroveRecipeDraft(const Scene& scene);

        ImGuiTextFilter hierarchyFilter;
        EditorCommandHistory editHistory;
        Scene* historyScene = nullptr;
        RoadSplineComponent* selectedRoad = nullptr;
        RoadTool roadTool = RoadTool::Select;
        int selectedRoadPoint = -1;
        bool roadDragging = false;
        glm::dvec3 roadDragOffset{}, roadDragPoint{};
        const char* roadError = nullptr;
        CBaseEntity* gradeTarget = nullptr;
        float gradeFalloff = 4.0f;
        const char* gradeError = nullptr;
        TerrainComponent* selectedTerrain = nullptr;
        enum class TerrainTool { Sculpt, Paint, TreePaint, Extend };
        TerrainTool terrainTool = TerrainTool::Sculpt;
        TerrainBrush terrainBrush = TerrainBrush::Raise;
        TerrainPaint terrainPaint = TerrainPaint::Grass;
        float terrainRadius = 6.0f;
        float terrainStrength = 0.35f;
        std::optional<double> terrainFlattenHeight;
        bool terrainSampling = false;
        struct TerrainStroke {
            struct Tile {
                TerrainComponent* terrain;
                std::optional<Heightfield> draft;
                bool previewed = false;
            };
            std::vector<Tile> tiles;
            std::optional<glm::dvec2> lastDab;
            double nextDabAt = 0.0;
        };
        std::unordered_map<CBaseEntity*, TerrainTarget> terrainHistoryTargets;
        std::optional<TerrainStroke> terrainStroke;
        const char* terrainError = nullptr;
        char treeAssetPath[512]{};

        RenderingServer* rendererRef = nullptr;
        std::unique_ptr<SceneManager> sceneManager;
        
        // Descriptor Pool for ImGui
        VkDescriptorPool imguiPool = VK_NULL_HANDLE;

        struct EditorIcons {
            VkDescriptorSet folderIcon = VK_NULL_HANDLE;
            VkDescriptorSet projectFolderIcon = VK_NULL_HANDLE;
            VkDescriptorSet scriptIcon = VK_NULL_HANDLE;
            VkDescriptorSet shaderIcon = VK_NULL_HANDLE;
            VkDescriptorSet audioIcon = VK_NULL_HANDLE;
            VkDescriptorSet spatialAudioIcon = VK_NULL_HANDLE;
            VkDescriptorSet fileIcon = VK_NULL_HANDLE;
            VkDescriptorSet modelIcon = VK_NULL_HANDLE;
        };

        EditorIcons icons;

        // Toggables
        bool showSettingsWindow = false;
        bool showProjectSettingsWindow = false;
        const char* textureFilteringError = nullptr;
        bool shadowSettingsError = false;
        bool retroSettingsError = false;
        int pendingRetroHeight = 0;
        const bool runtimeOnly;
        bool showAboutWindow = false;
        bool showConsole = false;
        bool showSelection = true;
        bool showSelectionOutline = true;
        bool showAudioSynthWindow = false;
        bool showFluxWorkspace = false;
        bool showGroveVegetationWindow = false;
        bool showGroveTreeEditorWindow = false;
        std::unique_ptr<GroveTreeEditor> groveTreeEditor;

        // Grove Vegetation authoring state
        char groveSpeciesPath[513]{};
        char grovePlacementId[Grove::MaxPlacementIdLength + 1]{};
        int grovePlacementSpecies = 0;
        int grovePlacementVariant = 0;
        float grovePlacementYaw = 0.0f;
        float grovePlacementScale = 1.0f;
        float grovePlacementWindPhase = 0.0f;
        std::string groveSelectedManualId;
        glm::dvec3 groveManualEditPosition{0.0};
        float groveManualEditYaw = 0.0f;
        float groveManualEditScale = 1.0f;
        float groveManualEditWindPhase = 0.0f;
        std::string groveStatus;
        bool groveStatusError = false;
        int groveSelectedRecipe = -1;
        bool showGroveSurfaceOverlay = false;
        bool showPlanetDiagnosticsOverlay = false;
        Grove::ScatterRecipe groveRecipeDraft;
        char groveRecipeId[65]{};
        std::unique_ptr<FluxWorkspace> fluxWorkspace;
        bool showWorkspaceProjectConfirm = false;
        ProjectRequest pendingWorkspaceProjectRequest;

        // Audio Synthesizer Tool State
        SynthSoundParams activeSynthParams;
        std::vector<float> cachedWaveformPlot;
        bool synthWaveformDirty = true;
        int selectedSynthPresetIndex = 0;
        std::string synthStatusMessage = "";
        char synthTargetFilepath[256] = "assets/audio/custom.wav";

        // MIDI-style note sequencer state
        struct SequencerNote {
            int midiNote = 60;
            int startStep = 0;
            int lengthSteps = 1;
        };

        std::vector<SequencerNote> sequencerNotes;
        int sequencerTransposeOctaves = 0;
        int sequencerViewOctave = 0;
        int sequencerBpm = 120;
        int sequencerCurrentStep = 0;
        float sequencerStepTimer = 0.0f;
        bool sequencerPlaying = false;
        int sequencerResizingNote = -1;

        // Asset Browser State
        std::string assetRoot;
        std::string currentAssetDirectory;

        // Editor State
        Console gameConsole;
        std::string iniPath;
        glm::vec2 lastViewportSize = {1280.0f, 720.0f};

        // Gizmo State
        ImGuizmo::OPERATION mCurrentGizmoOperation = ImGuizmo::TRANSLATE;
        ImGuizmo::MODE mCurrentGizmoMode = ImGuizmo::WORLD;
        
        // Selection & Cursor
        int selectedObjectIndex = -1; 
        glm::vec3 cursor3DPosition = glm::vec3(0.0f);

        bool isTagEditor = false;
        std::string projectRoot = "";
        std::string activeTagPath = "";
        nlohmann::json activeTagData;
    };
}
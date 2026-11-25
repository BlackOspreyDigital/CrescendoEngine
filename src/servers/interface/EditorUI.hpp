#pragma once

#include <vulkan/vulkan.h>
#include <SDL2/SDL.h>
#include <imgui.h>
#include "deps/imgui/ImGuizmo.h"
#include <glm/glm.hpp>
#include "core/EngineState.hpp"
#include "servers/camera/Camera.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <filesystem>
#include <vulkan/vulkan_core.h>
#include "deps/json/json.hpp"
#include "servers/audio/SoundSynth.hpp"
#include "servers/interface/EditorTheme.hpp"

namespace Crescendo {
    
    class RenderingServer;
    class Scene;
    class SceneManager;
    class Camera;

    void UpdateEditorCamera(Crescendo::Camera& editorCam, float deltaTime);

    // --- DEV CONSOLE ---
    struct ConsoleMessage {
        std::string text;
        ImVec4 color;
    };
   
    extern std::vector<ConsoleMessage> consoleLog;
    extern std::unordered_map<std::string, float*> floatConVars;

    extern std::vector<ConsoleMessage> consoleLog;
    void AddLog(const std::string& message, ImVec4 color = ImVec4(1.0f, 0.3f, 0.3f, 1.0f));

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

    

    class EditorUI {
    public:
        EditorUI();
        ~EditorUI();
        

        void Initialize(RenderingServer* renderer, SDL_Window* window, VkInstance instance, VkPhysicalDevice physicalDevice, VkDevice device, VkQueue graphicsQueue, uint32_t queueFamilyIndex, VkRenderPass renderPass, uint32_t imageCount);
        void Shutdown(VkDevice device);

        void Prepare(Scene* scene, SceneManager* sceneManager, Camera& camera, VkDescriptorSet viewportDescriptor, EngineState& engineState);
        void Render(VkCommandBuffer cmd);
        
        void HandleInput(SDL_Event& event);

        // Accessors
        glm::vec2 GetViewportSize() const { return lastViewportSize; }
        Console& Getconsole() { return gameConsole; }

        int GetSelectedObjectIndex() const { return selectedObjectIndex; }
        bool GetShowSelectionOutline() const { return showSelectionOutline; }

        // Managers
        SceneManager* sceneManager = nullptr;

        // --- ADD THESE TO PUBLIC ---
        void SetTagEditorMode(bool mode) { isTagEditor = mode; }
        void SetProjectRoot(const std::string& root) { projectRoot = root; }
        void DrawLemurLayout();
        void DrawAudioSynthesizerWindow();

    private:
        RenderingServer* rendererRef;
        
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
        bool showAboutWindow = false;
        bool showConsole = true;
        bool showSelection = true;
        bool showSelectionOutline = true;
        bool showPauseMenu = false;
        bool showAudioSynthWindow = false;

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
        std::filesystem::path currentAssetDirectory = "assets";

        // Editor State
        Console gameConsole;
        glm::vec2 lastViewportSize = {1280.0f, 720.0f};

        // Gizmo State
        ImGuizmo::OPERATION mCurrentGizmoOperation = ImGuizmo::TRANSLATE;
        ImGuizmo::MODE mCurrentGizmoMode = ImGuizmo::WORLD;
        
        // Selection & Cursor
        int selectedObjectIndex = -1; 
        glm::vec3 cursor3DPosition = glm::vec3(0.0f);

        // Editor appearance
        EditorTheme activeTheme = EditorTheme::Phosphor;
        bool themeNeedsApply = false;

        bool isTagEditor = false;
        std::string projectRoot = "";
        std::string activeTagPath = "";
        nlohmann::json activeTagData;
    };
}
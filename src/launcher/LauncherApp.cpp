#include "LauncherApp.hpp"
#include "LauncherTheme.hpp"
#include "ProjectGenerator.hpp"
#include "ProjectTemplates.hpp"

#include <crescendo/VirtualFileSystem.hpp>
#include "include/portable-file-dialogs.h"
#include "servers/display/CrescendoWindowIcon.hpp"

#include <SDL2/SDL.h>
#include <imgui.h>
#include <backends/imgui_impl_sdl2.h>
#include <backends/imgui_impl_sdlrenderer2.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>

namespace SpectraLauncher {
namespace {
namespace fs = std::filesystem;

std::string FormatLastOpened(int64_t unixTime) {
    if (unixTime <= 0) return "Never";
    std::time_t seconds = static_cast<std::time_t>(unixTime);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    char buffer[32] = {};
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M", &local);
    return buffer;
}

const char* StatusLabel(const ProjectInspection& inspection) {
    if (inspection.status.empty()) return inspection.valid ? "Ready" : "Unavailable";
    return inspection.status.c_str();
}

ImVec4 StatusColor(const ProjectInspection& inspection) {
    const auto& p = Palette();
    if (!inspection.valid) return p.error;
    if (!inspection.hasStartupScene) return p.warning;
    return p.success;
}

void DrawBrandMark(ImDrawList* drawList, ImVec2 center, float radius) {
    const auto& p = Palette();
    const ImU32 accent = ImGui::ColorConvertFloat4ToU32(p.accent);
    const ImU32 accentDim = ImGui::ColorConvertFloat4ToU32(ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.30f));
    drawList->AddCircleFilled(center, radius, accentDim, 32);
    drawList->AddCircle(center, radius, accent, 32, 2.0f);
    drawList->AddCircleFilled(center, radius * 0.27f, accent, 24);
    for (int i = 0; i < 3; ++i) {
        const float angle = -0.95f + i * 0.95f;
        const ImVec2 a(center.x + std::cos(angle) * radius * 0.55f,
                       center.y + std::sin(angle) * radius * 0.55f);
        const ImVec2 b(center.x + radius * 0.92f,
                       center.y + (i - 1) * radius * 0.34f);
        drawList->AddLine(a, b, accent, 2.0f);
    }
}
} // namespace

LauncherApp::~LauncherApp() {
    ShutdownWindow();
}

bool LauncherApp::InitializeWindow() {
#ifdef __linux__
    Crescendo::SetCrescendoDesktopId("io.github.blackospreydigital.SpectraLauncher");
#endif
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        std::fprintf(stderr, "SpectraLauncher SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    window_ = SDL_CreateWindow("SpectraLauncher - Crescendo",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        1280, 760,
        SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_SHOWN);
    if (!window_) {
        std::fprintf(stderr, "SpectraLauncher SDL_CreateWindow failed: %s\n", SDL_GetError());
        return false;
    }
    Crescendo::SetCrescendoWindowIcon(window_);

    renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) {
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!renderer_) {
        std::fprintf(stderr, "SpectraLauncher SDL_CreateRenderer failed: %s\n", SDL_GetError());
        return false;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    imguiIniPath_ = VirtualFileSystem::PrepareUserFile("spectra/launcher_imgui.ini").string();
    io.IniFilename = imguiIniPath_.empty() ? nullptr : imguiIniPath_.c_str();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ApplyTheme();

    ImGui_ImplSDL2_InitForSDLRenderer(window_, renderer_);
    ImGui_ImplSDLRenderer2_Init(renderer_);
    return true;
}

void LauncherApp::ShutdownWindow() {
    build_.Shutdown();
    if (process_.IsRunning()) {
        process_.DetachForExit();
    }
    if (ImGui::GetCurrentContext()) {
        ImGui_ImplSDLRenderer2_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
    }
    if (renderer_) {
        SDL_DestroyRenderer(renderer_);
        renderer_ = nullptr;
    }
    if (window_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
    SDL_Quit();
}

int LauncherApp::Run(const std::string& explicitSdkPrefix, const char* argv0) {
    if (!InitializeWindow()) {
        ShutdownWindow();
        return 1;
    }

    paths_ = LauncherPaths::Resolve({}, argv0);
    launcherRelativeSdkPrefix_ = paths_.sdkPrefix;
    if (!paths_.resolutionError.empty()) {
        statusMessage_ = paths_.resolutionError;
        statusIsError_ = true;
    }
    std::string settingsError;
    if (!settings_.Load(&settingsError) && !settingsError.empty() && statusMessage_.empty()) {
        statusMessage_ = settingsError;
        statusIsError_ = true;
    }
    ParseBuildConfiguration(settings_.buildConfiguration, &buildConfiguration_);
    sdk_ = DiscoverInstalledSdk(explicitSdkPrefix, launcherRelativeSdkPrefix_, settings_);
    ApplyActiveSdkPaths();
    if (!sdk_.valid && statusMessage_.empty()) {
        statusMessage_ = sdk_.error;
        statusIsError_ = true;
    }
    recent_.Load();
    if (!recent_.LastError().empty() && statusMessage_.empty()) {
        statusMessage_ = recent_.LastError();
        statusIsError_ = true;
    }

    while (!shouldQuit_) {
        UpdateProcessState();

        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL2_ProcessEvent(&event);
            if (event.type == SDL_QUIT) {
                shouldQuit_ = true;
            } else if (event.type == SDL_WINDOWEVENT &&
                       event.window.event == SDL_WINDOWEVENT_CLOSE &&
                       event.window.windowID == SDL_GetWindowID(window_)) {
                shouldQuit_ = true;
            }
        }

        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        DrawFrame();
        ImGui::Render();

        SDL_SetRenderDrawColor(renderer_, 7, 9, 12, 255);
        SDL_RenderClear(renderer_);
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), renderer_);
        SDL_RenderPresent(renderer_);
    }

    ShutdownWindow();
    return 0;
}

void LauncherApp::UpdateProcessState() {
    ProcessTermination termination;
    if (process_.Poll(&termination)) {
        if (termination.waitError != 0) {
            statusMessage_ = "Could not collect Spectra exit status (error " +
                std::to_string(termination.waitError) + ").";
            statusIsError_ = true;
            statusIsSuccess_ = false;
        } else if (termination.signaled) {
            statusMessage_ = "Spectra terminated by signal " + std::to_string(termination.signal) + ".";
            statusIsError_ = true;
            statusIsSuccess_ = false;
        } else if (termination.exitCode == 0) {
            statusMessage_ = "Spectra closed.";
            statusIsError_ = false;
            statusIsSuccess_ = true;
        } else {
            statusMessage_ = "Spectra exited with code " + std::to_string(termination.exitCode) + ".";
            statusIsError_ = true;
            statusIsSuccess_ = false;
        }
    }

    const bool wasBuilding = build_.IsRunning();
    build_.Update();
    if (!wasBuilding || build_.IsRunning()) return;
    if (build_.IsSucceeded()) {
        statusMessage_ = build_.StatusMessage();
        statusIsError_ = false;
        statusIsSuccess_ = true;
        if (pendingOpenAfterBuild_) {
            pendingOpenAfterBuild_ = false;
            const std::string root = pendingOpenProjectRoot_.empty() ? build_.ProjectRoot() : pendingOpenProjectRoot_;
            pendingOpenProjectRoot_.clear();
            LaunchProjectHost(build_.ExecutablePath(), root, false, {});
        }
    } else if (build_.IsFailed()) {
        pendingOpenAfterBuild_ = false;
        pendingOpenProjectRoot_.clear();
        statusMessage_ = build_.StatusMessage();
        statusIsError_ = true;
        statusIsSuccess_ = false;
    } else if (build_.IsCancelled()) {
        pendingOpenAfterBuild_ = false;
        pendingOpenProjectRoot_.clear();
        statusMessage_ = build_.StatusMessage().empty() ? "Build cancelled." : build_.StatusMessage();
        statusIsError_ = false;
        statusIsSuccess_ = false;
    }
}

void LauncherApp::DrawFrame() {
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##SpectraLauncher", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);

    if (view_ == LauncherView::NewProject) {
        DrawNewProjectWizard();
        DrawStatusBar();
        ImGui::End();
        return;
    }

    const float statusHeight = ImGui::GetFrameHeightWithSpacing() + 8.0f;
    ImGui::BeginChild("LauncherBody", ImVec2(0.0f, -statusHeight), false);
    if (ImGui::BeginChild("ActionsPanel", ImVec2(270.0f, 0.0f), true)) {
        DrawActionPanel();
    }
    ImGui::EndChild();

    ImGui::SameLine();

    if (ImGui::BeginChild("ProjectBrowser", ImVec2(0.0f, 0.0f), true)) {
        ImGui::TextColored(Palette().accent, "PROJECT EXPLORER");
        ImGui::TextColored(Palette().secondaryText, "Open an external Crescendo project or continue a recent project.");
        ImGui::Spacing();
        if (!createdProjectRoot_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, Palette().success);
            ImGui::TextWrapped("Project created: %s", createdProjectName_.c_str());
            ImGui::PopStyleColor();
            ImGui::BeginDisabled(process_.IsRunning() || pendingOpenAfterBuild_);
            if (ImGui::Button("Open Scene Only")) {
                const std::string root = createdProjectRoot_;
                createdProjectRoot_.clear();
                LaunchSpectra(root);
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Dismiss")) {
                createdProjectRoot_.clear();
                createdProjectName_.clear();
            }
            ImGui::Spacing();
        }
        DrawRecentProjects();
        ImGui::Spacing();
        DrawSelectedProject();
        DrawBuildPanel();
    }
    ImGui::EndChild();
    ImGui::EndChild();

    DrawStatusBar();
    ImGui::End();
}

void LauncherApp::DrawBranding() {
    ImGui::BeginChild("Branding", ImVec2(0.0f, 92.0f), false);
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    DrawBrandMark(drawList, ImVec2(origin.x + 38.0f, origin.y + 42.0f), 26.0f);

    const auto& p = Palette();
    ImGui::SetCursorPos(ImVec2(82.0f, 14.0f));
    ImGui::TextColored(p.accent, "CRESCENDO");
    ImGui::SetCursorPosX(82.0f);
    ImGui::TextColored(p.primaryText, "SPECTRA");
    ImGui::SetCursorPosX(82.0f);
    ImGui::TextColored(p.secondaryText, "Project Launcher");
    ImGui::EndChild();
}

void LauncherApp::DrawActionPanel() {
    DrawBranding();
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const float width = ImGui::GetContentRegionAvail().x;
    if (ImGui::Button("Open Existing Project", ImVec2(width, 42.0f))) {
        OpenExistingProject();
    }
    ImGui::Spacing();

    if (ImGui::Button("New Project", ImVec2(width, 42.0f))) {
        OpenNewProjectWizard();
    }
    ImGui::Spacing();

    ImGui::BeginDisabled(process_.IsRunning() || !sdk_.valid);
    if (ImGui::Button("Launch Empty Editor", ImVec2(width, 42.0f))) {
        LaunchSpectra({});
    }
    ImGui::EndDisabled();
    ImGui::Spacing();

    if (ImGui::Button("Exit", ImVec2(width, 38.0f))) {
        shouldQuit_ = true;
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextColored(Palette().accent, "INSTALLED SDK");
    if (sdk_.valid) {
        ImGui::PushStyleColor(ImGuiCol_Text, Palette().success);
        ImGui::TextWrapped("%s", sdk_.prefix.c_str());
        ImGui::PopStyleColor();
        ImGui::TextColored(Palette().secondaryText, "Source: %s", SdkSourceLabel(sdk_.source));
        std::string configurations;
        for (const auto& configuration : sdk_.availableConfigurations) {
            if (!configurations.empty()) configurations += ", ";
            configurations += configuration;
        }
        ImGui::TextColored(Palette().secondaryText, "Configurations: %s", configurations.c_str());
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, Palette().error);
        ImGui::TextWrapped("%s", sdk_.error.empty() ? "No installed Crescendo SDK selected." : sdk_.error.c_str());
        ImGui::PopStyleColor();
    }
    if (ImGui::Button("Select SDK...", ImVec2(width, 32.0f))) {
        SelectSdk();
    }
    static const char* configurationNames[] = {"Debug", "Release"};
    int configurationIndex = buildConfiguration_ == BuildConfiguration::Release ? 1 : 0;
    ImGui::TextColored(Palette().secondaryText, "Build configuration");
    ImGui::SetNextItemWidth(width);
    if (ImGui::Combo("##BuildConfiguration", &configurationIndex, configurationNames, 2)) {
        buildConfiguration_ = configurationIndex == 0 ? BuildConfiguration::Debug : BuildConfiguration::Release;
        settings_.buildConfiguration = BuildConfigurationName(buildConfiguration_);
        std::string saveError;
        if (!settings_.Save(&saveError)) {
            statusMessage_ = saveError.empty() ? "Could not save launcher configuration." : saveError;
            statusIsError_ = true;
            statusIsSuccess_ = false;
        }
    }
    if (sdk_.valid && !sdk_.HasConfiguration(BuildConfigurationName(buildConfiguration_))) {
        ImGui::PushStyleColor(ImGuiCol_Text, Palette().warning);
        ImGui::TextWrapped("The selected SDK does not contain %s libraries.", BuildConfigurationName(buildConfiguration_));
        ImGui::PopStyleColor();
    }
    ImGui::Spacing();
    ImGui::TextWrapped("Projects remain external. Open generic projects in installed Spectra, or build and launch independently compiled C++ hosts.");
}

void LauncherApp::DrawRecentProjects() {
    ImGui::SeparatorText("Recent Projects");
    if (ImGui::SmallButton("Refresh")) {
        recent_.RefreshAll();
    }
    ImGui::SameLine();
    ImGui::TextColored(Palette().secondaryText, "%zu entries", recent_.Entries().size());
    if (!recent_.LastError().empty()) {
        ImGui::TextColored(Palette().warning, "%s", recent_.LastError().c_str());
    }

    ImGui::BeginChild("RecentScroll", ImVec2(0.0f, -350.0f), false);
    if (recent_.Entries().empty()) {
        ImGui::Spacing();
        ImGui::TextColored(Palette().secondaryText, "No recent projects yet.");
        ImGui::TextWrapped("Use Open Existing Project to select an external project directory containing project.crescendo.");
    } else if (ImGui::BeginTable("RecentTable", 5,
        ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg |
        ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Project", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("Location", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Last Opened", ImGuiTableColumnFlags_WidthFixed, 135.0f);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 190.0f);
        ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed, 200.0f);
        ImGui::TableHeadersRow();

        for (size_t i = 0; i < recent_.Entries().size(); ++i) {
            const RecentProjectEntry& entry = recent_.Entries()[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            const bool selected = selectedPath_ == entry.path;

            ImGui::TableSetColumnIndex(0);
            if (ImGui::Selectable(entry.name.c_str(), selected)) {
                selectedPath_ = entry.path;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", entry.name.c_str());

            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(entry.path.c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", entry.path.c_str());

            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(FormatLastOpened(entry.lastOpenedUnix).c_str());
            if (entry.pinned) {
                ImGui::SameLine();
                ImGui::TextColored(Palette().accent, "PIN");
            }

            ImGui::TableSetColumnIndex(3);
            ImGui::TextColored(StatusColor(entry.inspection), "%s", StatusLabel(entry.inspection));

            ImGui::TableSetColumnIndex(4);
            if (ImGui::SmallButton("Open")) OpenProject(InspectProject(entry.path));
            ImGui::SameLine();
            if (ImGui::SmallButton(entry.pinned ? "Unpin" : "Pin")) {
                TogglePinned(entry.path);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove")) {
                RemoveRecent(entry.path);
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
}

void LauncherApp::DrawSelectedProject() {
    if (selectedPath_.empty()) return;
    const auto& entries = recent_.Entries();
    auto found = std::find_if(entries.begin(), entries.end(),
        [&](const RecentProjectEntry& entry) { return entry.path == selectedPath_; });
    if (found == entries.end()) return;

    const auto& entry = *found;
    ImGui::SeparatorText("Selected Project");
    ImGui::Text("Name: %s", entry.name.c_str());
    ImGui::TextWrapped("Location: %s", entry.path.c_str());
    ImGui::TextWrapped("Manifest: %s", entry.inspection.manifestPath.empty()
        ? "(not found)" : entry.inspection.manifestPath.c_str());
    ImGui::Text("Startup scene: %s", entry.startupScene.empty()
        ? "(none)" : entry.startupScene.c_str());
    ImGui::TextColored(StatusColor(entry.inspection), "Status: %s", StatusLabel(entry.inspection));
    ImGui::Spacing();
    if (ImGui::Button("Open Project")) OpenSelectedProject();
    ImGui::SetItemTooltip("Opens the built host for projects with CMake. Use Build and Open if it has not been built.");
    ImGui::SameLine();
    if (ImGui::Button("Open Scene Only")) LaunchSpectra(entry.path);
    ImGui::SetItemTooltip("Opens generic Spectra without loading project gameplay.");
    ImGui::SameLine();
    ImGui::BeginDisabled(build_.IsRunning());
    if (ImGui::Button("Build Project")) BuildSelectedProject(false);
    ImGui::SameLine();
    ImGui::BeginDisabled(process_.IsRunning());
    if (ImGui::Button("Build and Open")) BuildSelectedProject(true);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Launch Game")) LaunchSelectedGame();
    ImGui::EndDisabled();
}

void LauncherApp::DrawBuildPanel() {
    ImGui::SeparatorText("Build & Launch");
    ImGui::Text("SDK: %s", sdk_.valid ? sdk_.prefix.c_str() : "(not configured)");
    ImGui::SameLine();
    ImGui::Text("| Config: %s", BuildConfigurationName(buildConfiguration_));
    ImGui::SameLine();
    ImGui::Text("| Status: %s", BuildPhaseLabel(build_.Phase()));
    if (build_.IsRunning() || build_.Phase() != BuildPhase::Idle) {
        ImGui::SameLine();
        ImGui::Text("| %.1fs", build_.ElapsedSeconds());
    }
    if (build_.IsRunning()) {
        ImGui::SameLine();
        if (ImGui::Button("Cancel Build")) CancelBuild();
    }
    if (!build_.StatusMessage().empty()) {
        const ImVec4 color = build_.IsFailed() ? Palette().error
            : (build_.IsSucceeded() ? Palette().success : Palette().secondaryText);
        ImGui::TextColored(color, "%s", build_.StatusMessage().c_str());
    }
    ImGui::BeginChild("BuildOutput", ImVec2(0.0f, 124.0f), true, ImGuiWindowFlags_HorizontalScrollbar);
    const std::string& output = build_.Output();
    if (output.empty()) {
        ImGui::TextColored(Palette().secondaryText, "No build output yet. Select a project and use Build Project or Build and Open.");
    } else {
        ImGui::TextUnformatted(output.c_str());
        if (output.size() != lastBuildOutputSize_) {
            ImGui::SetScrollHereY(1.0f);
            lastBuildOutputSize_ = output.size();
        }
    }
    ImGui::EndChild();
}

void LauncherApp::DrawNewProjectWizard() {
    const auto& p = Palette();
    ImGui::TextColored(p.accent, "NEW PROJECT");
    ImGui::TextColored(p.secondaryText, "Create an external project that consumes the installed Crescendo SDK.");
    ImGui::Spacing();

    const float footerHeight = ImGui::GetFrameHeightWithSpacing() * 3.0f + 8.0f;
    ImGui::BeginChild("WizardBody", ImVec2(0.0f, -footerHeight), false);
    ImGui::BeginChild("WizardForm", ImVec2(650.0f, 0.0f), true);
    ImGui::SeparatorText("Project");
    if (ImGui::InputText("Display name", newProjectName_, sizeof(newProjectName_))) {
        if (!identifierManuallyEdited_) {
            const std::string derived = ProjectGenerator::DeriveIdentifier(newProjectName_);
            std::snprintf(newProjectIdentifier_, sizeof(newProjectIdentifier_), "%s", derived.c_str());
        }
    }
    if (ImGui::InputText("C++ identifier", newProjectIdentifier_, sizeof(newProjectIdentifier_))) {
        identifierManuallyEdited_ = true;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Derive")) {
        identifierManuallyEdited_ = false;
        const std::string derived = ProjectGenerator::DeriveIdentifier(newProjectName_);
        std::snprintf(newProjectIdentifier_, sizeof(newProjectIdentifier_), "%s", derived.c_str());
    }
    if (ImGui::InputText("Location", newProjectLocation_, sizeof(newProjectLocation_))) {
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Browse...")) {
        const std::string selected = pfd::select_folder("Choose Project Location", newProjectLocation_).result();
        if (!selected.empty()) {
            std::snprintf(newProjectLocation_, sizeof(newProjectLocation_), "%s", selected.c_str());
        }
    }
    ImGui::TextColored(p.secondaryText, "Defaults to the portable Documents/CrescendoProjects directory.");

    ImGui::Spacing();
    ImGui::SeparatorText("Template");
    if (templates_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, p.error);
        ImGui::TextWrapped("%s", templateError_.empty()
            ? "No installed project templates were found."
            : templateError_.c_str());
        ImGui::PopStyleColor();
    } else {
        if (selectedTemplate_ < 0 || selectedTemplate_ >= static_cast<int>(templates_.size())) {
            selectedTemplate_ = 0;
        }
        const char* templateName = templates_[selectedTemplate_].displayName.c_str();
        if (ImGui::BeginCombo("Template", templateName)) {
            for (size_t i = 0; i < templates_.size(); ++i) {
                const bool selected = static_cast<int>(i) == selectedTemplate_;
                if (ImGui::Selectable(templates_[i].displayName.c_str(), selected)) {
                    selectedTemplate_ = static_cast<int>(i);
                }
                if (!templates_[i].description.empty()) ImGui::SetItemTooltip("%s", templates_[i].description.c_str());
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        const ProjectTemplate& selected = templates_[selectedTemplate_];
        ImGui::Text("ID: %s   Version: %s", selected.id.c_str(), selected.version.c_str());
        ImGui::TextWrapped("%s", selected.description.c_str());
        std::string capabilitySummary;
        for (const auto& capability : selected.requiredCapabilities) {
            if (!capabilitySummary.empty()) capabilitySummary += ", ";
            capabilitySummary += capability;
        }
        ImGui::TextWrapped("Required SDK capabilities: %s", capabilitySummary.c_str());
    }

    ImGui::Spacing();
    ImGui::SeparatorText("Initial Rendering");
    if (ImGui::SmallButton("Reset defaults")) newRendering_ = ProjectRenderingConfig{};

    const char* filterNames[] = {"Linear", "Nearest"};
    int textureFilter = newRendering_.textureFilter == ProjectTextureFilter::Nearest ? 1 : 0;
    if (ImGui::Combo("Texture filter", &textureFilter, filterNames, 2)) {
        newRendering_.textureFilter = textureFilter == 1 ? ProjectTextureFilter::Nearest : ProjectTextureFilter::Linear;
    }
    int mipFilter = newRendering_.mipFilter == ProjectTextureFilter::Nearest ? 1 : 0;
    if (ImGui::Combo("Mip filter", &mipFilter, filterNames, 2)) {
        newRendering_.mipFilter = mipFilter == 1 ? ProjectTextureFilter::Nearest : ProjectTextureFilter::Linear;
    }

    const int resolutionValues[] = {1024, 2048, 4096};
    int resolutionIndex = newRendering_.shadowAtlasResolution == 1024 ? 0
        : (newRendering_.shadowAtlasResolution == 4096 ? 2 : 1);
    if (ImGui::Combo("Shadow atlas", &resolutionIndex, "1024\0" "2048\0" "4096\0")) {
        newRendering_.shadowAtlasResolution = resolutionValues[resolutionIndex];
    }
    ImGui::InputFloat("Rectangle shadow distance", &newRendering_.rectangleShadowDistance, 1.0f, 10.0f, "%.1f");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        newRendering_.rectangleShadowDistance = std::clamp(newRendering_.rectangleShadowDistance, 1.0f, 1000.0f);
    }
    ImGui::InputFloat("Rectangle shadow edge blend", &newRendering_.rectangleShadowEdgeBlend, 0.05f, 0.1f, "%.3f");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        newRendering_.rectangleShadowEdgeBlend = std::clamp(newRendering_.rectangleShadowEdgeBlend, 0.0f, 0.5f);
    }

    ImGui::Spacing();
    ImGui::Checkbox("Enable retro rendering profile", &newRendering_.retroEnabled);
    if (newRendering_.retroEnabled) {
        ImGui::SliderInt("Internal render height", &newRendering_.retroRenderHeight, 120, 1080);
        ImGui::Checkbox("Nearest-neighbor upscaling", &newRendering_.retroNearestUpscaling);
        ImGui::Checkbox("Ordered dithering", &newRendering_.retroOrderedDither);
        ImGui::Checkbox("5-bit color quantization", &newRendering_.retroQuantize5Bit);
    }
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::BeginChild("WizardPreview", ImVec2(0.0f, 0.0f), true);
    ImGui::SeparatorText("Generated Project Preview");
    {
        std::string previewRoot;
        if (newProjectLocation_[0] == '\0') {
            previewRoot = "<location>";
        } else {
            previewRoot = newProjectLocation_;
            previewRoot = fs::path(previewRoot).lexically_normal().string();
        }
        if (newProjectIdentifier_[0] == '\0') {
            previewRoot += "/<identifier>";
        } else {
            previewRoot = (fs::path(previewRoot) / newProjectIdentifier_).string();
        }
        ImGui::TextWrapped("Project directory: %s", previewRoot.c_str());
    }
    ImGui::Spacing();
    if (!templates_.empty() && selectedTemplate_ >= 0 &&
        selectedTemplate_ < static_cast<int>(templates_.size())) {
        const ProjectTemplate& selected = templates_[selectedTemplate_];
        ImGui::TextColored(p.secondaryText, "Files generated from %s v%s:",
                           selected.displayName.c_str(), selected.version.c_str());
        for (const auto& directory : selected.directories) {
            ImGui::BulletText("%s/", directory.c_str());
        }
        for (const auto& file : selected.files) {
            ImGui::BulletText("%s", file.output.c_str());
        }
    } else {
        ImGui::TextColored(p.secondaryText, "Template outputs unavailable.");
    }
    ImGui::Spacing();
    ImGui::TextWrapped("The generated project is external to the SDK. Project creation does not compile or execute gameplay code.");
    ImGui::EndChild();
    ImGui::EndChild();

    if (!wizardError_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, p.error);
        ImGui::TextWrapped("%s", wizardError_.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::BeginDisabled(templates_.empty());
    if (ImGui::Button("Create Project", ImVec2(170.0f, 36.0f))) {
        CreateProjectFromWizard();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(120.0f, 36.0f))) {
        CancelNewProjectWizard();
    }
}

void LauncherApp::OpenNewProjectWizard() {
    view_ = LauncherView::NewProject;
    wizardError_.clear();
    templateError_.clear();
    templates_.clear();
    selectedTemplate_ = 0;
    newProjectName_[0] = '\0';
    newProjectIdentifier_[0] = '\0';
    identifierManuallyEdited_ = false;
    newRendering_ = ProjectRenderingConfig{};
    const std::filesystem::path defaultLocation = LauncherPaths::DefaultProjectsDirectory();
    std::snprintf(newProjectLocation_, sizeof(newProjectLocation_), "%s", defaultLocation.string().c_str());
    if (!LoadProjectTemplates(paths_.templatesDirectory, templates_, &templateError_)) {
        wizardError_ = templateError_;
    }
}

void LauncherApp::CancelNewProjectWizard() {
    view_ = LauncherView::Browser;
    wizardError_.clear();
    statusMessage_ = "New project canceled. No project files were created.";
    statusIsError_ = false;
    statusIsSuccess_ = false;
}

void LauncherApp::CreateProjectFromWizard() {
    wizardError_.clear();
    if (templates_.empty()) {
        wizardError_ = templateError_.empty() ? "No project templates are available." : templateError_;
        return;
    }
    if (selectedTemplate_ < 0 || selectedTemplate_ >= static_cast<int>(templates_.size())) {
        wizardError_ = "No valid project template is selected.";
        return;
    }

    NewProjectRequest request;
    request.displayName = newProjectName_;
    request.identifier = newProjectIdentifier_;
    request.location = newProjectLocation_;
    request.templateId = templates_[selectedTemplate_].id;
    request.rendering = newRendering_;

    const ProjectGenerationResult generated = ProjectGenerator::Generate(
        request, paths_.templatesDirectory, paths_.sdkPrefix, paths_.sdkSourceDirectory);
    if (!generated.success) {
        wizardError_ = generated.error;
        statusMessage_ = generated.error;
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }

    const ProjectInspection inspection = InspectProject(generated.projectRoot);
    if (!inspection.valid) {
        wizardError_ = "Generated project failed manifest inspection: " + inspection.status;
        statusMessage_ = wizardError_;
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }

    const bool recentSaved = recent_.MarkOpened(inspection.projectRoot, inspection);
    selectedPath_ = inspection.projectRoot;
    createdProjectRoot_ = inspection.projectRoot;
    createdProjectName_ = inspection.name;
    view_ = LauncherView::Browser;
    wizardError_.clear();
    if (!recentSaved) {
        statusMessage_ = "Project created, but recent metadata could not be saved: " + recent_.LastError();
        statusIsError_ = true;
        statusIsSuccess_ = false;
    } else {
        statusMessage_ = "Created project: " + inspection.name;
        statusIsError_ = false;
        statusIsSuccess_ = true;
    }
}

void LauncherApp::DrawStatusBar() {
    ImGui::Separator();
    if (process_.IsRunning()) {
        ImGui::TextColored(Palette().accent, "Spectra running (pid %lld)", static_cast<long long>(process_.Pid()));
        ImGui::SameLine();
    }
    if (!statusMessage_.empty()) {
        const ImVec4 color = statusIsError_ ? Palette().error
            : (statusIsSuccess_ ? Palette().success : Palette().secondaryText);
        ImGui::TextColored(color, "%s", statusMessage_.c_str());
    } else {
        ImGui::TextColored(Palette().secondaryText, "Ready.");
    }
}

void LauncherApp::ApplyActiveSdkPaths() {
    if (sdk_.valid) {
        paths_.sdkPrefix = sdk_.prefix;
        paths_.spectraExecutable = fs::path(sdk_.prefix) / "bin" / "Spectra";
        paths_.templatesDirectory = fs::path(sdk_.prefix) / "share/crescendo/templates";
    } else {
        paths_.sdkPrefix = launcherRelativeSdkPrefix_;
    }
}

void LauncherApp::SelectSdk() {
    const std::string initial = sdk_.valid
        ? sdk_.prefix
        : (launcherRelativeSdkPrefix_.empty() ? recent_.DefaultBrowseDirectory() : launcherRelativeSdkPrefix_);
    const std::string selected = pfd::select_folder("Select Installed Crescendo SDK", initial).result();
    if (selected.empty()) return;

    SdkInfo candidate = ValidateInstalledSdk(selected);
    if (!candidate.valid) {
        statusMessage_ = "Invalid installed SDK: " + candidate.error;
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    candidate.source = SdkSource::Configured;
    sdk_ = candidate;
    ApplyActiveSdkPaths();
    settings_.sdkPrefix = sdk_.prefix;
    settings_.buildConfiguration = BuildConfigurationName(buildConfiguration_);
    std::string saveError;
    if (!settings_.Save(&saveError)) {
        statusMessage_ = "SDK selected, but could not save launcher settings: " + saveError;
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    statusMessage_ = "Configured installed SDK: " + sdk_.prefix;
    statusIsError_ = false;
    statusIsSuccess_ = true;
}

void LauncherApp::LaunchSpectra(const std::string& projectRoot) {
    if (pendingOpenAfterBuild_) {
        statusMessage_ = "Build and Open has reserved the launch slot.";
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    if (!sdk_.valid) {
        statusMessage_ = sdk_.error.empty() ? "No valid installed SDK is configured." : sdk_.error;
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    if (!paths_.resolutionError.empty()) {
        statusMessage_ = paths_.resolutionError;
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    if (process_.IsRunning()) {
        statusMessage_ = "A Spectra process is already running.";
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    if (!fs::is_regular_file(paths_.spectraExecutable)) {
        statusMessage_ = "Installed Spectra executable is missing: " + paths_.spectraExecutable.string();
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }

    ProcessLaunchOptions options;
    options.executable = paths_.spectraExecutable;
    if (!projectRoot.empty()) {
        options.arguments.push_back("-project");
        options.arguments.push_back(projectRoot);
    }
    std::error_code cwdError;
    options.workingDirectory = fs::current_path(cwdError);
    if (cwdError) options.workingDirectory.clear();
    options.captureOutput = false;
    options.isolateProcessGroup = true;
    const ProcessLaunchResult launched = process_.Launch(options);
    if (!launched.launched) {
        statusMessage_ = launched.error;
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }

    if (!projectRoot.empty()) {
        ProjectInspection inspection = InspectProject(projectRoot);
        if (inspection.valid) {
            if (!recent_.MarkOpened(inspection.projectRoot, inspection)) {
                statusMessage_ = "Spectra launched; recent metadata could not be saved: " + recent_.LastError();
                statusIsError_ = false;
                statusIsSuccess_ = false;
                return;
            }
            selectedPath_ = inspection.projectRoot;
            statusMessage_ = "Opened project in generic Spectra: " + inspection.name;
        } else {
            statusMessage_ = "Spectra launched, but project inspection reported: " + inspection.status;
            statusIsError_ = false;
            statusIsSuccess_ = false;
        }
    } else {
        statusMessage_ = "Launched neutral Spectra.";
    }
    statusIsError_ = false;
    statusIsSuccess_ = true;
}

void LauncherApp::LaunchSelectedGame() {
    if (selectedPath_.empty()) {
        statusMessage_ = "Select a project before launching a game.";
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    if (build_.IsRunning()) {
        statusMessage_ = "Cancel the active build before launching a game.";
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    const ProjectInspection inspection = InspectProject(selectedPath_);
    if (!inspection.valid) {
        statusMessage_ = "Cannot launch game: " + inspection.status;
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    if (inspection.startupScenePath.empty()) {
        statusMessage_ = "Cannot launch game: project has no startup scene.";
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    std::string executablePath;
    std::string error;
    if (!BuildOrchestrator::ResolveLaunchExecutable(inspection, buildConfiguration_, &executablePath, &error)) {
        statusMessage_ = error;
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    LaunchProjectHost(executablePath, inspection.projectRoot, true, inspection.startupScenePath);
}

bool LauncherApp::LaunchProjectHost(const std::string& executable,
                                    const std::string& projectRoot,
                                    bool gameMode,
                                    const std::string& startupScenePath) {
    if (process_.IsRunning()) {
        statusMessage_ = "A launched process is already running.";
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return false;
    }
    if (!fs::is_regular_file(executable)) {
        statusMessage_ = "Project host executable is missing: " + executable;
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return false;
    }

    ProcessLaunchOptions options;
    options.executable = executable;
    options.arguments.push_back("-project");
    options.arguments.push_back(projectRoot);
    if (gameMode) {
        if (startupScenePath.empty()) {
            statusMessage_ = "Cannot launch game: project has no startup scene.";
            statusIsError_ = true;
            statusIsSuccess_ = false;
            return false;
        }
        options.arguments.push_back("-game");
        options.arguments.push_back(startupScenePath);
    }
    std::error_code cwdError;
    options.workingDirectory = fs::current_path(cwdError);
    if (cwdError) options.workingDirectory.clear();
    options.captureOutput = false;
    options.isolateProcessGroup = true;

    const ProcessLaunchResult launched = process_.Launch(options);
    if (!launched.launched) {
        statusMessage_ = launched.error;
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return false;
    }

    const ProjectInspection inspection = InspectProject(projectRoot);
    if (inspection.valid) {
        if (recent_.MarkOpened(inspection.projectRoot, inspection)) {
            selectedPath_ = inspection.projectRoot;
        }
        statusMessage_ = (gameMode ? "Launched game: " : "Opened project host: ") + inspection.name;
    } else {
        statusMessage_ = gameMode ? "Launched game host." : "Opened project host.";
    }
    statusIsError_ = false;
    statusIsSuccess_ = true;
    return true;
}

void LauncherApp::OpenSelectedProject() {
    OpenProject(InspectProject(selectedPath_));
}

void LauncherApp::OpenProject(const ProjectInspection& inspection) {
    if (!inspection.valid) {
        statusMessage_ = "Cannot open project: " + inspection.status;
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    selectedPath_ = inspection.projectRoot;
    std::error_code filesystemError;
    const bool hasBuild = fs::exists(fs::path(inspection.projectRoot) / "CMakeLists.txt", filesystemError);
    if (!filesystemError && !hasBuild) {
        LaunchSpectra(inspection.projectRoot);
        return;
    }

    std::string executable;
    std::string error;
    if (filesystemError) {
        error = "Could not inspect CMakeLists.txt: " + filesystemError.message();
    } else if (pendingOpenAfterBuild_) {
        error = "Build and Open has reserved the launch slot.";
    } else if (BuildOrchestrator::ResolveLaunchExecutable(inspection, buildConfiguration_, &executable, &error)) {
        LaunchProjectHost(executable, inspection.projectRoot, false, {});
        return;
    } else {
        error += " Use Build and Open for gameplay, or Open Scene Only to edit without it.";
    }
    statusMessage_ = std::move(error);
    statusIsError_ = true;
    statusIsSuccess_ = false;
}

void LauncherApp::BuildSelectedProject(bool openAfter) {
    if (openAfter && process_.IsRunning()) {
        statusMessage_ = "Close the running host before using Build and Open.";
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    if (build_.IsRunning()) {
        statusMessage_ = "A build is already running. Cancel it before starting another.";
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    if (selectedPath_.empty()) {
        statusMessage_ = "Select a project before building.";
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    ProjectInspection inspection = InspectProject(selectedPath_);
    if (!inspection.valid) {
        statusMessage_ = "Cannot build project: " + inspection.status;
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    std::string error;
    if (!build_.Start(inspection.projectRoot, sdk_, buildConfiguration_, {}, &error)) {
        statusMessage_ = error.empty() ? (build_.StatusMessage().empty() ? "Build could not start." : build_.StatusMessage()) : error;
        statusIsError_ = true;
        statusIsSuccess_ = false;
        pendingOpenAfterBuild_ = false;
        pendingOpenProjectRoot_.clear();
        return;
    }
    selectedPath_ = inspection.projectRoot;
    buildProjectRoot_ = inspection.projectRoot;
    pendingOpenAfterBuild_ = openAfter;
    pendingOpenProjectRoot_ = inspection.projectRoot;
    lastBuildOutputSize_ = 0;
    statusMessage_ = std::string("Build started for ") + inspection.name + " (" +
        BuildConfigurationName(buildConfiguration_) + ").";
    statusIsError_ = false;
    statusIsSuccess_ = false;
}

void LauncherApp::CancelBuild() {
    if (!build_.IsRunning()) {
        statusMessage_ = "No build is currently running.";
        statusIsError_ = false;
        statusIsSuccess_ = false;
        return;
    }
    pendingOpenAfterBuild_ = false;
    pendingOpenProjectRoot_.clear();
    build_.Cancel();
    statusMessage_ = "Cancelling build...";
    statusIsError_ = false;
    statusIsSuccess_ = false;
}

void LauncherApp::OpenExistingProject() {
    const std::string selected = pfd::select_folder(
        "Open Existing Project", recent_.DefaultBrowseDirectory()).result();
    if (selected.empty()) return;

    OpenProject(InspectProject(selected));
}

void LauncherApp::TogglePinned(const std::string& path) {
    if (!recent_.TogglePin(path)) {
        statusMessage_ = "Could not update recent-project pin: " + recent_.LastError();
        statusIsError_ = true;
        statusIsSuccess_ = false;
    }
}

void LauncherApp::RemoveRecent(const std::string& path) {
    if (!recent_.Remove(path)) {
        statusMessage_ = "Could not remove recent-project entry: " + recent_.LastError();
        statusIsError_ = true;
        statusIsSuccess_ = false;
        return;
    }
    if (selectedPath_ == path) selectedPath_.clear();
    statusMessage_ = "Removed from recent projects. Project files were not modified.";
    statusIsError_ = false;
    statusIsSuccess_ = true;
}

} // namespace SpectraLauncher

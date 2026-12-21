#pragma once

#include "BuildOrchestrator.hpp"
#include "LauncherPaths.hpp"
#include "ProcessRunner.hpp"
#include "ProjectGenerator.hpp"
#include "ProjectTemplates.hpp"
#include "RecentProjects.hpp"
#include "SdkDiscovery.hpp"

#include <string>
#include <vector>

struct SDL_Window;
struct SDL_Renderer;

namespace SpectraLauncher {

class LauncherApp {
public:
    LauncherApp() = default;
    ~LauncherApp();

    int Run(const std::string& explicitSdkPrefix, const char* argv0);

 private:
    enum class LauncherView { Browser, NewProject };

    bool InitializeWindow();
    void ShutdownWindow();
    void DrawFrame();
    void DrawBranding();
    void DrawActionPanel();
    void DrawRecentProjects();
    void DrawSelectedProject();
    void DrawNewProjectWizard();
    void DrawStatusBar();
    void DrawBuildPanel();
    void UpdateProcessState();

    void ApplyActiveSdkPaths();
    void SelectSdk();
    void LaunchSpectra(const std::string& projectRoot);
    void OpenProject(const ProjectInspection& inspection);
    bool LaunchProjectHost(const std::string& executable,
                           const std::string& projectRoot,
                           bool gameMode,
                           const std::string& startupScenePath);
    void OpenExistingProject();
    void OpenSelectedProject();
    void BuildSelectedProject(bool openAfter);
    void LaunchSelectedGame();
    void CancelBuild();
    void RemoveRecent(const std::string& path);
    void TogglePinned(const std::string& path);
    void OpenNewProjectWizard();
    void CancelNewProjectWizard();
    void CreateProjectFromWizard();

    LauncherPaths paths_;
    LauncherSettings settings_;
    SdkInfo sdk_;
    std::string launcherRelativeSdkPrefix_;
    RecentProjectStore recent_;
    ProcessRunner process_;
    BuildOrchestrator build_;
    BuildConfiguration buildConfiguration_ = BuildConfiguration::Debug;
    bool pendingOpenAfterBuild_ = false;
    std::string pendingOpenProjectRoot_;
    std::string buildProjectRoot_;
    size_t lastBuildOutputSize_ = 0;
    std::vector<ProjectTemplate> templates_;
    std::string templateError_;
    ProjectRenderingConfig newRendering_;
    LauncherView view_ = LauncherView::Browser;
    char newProjectName_[128] = {};
    char newProjectIdentifier_[65] = {};
    char newProjectLocation_[1024] = {};
    bool identifierManuallyEdited_ = false;
    int selectedTemplate_ = 0;
    std::string wizardError_;
    std::string createdProjectRoot_;
    std::string createdProjectName_;

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    std::string imguiIniPath_; // ImGui borrows this string until context destruction.
    bool shouldQuit_ = false;
    std::string selectedPath_;
    std::string statusMessage_;
    bool statusIsError_ = false;
    bool statusIsSuccess_ = false;
};

} // namespace SpectraLauncher

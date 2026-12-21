#include "launcher/ProjectGenerator.hpp"
#include "launcher/ProjectManifest.hpp"
#include "launcher/ProjectTemplates.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace SpectraLauncher;

namespace {
int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << "\n";
    } else {
        std::cout << "PASS: " << message << "\n";
    }
}

std::string readText(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream stream;
    stream << file.rdbuf();
    return stream.str();
}

void writeText(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
}

bool contains(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

NewProjectRequest makeRequest(const fs::path& location) {
    NewProjectRequest request;
    request.displayName = "My \"Demo\" Game";
    request.identifier = "MyDemo";
    request.location = location.string();
    request.templateId = "blank";
    request.rendering.textureFilter = ProjectTextureFilter::Nearest;
    request.rendering.mipFilter = ProjectTextureFilter::Linear;
    request.rendering.shadowAtlasResolution = 4096;
    request.rendering.rectangleShadowDistance = 175.5f;
    request.rendering.rectangleShadowEdgeBlend = 0.25f;
    request.rendering.retroEnabled = true;
    request.rendering.retroRenderHeight = 442;
    request.rendering.retroNearestUpscaling = false;
    request.rendering.retroOrderedDither = true;
    request.rendering.retroQuantize5Bit = false;
    return request;
}

std::vector<std::string> generatedOutputs(const ProjectTemplate& projectTemplate) {
    std::vector<std::string> output;
    for (const auto& file : projectTemplate.files) output.push_back(file.output);
    return output;
}

const ProjectTemplate* findTemplate(const std::vector<ProjectTemplate>& templates, const std::string& id) {
    for (const auto& projectTemplate : templates) {
        if (projectTemplate.id == id) return &projectTemplate;
    }
    return nullptr;
}

bool outputListContains(const ProjectTemplate& projectTemplate, const std::string& output) {
    for (const auto& file : projectTemplate.files) {
        if (file.output == output) return true;
    }
    return false;
}

bool outputHasNoTemporarySiblings(const fs::path& location, const std::string& identifier) {
    if (!fs::is_directory(location)) return true;
    for (const auto& entry : fs::directory_iterator(location)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("." + identifier + ".create-", 0) == 0) return false;
    }
    return true;
}
}

int main() {
    const fs::path tempRoot = fs::temp_directory_path() /
        ("crescendo_project_generator_test_" + std::to_string(static_cast<long long>(
            std::chrono::steady_clock::now().time_since_epoch().count())));
    fs::create_directories(tempRoot);

    std::vector<ProjectTemplate> templates;
    std::string templateError;
    const bool templatesLoaded =
        LoadProjectTemplates(fs::path(CRESCENDO_TEST_TEMPLATES_DIR), templates, &templateError);
    if (!templatesLoaded) {
        std::cerr << "Template load error: " << templateError << "\n";
    }
    expect(templatesLoaded,
        "installed blank template loads");
    const ProjectTemplate* blankTemplate = findTemplate(templates, "blank");
    expect(templates.size() == 6 && blankTemplate &&
           blankTemplate->id == "blank" && blankTemplate->version == "1.0" &&
           blankTemplate->displayName == "Blank Project" &&
           !blankTemplate->requiredCapabilities.empty(),
        "versioned template manifest loads all six templates");
    expect(blankTemplate && blankTemplate->startupScene == "scenes/main.json" &&
           blankTemplate->directories.size() == 1 && blankTemplate->directories[0] == "assets" &&
           blankTemplate->files.size() == 7,
        "blank template declares expected startup scene, assets, and files");
    expect(blankTemplate && generatedOutputs(*blankTemplate) == std::vector<std::string>({
        "CMakeLists.txt", "project.crescendo", ".gitignore", "scenes/main.json",
        "src/main.cpp", "src/GameSession.hpp", "src/GameSession.cpp"}),
        "blank template outputs match required project structure");
    if (!blankTemplate) {
        std::cout << "All project generator tests failed before generation.\n";
        return 1;
    }
    expect(!ValidateRelativeTemplatePath("../escape.txt", &templateError) &&
           !ValidateRelativeTemplatePath("/absolute.txt", &templateError) &&
           !ValidateRelativeTemplatePath("a/../b.txt", &templateError) &&
           ValidateRelativeTemplatePath("src/main.cpp", &templateError),
        "template relative path validation rejects traversal and absolute paths");

    expect(ProjectGenerator::DeriveIdentifier("My First Game!") == "My_First_Game",
        "identifier derives from display name deterministically");
    expect(ProjectGenerator::DeriveIdentifier("123 Game").rfind("Project_123", 0) == 0,
        "derived identifier handles leading digits");
    expect(ProjectGenerator::DeriveIdentifier("class") == "class_Project",
        "derived identifier avoids C++ keywords");
    expect(ProjectGenerator::IsValidIdentifier("MyDemo") &&
           ProjectGenerator::IsValidIdentifier("_MyDemo2"),
        "valid C++ identifiers are accepted");
    expect(!ProjectGenerator::IsValidIdentifier("") &&
           !ProjectGenerator::IsValidIdentifier("1Bad") &&
           !ProjectGenerator::IsValidIdentifier("Bad-Name") &&
           !ProjectGenerator::IsValidIdentifier("Bad Name") &&
           !ProjectGenerator::IsValidIdentifier("class"),
        "invalid C++ identifiers are rejected");

    const fs::path location = tempRoot / "Projects With Spaces";
    const NewProjectRequest validRequest = makeRequest(location);
    const ProjectGenerationResult generated = ProjectGenerator::Generate(
        validRequest, fs::path(CRESCENDO_TEST_TEMPLATES_DIR), tempRoot / "sdk-prefix", tempRoot / "sdk-source");
    const fs::path projectRoot(location / "MyDemo");
    expect(generated.success && fs::path(generated.projectRoot) == fs::weakly_canonical(projectRoot),
        "generator publishes project into external location with spaces");
    expect(fs::is_directory(projectRoot) && fs::is_directory(projectRoot / "assets") &&
           fs::is_regular_file(projectRoot / "CMakeLists.txt") &&
           fs::is_regular_file(projectRoot / "project.crescendo") &&
           fs::is_regular_file(projectRoot / ".gitignore") &&
           fs::is_regular_file(projectRoot / "scenes/main.json") &&
           fs::is_regular_file(projectRoot / "src/main.cpp") &&
           fs::is_regular_file(projectRoot / "src/GameSession.hpp") &&
           fs::is_regular_file(projectRoot / "src/GameSession.cpp"),
        "generated project tree matches required layout");

    const std::string cmake = readText(projectRoot / "CMakeLists.txt");
    const std::string manifest = readText(projectRoot / "project.crescendo");
    const std::string mainCpp = readText(projectRoot / "src/main.cpp");
    const std::string scene = readText(projectRoot / "scenes/main.json");
    const std::string sessionHeader = readText(projectRoot / "src/GameSession.hpp");
    const std::string sessionCpp = readText(projectRoot / "src/GameSession.cpp");
    expect(contains(cmake, "find_package(Crescendo CONFIG REQUIRED)") &&
           contains(cmake, "Crescendo::SpectraHost") &&
           contains(cmake, "crescendo_add_runtime_resources(MyDemo)") &&
           contains(cmake, "project(MyDemo CXX)"),
        "generated CMake consumes installed Crescendo SDK targets");
    expect(contains(manifest, "name = \"My \\\"Demo\\\" Game\"") &&
           contains(manifest, "startup_scene = \"scenes/main.json\"") &&
           contains(manifest, "texture_filter = \"nearest\"") &&
           contains(manifest, "mip_filter = \"linear\"") &&
           contains(manifest, "shadow_atlas_resolution = 4096") &&
           contains(manifest, "rectangle_shadow_distance = 175.500") &&
           contains(manifest, "rectangle_shadow_edge_blend = 0.250") &&
           contains(manifest, "enabled = true") &&
           contains(manifest, "render_height = 442") &&
           contains(manifest, "nearest_upscaling = false") &&
           contains(manifest, "ordered_dither = true") &&
           contains(manifest, "quantize_5bit = false"),
        "generated manifest uses existing project.crescendo rendering schema");
    expect(contains(mainCpp, "crescendo/SpectraHost.hpp") &&
           contains(mainCpp, "options.windowTitle = \"My \\\"Demo\\\" Game\"") &&
           contains(mainCpp, "RunSpectra(argc, argv, &CreateGameSession, options)"),
        "generated host uses public SpectraHost and RunSpectra APIs");
    expect(contains(scene, "\"SceneName\": \"Main\"") &&
           contains(scene, "\"Environment\"") &&
           contains(scene, "\"Entities\"") &&
           contains(scene, "\"ClassName\": \"env_sky\""),
        "generated scene follows current scene serialization schema");
    expect(contains(sessionHeader, "crescendo/ProjectSession.hpp") &&
           contains(sessionCpp, "GameSession::Initialize"),
        "generated session derives only from public ProjectSession");

    const struct TemplateExpectation {
        const char* id;
        std::vector<const char*> requiredFiles;
        std::vector<const char*> requiredSourceTokens;
        bool expectsJoltVehicle;
    } templateExpectations[] = {
        {"first_person",
         {"src/GameSession.hpp", "src/GameSession.cpp", "src/PlayerController.hpp", "src/PlayerController.cpp"},
         {"mouseSensitivity", "jumpSpeed", "IsGrounded", "SDL_SCANCODE_SPACE", "DriveBody"}, false},
        {"third_person",
         {"src/GameSession.hpp", "src/GameSession.cpp", "src/PlayerController.hpp", "src/PlayerController.cpp"},
         {"cameraDistance", "mouseSensitivity", "IsGrounded", "DriveBody", "LookAt"}, false},
        {"top_down",
         {"src/GameSession.hpp", "src/GameSession.cpp", "src/PlayerController.hpp", "src/PlayerController.cpp"},
         {"cameraHeight", "cameraAngleDegrees", "IsGrounded", "DriveBody", "LookAt"}, false},
        {"rts",
         {"src/GameSession.hpp", "src/GameSession.cpp", "src/RtsController.hpp", "src/RtsController.cpp"},
         {"SDL_BUTTON_LEFT", "SDL_BUTTON_RIGHT", "Input::scrollY", "ScreenToGround", "RTS_Unit"}, false},
        {"vehicle_sandbox",
         {"src/VehicleSession.hpp", "src/VehicleSession.cpp", "src/VehicleController.hpp",
          "src/VehicleController.cpp", "src/VehicleConfig.hpp", "src/VehicleConfig.cpp"},
         {"VehicleConstraint", "WheeledVehicleController", "handbrake", "GetSpeedKph", "GetGear",
          "GetEngineRpm", "GetWheelPose", "VehicleConfig"}, true}
    };

    for (const auto& expectation : templateExpectations) {
        const std::string id = expectation.id;
        const ProjectTemplate* projectTemplate = findTemplate(templates, id);
        expect(projectTemplate && projectTemplate->version == "1.0" &&
               !projectTemplate->requiredCapabilities.empty() &&
               (!expectation.expectsJoltVehicle ||
                std::find(projectTemplate->requiredCapabilities.begin(),
                          projectTemplate->requiredCapabilities.end(), "jolt_vehicle") !=
                    projectTemplate->requiredCapabilities.end()),
            "template metadata is valid for " + id);
        if (!projectTemplate) continue;

        for (const char* requiredFile : expectation.requiredFiles) {
            expect(outputListContains(*projectTemplate, requiredFile),
                id + " declares required source file " + requiredFile);
        }

        const fs::path templateLocation = tempRoot / "Template Generation" / id;
        NewProjectRequest templateRequest = makeRequest(templateLocation);
        templateRequest.templateId = id;
        templateRequest.identifier = "TemplateDemo";
        templateRequest.displayName = "Template Demo";
        const ProjectGenerationResult templateGenerated = ProjectGenerator::Generate(
            templateRequest, fs::path(CRESCENDO_TEST_TEMPLATES_DIR), tempRoot / "sdk-prefix",
            tempRoot / "sdk-source");
        const fs::path templateRoot = templateLocation / "TemplateDemo";
        const ProjectInspection templateInspection = InspectProject(templateRoot.string());

        bool requiredFilesPresent = templateGenerated.success && fs::is_directory(templateRoot / "assets");
        bool sourceTokensPresent = true;
        bool templatePrivacyClean = true;
        bool templateNoPlaceholders = true;
        bool requiredSceneMarker = false;
        for (const auto& file : projectTemplate->files) {
            const fs::path generatedFile = templateRoot / file.output;
            if (!fs::is_regular_file(generatedFile)) {
                requiredFilesPresent = false;
                continue;
            }
            const std::string text = readText(generatedFile);
            if (text.find('@') != std::string::npos || contains(text, "UNKNOWN")) templateNoPlaceholders = false;
            for (const char* forbidden : {"Turismo", "SteelMile", "Meridian", "playerspawner", "Hippy",
                                          "src/controllers", "CrescendoLocalProject", "/home/bryan"}) {
                if (contains(text, forbidden)) templatePrivacyClean = false;
            }
            if (file.output == "scenes/main.json" && contains(text, "SpawnPoint")) requiredSceneMarker = true;
        }
        for (const char* token : expectation.requiredSourceTokens) {
            bool foundToken = false;
            for (const auto& file : projectTemplate->files) {
                const fs::path generatedFile = templateRoot / file.output;
                if (fs::is_regular_file(generatedFile) && contains(readText(generatedFile), token)) {
                    foundToken = true;
                    break;
                }
            }
            if (!foundToken) {
                sourceTokensPresent = false;
                break;
            }
        }

        expect(templateGenerated.success && templateInspection.valid && templateInspection.startupSceneExists &&
               requiredFilesPresent && requiredSceneMarker,
            "generated template is valid and namespaced for " + id);
        expect(sourceTokensPresent && templateNoPlaceholders && templatePrivacyClean,
            "generated template source contracts and privacy are clean for " + id);

        const fs::path templateLocation2 = tempRoot / "Template Determinism" / id;
        NewProjectRequest templateRequest2 = templateRequest;
        templateRequest2.location = templateLocation2.string();
        const ProjectGenerationResult templateGenerated2 = ProjectGenerator::Generate(
            templateRequest2, fs::path(CRESCENDO_TEST_TEMPLATES_DIR), tempRoot / "sdk-prefix",
            tempRoot / "sdk-source");
        bool templateDeterministic = templateGenerated2.success;
        if (templateDeterministic) {
            for (const auto& file : projectTemplate->files) {
                if (readText(templateRoot / file.output) !=
                    readText(templateLocation2 / "TemplateDemo" / file.output)) {
                    templateDeterministic = false;
                    break;
                }
            }
        }
        expect(templateDeterministic && templateGenerated2.success,
            "template generation is deterministic for " + id);
    }

    bool noPlaceholders = true;
    bool noPrivateContent = true;
    bool noAbsoluteTempPaths = true;
    for (const auto& output : generatedOutputs(*blankTemplate)) {
        const std::string text = readText(projectRoot / output);
        if (text.find('@') != std::string::npos || text.find("UNKNOWN") != std::string::npos) {
            noPlaceholders = false;
        }
        for (const char* forbidden : {"Turismo", "SteelMile", "Meridian", "RTSController", "FPSController",
                                      "src/controllers", "/home/bryan"}) {
            if (contains(text, forbidden)) noPrivateContent = false;
        }
        if (contains(text, tempRoot.string())) noAbsoluteTempPaths = false;
    }
    expect(noPlaceholders, "generated files contain no unresolved placeholders");
    expect(noPrivateContent, "generated files contain no private project/controller content");
    expect(noAbsoluteTempPaths, "generated files contain no temporary or workstation paths");

    const ProjectInspection generatedInspection = InspectProject(projectRoot.string());
    expect(generatedInspection.valid && generatedInspection.startupSceneExists &&
           generatedInspection.name == "My \"Demo\" Game",
        "generated project passes manifest inspection");

    const fs::path location2 = tempRoot / "Second Location";
    const NewProjectRequest secondRequest = makeRequest(location2);
    const ProjectGenerationResult generated2 = ProjectGenerator::Generate(
        secondRequest, fs::path(CRESCENDO_TEST_TEMPLATES_DIR), tempRoot / "sdk-prefix", tempRoot / "sdk-source");
    bool deterministic = generated2.success;
    if (deterministic) {
        const fs::path projectRoot2(location2 / "MyDemo");
        for (const auto& output : generatedOutputs(*blankTemplate)) {
            if (readText(projectRoot / output) != readText(projectRoot2 / output)) {
                deterministic = false;
                break;
            }
        }
    }
    expect(deterministic, "template generation is deterministic across locations");

    const fs::path existingLocation = tempRoot / "Existing Location";
    const fs::path existingProject = existingLocation / "ExistingProject";
    writeText(existingProject / "sentinel.txt", "do-not-touch");
    NewProjectRequest existingRequest = makeRequest(existingLocation);
    existingRequest.identifier = "ExistingProject";
    expect(!ProjectGenerator::Generate(existingRequest, fs::path(CRESCENDO_TEST_TEMPLATES_DIR),
                                      tempRoot / "sdk-prefix", tempRoot / "sdk-source").success,
        "generator rejects existing destination directory");
    expect(readText(existingProject / "sentinel.txt") == "do-not-touch",
        "existing destination files remain untouched");
    expect(outputHasNoTemporarySiblings(existingLocation, "ExistingProject"),
        "existing-destination failure leaves no temporary sibling");

    const fs::path invalidLocation = tempRoot / "Invalid Location";
    for (const std::string invalidIdentifier : {"", "1Bad", "Bad-Name", "Bad Name", "class"}) {
        NewProjectRequest request = makeRequest(invalidLocation);
        request.identifier = invalidIdentifier;
        expect(!ProjectGenerator::Generate(request, fs::path(CRESCENDO_TEST_TEMPLATES_DIR),
                                          tempRoot / "sdk-prefix", tempRoot / "sdk-source").success,
            "generator rejects invalid identifier: '" + invalidIdentifier + "'");
    }
    expect(!fs::exists(invalidLocation) || fs::is_empty(invalidLocation),
        "invalid identifier attempts create no project files");

    NewProjectRequest badRendering = makeRequest(tempRoot / "Bad Rendering");
    badRendering.rendering.shadowAtlasResolution = 333;
    expect(!ProjectGenerator::Generate(badRendering, fs::path(CRESCENDO_TEST_TEMPLATES_DIR),
                                      tempRoot / "sdk-prefix", tempRoot / "sdk-source").success,
        "generator rejects unsupported shadow atlas resolution");
    badRendering = makeRequest(tempRoot / "Bad Rendering 2");
    badRendering.rendering.retroRenderHeight = 50;
    expect(!ProjectGenerator::Generate(badRendering, fs::path(CRESCENDO_TEST_TEMPLATES_DIR),
                                      tempRoot / "sdk-prefix", tempRoot / "sdk-source").success,
        "generator rejects out-of-range retro render height");

    NewProjectRequest traversal = makeRequest(tempRoot / "Traversal" / ".." / "Escaped");
    expect(!ProjectGenerator::Generate(traversal, fs::path(CRESCENDO_TEST_TEMPLATES_DIR),
                                      tempRoot / "sdk-prefix", tempRoot / "sdk-source").success,
        "generator rejects location traversal components");
    expect(!fs::exists(tempRoot / "Escaped"),
        "traversal rejection creates no project outside intended location");

    const fs::path sdkPrefix = tempRoot / "sdk-prefix";
    fs::create_directories(sdkPrefix);
    NewProjectRequest insideSdk = makeRequest(sdkPrefix / "Generated");
    expect(!ProjectGenerator::Generate(insideSdk, fs::path(CRESCENDO_TEST_TEMPLATES_DIR),
                                      sdkPrefix, tempRoot / "sdk-source").success,
        "generator rejects destination inside SDK installation tree");
    expect(!fs::exists(sdkPrefix / "Generated" / "MyDemo"),
        "SDK-tree rejection creates no project");

    const fs::path symlinkLocation = tempRoot / "Symlink Location";
    const fs::path outside = tempRoot / "Outside";
    fs::create_directories(symlinkLocation);
    fs::create_directories(outside);
    fs::create_directory_symlink(outside, symlinkLocation / "EscapeLink");
    NewProjectRequest symlinkRequest = makeRequest(symlinkLocation);
    symlinkRequest.identifier = "EscapeLink";
    expect(!ProjectGenerator::Generate(symlinkRequest, fs::path(CRESCENDO_TEST_TEMPLATES_DIR),
                                      tempRoot / "sdk-prefix", tempRoot / "sdk-source").success,
        "generator rejects destination symlink escape");
    expect(fs::is_empty(outside), "symlink escape target remains untouched");

    const fs::path realLocation = tempRoot / "Real Location";
    const fs::path linkedLocation = tempRoot / "Linked Location";
    fs::create_directories(realLocation);
    fs::create_directory_symlink(realLocation, linkedLocation);
    NewProjectRequest linkedLocationRequest = makeRequest(linkedLocation);
    expect(!ProjectGenerator::Generate(linkedLocationRequest, fs::path(CRESCENDO_TEST_TEMPLATES_DIR),
                                      tempRoot / "sdk-prefix", tempRoot / "sdk-source").success,
        "generator rejects symlink storage location");
    expect(fs::is_empty(realLocation), "symlink storage location target remains untouched");

    const fs::path sdkSource = tempRoot / "sdk-source";
    fs::create_directories(sdkSource);
    NewProjectRequest insideSource = makeRequest(sdkSource / "Generated");
    expect(!ProjectGenerator::Generate(insideSource, fs::path(CRESCENDO_TEST_TEMPLATES_DIR),
                                      tempRoot / "sdk-prefix", sdkSource).success,
        "generator rejects destination inside SDK source tree");

    const fs::path badTemplates = tempRoot / "Bad Templates";
    fs::copy(fs::path(CRESCENDO_TEST_TEMPLATES_DIR), badTemplates, fs::copy_options::recursive);
    const fs::path badTemplateFile = badTemplates / "blank/files/scenes/main.json.in";
    writeText(badTemplateFile, readText(badTemplateFile) + "\n@UNKNOWN_TOKEN@\n");
    const fs::path badTemplateLocation = tempRoot / "Bad Template Location";
    NewProjectRequest badTemplateRequest = makeRequest(badTemplateLocation);
    expect(!ProjectGenerator::Generate(badTemplateRequest, badTemplates,
                                      tempRoot / "sdk-prefix", tempRoot / "sdk-source").success,
        "generator rejects unknown template placeholder");
    expect(!fs::exists(badTemplateLocation / "MyDemo"),
        "unknown-placeholder failure publishes no destination");
    expect(outputHasNoTemporarySiblings(badTemplateLocation, "MyDemo"),
        "unknown-placeholder failure cleans temporary sibling");

    const fs::path symlinkTemplates = tempRoot / "Symlink Templates";
    fs::copy(fs::path(CRESCENDO_TEST_TEMPLATES_DIR), symlinkTemplates, fs::copy_options::recursive);
    const fs::path outsideTemplateSource = tempRoot / "outside-template-source.txt";
    writeText(outsideTemplateSource, "outside\n");
    const fs::path templateSourceLink = symlinkTemplates / "blank/files/src/main.cpp.in";
    fs::remove(templateSourceLink);
    fs::create_symlink(outsideTemplateSource, templateSourceLink);
    std::vector<ProjectTemplate> rejectedTemplates;
    std::string rejectedTemplateError;
    expect(!LoadProjectTemplates(symlinkTemplates, rejectedTemplates, &rejectedTemplateError),
        "template loader rejects symlink source escape");

    std::error_code cleanupError;
    fs::remove_all(tempRoot, cleanupError);
    std::cout << (failures == 0 ? "All project generator tests passed.\n" : "Project generator tests failed.\n");
    return failures == 0 ? 0 : 1;
}

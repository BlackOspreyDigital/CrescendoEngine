#include "ProjectGenerator.hpp"

#include "ProjectManifest.hpp"
#include "ProjectTemplates.hpp"

#include <crescendo/VirtualFileSystem.hpp>

#include <chrono>
#include <cmath>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace SpectraLauncher {
namespace {
namespace fs = std::filesystem;

ProjectGenerationResult failure(const std::string& message) {
    ProjectGenerationResult result;
    result.error = message;
    return result;
}

bool isCppIdentifierStart(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

bool isCppIdentifierBody(unsigned char c) {
    return isCppIdentifierStart(c) || (c >= '0' && c <= '9');
}

bool isCppKeyword(const std::string& identifier) {
    static const std::set<std::string> keywords = {
        "alignas", "alignof", "and", "and_eq", "asm", "atomic_cancel", "atomic_commit",
        "atomic_noexcept", "auto", "bitand", "bitor", "bool", "break", "case", "catch",
        "char", "char8_t", "char16_t", "char32_t", "class", "compl", "concept", "const",
        "consteval", "constexpr", "constinit", "const_cast", "continue", "co_await",
        "co_return", "co_yield", "decltype", "default", "delete", "do", "double",
        "dynamic_cast", "else", "enum", "explicit", "export", "extern", "false", "float",
        "for", "friend", "goto", "if", "inline", "int", "long", "mutable", "namespace",
        "new", "noexcept", "not", "not_eq", "nullptr", "operator", "or", "or_eq", "private",
        "protected", "public", "reflexpr", "register", "reinterpret_cast", "requires",
        "return", "short", "signed", "sizeof", "static", "static_assert", "static_cast",
        "struct", "switch", "synchronized", "template", "this", "thread_local", "throw",
        "true", "try", "typedef", "typeid", "typename", "union", "unsigned", "using",
        "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq"
    };
    return keywords.count(identifier) != 0;
}

bool allWhitespace(const std::string& value) {
    for (const unsigned char c : value) {
        if (!std::isspace(c)) return false;
    }
    return true;
}

bool hasControlCharacters(const std::string& value) {
    for (const unsigned char c : value) {
        if (c < 0x20 || c == 0x7f) return true;
    }
    return false;
}

bool validateDisplayName(const std::string& displayName, std::string* error) {
    if (displayName.empty() || allWhitespace(displayName)) {
        if (error) *error = "Project display name must not be empty.";
        return false;
    }
    if (displayName.size() > 120) {
        if (error) *error = "Project display name is too long.";
        return false;
    }
    if (hasControlCharacters(displayName)) {
        if (error) *error = "Project display name contains control characters.";
        return false;
    }
    return true;
}

bool validateRendering(const ProjectRenderingConfig& rendering, std::string* error) {
    if (rendering.shadowAtlasResolution != 1024 &&
        rendering.shadowAtlasResolution != 2048 &&
        rendering.shadowAtlasResolution != 4096) {
        if (error) *error = "Shadow atlas resolution must be 1024, 2048, or 4096.";
        return false;
    }
    if (!std::isfinite(rendering.rectangleShadowDistance) ||
        rendering.rectangleShadowDistance < 1.0f ||
        rendering.rectangleShadowDistance > 1000.0f) {
        if (error) *error = "Rectangle shadow distance must be between 1 and 1000.";
        return false;
    }
    if (!std::isfinite(rendering.rectangleShadowEdgeBlend) ||
        rendering.rectangleShadowEdgeBlend < 0.0f ||
        rendering.rectangleShadowEdgeBlend > 0.5f) {
        if (error) *error = "Rectangle shadow edge blend must be between 0.0 and 0.5.";
        return false;
    }
    if (rendering.retroRenderHeight < 120 || rendering.retroRenderHeight > 1080) {
        if (error) *error = "Retro render height must be between 120 and 1080.";
        return false;
    }
    return true;
}

bool hasTraversalComponent(const fs::path& path) {
    for (const auto& component : path) {
        if (component == "..") return true;
    }
    return false;
}

bool isWithinOrEqual(const fs::path& root, const fs::path& candidate) {
    if (root.empty()) return false;
    std::error_code error;
    const fs::path canonicalRoot = fs::weakly_canonical(root, error);
    if (error) return false;
    const fs::path canonicalCandidate = fs::weakly_canonical(candidate, error);
    if (error) return false;
    if (canonicalRoot == canonicalCandidate) return true;
    return VirtualFileSystem::IsPathContained(canonicalRoot.string(), canonicalCandidate.string());
}

std::string escapeTomlString(const std::string& value) {
    std::string result;
    result.reserve(value.size());
    for (const unsigned char c : value) {
        if (c == '\\') result += "\\\\";
        else if (c == '"') result += "\\\"";
        else if (c == '\b') result += "\\b";
        else if (c == '\t') result += "\\t";
        else if (c == '\n') result += "\\n";
        else if (c == '\f') result += "\\f";
        else if (c == '\r') result += "\\r";
        else if (c < 0x20 || c == 0x7f) {
            std::ostringstream escaped;
            escaped << "\\u" << std::hex << std::uppercase << std::setw(4) << std::setfill('0')
                    << static_cast<int>(c);
            result += escaped.str();
        } else {
            result.push_back(static_cast<char>(c));
        }
    }
    return result;
}

std::string escapeCppString(const std::string& value) {
    std::string result;
    result.reserve(value.size());
    for (const unsigned char c : value) {
        if (c == '\\') result += "\\\\";
        else if (c == '"') result += "\\\"";
        else if (c == '\n') result += "\\n";
        else if (c == '\r') result += "\\r";
        else if (c == '\t') result += "\\t";
        else result.push_back(static_cast<char>(c));
    }
    return result;
}

std::string formatFloat(float value) {
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::fixed << std::setprecision(3) << value;
    return stream.str();
}

const char* filterName(ProjectTextureFilter filter) {
    return filter == ProjectTextureFilter::Nearest ? "nearest" : "linear";
}

bool renderTemplateContent(const std::string& source,
                           const std::map<std::string, std::string>& tokens,
                           std::string& output,
                           std::string& error) {
    size_t cursor = 0;
    while (true) {
        const size_t start = source.find('@', cursor);
        if (start == std::string::npos) break;
        const size_t end = source.find('@', start + 1);
        if (end == std::string::npos) {
            error = "Template contains an unterminated placeholder.";
            return false;
        }
        const std::string token = source.substr(start + 1, end - start - 1);
        if (token.empty() || tokens.find(token) == tokens.end()) {
            error = "Template contains an unknown placeholder: @" + token + "@";
            return false;
        }
        cursor = end + 1;
    }

    output = source;
    for (const auto& [token, value] : tokens) {
        const std::string needle = "@" + token + "@";
        size_t position = 0;
        while ((position = output.find(needle, position)) != std::string::npos) {
            output.replace(position, needle.size(), value);
            position += value.size();
        }
    }
    for (const auto& [token, value] : tokens) {
        (void)value;
        if (output.find("@" + token + "@") != std::string::npos) {
            error = "Template placeholder was not resolved: @" + token + "@";
            return false;
        }
    }
    return true;
}

bool pathExistsOrIsSymlink(const fs::path& path, std::error_code& error) {
    error.clear();
    const fs::file_status status = fs::symlink_status(path, error);
    if (error) {
        if (error == std::errc::no_such_file_or_directory) {
            error.clear();
            return false;
        }
        return false;
    }
    return status.type() != fs::file_type::not_found;
}

bool ensureDirectoryWithinRoot(const fs::path& root, const fs::path& target,
                               std::vector<fs::path>& createdDirectories,
                               std::string& error) {
    const fs::path relative = target.lexically_relative(root);
    if (relative.empty() || relative.is_absolute() || hasTraversalComponent(relative)) {
        error = "Generated directory escapes the temporary project tree.";
        return false;
    }
    fs::path current = root;
    for (const auto& component : relative) {
        current /= component;
        std::error_code filesystemError;
        const fs::file_status status = fs::symlink_status(current, filesystemError);
        if (!filesystemError && status.type() != fs::file_type::not_found) {
            if (fs::is_symlink(status) || !fs::is_directory(status)) {
                error = "Generated directory collides with an existing non-directory or symlink.";
                return false;
            }
            continue;
        }
        if (filesystemError && filesystemError != std::errc::no_such_file_or_directory) {
            error = "Could not inspect generated directory: " + filesystemError.message();
            return false;
        }
        if (!fs::create_directory(current, filesystemError) || filesystemError) {
            error = "Could not create generated directory: " + filesystemError.message();
            return false;
        }
        createdDirectories.push_back(current);
    }
    return true;
}

void cleanupTemporary(const fs::path& temporaryRoot,
                      const std::vector<fs::path>& createdFiles,
                      const std::vector<fs::path>& createdDirectories) {
    std::error_code error;
    for (auto it = createdFiles.rbegin(); it != createdFiles.rend(); ++it) {
        if (!isWithinOrEqual(temporaryRoot, *it)) continue;
        fs::file_status status = fs::symlink_status(*it, error);
        if (!error && !fs::is_symlink(status) &&
            (fs::is_regular_file(status) || status.type() == fs::file_type::not_found)) {
            fs::remove(*it, error);
        }
        error.clear();
    }
    for (auto it = createdDirectories.rbegin(); it != createdDirectories.rend(); ++it) {
        if (!isWithinOrEqual(temporaryRoot, *it)) continue;
        fs::file_status status = fs::symlink_status(*it, error);
        if (!error && !fs::is_symlink(status) && fs::is_directory(status)) {
            fs::remove(*it, error);
        }
        error.clear();
    }
}

const ProjectTemplate* findTemplate(const std::vector<ProjectTemplate>& templates,
                                    const std::string& id) {
    for (const auto& entry : templates) {
        if (entry.id == id) return &entry;
    }
    return nullptr;
}

std::map<std::string, std::string> buildTokens(const NewProjectRequest& request,
                                               const ProjectTemplate& projectTemplate) {
    const auto& rendering = request.rendering;
    return {
        {"PROJECT_DISPLAY_NAME_TOML", escapeTomlString(request.displayName)},
        {"PROJECT_DISPLAY_NAME_CPP", escapeCppString(request.displayName)},
        {"PROJECT_IDENTIFIER", request.identifier},
        {"STARTUP_SCENE", projectTemplate.startupScene},
        {"TEXTURE_FILTER", filterName(rendering.textureFilter)},
        {"MIP_FILTER", filterName(rendering.mipFilter)},
        {"SHADOW_ATLAS_RESOLUTION", std::to_string(rendering.shadowAtlasResolution)},
        {"RECTANGLE_SHADOW_DISTANCE", formatFloat(rendering.rectangleShadowDistance)},
        {"RECTANGLE_SHADOW_EDGE_BLEND", formatFloat(rendering.rectangleShadowEdgeBlend)},
        {"RETRO_ENABLED", rendering.retroEnabled ? "true" : "false"},
        {"RETRO_RENDER_HEIGHT", std::to_string(rendering.retroRenderHeight)},
        {"RETRO_NEAREST_UPSCALING", rendering.retroNearestUpscaling ? "true" : "false"},
        {"RETRO_ORDERED_DITHER", rendering.retroOrderedDither ? "true" : "false"},
        {"RETRO_QUANTIZE_5BIT", rendering.retroQuantize5Bit ? "true" : "false"}
    };
}
} // namespace

bool ProjectGenerator::IsValidIdentifier(const std::string& identifier, std::string* error) {
    if (identifier.empty()) {
        if (error) *error = "C++ project identifier must not be empty.";
        return false;
    }
    if (identifier.size() > 64) {
        if (error) *error = "C++ project identifier is too long.";
        return false;
    }
    if (!isCppIdentifierStart(static_cast<unsigned char>(identifier[0]))) {
        if (error) *error = "C++ project identifier must start with a letter or underscore.";
        return false;
    }
    for (size_t i = 1; i < identifier.size(); ++i) {
        if (!isCppIdentifierBody(static_cast<unsigned char>(identifier[i]))) {
            if (error) *error = "C++ project identifier contains invalid characters.";
            return false;
        }
    }
    if (isCppKeyword(identifier)) {
        if (error) *error = "C++ project identifier is a reserved C++ keyword.";
        return false;
    }
    return true;
}

std::string ProjectGenerator::DeriveIdentifier(const std::string& displayName) {
    std::string identifier;
    bool lastWasSeparator = false;
    for (const unsigned char c : displayName) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            identifier.push_back(static_cast<char>(c));
            lastWasSeparator = false;
        } else if (!identifier.empty() && !lastWasSeparator) {
            identifier.push_back('_');
            lastWasSeparator = true;
        }
    }
    while (!identifier.empty() && identifier.back() == '_') identifier.pop_back();
    if (identifier.empty()) identifier = "Project";
    if (identifier[0] >= '0' && identifier[0] <= '9') identifier = "Project_" + identifier;
    if (identifier.size() > 64) identifier.resize(64);
    while (!identifier.empty() && identifier.back() == '_') identifier.pop_back();
    if (identifier.empty()) identifier = "Project";
    if (isCppKeyword(identifier)) identifier += "_Project";
    return identifier;
}

ProjectGenerationResult ProjectGenerator::Generate(const NewProjectRequest& request,
                                                    const std::filesystem::path& templatesRoot,
                                                    const std::filesystem::path& sdkPrefix,
                                                    const std::filesystem::path& sdkSourceDirectory) {
    std::string validationError;
    if (!validateDisplayName(request.displayName, &validationError)) {
        return failure(validationError);
    }
    if (!IsValidIdentifier(request.identifier, &validationError)) {
        return failure(validationError);
    }
    if (!validateRendering(request.rendering, &validationError)) {
        return failure(validationError);
    }

    if (request.location.empty()) return failure("Project storage location is empty.");
    if (request.location.find('\0') != std::string::npos) {
        return failure("Project storage location contains NUL.");
    }
    const fs::path rawLocation(request.location);
    if (!rawLocation.is_absolute()) {
        return failure("Project storage location must be absolute.");
    }
    if (hasTraversalComponent(rawLocation)) {
        return failure("Project storage location must not contain '..' traversal components.");
    }

    std::error_code filesystemError;
    const fs::file_status rawLocationStatus = fs::symlink_status(rawLocation, filesystemError);
    if (!filesystemError && rawLocationStatus.type() != fs::file_type::not_found) {
        if (fs::is_symlink(rawLocationStatus)) {
            return failure("Project storage location must not be a symlink.");
        }
        if (!fs::is_directory(rawLocationStatus)) {
            return failure("Project storage location is not a directory.");
        }
    } else if (filesystemError && filesystemError != std::errc::no_such_file_or_directory) {
        return failure("Could not inspect project storage location: " + filesystemError.message());
    }

    const std::string canonicalLocationString = VirtualFileSystem::CanonicalizePath(rawLocation.string());
    if (canonicalLocationString.empty()) return failure("Project storage location is invalid.");
    const fs::path canonicalLocation(canonicalLocationString);
    if (isWithinOrEqual(sdkPrefix, canonicalLocation) || isWithinOrEqual(sdkSourceDirectory, canonicalLocation)) {
        return failure("Project storage location must remain outside the SDK source and installation tree.");
    }

    const fs::path destination = canonicalLocation / request.identifier;
    if (destination.parent_path() != canonicalLocation) {
        return failure("Project destination is not a direct child of the storage location.");
    }
    if (isWithinOrEqual(sdkPrefix, destination) || isWithinOrEqual(sdkSourceDirectory, destination)) {
        return failure("Project destination must remain outside the SDK source and installation tree.");
    }
    if (pathExistsOrIsSymlink(destination, filesystemError)) {
        return failure("Destination already exists: " + destination.string());
    }
    if (filesystemError) {
        return failure("Could not inspect project destination: " + filesystemError.message());
    }

    std::vector<ProjectTemplate> templates;
    std::string templateError;
    if (!LoadProjectTemplates(templatesRoot, templates, &templateError)) {
        return failure(templateError);
    }
    const ProjectTemplate* projectTemplate = findTemplate(templates, request.templateId);
    if (!projectTemplate) {
        return failure("Selected project template was not found: " + request.templateId);
    }
    if (isWithinOrEqual(projectTemplate->directory, destination)) {
        return failure("Project destination must not overlap template resources.");
    }

    if (rawLocationStatus.type() == fs::file_type::not_found) {
        if (!fs::create_directories(canonicalLocation, filesystemError) || filesystemError) {
            return failure("Could not create project storage location: " + filesystemError.message());
        }
    }
    if (!fs::is_directory(canonicalLocation, filesystemError) || filesystemError) {
        return failure("Project storage location is unavailable after preparation.");
    }

    fs::path temporary;
    const std::string temporaryPrefix = "." + request.identifier + ".create-";
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    for (int attempt = 0; attempt < 1000; ++attempt) {
        temporary = canonicalLocation / (temporaryPrefix + std::to_string(stamp) + "-" + std::to_string(attempt));
        if (!fs::create_directory(temporary, filesystemError)) {
            if (filesystemError == std::errc::file_exists) continue;
            if (filesystemError) {
                return failure("Could not create temporary project directory: " + filesystemError.message());
            }
            continue;
        }
        break;
    }
    if (temporary.empty() || !fs::is_directory(temporary, filesystemError)) {
        return failure("Could not allocate a unique temporary project directory.");
    }

    std::vector<fs::path> createdFiles;
    std::vector<fs::path> createdDirectories;
    createdDirectories.push_back(temporary);
    const auto cleanupAndFail = [&](const std::string& message) {
        cleanupTemporary(temporary, createdFiles, createdDirectories);
        return failure(message);
    };

    for (const auto& directory : projectTemplate->directories) {
        std::string pathError;
        if (!ValidateRelativeTemplatePath(directory, &pathError)) {
            return cleanupAndFail(pathError);
        }
        std::string directoryError;
        if (!ensureDirectoryWithinRoot(temporary, temporary / fs::path(directory),
                                       createdDirectories, directoryError)) {
            return cleanupAndFail(directoryError);
        }
    }

    const std::map<std::string, std::string> tokens = buildTokens(request, *projectTemplate);
    for (const auto& mapping : projectTemplate->files) {
        std::string pathError;
        if (!ValidateRelativeTemplatePath(mapping.source, &pathError)) return cleanupAndFail(pathError);
        if (!ValidateRelativeTemplatePath(mapping.output, &pathError)) return cleanupAndFail(pathError);
        const fs::path sourcePath = projectTemplate->directory / fs::path(mapping.source);
        const fs::path canonicalSource = fs::weakly_canonical(sourcePath, filesystemError);
        if (filesystemError ||
            !VirtualFileSystem::IsPathContained(projectTemplate->directory.string(), canonicalSource.string()) ||
            !fs::is_regular_file(canonicalSource, filesystemError) || filesystemError) {
            return cleanupAndFail("Template source file is missing or escapes the template directory: " + mapping.source);
        }
        std::ifstream sourceStream(canonicalSource, std::ios::binary);
        if (!sourceStream.is_open()) {
            return cleanupAndFail("Could not open template source: " + canonicalSource.string());
        }
        std::ostringstream sourceBytes;
        sourceBytes << sourceStream.rdbuf();
        if (sourceStream.bad()) {
            return cleanupAndFail("Could not read template source: " + canonicalSource.string());
        }
        std::string rendered;
        std::string renderError;
        if (!renderTemplateContent(sourceBytes.str(), tokens, rendered, renderError)) {
            return cleanupAndFail(renderError);
        }

        const fs::path outputPath = temporary / fs::path(mapping.output);
        if (!ensureDirectoryWithinRoot(temporary, outputPath.parent_path(),
                                       createdDirectories, pathError)) {
            return cleanupAndFail(pathError);
        }
        if (pathExistsOrIsSymlink(outputPath, filesystemError)) {
            return cleanupAndFail("Generated output would overwrite an existing path: " + mapping.output);
        }
        if (filesystemError) {
            return cleanupAndFail("Could not inspect generated output path: " + filesystemError.message());
        }
        createdFiles.push_back(outputPath);
        std::ofstream outputStream(outputPath, std::ios::binary | std::ios::trunc);
        if (!outputStream.is_open()) {
            return cleanupAndFail("Could not create generated file: " + outputPath.string());
        }
        if (!rendered.empty()) outputStream.write(rendered.data(), static_cast<std::streamsize>(rendered.size()));
        outputStream.flush();
        if (!outputStream) return cleanupAndFail("Could not write generated file: " + outputPath.string());
        outputStream.close();
    }

    const ProjectInspection generatedInspection = InspectProject(temporary.string());
    if (!generatedInspection.valid) {
        return cleanupAndFail("Generated project failed manifest inspection: " + generatedInspection.status);
    }

    if (pathExistsOrIsSymlink(destination, filesystemError)) {
        return cleanupAndFail("Destination already exists: " + destination.string());
    }
    if (filesystemError) {
        return cleanupAndFail("Could not inspect destination before publication: " + filesystemError.message());
    }
    fs::rename(temporary, destination, filesystemError);
    if (filesystemError) {
        return cleanupAndFail("Could not publish generated project: " + filesystemError.message());
    }

    ProjectGenerationResult result;
    result.success = true;
    result.projectRoot = destination.string();
    return result;
}

} // namespace SpectraLauncher

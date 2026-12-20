#pragma once
#include <string>
#include <filesystem>
#include "IO/VirtualFileSystem.hpp"

namespace Crescendo {
    class EnginePaths {
    public:
        // Set the active project root (e.g. from command line `-project`)
        static void SetProjectRoot(const std::string& root) {
            VirtualFileSystem::Get().SetProjectRoot(root);
        }

        static std::string GetProjectRoot() {
            return VirtualFileSystem::Get().GetProjectRoot();
        }

        // Directory Roots
        static std::string DataDir()     { return ProjectSubdir("data"); }
        static std::string TagsDir()     { return ProjectSubdir("tags"); }
        static std::string MapsDir()     { return ProjectSubdir("maps"); }
        static std::string ShadersDir() { return ProjectSubdir("shaders"); }

        // Resolvers
        static std::string ResolveData(const std::string& subpath) {
            return DataDir() + CleanLeadingSlash(subpath);
        }

        static std::string ResolveTag(const std::string& subpath) {
            return TagsDir() + CleanLeadingSlash(subpath);
        }

        static std::string ResolveMap(const std::string& subpath) {
            return MapsDir() + CleanLeadingSlash(subpath);
        }

        static std::string ResolveShader(const std::string& subpath) {
            return ShadersDir() + CleanLeadingSlash(subpath);
        }

    private:
        static std::string ProjectSubdir(const char* subdir) {
            const auto root = VirtualFileSystem::Get().GetProjectRoot();
            if (root.empty()) return {};
            return (std::filesystem::path(root) / subdir).generic_string() + "/";
        }

        static std::string CleanLeadingSlash(const std::string& path) {
            if (!path.empty() && (path.front() == '/' || path.front() == '\\')) {
                return path.substr(1);
            }
            return path;
        }
    };
}
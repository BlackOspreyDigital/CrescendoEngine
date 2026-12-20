#include "VirtualFileSystem.hpp"
#include <cstdlib>
#include <iostream>
#ifndef __EMSCRIPTEN__
#include <SDL2/SDL.h>
#endif

namespace {
    namespace fs = std::filesystem;
    constexpr std::string_view engineScheme = "engine://";

    fs::path absoluteEnvironmentPath(const char* name) {
        const auto* value = std::getenv(name);
        if (!value || !*value) return {};
        fs::path path(value);
        return path.is_absolute() ? path.lexically_normal() : fs::path{};
    }

    const fs::path& engineRoot() {
        static const fs::path root = [] {
            if (auto override = absoluteEnvironmentPath("CRESCENDO_ENGINE_ROOT"); !override.empty())
                return override;
#ifndef __EMSCRIPTEN__
            if (auto* base = SDL_GetBasePath()) {
                fs::path directory(base);
                SDL_free(base);
                if (directory.is_absolute()) return directory.lexically_normal();
            }
#endif
            return fs::path{};
        }();
        return root;
    }

    fs::path rootedPath(const fs::path& root, std::string_view name) {
        if (root.empty() || name.empty() || name.find_first_of("\\\\:") != std::string_view::npos ||
            name.find('\0') != std::string_view::npos) return {};
        const fs::path relative(name);
        if (relative.has_root_path() || !relative.has_filename()) return {};
        for (const auto& part : relative)
            if (part == "..") return {};
        const auto normalized = relative.lexically_normal();
        return normalized == "." ? fs::path{} : root / normalized;
    }

    fs::path prepareXdgFile(const char* variable, const char* fallback, std::string_view relativePath) {
        auto root = absoluteEnvironmentPath(variable);
        if (root.empty()) {
            root = absoluteEnvironmentPath("HOME");
            if (root.empty()) return {};
            root /= fallback;
        }
        auto path = rootedPath(root / "crescendo", relativePath);
        if (path.empty()) return {};
        std::error_code error;
        fs::create_directories(path.parent_path(), error);
        if (error) {
            std::cerr << "[VFS] Could not create " << path.parent_path() << ": " << error.message() << '\n';
            return {};
        }
        return path;
    }
}

std::filesystem::path VirtualFileSystem::ResolveEnginePath(std::string_view uri) {
    if (uri.substr(0, engineScheme.size()) != engineScheme) return {};
    return rootedPath(engineRoot(), uri.substr(engineScheme.size()));
}

std::filesystem::path VirtualFileSystem::PrepareUserFile(std::string_view relativePath) {
    return prepareXdgFile("XDG_CONFIG_HOME", ".config", relativePath);
}

std::filesystem::path VirtualFileSystem::PrepareCacheFile(std::string_view relativePath) {
    return prepareXdgFile("XDG_CACHE_HOME", ".cache", relativePath);
}

bool VirtualFileSystem::Mount(const std::string& pakPath) {
    std::lock_guard<std::mutex> lock(vfsMutex);
    
    pakStream.open(pakPath, std::ios::binary);
    if (!pakStream.is_open()) {
        std::cerr << "[VFS] Failed to open archive: " << pakPath << "\n";
        return false;
    }

    PakHeader header;
    pakStream.read(reinterpret_cast<char*>(&header), sizeof(PakHeader));

    if (header.magic[0] != 'C' || header.magic[1] != 'R' || 
        header.magic[2] != 'S' || header.magic[3] != 'C') {
        std::cerr << "[VFS] Invalid magic bytes in archive. Not a Crescendo pak.\n";
        pakStream.close();
        return false;
    }

    // Jump to File Allocation Table and read it
    pakStream.seekg(header.fatOffset);
    std::vector<FatEntry> entries(header.numEntries);
    pakStream.read(reinterpret_cast<char*>(entries.data()), header.numEntries * sizeof(FatEntry));

    // Populate hash map for O(1) lookups
    for (const auto& entry : entries) {
        fileLookup[entry.pathHash] = entry;
    }
    
    isMounted = true;
    std::cout << "[VFS] Mounted archive successfully. (" << header.numEntries << " files)\n";
    return true;
}

void VirtualFileSystem::SetProjectRoot(const std::string& path) {
    std::lock_guard<std::mutex> lock(vfsMutex);
    projectRoot = path;
}

std::optional<uint64_t> VirtualFileSystem::FileSize(const std::string& virtualPath) {
    const bool engine = virtualPath.compare(0, engineScheme.size(), engineScheme) == 0;
    std::lock_guard<std::mutex> lock(vfsMutex);
    if (!engine && isMounted) {
        const auto it = fileLookup.find(HashPath(virtualPath));
        if (it != fileLookup.end()) return it->second.size;
    }

    std::error_code error;
    const auto path = engine ? ResolveEnginePath(virtualPath) : fs::path(projectRoot) / virtualPath;
    auto size = std::filesystem::file_size(path, error);
    if (error && !engine && path != virtualPath) size = std::filesystem::file_size(virtualPath, error);
    if (error) return std::nullopt;
    return size;
}

std::vector<char> VirtualFileSystem::ReadFile(const std::string& virtualPath) {
    const bool engine = virtualPath.compare(0, engineScheme.size(), engineScheme) == 0;
    std::lock_guard<std::mutex> lock(vfsMutex);

    // Engine resources never use project archives or loose-file fallbacks.
    if (!engine && isMounted) {
        uint64_t hash = HashPath(virtualPath);
        auto it = fileLookup.find(hash);
        
        if (it != fileLookup.end()) {
            std::vector<char> buffer(it->second.size);
            pakStream.seekg(it->second.offset);
            pakStream.read(buffer.data(), it->second.size);
            return buffer;
        }
    }

    const auto physicalPath = engine ? ResolveEnginePath(virtualPath) : fs::path(projectRoot) / virtualPath;
    std::ifstream file(physicalPath, std::ios::ate | std::ios::binary);
    if (!file.is_open() && !engine && physicalPath != virtualPath)
        file.open(virtualPath, std::ios::ate | std::ios::binary);
    if (!file.is_open()) {
        std::cerr << "[VFS] Could not open " << virtualPath << " at " << physicalPath << '\n';
        return {};
    }

    const auto size = static_cast<std::streamoff>(file.tellg());
    if (size <= 0) return {};
    std::vector<char> buffer(static_cast<size_t>(size));
    file.seekg(0);
    if (!file.read(buffer.data(), size)) return {};
    return buffer;
}
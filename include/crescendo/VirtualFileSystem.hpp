#pragma once
#include <crescendo/VFSFormat.hpp>
#include <string>
#include <string_view>
#include <filesystem>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <fstream>
#include <mutex>
#include <optional>
#include <cstddef>

class VirtualFileSystem {
public:
    enum class Namespace {
        Invalid,
        Engine,
        Project,
        User,
        Cache,
        Package,
        LegacyBare
    };

    enum class Access {
        Read,
        Write
    };

    // Logical identity and resolved location are deliberately separate.
    // resourceId is a canonical namespace URI; physicalPath is only the
    // resolved filesystem destination for this host.
    struct ResolvedResource {
        Namespace ns = Namespace::Invalid;
        std::string resourceId;
        std::string logicalPath;
        std::filesystem::path physicalPath;
        bool archiveBacked = false;
        bool explicitNamespace = false;

        explicit operator bool() const { return ns != Namespace::Invalid; }
    };

    struct DirectoryEntry {
        std::string resourceId;
        std::filesystem::path physicalPath;
        bool isDirectory = false;
    };

private:
    mutable std::ifstream pakStream;
    std::unordered_map<uint64_t, FatEntry> fileLookup;
    mutable std::mutex vfsMutex; // Prevents thread collisions when seeking/reading the file

    bool isMounted = false;
    std::string mountedProjectRoot;
    std::string projectRoot; // Canonical absolute active project root, or empty when neutral.
    uint64_t projectGeneration = 0;

    VirtualFileSystem() = default;
    ~VirtualFileSystem() { if (pakStream.is_open()) pakStream.close(); }

    ResolvedResource resolveLocked(std::string_view uri, Access access, bool prepareWriteParent) const;
    void clearArchiveLocked();

public:
    // Global access point
    static VirtualFileSystem& Get() {
        static VirtualFileSystem instance;
        return instance;
    }

    // Delete copy/move constructors
    VirtualFileSystem(const VirtualFileSystem&) = delete;
    VirtualFileSystem& operator=(const VirtualFileSystem&) = delete;

    // Active project root. Passing an empty path explicitly clears the active project.
    // The root is stored as one canonical absolute path; it defaults to no project.
    void SetProjectRoot(const std::string& path);
    void ClearProjectRoot() { SetProjectRoot({}); }
    bool HasProject() const;
    std::string GetProjectRoot() const;
    uint64_t ProjectGeneration() const;

    // Namespace/path helpers. Explicit namespaces are always constrained to their
    // designated roots; bare relative paths remain legacy project references.
    static std::string CanonicalizePath(std::string_view path);
    static std::string CanonicalizeProjectRoot(std::string_view path);
    static std::string DiscoverProjectRootForScene(std::string_view scenePath);
    static bool IsPathContained(std::string_view root, std::string_view candidate);

    // Canonical logical identity (e.g. project://assets/foo.png) and a cache key
    // that also carries project context and an optional interpretation suffix.
    std::string ResourceIdentity(std::string_view uri) const;
    std::string CacheIdentity(std::string_view uri, std::string_view interpretation = {}) const;
    // Normalize a project resource reference (project://..., legacy bare relative,
    // or an absolute path inside the active project) into a canonical project:// URI.
    // Rejects paths outside the project, traversal escapes, and non-project namespaces.
    std::string CanonicalProjectReference(std::string_view reference, std::string* error = nullptr) const;
    // Resolve a project reference against an arbitrary candidate root without changing
    // the active VFS project context. Used by read-only project preflight.
    static ResolvedResource ResolveProjectReferenceForRoot(
        std::string_view projectRoot, std::string_view reference, std::string* error = nullptr);

    ResolvedResource Resolve(std::string_view uri, Access access = Access::Read,
        bool prepareWriteParent = false) const;
    std::filesystem::path ResolveReadPath(std::string_view uri) const;
    std::filesystem::path ResolveWritePath(std::string_view uri) const;
    std::filesystem::path PrepareWriteFile(std::string_view uri) const;
    bool Exists(std::string_view uri) const;
    bool WriteFile(std::string_view uri, const void* data, std::size_t size) const;
    std::vector<DirectoryEntry> ListDirectory(std::string_view uri, bool recursive = false,
        std::string* error = nullptr) const;
    // Explicit external-file operation: only absolute paths are accepted; no project/cwd fallback.
    static std::filesystem::path ResolveExternalPath(std::string_view path, bool prepareParent = false);

    // Engine resources are rooted beside the executable, never in the project or cwd.
    static std::filesystem::path ResolveEnginePath(std::string_view uri);
    // Prepare the parent directory for a writable file in the XDG application directory.
    static std::filesystem::path PrepareUserFile(std::string_view relativePath);
    static std::filesystem::path PrepareCacheFile(std::string_view relativePath);

    // Archive lifecycle. Mount is explicit and is bound to the active project.
    // Package:// resolves only from a mounted archive; failed replacement leaves
    // no stale stream or lookup state.
    bool Mount(const std::string& pakPath);
    void Unmount();
    void ClearArchive() { Unmount(); }
    std::optional<uint64_t> FileSize(const std::string& virtualPath);
    std::vector<char> ReadFile(const std::string& virtualPath);
    bool IsMounted() const;
};

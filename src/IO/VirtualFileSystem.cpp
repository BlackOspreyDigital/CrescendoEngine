#include "VirtualFileSystem.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <system_error>
#include <utility>
#ifndef __EMSCRIPTEN__
#include <SDL2/SDL.h>
#endif

namespace {
    namespace fs = std::filesystem;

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

    fs::path canonicalRootPath(const fs::path& path) {
        if (path.empty()) return {};
        std::error_code error;
        const auto absolute = path.is_absolute() ? path : fs::absolute(path, error);
        if (error) return {};
        const auto normalized = absolute.lexically_normal();
        const auto canonical = fs::weakly_canonical(normalized, error);
        return error ? normalized : canonical;
    }

    fs::path xdgAppRoot(const char* variable, const char* fallback) {
        auto root = absoluteEnvironmentPath(variable);
        if (root.empty()) {
            root = absoluteEnvironmentPath("HOME");
            if (root.empty()) return {};
            root /= fallback;
        }
        return canonicalRootPath(root / "crescendo");
    }

    bool pathWithin(const fs::path& root, const fs::path& candidate) {
        if (root.empty() || candidate.empty()) return false;
        const auto relative = candidate.lexically_relative(root);
        if (relative.empty()) return candidate == root;
        if (relative.has_root_path() || relative.is_absolute()) return false;
        return relative != ".." && *relative.begin() != "..";
    }

    bool normalizeRelative(std::string_view raw, std::string& out) {
        if (raw.empty() || raw.find('\0') != std::string_view::npos ||
            raw.find('\\') != std::string_view::npos || raw.find(':') != std::string_view::npos)
            return false;
        const fs::path path{std::string(raw)};
        if (path.is_absolute() || path.has_root_path()) return false;
        const auto normalized = path.lexically_normal();
        if (normalized.empty() || normalized == "." || !normalized.has_filename()) return false;
        for (const auto& part : normalized) {
            if (part == ".." || part == ".") return false;
        }
        out = normalized.generic_string();
        return !out.empty();
    }

    bool resolveUnderRoot(const fs::path& root, const std::string& relative, bool createParent,
                          fs::path& out) {
        const auto canonicalRoot = canonicalRootPath(root);
        if (canonicalRoot.empty()) return false;
        const fs::path candidate = canonicalRoot / fs::path(relative);
        std::error_code error;
        auto resolved = fs::weakly_canonical(candidate, error);
        if (error) return false;
        if (!pathWithin(canonicalRoot, resolved)) return false;
        if (createParent) {
            std::error_code createError;
            fs::create_directories(resolved.parent_path(), createError);
            if (createError && createError != std::errc::file_exists) return false;
            resolved = fs::weakly_canonical(resolved, error);
            if (error || !pathWithin(canonicalRoot, resolved)) return false;
        }
        out = resolved;
        return true;
    }

    bool readPhysicalFile(const fs::path& path, std::vector<char>& out, bool& opened) {
        opened = false;
        std::ifstream file(path, std::ios::ate | std::ios::binary);
        if (!file.is_open()) return false;
        opened = true;
        const auto size = static_cast<std::streamoff>(file.tellg());
        if (size <= 0) return size == 0;
        out.resize(static_cast<size_t>(size));
        file.seekg(0);
        return static_cast<bool>(file.read(out.data(), size));
    }

    fs::path prepareXdgFile(const char* variable, const char* fallback, std::string_view relativePath) {
        std::string relative;
        if (!normalizeRelative(relativePath, relative)) return {};
        const auto root = xdgAppRoot(variable, fallback);
        if (root.empty()) return {};
        fs::path path;
        if (!resolveUnderRoot(root, relative, false, path)) {
            std::cerr << "[VFS] Refusing resource outside user root: " << relativePath << '\n';
            return {};
        }
        std::error_code error;
        fs::create_directories(path.parent_path(), error);
        if (error && error != std::errc::file_exists) {
            std::cerr << "[VFS] Could not create " << path.parent_path() << ": " << error.message() << '\n';
            return {};
        }
        if (!resolveUnderRoot(root, relative, true, path)) {
            std::cerr << "[VFS] Refusing resource outside user root: " << relativePath << '\n';
            return {};
        }
        return path;
    }
}

void VirtualFileSystem::clearArchiveLocked() {
    if (pakStream.is_open()) pakStream.close();
    pakStream.clear();
    fileLookup.clear();
    isMounted = false;
    mountedProjectRoot.clear();
}

void VirtualFileSystem::SetProjectRoot(const std::string& path) {
    std::lock_guard<std::mutex> lock(vfsMutex);
    if (path.empty()) {
        clearArchiveLocked();
        projectRoot.clear();
        ++projectGeneration;
        return;
    }
    const std::string canonical = CanonicalizeProjectRoot(path);
    if (canonical.empty()) {
        std::cerr << "[VFS] Ignoring invalid project root: " << path << '\n';
        clearArchiveLocked();
        projectRoot.clear();
        ++projectGeneration;
        return;
    }
    if (canonical != projectRoot) clearArchiveLocked();
    projectRoot = canonical;
    ++projectGeneration;
}

bool VirtualFileSystem::HasProject() const {
    std::lock_guard<std::mutex> lock(vfsMutex);
    return !projectRoot.empty();
}

std::string VirtualFileSystem::GetProjectRoot() const {
    std::lock_guard<std::mutex> lock(vfsMutex);
    return projectRoot;
}

uint64_t VirtualFileSystem::ProjectGeneration() const {
    std::lock_guard<std::mutex> lock(vfsMutex);
    return projectGeneration;
}

std::string VirtualFileSystem::CanonicalizePath(std::string_view path) {
    if (path.empty()) return {};
    const fs::path input{std::string(path)};
    return canonicalRootPath(input).generic_string();
}

std::string VirtualFileSystem::CanonicalizeProjectRoot(std::string_view path) {
    return CanonicalizePath(path);
}

std::string VirtualFileSystem::DiscoverProjectRootForScene(std::string_view scenePath) {
    if (scenePath.empty()) return {};
    const fs::path canonical = canonicalRootPath(fs::path{std::string(scenePath)});
    if (canonical.empty()) return {};
    const fs::path start = canonical.has_filename() ? canonical.parent_path() : canonical;
    fs::path current = start;
    for (;;) {
        std::error_code error;
        if (fs::is_regular_file(current / "project.crescendo", error)) return current.generic_string();
        if (current == current.root_path()) break;
        const fs::path parent = current.parent_path();
        if (parent == current) break;
        current = parent;
    }
    return start.generic_string();
}

bool VirtualFileSystem::IsPathContained(std::string_view root, std::string_view candidate) {
    if (root.empty() || candidate.empty()) return false;
    const auto canonicalRoot = canonicalRootPath(fs::path{std::string(root)});
    const auto canonicalCandidate = canonicalRootPath(fs::path{std::string(candidate)});
    if (canonicalRoot.empty() || canonicalCandidate.empty()) return false;
    return pathWithin(canonicalRoot, canonicalCandidate);
}

std::string VirtualFileSystem::ResourceIdentity(std::string_view uri) const {
    if (uri.empty() || uri.find('\0') != std::string_view::npos) return {};
    const auto schemePos = uri.find("://");
    if (schemePos != std::string_view::npos) {
        const auto scheme = uri.substr(0, schemePos);
        const auto rest = uri.substr(schemePos + 3);
        std::string logical;
        if (!normalizeRelative(rest, logical)) return {};
        if (scheme == "engine") return "engine://" + logical;
        if (scheme == "project") return "project://" + logical;
        if (scheme == "user") return "user://" + logical;
        if (scheme == "cache") return "cache://" + logical;
        if (scheme == "package") return "package://" + logical;
        return {};
    }
    const fs::path raw{std::string(uri)};
    if (raw.is_absolute() || raw.has_root_path()) {
        std::error_code error;
        const fs::path absolute = fs::absolute(raw, error);
        if (error) return {};
        return "legacy-bare://" + absolute.lexically_normal().generic_string();
    }
    std::string logical;
    if (!normalizeRelative(uri, logical)) return {};
    std::lock_guard<std::mutex> lock(vfsMutex);
    return projectRoot.empty() ? "legacy-bare://" + logical : "project://" + logical;
}

VirtualFileSystem::ResolvedResource VirtualFileSystem::ResolveProjectReferenceForRoot(
    std::string_view candidateRoot, std::string_view reference, std::string* error) {
    auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return ResolvedResource{};
    };
    if (reference.empty()) return fail("Empty project reference.");
    const std::string canonicalRoot = CanonicalizeProjectRoot(candidateRoot);
    if (canonicalRoot.empty()) return fail("No candidate project root for project reference.");
    const fs::path root(canonicalRoot);

    std::string logical;
    const auto schemePos = reference.find("://");
    if (schemePos != std::string_view::npos) {
        const auto scheme = reference.substr(0, schemePos);
        if (scheme != "project") return fail("Reference must use project:// or be project-relative.");
        if (!normalizeRelative(reference.substr(schemePos + 3), logical))
            return fail("Invalid project:// reference.");
    } else {
        std::string normalizedInput(reference);
        std::replace(normalizedInput.begin(), normalizedInput.end(), '\\', '/');
        const fs::path raw(normalizedInput);
        if (raw.is_absolute() || raw.has_root_path()) {
            const fs::path canonical = canonicalRootPath(raw);
            if (canonical.empty() || !pathWithin(root, canonical))
                return fail("Absolute path is outside the candidate project root.");
            const fs::path relative = canonical.lexically_relative(root);
            if (relative.empty() || relative == "." || relative.has_root_path() ||
                relative.is_absolute() || !normalizeRelative(relative.generic_string(), logical))
                return fail("Absolute path does not name a project resource.");
        } else if (!normalizeRelative(normalizedInput, logical)) {
            return fail("Invalid project-relative reference.");
        }
    }

    fs::path physical;
    if (!resolveUnderRoot(root, logical, false, physical))
        return fail("Project reference escapes the candidate project root.");
    ResolvedResource result;
    result.ns = Namespace::Project;
    result.resourceId = "project://" + logical;
    result.logicalPath = logical;
    result.physicalPath = physical;
    result.explicitNamespace = true;
    if (error) error->clear();
    return result;
}

std::string VirtualFileSystem::CanonicalProjectReference(std::string_view reference, std::string* error) const {
    auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return std::string{};
    };
    if (reference.empty()) return fail("Empty project reference.");
    std::lock_guard<std::mutex> lock(vfsMutex);
    if (projectRoot.empty()) return fail("No active project for project reference.");
    const auto resolved = ResolveProjectReferenceForRoot(projectRoot, reference, error);
    return resolved ? resolved.resourceId : std::string{};
}

std::string VirtualFileSystem::CacheIdentity(std::string_view uri, std::string_view interpretation) const {
    const auto identity = ResourceIdentity(uri);
    if (identity.empty()) return {};
    std::lock_guard<std::mutex> lock(vfsMutex);
    std::string key;
    if (identity.rfind("project://", 0) == 0 || identity.rfind("legacy-bare://", 0) == 0 ||
        identity.rfind("package://", 0) == 0) {
        key = "project:" + std::to_string(projectGeneration);
    } else {
        key = "global";
    }
    key += "|";
    key += identity;
    if (!interpretation.empty()) {
        key += "|";
        key += std::string(interpretation);
    }
    return key;
}

VirtualFileSystem::ResolvedResource VirtualFileSystem::resolveLocked(std::string_view uri, Access access,
    bool prepareWriteParent) const {
    ResolvedResource result;
    if (uri.empty() || uri.find('\0') != std::string_view::npos) return result;

    const auto schemePos = uri.find("://");
    if (schemePos != std::string_view::npos) {
        const auto scheme = uri.substr(0, schemePos);
        const auto rest = uri.substr(schemePos + 3);
        Namespace ns = Namespace::Invalid;
        if (scheme == "engine") ns = Namespace::Engine;
        else if (scheme == "project") ns = Namespace::Project;
        else if (scheme == "user") ns = Namespace::User;
        else if (scheme == "cache") ns = Namespace::Cache;
        else if (scheme == "package") ns = Namespace::Package;
        else {
            std::cerr << "[VFS] Unknown resource namespace in '" << uri << "'\n";
            return result;
        }
        std::string logical;
        if (!normalizeRelative(rest, logical)) {
            std::cerr << "[VFS] Invalid resource path: " << uri << '\n';
            return result;
        }
        result.ns = ns;
        result.explicitNamespace = true;
        result.logicalPath = logical;
        fs::path physical;
        switch (ns) {
            case Namespace::Engine:
                if (!resolveUnderRoot(engineRoot(), logical, false, physical)) return {};
                result.resourceId = "engine://" + logical;
                result.physicalPath = physical;
                return result;
            case Namespace::Project:
                if (projectRoot.empty()) {
                    std::cerr << "[VFS] project:// resource requested with no active project: " << uri << '\n';
                    return {};
                }
                if (!resolveUnderRoot(projectRoot, logical, access == Access::Write && prepareWriteParent, physical))
                    return {};
                result.resourceId = "project://" + logical;
                result.physicalPath = physical;
                return result;
            case Namespace::User:
                if (!resolveUnderRoot(xdgAppRoot("XDG_CONFIG_HOME", ".config"), logical,
                        access == Access::Write && prepareWriteParent, physical)) return {};
                result.resourceId = "user://" + logical;
                result.physicalPath = physical;
                return result;
            case Namespace::Cache:
                if (!resolveUnderRoot(xdgAppRoot("XDG_CACHE_HOME", ".cache"), logical,
                        access == Access::Write && prepareWriteParent, physical)) return {};
                result.resourceId = "cache://" + logical;
                result.physicalPath = physical;
                return result;
            case Namespace::Package:
                if (access == Access::Write) {
                    std::cerr << "[VFS] package:// is read-only: " << uri << '\n';
                    return {};
                }
                if (!isMounted) return {};
                result.resourceId = "package://" + logical;
                result.archiveBacked = true;
                return result;
            default:
                return {};
        }
    }

    // Bare paths are legacy project references. Bare absolute paths are explicit
    // external-file operations; bare relative paths never fall back to the cwd.
    result.ns = Namespace::LegacyBare;
    const fs::path raw{std::string(uri)};
    if (raw.is_absolute() || raw.has_root_path()) {
        if (access == Access::Write) {
            std::cerr << "[VFS] Refusing legacy absolute write: " << uri << '\n';
            return {};
        }
        std::error_code error;
        const auto absolute = fs::absolute(raw, error);
        if (error) return {};
        result.physicalPath = absolute.lexically_normal();
        result.logicalPath = result.physicalPath.generic_string();
        result.resourceId = "legacy-bare://" + result.logicalPath;
        return result;
    }

    std::string logical;
    if (!normalizeRelative(uri, logical)) {
        std::cerr << "[VFS] Invalid bare resource path: " << uri << '\n';
        return {};
    }
    result.logicalPath = logical;
    if (!projectRoot.empty()) {
        fs::path physical;
        if (!resolveUnderRoot(projectRoot, logical, access == Access::Write && prepareWriteParent, physical))
            return {};
        result.physicalPath = physical;
        result.resourceId = "project://" + logical;
        return result;
    }

    // No active project: reject bare relative references rather than using the cwd.
    if (access == Access::Write) {
        std::cerr << "[VFS] No active project for bare write '" << uri << "'\n";
    } else {
        std::cerr << "[VFS] Bare project reference with no active project: " << uri << '\n';
    }
    return result;
}

VirtualFileSystem::ResolvedResource VirtualFileSystem::Resolve(std::string_view uri, Access access,
    bool prepareWriteParent) const {
    std::lock_guard<std::mutex> lock(vfsMutex);
    return resolveLocked(uri, access, prepareWriteParent);
}

std::filesystem::path VirtualFileSystem::ResolveReadPath(std::string_view uri) const {
    std::lock_guard<std::mutex> lock(vfsMutex);
    auto resolved = resolveLocked(uri, Access::Read, false);
    if (!resolved || resolved.archiveBacked) return {};
    return resolved.physicalPath;
}

std::filesystem::path VirtualFileSystem::ResolveWritePath(std::string_view uri) const {
    std::lock_guard<std::mutex> lock(vfsMutex);
    auto resolved = resolveLocked(uri, Access::Write, false);
    return resolved ? resolved.physicalPath : fs::path{};
}

std::filesystem::path VirtualFileSystem::PrepareWriteFile(std::string_view uri) const {
    std::lock_guard<std::mutex> lock(vfsMutex);
    auto resolved = resolveLocked(uri, Access::Write, true);
    return resolved ? resolved.physicalPath : fs::path{};
}

std::vector<VirtualFileSystem::DirectoryEntry> VirtualFileSystem::ListDirectory(
    std::string_view uri, bool recursive, std::string* error) const {
    auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return std::vector<DirectoryEntry>{};
    };
    std::vector<DirectoryEntry> entries;
    std::lock_guard<std::mutex> lock(vfsMutex);
    auto resolved = resolveLocked(uri, Access::Read, false);
    if (!resolved || resolved.archiveBacked) return fail("Directory is not available through VFS.");
    if (resolved.ns == Namespace::Package) return fail("Package directory listing is not supported.");

    fs::path root;
    if (resolved.ns == Namespace::Project ||
        (resolved.ns == Namespace::LegacyBare && !projectRoot.empty())) {
        root = canonicalRootPath(projectRoot);
    } else if (resolved.ns == Namespace::Engine) {
        root = canonicalRootPath(engineRoot());
    } else if (resolved.ns == Namespace::User) {
        root = xdgAppRoot("XDG_CONFIG_HOME", ".config");
    } else if (resolved.ns == Namespace::Cache) {
        root = xdgAppRoot("XDG_CACHE_HOME", ".cache");
    } else {
        return fail("Explicit external directories require an external-file operation.");
    }
    if (root.empty()) return fail("VFS root is not available.");

    const auto directory = canonicalRootPath(resolved.physicalPath);
    if (directory.empty() || !pathWithin(root, directory))
        return fail("Directory escapes its VFS root.");
    std::error_code errorCode;
    if (!fs::exists(directory, errorCode)) {
        if (error) error->clear();
        return {};
    }
    if (!fs::is_directory(directory, errorCode))
        return fail("VFS path is not a directory.");

    const auto schemeEnd = resolved.resourceId.find("://");
    const std::string scheme = schemeEnd == std::string::npos
        ? std::string("project") : resolved.resourceId.substr(0, schemeEnd);
    auto addEntry = [&](const fs::directory_entry& entry) {
        std::error_code entryError;
        const auto canonicalEntry = fs::weakly_canonical(entry.path(), entryError);
        if (entryError || !pathWithin(root, canonicalEntry)) return;
        const auto relative = canonicalEntry.lexically_relative(root);
        if (relative.empty() || relative == "." || relative.has_root_path() || relative.is_absolute())
            return;
        DirectoryEntry listed;
        listed.resourceId = scheme + "://" + relative.generic_string();
        listed.physicalPath = canonicalEntry;
        listed.isDirectory = fs::is_directory(canonicalEntry, entryError) && !entryError;
        entries.push_back(std::move(listed));
    };

    std::error_code iterError;
    if (recursive) {
        for (fs::recursive_directory_iterator it(directory,
                 fs::directory_options::skip_permission_denied, iterError), end;
             !iterError && it != end; it.increment(iterError)) {
            addEntry(*it);
        }
    } else {
        for (fs::directory_iterator it(directory,
                 fs::directory_options::skip_permission_denied, iterError), end;
             !iterError && it != end; it.increment(iterError)) {
            addEntry(*it);
        }
    }
    if (iterError) return fail(iterError.message());
    std::sort(entries.begin(), entries.end(), [](const DirectoryEntry& a, const DirectoryEntry& b) {
        return a.resourceId < b.resourceId;
    });
    if (error) error->clear();
    return entries;
}

std::filesystem::path VirtualFileSystem::ResolveExternalPath(std::string_view path, bool prepareParent) {
    if (path.empty()) return {};
    const fs::path raw{std::string(path)};
    if (!raw.is_absolute() && !raw.has_root_path()) return {};
    auto canonical = canonicalRootPath(raw);
    if (canonical.empty()) return {};
    if (prepareParent) {
        std::error_code error;
        fs::create_directories(canonical.parent_path(), error);
        if (error && error != std::errc::file_exists) return {};
        canonical = canonicalRootPath(canonical);
        if (canonical.empty()) return {};
    }
    return canonical;
}

bool VirtualFileSystem::Exists(std::string_view uri) const {
    std::lock_guard<std::mutex> lock(vfsMutex);
    auto resolved = resolveLocked(uri, Access::Read, false);
    if (!resolved) return false;
    if (isMounted && (resolved.ns == Namespace::Project || resolved.ns == Namespace::LegacyBare ||
                      resolved.ns == Namespace::Package)) {
        auto it = fileLookup.find(HashPath(resolved.logicalPath));
        if (it != fileLookup.end()) return true;
        if (resolved.ns == Namespace::Package) return false;
    }
    if (resolved.ns == Namespace::Package) return false;
    std::error_code error;
    return fs::exists(resolved.physicalPath, error);
}

bool VirtualFileSystem::WriteFile(std::string_view uri, const void* data, std::size_t size) const {
    fs::path path;
    {
        std::lock_guard<std::mutex> lock(vfsMutex);
        auto resolved = resolveLocked(uri, Access::Write, true);
        if (!resolved) return false;
        path = resolved.physicalPath;
    }
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        std::cerr << "[VFS] Could not open for write: " << path << '\n';
        return false;
    }
    if (size && !file.write(static_cast<const char*>(data), static_cast<std::streamsize>(size)))
        return false;
    return true;
}

std::filesystem::path VirtualFileSystem::ResolveEnginePath(std::string_view uri) {
    if (uri.substr(0, std::string_view("engine://").size()) != "engine://") return {};
    std::string logical;
    if (!normalizeRelative(uri.substr(std::string_view("engine://").size()), logical)) return {};
    fs::path resolved;
    return resolveUnderRoot(engineRoot(), logical, false, resolved) ? resolved : fs::path{};
}

std::filesystem::path VirtualFileSystem::PrepareUserFile(std::string_view relativePath) {
    return prepareXdgFile("XDG_CONFIG_HOME", ".config", relativePath);
}

std::filesystem::path VirtualFileSystem::PrepareCacheFile(std::string_view relativePath) {
    return prepareXdgFile("XDG_CACHE_HOME", ".cache", relativePath);
}

bool VirtualFileSystem::Mount(const std::string& pakPath) {
    std::lock_guard<std::mutex> lock(vfsMutex);
    clearArchiveLocked();
    if (projectRoot.empty()) {
        std::cerr << "[VFS] Cannot mount an archive without an active project\n";
        return false;
    }
    fs::path archivePath(pakPath);
    if (archivePath.is_relative()) {
        std::string relative;
        if (!normalizeRelative(pakPath, relative) ||
            !resolveUnderRoot(projectRoot, relative, false, archivePath)) {
            std::cerr << "[VFS] Archive path is outside the active project: " << pakPath << '\n';
            return false;
        }
    }
    std::error_code sizeError;
    const auto archiveSize = fs::file_size(archivePath, sizeError);
    if (sizeError) {
        std::cerr << "[VFS] Failed to open archive: " << pakPath << '\n';
        return false;
    }
    std::ifstream candidate(archivePath, std::ios::binary);
    if (!candidate.is_open()) {
        std::cerr << "[VFS] Failed to open archive: " << pakPath << '\n';
        return false;
    }
    PakHeader header{};
    candidate.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!candidate) return false;
    if (header.magic[0] != 'C' || header.magic[1] != 'R' || header.magic[2] != 'S' ||
        header.magic[3] != 'C' || header.fatOffset > archiveSize ||
        header.numEntries > 1000000) {
        std::cerr << "[VFS] Invalid archive header: " << archivePath << '\n';
        return false;
    }
    const uint64_t entriesBytes = uint64_t(header.numEntries) * sizeof(FatEntry);
    if (entriesBytes > archiveSize - header.fatOffset) {
        std::cerr << "[VFS] Invalid archive FAT: " << archivePath << '\n';
        return false;
    }
    std::vector<FatEntry> entries(header.numEntries);
    candidate.seekg(static_cast<std::streamoff>(header.fatOffset));
    if (entriesBytes) {
        candidate.read(reinterpret_cast<char*>(entries.data()), static_cast<std::streamsize>(entriesBytes));
        if (!candidate) return false;
    }
    std::unordered_map<uint64_t, FatEntry> lookup;
    lookup.reserve(entries.size());
    for (const auto& entry : entries) lookup[entry.pathHash] = entry;
    pakStream = std::move(candidate);
    fileLookup = std::move(lookup);
    isMounted = true;
    mountedProjectRoot = projectRoot;
    std::cout << "[VFS] Mounted archive successfully. (" << header.numEntries << " files)\n";
    return true;
}

void VirtualFileSystem::Unmount() {
    std::lock_guard<std::mutex> lock(vfsMutex);
    clearArchiveLocked();
}

std::optional<uint64_t> VirtualFileSystem::FileSize(const std::string& virtualPath) {
    std::lock_guard<std::mutex> lock(vfsMutex);
    auto resolved = resolveLocked(virtualPath, Access::Read, false);
    if (!resolved) return std::nullopt;
    if (isMounted && (resolved.ns == Namespace::Project || resolved.ns == Namespace::LegacyBare ||
                      resolved.ns == Namespace::Package)) {
        auto it = fileLookup.find(HashPath(resolved.logicalPath));
        if (it != fileLookup.end()) return it->second.size;
        if (resolved.ns == Namespace::Package) return std::nullopt;
    }
    if (resolved.ns == Namespace::Package) return std::nullopt;
    std::error_code error;
    const auto size = fs::file_size(resolved.physicalPath, error);
    if (!error) return size;
    return std::nullopt;
}

std::vector<char> VirtualFileSystem::ReadFile(const std::string& virtualPath) {
    std::lock_guard<std::mutex> lock(vfsMutex);
    auto resolved = resolveLocked(virtualPath, Access::Read, false);
    if (!resolved) return {};

    if (isMounted && (resolved.ns == Namespace::Project || resolved.ns == Namespace::LegacyBare ||
                      resolved.ns == Namespace::Package)) {
        auto it = fileLookup.find(HashPath(resolved.logicalPath));
        if (it != fileLookup.end()) {
            std::vector<char> buffer(static_cast<size_t>(it->second.size));
            pakStream.clear();
            pakStream.seekg(static_cast<std::streamoff>(it->second.offset));
            if (it->second.size == 0 || pakStream.read(buffer.data(), static_cast<std::streamsize>(it->second.size)))
                return buffer;
            std::cerr << "[VFS] Failed to read archive entry: " << virtualPath << '\n';
            return {};
        }
        if (resolved.ns == Namespace::Package) return {};
    }
    if (resolved.ns == Namespace::Package) return {};

    bool opened = false;
    std::vector<char> bytes;
    if (readPhysicalFile(resolved.physicalPath, bytes, opened)) return bytes;
    std::cerr << "[VFS] Could not open " << virtualPath << " at " << resolved.physicalPath << '\n';
    return {};
}

bool VirtualFileSystem::IsMounted() const {
    std::lock_guard<std::mutex> lock(vfsMutex);
    return isMounted;
}

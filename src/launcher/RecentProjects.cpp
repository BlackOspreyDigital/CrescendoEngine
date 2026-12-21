#include "RecentProjects.hpp"

#include <crescendo/VirtualFileSystem.hpp>
#include "deps/toml.hpp"

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace SpectraLauncher {
namespace {
namespace fs = std::filesystem;

int64_t CurrentUnixTime() {
    return static_cast<int64_t>(std::time(nullptr));
}
}

std::string RecentProjectStore::CanonicalAbsolutePath(const std::string& path) {
    if (path.empty()) return {};
    fs::path raw(path);
    if (!raw.is_absolute()) return {};
    return VirtualFileSystem::CanonicalizeProjectRoot(path);
}

void RecentProjectStore::Load() {
    entries_.clear();
    lastError_.clear();

    const auto resolved = VirtualFileSystem::Get().Resolve(fileUri, VirtualFileSystem::Access::Read, false);
    if (!resolved) return;

    std::error_code error;
    if (!fs::is_regular_file(resolved.physicalPath, error)) return;

    toml::table root;
    try {
        root = toml::parse_file(resolved.physicalPath.string());
    } catch (const toml::parse_error&) {
        lastError_ = "Recent-project metadata is malformed; starting with an empty list.";
        return;
    } catch (const std::exception&) {
        lastError_ = "Could not read recent-project metadata; starting with an empty list.";
        return;
    }

    const int64_t version = root["schema_version"].value_or<int64_t>(0);
    if (version != 1) {
        lastError_ = "Unsupported recent-project metadata schema; starting with an empty list.";
        return;
    }

    const auto* projects = root["projects"].as_array();
    if (!projects) return;

    std::unordered_map<std::string, RecentProjectEntry> deduplicated;
    for (const auto& node : *projects) {
        const auto* table = node.as_table();
        if (!table) continue;
        const std::string rawPath = (*table)["path"].value_or(std::string{});
        const std::string canonicalPath = CanonicalAbsolutePath(rawPath);
        if (canonicalPath.empty()) continue;

        RecentProjectEntry entry;
        entry.path = canonicalPath;
        entry.name = (*table)["name"].value_or(std::string{});
        entry.startupScene = (*table)["startup_scene"].value_or(std::string{});
        entry.lastOpenedUnix = (*table)["last_opened_unix"].value_or<int64_t>(0);
        entry.pinned = (*table)["pinned"].value_or(false);

        auto existing = deduplicated.find(canonicalPath);
        if (existing == deduplicated.end()) {
            deduplicated.emplace(canonicalPath, std::move(entry));
        } else {
            const bool pinned = existing->second.pinned || entry.pinned;
            if (entry.lastOpenedUnix >= existing->second.lastOpenedUnix) {
                entry.pinned = pinned;
                existing->second = std::move(entry);
            } else {
                existing->second.pinned = pinned;
            }
        }
    }

    entries_.reserve(deduplicated.size());
    for (auto& item : deduplicated) entries_.push_back(std::move(item.second));
    Normalize();
    RefreshAll();
}

bool RecentProjectStore::Save() {
    lastError_.clear();
    const auto resolved = VirtualFileSystem::Get().Resolve(
        fileUri, VirtualFileSystem::Access::Write, true);
    if (!resolved) {
        lastError_ = "Could not resolve user:// recent-project metadata path.";
        return false;
    }

    toml::array projects;
    for (const auto& entry : entries_) {
        toml::table table;
        table.insert("path", entry.path);
        table.insert("name", entry.name);
        table.insert("startup_scene", entry.startupScene);
        table.insert("last_opened_unix", entry.lastOpenedUnix);
        table.insert("pinned", entry.pinned);
        projects.push_back(std::move(table));
    }
    toml::table root;
    root.insert("schema_version", int64_t{1});
    root.insert("projects", std::move(projects));

    std::ostringstream output;
    output << root << '\n';
    const std::string bytes = output.str();

    const fs::path target = resolved.physicalPath;
    fs::path temporary = target;
    temporary += ".tmp";

    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        lastError_ = "Could not open recent-project metadata for writing.";
        return false;
    }
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    file.flush();
    if (!file) {
        file.close();
        std::error_code removeError;
        fs::remove(temporary, removeError);
        lastError_ = "Could not write recent-project metadata.";
        return false;
    }
    file.close();

    std::error_code renameError;
    fs::rename(temporary, target, renameError);
    if (renameError) {
        std::error_code removeError;
        fs::remove(temporary, removeError);
        lastError_ = "Could not replace recent-project metadata atomically.";
        return false;
    }
    return true;
}

bool RecentProjectStore::MarkOpened(const std::string& projectRoot,
                                    const ProjectInspection& inspection,
                                    int64_t nowUnix) {
    const std::string canonical = CanonicalAbsolutePath(projectRoot);
    if (canonical.empty()) {
        lastError_ = "Project path must be absolute.";
        return false;
    }

    RecentProjectEntry updated;
    updated.path = canonical;
    updated.name = inspection.name.empty() ? fs::path(canonical).filename().string() : inspection.name;
    updated.startupScene = inspection.startupScene;
    updated.lastOpenedUnix = nowUnix > 0 ? nowUnix : CurrentUnixTime();
    updated.inspection = inspection;

    auto found = std::find_if(entries_.begin(), entries_.end(),
        [&](const RecentProjectEntry& entry) { return entry.path == canonical; });
    if (found != entries_.end()) {
        updated.pinned = found->pinned;
        *found = std::move(updated);
    } else {
        entries_.push_back(std::move(updated));
    }
    Normalize();
    return Save();
}

bool RecentProjectStore::TogglePin(const std::string& projectRoot) {
    const std::string canonical = CanonicalAbsolutePath(projectRoot);
    if (canonical.empty()) return false;
    auto found = std::find_if(entries_.begin(), entries_.end(),
        [&](const RecentProjectEntry& entry) { return entry.path == canonical; });
    if (found == entries_.end()) return false;
    found->pinned = !found->pinned;
    Normalize();
    return Save();
}

bool RecentProjectStore::Remove(const std::string& projectRoot) {
    const std::string canonical = CanonicalAbsolutePath(projectRoot);
    if (canonical.empty()) return false;
    const auto newEnd = std::remove_if(entries_.begin(), entries_.end(),
        [&](const RecentProjectEntry& entry) { return entry.path == canonical; });
    if (newEnd == entries_.end()) return false;
    entries_.erase(newEnd, entries_.end());
    Normalize();
    return Save();
}

bool RecentProjectStore::RefreshEntry(const std::string& projectRoot) {
    const std::string canonical = CanonicalAbsolutePath(projectRoot);
    if (canonical.empty()) return false;
    auto found = std::find_if(entries_.begin(), entries_.end(),
        [&](const RecentProjectEntry& entry) { return entry.path == canonical; });
    if (found == entries_.end()) return false;
    found->inspection = InspectProject(found->path);
    if (found->inspection.valid) {
        if (!found->inspection.name.empty()) found->name = found->inspection.name;
        found->startupScene = found->inspection.startupScene;
    }
    return true;
}

void RecentProjectStore::RefreshAll() {
    for (auto& entry : entries_) {
        entry.inspection = InspectProject(entry.path);
        if (entry.inspection.valid) {
            if (!entry.inspection.name.empty()) entry.name = entry.inspection.name;
            entry.startupScene = entry.inspection.startupScene;
        }
    }
}

void RecentProjectStore::Normalize() {
    std::sort(entries_.begin(), entries_.end(), [](const RecentProjectEntry& left,
                                                    const RecentProjectEntry& right) {
        if (left.pinned != right.pinned) return left.pinned > right.pinned;
        if (left.lastOpenedUnix != right.lastOpenedUnix) return left.lastOpenedUnix > right.lastOpenedUnix;
        return left.path < right.path;
    });

    std::vector<RecentProjectEntry> kept;
    kept.reserve(entries_.size());
    size_t unpinned = 0;
    for (auto& entry : entries_) {
        if (entry.pinned || unpinned < maxUnpinnedEntries) {
            if (!entry.pinned) ++unpinned;
            kept.push_back(std::move(entry));
        }
    }
    entries_ = std::move(kept);
}

std::string RecentProjectStore::DefaultBrowseDirectory() const {
    for (const auto& entry : entries_) {
        if (entry.inspection.valid) return entry.path;
    }
    return {};
}

} // namespace SpectraLauncher

#pragma once

#include "ProjectManifest.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace SpectraLauncher {

struct RecentProjectEntry {
    std::string path;
    std::string name;
    std::string startupScene;
    int64_t lastOpenedUnix = 0;
    bool pinned = false;
    ProjectInspection inspection;
};

class RecentProjectStore {
public:
    static constexpr size_t maxUnpinnedEntries = 30;
    static constexpr const char* fileUri = "user://spectra/recent-projects.toml";

    void Load();
    bool Save();

    bool MarkOpened(const std::string& projectRoot, const ProjectInspection& inspection,
                    int64_t nowUnix = 0);
    bool TogglePin(const std::string& projectRoot);
    bool Remove(const std::string& projectRoot);
    bool RefreshEntry(const std::string& projectRoot);
    void RefreshAll();
    void Normalize();

    const std::vector<RecentProjectEntry>& Entries() const { return entries_; }
    const std::string& LastError() const { return lastError_; }
    std::string DefaultBrowseDirectory() const;

private:
    static std::string CanonicalAbsolutePath(const std::string& path);
    std::vector<RecentProjectEntry> entries_;
    std::string lastError_;
};

} // namespace SpectraLauncher

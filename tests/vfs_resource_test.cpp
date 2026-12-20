#include <crescendo/VirtualFileSystem.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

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

    std::string read_text(const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }

    std::string read_vfs(const std::string& uri) {
        const auto bytes = VirtualFileSystem::Get().ReadFile(uri);
        return std::string(bytes.begin(), bytes.end());
    }

    void write_file(const fs::path& path, const std::string& text) {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << text;
    }

    void write_pak(const fs::path& path, const std::vector<std::pair<std::string, std::string>>& entries) {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        PakHeader header{};
        header.magic[0] = 'C';
        header.magic[1] = 'R';
        header.magic[2] = 'S';
        header.magic[3] = 'C';
        header.version = 1;
        header.numEntries = static_cast<uint32_t>(entries.size());

        std::vector<FatEntry> fat;
        fat.reserve(entries.size());
        std::vector<std::string> payload;
        uint64_t cursor = sizeof(PakHeader);
        for (const auto& [name, data] : entries) {
            fat.push_back(FatEntry{HashPath(name), cursor, static_cast<uint64_t>(data.size())});
            payload.push_back(data);
            cursor += data.size();
        }
        header.fatOffset = cursor;
        out.write(reinterpret_cast<const char*>(&header), sizeof(header));
        for (const auto& data : payload)
            out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.write(reinterpret_cast<const char*>(fat.data()), static_cast<std::streamsize>(fat.size() * sizeof(FatEntry)));
    }

    struct TemporaryTree {
        fs::path root;
        fs::path originalCwd;

        TemporaryTree() : originalCwd(fs::current_path()) {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            root = fs::temp_directory_path() / ("crescendo-vfs-test-" + std::to_string(stamp));
            std::error_code error;
            fs::remove_all(root, error);
            fs::create_directories(root);
        }

        ~TemporaryTree() {
            std::error_code error;
            fs::current_path(originalCwd, error);
            fs::remove_all(root, error);
        }
    };
}

int main() {
    TemporaryTree fixture;
    const fs::path& base = fixture.root;
    const fs::path projectA = base / "projectA";
    const fs::path projectB = base / "projectB";
    const fs::path outside = base / "outside";
    const fs::path cwd = base / "cwd";
    const fs::path configHome = base / "config";
    const fs::path cacheHome = base / "cache";
    const fs::path engineRoot = base / "engine";

    write_file(projectA / "assets/shared.txt", "A");
    write_file(projectB / "assets/shared.txt", "B");
    write_file(cwd / "assets/shared.txt", "CWD");
    write_file(cwd / "assets/cwd_only.txt", "CWD_ONLY");
    write_file(cwd / "legacy.txt", "LEGACY_CWD");
    write_file(projectA / "tags/materials/Test.material.json", "{}");
    write_file(projectA / "tags/objects/tag.json", "{\"value\":1}");
    write_file(projectA / "tags/audio/preset.json", "{}");
    write_file(outside / "secret.txt", "OUTSIDE");
    write_file(engineRoot / "conf/engine.txt", "ENGINE");
    fs::create_directories(configHome / "crescendo");
    fs::create_directories(cacheHome / "crescendo");
    fs::create_directory_symlink(outside, projectA / "link_out");
    fs::create_directory_symlink(outside, projectB / "link_out");
    fs::create_directory_symlink(outside, configHome / "crescendo" / "link_out");
    fs::create_directory_symlink(outside, cacheHome / "crescendo" / "link_out");
    fs::current_path(cwd);

    setenv("XDG_CONFIG_HOME", configHome.c_str(), 1);
    setenv("XDG_CACHE_HOME", cacheHome.c_str(), 1);
    setenv("CRESCENDO_ENGINE_ROOT", engineRoot.c_str(), 1);
    auto& vfs = VirtualFileSystem::Get();

    expect(!vfs.HasProject(), "no active project initially");
    expect(vfs.GetProjectRoot().empty(), "no active project root is explicit empty");
    expect(vfs.ReadFile("project://assets/shared.txt").empty(), "project:// fails without active project");
    expect(vfs.CanonicalProjectReference("project://assets/shared.txt").empty(),
           "canonical project reference requires active project");

    vfs.SetProjectRoot(projectA.string());
    expect(vfs.CanonicalProjectReference("project://assets/models/../shared.txt") == "project://assets/shared.txt",
           "canonical project reference normalizes explicit project URI");
    expect(vfs.CanonicalProjectReference("assets/models/../shared.txt") == "project://assets/shared.txt",
           "canonical project reference normalizes bare path");
    expect(vfs.CanonicalProjectReference((projectA / "assets/shared.txt").string()) == "project://assets/shared.txt",
           "absolute in-project path canonicalizes to project URI");
    expect(vfs.CanonicalProjectReference((outside / "secret.txt").string()).empty(),
           "absolute path outside project rejected by canonical reference");
    expect(vfs.CanonicalProjectReference("project://../outside/secret.txt").empty(),
           "canonical reference rejects traversal escape");
    expect(vfs.CanonicalProjectReference("assets\\shared.txt") == "project://assets/shared.txt",
           "canonical reference normalizes legacy separators");
    expect(vfs.CanonicalProjectReference("engine://conf/engine.txt").empty(),
           "canonical project reference rejects other namespaces");
    std::string candidateError;
    const auto candidateReference = VirtualFileSystem::ResolveProjectReferenceForRoot(
        projectB.string(), "project://assets/shared.txt", &candidateError);
    expect(candidateReference && candidateReference.resourceId == "project://assets/shared.txt" &&
               candidateReference.physicalPath == fs::weakly_canonical(projectB / "assets/shared.txt"),
           "candidate project reference resolves without changing active VFS");
    expect(vfs.GetProjectRoot() == fs::canonical(projectA).generic_string(),
           "candidate project reference leaves active project unchanged");
    expect(VirtualFileSystem::ResolveProjectReferenceForRoot(
               projectB.string(), "project://../outside/secret.txt").resourceId.empty(),
           "candidate project reference rejects traversal escape");
    expect(VirtualFileSystem::ResolveProjectReferenceForRoot(
               projectB.string(), "engine://assets/shared.txt").resourceId.empty(),
           "candidate project reference rejects non-project namespace");
    expect(VirtualFileSystem::ResolveProjectReferenceForRoot(
               projectB.string(), "link_out/secret.txt").resourceId.empty(),
           "candidate project reference rejects symlink escape");
    expect(vfs.HasProject(), "project A active");
    expect(fs::path(vfs.GetProjectRoot()).is_absolute(), "project root canonical absolute");
    std::string listError;
    const auto tagEntries = vfs.ListDirectory("project://tags", true, &listError);
    expect(listError.empty() && tagEntries.size() == 6, "recursive project tag listing finds assets");
    bool foundTag = false;
    bool foundTagDirectory = false;
    for (const auto& entry : tagEntries) {
        if (entry.resourceId == "project://tags/objects/tag.json" && !entry.isDirectory) foundTag = true;
        if (entry.resourceId == "project://tags/objects" && entry.isDirectory) foundTagDirectory = true;
    }
    expect(foundTag, "tag listing returns canonical project resource IDs");
    expect(foundTagDirectory, "tag listing reports directories");
    const auto materialEntries = vfs.ListDirectory("project://tags/materials", false, &listError);
    expect(listError.empty() && materialEntries.size() == 1 &&
           materialEntries.front().resourceId == "project://tags/materials/Test.material.json",
           "material directory listing uses VFS");
    expect(vfs.WriteFile("project://tags/objects/tag.json", "{\"value\":2}", 11), "tag write through project VFS");
    expect(read_vfs("project://tags/objects/tag.json") == "{\"value\":2}", "tag read through project VFS");
    expect(read_vfs("project://assets/shared.txt") == "A", "project:// reads project A");
    expect(read_vfs("assets/shared.txt") == "A", "bare project-relative reads project A");
    expect(read_vfs("project://assets/cwd_only.txt").empty(), "explicit project:// never falls back to cwd");
    expect(read_vfs("assets/cwd_only.txt").empty(), "bare project-relative path never falls back to cwd");
    expect(!vfs.Exists("assets/cwd_only.txt"), "missing project resource does not resolve from cwd");
    const auto resolvedCwdOnly = vfs.ResolveReadPath("assets/cwd_only.txt");
    expect(!resolvedCwdOnly.empty() && resolvedCwdOnly != fs::weakly_canonical(cwd / "assets/cwd_only.txt"),
           "bare project resolution stays under project root");
    expect(VirtualFileSystem::ResolveExternalPath("relative.txt").empty(),
           "explicit external path rejects relative cwd path");
    expect(VirtualFileSystem::ResolveExternalPath((projectA / "assets/shared.txt").generic_string()) ==
           fs::weakly_canonical(projectA / "assets/shared.txt"),
           "explicit external path canonicalizes absolute path");
    const auto resolved = vfs.Resolve("project://assets/shared.txt");
    expect(resolved.resourceId == "project://assets/shared.txt", "resource id is canonical logical URI");
    expect(resolved.physicalPath.generic_string() != resolved.resourceId, "resolved physical path differs from resource id");
    const auto cacheA = vfs.CacheIdentity("project://assets/shared.txt", "#srgb");
    expect(cacheA != resolved.resourceId && cacheA.find("#srgb") != std::string::npos,
           "cache identity includes project context and interpretation");
    expect(read_vfs("project://assets/models/../shared.txt") == "A", "in-project traversal normalizes");
    expect(read_vfs("project://../outside/secret.txt").empty(), "project:// rejects traversal escape");
    expect(read_vfs("project://" + (outside / "secret.txt").generic_string()).empty(),
           "project:// rejects absolute path");
    expect(read_vfs("project://link_out/secret.txt").empty(), "project:// rejects symlink escape");
    expect(vfs.Exists("project://newdir/file.txt") == false, "nonexistent project write destination absent");
    expect(vfs.WriteFile("project://newdir/file.txt", "NEW", 3), "write creates nonexistent project destination");
    expect(read_text(projectA / "newdir/file.txt") == "NEW", "project write landed inside project root");
    expect(!vfs.WriteFile("project://link_out/new.txt", "X", 1), "write rejects symlink escape");
    expect(!vfs.WriteFile("project://../escape.txt", "X", 1), "write rejects project traversal escape");
    expect(vfs.WriteFile("project://nested/sub.txt", "X", 1), "project default write works");

    vfs.SetProjectRoot(projectB.string());
    expect(read_vfs("project://assets/shared.txt") == "B", "project B shares relative name but different content");
    expect(read_vfs("assets/shared.txt") == "B", "bare path follows switched project B");
    const auto cacheB = vfs.CacheIdentity("project://assets/shared.txt", "#srgb");
    expect(cacheA != cacheB, "cache identity changes across project contexts");

    expect(vfs.WriteFile("user://settings/test.txt", "USER", 4), "user:// write");
    expect(read_vfs("user://settings/test.txt") == "USER", "user:// read");
    expect(vfs.WriteFile("cache://preview/test.txt", "CACHE", 5), "cache:// write");
    expect(read_vfs("cache://preview/test.txt") == "CACHE", "cache:// read");
    expect(!vfs.WriteFile("user://link_out/secret.txt", "X", 1), "user:// rejects symlink escape");
    expect(!vfs.WriteFile("cache://link_out/secret.txt", "X", 1), "cache:// rejects symlink escape");
    expect(vfs.ReadFile("user://../escape").empty(), "user:// rejects traversal escape");
    expect(vfs.ReadFile("unknown://file").empty(), "unknown namespace rejected");

    vfs.SetProjectRoot("");
    expect(!vfs.HasProject(), "cleared project root explicit");
    expect(vfs.GetProjectRoot().empty(), "cleared project root returns empty");
    expect(vfs.ReadFile("project://assets/shared.txt").empty(), "no active project explicit namespace fails");
    expect(read_vfs("legacy.txt").empty(), "no active project bare path cannot resolve from cwd");
    expect(read_vfs("assets/shared.txt").empty(), "no active project bare relative path cannot resolve from cwd");
    expect(!vfs.Exists("legacy.txt"), "no active project bare existence check fails");

    vfs.SetProjectRoot(projectA.string());
    expect(read_vfs("engine://conf/engine.txt") == "ENGINE", "engine:// reads relocated engine root");
    expect(read_vfs("engine://../outside.txt").empty(), "engine:// rejects traversal escape");
    expect(read_vfs("engine://" + (outside / "secret.txt").generic_string()).empty(),
           "engine:// rejects absolute path");

    const fs::path pakA = projectA / "maps/a.pak";
    const fs::path pakB = projectA / "maps/b.pak";
    write_pak(pakA, {{"data/a.txt", "PAK_A"}});
    write_pak(pakB, {{"data/a.txt", "PAK_B"}});
    expect(vfs.Mount(pakA.string()), "mount archive A");
    expect(vfs.IsMounted(), "archive A mounted");
    expect(read_vfs("package://data/a.txt") == "PAK_A", "package:// reads archive A");
    expect(vfs.FileSize("package://data/a.txt") == 5, "package:// file size archive A");
    expect(vfs.Mount(pakB.string()), "replace archive B");
    expect(read_vfs("package://data/a.txt") == "PAK_B", "package:// reads replacement archive B");
    expect(!vfs.Mount((base / "missing.pak").string()), "failed mount rejected");
    expect(!vfs.IsMounted(), "failed mount leaves no mounted state");
    expect(read_vfs("package://data/a.txt").empty(), "failed mount leaves no stale lookup");
    expect(vfs.Mount(pakA.string()), "mount archive A again");
    vfs.Unmount();
    expect(!vfs.IsMounted(), "unmount clears archive");
    vfs.Unmount();
    expect(!vfs.IsMounted(), "unmount is idempotent");
    expect(vfs.Mount(pakA.string()), "mount before project switch");
    vfs.SetProjectRoot(projectB.string());
    expect(!vfs.IsMounted(), "project switch unmounts archive");

    std::cout << (failures == 0 ? "All VFS resource tests passed.\n" : "VFS resource tests failed.\n");
    return failures == 0 ? 0 : 1;
}

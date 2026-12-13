#include "../IO/VFSFormat.hpp"
#include "deps/json/json.hpp"
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <spawn.h>
#include <stdexcept>
#include <string>
#include <system_error>
#include <sys/wait.h>
#include <unordered_set>
#include <utility>
#include <vector>

extern char** environ;

namespace fs = std::filesystem;

namespace {
    enum class Codec { Uastc, Etc1s, Rgba8 };

    struct TextureRecipe {
        fs::path source;
        fs::path output;
        Codec codec;
        bool srgb;
    };

    std::vector<TextureRecipe> readTextureRecipes(const fs::path& project) {
        const auto manifest = project / "texture-cook.json";
        if (!fs::exists(manifest)) return {};
        std::ifstream input(manifest);
        const auto recipes = nlohmann::json::parse(input);
        if (!recipes.is_object()) throw std::runtime_error("texture-cook.json must map source paths to recipes");

        std::vector<TextureRecipe> result;
        for (const auto& [name, recipe] : recipes.items()) {
            const fs::path source(name);
            if (source.empty() || *source.begin() != "data" || source.lexically_normal() != source ||
                name.find('\\') != std::string::npos || !fs::is_regular_file(project / source)) {
                throw std::runtime_error("Texture source must be an existing project-relative data/ file: " + name);
            }
            const auto ext = source.extension();
            if (ext != ".png" && ext != ".jpg" && ext != ".jpeg") {
                throw std::runtime_error("Expected a PNG or JPEG texture source: " + name);
            }
            if (!recipe.is_object() || !recipe.contains("role") ||
                recipe.size() != size_t{1} + recipe.contains("codec")) {
                throw std::runtime_error("Expected a role and optional codec for " + name);
            }
            const auto role = recipe.at("role").get<std::string>();
            if (role != "albedo" && role != "data") {
                throw std::runtime_error("Expected albedo or data role for " + name);
            }
            const auto codec = recipe.value("codec", std::string("uastc"));
            Codec selected;
            if (codec == "uastc") selected = Codec::Uastc;
            else if (codec == "etc1s" && role == "albedo") selected = Codec::Etc1s;
            else if (codec == "rgba8") selected = Codec::Rgba8;
            else throw std::runtime_error("Unsupported codec for " + name + ": " + codec +
                " (use uastc, rgba8, or etc1s for albedo only)");

            auto output = source;
            output.replace_extension(".ktx2");
            result.push_back({source, std::move(output), selected, role == "albedo"});
        }
        return result;
    }

    void cookTexture(const fs::path& project, const TextureRecipe& recipe, const fs::path& output) {
        // Use Khronos' color-aware mip generation and preserve RGB normal-map layout.
        std::vector<std::string> args = {"ktx", "create", "--format",
            recipe.srgb ? "R8G8B8A8_SRGB" : "R8G8B8A8_UNORM", "--assign-tf",
            recipe.srgb ? "srgb" : "linear", "--generate-mipmap", "--mipmap-wrap", "wrap"};
        switch (recipe.codec) {
            case Codec::Uastc:
                args.insert(args.end(), {"--encode", "uastc", "--uastc-quality", "3", "--zstd", "9"});
                break;
            case Codec::Etc1s:
                args.insert(args.end(), {"--encode", "basis-lz", "--qlevel", "255", "--clevel", "4"});
                break;
            case Codec::Rgba8:
                break;
        }
        args.push_back((project / recipe.source).string());
        args.push_back(output.string());

        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (auto& arg : args) argv.push_back(arg.data());
        argv.push_back(nullptr);

        pid_t child;
        const int error = posix_spawnp(&child, argv[0], nullptr, nullptr, argv.data(), environ);
        if (error) throw std::system_error(error, std::generic_category(), "Could not run the Khronos ktx CLI");
        int status;
        while (waitpid(child, &status, 0) < 0) {
            if (errno != EINTR) throw std::system_error(errno, std::generic_category(), "Waiting for ktx create");
        }
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || fs::file_size(output) == 0) {
            throw std::runtime_error("KTX2 cooking failed for " + recipe.source.generic_string());
        }
    }

    struct PackWorkspace {
        fs::path path;

        explicit PackWorkspace(const fs::path& maps) {
            auto pattern = (maps / ".pack-XXXXXX").string();
            if (!mkdtemp(pattern.data())) {
                throw std::system_error(errno, std::generic_category(), "Creating pack workspace");
            }
            path = std::move(pattern);
        }

        ~PackWorkspace() {
            std::error_code error;
            fs::remove_all(path, error);
        }
    };

    void packProject(const fs::path& project) {
        const auto recipes = readTextureRecipes(project);
        const auto maps = project / "maps";
        fs::create_directories(maps);
        const PackWorkspace workspace(maps);
        const auto archive = workspace.path / "data.pak";
        std::ofstream out(archive, std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        PakHeader header = {{'C','R','S','C'}, 1, 0, 0};
        out.write(reinterpret_cast<const char*>(&header), sizeof(header));

        std::vector<FatEntry> fat;
        std::unordered_set<uint64_t> paths;
        const auto pack = [&](const fs::path& file, const std::string& name) {
            const auto hash = HashPath(name);
            if (!paths.insert(hash).second) throw std::runtime_error("Duplicate PAK path or hash: " + name);
            const auto offset = static_cast<uint64_t>(out.tellp());
            const auto size = fs::file_size(file);
            std::ifstream input(file, std::ios::binary);
            if (!input) throw std::runtime_error("Cannot read " + file.string());
            if (size) out << input.rdbuf();
            if (static_cast<uint64_t>(out.tellp()) - offset != size) {
                throw std::runtime_error("Incomplete archive write for " + name);
            }
            fat.push_back({hash, offset, size});
            std::cout << "Packed: " << name << '\n';
        };

        for (const auto* folder : {"data", "tags"}) {
            const auto dir = project / folder;
            if (!fs::is_directory(dir)) continue;
            for (const auto& entry : fs::recursive_directory_iterator(dir)) {
                if (entry.is_regular_file()) {
                    pack(entry.path(), entry.path().lexically_relative(project).generic_string());
                }
            }
        }

        const auto cooked = workspace.path / "cooked.ktx2";
        for (const auto& recipe : recipes) {
            const auto name = recipe.output.generic_string();
            if (paths.count(HashPath(name))) throw std::runtime_error("Cooked texture conflicts with PAK path: " + name);
            cookTexture(project, recipe, cooked);
            pack(cooked, name);
            fs::remove(cooked);
        }

        if (fat.size() > std::numeric_limits<uint32_t>::max()) throw std::runtime_error("Too many PAK entries");
        header.fatOffset = static_cast<uint64_t>(out.tellp());
        header.numEntries = static_cast<uint32_t>(fat.size());
        if (!fat.empty()) out.write(reinterpret_cast<const char*>(fat.data()), fat.size() * sizeof(FatEntry));
        out.seekp(0);
        out.write(reinterpret_cast<const char*>(&header), sizeof(header));
        out.close();

        const auto destination = maps / "data.pak";
        fs::rename(archive, destination);
        std::cout << "Packed " << header.numEntries << " files into " << destination << '\n';
    }
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: CrescendoPacker <project_root>\n";
        return 1;
    }

    try {
        // Keep trailing slashes out of the root used for lexical PAK paths.
        auto project = fs::absolute(argv[1]).lexically_normal();
        if (project != project.root_path() && !project.has_filename()) project = project.parent_path();
        if (!fs::is_directory(project)) throw std::runtime_error("Project directory does not exist: " + project.string());
        packProject(project);
    } catch (const std::exception& error) {
        std::cerr << "[Packer] " << error.what() << '\n';
        return 1;
    }
    return 0;
}

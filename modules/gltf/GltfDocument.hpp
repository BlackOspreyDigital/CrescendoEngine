#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace tinygltf {
struct Image;
class Model;
}

namespace Crescendo::Gltf {

using ImageLoader = bool (*)(tinygltf::Image*, int, std::string*, std::string*, int, int,
    const unsigned char*, int, void*);
using DocumentValidator = bool (*)(std::string_view, bool, std::string&);

// A nonzero byte budget bounds the total VFS input, including sidecars.
bool LoadDocument(tinygltf::Model& model, const std::string& path, bool binary, ImageLoader imageLoader,
    std::string& error, std::string& warnings, std::size_t byteBudget = 0, DocumentValidator validate = nullptr);

} // namespace Crescendo::Gltf

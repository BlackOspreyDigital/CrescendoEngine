#define TINYGLTF_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION

#ifdef __EMSCRIPTEN__
    // RenderingServer.cpp is stripped from the Web build, so we MUST define stb_image here!
    #define STB_IMAGE_IMPLEMENTATION
#endif
// In Desktop builds, RenderingServer.cpp defines STB_IMAGE_IMPLEMENTATION to avoid duplicate symbols.

#include "AssetLoader.hpp"
#include "GltfDocument.hpp"
#include <crescendo/VirtualFileSystem.hpp>
#include "servers/physics/PhysicsServer.hpp"
#include "scene/components/TransformComponent.hpp"
#include "scene/components/MeshRendererComponent.hpp"
#include "tiny_gltf.h"
#include "deps/xatlas.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <utility>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/matrix_decompose.hpp>

// --- PLATFORM RENDERER INCLUDES ---
#ifdef __EMSCRIPTEN__
    #include "servers/rendering/Webgpu/WebGPURenderer.hpp"
#else
    #include "servers/rendering/RenderingServer.hpp"
#endif

namespace Crescendo {
    namespace {
        const tinygltf::Value& materialExtension(const tinygltf::Material& material, const char* name) {
            const auto it = material.extensions.find(name);
            static const tinygltf::Value empty;
            return it == material.extensions.end() ? empty : it->second;
        }

        const tinygltf::Value& property(const tinygltf::Value& object, const char* name) {
            static const tinygltf::Value empty;
            return object.IsObject() ? object.Get(name) : empty;
        }

        float materialFactor(const tinygltf::Value& object, const char* name, float fallback) {
            if (!object.Has(name) || !object.Get(name).IsNumber()) return fallback;
            return static_cast<float>(object.Get(name).GetNumberAsDouble());
        }

        int materialIndex(const tinygltf::Value& object, const char* name, int fallback = -1) {
            return object.Has(name) && object.Get(name).IsInt() ? object.Get(name).Get<int>() : fallback;
        }

        const tinygltf::Light* pointLightForNode(const tinygltf::Model& model, const tinygltf::Node& node) {
            if (node.light < 0) return nullptr;
            if (static_cast<size_t>(node.light) >= model.lights.size()) {
                std::cerr << "[GLTF] Invalid light reference on node " << node.name << '\n';
                return nullptr;
            }

            const auto& light = model.lights[node.light];
            if (light.type != "point") {
                std::cerr << "[GLTF] Skipping unsupported " << light.type << " light on node " << node.name << '\n';
                return nullptr;
            }
            return &light;
        }

        void applyPointLight(CBaseEntity& entity, const tinygltf::Node& node, const tinygltf::Light& light) {
            entity.targetName = node.name.empty() ? light.name : node.name;
            if (light.color.size() == 3) {
                entity.albedoColor = glm::vec3(light.color[0], light.color[1], light.color[2]);
            }
            // Preserve authored intensity numerically; native attenuation is not photometric.
            entity.emission = static_cast<float>(light.intensity);
            // Node scale affects position, not the light's range. Use the editor's
            // default finite radius when glTF does not specify a cutoff.
            entity.scale = glm::vec3(light.range > 0.0 ? static_cast<float>(light.range) : 15.0f, 1.0f, 1.0f);
        }

        void applyMaterialFactors(CBaseEntity& entity, const tinygltf::Material& material) {
            const auto& pbr = material.pbrMetallicRoughness;
            const auto& factor = pbr.baseColorFactor;
            using AlphaMode = CBaseEntity::AlphaMode;
            entity.alphaMode = material.alphaMode == "MASK" ? AlphaMode::Mask :
                material.alphaMode == "BLEND" ? AlphaMode::Blend : AlphaMode::Opaque;
            entity.alphaCutoff = static_cast<float>(material.alphaCutoff);
            entity.doubleSided = material.doubleSided;
            entity.gltfOptics = true;
            entity.roughness = static_cast<float>(pbr.roughnessFactor);
            entity.metallic = static_cast<float>(pbr.metallicFactor);
            if (factor.size() == 4) {
                entity.albedoColor = glm::vec3(factor[0], factor[1], factor[2]);
                if (entity.alphaMode != AlphaMode::Opaque) entity.alpha = static_cast<float>(factor[3]);
            }

            if (material.emissiveFactor.size() == 3) {
                const float strength = materialFactor(materialExtension(material, "KHR_materials_emissive_strength"),
                    "emissiveStrength", 1.0f);
                entity.emissiveRadiance = strength * glm::vec3(material.emissiveFactor[0],
                    material.emissiveFactor[1], material.emissiveFactor[2]);
            }

            const auto& trans = materialExtension(material, "KHR_materials_transmission");
            const auto& volume = materialExtension(material, "KHR_materials_volume");
            const auto& ior = materialExtension(material, "KHR_materials_ior");
            entity.transmission = materialFactor(trans, "transmissionFactor", 0.0f);
            entity.thickness = materialFactor(volume, "thicknessFactor", 0.0f);
            entity.attenuationDistance = materialFactor(volume, "attenuationDistance", 0.0f);
            entity.ior = materialFactor(ior, "ior", 1.5f);
            const auto& color = property(volume, "attenuationColor");
            if (color.IsArray() && color.ArrayLen() == 3 &&
                color.Get(0).IsNumber() && color.Get(1).IsNumber() && color.Get(2).IsNumber()) {
                entity.attenuationColor = glm::vec3(color.Get(0).GetNumberAsDouble(),
                    color.Get(1).GetNumberAsDouble(), color.Get(2).GetNumberAsDouble());
            }

            entity.materialUV1 = (pbr.baseColorTexture.texCoord == 1 ? 1u : 0u) |
                (materialIndex(property(trans, "transmissionTexture"), "texCoord") == 1 ? 2u : 0u) |
                (materialIndex(property(volume, "thicknessTexture"), "texCoord") == 1 ? 4u : 0u) |
                (material.normalTexture.texCoord == 1 ? 8u : 0u) |
                (pbr.metallicRoughnessTexture.texCoord == 1 ? 16u : 0u) |
                (material.occlusionTexture.texCoord == 1 ? 32u : 0u) |
                (material.emissiveTexture.texCoord == 1 ? 64u : 0u);
        }
    }

    static std::string normalizePath(const std::string& path) {
        std::string s = path;
        for (char &c : s) if (c == '\\') c = '/';
        return s;
    }

    static std::string canonicalProjectPath(const std::string& path, std::string* error = nullptr) {
        if (path.empty()) return {};
        return VirtualFileSystem::Get().CanonicalProjectReference(path, error);
    }

    static std::string assetCacheKey(const std::string& path, std::string_view interpretation = {}) {
        const auto normalized = normalizePath(path);
        const auto identity = VirtualFileSystem::Get().CacheIdentity(normalized, interpretation);
        return identity.empty() ? normalized : identity;
    }

    static std::string meshCacheKey(const std::string& modelKey, int mesh, int primitive) {
        return modelKey + "_mesh_" + std::to_string(mesh) + "_" + std::to_string(primitive);
    }

    static std::string decodeUri(const std::string& uri) {
        std::string result;
        for (size_t i = 0; i < uri.length(); i++) {
            if (uri[i] == '%' && i + 2 < uri.length()) {
                std::string hex = uri.substr(i + 1, 2);
                char c = static_cast<char>(std::strtol(hex.c_str(), nullptr, 16));
                result += c;
                i += 2;
            } else if (uri[i] == '+') result += ' ';
            else result += uri[i];
        }
        return result;
    }

#ifdef __EMSCRIPTEN__
    static int loadWebBaseColor(WebGPURenderer& backend, const tinygltf::Model& model, int texIndex,
        const std::string& baseDir, const std::string& filePath) {
        if (static_cast<size_t>(texIndex) >= model.textures.size()) return 0;
        const int source = model.textures[texIndex].source;
        if (static_cast<size_t>(source) >= model.images.size()) return 0;
        const auto& img = model.images[source];
        if (img.as_is || img.image.empty()) return 0;

        const auto texKey = img.uri.empty() ? assetCacheKey(filePath) + "#image/" + std::to_string(source)
            : assetCacheKey(baseDir + decodeUri(img.uri));
        const auto cached = backend.textureMap.find(texKey);
        if (cached != backend.textureMap.end()) return cached->second;

        wgpu::TextureDescriptor desc{};
        desc.dimension = wgpu::TextureDimension::e2D;
        desc.size = {static_cast<uint32_t>(img.width), static_cast<uint32_t>(img.height), 1};
        desc.format = wgpu::TextureFormat::RGBA8Unorm;
        desc.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst;
        desc.mipLevelCount = 1;
        desc.sampleCount = 1;

        wgpu::TexelCopyTextureInfo destination{};
        destination.texture = backend.device.CreateTexture(&desc);
        wgpu::TexelCopyBufferLayout layout{};
        layout.bytesPerRow = static_cast<uint32_t>(img.width) * 4;
        layout.rowsPerImage = static_cast<uint32_t>(img.height);
        backend.queue.WriteTexture(&destination, img.image.data(), img.image.size(), &layout, &desc.size);

        const int id = static_cast<int>(backend.textureViews.size());
        backend.textureViews.push_back(destination.texture.CreateView());
        backend.textureMap.emplace(texKey, id);
        return id;
    }
#endif

    void GenerateLightmapUVs(std::vector<Vertex>& vertices, std::vector<uint32_t>& indices) {
        if (vertices.empty() || vertices.size() > std::numeric_limits<uint32_t>::max() ||
            indices.size() > std::numeric_limits<uint32_t>::max()) {
            std::cerr << "[Lightmapper] Skipping empty or oversized mesh." << std::endl;
            return;
        }

        xatlas::Atlas* atlas = xatlas::Create();
        if (!atlas) {
            std::cerr << "[Lightmapper] Failed to create xatlas context." << std::endl;
            return;
        }

        xatlas::MeshDecl meshDecl;
        meshDecl.vertexCount = static_cast<uint32_t>(vertices.size());
        meshDecl.vertexPositionData = &vertices[0].pos;
        meshDecl.vertexPositionStride = sizeof(Vertex);

        meshDecl.indexCount = static_cast<uint32_t>(indices.size());
        meshDecl.indexData = indices.empty() ? nullptr : indices.data();
        meshDecl.indexFormat = xatlas::IndexFormat::UInt32;

        xatlas::AddMeshError error = xatlas::AddMesh(atlas, meshDecl, 1);
        if (error != xatlas::AddMeshError::Success) {
            std::cerr <<"[Lightmapper] Error adding mesh to xatlas!" << std::endl;
            xatlas::Destroy(atlas);
            return;
        }

        xatlas::Generate(atlas);

        if (atlas->meshCount == 0 || !atlas->meshes || atlas->width == 0 || atlas->height == 0) {
            std::cerr << "[Lightmapper] Atlas generation produced no usable output." << std::endl;
            xatlas::Destroy(atlas);
            return;
        }

        const xatlas::Mesh& outMesh = atlas->meshes[0];
        if ((outMesh.vertexCount > 0 && !outMesh.vertexArray) ||
            (outMesh.indexCount > 0 && !outMesh.indexArray)) {
            std::cerr << "[Lightmapper] Atlas output arrays are missing." << std::endl;
            xatlas::Destroy(atlas);
            return;
        }

        try {
            std::vector<Vertex> newVertices(outMesh.vertexCount);
            std::vector<uint32_t> newIndices(outMesh.indexCount);

            for (uint32_t i = 0; i < outMesh.indexCount; i++) {
                const uint32_t index = outMesh.indexArray[i];
                if (index >= outMesh.vertexCount) {
                    std::cerr << "[Lightmapper] Atlas output index out of range." << std::endl;
                    xatlas::Destroy(atlas);
                    return;
                }
                newIndices[i] = index;
            }

            for (uint32_t i = 0; i < outMesh.vertexCount; i++) {
                const xatlas::Vertex& v = outMesh.vertexArray[i];
                if (v.xref >= vertices.size()) {
                    std::cerr << "[Lightmapper] Atlas output xref out of range." << std::endl;
                    xatlas::Destroy(atlas);
                    return;
                }
                newVertices[i] = vertices[v.xref];
                newVertices[i].lightmapUV.x = v.uv[0] / static_cast<float>(atlas->width);
                newVertices[i].lightmapUV.y = v.uv[1] / static_cast<float>(atlas->height);
            }

            vertices = std::move(newVertices);
            indices = std::move(newIndices);
        } catch (const std::exception& exception) {
            std::cerr << "[Lightmapper] Failed to build atlas output: " << exception.what() << std::endl;
            xatlas::Destroy(atlas);
            return;
        }

        std::cout << "[Lightmapper] Atlas generated. Size : " << atlas->width << "x" << atlas->height<< std::endl;
        xatlas::Destroy(atlas);
    }

    void AssetLoader::loadModel(IRenderer* renderer, const std::string& filePath, Scene* scene,
        GltfOrientation orientation) {
        std::string error;
        const std::string canonical = canonicalProjectPath(filePath, &error);
        if (canonical.empty()) {
            std::cerr << "[Loader] Invalid model path '" << filePath << "': "
                      << (error.empty() ? "not a project reference" : error) << '\n';
            return;
        }
        if (canonical.find(".glb") != std::string::npos || canonical.find(".gltf") != std::string::npos) {
            loadGLTF(renderer, canonical, scene, orientation);
        } else if (canonical.find(".obj") != std::string::npos) {
            std::cout << "[Loader] OBJ loading not yet refactored." << std::endl;
        }
    }

    bool AssetLoader::restoreModel(IRenderer* renderer, const std::string& filePath, Scene* scene,
        const std::vector<CBaseEntity*>& entities) {
        std::string error;
        const std::string canonical = canonicalProjectPath(filePath, &error);
        if (canonical.empty()) {
            std::cerr << "[Loader] Invalid model path '" << filePath << "': "
                      << (error.empty() ? "not a project reference" : error) << '\n';
            return false;
        }
        return loadGLTF(renderer, canonical, scene, GltfOrientation::ZUp, &entities);
    }

    bool AssetLoader::loadPrimitiveMaterial(IRenderer* renderer, const std::string& modelPath, int mesh, int primitive,
        CBaseEntity& material, std::string* error) {
        if (!renderer) {
            if (error) *error = "renderer is not initialized";
            return false;
        }
        std::string referenceError;
        const std::string canonical = canonicalProjectPath(modelPath, &referenceError);
        if (canonical.empty()) {
            if (error) *error = referenceError.empty() ? "not a project reference" : referenceError;
            return false;
        }
        MaterialTextureSource source;
        source.modelPath = canonical;
        source.mesh = mesh;
        source.primitive = primitive;
        MaterialRequest request{source};
        request.materialOutput = &material;
        if (!loadGLTF(renderer, canonical, nullptr, GltfOrientation::AsAuthored, nullptr, &request)) {
            if (error) *error = "could not load material from " + canonical;
            return false;
        }
        return true;
    }

    std::optional<AssetLoader::TextureIDs> AssetLoader::loadMaterialTextures(IRenderer* renderer,
        const MaterialTextureSource& source) {
        if (source.modelPath.empty()) return TextureIDs{};
        std::string referenceError;
        MaterialTextureSource canonicalSource = source;
        canonicalSource.modelPath = canonicalProjectPath(source.modelPath, &referenceError);
        if (canonicalSource.modelPath.empty()) {
            std::cerr << "[Loader] Invalid project texture source '" << source.modelPath << "': "
                      << (referenceError.empty() ? "not a project reference" : referenceError) << '\n';
            return std::nullopt;
        }
#ifndef __EMSCRIPTEN__
        auto& backend = *static_cast<RenderingServer*>(renderer);
        const auto key = meshCacheKey(assetCacheKey(canonicalSource.modelPath), canonicalSource.mesh, canonicalSource.primitive);
        if (const auto loaded = backend.meshMap.find(key); loaded != backend.meshMap.end())
            return backend.meshes[loaded->second].importedMaterialTextures;
        if (const auto cached = backend.cache.externalMaterialTextures.find(key);
            cached != backend.cache.externalMaterialTextures.end()) return cached->second;
#endif
        MaterialRequest request{canonicalSource};
        if (!loadGLTF(renderer, canonicalSource.modelPath, nullptr, GltfOrientation::AsAuthored, nullptr, &request))
            return std::nullopt;
#ifndef __EMSCRIPTEN__
        backend.cache.externalMaterialTextures.emplace(key, request.ids);
#endif
        return request.ids;
    }

    bool Gltf::LoadDocument(tinygltf::Model& model, const std::string& path, bool binary, ImageLoader imageLoader,
        std::string& error, std::string& warnings, std::size_t byteBudget, DocumentValidator validate) {
        struct ReadContext {
            std::size_t remaining;
            bool limited;
            bool binary;
            DocumentValidator validateMainFile;
        } context{byteBudget, byteBudget != 0, binary, validate};
        tinygltf::TinyGLTF loader;
        tinygltf::FsCallbacks fsCallbacks{};
        fsCallbacks.user_data = &context;

        fsCallbacks.ReadWholeFile = [](std::vector<unsigned char>* out, std::string* err, const std::string& filepath, void* userData) -> bool {
            auto& vfs = VirtualFileSystem::Get();
            auto& context = *static_cast<ReadContext*>(userData);
            if (context.limited) {
                const auto size = vfs.FileSize(filepath);
                if (size && *size > context.remaining) {
                    if (err) *err = "glTF source byte budget exceeded: " + filepath;
                    return false;
                }
            }
            std::vector<char> data = vfs.ReadFile(filepath);
            if (data.empty()) {
                if (err) *err = "File not found in VFS: " + filepath;
                return false;
            }
            if (context.limited) {
                if (data.size() > context.remaining) {
                    if (err) *err = "glTF source byte budget exceeded: " + filepath;
                    return false;
                }
                context.remaining -= data.size();
            }
            // Both file entry points read the document before any sidecars.
            if (const auto validate = std::exchange(context.validateMainFile, nullptr)) {
                std::string validationError;
                if (!validate({data.data(), data.size()}, context.binary, validationError)) {
                    if (err) *err = std::move(validationError);
                    return false;
                }
            }
            out->assign(data.begin(), data.end());
            return true;
        };

        fsCallbacks.FileExists = [](const std::string& filepath, void*) {
            return VirtualFileSystem::Get().FileSize(filepath).has_value();
        };
        fsCallbacks.GetFileSizeInBytes = [](size_t* size, std::string* err, const std::string& filepath, void*) {
            const auto fileSize = VirtualFileSystem::Get().FileSize(filepath);
            if (!fileSize || *fileSize > std::numeric_limits<size_t>::max()) {
                if (err) *err = "VFS file unavailable or too large: " + filepath;
                return false;
            }
            *size = static_cast<size_t>(*fileSize);
            return true;
        };

        // Pass paths through to the VFS; loading never writes assets.
        fsCallbacks.ExpandFilePath = [](const std::string& path, void*) -> std::string { return path; };
        fsCallbacks.WriteWholeFile = [](std::string*, const std::string&, const std::vector<unsigned char>&, void*) -> bool { return false; };

        if (!loader.SetFsCallbacks(std::move(fsCallbacks), &error)) return false;
        loader.SetImageLoader(imageLoader, nullptr);
        return binary ? loader.LoadBinaryFromFile(&model, &error, &warnings, path)
                      : loader.LoadASCIIFromFile(&model, &error, &warnings, path);
    }

    bool AssetLoader::loadGLTF(IRenderer* renderer, const std::string& rawFilePath, Scene* scene,
        GltfOrientation orientation, const std::vector<CBaseEntity*>* restoreEntities, MaterialRequest* materialOnly) {
        if (!scene && !materialOnly) return false;
        std::string pathError;
        const std::string canonicalFilePath = canonicalProjectPath(rawFilePath, &pathError);
        if (canonicalFilePath.empty()) {
            std::cerr << "[GLTF Error] Invalid model path '" << rawFilePath << "': "
                      << (pathError.empty() ? "not a project reference" : pathError) << '\n';
            return false;
        }
        const std::string& filePath = canonicalFilePath;

        tinygltf::Model model;
        std::string err, warn;
        const auto loadImage = [](tinygltf::Image* image, int index, std::string* error,
            std::string* warning, int width, int height, const unsigned char* bytes, int size, void*) {
            constexpr unsigned char ktx2Magic[] = {0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, 0x0D, 0x0A, 0x1A, 0x0A};
            const auto& uri = image->uri;
            if (image->mimeType == "image/ktx2" ||
                (uri.size() >= 5 && uri.compare(uri.size() - 5, 5, ".ktx2") == 0) ||
                (image->bufferView < 0 && size >= static_cast<int>(sizeof(ktx2Magic)) &&
                    std::memcmp(bytes, ktx2Magic, sizeof(ktx2Magic)) == 0)) {
                image->as_is = true;
#ifndef __EMSCRIPTEN__
                // Embedded images already live in model.buffers; external bytes do not.
                if (image->bufferView < 0 && size > 0) image->image.assign(bytes, bytes + size);
#endif
                return true;
            }
            return tinygltf::LoadImageData(image, index, error, warning, width, height, bytes, size, nullptr);
        };

        const bool binary = filePath.size() >= 4 && filePath.compare(filePath.size() - 4, 4, ".glb") == 0;
        if (!Gltf::LoadDocument(model, filePath, binary, loadImage, err, warn)) {
            std::cerr << "[GLTF Error] " << filePath << ": " << err << '\n';
            return false;
        }

        const auto separator = filePath.find_last_of("/\\");
        const auto baseDir = separator == std::string::npos ? std::string() : normalizePath(filePath.substr(0, separator + 1));
        const auto modelKey = assetCacheKey(filePath);
        constexpr const char* basisExtension = "KHR_texture_basisu";
        const bool basisRequired = std::find(model.extensionsRequired.begin(), model.extensionsRequired.end(),
            basisExtension) != model.extensionsRequired.end();
        int materialIndexToLoad = -1;
        if (materialOnly) {
            const auto& source = materialOnly->source;
            if (static_cast<size_t>(source.mesh) >= model.meshes.size()) return false;
            const auto& primitives = model.meshes[source.mesh].primitives;
            if (static_cast<size_t>(source.primitive) >= primitives.size()) return false;
            materialIndexToLoad = primitives[source.primitive].material;
            if (materialIndexToLoad < 0) {
                if (materialOnly->materialOutput) {
                    materialOnly->materialOutput->alphaMode = CBaseEntity::AlphaMode::Opaque;
                    materialOnly->materialOutput->alpha = 1.0f;
                    materialOnly->materialOutput->gltfOptics = true;
                }
                return true;
            }
            if (static_cast<size_t>(materialIndexToLoad) >= model.materials.size()) return false;
        }

        std::vector<MaterialTextures> materialTextures;
#ifdef __EMSCRIPTEN__
        if (basisRequired) {
            std::cerr << "[GLTF Error] " << filePath << ": KHR_texture_basisu requires the native renderer\n";
            return false;
        }
        if (materialOnly) {
            const auto& material = model.materials[materialIndexToLoad];
            materialOnly->ids[0] = loadWebBaseColor(*static_cast<WebGPURenderer*>(renderer), model,
                material.pbrMetallicRoughness.baseColorTexture.index, baseDir, filePath);
            return true;
        }
#else
        auto& backend = *static_cast<RenderingServer*>(renderer);
        bool requiredBasisFailed = false;
        auto acquireImage = [&](int index, MaterialTextureRole role, bool basis, uint8_t minAlpha) -> int {
            if (index < 0 || static_cast<size_t>(index) >= model.images.size()) return 0;
            auto& image = model.images[index];
            if (image.as_is != basis) return 0;
            const std::string suffix = minAlpha ? "#srgb-mask-" + std::to_string(minAlpha)
                : role == MaterialTextureRole::Color ? "#srgb"
                : role == MaterialTextureRole::Normal && !basis ? "#normal" : "#linear";
                const auto key = image.uri.empty()
                    ? assetCacheKey(filePath, "image/" + std::to_string(index) + suffix)
                    : assetCacheKey(baseDir + decodeUri(image.uri), suffix);
            const auto cached = backend.cache.textures.find(key);
            if (cached != backend.cache.textures.end()) return cached->second;
            if (backend.textureMap.size() + 1 >= backend.MAX_TEXTURES) return 0;

            if (basis) {
                if (image.bufferView < 0) {
                    return backend.acquireKtxTexture(key, image.image.data(), image.image.size());
                }
                const auto& view = model.bufferViews[image.bufferView];
                const auto& bytes = model.buffers[view.buffer].data;
                // TinyGLTF validates the start offset but not the full bufferView range.
                if (view.byteLength > bytes.size() - view.byteOffset) return 0;
                return backend.acquireKtxTexture(key, bytes.data() + view.byteOffset, view.byteLength);
            }

            if (image.component != 4 || image.image.empty()) return 0;
            if (image.bits == 8) {
                return backend.registerTexture(key, backend.uploadMaterialTexture(image.image.data(), image.width, image.height, role, minAlpha));
            }
            if (image.bits == 16) {
                std::vector<unsigned char> rgba(image.image.size() / sizeof(uint16_t));
                for (size_t i = 0; i < rgba.size(); ++i) {
                    uint16_t sample;
                    std::memcpy(&sample, &image.image[i * sizeof(sample)], sizeof(sample));
                    rgba[i] = static_cast<unsigned char>((sample + 128u) / 257u);
                }
                return backend.registerTexture(key, backend.uploadMaterialTexture(rgba.data(), image.width, image.height, role, minAlpha));
            }
            return 0;
        };

        auto acquireTexture = [&](int index, int uvSet, MaterialTextureRole role, uint8_t minAlpha = 0) -> int {
            if (index < 0 || static_cast<size_t>(index) >= model.textures.size()) return 0;
            if (uvSet != 0 && uvSet != 1) {
                std::cerr << "[GLTF] " << filePath << ": texture " << index << " needs unsupported TEXCOORD_" << uvSet << '\n';
                return 0;
            }
            const auto& texture = model.textures[index];
            const auto basis = texture.extensions.find(basisExtension);
            if (basis != texture.extensions.end()) {
                const int id = acquireImage(materialIndex(basis->second, "source"), role, true, 0);
                if (id) return id;
                std::cerr << "[GLTF] " << filePath << ": could not load KHR_texture_basisu source for texture "
                    << index << (basisRequired ? " (required)\n" : "; trying core source\n");
                if (basisRequired) {
                    requiredBasisFailed = true;
                    return 0;
                }
            }
            return acquireImage(texture.source, role, false, minAlpha);
        };

        auto loadTextures = [&](const tinygltf::Material& material, MaterialTextures& textures) {
            const auto& color = material.pbrMetallicRoughness.baseColorTexture;
            const auto& mr = material.pbrMetallicRoughness.metallicRoughnessTexture;
            const auto& normal = material.normalTexture;
            const auto& occlusion = material.occlusionTexture;
            const float factor = static_cast<float>(material.pbrMetallicRoughness.baseColorFactor[3]);
            const float cutoff = static_cast<float>(material.alphaCutoff);
            uint8_t minAlpha = 0;
            if (material.alphaMode == "MASK" && cutoff > 0.0f && cutoff <= factor && std::isfinite(factor)) {
                // Match the alpha test at RGBA8 precision for fully opaque vertex alpha.
                const auto alphaAt = [factor](int value) { return (value / 255.0f) * factor; };
                int first = static_cast<int>(255.0f * (cutoff / factor));
                if (alphaAt(first) < cutoff) ++first;
                else if (first > 1 && alphaAt(first - 1) >= cutoff) --first;
                minAlpha = static_cast<uint8_t>(first);
            }
            textures.baseColor = acquireTexture(color.index, color.texCoord, MaterialTextureRole::Color, minAlpha);
            textures.normal = acquireTexture(normal.index, normal.texCoord, MaterialTextureRole::Normal);
            textures.metallicRoughness = acquireTexture(mr.index, mr.texCoord, MaterialTextureRole::Data);
            textures.occlusion = acquireTexture(occlusion.index, occlusion.texCoord, MaterialTextureRole::Data);
            textures.emissive = acquireTexture(material.emissiveTexture.index, material.emissiveTexture.texCoord, MaterialTextureRole::Color);
            const auto& trans = property(materialExtension(material, "KHR_materials_transmission"), "transmissionTexture");
            const auto& thickness = property(materialExtension(material, "KHR_materials_volume"), "thicknessTexture");
            textures.transmission = acquireTexture(materialIndex(trans, "index"), materialIndex(trans, "texCoord", 0), MaterialTextureRole::Data);
            textures.thickness = acquireTexture(materialIndex(thickness, "index"),
                materialIndex(thickness, "texCoord", 0), MaterialTextureRole::Data);
        };

        if (materialOnly) {
            MaterialTextures textures;
            const auto& sourceMaterial = model.materials[materialIndexToLoad];
            loadTextures(sourceMaterial, textures);
            materialOnly->ids = {textures.baseColor, textures.normal, textures.metallicRoughness, textures.occlusion,
                textures.emissive, textures.transmission, textures.thickness};
            if (materialOnly->materialOutput) {
                auto& out = *materialOnly->materialOutput;
                out.modelIndex = -1;
                out.modelPath = filePath;
                out.modelMesh = materialOnly->source.mesh;
                out.modelPrimitive = materialOnly->source.primitive;
                applyMaterialFactors(out, sourceMaterial);
                out.textureID = textures.baseColor;
                out.normalTextureID = textures.normal;
                out.normalStrength = textures.normal ? static_cast<float>(sourceMaterial.normalTexture.scale) : 0.0f;
                out.ormTextureID = textures.metallicRoughness;
                out.occlusionTextureID = textures.occlusion;
                out.occlusionStrength = static_cast<float>(sourceMaterial.occlusionTexture.strength);
                out.transmissionTextureID = textures.transmission;
                out.thicknessTextureID = textures.thickness;
                out.emissiveTextureID = textures.emissive;
            }
            return !requiredBasisFailed;
        }
        materialTextures.resize(model.materials.size());
        for (size_t i = 0; i < model.materials.size(); ++i) {
            loadTextures(model.materials[i], materialTextures[i]);
            if (requiredBasisFailed) return false;
        }
#endif

        RawMeshMap rawMeshes;
#ifdef __EMSCRIPTEN__
        auto& backend = *static_cast<WebGPURenderer*>(renderer);
#endif

        for (size_t i = 0; i < model.meshes.size(); i++) {
            const auto& mesh = model.meshes[i];

            for (size_t j = 0; j < mesh.primitives.size(); j++) {
                const std::string meshKey = meshCacheKey(modelKey, i, j);
                const bool cached = backend.meshMap.find(meshKey) != backend.meshMap.end();
                if (cached && !scene->physics) continue;
                const auto& primitive = mesh.primitives[j];
                std::vector<Vertex> vertices;
                std::vector<uint32_t> indices;

                auto getAttrData = [&](const std::string& name, int& stride) -> const uint8_t* {
                    auto it = primitive.attributes.find(name);
                    if (it == primitive.attributes.end()) return nullptr;
                    const auto& acc = model.accessors[it->second];
                    const auto& view = model.bufferViews[acc.bufferView];
                    stride = acc.ByteStride(view);
                    return &model.buffers[view.buffer].data[acc.byteOffset + view.byteOffset];
                };

                auto posIt = primitive.attributes.find("POSITION");
                if (posIt == primitive.attributes.end()) continue;
                int posCount = model.accessors[posIt->second].count;

                int posStride = 0, normStride = 0;
                const uint8_t* posBase = getAttrData("POSITION", posStride);
                const uint8_t* normBase = getAttrData("NORMAL", normStride);

                auto attributeReader = [&](const char* name) {
                    int stride = 0;
                    const auto* data = getAttrData(name, stride);
                    const auto* accessor = data ? &model.accessors[primitive.attributes.at(name)] : nullptr;
                    return [data, stride, accessor](int vertex, int component, float fallback) -> float {
                        if (!accessor || component >= tinygltf::GetNumComponentsInType(accessor->type)) return fallback;
                        const auto* ptr = data + vertex * stride +
                            component * tinygltf::GetComponentSizeInBytes(accessor->componentType);
                        if (accessor->componentType == TINYGLTF_COMPONENT_TYPE_FLOAT) {
                            float value;
                            std::memcpy(&value, ptr, sizeof(value));
                            return value;
                        }
                        if (accessor->componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE) return *ptr / 255.0f;
                        if (accessor->componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT) {
                            uint16_t value;
                            std::memcpy(&value, ptr, sizeof(value));
                            return value / 65535.0f;
                        }
                        return fallback;
                    };
                };
                const auto uv0 = attributeReader("TEXCOORD_0");
                const auto uv1 = attributeReader("TEXCOORD_1");
                const auto color = attributeReader("COLOR_0");
                const auto tangent = attributeReader("TANGENT");

                vertices.reserve(posCount);

                for (int v = 0; v < posCount; v++) {
                    Vertex vert{};
                    const float* p = reinterpret_cast<const float*>(posBase + (v * posStride));
                    vert.pos = { p[0], p[1], p[2] };

                    if (normBase) {
                        const float* n = reinterpret_cast<const float*>(normBase + (v * normStride));
                        vert.normal = { n[0], n[1], n[2] };
                    } else { vert.normal = { 0.0f, 0.0f, 1.0f }; }

                    vert.texCoord = {uv0(v, 0, 0.0f), uv0(v, 1, 0.0f)};
                    vert.texCoord1 = {uv1(v, 0, 0.0f), uv1(v, 1, 0.0f)};
                    vert.color = {color(v, 0, 1.0f), color(v, 1, 1.0f), color(v, 2, 1.0f)};
                    vert.alpha = color(v, 3, 1.0f);
                    vert.tangent = {tangent(v, 0, 0.0f), tangent(v, 1, 0.0f), tangent(v, 2, 0.0f)};
                    vert.bitangent = glm::cross(vert.normal, vert.tangent) * tangent(v, 3, 1.0f);
                    vertices.push_back(vert);
                }

                if (primitive.indices > -1) {
                    const auto& acc = model.accessors[primitive.indices];
                    const auto& view = model.bufferViews[acc.bufferView];
                    const uint8_t* idxData = &model.buffers[view.buffer].data[acc.byteOffset + view.byteOffset];
                    int idxStride = acc.ByteStride(view);

                    for (size_t k = 0; k < acc.count; k++) {
                        if (acc.componentType == 5125) indices.push_back(*(const uint32_t*)(idxData + k * idxStride));
                        else if (acc.componentType == 5123) indices.push_back(*(const uint16_t*)(idxData + k * idxStride));
                        else if (acc.componentType == 5121) indices.push_back(*(const uint8_t*)(idxData + k * idxStride));
                    }
                } else {
                    for (uint32_t k = 0; k < vertices.size(); k++) indices.push_back(k);
                }

                if (vertices.empty() || indices.empty()) continue;

                if (!cached) {
#ifndef __EMSCRIPTEN__
                    MeshResource newMesh{};
                    newMesh.vertexBuffer = backend.createVertexBuffer(vertices);
                    newMesh.indexBuffer = backend.createIndexBuffer(indices);
#else
                    WebGPUMesh newMesh{};
                    wgpu::BufferDescriptor vDesc{};
                    vDesc.usage = wgpu::BufferUsage::Vertex | wgpu::BufferUsage::CopyDst;
                    vDesc.size = vertices.size() * sizeof(Vertex);
                    newMesh.vertexBuffer = backend.device.CreateBuffer(&vDesc);
                    backend.queue.WriteBuffer(newMesh.vertexBuffer, 0, vertices.data(), vDesc.size);

                    wgpu::BufferDescriptor iDesc{};
                    iDesc.usage = wgpu::BufferUsage::Index | wgpu::BufferUsage::CopyDst;
                    iDesc.size = indices.size() * sizeof(uint32_t);
                    newMesh.indexBuffer = backend.device.CreateBuffer(&iDesc);
                    backend.queue.WriteBuffer(newMesh.indexBuffer, 0, indices.data(), iDesc.size);
#endif
                    newMesh.name = meshKey;
                    newMesh.indexCount = static_cast<uint32_t>(indices.size());
                    backend.meshMap.emplace(meshKey, backend.meshes.size());
                    backend.meshes.push_back(std::move(newMesh));
                }

                if (scene->physics) {
                    rawMeshes.emplace(meshKey, std::make_pair(std::move(vertices), std::move(indices)));
                }
            }
        }

        if (restoreEntities) {
            bool restored = true;
            for (auto* entity : *restoreEntities) {
                if (!bindGLTFPrimitive(renderer, model, *entity, baseDir, filePath, modelKey, scene, rawMeshes, materialTextures)) {
                    std::cerr << "[GLTF] Could not restore mesh " << entity->modelMesh << ", primitive "
                        << entity->modelPrimitive << " from " << filePath << '\n';
                    restored = false;
                }
            }
            return restored;
        }

        if (model.scenes.empty()) return false;
        const auto& gltfScene = model.scenes[model.defaultScene > -1 ? model.defaultScene : 0];
        // +90 degrees about X: +Y becomes up (+Z), +Z faces the default camera (-Y).
        // Keep the right-handed local geometry intact; descendants inherit the basis from the root.
        const glm::mat4 importBasis = orientation == GltfOrientation::ZUp
            ? glm::mat4(glm::vec4(1, 0, 0, 0), glm::vec4(0, 0, 1, 0),
                        glm::vec4(0, -1, 0, 0), glm::vec4(0, 0, 0, 1))
            : glm::mat4(1.0f);
        for (int nodeIdx : gltfScene.nodes) {
            processGLTFNode(renderer, model, model.nodes[nodeIdx], nullptr, baseDir, filePath, modelKey, scene,
                importBasis, rawMeshes, materialTextures);
        }
        scene->RefreshCaches();
        return true;
    }

    void AssetLoader::processGLTFNode(IRenderer* renderer, tinygltf::Model& model, tinygltf::Node& node,
        CBaseEntity* parent, const std::string& baseDir, const std::string& filePath, const std::string& modelKey, Scene* scene,
        glm::mat4 parentMatrix, RawMeshMap& rawMeshes, const std::vector<MaterialTextures>& materialTextures) {
        if (!scene) return; 

        const auto* pointLight = pointLightForNode(model, node);
        const bool lightOnly = pointLight && node.mesh < 0;
        CBaseEntity* newEnt = scene->CreateEntity(lightOnly ? "light_point" : "prop_static");
        newEnt->targetName = node.name;
        if (!lightOnly) {
            newEnt->AddComponent<Crescendo::TransformComponent>();
            if (node.mesh >= 0) newEnt->AddComponent<Crescendo::MeshRendererComponent>();
        }

        if (parent) {
            newEnt->moveParent = parent;
            parent->children.push_back(newEnt);
        }

        // --- 1. EXTRACT LOCAL MATRIX & CALCULATE WORLD MATRIX ---
        glm::vec3 localTrans(0.0f);
        glm::quat localRot = glm::identity<glm::quat>();
        glm::vec3 localScale(1.0f);
        glm::mat4 localMatrix(1.0f);

        if (node.matrix.size() == 16) {
            for (int i = 0; i < 16; ++i) {
                localMatrix[i / 4][i % 4] = static_cast<float>(node.matrix[i]);
            }
        } else {
            if (node.translation.size() == 3) localTrans = glm::vec3(node.translation[0], node.translation[1], node.translation[2]);
            if (node.rotation.size() == 4) localRot = glm::quat((float)node.rotation[3], (float)node.rotation[0], (float)node.rotation[1], (float)node.rotation[2]);
            if (node.scale.size() == 3) localScale = glm::vec3(node.scale[0], node.scale[1], node.scale[2]);
            
            // Build local matrix from components
            glm::mat4 tMat = glm::translate(glm::mat4(1.0f), localTrans);
            glm::mat4 rMat = glm::mat4_cast(localRot);
            glm::mat4 sMat = glm::scale(glm::mat4(1.0f), localScale);
            localMatrix = tMat * rMat * sMat;
        }

        // Accumulate parent transforms to get Absolute World Matrix
        glm::mat4 worldMatrix = parentMatrix * localMatrix;

        // --- 2. DECOMPOSE WORLD MATRIX FOR ENGINE PROPERTIES ---
        glm::vec3 wScale;
        glm::quat wRot;
        glm::vec3 wTrans;
        glm::vec3 wSkew;
        glm::vec4 wPersp;
        glm::decompose(worldMatrix, wScale, wRot, wTrans, wSkew, wPersp);

        newEnt->origin = wTrans;
        newEnt->scale = wScale;
        newEnt->angles = glm::degrees(glm::eulerAngles(wRot));

        if (pointLight) {
            CBaseEntity* lightEntity = newEnt;
            if (!lightOnly) {
                // A glTF node can instantiate both geometry and a light.
                lightEntity = scene->CreateEntity("light_point");
                lightEntity->moveParent = newEnt;
                newEnt->children.push_back(lightEntity);
                lightEntity->origin = newEnt->origin;
                lightEntity->angles = newEnt->angles;
            }
            applyPointLight(*lightEntity, node, *pointLight);
        }

        if (node.mesh > -1) {
            const tinygltf::Mesh& mesh = model.meshes[node.mesh];
            
            for (size_t i = 0; i < mesh.primitives.size(); i++) {
                CBaseEntity* targetEnt = (i == 0) ? newEnt : scene->CreateEntity("prop_submesh");

                if (i > 0) {
                    targetEnt->moveParent = newEnt;
                    newEnt->children.push_back(targetEnt);
                    // Draws consume world transforms, including sibling primitives.
                    targetEnt->origin = newEnt->origin;
                    targetEnt->angles = newEnt->angles;
                    targetEnt->scale = newEnt->scale;
                }

                targetEnt->modelMesh = node.mesh;
                targetEnt->modelPrimitive = static_cast<int>(i);
                bindGLTFPrimitive(renderer, model, *targetEnt, baseDir, filePath, modelKey, scene, rawMeshes, materialTextures);
            }
        }

        // --- 3. RECURSIVELY PASS WORLD MATRIX TO CHILDREN ---
        for (int childId : node.children) {
            processGLTFNode(renderer, model, model.nodes[childId], newEnt, baseDir, filePath, modelKey, scene,
                worldMatrix, rawMeshes, materialTextures);
        }
    }

    bool AssetLoader::bindGLTFPrimitive(IRenderer* renderer, const tinygltf::Model& model,
        CBaseEntity& entity, const std::string& baseDir, const std::string& filePath, const std::string& modelKey, Scene* scene,
        const RawMeshMap& rawMeshes, const std::vector<MaterialTextures>& materialTextures) {
        if (static_cast<size_t>(entity.modelMesh) >= model.meshes.size()) return false;
        const auto& mesh = model.meshes[entity.modelMesh];
        if (static_cast<size_t>(entity.modelPrimitive) >= mesh.primitives.size()) return false;
        const auto& primitive = mesh.primitives[entity.modelPrimitive];
        const auto meshKey = meshCacheKey(modelKey, entity.modelMesh, entity.modelPrimitive);
#ifdef __EMSCRIPTEN__
        auto& backend = *static_cast<WebGPURenderer*>(renderer);
#else
        auto& backend = *static_cast<RenderingServer*>(renderer);
#endif
        const auto meshSlot = backend.meshMap.find(meshKey);
        if (meshSlot == backend.meshMap.end()) return false;

        entity.modelPath = filePath;
        entity.modelIndex = meshSlot->second;
        if (auto* meshRenderer = entity.GetComponent<MeshRendererComponent>()) {
            const auto& positions = model.accessors[primitive.attributes.at("POSITION")];
            if (positions.minValues.size() == 3 && positions.maxValues.size() == 3) {
                meshRenderer->meshMin = glm::vec3(positions.minValues[0], positions.minValues[1], positions.minValues[2]);
                meshRenderer->meshMax = glm::vec3(positions.maxValues[0], positions.maxValues[1], positions.maxValues[2]);
            }
        }
        if (static_cast<size_t>(primitive.material) < model.materials.size()) {
            const auto& mat = model.materials[primitive.material];
            applyMaterialFactors(entity, mat);
#ifndef __EMSCRIPTEN__
            const auto& textures = materialTextures[primitive.material];
            entity.textureID = textures.baseColor;
            entity.normalTextureID = textures.normal;
            entity.normalStrength = textures.normal ? static_cast<float>(mat.normalTexture.scale) : 0.0f;
            entity.ormTextureID = textures.metallicRoughness;
            entity.occlusionTextureID = textures.occlusion;
            entity.occlusionStrength = static_cast<float>(mat.occlusionTexture.strength);
            entity.transmissionTextureID = textures.transmission;
            entity.thicknessTextureID = textures.thickness;
            entity.emissiveTextureID = textures.emissive;
#else
            entity.textureID = loadWebBaseColor(backend, model, mat.pbrMetallicRoughness.baseColorTexture.index, baseDir, filePath);
#endif
        } else {
            entity.alphaMode = CBaseEntity::AlphaMode::Opaque;
            entity.gltfOptics = true;
        }
#ifndef __EMSCRIPTEN__
        auto& resource = backend.meshes[entity.modelIndex];
        resource.textureID = static_cast<uint32_t>(entity.textureID);
        resource.importedMaterialTextures = {entity.textureID, entity.normalTextureID, entity.ormTextureID,
            entity.occlusionTextureID, entity.emissiveTextureID, entity.transmissionTextureID, entity.thicknessTextureID};
#endif
        if (scene->physics) {
            const auto raw = rawMeshes.find(meshKey);
            if (raw != rawMeshes.end()) {
                scene->physics->CreateMeshCollider(entity.index, raw->second.first, raw->second.second,
                    entity.origin, glm::quat(glm::radians(entity.angles)), entity.scale, entity.doubleSided);
            }
        }
        return true;
    }
}
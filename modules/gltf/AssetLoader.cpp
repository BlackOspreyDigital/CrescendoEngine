#define TINYGLTF_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION

#ifdef __EMSCRIPTEN__
    // RenderingServer.cpp is stripped from the Web build, so we MUST define stb_image here!
    #define STB_IMAGE_IMPLEMENTATION
#endif
// In Desktop builds, RenderingServer.cpp defines STB_IMAGE_IMPLEMENTATION to avoid duplicate symbols.

#include "AssetLoader.hpp"
#include "servers/physics/PhysicsServer.hpp"
#include "scene/components/TransformComponent.hpp"
#include "scene/components/MeshRendererComponent.hpp"
#include "tiny_gltf.h"
#include "deps/xatlas.h"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <limits>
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
                (materialIndex(property(volume, "thicknessTexture"), "texCoord") == 1 ? 4u : 0u);
        }
    }

    static std::string normalizePath(const std::string& path) {
        std::string s = path;
        for (char &c : s) if (c == '\\') c = '/';
        return s;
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

    [[maybe_unused]] static void GenerateLightmapUVs(std::vector<Vertex>& vertices, std::vector<uint32_t>& indices) {
        xatlas::Atlas* atlas = xatlas::Create();

        xatlas::MeshDecl meshDecl;
        meshDecl.vertexCount = vertices.size();
        meshDecl.vertexPositionData = &vertices[0].pos;
        meshDecl.vertexPositionStride = sizeof(Vertex);

        meshDecl.indexCount = indices.size();
        meshDecl.indexData = indices.data();
        meshDecl.indexFormat = xatlas::IndexFormat::UInt32;

        xatlas::AddMeshError error = xatlas::AddMesh(atlas, meshDecl, 1);
        if (error != xatlas::AddMeshError::Success) {
            std::cerr <<"[Lightmapper] Error adding mesh to xatlas!" << std::endl;
            xatlas::Destroy(atlas);
            return;
        }

        xatlas::Generate(atlas);

        std::vector<Vertex> newVertices;
        std::vector<uint32_t> newIndices;

        const xatlas::Mesh& outMesh = atlas->meshes[0];
        newVertices.resize(outMesh.vertexCount);
        newIndices.resize(outMesh.indexCount);

        for (uint32_t i = 0; i < outMesh.indexCount; i++) {
            newIndices[i] = outMesh.indexArray[i];
        }

        for (uint32_t i = 0; i < outMesh.vertexCount; i++) {
            const xatlas::Vertex& v = outMesh.vertexArray[i];
            newVertices[i] = vertices[v.xref]; 
            newVertices[i].lightmapUV.x = v.uv[0] / (float)atlas->width;
            newVertices[i].lightmapUV.y = v.uv[1] / (float)atlas->height;
        }

        vertices = std::move(newVertices);
        indices = std::move(newIndices);

        std::cout << "[Lightmapper] Atlas generated. Size : " << atlas->width << "x" << atlas->height<< std::endl;
        xatlas::Destroy(atlas);
    }

    void AssetLoader::loadModel(IRenderer* renderer, const std::string& filePath, Scene* scene) {
        // Let the VFS handle existence checks natively inside loadGLTF
        if (filePath.find(".glb") != std::string::npos || filePath.find(".gltf") != std::string::npos) {
            loadGLTF(renderer, filePath, scene); 
        } else if (filePath.find(".obj") != std::string::npos) {
            std::cout << "[Loader] OBJ loading not yet refactored." << std::endl;
        }
    }

    void AssetLoader::loadGLTF(IRenderer* renderer, const std::string& filePath, Scene* scene) {
        if (scene == nullptr) return;

        tinygltf::Model model;
        tinygltf::TinyGLTF loader;
        std::string err, warn;

        // --- OVERRIDE TINYGLTF FILESYSTEM TO ROUTE THROUGH VFS ---
        tinygltf::FsCallbacks fsCallbacks{};
        
        fsCallbacks.ReadWholeFile = [](std::vector<unsigned char>* out, std::string* err, const std::string& filepath, void*) -> bool {
            std::vector<char> data = VirtualFileSystem::Get().ReadFile(filepath);
            if (data.empty()) {
                if (err) *err = "File not found in VFS: " + filepath;
                return false;
            }
            out->assign(data.begin(), data.end());
            return true;
        };
        
        fsCallbacks.FileExists = [](const std::string& filepath, void*) {
            return VirtualFileSystem::Get().FileSize(filepath).has_value();
        };
        fsCallbacks.GetFileSizeInBytes = [](size_t* size, std::string* error, const std::string& filepath, void*) {
            const auto fileSize = VirtualFileSystem::Get().FileSize(filepath);
            if (!fileSize || *fileSize > std::numeric_limits<size_t>::max()) {
                if (error) *error = "VFS file unavailable or too large: " + filepath;
                return false;
            }
            *size = static_cast<size_t>(*fileSize);
            return true;
        };

        // Pass-through for paths, disable writing for runtime engine
        fsCallbacks.ExpandFilePath = [](const std::string& path, void*) -> std::string { return path; };
        fsCallbacks.WriteWholeFile = [](std::string*, const std::string&, const std::vector<unsigned char>&, void*) -> bool { return false; };
        
        if (!loader.SetFsCallbacks(std::move(fsCallbacks), &err)) {
            std::cerr << "[GLTF Error] " << err << '\n';
            return;
        }
        loader.SetImageLoader([](tinygltf::Image* image, int index, std::string* error,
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
        }, nullptr);

        // Because of our callback override, LoadBinaryFromFile will seamlessly 
        // pull the bytes from Emscripten MEMFS or your desktop .pak!
        bool ret = (filePath.find(".glb") != std::string::npos) ? 
                   loader.LoadBinaryFromFile(&model, &err, &warn, filePath) : 
                   loader.LoadASCIIFromFile(&model, &err, &warn, filePath);

        if (!ret) { std::cerr << "[GLTF Error] " << err << std::endl; return; }

        const auto separator = filePath.find_last_of("/\\");
        const auto baseDir = separator == std::string::npos ? std::string() : normalizePath(filePath.substr(0, separator + 1));
        constexpr const char* basisExtension = "KHR_texture_basisu";
        const bool basisRequired = std::find(model.extensionsRequired.begin(), model.extensionsRequired.end(),
            basisExtension) != model.extensionsRequired.end();
        std::vector<MaterialTextures> materialTextures;
#ifdef __EMSCRIPTEN__
        if (basisRequired) {
            std::cerr << "[GLTF Error] " << filePath << ": KHR_texture_basisu requires the native renderer\n";
            return;
        }
#else
        auto& backend = *static_cast<RenderingServer*>(renderer);
        const auto modelKey = normalizePath(filePath);
        bool requiredBasisFailed = false;
        auto acquireImage = [&](int index, bool srgb, bool basis) -> int {
            if (index < 0 || static_cast<size_t>(index) >= model.images.size()) return 0;
            auto& image = model.images[index];
            if (image.as_is != basis) return 0;
            const auto key = (image.uri.empty()
                ? modelKey + "#image/" + std::to_string(index)
                : baseDir + decodeUri(image.uri)) + (srgb ? "#srgb" : "#linear");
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

            const auto format = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
            if (image.component != 4 || image.image.empty()) return 0;
            if (image.bits == 8) {
                return backend.registerTexture(key, backend.UploadTexture(image.image.data(), image.width, image.height, format));
            }
            if (image.bits == 16) {
                std::vector<unsigned char> rgba(image.image.size() / sizeof(uint16_t));
                for (size_t i = 0; i < rgba.size(); ++i) {
                    uint16_t sample;
                    std::memcpy(&sample, &image.image[i * sizeof(sample)], sizeof(sample));
                    rgba[i] = static_cast<unsigned char>((sample + 128u) / 257u);
                }
                return backend.registerTexture(key, backend.UploadTexture(rgba.data(), image.width, image.height, format));
            }
            return 0;
        };

        auto acquireTexture = [&](int index, int uvSet, bool srgb) -> int {
            if (index < 0 || static_cast<size_t>(index) >= model.textures.size()) return 0;
            if (uvSet != 0 && uvSet != 1) {
                std::cerr << "[GLTF] " << filePath << ": texture " << index << " needs unsupported TEXCOORD_" << uvSet << '\n';
                return 0;
            }
            const auto& texture = model.textures[index];
            const auto basis = texture.extensions.find(basisExtension);
            if (basis != texture.extensions.end()) {
                const int id = acquireImage(materialIndex(basis->second, "source"), srgb, true);
                if (id) return id;
                std::cerr << "[GLTF] " << filePath << ": could not load KHR_texture_basisu source for texture "
                    << index << (basisRequired ? " (required)\n" : "; trying core source\n");
                if (basisRequired) {
                    requiredBasisFailed = true;
                    return 0;
                }
            }
            return acquireImage(texture.source, srgb, false);
        };

        materialTextures.resize(model.materials.size());
        for (size_t i = 0; i < model.materials.size(); ++i) {
            const auto& material = model.materials[i];
            const auto& color = material.pbrMetallicRoughness.baseColorTexture;
            auto& textures = materialTextures[i];
            textures.baseColor = acquireTexture(color.index, color.texCoord, true);
            const auto& trans = property(materialExtension(material, "KHR_materials_transmission"), "transmissionTexture");
            const auto& thickness = property(materialExtension(material, "KHR_materials_volume"), "thicknessTexture");
            textures.transmission = acquireTexture(materialIndex(trans, "index"), materialIndex(trans, "texCoord", 0), false);
            textures.thickness = acquireTexture(materialIndex(thickness, "index"),
                materialIndex(thickness, "texCoord", 0), false);
            if (requiredBasisFailed) return;
        }
#endif

        RawMeshMap rawMeshes;

        for (size_t i = 0; i < model.meshes.size(); i++) {
            const auto& mesh = model.meshes[i];

            for (size_t j = 0; j < mesh.primitives.size(); j++) {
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
                    vert.tangent = { 1.0f, 0.0f, 0.0f }; 
                    vert.bitangent = { 0.0f, 1.0f, 0.0f };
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
                
                std::string meshKey = normalizePath(filePath) + "_mesh_" + std::to_string(i) + "_" + std::to_string(j); 
                rawMeshes[meshKey] = {vertices, indices};

#ifndef __EMSCRIPTEN__
                // --- VULKAN MESH BINDING ---
                auto* backend = static_cast<RenderingServer*>(renderer);
                MeshResource newMesh{};
                newMesh.name = meshKey;
                newMesh.indexCount = static_cast<uint32_t>(indices.size());
                newMesh.vertexBuffer = backend->createVertexBuffer(vertices);
                newMesh.indexBuffer = backend->createIndexBuffer(indices);

                size_t globalIndex = backend->meshes.size();
                backend->meshes.push_back(std::move(newMesh));
                backend->meshMap[meshKey] = globalIndex;
#else
                // --- WEBGPU MESH BINDING ---
                auto* backend = static_cast<WebGPURenderer*>(renderer);

                uint64_t vertexSize = vertices.size() * sizeof(Vertex);
                uint64_t indexSize = indices.size() * sizeof(uint32_t);

                // 1. Create and Write Vertex Buffer
                wgpu::BufferDescriptor vDesc{};
                vDesc.usage = wgpu::BufferUsage::Vertex | wgpu::BufferUsage::CopyDst;
                vDesc.size = vertexSize;
                wgpu::Buffer vBuffer = backend->device.CreateBuffer(&vDesc);
                backend->queue.WriteBuffer(vBuffer, 0, vertices.data(), vertexSize);

                // 2. Create and Write Index Buffer
                wgpu::BufferDescriptor iDesc{};
                iDesc.usage = wgpu::BufferUsage::Index | wgpu::BufferUsage::CopyDst;
                iDesc.size = indexSize;
                wgpu::Buffer iBuffer = backend->device.CreateBuffer(&iDesc);
                backend->queue.WriteBuffer(iBuffer, 0, indices.data(), indexSize);

                // 3. Store in the Renderer
                WebGPUMesh newMesh{};
                newMesh.name = meshKey;
                newMesh.vertexBuffer = vBuffer;
                newMesh.indexBuffer = iBuffer;
                newMesh.indexCount = static_cast<uint32_t>(indices.size());

                size_t globalIndex = backend->meshes.size();
                backend->meshes.push_back(std::move(newMesh));
                backend->meshMap[meshKey] = globalIndex;
#endif
            }
        }

        const auto& gltfScene = model.scenes[model.defaultScene > -1 ? model.defaultScene : 0];
        for (int nodeIdx : gltfScene.nodes) {
            processGLTFNode(renderer, model, model.nodes[nodeIdx], nullptr, baseDir, filePath, scene,
                glm::mat4(1.0f), rawMeshes, materialTextures);
        }
    }

    void AssetLoader::processGLTFNode(IRenderer* renderer, tinygltf::Model& model, tinygltf::Node& node,
        CBaseEntity* parent, const std::string& baseDir, const std::string& filePath, Scene* scene,
        glm::mat4 parentMatrix, RawMeshMap& rawMeshes, const std::vector<MaterialTextures>& materialTextures) {
        if (!scene) return; 

        CBaseEntity* newEnt = scene->CreateEntity("prop_static"); 
        newEnt->targetName = node.name; 
        newEnt->textureID = 0; 
        newEnt->modelPath = filePath;

        newEnt->AddComponent<Crescendo::TransformComponent>();
        newEnt->AddComponent<Crescendo::MeshRendererComponent>();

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

        if (node.mesh > -1) {
            const tinygltf::Mesh& mesh = model.meshes[node.mesh];
            
            for (size_t i = 0; i < mesh.primitives.size(); i++) {
                const auto& primitive = mesh.primitives[i];
                CBaseEntity* targetEnt = (i == 0) ? newEnt : scene->CreateEntity("prop_submesh");

                if (i > 0) {
                    targetEnt->moveParent = newEnt;
                    newEnt->children.push_back(targetEnt);
                    // Draws consume world transforms, including sibling primitives.
                    targetEnt->origin = newEnt->origin;
                    targetEnt->angles = newEnt->angles;
                    targetEnt->scale = newEnt->scale;
                }

                if (primitive.material >= 0 && static_cast<size_t>(primitive.material) < model.materials.size()) {
                    const auto& mat = model.materials[primitive.material];
                    applyMaterialFactors(*targetEnt, mat);
#ifndef __EMSCRIPTEN__
                    const auto& textures = materialTextures[primitive.material];
                    targetEnt->textureID = textures.baseColor;
                    targetEnt->transmissionTextureID = textures.transmission;
                    targetEnt->thicknessTextureID = textures.thickness;
#else
                    const int texIndex = mat.pbrMetallicRoughness.baseColorTexture.index;
                    if (texIndex >= 0 && static_cast<size_t>(texIndex) < model.textures.size()) {
                        const int source = model.textures[texIndex].source;
                        if (source >= 0 && static_cast<size_t>(source) < model.images.size() &&
                            !model.images[source].as_is && !model.images[source].image.empty()) {
                        const auto& img = model.images[source];
                        const std::string texKey = img.uri.empty()
                            ? normalizePath(filePath) + "#image/" + std::to_string(source)
                            : baseDir + decodeUri(img.uri);
                        // --- WEBGPU TEXTURE BINDING ---
                        auto* backend = static_cast<WebGPURenderer*>(renderer);
                                            
                        if (backend->textureMap.find(texKey) != backend->textureMap.end()) {
                            targetEnt->textureID = backend->textureMap[texKey];
                        } else {
                            // 0 is typically the fallback texture, so we start at 1 or use the array size
                            int newID = static_cast<int>(backend->textureViews.size()); 
                            
                            // 1. Describe the texture format and size
                            wgpu::TextureDescriptor texDesc{};
                            texDesc.dimension = wgpu::TextureDimension::e2D;
                            texDesc.size = { static_cast<uint32_t>(img.width), static_cast<uint32_t>(img.height), 1 };
                            texDesc.format = wgpu::TextureFormat::RGBA8Unorm; 
                            texDesc.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst;
                            texDesc.mipLevelCount = 1;
                            texDesc.sampleCount = 1;
                            
                            wgpu::Texture tex = backend->device.CreateTexture(&texDesc);
                            
                            // 2. Set up the copy operation payloads
                            wgpu::TexelCopyTextureInfo destination{};
                            destination.texture = tex;
                            destination.mipLevel = 0;
                            destination.origin = { 0, 0, 0 };
                            destination.aspect = wgpu::TextureAspect::All;
                        
                            wgpu::TexelCopyBufferLayout sourceLayout{};
                            sourceLayout.offset = 0;
                            sourceLayout.bytesPerRow = 4 * img.width; // tinygltf forces 4 channels (RGBA) by default
                            sourceLayout.rowsPerImage = img.height;
                        
                            wgpu::Extent3D writeSize = { static_cast<uint32_t>(img.width), static_cast<uint32_t>(img.height), 1 };
                            
                            // 3. Write the raw bytes directly to the GPU
                            backend->queue.WriteTexture(&destination, img.image.data(), img.image.size(), &sourceLayout, &writeSize);
                            
                            // 4. Create the view and store it in the backend registry
                            wgpu::TextureView view = tex.CreateView();
                            
                            backend->textureViews.push_back(view);
                            backend->textureMap[texKey] = newID;
                            targetEnt->textureID = newID;
                        }
                        }
                    }
#endif
                } else {
                    targetEnt->alphaMode = CBaseEntity::AlphaMode::Opaque;
                    targetEnt->gltfOptics = true;
                }
                
                std::string meshKey = normalizePath(filePath) + "_mesh_" + std::to_string(node.mesh) + "_" + std::to_string(i); 

                bool hasMeshReady = false;

#ifndef __EMSCRIPTEN__
                auto* backend = static_cast<RenderingServer*>(renderer);
                if (backend->meshMap.find(meshKey) != backend->meshMap.end()) {
                    targetEnt->modelIndex = backend->meshMap[meshKey];
                    backend->meshes[targetEnt->modelIndex].textureID = static_cast<uint32_t>(targetEnt->textureID);
                    hasMeshReady = true;
                }
#else
                auto* backend = static_cast<WebGPURenderer*>(renderer);
                targetEnt->modelIndex = 0; // Temporary bypass
                hasMeshReady = true;
#endif
                
                if (hasMeshReady && scene->physics && rawMeshes.find(meshKey) != rawMeshes.end()) {
                    scene->physics->CreateMeshCollider(
                        targetEnt->index, 
                        rawMeshes[meshKey].first, 
                        rawMeshes[meshKey].second, 
                        newEnt->origin, // <-- Forced absolute world origin for physics
                        newEnt->scale   // <-- Forced absolute world scale for physics
                    );
                }
            }
        }

        // --- 3. RECURSIVELY PASS WORLD MATRIX TO CHILDREN ---
        for (int childId : node.children) {
            processGLTFNode(renderer, model, model.nodes[childId], newEnt, baseDir, filePath, scene,
                worldMatrix, rawMeshes, materialTextures);
        }
    }
}
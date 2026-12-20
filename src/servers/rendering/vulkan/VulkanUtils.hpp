#pragma once

#include <vulkan/vulkan.h>
#include "IO/VirtualFileSystem.hpp"
#include <cstdint>
#include <fstream>
#include <vector>
#include <stdexcept>
#include <string>

namespace Crescendo {

    inline std::vector<uint32_t> ReadShaderCode(const std::string& filename) {
        const auto path = VirtualFileSystem::ResolveEnginePath("engine://" + filename);
        std::ifstream file(path, std::ios::ate | std::ios::binary);
        const auto size = static_cast<std::streamoff>(file.tellg());
        if (size <= 0 || size % sizeof(uint32_t) != 0)
            throw std::runtime_error("Invalid or missing engine shader: " + filename + " (" + path.string() + ")");
        std::vector<uint32_t> code(static_cast<size_t>(size) / sizeof(uint32_t));
        file.seekg(0);
        if (!file.read(reinterpret_cast<char*>(code.data()), size))
            throw std::runtime_error("Could not read engine shader: " + path.string());
        return code;
    }

    inline VkShaderModule CreateShaderModule(VkDevice device, const std::vector<uint32_t>& code) {
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = code.size() * sizeof(uint32_t);
        info.pCode = code.data();
        VkShaderModule module;
        return vkCreateShaderModule(device, &info, nullptr, &module) == VK_SUCCESS ? module : VK_NULL_HANDLE;
    }

    struct ShaderModule {
        VkDevice device;
        VkShaderModule module;

        ShaderModule(VkDevice device, const std::string& filename)
            : device(device), module(CreateShaderModule(device, ReadShaderCode(filename))) {
            if (module == VK_NULL_HANDLE) throw std::runtime_error("Could not create engine shader: " + filename);
        }
        ~ShaderModule() { vkDestroyShaderModule(device, module, nullptr); }
        ShaderModule(const ShaderModule&) = delete;
        ShaderModule& operator=(const ShaderModule&) = delete;
    };

}
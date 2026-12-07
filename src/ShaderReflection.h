#pragma once

#include <nvrhi/nvrhi.h>
#include <string>
#include <vector>

struct IDxcResult;
struct IDxcUtils;

struct ShaderReflection
{
    struct Resource
    {
        std::string name;
        nvrhi::ResourceType type;
        uint32_t slot;
        uint32_t space;
        uint32_t count;
    };

    struct VertexInput
    {
        std::string name;
        uint32_t index;
    };

    std::vector<Resource> resources;
    std::vector<VertexInput> vertexInputs;

    static ShaderReflection fromDxil(IDxcUtils& utils, IDxcResult& result, bool vertexShader);
    static ShaderReflection fromSpirv(const void* bytecode, size_t size, bool vertexShader);

    void validateBindings(const nvrhi::BindingLayoutDesc& layout, bool vulkan) const;
    void validateVertexInputs(const nvrhi::VertexAttributeDesc* attributes, size_t count, bool vulkan) const;
};

#include "ShaderReflection.h"

#include <unknwn.h>
#include <d3d12shader.h>
#include <dxcapi.h>
#include <spirv_reflect.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>

using nvrhi::ResourceType;

ResourceType dxilType(D3D_SHADER_INPUT_TYPE type)
{
    switch (type)
    {
    case D3D_SIT_CBUFFER: return ResourceType::ConstantBuffer;
    case D3D_SIT_TEXTURE: return ResourceType::Texture_SRV;
    case D3D_SIT_STRUCTURED: return ResourceType::StructuredBuffer_SRV;
    case D3D_SIT_SAMPLER: return ResourceType::Sampler;
    default: return ResourceType::None;
    }
}

ResourceType spirvType(const SpvReflectDescriptorBinding& binding)
{
    switch (binding.descriptor_type)
    {
    case SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER: return ResourceType::ConstantBuffer;
    case SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE: return ResourceType::Texture_SRV;
    case SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER: return ResourceType::Sampler;
    case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER:
        return binding.resource_type == SPV_REFLECT_RESOURCE_FLAG_SRV
            ? ResourceType::StructuredBuffer_SRV : ResourceType::None;
    default: return ResourceType::None;
    }
}

void checkSpirv(SpvReflectResult result, const char* operation)
{
    if (result != SPV_REFLECT_RESULT_SUCCESS)
        throw std::runtime_error(std::string(operation) + " failed (SPIRV-Reflect "
            + std::to_string(result) + ")");
}

char registerPrefix(ResourceType type)
{
    switch (type)
    {
    case ResourceType::ConstantBuffer: return 'b';
    case ResourceType::Sampler: return 's';
    case ResourceType::Texture_SRV:
    case ResourceType::StructuredBuffer_SRV: return 't';
    default: return '?';
    }
}

ShaderReflection ShaderReflection::fromDxil(IDxcUtils& utils, IDxcResult& result, bool vertexShader)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IDxcBlob> reflectionData;
    if (FAILED(result.GetOutput(DXC_OUT_REFLECTION, IID_PPV_ARGS(&reflectionData), nullptr)) || !reflectionData)
        throw std::runtime_error("DXC did not return DXIL reflection data");

    const DxcBuffer data{ reflectionData->GetBufferPointer(), reflectionData->GetBufferSize(), 0 };
    ComPtr<ID3D12ShaderReflection> shader;
    if (FAILED(utils.CreateReflection(&data, IID_PPV_ARGS(&shader))))
        throw std::runtime_error("Cannot open DXIL reflection data");

    D3D12_SHADER_DESC desc{};
    if (FAILED(shader->GetDesc(&desc)))
        throw std::runtime_error("Cannot read the DXIL shader description");

    ShaderReflection reflection;
    for (uint32_t i = 0; i < desc.BoundResources; ++i)
    {
        D3D12_SHADER_INPUT_BIND_DESC binding{};
        if (FAILED(shader->GetResourceBindingDesc(i, &binding)))
            throw std::runtime_error("Cannot read a DXIL resource binding");

        reflection.resources.push_back({ binding.Name, dxilType(binding.Type),
            binding.BindPoint, binding.Space, binding.BindCount });
    }
    if (vertexShader)
    {
        for (uint32_t i = 0; i < desc.InputParameters; ++i)
        {
            D3D12_SIGNATURE_PARAMETER_DESC input{};
            if (FAILED(shader->GetInputParameterDesc(i, &input)))
                throw std::runtime_error("Cannot read a DXIL vertex input");

            if (input.SystemValueType == D3D_NAME_UNDEFINED)
                reflection.vertexInputs.push_back({ input.SemanticName, input.SemanticIndex });
        }
    }
    return reflection;
}

ShaderReflection ShaderReflection::fromSpirv(const void* bytecode, size_t size, bool vertexShader)
{
    spv_reflect::ShaderModule shader(size, bytecode);
    checkSpirv(shader.GetResult(), "Opening SPIR-V reflection data");

    uint32_t count = 0;
    checkSpirv(shader.EnumerateEntryPointDescriptorBindings("main", &count, nullptr), "Counting SPIR-V bindings");
    std::vector<SpvReflectDescriptorBinding*> bindings(count);
    checkSpirv(shader.EnumerateEntryPointDescriptorBindings("main", &count, bindings.data()), "Reading SPIR-V bindings");

    ShaderReflection reflection;
    for (const auto* binding : bindings)
    {
        reflection.resources.push_back({ binding->name ? binding->name : "<unnamed>",
            spirvType(*binding), binding->binding, binding->set, binding->count });
    }
    if (vertexShader)
    {
        count = 0;
        checkSpirv(shader.EnumerateInputVariables(&count, nullptr), "Counting SPIR-V vertex inputs");
        std::vector<SpvReflectInterfaceVariable*> inputs(count);
        checkSpirv(shader.EnumerateInputVariables(&count, inputs.data()), "Reading SPIR-V vertex inputs");
        for (const auto* input : inputs)
        {
            if (!(input->decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN))
                reflection.vertexInputs.push_back({ input->name ? input->name : "<unnamed>", input->location });
        }
    }
    return reflection;
}

void ShaderReflection::validateBindings(const nvrhi::BindingLayoutDesc& layout, bool vulkan) const
{
    using nvrhi::ResourceType;
    const uint32_t space = vulkan && !layout.registerSpaceIsDescriptorSet ? 0 : layout.registerSpace;
    for (const auto& resource : resources)
    {
        const auto expected = std::find_if(layout.bindings.begin(), layout.bindings.end(), [&](const auto& binding)
        {
            const auto type = binding.type == ResourceType::VolatileConstantBuffer ? ResourceType::ConstantBuffer : binding.type;
            if (type != resource.type || resource.space != space || resource.count != binding.getArraySize())
                return false;

            uint32_t slot = binding.slot;
            if (vulkan)
            {
                switch (type)
                {
                case ResourceType::ConstantBuffer: slot += layout.bindingOffsets.constantBuffer; break;
                case ResourceType::Sampler: slot += layout.bindingOffsets.sampler; break;
                default: slot += layout.bindingOffsets.shaderResource; break;
                }
            }
            return slot == resource.slot;
        });

        if (expected == layout.bindings.end())
        {
            const std::string slot = vulkan ? "Vulkan set " + std::to_string(resource.space) + ", binding "
                + std::to_string(resource.slot) : "D3D12 register " + std::string(1, registerPrefix(resource.type))
                + std::to_string(resource.slot) + ", space " + std::to_string(resource.space);
            throw std::runtime_error("Shader resource '" + resource.name + "' at " + slot
                + " (descriptor count " + std::to_string(resource.count) + ") does not match the renderer binding layout");
        }
    }
}

void ShaderReflection::validateVertexInputs(const nvrhi::VertexAttributeDesc* attributes, size_t count, bool vulkan) const
{
    uint32_t locations = 0;
    for (size_t i = 0; i < count; ++i)
        locations += attributes[i].arraySize;

    for (const auto& input : vertexInputs)
    {
        const bool found = vulkan ? input.index < locations : std::any_of(attributes, attributes + count, [&](const auto& attribute)
        {
            return _stricmp(attribute.name.c_str(), input.name.c_str()) == 0 && input.index < attribute.arraySize;
        });
        if (!found)
            throw std::runtime_error("Shader vertex input '" + input.name + "' at "
                + (vulkan ? "location " : "semantic index ") + std::to_string(input.index) + " has no vertex attribute");
    }
}

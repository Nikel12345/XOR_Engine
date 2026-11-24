#include "PCH.h"
#include "ShaderManager.h"

std::optional<ShaderManager::ShaderSource> ShaderManager::ReadSPIRV(const char* spv_path, std::vector<std::string>&& pushes)
{
    ShaderSource source;
    source.path = spv_path;
    source.pushes = std::move(pushes);
    source.spv.reset((Uint8*)SDL_LoadFile(spv_path, &source.spv_size));
    if (!source.spv) {
        Log::Warn("SPIR-V file '{}' not loaded: {}", spv_path, SDL_GetError());
        return std::nullopt;
    }
    return source;
}

VertexShaderData* ShaderManager::CreateVertexShaderFromSPV(const std::string& name, const char* spv_path, const GeometryPool* pool,
    const std::vector<VertexFieldName>& fields, std::vector<std::string> pushes,
    PassManager* pm, ResourceTag tags)
{
    return RegisterVertexShader(name, ReadSPIRV(spv_path, std::move(pushes)), pool, fields, pm, tags | ResourceTag::CodeOwned);
}

FragmentShaderData* ShaderManager::CreateFragmentShaderFromSPV(const std::string& name, const char* spv_path, std::vector<std::string> pushes,
    PassManager* pm, ResourceTag tags)
{
    return RegisterFragmentShader(name, ReadSPIRV(spv_path, std::move(pushes)), pm, tags | ResourceTag::CodeOwned);
}

ComputeShaderData* ShaderManager::CreateComputeShaderFromSPV(const std::string& name, const char* spv_path, std::vector<std::string> pushes,
    ResourceTag tags)
{
    return RegisterComputeShader(name, ReadSPIRV(spv_path, std::move(pushes)), tags | ResourceTag::CodeOwned);
}

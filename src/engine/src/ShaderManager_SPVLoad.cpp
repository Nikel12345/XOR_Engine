#include "PCH.h"
#include "ShaderManager.h"

using namespace ShaderBase;


VertexShaderData ShaderManager::CreateVertexShaderFromSPV(const char* path, std::initializer_list<VertexBufferBinding> bindings)
{
    size_t n = 0;
    Uint8* spv = (Uint8*)SDL_LoadFile(path, &n);
    if (!spv) { SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to load SPV: %s", path); return {}; }
    std::optional<VertexShaderData> vs = DescribeVertexShader(spv, n, path, std::vector<VertexBufferBinding>(bindings));
    if (vs) vs->shader_data.shader = CreateGpuShader(spv, n, SDL_SHADERCROSS_SHADERSTAGE_VERTEX, vs->shader_data, path);
    SDL_free(spv);
    return vs ? std::move(*vs) : VertexShaderData{};
}

FragmentShaderData ShaderManager::CreateFragmentShaderFromSPV(const char* path)
{
    size_t n = 0;
    Uint8* spv = (Uint8*)SDL_LoadFile(path, &n);
    if (!spv) { SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to load SPV: %s", path); return {}; }
    std::optional<FragmentShaderData> fs = DescribeFragmentShader(spv, n, path);
    if (fs) fs->shader_data.shader = CreateGpuShader(spv, n, SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT, fs->shader_data, path);
    SDL_free(spv);
    return fs ? std::move(*fs) : FragmentShaderData{};
}

ComputeShaderData ShaderManager::CreateComputeShaderFromSPV(const char* path)
{
    size_t n = 0;
    Uint8* spv = (Uint8*)SDL_LoadFile(path, &n);
    if (!spv) { SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to load SPV: %s", path); return {}; }
    std::optional<ComputeShaderData> cs = DescribeComputeShader(spv, n, path);
    if (!cs) { SDL_free(spv); return {}; }
    cs->spv_code = spv;
    return std::move(*cs);
}

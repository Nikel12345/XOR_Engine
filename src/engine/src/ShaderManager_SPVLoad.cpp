#include "PCH.h"
#include "ShaderManager.h"

namespace {
    constexpr Uint32 SPIRV_MAGIC = 0x07230203;
    constexpr size_t SPIRV_HEADER_WORDS = 5;
    constexpr Uint32 OP_ENTRY_POINT = 15;

    Uint32 ExecutionModelOf(SDL_ShaderCross_ShaderStage stage)
    {
        switch (stage) {
        case SDL_SHADERCROSS_SHADERSTAGE_VERTEX:   return 0;
        case SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT: return 4;
        default:                                   return 5;   // GLCompute
        }
    }

    std::string ExecutionModelName(Uint32 model)
    {
        switch (model) {
        case 0:  return "vertex";
        case 1:  return "tessellation control";
        case 2:  return "tessellation evaluation";
        case 3:  return "geometry";
        case 4:  return "fragment";
        case 5:  return "compute";
        default: return std::format("execution model {}", model);
        }
    }

    bool HasMainEntryPoint(const char* path, const Uint8* bytes, size_t size, SDL_ShaderCross_ShaderStage stage)
    {
        const size_t words = size / 4;
        const auto word = [bytes](size_t i) { Uint32 w; std::memcpy(&w, bytes + i * 4, sizeof(w)); return w; };
        if (size % 4 != 0 || words < SPIRV_HEADER_WORDS || word(0) != SPIRV_MAGIC) {
            Log::Warn("SPIR-V file '{}' is not a SPIR-V module - shader NOT created.", path);
            return false;
        }

        const Uint32 wanted = ExecutionModelOf(stage);
        std::string found;
        for (size_t i = SPIRV_HEADER_WORDS; i < words;) {
            const Uint32 word_count = word(i) >> 16;
            if (word_count == 0 || i + word_count > words) {
                Log::Warn("SPIR-V file '{}' is malformed at word {} - shader NOT created.", path, i);
                return false;
            }
            // OpEntryPoint: модель исполнения, id функции, имя строкой с нулём в конце, интерфейс.
            if ((word(i) & 0xFFFF) == OP_ENTRY_POINT && word_count >= 4) {
                const Uint32 model = word(i + 1);
                std::string_view name(reinterpret_cast<const char*>(bytes + (i + 3) * 4), (word_count - 3) * 4);
                name = name.substr(0, name.find('\0'));
                if (model == wanted && name == "main") return true;
                found += std::format("{}{} '{}'", found.empty() ? "" : ", ", ExecutionModelName(model), name);
            }
            i += word_count;
        }
        Log::Warn("SPIR-V file '{}' has no {} entry point 'main' (the file has: {}) - shader NOT created.",
            path, ExecutionModelName(wanted), found.empty() ? "none" : found);
        return false;
    }
}

std::optional<ShaderManager::ShaderSource> ShaderManager::ReadSPIRV(const char* spv_path, SDL_ShaderCross_ShaderStage stage,
    std::vector<std::string>&& pushes)
{
    ShaderSource source;
    source.path = spv_path;
    source.pushes = std::move(pushes);
    source.spv.reset((Uint8*)SDL_LoadFile(spv_path, &source.spv_size));
    if (!source.spv) {
        Log::Warn("SPIR-V file '{}' not loaded: {}", spv_path, SDL_GetError());
        return std::nullopt;
    }
    if (!HasMainEntryPoint(spv_path, source.spv.get(), source.spv_size, stage)) return std::nullopt;
    return source;
}

VertexShaderData* ShaderManager::CreateVertexShaderFromSPV(const std::string& name, const char* spv_path, const std::string& pool_name, const GeometryPool* pool,
    const std::vector<VertexFieldName>& fields, std::vector<std::string> pushes,
    PassManager* pm, ResourceTag tags)
{
    return RegisterVertexShader(name, ReadSPIRV(spv_path, SDL_SHADERCROSS_SHADERSTAGE_VERTEX, std::move(pushes)), pool_name, pool, fields, pm, tags | ResourceTag::CodeOwned);
}

FragmentShaderData* ShaderManager::CreateFragmentShaderFromSPV(const std::string& name, const char* spv_path, std::vector<std::string> pushes,
    PassManager* pm, ResourceTag tags)
{
    return RegisterFragmentShader(name, ReadSPIRV(spv_path, SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT, std::move(pushes)), pm, tags | ResourceTag::CodeOwned);
}

ComputeShaderData* ShaderManager::CreateComputeShaderFromSPV(const std::string& name, const char* spv_path, std::vector<std::string> pushes,
    ResourceTag tags)
{
    return RegisterComputeShader(name, ReadSPIRV(spv_path, SDL_SHADERCROSS_SHADERSTAGE_COMPUTE, std::move(pushes)), tags | ResourceTag::CodeOwned);
}

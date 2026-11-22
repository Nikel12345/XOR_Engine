#include "PCH.h"
#include "ShaderManager.h"
#include "BufferManager.h"
#include "GeometryPool.h"
#include <string_view>
#include <filesystem>
#include "EnginePaths.h"

using namespace ShaderBase;

inline uint64_t HashBytes(const uint8_t* data, size_t size) {
    uint64_t hash = 14695981039346656037ULL;
    for (size_t i = 0; i < size; i++) {
        hash ^= data[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

static inline void FnvMix(uint64_t& hash, const uint8_t* data, size_t size) {
    for (size_t i = 0; i < size; ++i) { hash ^= data[i]; hash *= 1099511628211ULL; }
}

// Канон обязателен: набор входит в ключ кэша, и перестановка двух дефайнов на вызове давала бы
// другой файл кэша при том же результате компиляции.
static std::vector<ShaderDefine> NormalizeDefines(const ShaderDefines& in)
{
    std::vector<ShaderDefine> out;
    out.reserve(in.size());
    for (const ShaderDefine& d : in) {
        if (d.name.empty()) { SDL_Log("ShaderManager: define with empty name - skipped"); continue; }
        out.push_back(d);
    }
    std::sort(out.begin(), out.end(),
        [](const ShaderDefine& a, const ShaderDefine& b) { return a.name < b.name; });
    return out;
}

static std::string ResolveInclude(const std::string& includer_dir, const std::string& rel, const std::string& include_dir)
{
    std::string local = includer_dir.empty() ? rel : includer_dir + "/" + rel;
    if (std::filesystem::exists(local)) return local;
    return include_dir + "/" + rel;
}

static void HashIncludesRecursive(uint64_t& hash, const std::string& path, const std::string& includer_dir,
    const std::string& include_dir, std::unordered_set<std::string>& visited,
    std::vector<std::string>* markers = nullptr)
{
    if (!visited.insert(path).second) return;

    size_t size = 0;
    char* data = (char*)SDL_LoadFile(path.c_str(), &size);
    if (!data) return;
    FnvMix(hash, (const uint8_t*)data, size);

    static constexpr std::string_view kMarker = "//@push";
    std::string_view sv(data, size);
    size_t pos = 0;
    while (pos < sv.size()) {
        const size_t inc  = sv.find("#include", pos);
        const size_t mark = markers ? sv.find(kMarker, pos) : std::string_view::npos;
        if (inc == std::string_view::npos && mark == std::string_view::npos) break;

        if (mark < inc) {
            size_t k = mark + kMarker.size();
            const size_t nl = sv.find('\n', k);
            const size_t line_end = (nl == std::string_view::npos) ? sv.size() : nl;
            while (k < line_end && (sv[k] == ' ' || sv[k] == '\t')) ++k;
            size_t e = k;
            while (e < line_end && (std::isalnum((unsigned char)sv[e]) || sv[e] == '_')) ++e;
            if (e > k) markers->emplace_back(sv.substr(k, e - k));
            else SDL_Log("[Shader] %s: маркер '//@push' без имени типа - пропущен", path.c_str());
            pos = line_end;
            continue;
        }

        size_t q1 = sv.find('"', inc + 8);
        size_t nl = sv.find('\n', inc + 8);
        if (q1 == std::string_view::npos || (nl != std::string_view::npos && q1 > nl)) { pos = inc + 8; continue; }
        size_t q2 = sv.find('"', q1 + 1);
        if (q2 == std::string_view::npos) break;
        std::string rel(sv.substr(q1 + 1, q2 - q1 - 1));
        const std::string resolved = ResolveInclude(includer_dir, rel, include_dir);
        HashIncludesRecursive(hash, resolved, std::filesystem::path(resolved).parent_path().string(), include_dir, visited, markers);
        pos = q2 + 1;
    }
    SDL_free(data);
}

std::string ShaderManager::BuildCachePath(const char* source_path, uint64_t hash) const
{
    const char* filename = source_path;
    for (const char* p = source_path; *p; ++p) {
        if (*p == '/' || *p == '\\') filename = p + 1;
    }

    char hash_str[17];
    SDL_snprintf(hash_str, sizeof(hash_str), "%016llx", (unsigned long long)hash);

    return m_cacheBasePath + "/" + filename + "." + hash_str + ".spv";
}

void ShaderManager::ReadVertexAttributes(
    const std::vector<VertexBufferBinding>& bindings,
    VertexShaderData& vs)
{
    vs.attributes.clear(); vs.vbs.clear();

    Uint32 slot = 0;
    for (auto& g : bindings) {
        for (VertexSemantic sem : g.pull) {
            const VertexAttr* a = g.format->Find(sem);
            if (!a) {
                SDL_Log("Warning: vertex format (slot %u) does not contain semantic %u, skipping this attribute.",
					slot, (Uint32)sem);
                continue;
			}

            SDL_GPUVertexAttribute attr{};
            attr.location = (Uint32)sem;
            attr.buffer_slot = slot;
            attr.format = a->format;
            attr.offset = a->offset; 
            vs.attributes.push_back(attr);
        }
        SDL_GPUVertexBufferDescription vb{};
        vb.slot = slot;
        vb.pitch = g.format->stride;
        vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX; vb.instance_step_rate = 0;
        vs.vbs.push_back(vb);
        ++slot;
    }
}


Uint8* ShaderManager::LoadOrCompileSPIRV(const char* hlsl_path,
    SDL_ShaderCross_ShaderStage stage,
    size_t& out_size,
    const ShaderDefines& defines,
    std::vector<std::string>* out_push_kinds)
{
    size_t src_size = 0;
    char* src = (char*)SDL_LoadFile(hlsl_path, &src_size);
    if (!src) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to load HLSL: %s", hlsl_path);
        return nullptr;
    }

    const SDL_GPUShaderFormat supported = SDL_GetGPUShaderFormats(dev);
    const std::string include_dir = EnginePath("shaders_code");

    uint64_t hash = 14695981039346656037ULL;
    {
        std::unordered_set<std::string> visited;
        // Маркеры снимаются ДО возможного выхода по кэш-хиту: типы должны быть известны и когда
        // .spv взят готовым.
        HashIncludesRecursive(hash, hlsl_path, std::string(), include_dir, visited, out_push_kinds);
    }

    // Разделители обязательны: иначе {"AB",""} и {"A","B"} дают один поток байт.
    for (const ShaderDefine& d : defines) {
        FnvMix(hash, (const uint8_t*)d.name.data(), d.name.size());
        FnvMix(hash, (const uint8_t*)"=", 1);
        FnvMix(hash, (const uint8_t*)d.value.data(), d.value.size());
        FnvMix(hash, (const uint8_t*)"\n", 1);
    }

    hash ^= (uint64_t)supported;
    hash *= 1099511628211ULL;

    FnvMix(hash, (const uint8_t*)m_dxcVersion, sizeof(m_dxcVersion));
    FnvMix(hash, (const uint8_t*)m_spirvTargetEnv.data(), m_spirvTargetEnv.size());
    FnvMix(hash, (const uint8_t*)"\n", 1);

    // На сам SPIR-V драйвер не влияет: ключ расширен консервативно, цена промаха — одна
    // перекомпиляция на старте. Строки домешиваем целиком, их формат не специфицирован.
    if (const SDL_PropertiesID gpu_props = SDL_GetGPUDeviceProperties(dev)) {
        static bool logged = false;
        const uint64_t before = hash;
        for (const char* key : { SDL_PROP_GPU_DEVICE_NAME_STRING,
                                 SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING,
                                 SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING }) {
            const char* val = SDL_GetStringProperty(gpu_props, key, "");
            if (!logged) SDL_Log("[Shader] cache key: %s = '%s'", key, val);
            FnvMix(hash, (const uint8_t*)val, SDL_strlen(val));
        }
        if (!logged) {
            SDL_Log("[Shader] cache key: GPU-part %s (hash %016llx -> %016llx)",
                hash == before ? "NO EFFECT (empty props!)" : "applied",
                (unsigned long long)before, (unsigned long long)hash);
            logged = true;
        }
    }

    std::string cache_path = BuildCachePath(hlsl_path, hash);

    Uint8* spv = (Uint8*)SDL_LoadFile(cache_path.c_str(), &out_size);
    if (spv) {
        SDL_Log("[Shader] Cache hit: %s", cache_path.c_str());
        SDL_free(src);
        return spv;
    }

    SDL_ShaderCross_HLSL_Info hlsl_info{};
    hlsl_info.source = src;
    hlsl_info.entrypoint = "main";
    hlsl_info.shader_stage = stage;
    hlsl_info.include_dir = include_dir.c_str();
    // API требует массив, ЗАВЕРШЁННЫЙ полностью нулевой записью. Пустое значение отдаётся как
    // NULL: -D NAME даёт 1, а -D NAME= даёт пустую подстановку.
    std::vector<SDL_ShaderCross_HLSL_Define> hlsl_defines;
    if (!defines.empty()) {
        hlsl_defines.reserve(defines.size() + 1);
        for (const ShaderDefine& d : defines)
            hlsl_defines.push_back({ const_cast<char*>(d.name.c_str()),
                                     d.value.empty() ? nullptr : const_cast<char*>(d.value.c_str()) });
        hlsl_defines.push_back({ nullptr, nullptr });
    }
    hlsl_info.defines = hlsl_defines.empty() ? nullptr : hlsl_defines.data();
    hlsl_info.props = m_compileProps;

    size_t compiled_size = 0;
    void* compiled = SDL_ShaderCross_CompileSPIRVFromHLSL(&hlsl_info, &compiled_size);
    SDL_free(src);

    if (!compiled) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "ShaderCross compile failed: %s\n%s", hlsl_path, SDL_GetError());
        return nullptr;
    }

    SDL_IOStream* f = SDL_IOFromFile(cache_path.c_str(), "wb");
    if (f) {
        SDL_WriteIO(f, compiled, compiled_size);
        SDL_CloseIO(f);
        SDL_Log("[Shader] Compiled and cached: %s", cache_path.c_str());
    }

    out_size = compiled_size;
    return (Uint8*)compiled;
}

namespace {
    bool DeclaresWithinLimit(const std::string& shader, const char* resource, Uint32 declared, Uint32 limit)
    {
        if (declared <= limit) return true;
        Log::Warn("Shader '{}': declares {} {}, SDL allows at most {} - shader NOT created.", shader, declared, resource, limit);
        return false;
    }

    bool GraphicsDeclaresWithinLimits(const std::string& shader, const SDL_ShaderCross_GraphicsShaderResourceInfo& declared)
    {
        bool fits = true;
        fits &= DeclaresWithinLimit(shader, "samplers", declared.num_samplers, SdlGpuLimits::SAMPLERS_PER_STAGE);
        fits &= DeclaresWithinLimit(shader, "storage textures", declared.num_storage_textures, SdlGpuLimits::STORAGE_TEXTURES_PER_STAGE);
        fits &= DeclaresWithinLimit(shader, "storage buffers", declared.num_storage_buffers, SdlGpuLimits::STORAGE_BUFFERS_PER_STAGE);
        fits &= DeclaresWithinLimit(shader, "uniform blocks", declared.num_uniform_buffers, SdlGpuLimits::UNIFORM_BUFFERS_PER_STAGE);
        return fits;
    }

    bool UniformBlocksInRow(const std::string& shader, Uint32 blocks, Uint32 binding_end)
    {
        if (binding_end == blocks) return true;
        Log::Warn("Shader '{}': reads {} uniform blocks, but the highest is b{} - an unread block sits below it - shader NOT created.",
            shader, blocks, binding_end - 1);
        return false;
    }

    // Рефлексия считает только блоки, которые шейдер читает: непрочитанный cbuffer с маркером тоже даёт расхождение.
    bool MarkersMatchUniformBlocks(const std::string& shader, size_t markers, Uint32 blocks)
    {
        if (markers == blocks) return true;
        Log::Warn("Shader '{}': {} '//@push' markers, but the shader reads {} uniform blocks - shader NOT created.",
            shader, markers, blocks);
        return false;
    }
}

std::vector<PushKindId> ShaderManager::InternPushKinds(const std::vector<std::string>& markers)
{
    std::vector<PushKindId> ids;
    ids.reserve(markers.size());
    for (const std::string& marker : markers) ids.push_back(push_kinds.Intern(marker));
    return ids;
}

void ShaderManager::CreateVertexShader(const std::string& name, const char* hlsl_path,
    const GeometryPool* pool, const std::vector<VertexSemantic>& pull, BufferManager* bm, PassManager* pm,
    const ShaderDefines& defines, ResourceTag tags)
{
    if (!pool) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "CreateVertexShader '%s': no geometry pool - shader NOT created.", name.c_str());
        return;
    }

    const std::vector<const GeometryPool::Stream*> streams = pool->StreamsForSemantics(pull);
    if (streams.empty()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "CreateVertexShader '%s': pull resolves to no streams of pool '%s' - shader NOT created.",
            name.c_str(), pool->Name().c_str());
        return;
    }

    auto buffer_id = [&](const BufferDataName& buffer_name) {
        const BufferId buffer = bm ? bm->BufferIdOf(buffer_name) : BufferId{};
        if (!buffer)
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                "CreateVertexShader '%s': buffer '%s' of pool '%s' not found - shader NOT created.",
                name.c_str(), buffer_name.c_str(), pool->Name().c_str());
        return buffer;
    };

    std::vector<VertexBufferBinding> bindings;
    std::vector<BufferId> stream_buffers;
    bindings.reserve(streams.size());
    stream_buffers.reserve(streams.size());
    for (const GeometryPool::Stream* stream : streams) {
        const BufferId buffer = buffer_id(stream->buffer_name);
        if (!buffer) return;
        std::vector<VertexSemantic> slot_pull;
        slot_pull.reserve(stream->format->attrs.size());
        for (const auto& a : stream->format->attrs) slot_pull.push_back(a.semantic);
        bindings.push_back({ stream->format, std::move(slot_pull) });
        stream_buffers.push_back(buffer);
    }
    const BufferId index_buffer = buffer_id(pool->IndexBuffer());
    if (!index_buffer) return;

    std::vector<ShaderDefine> norm = NormalizeDefines(defines);

    size_t n = 0;
    std::vector<std::string> markers;
    const std::unique_ptr<Uint8, void(*)(void*)> spv(
        LoadOrCompileSPIRV(hlsl_path, SDL_SHADERCROSS_SHADERSTAGE_VERTEX, n, norm, &markers), SDL_free);
    if (!spv) return;
    std::optional<VertexShaderData> vs = DescribeVertexShader(spv.get(), n, hlsl_path, bindings);
    if (!vs) return;
    if (!MarkersMatchUniformBlocks(name, markers.size(), vs->shader_data.resources.num_uniform_buffers)) return;
    vs->defines = std::move(norm);
    vs->push_kind_ids = InternPushKinds(markers);
    vs->vertex_buffer_ids = std::move(stream_buffers);
    vs->pool_name = pool->Name();
    vs->index_buffer_id = index_buffer;
    vs->tags = tags;

    const VertexShaderId id = vertex_shaders.Intern(name);
    bool fits = true;
    for (int32_t i = 0; i < shader_programs.Count(); ++i) {
        const ShaderProgram* sp = shader_programs.At(i).object.get();
        if (!sp || sp->vs_id != id) continue;
        const FragmentShaderData* fs = fragment_shaders.Get(sp->fs_id);
        if (fs && !ShaderProgramFits(shader_programs.At(i).name, *sp, *vs, *fs, pm)) fits = false;
    }
    if (!fits) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "CreateVertexShader '%s': the new shader does not fit its programs - replacement refused.", name.c_str());
        return;
    }

    vs->shader_data.shader = CreateGpuShader(spv.get(), n, SDL_SHADERCROSS_SHADERSTAGE_VERTEX, vs->shader_data, hlsl_path);
    if (!vs->shader_data.shader) return;

    for (BufferId buffer : vs->vertex_buffer_ids)
        bm->GetBufferData(buffer)->usage |= SDL_GPU_BUFFERUSAGE_VERTEX;
    bm->GetBufferData(vs->index_buffer_id)->usage |= SDL_GPU_BUFFERUSAGE_INDEX;

    vertex_shaders.Put(id, std::make_unique<VertexShaderData>(std::move(*vs)));
}

void ShaderManager::CreateFragmentShader(const std::string& name, const char* hlsl_path, PassManager* pm, const ShaderDefines& defines, ResourceTag tags)
{
    std::vector<ShaderDefine> norm = NormalizeDefines(defines);
    size_t n = 0;
    std::vector<std::string> markers;
    const std::unique_ptr<Uint8, void(*)(void*)> spv(
        LoadOrCompileSPIRV(hlsl_path, SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT, n, norm, &markers), SDL_free);
    if (!spv) return;
    std::optional<FragmentShaderData> fs = DescribeFragmentShader(spv.get(), n, hlsl_path);
    if (!fs) return;
    if (!MarkersMatchUniformBlocks(name, markers.size(), fs->shader_data.resources.num_uniform_buffers)) return;
    fs->defines = std::move(norm);
    fs->push_kind_ids = InternPushKinds(markers);
    fs->tags = tags;

    const FragmentShaderId id = fragment_shaders.Intern(name);
    bool fits = true;
    for (int32_t i = 0; i < shader_programs.Count(); ++i) {
        const ShaderProgram* sp = shader_programs.At(i).object.get();
        if (!sp || sp->fs_id != id) continue;
        const VertexShaderData* vs = vertex_shaders.Get(sp->vs_id);
        if (vs && !ShaderProgramFits(shader_programs.At(i).name, *sp, *vs, *fs, pm)) fits = false;
    }
    if (!fits) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "CreateFragmentShader '%s': the new shader does not fit its programs - replacement refused.", name.c_str());
        return;
    }

    fs->shader_data.shader = CreateGpuShader(spv.get(), n, SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT, fs->shader_data, hlsl_path);
    if (!fs->shader_data.shader) return;
    fragment_shaders.Put(id, std::make_unique<FragmentShaderData>(std::move(*fs)));
}

void ShaderManager::CreateComputeShader(const std::string& name, const char* hlsl_path, const ShaderDefines& defines, ResourceTag tags)
{
    std::vector<ShaderDefine> norm = NormalizeDefines(defines);
    size_t n = 0;
    std::vector<std::string> markers;
    std::unique_ptr<Uint8, void(*)(void*)> spv(
        LoadOrCompileSPIRV(hlsl_path, SDL_SHADERCROSS_SHADERSTAGE_COMPUTE, n, norm, &markers), SDL_free);
    if (!spv) return;
    std::optional<ComputeShaderData> cs = DescribeComputeShader(spv.get(), n, hlsl_path);
    if (!cs) return;
    if (!MarkersMatchUniformBlocks(name, markers.size(), cs->num_uniform_buffers)) return;
    cs->defines = std::move(norm);
    cs->push_kind_ids = InternPushKinds(markers);
    cs->tags = tags;

    const ComputeShaderId id = compute_shaders.Intern(name);
    bool fits = true;
    for (int32_t i = 0; i < compute_shader_programs.Count(); ++i) {
        const ComputeShaderProgram* csp = compute_shader_programs.At(i).object.get();
        if (csp && csp->cs_id == id && !ComputeProgramFits(compute_shader_programs.At(i).name, *csp, *cs)) fits = false;
    }
    if (!fits) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "CreateComputeShader '%s': the new shader does not fit its programs - replacement refused.", name.c_str());
        return;
    }

    // Реестр владеет сырым spv_code — при перезаписи имени старый освобождаем (иначе течёт).
    if (ComputeShaderData* old = compute_shaders.Get(id); old && old->spv_code) SDL_free(old->spv_code);
    cs->spv_code = spv.release();
    compute_shaders.Put(id, std::make_unique<ComputeShaderData>(std::move(*cs)));
}

std::shared_ptr<SDL_GPUShader> ShaderManager::LookupGpuShader(uint64_t key) const
{
    auto it = gpu_shaders.find(key);
    if (it != gpu_shaders.end())
        if (auto live = it->second.lock()) return live;
    return nullptr;
}

std::shared_ptr<SDL_GPUShader> ShaderManager::RegisterGpuShader(uint64_t key, SDL_GPUShader* raw)
{
    std::shared_ptr<SDL_GPUShader> sh(raw,
        [dev = dev](SDL_GPUShader* s) {
            if (s) SDL_ReleaseGPUShader(dev, s);
        });
    gpu_shaders[key] = sh;
    return sh;
}

bool ShaderManager::ReflectGraphicsShader(const Uint8* spv, size_t spv_size, const char* dbg_name, ShaderData& out)
{
    SDL_ShaderCross_GraphicsShaderMetadata* metadata = SDL_ShaderCross_ReflectGraphicsSPIRV(spv, spv_size, 0);
    if (!metadata) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to reflect shader: %s", dbg_name);
        return false;
    }
    auto stage_vars = [](const SDL_ShaderCross_IOVarMetadata* vars, Uint32 count) {
        std::vector<StageVar> result;
        result.reserve(count);
        for (Uint32 i = 0; i < count; ++i) result.push_back({ vars[i].location, vars[i].vector_type, vars[i].vector_size });
        return result;
    };
    out.resources = metadata->resource_info;
    out.inputs    = stage_vars(metadata->inputs, metadata->num_inputs);
    out.outputs   = stage_vars(metadata->outputs, metadata->num_outputs);
    const bool blocks_in_row = UniformBlocksInRow(dbg_name ? dbg_name : "",
        metadata->resource_info.num_uniform_buffers, metadata->uniform_buffer_binding_end);
    SDL_free(metadata);
    return blocks_in_row;
}

std::shared_ptr<SDL_GPUShader> ShaderManager::CreateGpuShader(const Uint8* spv, size_t spv_size,
    SDL_ShaderCross_ShaderStage stage, const ShaderData& sd, const char* dbg_name)
{
    const uint64_t key = HashBytes(spv, spv_size) ^ static_cast<uint64_t>(stage);
    if (auto cached = LookupGpuShader(key)) return cached;

    SDL_ShaderCross_SPIRV_Info info{};
    info.bytecode = spv; info.bytecode_size = spv_size;
    info.entrypoint = "main"; info.shader_stage = stage; info.props = 0;
    SDL_GPUShader* raw = SDL_ShaderCross_CompileGraphicsShaderFromSPIRV(dev, &info, &sd.resources, 0);
    if (!raw) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to create GPU shader: %s", dbg_name);
        return nullptr;
    }
    return RegisterGpuShader(key, raw);
}

std::optional<VertexShaderData> ShaderManager::DescribeVertexShader(
    const Uint8* spv, size_t spv_size, const char* dbg_name,
    const std::vector<VertexBufferBinding>& bindings)
{
    VertexShaderData vs{};
    ReadVertexAttributes(bindings, vs);
    vs.source_path = dbg_name ? dbg_name : "";
    vs.bindings = bindings;
    if (!ReflectGraphicsShader(spv, spv_size, dbg_name, vs.shader_data)) return std::nullopt;
    if (!GraphicsDeclaresWithinLimits(vs.source_path, vs.shader_data.resources)) return std::nullopt;

    for (const StageVar& in : vs.shader_data.inputs) {
        bool ok = false;
        for (const auto& a : vs.attributes) if (a.location == in.location) { ok = true; break; }
        if (!ok) {
            SDL_Log("Warning: VS '%s': input location %u not provided by vertex buffer bindings (pull / [[vk::location]]), this attribute will be missing in the shader.",
				dbg_name, in.location);
            SDL_assert(false);
        }
    }
    return vs;
}

std::optional<FragmentShaderData> ShaderManager::DescribeFragmentShader(
    const Uint8* spv, size_t spv_size, const char* dbg_name)
{
    FragmentShaderData fs{};
    fs.source_path = dbg_name ? dbg_name : "";
    if (!ReflectGraphicsShader(spv, spv_size, dbg_name, fs.shader_data)) return std::nullopt;
    if (!GraphicsDeclaresWithinLimits(fs.source_path, fs.shader_data.resources)) return std::nullopt;
    return fs;
}

std::optional<ComputeShaderData> ShaderManager::DescribeComputeShader(const Uint8* spv, size_t spv_size, const char* dbg_name)
{
    SDL_ShaderCross_ComputePipelineMetadata* metadata = SDL_ShaderCross_ReflectComputeSPIRV(spv, spv_size, 0);
    if (!metadata) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to reflect compute shader: %s", dbg_name);
        return std::nullopt;
    }
    ComputeShaderData cs{};
    cs.spv_size = spv_size;
    cs.source_path = dbg_name ? dbg_name : "";
    cs.threadcount_x = metadata->threadcount_x;
    cs.threadcount_y = metadata->threadcount_y;
    cs.threadcount_z = metadata->threadcount_z;
    cs.num_samplers = metadata->num_samplers;
    cs.num_readonly_storage_textures = metadata->num_readonly_storage_textures;
    cs.num_readonly_storage_buffers = metadata->num_readonly_storage_buffers;
    cs.num_readwrite_storage_textures = metadata->num_readwrite_storage_textures;
    cs.num_readwrite_storage_buffers = metadata->num_readwrite_storage_buffers;
    cs.num_uniform_buffers = metadata->num_uniform_buffers;
    const Uint32 uniform_binding_end = metadata->uniform_buffer_binding_end;
    SDL_free(metadata);

    bool fits = UniformBlocksInRow(cs.source_path, cs.num_uniform_buffers, uniform_binding_end);
    fits &= DeclaresWithinLimit(cs.source_path, "samplers", cs.num_samplers, SdlGpuLimits::SAMPLERS_PER_STAGE);
    fits &= DeclaresWithinLimit(cs.source_path, "read-only storage textures", cs.num_readonly_storage_textures, SdlGpuLimits::STORAGE_TEXTURES_PER_STAGE);
    fits &= DeclaresWithinLimit(cs.source_path, "read-only storage buffers", cs.num_readonly_storage_buffers, SdlGpuLimits::STORAGE_BUFFERS_PER_STAGE);
    fits &= DeclaresWithinLimit(cs.source_path, "read-write storage textures", cs.num_readwrite_storage_textures, SdlGpuLimits::COMPUTE_WRITE_TEXTURES);
    fits &= DeclaresWithinLimit(cs.source_path, "read-write storage buffers", cs.num_readwrite_storage_buffers, SdlGpuLimits::COMPUTE_WRITE_BUFFERS);
    fits &= DeclaresWithinLimit(cs.source_path, "uniform blocks", cs.num_uniform_buffers, SdlGpuLimits::UNIFORM_BUFFERS_PER_STAGE);
    if (!fits) return std::nullopt;
    return cs;
}
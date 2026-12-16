#include "PCH.h"
#include "ShaderManager.h"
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
        if (d.name.empty()) { Log::Warn("ShaderManager: define with empty name - skipped"); continue; }
        out.push_back(d);
    }
    std::sort(out.begin(), out.end(),
        [](const ShaderDefine& a, const ShaderDefine& b) { return a.name < b.name; });
    return out;
}

static const ShaderDefines kEngineShaderDefines = {
    { "MAX_SLOTS",           std::to_string(MAX_SLOTS) },
    { "MAX_UVL_BLOCKS",      std::to_string(MAX_UVL_BLOCKS) },
    { "MAX_VARIATIVE_SLOTS", std::to_string(MAX_VARIATIVE_SLOTS) },
    { "MAX_MODEL_LODS",      std::to_string(MAX_MODEL_LODS) },
};

static std::string ResolveInclude(const std::string& includer_dir, const std::string& rel, const std::string& include_dir)
{
    std::string local = includer_dir.empty() ? rel : includer_dir + "/" + rel;
    if (std::filesystem::exists(local)) return local;
    return include_dir + "/" + rel;
}

static void HashIncludesRecursive(uint64_t& hash, const std::string& path, const std::string& includer_dir,
    const std::string& include_dir, std::unordered_set<std::string>& visited,
    std::vector<bool>& engine_defines_used, std::vector<std::string>* markers = nullptr)
{
    if (!visited.insert(path).second) return;

    size_t size = 0;
    char* data = (char*)SDL_LoadFile(path.c_str(), &size);
    if (!data) return;
    FnvMix(hash, (const uint8_t*)data, size);

    static constexpr std::string_view kMarker = "//@push";
    std::string_view sv(data, size);

    auto is_name_char = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
    for (size_t i = 0; i < kEngineShaderDefines.size(); ++i) {
        const std::string& name = kEngineShaderDefines[i].name;
        for (size_t at = sv.find(name); !engine_defines_used[i] && at != std::string_view::npos; at = sv.find(name, at + 1))
            engine_defines_used[i] = (at == 0 || !is_name_char(sv[at - 1]))
                && (at + name.size() == sv.size() || !is_name_char(sv[at + name.size()]));
    }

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
            else Log::Warn("[Shader] {}: маркер '//@push' без имени типа - пропущен", path);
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
        HashIncludesRecursive(hash, resolved, std::filesystem::path(resolved).parent_path().string(), include_dir, visited, engine_defines_used, markers);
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

std::optional<ShaderManager::ShaderSource> ShaderManager::LoadOrCompileSPIRV(const char* hlsl_path,
    SDL_ShaderCross_ShaderStage stage, const ShaderDefines& defines)
{
    ShaderSource source;
    source.path = hlsl_path;
    source.defines = NormalizeDefines(defines);

    size_t src_size = 0;
    char* src = (char*)SDL_LoadFile(hlsl_path, &src_size);
    if (!src) {
        Log::Warn("Failed to load HLSL: {}", hlsl_path);
        return std::nullopt;
    }

    const SDL_GPUShaderFormat supported = SDL_GetGPUShaderFormats(dev);
    const std::string include_dir = EnginePath("shaders_code");

    uint64_t hash = 14695981039346656037ULL;
    std::vector<bool> engine_defines_used(kEngineShaderDefines.size(), false);
    {
        std::unordered_set<std::string> visited;
        // Маркеры снимаются ДО возможного выхода по кэш-хиту: типы должны быть известны и когда
        // .spv взят готовым.
        HashIncludesRecursive(hash, hlsl_path, std::string(), include_dir, visited, engine_defines_used, &source.pushes);
    }

    // Разделители обязательны: иначе {"AB",""} и {"A","B"} дают один поток байт.
    auto mix_define = [&hash](const ShaderDefine& d) {
        FnvMix(hash, (const uint8_t*)d.name.data(), d.name.size());
        FnvMix(hash, (const uint8_t*)"=", 1);
        FnvMix(hash, (const uint8_t*)d.value.data(), d.value.size());
        FnvMix(hash, (const uint8_t*)"\n", 1);
    };
    for (const ShaderDefine& d : source.defines) mix_define(d);

    ShaderDefines compile_defines = source.defines;
    for (size_t i = 0; i < kEngineShaderDefines.size(); ++i) {
        const ShaderDefine& engine_define = kEngineShaderDefines[i];
        if (std::ranges::any_of(source.defines, [&engine_define](const ShaderDefine& d) { return d.name == engine_define.name; }))
            continue;
        compile_defines.push_back(engine_define);
        if (engine_defines_used[i]) mix_define(engine_define);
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
            if (!logged) Log::Info("[Shader] cache key: {} = '{}'", key, val);
            FnvMix(hash, (const uint8_t*)val, SDL_strlen(val));
        }
        if (!logged) {
            Log::Info("[Shader] cache key: GPU-part {} (hash {:016x} -> {:016x})",
                hash == before ? "NO EFFECT (empty props!)" : "applied",
                (unsigned long long)before, (unsigned long long)hash);
            logged = true;
        }
    }

    std::string cache_path = BuildCachePath(hlsl_path, hash);

    source.spv.reset((Uint8*)SDL_LoadFile(cache_path.c_str(), &source.spv_size));
    if (source.spv) {
        Log::Info("[Shader] Cache hit: {}", cache_path);
        SDL_free(src);
        return source;
    }

    SDL_ShaderCross_HLSL_Info hlsl_info{};
    hlsl_info.source = src;
    hlsl_info.entrypoint = "main";
    hlsl_info.shader_stage = stage;
    hlsl_info.include_dir = include_dir.c_str();
    // API требует массив, ЗАВЕРШЁННЫЙ полностью нулевой записью. Пустое значение отдаётся как
    // NULL: -D NAME даёт 1, а -D NAME= даёт пустую подстановку.
    std::vector<SDL_ShaderCross_HLSL_Define> hlsl_defines;
    hlsl_defines.reserve(compile_defines.size() + 1);
    for (const ShaderDefine& d : compile_defines)
        hlsl_defines.push_back({ const_cast<char*>(d.name.c_str()),
                                 d.value.empty() ? nullptr : const_cast<char*>(d.value.c_str()) });
    hlsl_defines.push_back({ nullptr, nullptr });
    hlsl_info.defines = hlsl_defines.data();
    hlsl_info.props = m_compileProps;

    size_t compiled_size = 0;
    void* compiled = SDL_ShaderCross_CompileSPIRVFromHLSL(&hlsl_info, &compiled_size);
    SDL_free(src);

    if (!compiled) {
        Log::Warn("ShaderCross compile failed: {}\n{}", hlsl_path, SDL_GetError());
        return std::nullopt;
    }

    SDL_IOStream* f = SDL_IOFromFile(cache_path.c_str(), "wb");
    if (f) {
        SDL_WriteIO(f, compiled, compiled_size);
        SDL_CloseIO(f);
        Log::Info("[Shader] Compiled and cached: {}", cache_path);
    }

    source.spv.reset((Uint8*)compiled);
    source.spv_size = compiled_size;
    return source;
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

    std::string_view FormatNumberKind(SDL_GPUVertexElementFormat format)
    {
        switch (format) {
        case SDL_GPU_VERTEXELEMENTFORMAT_INT:
        case SDL_GPU_VERTEXELEMENTFORMAT_INT2:
        case SDL_GPU_VERTEXELEMENTFORMAT_INT3:
        case SDL_GPU_VERTEXELEMENTFORMAT_INT4:
        case SDL_GPU_VERTEXELEMENTFORMAT_BYTE2:
        case SDL_GPU_VERTEXELEMENTFORMAT_BYTE4:
        case SDL_GPU_VERTEXELEMENTFORMAT_SHORT2:
        case SDL_GPU_VERTEXELEMENTFORMAT_SHORT4:
            return "int";
        case SDL_GPU_VERTEXELEMENTFORMAT_UINT:
        case SDL_GPU_VERTEXELEMENTFORMAT_UINT2:
        case SDL_GPU_VERTEXELEMENTFORMAT_UINT3:
        case SDL_GPU_VERTEXELEMENTFORMAT_UINT4:
        case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE2:
        case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4:
        case SDL_GPU_VERTEXELEMENTFORMAT_USHORT2:
        case SDL_GPU_VERTEXELEMENTFORMAT_USHORT4:
            return "uint";
        default:
            return "float";   // FLOAT*, HALF* и *_NORM: нормализованное шейдер получает дробным
        }
    }

    std::string_view InputNumberKind(SDL_ShaderCross_IOVarType type)
    {
        switch (type) {
        case SDL_SHADERCROSS_IOVAR_TYPE_INT8:
        case SDL_SHADERCROSS_IOVAR_TYPE_INT16:
        case SDL_SHADERCROSS_IOVAR_TYPE_INT32:
            return "int";
        case SDL_SHADERCROSS_IOVAR_TYPE_UINT8:
        case SDL_SHADERCROSS_IOVAR_TYPE_UINT16:
        case SDL_SHADERCROSS_IOVAR_TYPE_UINT32:
            return "uint";
        case SDL_SHADERCROSS_IOVAR_TYPE_FLOAT16:
        case SDL_SHADERCROSS_IOVAR_TYPE_FLOAT32:
            return "float";
        // 64-битному входу нужен 64-битный формат поля, а у SDL таких нет: свой вид не совпадёт ни с одним полем.
        case SDL_SHADERCROSS_IOVAR_TYPE_INT64:
            return "int64";
        case SDL_SHADERCROSS_IOVAR_TYPE_UINT64:
            return "uint64";
        case SDL_SHADERCROSS_IOVAR_TYPE_FLOAT64:
            return "double";
        default:
            return {};
        }
    }

    bool UniformBlocksInRow(const std::string& shader, Uint32 blocks, Uint32 binding_end)
    {
        if (binding_end == blocks) return true;
        Log::Warn("Shader '{}': reads {} uniform blocks, but the highest is b{} - an unread block sits below it - shader NOT created.",
            shader, blocks, binding_end - 1);
        return false;
    }

    struct BindingRun { const char* resource; Uint32 count; Uint32 binding_end; };

    bool ResourcesInRow(const std::string& shader, char reg, std::initializer_list<BindingRun> runs)
    {
        Uint32 next = 0;
        for (const BindingRun& run : runs) {
            const Uint32 first = next;
            next += run.count;
            if (run.count == 0 || run.binding_end == next) continue;
            Log::Warn("Shader '{}': reads {} {}, SDL binds them to {}{}..{}{}, but the highest is {}{} - "
                "an unread resource sits below it, or the kinds are declared out of order - shader NOT created.",
                shader, run.count, run.resource, reg, first, reg, next - 1, reg, run.binding_end - 1);
            return false;
        }
        return true;
    }

    // Рефлексия считает только блоки, которые шейдер читает: непрочитанный cbuffer с маркером тоже даёт расхождение.
    bool PushesMatchUniformBlocks(const std::string& shader, size_t pushes, Uint32 blocks)
    {
        if (pushes == blocks) return true;
        Log::Warn("Shader '{}': {} pushes ('//@push' markers in HLSL, the list in FromSPV), but the shader reads {} uniform blocks - shader NOT created.",
            shader, pushes, blocks);
        return false;
    }
}

std::vector<PushKindId> ShaderManager::InternPushKinds(const std::vector<std::string>& names)
{
    std::vector<PushKindId> ids;
    ids.reserve(names.size());
    for (const std::string& name : names) ids.push_back(push_kinds.Intern(name));
    return ids;
}

VertexShaderData* ShaderManager::CreateVertexShader(const std::string& name, const char* hlsl_path,
    const std::string& pool_name, const GeometryPool* pool, const std::vector<VertexFieldName>& fields,
    ResourceTag tags, const ShaderDefines& defines)
{
    return RegisterVertexShader(name, LoadOrCompileSPIRV(hlsl_path, SDL_SHADERCROSS_SHADERSTAGE_VERTEX, defines), pool_name, pool, fields, tags);
}

FragmentShaderData* ShaderManager::CreateFragmentShader(const std::string& name, const char* hlsl_path, ResourceTag tags, const ShaderDefines& defines)
{
    return RegisterFragmentShader(name, LoadOrCompileSPIRV(hlsl_path, SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT, defines), tags);
}

ComputeShaderData* ShaderManager::CreateComputeShader(const std::string& name, const char* hlsl_path, ResourceTag tags, const ShaderDefines& defines)
{
    return RegisterComputeShader(name, LoadOrCompileSPIRV(hlsl_path, SDL_SHADERCROSS_SHADERSTAGE_COMPUTE, defines), tags);
}

VertexShaderData* ShaderManager::RegisterVertexShader(const std::string& name, std::optional<ShaderSource> source,
    const std::string& pool_name, const GeometryPool* pool, const std::vector<VertexFieldName>& fields, ResourceTag tags)
{
    if (name.empty()) {
        Log::Warn("CreateVertexShader: empty name - shader NOT created.");
        return nullptr;
    }
    if (VertexShaderData* existing = vertex_shaders.Get(vertex_shaders.Find(name))) {
        Log::Warn("Vertex shader '{}' already exists, returning existing shader.", name);
        return existing;
    }
    if (!source) return nullptr;
    if (!pool) {
        Log::Warn("Vertex shader '{}': no geometry pool '{}' - shader NOT created.", name, pool_name);
        return nullptr;
    }
    if (fields.empty()) {
        Log::Warn("Vertex shader '{}': no fields of pool '{}' requested - shader NOT created.", name, pool_name);
        return nullptr;
    }
    if (fields.size() > SdlGpuLimits::VERTEX_ATTRIBUTES) {
        Log::Warn("Vertex shader '{}': requests {} fields of pool '{}', SDL allows at most {} vertex inputs - shader NOT created.",
            name, fields.size(), pool_name, SdlGpuLimits::VERTEX_ATTRIBUTES);
        return nullptr;
    }

    std::vector<VertexFieldId> field_ids;
    field_ids.reserve(fields.size());
    for (const VertexFieldName& field : fields) {
        field_ids.push_back(pool->FieldIdOf(field));
        if (!field_ids.back())
            Log::Warn("Vertex shader '{}': pool '{}' has no field '{}' - shader NOT created.", name, pool_name, field);
    }
    if (std::ranges::find(field_ids, VertexFieldId{}) != field_ids.end()) return nullptr;

    std::optional<VertexShaderData> vs = DescribeVertexShader(source->spv.get(), source->spv_size, source->path.c_str());
    if (!vs) return nullptr;
    // Рефлексия видит только прочитанные входы: поле под непрочитанный лишним не считается.
    bool inputs_covered = true;
    for (const StageVar& in : vs->shader_data.inputs) {
        if (in.location < field_ids.size()) continue;
        Log::Warn("Vertex shader '{}': reads input at location {}, but {} fields of pool '{}' are requested - shader NOT created.",
            name, in.location, field_ids.size(), pool_name);
        inputs_covered = false;
    }
    if (!inputs_covered) return nullptr;
    for (const StageVar& in : vs->shader_data.inputs) {
        const GeometryPool::Field& field = pool->Fields()[safe_i_u32(field_ids[in.location].v)];
        const std::string_view held = FormatNumberKind(field.format), read = InputNumberKind(in.type);
        if (read.empty() || read == held) continue;
        Log::Warn("Vertex shader '{}': input at location {} reads {}, but field '{}' of pool '{}' holds {} - the input value is undefined.",
            name, in.location, read, field.name, pool_name, held);
    }
    if (!PushesMatchUniformBlocks(name, source->pushes.size(), vs->shader_data.resources.num_uniform_buffers)) return nullptr;

    GeometryPool::VertexInput input = pool->InputFor(field_ids);
    vs->attributes = std::move(input.attributes);
    vs->vbs = std::move(input.vbs);
    vs->vertex_buffer_ids = std::move(input.buffers);
    vs->index_buffer_id = pool->IndexBuffer();
    vs->pool_name = pool_name;
    vs->vertex_field_ids = std::move(field_ids);
    vs->defines = std::move(source->defines);
    vs->push_kind_ids = InternPushKinds(source->pushes);
    vs->tags = tags;

    vs->shader_data.shader = CreateGpuShader(source->spv.get(), source->spv_size, SDL_SHADERCROSS_SHADERSTAGE_VERTEX, vs->shader_data, source->path.c_str());
    if (!vs->shader_data.shader) return nullptr;
    const VertexShaderId id = vertex_shaders.Intern(name);
    vertex_shaders.Put(id, std::make_unique<VertexShaderData>(std::move(*vs)));
    return vertex_shaders.Get(id);
}

FragmentShaderData* ShaderManager::RegisterFragmentShader(const std::string& name, std::optional<ShaderSource> source, ResourceTag tags)
{
    if (name.empty()) {
        Log::Warn("CreateFragmentShader: empty name - shader NOT created.");
        return nullptr;
    }
    if (FragmentShaderData* existing = fragment_shaders.Get(fragment_shaders.Find(name))) {
        Log::Warn("Fragment shader '{}' already exists, returning existing shader.", name);
        return existing;
    }
    if (!source) return nullptr;
    std::optional<FragmentShaderData> fs = DescribeFragmentShader(source->spv.get(), source->spv_size, source->path.c_str());
    if (!fs) return nullptr;
    if (!PushesMatchUniformBlocks(name, source->pushes.size(), fs->shader_data.resources.num_uniform_buffers)) return nullptr;
    fs->defines = std::move(source->defines);
    fs->push_kind_ids = InternPushKinds(source->pushes);
    fs->tags = tags;

    fs->shader_data.shader = CreateGpuShader(source->spv.get(), source->spv_size, SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT, fs->shader_data, source->path.c_str());
    if (!fs->shader_data.shader) return nullptr;
    const FragmentShaderId id = fragment_shaders.Intern(name);
    fragment_shaders.Put(id, std::make_unique<FragmentShaderData>(std::move(*fs)));
    return fragment_shaders.Get(id);
}

ComputeShaderData* ShaderManager::RegisterComputeShader(const std::string& name, std::optional<ShaderSource> source, ResourceTag tags)
{
    if (name.empty()) {
        Log::Warn("CreateComputeShader: empty name - shader NOT created.");
        return nullptr;
    }
    if (ComputeShaderData* existing = compute_shaders.Get(compute_shaders.Find(name))) {
        Log::Warn("Compute shader '{}' already exists, returning existing shader.", name);
        return existing;
    }
    if (!source) return nullptr;
    std::optional<ComputeShaderData> cs = DescribeComputeShader(source->spv.get(), source->spv_size, source->path.c_str());
    if (!cs) return nullptr;
    if (!PushesMatchUniformBlocks(name, source->pushes.size(), cs->num_uniform_buffers)) return nullptr;
    cs->defines = std::move(source->defines);
    cs->push_kind_ids = InternPushKinds(source->pushes);
    cs->tags = tags;

    cs->spv_code = source->spv.release();
    const ComputeShaderId id = compute_shaders.Intern(name);
    compute_shaders.Put(id, std::make_unique<ComputeShaderData>(std::move(*cs)));
    return compute_shaders.Get(id);
}

bool ShaderManager::MoveVertexShader(VertexShaderId from, VertexShaderId to, PassManager* pm)
{
    const VertexShaderData* vs = vertex_shaders.Get(from);
    if (!vs) return false;
    bool fits = true;
    for (int32_t i = 0; i < shader_programs.Count(); ++i) {
        const ShaderProgram* sp = shader_programs.At(i).object.get();
        if (!sp || sp->vs_id != to) continue;
        const FragmentShaderData* fs = fragment_shaders.Get(sp->fs_id);
        if (fs && !ShaderProgramFits(shader_programs.At(i).name, *sp, *vs, *fs, pm)) fits = false;
    }
    if (!fits) {
        Log::Warn("Vertex shader '{}': the new shader does not fit its programs - replacement refused.", vertex_shaders.NameOf(to));
        vertex_shaders.Drop(from);
        return false;
    }
    return vertex_shaders.Move(from, to);
}

bool ShaderManager::MoveFragmentShader(FragmentShaderId from, FragmentShaderId to, PassManager* pm)
{
    const FragmentShaderData* fs = fragment_shaders.Get(from);
    if (!fs) return false;
    bool fits = true;
    for (int32_t i = 0; i < shader_programs.Count(); ++i) {
        const ShaderProgram* sp = shader_programs.At(i).object.get();
        if (!sp || sp->fs_id != to) continue;
        const VertexShaderData* vs = vertex_shaders.Get(sp->vs_id);
        if (vs && !ShaderProgramFits(shader_programs.At(i).name, *sp, *vs, *fs, pm)) fits = false;
    }
    if (!fits) {
        Log::Warn("Fragment shader '{}': the new shader does not fit its programs - replacement refused.", fragment_shaders.NameOf(to));
        fragment_shaders.Drop(from);
        return false;
    }
    return fragment_shaders.Move(from, to);
}

bool ShaderManager::MoveComputeShader(ComputeShaderId from, ComputeShaderId to)
{
    const ComputeShaderData* cs = compute_shaders.Get(from);
    if (!cs) return false;
    bool fits = true;
    for (int32_t i = 0; i < compute_shader_programs.Count(); ++i) {
        const ComputeShaderProgram* csp = compute_shader_programs.At(i).object.get();
        if (csp && csp->cs_id == to && !ComputeProgramFits(compute_shader_programs.At(i).name, *csp, *cs)) fits = false;
    }
    if (!fits) {
        Log::Warn("Compute shader '{}': the new shader does not fit its programs - replacement refused.", compute_shaders.NameOf(to));
        DeleteComputeShader(from, NameSlot::Release);
        return false;
    }
    if (ComputeShaderData* old = compute_shaders.Get(to)) SDL_free(old->spv_code);
    return compute_shaders.Move(from, to);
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
        Log::Warn("Failed to reflect shader: {}", dbg_name);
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
    out.declares_point_size = metadata->declares_point_size;
    const std::string shader = dbg_name ? dbg_name : "";
    const SDL_ShaderCross_GraphicsShaderResourceInfo& resources = metadata->resource_info;
    const bool blocks_in_row = UniformBlocksInRow(shader, resources.num_uniform_buffers, metadata->uniform_buffer_binding_end);
    const bool resources_in_row = ResourcesInRow(shader, 't', {
        { "samplers", resources.num_samplers, metadata->sampler_binding_end },
        { "storage textures", resources.num_storage_textures, metadata->storage_texture_binding_end },
        { "storage buffers", resources.num_storage_buffers, metadata->storage_buffer_binding_end } });
    SDL_free(metadata);
    return blocks_in_row && resources_in_row;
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
        Log::Warn("Failed to create GPU shader: {}", dbg_name);
        return nullptr;
    }
    return RegisterGpuShader(key, raw);
}

std::optional<VertexShaderData> ShaderManager::DescribeVertexShader(
    const Uint8* spv, size_t spv_size, const char* dbg_name)
{
    VertexShaderData vs{};
    vs.source_path = dbg_name ? dbg_name : "";
    if (!ReflectGraphicsShader(spv, spv_size, dbg_name, vs.shader_data)) return std::nullopt;
    if (!GraphicsDeclaresWithinLimits(vs.source_path, vs.shader_data.resources)) return std::nullopt;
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
        Log::Warn("Failed to reflect compute shader: {}", dbg_name);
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

    bool fits = UniformBlocksInRow(cs.source_path, cs.num_uniform_buffers, metadata->uniform_buffer_binding_end);
    if (metadata->num_separate_samplers > 0) {
        Log::Warn("Shader '{}': reads {} samplers without [[vk::combinedImageSampler]] - their textures cannot be told "
            "from read-only storage textures - shader NOT created.", cs.source_path, metadata->num_separate_samplers);
        fits = false;
    }
    else {
        fits &= ResourcesInRow(cs.source_path, 't', {
            { "samplers", cs.num_samplers, metadata->sampler_binding_end },
            { "read-only storage textures", cs.num_readonly_storage_textures, metadata->readonly_storage_texture_binding_end },
            { "read-only storage buffers", cs.num_readonly_storage_buffers, metadata->readonly_storage_buffer_binding_end } });
        fits &= ResourcesInRow(cs.source_path, 'u', {
            { "read-write storage textures", cs.num_readwrite_storage_textures, metadata->readwrite_storage_texture_binding_end },
            { "read-write storage buffers", cs.num_readwrite_storage_buffers, metadata->readwrite_storage_buffer_binding_end } });
    }
    SDL_free(metadata);

    fits &= DeclaresWithinLimit(cs.source_path, "samplers", cs.num_samplers, SdlGpuLimits::SAMPLERS_PER_STAGE);
    fits &= DeclaresWithinLimit(cs.source_path, "read-only storage textures", cs.num_readonly_storage_textures, SdlGpuLimits::STORAGE_TEXTURES_PER_STAGE);
    fits &= DeclaresWithinLimit(cs.source_path, "read-only storage buffers", cs.num_readonly_storage_buffers, SdlGpuLimits::STORAGE_BUFFERS_PER_STAGE);
    fits &= DeclaresWithinLimit(cs.source_path, "read-write storage textures", cs.num_readwrite_storage_textures, SdlGpuLimits::COMPUTE_WRITE_TEXTURES);
    fits &= DeclaresWithinLimit(cs.source_path, "read-write storage buffers", cs.num_readwrite_storage_buffers, SdlGpuLimits::COMPUTE_WRITE_BUFFERS);
    fits &= DeclaresWithinLimit(cs.source_path, "uniform blocks", cs.num_uniform_buffers, SdlGpuLimits::UNIFORM_BUFFERS_PER_STAGE);
    if (!fits) return std::nullopt;
    return cs;
}
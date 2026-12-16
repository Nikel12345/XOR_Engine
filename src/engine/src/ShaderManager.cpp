#include "PCH.h"
#include "ShaderManager.h"
#include "BufferManager.h"
#include "TextureManager.h"
#include "PassManager.h"
#include "TextureData.h"
#include <filesystem>
#include <set>

ShaderManager::ShaderManager(SDL_GPUDevice* device, std::string spirv_target_env) {
    dev = device;
    m_spirvTargetEnv = std::move(spirv_target_env);

    SDL_ShaderCross_Init();

    m_compileProps = SDL_CreateProperties();
    if (!m_spirvTargetEnv.empty())
        SDL_SetStringProperty(m_compileProps, SDL_SHADERCROSS_PROP_SPIRV_TARGET_ENV_STRING, m_spirvTargetEnv.c_str());

    if (SDL_ShaderCross_GetDXCVersion(&m_dxcVersion[0], &m_dxcVersion[1], &m_dxcVersion[2]))
        Log::Info("[Shader] DXC {}.{}.{}, SPIR-V target env '{}'", m_dxcVersion[0], m_dxcVersion[1], m_dxcVersion[2],
            m_spirvTargetEnv.empty() ? "(DXC default)" : m_spirvTargetEnv);
    else
        Log::Warn("[Shader] DXC version query failed: {}", SDL_GetError());

    const char* base = SDL_GetBasePath();

    m_cacheBasePath = std::string(base) + "shaders/shader_cache";

    std::filesystem::create_directories(m_cacheBasePath);
    Log::Info("[Shader] Shader cache directory: {}", m_cacheBasePath);
    // base НЕ освобождать: в SDL3 строка принадлежит SDL, и SDL_free здесь даёт double free
    // на выходе у любого процесса, который зовёт SDL_Quit.
};

ShaderProgram* ShaderManager::CreateShaderProgram(
    const std::string& name, const ShaderProgramDescription& spd, const RenderPassName& render_pass_name,
    const std::string& vs_name, std::vector<BufferDataName> vertex_shader_buffer_names,
    const std::string& fs_name, std::vector<BufferDataName> fragment_shader_buffer_names,
    const std::vector<TextureSlotRole>& texture_slots, BufferManager* bm, PassManager* pm, ResourceTag tags)
{
    const ShaderProgramId id = shader_programs.Intern(name);
    if (!id) {
        Log::Warn("CreateShaderProgram: empty name - program NOT created.");
        return nullptr;
    }
    if (ShaderProgram* existing = shader_programs.Get(id)) {
        Log::Warn("Shader program '{}' already exists, returning existing program.", name);
        return existing;
    }

    auto program = std::make_unique<ShaderProgram>();
    program->vs_id = vertex_shaders.Intern(vs_name);
    program->fs_id = fragment_shaders.Intern(fs_name);

    program->render_pass_id = pm ? pm->RenderPassIdOf(render_pass_name) : RenderPassId{};
    if (!program->render_pass_id) {
        Log::Warn("CreateShaderProgram '{}': render pass '{}' not found - program NOT created.",
            name, render_pass_name);
        return nullptr;
    }

    auto buffer_ids = [&](const std::vector<BufferDataName>& names, const char* stage, std::vector<BufferId>& out) {
        for (const BufferDataName& n : names) {
            const BufferId buffer = bm ? bm->BufferIdOf(n) : BufferId{};
            if (!buffer) {
                Log::Warn("CreateShaderProgram '{}': {} buffer '{}' not found - program NOT created.",
                    name, stage, n);
                return false;
            }
            out.push_back(buffer);
        }
        return true;
    };
    if (!buffer_ids(vertex_shader_buffer_names, "vertex", program->vertex_shader_buffer_ids)
        || !buffer_ids(fragment_shader_buffer_names, "fragment", program->fragment_shader_buffer_ids))
        return nullptr;

	program->required_slots.reserve(texture_slots.size());
	for (TextureSlotRole role : texture_slots) {
		if (std::find(program->required_slots.begin(), program->required_slots.end(), role) != program->required_slots.end()) {
			Log::Warn("ShaderManager::CreateShaderProgram '{}': duplicate texture slot role {} - skipped", name, static_cast<int>(role));
			continue;
		}
		program->required_slots.push_back(role);
	}
	program->spd = spd;
    program->debug_name = name;
    program->tags = tags;

    const VertexShaderData* vs = vertex_shaders.Get(program->vs_id);
    const FragmentShaderData* fs = fragment_shaders.Get(program->fs_id);
    if (!vs || !fs) {
        Log::Warn("CreateShaderProgram '{}': {} shader '{}' not found - program NOT created.",
            name, vs ? "fragment" : "vertex", (vs ? fs_name : vs_name));
        return nullptr;
    }
    if (!ShaderProgramFits(name, *program, *vs, *fs, pm)) {
        Log::Warn("CreateShaderProgram '{}': program NOT created.", name);
        return nullptr;
    }

    for (BufferId buffer : program->vertex_shader_buffer_ids)
        bm->GetBufferData(buffer)->usage |= SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
    for (BufferId buffer : program->fragment_shader_buffer_ids)
        bm->GetBufferData(buffer)->usage |= SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;

    ShaderProgram* ptr = program.get();

    shader_programs.Put(id, std::move(program));
    return ptr;
}

bool ShaderManager::MoveShaderProgram(ShaderProgramId from, ShaderProgramId to)
{
    if (!shader_programs.Move(from, to)) return false;
    shader_programs.Get(to)->debug_name = shader_programs.NameOf(to);
    return true;
}

ComputeShaderProgram* ShaderManager::CreateComputeShaderProgram(const std::string& name, const std::string& cs_name,
    std::vector<BufferDataName> rw_storage_buffers, std::vector<BufferDataName> ro_storage_buffers,
    std::vector<ComputeRWTextureBindingParametr> rw_storage_textures,
    std::vector<AtlasName> ro_storage_textures,
    std::vector<AtlasName> texture_samplers,
    const ComputePassName& compute_pass_name,
    BufferManager* bm, TextureManager* tm, PassManager* pm, ResourceTag tags)
{
    if (name.empty()) {
        Log::Warn("CreateComputeShaderProgram: empty name - program NOT created.");
        return nullptr;
    }
    if (ComputeShaderProgram* existing = compute_shader_programs.Get(compute_shader_programs.Find(name))) {
        Log::Warn("Compute shader program '{}' already exists, returning existing.", name);
        return existing;
    }

    auto result = std::make_unique<ComputeShaderProgram>();
    result->cs_id = compute_shaders.Intern(cs_name);
    result->compute_pass_id = pm ? pm->ComputePassIdOf(compute_pass_name) : ComputePassId{};
    if (!result->compute_pass_id) {
        Log::Warn("CreateComputeShaderProgram '{}': compute pass '{}' not found - program NOT created.",
            name, compute_pass_name);
        return nullptr;
    }
    result->debug_name = name;

    result->tags = tags;

    auto buffer_ids = [&](const std::vector<BufferDataName>& names, const char* kind, std::vector<BufferId>& out) {
        for (const BufferDataName& n : names) {
            const BufferId buffer = bm ? bm->BufferIdOf(n) : BufferId{};
            if (!buffer) {
                Log::Warn("CreateComputeShaderProgram '{}': {} storage buffer '{}' not found - program NOT created.",
                    name, kind, n);
                return false;
            }
            out.push_back(buffer);
        }
        return true;
    };
    auto atlas_id = [&](const AtlasName& n, const char* kind) {
        const AtlasId atlas = tm ? tm->AtlasIdOf(n) : AtlasId{};
        if (!atlas)
            Log::Warn("CreateComputeShaderProgram '{}': {} atlas '{}' not found - program NOT created.",
                name, kind, n);
        return atlas;
    };
    auto atlas_ids = [&](const std::vector<AtlasName>& names, const char* kind, std::vector<AtlasId>& out) {
        for (const AtlasName& n : names) {
            const AtlasId atlas = atlas_id(n, kind);
            if (!atlas) return false;
            out.push_back(atlas);
        }
        return true;
    };

    if (!buffer_ids(rw_storage_buffers, "rw", result->rw_storage_buffer_ids)
        || !buffer_ids(ro_storage_buffers, "ro", result->ro_storage_buffer_ids)
        || !atlas_ids(ro_storage_textures, "ro", result->ro_storage_texture_ids)
        || !atlas_ids(texture_samplers, "sampler", result->texture_sampler_ids))
        return nullptr;
    for (const ComputeRWTextureBindingParametr& b : rw_storage_textures) {
        const AtlasId atlas = atlas_id(b.texture_atlas, "rw");
        if (!atlas) return nullptr;
        const SDL_GPUTextureCreateInfo& tci = tm->GetTextureAtlas(atlas)->tci;
        if (b.mip_level >= tci.num_levels || b.layer >= tci.layer_count_or_depth) {
            Log::Warn("CreateComputeShaderProgram '{}': rw atlas '{}' has {} mips and {} layers, program asks mip {} layer {} - program NOT created.",
                name, b.texture_atlas, tci.num_levels, tci.layer_count_or_depth, b.mip_level, b.layer);
            return nullptr;
        }
        result->rw_storage_textures.push_back({ atlas, b.mip_level, b.layer, b.need_simultaneous });
    }

    const ComputeShaderData* cs = compute_shaders.Get(result->cs_id);
    if (!cs) {
        Log::Warn("CreateComputeShaderProgram '{}': compute shader '{}' not found - program NOT created.",
            name, cs_name);
        return nullptr;
    }
    if (!ComputeProgramFits(name, *result, *cs)) {
        Log::Warn("CreateComputeShaderProgram '{}': program NOT created.", name);
        return nullptr;
    }

    for (BufferId buffer : result->ro_storage_buffer_ids)
        bm->GetBufferData(buffer)->usage |= SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
    for (BufferId buffer : result->rw_storage_buffer_ids)
        bm->GetBufferData(buffer)->usage |= SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;

    for (AtlasId atlas : result->ro_storage_texture_ids)
        tm->GetTextureAtlas(atlas)->tci.usage |= SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_READ;
    for (const ComputeRWTextureBinding& b : result->rw_storage_textures) {
        TextureAtlas* a = tm->GetTextureAtlas(b.texture_atlas);
        a->tci.usage |= SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
        if (b.need_simultaneous)
            a->tci.usage |= SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE;
    }
    for (AtlasId atlas : result->texture_sampler_ids)
        tm->GetTextureAtlas(atlas)->tci.usage |= SDL_GPU_TEXTUREUSAGE_SAMPLER;


    ComputeShaderProgram* ptr = result.get();
    compute_shader_programs.Put(compute_shader_programs.Intern(name), std::move(result));
    return ptr;
}

namespace {
    // Лишний бинд безвреден: SDL проверяет на дроу только слоты, которые объявил шейдер.
    bool BindsDeclared(const std::string& program, const char* resource, Uint32 declared, size_t bound)
    {
        if (declared <= bound) return true;
        Log::Warn("Program '{}': shader declares {} {}, program binds {}.",
            program, declared, resource, bound);
        return false;
    }

    bool BindsWithinLimit(const std::string& program, const char* resource, size_t bound, size_t limit)
    {
        if (bound <= limit) return true;
        Log::Warn("Program '{}': binds {} {}, SDL allows at most {}.", program, bound, resource, limit);
        return false;
    }

    bool IsIntegerFormat(SDL_GPUTextureFormat format)
    {
        switch (format) {
        case SDL_GPU_TEXTUREFORMAT_R8_UINT:  case SDL_GPU_TEXTUREFORMAT_R8G8_UINT:  case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UINT:
        case SDL_GPU_TEXTUREFORMAT_R16_UINT: case SDL_GPU_TEXTUREFORMAT_R16G16_UINT: case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UINT:
        case SDL_GPU_TEXTUREFORMAT_R32_UINT: case SDL_GPU_TEXTUREFORMAT_R32G32_UINT: case SDL_GPU_TEXTUREFORMAT_R32G32B32A32_UINT:
        case SDL_GPU_TEXTUREFORMAT_R8_INT:   case SDL_GPU_TEXTUREFORMAT_R8G8_INT:   case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_INT:
        case SDL_GPU_TEXTUREFORMAT_R16_INT:  case SDL_GPU_TEXTUREFORMAT_R16G16_INT:  case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_INT:
        case SDL_GPU_TEXTUREFORMAT_R32_INT:  case SDL_GPU_TEXTUREFORMAT_R32G32_INT:  case SDL_GPU_TEXTUREFORMAT_R32G32B32A32_INT:
            return true;
        default:
            return false;
        }
    }
}

bool ShaderManager::ShaderProgramFits(const std::string& sp_name, const ShaderProgram& sp,
    const VertexShaderData& vs, const FragmentShaderData& fs, PassManager* pm) const
{
    const RenderPassStep* pass = pm ? pm->GetRenderPassStep(sp.render_pass_id) : nullptr;
    if (!pass) {
        Log::Warn("Program '{}': render pass not found.", sp_name);
        return false;
    }
    using ShaderBase::StageVar;
    const ShaderBase::ShaderData& v = vs.shader_data;
    const ShaderBase::ShaderData& f = fs.shader_data;
    bool fits = true;

    const size_t targets = pass->renderPassTexsData.color_targets.size();
    const bool outputs_match = f.outputs.size() == targets
        && std::ranges::all_of(f.outputs, [targets](const StageVar& o) { return o.location < targets; });
    if (!outputs_match) {
        Log::Warn("Program '{}': fragment shader writes {} targets, pass '{}' has {}.",
            sp_name, f.outputs.size(), pm->RenderPassNameOf(sp.render_pass_id), targets);
        fits = false;
    }

    if (sp.spd.color_blend) {
        const std::vector<ColorTarget>& color_targets = pass->renderPassTexsData.color_targets;
        for (size_t t = 0; t < color_targets.size(); ++t) {
            if (!IsIntegerFormat(color_targets[t].atlas->tci.format)) continue;
            Log::Warn("Program '{}': blends, but color target {} of pass '{}' has an integer format, which cannot blend.",
                sp_name, t, pm->RenderPassNameOf(sp.render_pass_id));
            fits = false;
        }
    }

    const RasterizerStateBiasParams& bias = sp.spd.rasterizer_bias;
    if (!std::isfinite(bias.depth_bias_constant_factor) || !std::isfinite(bias.depth_bias_slope_factor)
        || !std::isfinite(bias.depth_bias_clamp)) {
        Log::Warn("Program '{}': depth bias is not a finite number.", sp_name);
        fits = false;
    }

    if (sp.spd.primitive_type == SDL_GPU_PRIMITIVETYPE_POINTLIST && !v.declares_point_size) {
        Log::Warn("Program '{}': draws points, but the vertex shader does not write PointSize ([[vk::builtin(\"PointSize\")]]).",
            sp_name);
        fits = false;
    }

    for (const StageVar& in : f.inputs) {
        const auto out = std::ranges::find(v.outputs, in.location, &StageVar::location);
        if (out != v.outputs.end() && out->type == in.type && out->components >= in.components) continue;
        Log::Warn("Program '{}': fragment input at location {} is not written by the vertex shader with a matching type.",
            sp_name, in.location);
        fits = false;
    }

    fits &= BindsDeclared(sp_name, "vertex storage buffers", v.resources.num_storage_buffers, sp.vertex_shader_buffer_ids.size());
    fits &= BindsDeclared(sp_name, "vertex samplers", v.resources.num_samplers, 0);
    fits &= BindsDeclared(sp_name, "vertex storage textures (graphics binds none; next to combined samplers a SamplerState "
        "without [[vk::combinedImageSampler]] turns its texture into one)", v.resources.num_storage_textures, 0);
    fits &= BindsDeclared(sp_name, "fragment storage buffers", f.resources.num_storage_buffers, sp.fragment_shader_buffer_ids.size());
    const size_t fragment_samplers = pass->global_texture_bindings.size() + sp.required_slots.size();
    fits &= BindsDeclared(sp_name, "fragment samplers (pass global textures + texture slots)", f.resources.num_samplers, fragment_samplers);
    if (sp.required_slots.size() > MAX_SLOTS) {
        Log::Warn("Program '{}': {} texture slots, the slot layout holds at most MAX_SLOTS = {}.",
            sp_name, sp.required_slots.size(), MAX_SLOTS);
        fits = false;
    }
    fits &= BindsDeclared(sp_name, "fragment storage textures (graphics binds none; next to combined samplers a SamplerState "
        "without [[vk::combinedImageSampler]] turns its texture into one)", f.resources.num_storage_textures, 0);

    fits &= BindsWithinLimit(sp_name, "vertex storage buffers", sp.vertex_shader_buffer_ids.size(), SdlGpuLimits::STORAGE_BUFFERS_PER_STAGE);
    fits &= BindsWithinLimit(sp_name, "fragment storage buffers", sp.fragment_shader_buffer_ids.size(), SdlGpuLimits::STORAGE_BUFFERS_PER_STAGE);
    fits &= BindsWithinLimit(sp_name, "fragment samplers (pass global textures + texture slots)", fragment_samplers, SdlGpuLimits::SAMPLERS_PER_STAGE);
    return fits;
}

bool ShaderManager::ComputeProgramFits(const std::string& csp_name, const ComputeShaderProgram& csp, const ComputeShaderData& cs) const
{
    bool fits = true;
    fits &= BindsDeclared(csp_name, "samplers", cs.num_samplers, csp.texture_sampler_ids.size());
    fits &= BindsDeclared(csp_name, "read-only storage textures", cs.num_readonly_storage_textures, csp.ro_storage_texture_ids.size());
    fits &= BindsDeclared(csp_name, "read-only storage buffers", cs.num_readonly_storage_buffers, csp.ro_storage_buffer_ids.size());
    fits &= BindsDeclared(csp_name, "read-write storage textures", cs.num_readwrite_storage_textures, csp.rw_storage_textures.size());
    fits &= BindsDeclared(csp_name, "read-write storage buffers", cs.num_readwrite_storage_buffers, csp.rw_storage_buffer_ids.size());

    fits &= BindsWithinLimit(csp_name, "samplers", csp.texture_sampler_ids.size(), SdlGpuLimits::SAMPLERS_PER_STAGE);
    fits &= BindsWithinLimit(csp_name, "read-only storage textures", csp.ro_storage_texture_ids.size(), SdlGpuLimits::STORAGE_TEXTURES_PER_STAGE);
    fits &= BindsWithinLimit(csp_name, "read-only storage buffers", csp.ro_storage_buffer_ids.size(), SdlGpuLimits::STORAGE_BUFFERS_PER_STAGE);
    fits &= BindsWithinLimit(csp_name, "read-write storage textures", csp.rw_storage_textures.size(), SdlGpuLimits::COMPUTE_WRITE_TEXTURES);
    fits &= BindsWithinLimit(csp_name, "read-write storage buffers", csp.rw_storage_buffer_ids.size(), SdlGpuLimits::COMPUTE_WRITE_BUFFERS);
    return fits;
}


namespace {
    template <class ProgramId>
    void PutProgramPush(std::vector<ProgramPush<ProgramId>>& pushes, ProgramId program, PushKindId kind, PushFunc fn)
    {
        for (ProgramPush<ProgramId>& push : pushes)
            if (push.program == program && push.kind == kind) { push.fn = std::move(fn); return; }
        pushes.push_back({ program, kind, std::move(fn) });
    }
}

void ShaderManager::CreatePushInstruction(const std::string& sp_name, const std::string& kind, PushFunc fn)
{
    const ShaderProgramId program = shader_programs.Find(sp_name);
    const ShaderProgram* sp = shader_programs.Get(program);
    if (!sp) {
        Log::Warn("CreatePushInstruction: program '{}' not found - push '{}' NOT registered.", sp_name, kind);
        return;
    }
    const PushKindId kind_id = push_kinds.Intern(kind);
    auto has_marker = [kind_id](const auto* shader) {
        return shader && std::ranges::find(shader->push_kind_ids, kind_id) != shader->push_kind_ids.end();
    };
    if (!has_marker(vertex_shaders.Get(sp->vs_id)) && !has_marker(fragment_shaders.Get(sp->fs_id))) {
        Log::Warn("CreatePushInstruction: shaders of program '{}' have no marker '//@push {}' - push NOT registered.",
            sp_name, kind);
        return;
    }
    PutProgramPush(program_pushes, program, kind_id, std::move(fn));
}

void ShaderManager::CreateComputePushInstruction(const std::string& csp_name, const std::string& kind, PushFunc fn)
{
    const ComputeProgramId program = compute_shader_programs.Find(csp_name);
    const ComputeShaderProgram* csp = compute_shader_programs.Get(program);
    if (!csp) {
        Log::Warn("CreateComputePushInstruction: program '{}' not found - push '{}' NOT registered.", csp_name, kind);
        return;
    }
    const PushKindId kind_id = push_kinds.Intern(kind);
    const ComputeShaderData* cs = compute_shaders.Get(csp->cs_id);
    if (!cs || std::ranges::find(cs->push_kind_ids, kind_id) == cs->push_kind_ids.end()) {
        Log::Warn("CreateComputePushInstruction: shader of program '{}' has no marker '//@push {}' - push NOT registered.",
            csp_name, kind);
        return;
    }
    PutProgramPush(compute_program_pushes, program, kind_id, std::move(fn));
}

void ShaderManager::CreateDispatchInstruction(const std::string& csp_name, DispatchFunc fn)
{
    dispatch_instructions_[csp_name] = std::move(fn);
}

template <class ProgramId>
bool ShaderManager::AddKindInstructions(PushInstructions& out, PushStage stage, const std::vector<PushKindId>& kinds,
    const std::vector<ProgramPush<ProgramId>>& overrides, ProgramId program, std::type_index pass_state_struct,
    const std::string& program_name, const std::string& shader_name) const
{
    for (size_t slot = 0; slot < kinds.size(); ++slot) {
        const PushFunc* fn = nullptr;
        for (const ProgramPush<ProgramId>& push : overrides)
            if (push.program == program && push.kind == kinds[slot]) fn = &push.fn;
        const bool overridden = fn != nullptr;
        if (!fn) fn = push_kinds.Get(kinds[slot]);
        if (!fn) {
            Log::Warn("Program '{}': marker '//@push {}' in shader '{}' has no push function - program skipped.",
                program_name, push_kinds.NameOf(kinds[slot]), shader_name);
            return false;
        }
        auto state = push_state_structs.find(kinds[slot]);
        if (!overridden && state != push_state_structs.end() && state->second != pass_state_struct) {
            Log::Warn("Program '{}': marker '//@push {}' in shader '{}' reads the pass state as '{}', but the program's pass "
                "holds '{}' - program skipped.",
                program_name, push_kinds.NameOf(kinds[slot]), shader_name,
                state->second.name(), pass_state_struct == typeid(void) ? "no state" : pass_state_struct.name());
            return false;
        }
        out.push_back({ stage, safe_u32(slot), *fn });
    }
    return true;
}

std::optional<PushInstructions> ShaderManager::CollectPushInstructions(const std::string& sp_name, std::type_index pass_state_struct) const
{
    const ShaderProgramId program = shader_programs.Find(sp_name);
    const ShaderProgram* sp = shader_programs.Get(program);
    if (!sp) return std::nullopt;
    const VertexShaderData* vs = vertex_shaders.Get(sp->vs_id);
    const FragmentShaderData* fs = fragment_shaders.Get(sp->fs_id);

    PushInstructions out;
    if (vs && !AddKindInstructions(out, PushStage::Vertex, vs->push_kind_ids, program_pushes, program, pass_state_struct,
                                   sp_name, vertex_shaders.NameOf(sp->vs_id)))
        return std::nullopt;
    if (fs && !AddKindInstructions(out, PushStage::Fragment, fs->push_kind_ids, program_pushes, program, pass_state_struct,
                                   sp_name, fragment_shaders.NameOf(sp->fs_id)))
        return std::nullopt;
    return out;
}

std::optional<PushInstructions> ShaderManager::CollectComputePushInstructions(const std::string& csp_name, std::type_index pass_state_struct) const
{
    const ComputeProgramId program = compute_shader_programs.Find(csp_name);
    const ComputeShaderProgram* csp = compute_shader_programs.Get(program);
    if (!csp) return std::nullopt;

    PushInstructions out;
    if (const ComputeShaderData* cs = compute_shaders.Get(csp->cs_id))
        if (!AddKindInstructions(out, PushStage::Compute, cs->push_kind_ids, compute_program_pushes, program, pass_state_struct,
                                 csp_name, compute_shaders.NameOf(csp->cs_id)))
            return std::nullopt;
    return out;
}

bool ShaderManager::RegisterPushKind(const std::string& kind, PushFunc fn)
{
    const PushKindId id = push_kinds.Intern(kind);
    if (push_kinds.Get(id)) {
        Log::Warn("RegisterPushKind: '{}' already has a push function - the new one is not registered. To push other data "
            "for marker '//@push {}', do not call the set that registers it (engine pushes: DefaultShaderProgramSet).",
            kind, kind);
        return false;
    }
    push_kinds.Put(id, std::make_unique<PushFunc>(std::move(fn)));
    return true;
}

ShaderManager::DispatchFunc ShaderManager::GetDispatchInstruction(const std::string& csp_name) const
{
    auto it = dispatch_instructions_.find(csp_name);
    return it != dispatch_instructions_.end() ? it->second : DispatchFunc{};
}

void ShaderManager::ReportOrphanCodeBindings()
{
    std::set<std::string> orphans;
    for (const auto& [name, fn] : dispatch_instructions_)
        if (!GetComputeShaderProgram(name, true)) orphans.insert(name);

    if (!orphans.empty()) {
        std::string list;
        for (const std::string& n : orphans) { if (!list.empty()) list += ", "; list += n; }
        Log::Warn("ShaderManager: dispatch funcs without a program: {}", list);
    }
}

size_t ShaderManager::ClearSceneShaders()
{
    size_t removed = 0;

    for (int32_t i = 0; i < shader_programs.Count(); ++i) {
        const ShaderProgram* sp = shader_programs.At(i).object.get();
        if (sp && !HasTag(sp->tags, ResourceTag::CodeOwned)) removed += shader_programs.Drop(ShaderProgramId{ i }) ? 1 : 0;
    }
    for (int32_t i = 0; i < compute_shader_programs.Count(); ++i) {
        const ComputeShaderProgram* csp = compute_shader_programs.At(i).object.get();
        if (csp && !HasTag(csp->tags, ResourceTag::CodeOwned)) removed += compute_shader_programs.Drop(ComputeProgramId{ i }) ? 1 : 0;
    }
    std::erase_if(program_pushes, [this](const auto& push) { return !shader_programs.Get(push.program); });
    std::erase_if(compute_program_pushes, [this](const auto& push) { return !compute_shader_programs.Get(push.program); });

    auto doomed = [](const auto& registry) {
        std::vector<decltype(registry.Find(""))> out;
        for (int32_t i = 0; i < registry.Count(); ++i) {
            const auto* data = registry.At(i).object.get();
            if (data && !HasTag(data->tags, ResourceTag::CodeOwned))
                out.push_back({ i });
        }
        return out;
    };
    for (VertexShaderId id : doomed(vertex_shaders))   removed += DeleteVertexShader(id, NameSlot::Release) ? 1 : 0;
    for (FragmentShaderId id : doomed(fragment_shaders)) removed += DeleteFragmentShader(id, NameSlot::Release) ? 1 : 0;
    for (ComputeShaderId id : doomed(compute_shaders))  removed += DeleteComputeShader(id, NameSlot::Release) ? 1 : 0;
    return removed;
}

const ShaderProgram* ShaderManager::GetShaderProgram(const ShaderName& name, bool no_log) const
{
    const ShaderProgram* sp = shader_programs.Get(shader_programs.Find(name));
    if (!sp && !no_log) Log::Warn("Shader program '{}' not found.", name);
    return sp;
}

VertexShaderData* ShaderManager::GetVertexShader(const std::string& name)
{
    return vertex_shaders.Get(vertex_shaders.Find(name));
}

FragmentShaderData* ShaderManager::GetFragmentShader(const std::string& name)
{
    return fragment_shaders.Get(fragment_shaders.Find(name));
}

ComputeShaderData* ShaderManager::GetComputeShader(const std::string& name)
{
    return compute_shaders.Get(compute_shaders.Find(name));
}

bool ShaderManager::DeleteComputeShader(ComputeShaderId id, NameSlot slot)
{
    if (IsComputeShaderUsed(id)) {
        Log::Warn("ShaderManager: compute shader '{}' is used by a compute program - delete refused", compute_shaders.NameOf(id));
        return false;
    }
    ComputeShaderData* cs = compute_shaders.Get(id);
    if (!cs) return false;
    if (cs->spv_code) SDL_free(cs->spv_code);
    return Release(compute_shaders, id, slot);
}

const ComputeShaderProgram* ShaderManager::GetComputeShaderProgram(const std::string& name, bool no_log) const
{
    const ComputeShaderProgram* csp = compute_shader_programs.Get(compute_shader_programs.Find(name));
    if (!csp && !no_log) Log::Warn("Compute program '{}' not found.", name);
    return csp;
}

ShaderManager::~ShaderManager()
{
    for (int32_t i = 0; i < compute_shaders.Count(); ++i) {
        ComputeShaderData* cs = compute_shaders.At(i).object.get();
        if (cs && cs->spv_code) SDL_free(cs->spv_code);
	}
	// Явного SDL_ReleaseGPUShader нет: шарящийся vs словил бы double-free. Шейдеры отпускают
	// реестры при разрушении членов — device к этому моменту ещё жив (см. ~Engine).
	for (int32_t i = 0; i < shader_programs.Count(); ++i) shader_programs.Clear(ShaderProgramId{ i });
	SDL_DestroyProperties(m_compileProps);
	SDL_ShaderCross_Quit();
}

ShaderProgramDescription* ShaderProgramDescription::BehavesAsShadowCaster() {
    depth_test = true;  depth_write = true;
    depth_clip = false;
    color_blend = false;
    cull_mode = SDL_GPU_CULLMODE_NONE;
    return this;
}
ShaderProgramDescription* ShaderProgramDescription::BehavesAsOpaqueGeometry() {
    depth_test = true;  depth_write = true;
    depth_clip = true;
    color_blend = false;
    cull_mode = SDL_GPU_CULLMODE_NONE;
    return this;
}
ShaderProgramDescription* ShaderProgramDescription::BehavesAsTransparentGeometry() {
    depth_test = true;  depth_write = false;
    depth_clip = true;
    color_blend = true;
    cull_mode = SDL_GPU_CULLMODE_NONE;
    return this;
}
ShaderProgramDescription* ShaderProgramDescription::BehavesAsDepthPrepass() {
    depth_test = true;  depth_write = true;
    depth_clip = true;
    cull_mode = SDL_GPU_CULLMODE_NONE;
    return this;
}
ShaderProgramDescription* ShaderProgramDescription::BehavesAsFullscreenEffect() {
    depth_test = false; depth_write = false;
    depth_clip = true;
    color_blend = false;
    cull_mode = SDL_GPU_CULLMODE_NONE;
    return this;
}
// UI-оверлей: перекрытие решает Z (depth_test+write ON), прозрачность — блендом, а прозрачные
// пиксели ОТБРАСЫВАЮТСЯ в шейдере (clip) — иначе depth_write запечатал бы дыры.
ShaderProgramDescription* ShaderProgramDescription::BehavesAsUIOverlay() {
    depth_test = true;  depth_write = true;
    depth_clip = true;
    color_blend = true;
    cull_mode = SDL_GPU_CULLMODE_NONE;
    return this;
}
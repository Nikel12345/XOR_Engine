#include "PCH.h"
#include "BatchBuilder.h"
#include "BaseComponents.h"
#include "RenderCommandData.h"
#include "RenderSnapshot.h"
#include "PipeManager.h"
#include "PassManager.h"
#include "ShaderManager.h"
#include "TextureManager.h"
#include "BufferManager.h"
#include "ModelManager.h"
#include "MaterialManager.h"
#include "ModelData.h"
#include "TextureData.h"
#include "EngineProfiler.h"
#include <bit>

using namespace BatchKeys;
using namespace ShaderBase;

struct MatSpLayout {
    ShaderProgramId                           sp_id;
    const ShaderProgram*                      sp = nullptr;
    const RenderPassStep*                     pass = nullptr;
    std::shared_ptr<SDL_GPUGraphicsPipeline>  pipeline;
    std::shared_ptr<std::vector<uint8_t>>     params;
    std::vector<UVL_Block>                    uvl;
    std::vector<TextureAtlas*>                slot_atlases;
    SlotWord                slot[MAX_SLOTS] = {};
    MatSpKey                res_key = 0;
    GpuResourceBatchKey     gpu_resource_key = 0;
    bool                    variative = false;
};


CommandBatchKey HashCommandBatchKey(ModelId model, uint32_t submesh_index) {
    CommandBatchKey key = std::hash<ModelId>{}(model);
    key ^= static_cast<CommandBatchKey>(submesh_index) + 0x9e3779b97f4a7c15ull + (key << 6) + (key >> 2);

    key ^= key >> 33;
    key *= 0xff51afd7ed558ccd;
    key ^= key >> 33;
    key *= 0xc4ceb9fe1a85ec53;
    key ^= key >> 33;

    return key;
}

static inline uint64_t MixKey(uint64_t key) {
    key ^= key >> 33;
    key *= 0xff51afd7ed558ccd;
    key ^= key >> 33;
    key *= 0xc4ceb9fe1a85ec53;
    key ^= key >> 33;
    return key;
}

MatSpKey HashMatSpResources(ShaderProgramId push_source, const ShaderProgram* sp,
                            const std::vector<uint8_t>* params, const SlotWord* slot_words,
                            const std::vector<const TextureHandle*>& block_handles) {
    if (!sp) {
        return 0xFFFFFFFFFFFFFFFFull;
    }
    MatSpKey key = 0;
    const size_t slot_count = std::min<size_t>(sp->required_slots.size(), MAX_SLOTS);
    for (size_t s = 0; s < slot_count; ++s) {
        key += static_cast<MatSpKey>(sp->required_slots[s]) + 0x9e3779b97f4a7c15ull;
        key ^= static_cast<MatSpKey>(slot_words[s].base)
             | (static_cast<MatSpKey>(slot_words[s].cell) << 16)
             | (static_cast<MatSpKey>(slot_words[s].count) << 24);
        key *= 0xff51afd7ed558ccd;
        key ^= key >> 29;
    }
    for (const TextureHandle* h : block_handles) {
        key ^= reinterpret_cast<MatSpKey>(h);
        key *= 0xff51afd7ed558ccd;
        key ^= key >> 29;
    }
    if (params && !params->empty()) key ^= reinterpret_cast<MatSpKey>(params);
    key = MixKey(key ^ (std::hash<ShaderProgramId>{}(push_source) + 0x9e3779b97f4a7c15ull));
    return MixKey(key);
}

TextureBatchKey HashTextureBatchKey(MatSpKey res_key, uint32_t material_index) {
    return MixKey(res_key ^ (static_cast<TextureBatchKey>(material_index) + 0x9e3779b97f4a7c15ull));
}

GpuResourceBatchKey HashGpuResourceBatchKey(const std::vector<BufferId>& vertex_storage_buffers,
                                            const std::vector<BufferId>& fragment_storage_buffers,
                                            const std::vector<const TextureHandle*>& block_handles) {
    GpuResourceBatchKey key = 0;
    auto mix = [&key](GpuResourceBatchKey v) {
        key ^= v;
        key *= 0xff51afd7ed558ccd;
        key ^= key >> 29;
    };
    auto mix_buffers = [&mix](const std::vector<BufferId>& ids) {
        mix(ids.size());
        for (BufferId id : ids) mix(std::hash<BufferId>{}(id));
    };
    mix_buffers(vertex_storage_buffers);
    mix_buffers(fragment_storage_buffers);
    for (const TextureHandle* h : block_handles) mix(reinterpret_cast<GpuResourceBatchKey>(h ? h->atlas : nullptr));
    return MixKey(key);
}

static bool HasGpuBuffers(const BufferData& data) {
    const int bodies = data.type == BufferDataType::Static ? 1 : BUFFERING_LEVEL;
    return std::all_of(data.buffers, data.buffers + bodies, [](const SDL_GPUBuffer* buffer) { return buffer != nullptr; });
}

ShaderBatchKey HashShaderBatchKey(const SDL_GPUGraphicsPipeline* pipeline) {
    return MixKey(reinterpret_cast<ShaderBatchKey>(pipeline));
}

BatchBuilder::BatchBuilder()
{
}

void BatchBuilder::SetDummyTexture(const std::string& name, TextureManager* tm)
{
    if (!tm) return;
    dummy_texture = tm->InternTexture(name);
    const TextureHandle* handle = tm->GetTextureHandle(dummy_texture);
    if (!handle) return;
    TextureAtlas* atlas = handle->atlas;
    if (!atlas) return;

    if (atlas->texture_binding.texture && !(atlas->tci.usage & SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "USAGE VIOLATION: dummy texture '%s' lives in atlas '%s', whose GPU texture was ALREADY "
            "CREATED without SDL_GPU_TEXTUREUSAGE_SAMPLER. It IS bound as a fragment sampler "
            "(fallback for missing material slots) - the bind will abort. "
            "Declare SAMPLER at atlas creation.",
            name.c_str(), tm->AtlasNameOf(atlas).c_str());
    }

    // Своего материала у dummy нет, поэтому SAMPLER его атласу объявляем здесь.
    atlas->tci.usage |= SDL_GPU_TEXTUREUSAGE_SAMPLER;
}

MatSpLayout BatchBuilder::BuildMatSpLayout(PipeManager* pm, PassManager* pass_manager, TextureManager* tm,
    ShaderManager* sm, const Material& material, const std::string& material_name, const SpBinding& binding) const
{
    const ShaderProgram& sp = *sm->GetShaderProgram(binding.sp);
    const TextureHandle* dummy = tm ? tm->GetTextureHandle(dummy_texture) : nullptr;
    if (dummy && !dummy->atlas) dummy = nullptr;

    const VariativeRoles cells = CollectVariativeRoles(material);
    std::vector<const TextureHandle*> block_handles;

    MatSpLayout lay{};
    lay.sp_id = binding.sp;
    lay.sp = &sp;
    lay.pass = pass_manager->GetRenderPassStep(sp.render_pass_id);
    lay.pipeline = pm->GetGraphicsPipeline(sp, sm, pass_manager, true);
    if (binding.params && !binding.params->empty()) lay.params = binding.params;
    lay.uvl.reserve(sp.required_slots.size());
    lay.slot_atlases.reserve(sp.required_slots.size());

    for (size_t s = 0; s < sp.required_slots.size(); ++s) {
        const TextureSlotRole role = sp.required_slots[s];
        auto it = material.textures.find(role);
        const std::vector<TextureId>* names =
            (it != material.textures.end()) ? &it->second : nullptr;

        const uint32_t base = safe_u32(lay.uvl.size());

        uint32_t cell = 0;
        bool has_cell = false;
        for (uint32_t c = 0; c < cells.count; ++c)
            if (cells.role[c] == role) { cell = c; has_cell = true; break; }

        const TextureHandle* def = (names && !names->empty() && tm)
            ? tm->GetTextureHandle((*names)[0]) : nullptr;
        if (!def || !def->atlas) {
            if (tm && names && !names->empty() && (*names)[0])
                Log::Warn("Material '{}': texture '{}' (role {}, shader program '{}') not found - dummy texture is used.",
                    material_name, tm->TextureNameOf((*names)[0]), TextureSlotRoleName(role, "?"), sm->ShaderProgramNameOf(binding.sp));
            def = dummy;
        }
        else if (def->texture_data.uv_scale_x == 0 && !has_cell && dummy
                 && dummy->atlas->tci.type == def->atlas->tci.type)
            def = dummy;

        lay.uvl.push_back(def ? MakeUVL(def->texture_data) : UVL_Block{});
        block_handles.push_back(def);
        lay.slot_atlases.push_back(def ? def->atlas : nullptr);

        uint32_t count = 1;

        if (has_cell) {
            if (lay.uvl.size() + names->size() - 1 <= MAX_UVL_BLOCKS)
            for (size_t v = 1; v < names->size(); ++v) {
                const TextureHandle* h = tm ? tm->GetTextureHandle((*names)[v]) : nullptr;
                const TextureAtlas* slot_atlas = def ? def->atlas : nullptr;
                if (!h || !h->atlas || h->atlas != slot_atlas) {
                    if (tm && (*names)[v] && (!h || !h->atlas))
                        Log::Warn("Material '{}': texture variant '{}' (role {}, shader program '{}') not found - the default is drawn in its place.",
                            material_name, tm->TextureNameOf((*names)[v]), TextureSlotRoleName(role, "?"), sm->ShaderProgramNameOf(binding.sp));
                    else if (tm && h && h->atlas)
                        Log::Warn("Material '{}': texture variant '{}' (role {}, shader program '{}') lives in atlas '{}', the slot binds '{}' - the default is drawn in its place.",
                            material_name, tm->TextureNameOf((*names)[v]), TextureSlotRoleName(role, "?"), sm->ShaderProgramNameOf(binding.sp),
                            tm->AtlasNameOf(h->atlas), tm->AtlasNameOf(slot_atlas));
                    h = def;
                }
                else if (h->texture_data.uv_scale_x == 0) h = def;
                lay.uvl.push_back(h ? MakeUVL(h->texture_data) : UVL_Block{});
                block_handles.push_back(h);
                ++count;
            }
        }
        if (count == 1) cell = 0;
        else            lay.variative = true;

        assert((cells.count != 0 || (count == 1 && base == safe_u32(s)))
            && "BuildMatSpLayout: material without variants must yield the legacy UVL table");

        if (s < MAX_SLOTS)
            lay.slot[s] = { safe_u32_u8(count), safe_u32_u8(cell), safe_u32_u16(base) };
    }

    lay.res_key          = HashMatSpResources(binding.sp, &sp, lay.params.get(), lay.slot, block_handles);
    lay.gpu_resource_key = HashGpuResourceBatchKey(sp.vertex_shader_buffer_ids,
        sp.fragment_shader_buffer_ids, block_handles);
    return lay;
}

TextureBatch& BatchBuilder::ResolveTextureBatch(const MatSpLayout& layout, uint32_t section, ShaderManager* sm, BufferManager* bm, TextureManager* tm, uint64_t& path_key)
{
    const ShaderBatchKey shader_key = HashShaderBatchKey(layout.pipeline.get());
    auto [shader_it, shader_created] = pass_batches[layout.pass->ordinal].shader_batches.try_emplace(shader_key);
    ShaderBatch& shader_batch = shader_it->second;
    if (shader_created) {
        const VertexShaderData* vertex_shader = sm->GetVertexShader(layout.sp->vs_id);
        std::string missing;
        shader_batch.pipeline = layout.pipeline;
        for (BufferId id : vertex_shader->vertex_buffer_ids) {
            shader_batch.vertexBuffers.push_back(bm->GetBufferData(id));
            if (!shader_batch.vertexBuffers.back()) missing += " vertex buffer '" + bm->BufferNameOf(id) + "'";
        }
        shader_batch.indexBuffer = bm->GetBufferData(vertex_shader->index_buffer_id);
        if (!shader_batch.indexBuffer) missing += " index buffer '" + bm->BufferNameOf(vertex_shader->index_buffer_id) + "'";

        shader_batch.enabled = missing.empty();
        if (!shader_batch.enabled)
            Log::Warn("Vertex shader '{}': shader batch is off, not found:{}", sm->VertexShaders().NameOf(layout.sp->vs_id), missing);
    }

    auto [resource_it, resource_created] = shader_batch.resource_batches.try_emplace(layout.gpu_resource_key);
    GpuResourceBatch& resource_batch = resource_it->second;
    if (resource_created) {
        std::string missing;
        for (BufferId id : layout.sp->vertex_shader_buffer_ids) {
            BufferData* data = bm->GetBufferData(id);
            resource_batch.vertexStorageBuffers.push_back(data);
            if (!data) missing += " vertex storage buffer '" + bm->BufferNameOf(id) + "'";
            else if (!HasGpuBuffers(*data)) missing += " GPU buffer of vertex storage buffer '" + bm->BufferNameOf(id) + "'";
        }
        for (BufferId id : layout.sp->fragment_shader_buffer_ids) {
            BufferData* data = bm->GetBufferData(id);
            resource_batch.fragmentStorageBuffers.push_back(data);
            if (!data) missing += " fragment storage buffer '" + bm->BufferNameOf(id) + "'";
            else if (!HasGpuBuffers(*data)) missing += " GPU buffer of fragment storage buffer '" + bm->BufferNameOf(id) + "'";
        }
        resource_batch.slot_atlases = layout.slot_atlases;
        for (size_t s = 0; s < layout.slot_atlases.size(); ++s) {
            const TextureAtlas* atlas = layout.slot_atlases[s];
            if (!atlas) { missing += std::format(" texture of slot {}", s); continue; }
            if (!atlas->texture_binding.texture) missing += std::format(" GPU texture of atlas '{}' (slot {})", tm->AtlasNameOf(atlas), s);
            if (!atlas->texture_binding.sampler) missing += std::format(" sampler of atlas '{}' (slot {})", tm->AtlasNameOf(atlas), s);
        }

        resource_batch.enabled = missing.empty();
        if (!resource_batch.enabled)
            Log::Warn("Shader program '{}': resource batch is off, not found:{}", sm->ShaderProgramNameOf(layout.sp_id), missing);
    }

    const TextureBatchKey texture_key = HashTextureBatchKey(layout.res_key, section);
    auto [texture_it, texture_created] = resource_batch.texture_batches.try_emplace(texture_key);
    TextureBatch& texture_batch = texture_it->second;
    if (texture_created) {
        std::optional<PushInstructions> pushes = sm->CollectPushInstructions(sm->ShaderProgramNameOf(layout.sp_id), layout.pass->state_struct);
        texture_batch.params = layout.params;
        texture_batch.texture_uvl = layout.uvl;
        std::copy(std::begin(layout.slot), std::end(layout.slot), std::begin(texture_batch.variant_layout.slot));
        texture_batch.variant_layout.material_index = section;

        texture_batch.enabled = pushes.has_value();
        texture_batch.push_instructions = std::make_shared<const PushInstructions>(std::move(pushes).value_or(PushInstructions{}));
    }

    path_key = MixKey(MixKey(MixKey(shader_key) ^ layout.gpu_resource_key) ^ texture_key);
    return texture_batch;
}

void BatchBuilder::ResolveRecipe(ShaderManager* sm, BufferManager* bm, TextureManager* tm, ModelManager* mdm,
    const std::unordered_map<MaterialId, std::vector<MatSpLayout>>& material_layouts, const Recipe& recipe)
{
    resolved_scratch.clear();
    group_scratch.clear();
    const ModelId root = recipe.model;
    const uint32_t lod_count = std::min(mdm->LevelCount(root), MAX_LOD);

    for (uint32_t lod = 0; lod < lod_count; ++lod) {
        const ModelId model_id = mdm->LevelModel(root, lod);
        const ModelData* model = mdm->GetModel(model_id, true);
        if (!model) {
            if (model_id)
                Log::Warn("Model '{}' not found - not drawn.", mdm->ModelNameOf(model_id));
            continue;
        }
        // Размещение позже этой сборки пересборку не взводит: модель появится с ближайшей.
        if (!model->placed) continue;

        uint32_t without_material = 0;
        for (uint32_t si = 0; si < model->submeshes.size(); ++si) {
            const SubMeshData& submesh = model->submeshes[si];
            if (submesh.indexCount == 0) continue;
            if (submesh.material_index >= recipe.parts.size()) { ++without_material; continue; }

            for (const MatSpLayout& layout : material_layouts.at(recipe.parts[submesh.material_index][lod])) {
                const VertexShaderData* vertex_shader = sm->GetVertexShader(layout.sp->vs_id);
                if (vertex_shader->pool_name != model->pool_name) {
                    const std::pair mismatch{ model_id, layout.sp_id };
                    if (std::ranges::find(seen_pool_mismatches, mismatch) == seen_pool_mismatches.end()) {
                        seen_pool_mismatches.push_back(mismatch);
                        Log::Warn("Model '{}' is in pool '{}', shader program '{}' reads pool '{}' - not drawn by this program.",
                            mdm->ModelNameOf(model_id), model->pool_name, sm->ShaderProgramNameOf(layout.sp_id), vertex_shader->pool_name);
                    }
                    continue;
                }

                const uint32_t section = layout.variative ? StateSection(submesh.material_index, lod) : 0u;
                uint64_t path_key = 0;
                TextureBatch& texture_batch = ResolveTextureBatch(layout, section, sm, bm, tm, path_key);
                const uint64_t command_key = MixKey(MixKey(HashCommandBatchKey(model_id, si) + lod) ^ path_key);
                resolved_scratch.push_back({ layout.pass->ordinal, &texture_batch, &submesh, command_key, safe_u32_u8(lod) });
            }
        }
        if (without_material > 0)
            Log::Warn("Model '{}': {} submeshes use a material slot past the {} set in Renderable - not drawn.",
                mdm->ModelNameOf(model_id), without_material, recipe.parts.size());
    }

    const uint64_t root_key = MixKey(std::hash<ModelId>{}(root));

    for (size_t first = 0; first < resolved_scratch.size(); ++first) {
        const uint32_t pass = resolved_scratch[first].pass;
        bool seen = false;
        for (size_t i = 0; i < first && !seen; ++i) seen = resolved_scratch[i].pass == pass;
        if (seen) continue;

        uint64_t group_key = root_key;
        for (size_t i = first; i < resolved_scratch.size(); ++i)
            if (resolved_scratch[i].pass == pass) group_key = MixKey(group_key ^ resolved_scratch[i].key);
        group_scratch.push_back({ pass, group_key, static_cast<uint8_t>(lod_count), root });
    }
}

void BatchBuilder::InsertResolvedRecipe(uint32_t recipe_index)
{
    for (const ResolvedGroup& g : group_scratch) {
        std::vector<InstanceGroup>& pass_groups = pass_batches[g.pass].instance_groups;
        auto [index_it, created] = group_index_by_key[g.pass].try_emplace(g.key, safe_u32(pass_groups.size()));
        const uint32_t group_index = index_it->second;
        if (created) {
            InstanceGroup& group = pass_groups.emplace_back();
            group.lod_count = g.lod_count;
            group.root_model = g.root_model;
            for (const ResolvedCmd& c : resolved_scratch) {
                if (c.pass != g.pass) continue;
                auto [lit, leaf_created] = c.texture->command_batches.try_emplace(MixKey(g.key ^ c.key));
                if (leaf_created) {
                    CommandBatch& leaf = lit->second;
                    leaf.instance_group_index = group_index;
                    leaf.level = c.level;
                    leaf.submesh = { c.submesh->indexCount, c.submesh->indexOffset, c.submesh->vertexOffset };
                }
            }
        }
        group_table.group_of[size_t(recipe_index) * group_table.pass_count + g.pass] = group_index;
    }
}

void BatchBuilder::UpdateRenderBatches(PipeManager* pm, PassManager* pass_manager, ObjectManager* om,
    TextureManager* tm, ShaderManager* sm, BufferManager* bm,
    ModelManager* mdm, MaterialManager* mtm, DrawPopulation* population, SceneData* scene)
{
    // Без сцены дерево собирается пустым: выход здесь оставил бы рисоваться дерево снесённой сцены.
    if (!population) return;

    const bool resources_changed = dirty_batches.exchange(false);
    const bool population_changed = population->TakeChanged(om);
    if (!resources_changed && !population_changed) return;

    bool live_recipes_changed = false;
    {
        PROF_SCOPE(Sim, "  population_sweep");
        live_recipes_changed = population->Sweep(om, scene);
    }
    if (resources_changed || live_recipes_changed) {
        PROF_SCOPE(Sim, "  build_tree");
        BuildRenderBatches(pm, pass_manager, tm, sm, bm, mdm, mtm, *population);
    }
    {
        PROF_SCOPE(Sim, "  population_scatter");
        population->Scatter(om, scene, group_table);
    }
    {
        PROF_SCOPE(Sim, "  apply_population");
        ApplyPopulation(population->Ranges());
    }
    {
        PROF_SCOPE(Sim, "  build_layout_snapshot");
        BuildLayoutSnapshot(pass_manager, bm);
    }

    if (resources_changed) ++rebuild_epoch;
    ++batches_revision;
}

void BatchBuilder::BuildRenderBatches(PipeManager* pm, PassManager* pass_manager, TextureManager* tm,
    ShaderManager* sm, BufferManager* bm, ModelManager* mdm, MaterialManager* mtm, const DrawPopulation& population)
{
    const std::vector<RenderPassStep*>& passes = pass_manager->GetOrderedRenderPasses();
    pass_batches.assign(passes.size(), {});
    for (size_t p = 0; p < passes.size(); ++p) {
        PassBatches& pass = pass_batches[p];
        pass.global_atlases = passes[p]->global_texture_bindings;
        std::string missing;
        for (size_t g = 0; g < pass.global_atlases.size(); ++g) {
            const TextureAtlas* atlas = pass.global_atlases[g];
            if (!atlas) { missing += std::format(" atlas of global texture {}", g); continue; }
            if (!atlas->texture_binding.texture) missing += std::format(" GPU texture of global atlas '{}'", tm->AtlasNameOf(atlas));
            if (!atlas->texture_binding.sampler) missing += std::format(" sampler of global atlas '{}'", tm->AtlasNameOf(atlas));
        }
        pass.enabled = missing.empty();
        if (!pass.enabled)
            Log::Warn("Render pass '{}': pass batch is off, not found:{}", passes[p]->debug_name, missing);
    }

    const RecipeRegistry& recipes = population.Recipes();
    const std::vector<uint32_t>& recipe_counts = population.RecipeCounts();
    group_table.pass_count = safe_u32(passes.size());
    group_table.group_of.assign(size_t(recipes.Count()) * group_table.pass_count, kNoGroup);
    group_index_by_key.assign(passes.size(), {});
    seen_pool_mismatches.clear();

    std::unordered_map<MaterialId, std::vector<MatSpLayout>> material_layouts;
    for (uint32_t r = 0; r < recipes.Count(); ++r) {
        if (r >= recipe_counts.size() || recipe_counts[r] == 0) continue;
        for (const auto& part : recipes.At(RecipeId{ safe_u32t_i(r) }).parts)
            for (MaterialId material_id : part) material_layouts.try_emplace(material_id);
    }

    const SpBinding fallback_binding{ fallback_sp, nullptr, {} };
    for (auto& [material_id, layouts] : material_layouts) {
        const Material* material = mtm->GetMaterial(material_id);
        if (!material) {
            if (material_id)
                Log::Warn("Material '{}' not found - parts with it are not drawn.", mtm->MaterialNameOf(material_id));
            continue;
        }

        std::vector<const SpBinding*> bindings;
        for (const SpBinding& binding : material->shader_programs) {
            if (sm->GetShaderProgram(binding.sp)) bindings.push_back(&binding);
            else Log::Warn("Material '{}': shader program '{}' not found.", mtm->MaterialNameOf(material_id), sm->ShaderProgramNameOf(binding.sp));
        }
        if (bindings.empty() && !material->shader_programs.empty() && sm->GetShaderProgram(fallback_sp)) {
            bindings.push_back(&fallback_binding);
            Log::Warn("Material '{}': no shader program found - drawn with Fallback.", mtm->MaterialNameOf(material_id));
        }

        for (const SpBinding* binding : bindings) {
            MatSpLayout layout = BuildMatSpLayout(pm, pass_manager, tm, sm, *material, mtm->MaterialNameOf(material_id), *binding);
            if (layout.pipeline) layouts.push_back(std::move(layout));
            else Log::Warn("Material '{}': shader program '{}' has no pipeline - not drawn.", mtm->MaterialNameOf(material_id), sm->ShaderProgramNameOf(binding->sp));
        }
    }

    for (uint32_t r = 0; r < recipes.Count(); ++r) {
        if (r >= recipe_counts.size() || recipe_counts[r] == 0) continue;
        ResolveRecipe(sm, bm, tm, mdm, material_layouts, recipes.At(RecipeId{ safe_u32t_i(r) }));
        InsertResolvedRecipe(r);
    }

    std::vector<uint32_t> pass_group_base(passes.size());
    uint32_t group_count = 0;
    for (size_t p = 0; p < passes.size(); ++p) {
        pass_group_base[p] = group_count;
        group_count += safe_u32(pass_batches[p].instance_groups.size());
    }
    group_table.group_count = group_count;
    for (size_t cell = 0; cell < group_table.group_of.size(); ++cell) {
        uint32_t& group = group_table.group_of[cell];
        if (group != kNoGroup) group += pass_group_base[cell % group_table.pass_count];
    }
}

void BatchBuilder::ApplyPopulation(const std::vector<GroupRange>& ranges)
{
    assert(ranges.size() == group_table.group_count && "ApplyPopulation: population scattered against another group table");
    uint32_t offset = 0;
    uint32_t group_index = 0;

    for (PassBatches& pass : pass_batches) {
        for (InstanceGroup& group : pass.instance_groups) {
            const GroupRange& range = ranges[group_index++];
            assert(range.first == offset && "ApplyPopulation: PIB order of DrawPopulation differs from the pass walk");
            group.pib_first = range.first;
            group.size = range.size;
            offset += range.size;
        }
        for (auto& [_, shader_batch] : pass.shader_batches)
            for (auto& [_, res_batch] : shader_batch.resource_batches)
                for (auto& [_, texture_batch] : res_batch.texture_batches)
                    for (auto& [_, leaf] : texture_batch.command_batches) {
                        const InstanceGroup& group = pass.instance_groups[leaf.instance_group_index];
                        leaf.firstInstance = group.pib_first;
                        leaf.instanceCount = leaf.level == 0 ? group.size : 0u;
                    }
    }
}

void BatchBuilder::BuildLayoutSnapshot(PassManager* pass_manager, BufferManager* bm)
{
    const std::vector<RenderPassStep*>& passes = pass_manager->GetOrderedRenderPasses();
    auto layout = std::make_shared<RenderSnap::BatchLayout>();
    layout->passes.reserve(passes.size());
    layout->indirectBuffer = bm->GetBufferData(DefaultBuffersNames::DEFAULT_INDIRECT_BUFFER);

    static const PassBatches no_batches{};
    for (size_t p = 0; p < passes.size(); ++p)
    {
        const PassBatches& pass = p < pass_batches.size() ? pass_batches[p] : no_batches;

        RenderSnap::PassBatchSnap pass_snap;
        pass_snap.shader_batches.reserve(pass.shader_batches.size());
        pass_snap.global_atlases = pass.global_atlases;

        uint32_t pass_cmd_index = 0;
        for (const auto& [shader_key, shader_batch] : pass.shader_batches)
        {
            RenderSnap::ShaderBatchSnap shader_snap;
            shader_snap.pipeline = shader_batch.pipeline;
            shader_snap.vertexBuffers = shader_batch.vertexBuffers;
            shader_snap.indexBuffer = shader_batch.indexBuffer;
            shader_snap.resource_batches.reserve(shader_batch.resource_batches.size());

            for (const auto& [res_key, res_batch] : shader_batch.resource_batches)
            {
                RenderSnap::GpuResourceBatchSnap res_snap;
                res_snap.vertexStorageBuffers = res_batch.vertexStorageBuffers;
                res_snap.fragmentStorageBuffers = res_batch.fragmentStorageBuffers;
                res_snap.slot_atlases = res_batch.slot_atlases;
                res_snap.texture_batches.reserve(res_batch.texture_batches.size());

                for (const auto& [texture_key, texture_batch] : res_batch.texture_batches)
                {
                    RenderSnap::TextureBatchSnap texture_snap;
                    texture_snap.texture_uvl = texture_batch.texture_uvl;
                    texture_snap.variant_layout = texture_batch.variant_layout;
                    texture_snap.params = texture_batch.params;
                    texture_snap.push_instructions = texture_batch.push_instructions;
                    texture_snap.indirect_command_index = pass_cmd_index;
                    texture_snap.draw_count = safe_u32(texture_batch.command_batches.size());
                    pass_cmd_index += texture_snap.draw_count;
                    if (texture_batch.enabled) res_snap.texture_batches.push_back(std::move(texture_snap));
                }
                if (res_batch.enabled) shader_snap.resource_batches.push_back(std::move(res_snap));
            }
            if (pass.enabled && shader_batch.enabled) pass_snap.shader_batches.push_back(std::move(shader_snap));
        }
        pass_snap.num_commands = pass_cmd_index;
        layout->passes.push_back(std::move(pass_snap));
    }
    current_layout = std::move(layout);
}

void BatchBuilder::StampLayoutSnapshot(uint8_t slot)
{
    slot_layouts[slot] = current_layout;
}

void BatchBuilder::StampComputeSnapshot(uint8_t slot)
{
    slot_compute_layouts[slot] = current_compute_layout;
}

void BatchBuilder::BuildComputeBatches(PassManager* pass_manager, PipeManager* pm, ShaderManager* sm,
    BufferManager* bm, TextureManager* tm) {
    if (!dirty_compute_batches.exchange(false)) return;

    auto layout = std::make_shared<RenderSnap::ComputeLayout>();
    layout->passes.resize(pass_manager->GetOrderedComputePrepasses().size() + pass_manager->GetOrderedComputePasses().size());

    for (int32_t ci = 0; ci < sm->ComputePrograms().Count(); ++ci) {
        const ComputeProgramCell& cell = sm->ComputePrograms().At(ci);
        ComputeShaderProgram* sp = cell.object.get();
        if (!sp) continue;
        const ComputePassStep* pass = pass_manager->GetComputePassStep(sp->compute_pass_id);
        const ComputeShaderData* shader = sm->GetComputeShader(sp->cs_id);
        if (!shader || !pass || pass->ordinal >= layout->passes.size()) {
            Log::Warn("Compute program '{}': dispatch is off, not found: {} '{}'", cell.name, shader ? "pass" : "shader",
                shader ? pass_manager->ComputePassNameOf(sp->compute_pass_id) : sm->ComputeShaders().NameOf(sp->cs_id));
            continue;
        }

        std::string missing;
        RenderSnap::ComputeDispatch dispatch{};
        dispatch.dispatch_func = sm->GetDispatchInstruction(cell.name);
        dispatch.threadcount_x = shader->threadcount_x;
        dispatch.threadcount_y = shader->threadcount_y;
        dispatch.threadcount_z = shader->threadcount_z;
        dispatch.pipeline = pm->GetComputePipeline(sp, true);
        if (!dispatch.pipeline) missing += " pipeline";
        for (BufferId id : sp->rw_storage_buffer_ids) {
            BufferData* data = bm->GetBufferData(id);
            dispatch.rw_storage_buffers.push_back(data);
            if (!data) missing += " rw buffer '" + bm->BufferNameOf(id) + "'";
            else if (!HasGpuBuffers(*data)) missing += " GPU buffer of rw buffer '" + bm->BufferNameOf(id) + "'";
        }
        for (BufferId id : sp->ro_storage_buffer_ids) {
            BufferData* data = bm->GetBufferData(id);
            dispatch.ro_storage_buffers.push_back(data);
            if (!data) missing += " ro buffer '" + bm->BufferNameOf(id) + "'";
            else if (!HasGpuBuffers(*data)) missing += " GPU buffer of ro buffer '" + bm->BufferNameOf(id) + "'";
        }
        for (const ComputeRWTextureBinding& target : sp->rw_storage_textures) {
            dispatch.rw_storage_textures.push_back({ tm->GetTextureAtlas(target.texture_atlas), target.mip_level, target.layer });
            if (!dispatch.rw_storage_textures.back().atlas) missing += " rw atlas '" + tm->AtlasNameOf(target.texture_atlas) + "'";
        }
        for (AtlasId id : sp->ro_storage_texture_ids) {
            dispatch.ro_storage_textures.push_back(tm->GetTextureAtlas(id));
            if (!dispatch.ro_storage_textures.back()) missing += " ro atlas '" + tm->AtlasNameOf(id) + "'";
        }
        for (AtlasId id : sp->texture_sampler_ids) {
            TextureAtlas* atlas = tm->GetTextureAtlas(id);
            dispatch.texture_binding.push_back(atlas);
            if (!atlas) missing += " sampler atlas '" + tm->AtlasNameOf(id) + "'";
            else if (!atlas->texture_binding.sampler) missing += " sampler of atlas '" + tm->AtlasNameOf(id) + "'";
        }
        if (!missing.empty()) Log::Warn("Compute program '{}': dispatch is off, not found:{}", cell.name, missing);

        std::optional<PushInstructions> pushes = sm->CollectComputePushInstructions(cell.name, pass->state_struct);
        if (!missing.empty() || !pushes) continue;
        dispatch.push_instructions = std::move(*pushes);
        layout->passes[pass->ordinal].push_back(std::move(dispatch));
    }
    current_compute_layout = std::move(layout);
}

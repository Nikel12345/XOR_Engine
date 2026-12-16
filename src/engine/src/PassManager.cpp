#include "PCH.h"
#include "PassManager.h"
#include "BufferManager.h"
#include "TextureManager.h"
#include "BatchData.h"

PassManager::PassManager() {}

bool PassManager::IsPassNameTaken(const std::string& name) const
{
	return render_steps.Find(name) || compute_steps.Find(name) || blit_steps.Find(name);
}

bool PassManager::CanCreatePass(const std::string& name, const char* caller) const
{
	if (name.empty()) {
		Log::Warn("{}: pass with an empty name is not created.", caller);
		return false;
	}
	if (passes_filled) {
		Log::Warn("{}: pass '{}' is not created - passes are already filled.", caller, name);
		return false;
	}
	if (IsPassNameTaken(name)) {
		Log::Warn("{}: name '{}' is already taken by a pass of another kind.", caller, name);
		return false;
	}
	return true;
}

std::optional<FrameStep> PassManager::FindFrameStep(const std::string& name) const
{
	if (RenderPassStep* rp = render_steps.Get(render_steps.Find(name)))    return FrameStep{ rp };
	if (ComputePassStep* cp = compute_steps.Get(compute_steps.Find(name))) return FrameStep{ cp };
	if (BlitPassStep* bp = blit_steps.Get(blit_steps.Find(name)))          return FrameStep{ bp };
	return std::nullopt;
}

std::optional<std::list<FrameStep>::iterator> PassManager::FrameInsertPosition(const PassAnchor& anchor, const std::string& name, const char* caller)
{
	if (!anchor.after_pass) return ordered_execution.begin();
	const std::optional<FrameStep> anchor_step = FindFrameStep(*anchor.after_pass);
	const auto anchor_it = anchor_step
		? std::find(ordered_execution.begin(), ordered_execution.end(), *anchor_step)
		: ordered_execution.end();
	if (anchor_it == ordered_execution.end()) {
		Log::Warn("{}: pass '{}' is not created - anchor pass '{}' is not in the frame chain.",
			caller, name, *anchor.after_pass);
		return std::nullopt;
	}
	return std::next(anchor_it);
}

std::optional<std::list<ComputePassStep*>::iterator> PassManager::PrepassInsertPosition(const PassAnchor& anchor, const std::string& name, const char* caller)
{
	if (!anchor.after_pass) return ordered_compute_prepass_steps.begin();
	const auto anchor_it = std::find(ordered_compute_prepass_steps.begin(), ordered_compute_prepass_steps.end(),
		compute_steps.Get(compute_steps.Find(*anchor.after_pass)));
	if (anchor_it == ordered_compute_prepass_steps.end()) {
		Log::Warn("{}: prepass '{}' is not created - anchor prepass '{}' is not in the prepass chain.",
			caller, name, *anchor.after_pass);
		return std::nullopt;
	}
	return std::next(anchor_it);
}

RenderPassStep* PassManager::CreateRenderPass(const RenderPassName& name, std::function<void(SDL_GPUCommandBuffer*, PassManager*, RenderPassStep&)> render_function, RenderPassTexturesInfo&& rptd, const PassAnchor& anchor)
{
	if (RenderPassStep* existing = render_steps.Get(render_steps.Find(name))) {
		Log::Warn("PassManager::CreateRenderPass: Render pass with name '{}' already exists.", name);
		return existing;
	}
	if (!CanCreatePass(name, "PassManager::CreateRenderPass")) return nullptr;
	const auto insert_position = FrameInsertPosition(anchor, name, "PassManager::CreateRenderPass");
	if (!insert_position) return nullptr;

	auto data = std::make_unique<RenderPassStep>();
	data->renderPassTexsData = std::move(rptd);
	data->render_function = render_function;
	data->debug_name = name;

	RenderPassStep* ptr = data.get();
	render_steps.Put(render_steps.Intern(name), std::move(data));
	ordered_execution.insert(*insert_position, ptr);
	return ptr;
}

ComputePassStep* PassManager::CreateComputePass(const ComputePassName& name, std::function<void(SDL_GPUCommandBuffer*, PassManager*, ComputePassStep&, uint8_t)> compute_function, const PassAnchor& anchor)
{
	ComputePassStep* existing = compute_steps.Get(compute_steps.Find(name));
	if (existing && std::ranges::find(ordered_compute_prepass_steps, existing) == ordered_compute_prepass_steps.end()) {
		Log::Warn("PassManager::CreateComputePass: Compute pass with name '{}' already exists.", name);
		return existing;
	}
	if (!CanCreatePass(name, "PassManager::CreateComputePass")) return nullptr;
	const auto insert_position = FrameInsertPosition(anchor, name, "PassManager::CreateComputePass");
	if (!insert_position) return nullptr;

	auto data = std::make_unique<ComputePassStep>();
	data->compute_function = compute_function;
	data->debug_name = name;

	ComputePassStep* ptr = data.get();
	compute_steps.Put(compute_steps.Intern(name), std::move(data));
	ordered_execution.insert(*insert_position, ptr);
	return ptr;
}

ComputePassStep* PassManager::CreateComputePrepass(const ComputePrepassName& name, std::function<void(SDL_GPUCommandBuffer*, PassManager*, ComputePassStep&, uint8_t)> compute_function, const PassAnchor& anchor)
{
	ComputePassStep* existing = compute_steps.Get(compute_steps.Find(name));
	if (existing && std::ranges::find(ordered_compute_prepass_steps, existing) != ordered_compute_prepass_steps.end()) {
		Log::Warn("PassManager::CreateComputePrepass: Compute prepass with name '{}' already exists.", name);
		return existing;
	}
	if (!CanCreatePass(name, "PassManager::CreateComputePrepass")) return nullptr;
	const auto insert_position = PrepassInsertPosition(anchor, name, "PassManager::CreateComputePrepass");
	if (!insert_position) return nullptr;

	auto data = std::make_unique<ComputePassStep>();
	data->compute_function = compute_function;
	data->debug_name = name;

	ComputePassStep* ptr = data.get();
	compute_steps.Put(compute_steps.Intern(name), std::move(data));
	ordered_compute_prepass_steps.insert(*insert_position, ptr);
	return ptr;
}

BlitPassStep* PassManager::CreateBlitPass(const BlitPassName& name, TextureAtlas* src, TextureAtlas* dst, const PassAnchor& anchor,
	SDL_GPUFilter filter, SDL_GPULoadOp load_op)
{
	if (!src || !dst) {
		Log::Warn("PassManager::CreateBlitPass: '{}' - src/dst atlas is null.", name);
		return nullptr;
	}
	if (BlitPassStep* existing = blit_steps.Get(blit_steps.Find(name))) {
		Log::Warn("PassManager::CreateBlitPass: Blit pass with name '{}' already exists.", name);
		return existing;
	}
	if (!CanCreatePass(name, "PassManager::CreateBlitPass")) return nullptr;
	const auto insert_position = FrameInsertPosition(anchor, name, "PassManager::CreateBlitPass");
	if (!insert_position) return nullptr;

	src->tci.usage |= SDL_GPU_TEXTUREUSAGE_SAMPLER;
	dst->tci.usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;

	auto data = std::make_unique<BlitPassStep>();
	data->src = src;
	data->dst = dst;
	data->filter = filter;
	data->load_op = load_op;
	data->debug_name = name;

	BlitPassStep* ptr = data.get();
	blit_steps.Put(blit_steps.Intern(name), std::move(data));
	ordered_execution.insert(*insert_position, ptr);
	return ptr;
}

void PassManager::SetSwapchain(SDL_GPUTexture* tex, uint32_t w, uint32_t h)
{
	swapchain_atlas.texture_binding.texture = tex;
	swapchain_atlas.tci.width = w;
	swapchain_atlas.tci.height = h;
}

void PassManager::ResolveAllTextureTargets()
{
	for (int i = 0; i < ordered_passes.size(); i++) {
		ordered_passes[i]->renderPassTexsData.ResolveTargets();
	}
}

void PassManager::FillRenderPasses()
{
	if (passes_filled) {
		Log::Warn("PassManager::FillRenderPasses: Passes are already filled.");
		return;
	}
	ordered_passes.clear();
	ordered_compute_steps.clear();
	for (const FrameStep& step : ordered_execution) {
		if (RenderPassStep* const* render_step = std::get_if<RenderPassStep*>(&step))
			ordered_passes.push_back(*render_step);
		else if (ComputePassStep* const* compute_step = std::get_if<ComputePassStep*>(&step))
			ordered_compute_steps.push_back(*compute_step);
	}

	for (size_t i = 0; i < ordered_passes.size(); ++i)
		ordered_passes[i]->ordinal = safe_u32(i);

	uint32_t compute_ordinal = 0;
	for (ComputePassStep* cs : ordered_compute_prepass_steps) cs->ordinal = compute_ordinal++;
	for (ComputePassStep* cs : ordered_compute_steps)         cs->ordinal = compute_ordinal++;

	passes_filled = true;
}

std::vector<std::string> PassManager::OrderedPassNames() const
{
	std::vector<std::string> names;
	auto name_of = [](const auto& registry, const auto* step) -> const std::string* {
		for (int32_t i = 0; i < registry.Count(); ++i)
			if (registry.At(i).object.get() == step) return &registry.At(i).name;
		return nullptr;
	};
	for (const ComputePassStep* prepass : ordered_compute_prepass_steps)
		if (const std::string* name = name_of(compute_steps, prepass)) names.push_back(*name);
	for (const FrameStep& step : ordered_execution) {
		const std::string* name = std::visit([&](const auto* pass) -> const std::string* {
			using T = std::remove_cv_t<std::remove_pointer_t<decltype(pass)>>;
			if constexpr (std::is_same_v<T, RenderPassStep>)       return name_of(render_steps, pass);
			else if constexpr (std::is_same_v<T, ComputePassStep>) return name_of(compute_steps, pass);
			else                                                   return name_of(blit_steps, pass);
		}, step);
		if (name) names.push_back(*name);
	}
	return names;
}

void PassManager::ExecutePassesSteps(SDL_GPUCommandBuffer* cb, uint8_t pass_frame)
{
	for (const FrameStep& step : ordered_execution) {
		std::visit([&](auto* pass) {
			using T = std::remove_pointer_t<decltype(pass)>;
			if constexpr (std::is_same_v<T, RenderPassStep>)       pass->render_function(cb, this, *pass);
			else if constexpr (std::is_same_v<T, ComputePassStep>) pass->compute_function(cb, this, *pass, pass_frame);
			else if constexpr (std::is_same_v<T, BlitPassStep>)    BlitPassStandardBody(cb, *pass);
		}, step);
	}
}

void PassManager::BlitPassStandardBody(SDL_GPUCommandBuffer* cb, BlitPassStep& bp)
{
	if (!bp.src || !bp.dst) return;

	SDL_GPUTexture* src_tex = bp.src->texture_binding.texture;
	SDL_GPUTexture* dst_tex = bp.dst->texture_binding.texture;
	if (!src_tex)
		Log::Error("BlitPassStandardBody: source atlas of blit pass '{}' has no GPU texture", bp.debug_name);
	if (!dst_tex)
		Log::Error("BlitPassStandardBody: destination atlas of blit pass '{}' has no GPU texture", bp.debug_name);
	if (bp.src->tci.width == 0 || bp.src->tci.height == 0 || bp.dst->tci.width == 0 || bp.dst->tci.height == 0) return;

	SDL_GPUBlitInfo bi{};
	bi.source.texture = src_tex;
	bi.source.mip_level = bp.src_mip;
	bi.source.layer_or_depth_plane = bp.src_layer;
	bi.source.w = bp.src->tci.width;
	bi.source.h = bp.src->tci.height;
	bi.destination.texture = dst_tex;
	bi.destination.w = bp.dst->tci.width;
	bi.destination.h = bp.dst->tci.height;
	bi.load_op = bp.load_op;
	bi.filter = bp.filter;
	bi.cycle = false;
	SDL_BlitGPUTexture(cb, &bi);
}

void PassManager::ExecutePrepassesSteps(SDL_GPUCommandBuffer* cb, uint8_t pass_frame)
{
	for (auto& step : ordered_compute_prepass_steps) {
		step->compute_function(cb, this, *step, pass_frame);
	}
}

void PassManager::RenderPassStandardBody(SDL_GPUCommandBuffer* cb, RenderPassStep* render_pass_step, BufferManager* bm, TextureManager* tm, uint32_t region_index, const void* push_data_raw)
{
	const PassRegions& stamped = AskRegions(render_frame);
	uint32_t first_command = 0;
	if (render_pass_step->ordinal < stamped.per_pass.size()) {
		const PassRegion& region = stamped.per_pass[render_pass_step->ordinal];
		if (region_index >= region.command_blocks_count) {
			Log::Error("RenderPassStandardBody: pass '{}' draws block {}, but its region count instruction gave {}",
				render_pass_step->debug_name, region_index, region.command_blocks_count);
		}
		first_command = region.cmd_base + region_index * region.commands;
	}
	const uint32_t additional_offset = first_command * safe_u32(sizeof(SDL_GPUIndexedIndirectDrawCommand));

	auto& tex_data = render_pass_step->renderPassTexsData;
	for (const ColorTarget& target : tex_data.color_targets) {
		if (!target.info.texture)
			Log::Error("RenderPassStandardBody: color atlas '{}' of pass '{}' has no GPU texture",
				tm->AtlasNameOf(target.atlas), render_pass_step->debug_name);
	}

	SDL_GPUColorTargetInfo color_infos[MAX_COLOR_TARGETS];
	const uint32_t color_count = tex_data.CollectColorTargetInfos(color_infos, MAX_COLOR_TARGETS);

	const SDL_GPUDepthStencilTargetInfo* depth_info = nullptr;
	if (tex_data.depth_atlas) {
		if (!tex_data.depthTargetInfo.texture)
			Log::Error("RenderPassStandardBody: depth atlas '{}' of pass '{}' has no GPU texture",
				tm->AtlasNameOf(tex_data.depth_atlas), render_pass_step->debug_name);
		depth_info = &tex_data.depthTargetInfo;
	}

	SDL_GPURenderPass* rp = nullptr;
	rp = SDL_BeginGPURenderPass(cb, color_infos, color_count, depth_info);
	if (!rp) {
		Log::Warn("PassManager::ExecutePassesSteps: Failed to begin render pass!");
		return;
	}
	ExecuteRenderBatches(cb, rp, *render_pass_step, bm, tm, additional_offset, push_data_raw);
	SDL_EndGPURenderPass(rp);
	
}

void PassManager::ComputePassStandardBody(SDL_GPUCommandBuffer* cb, ComputePassStep* compute_step,
	BufferManager* bm, const void* push_data_raw, const void* dispatch_data_raw, uint8_t pass_frame)
{
	const ComputeLayout* layout = compute_layouts[pass_frame];
	if (!layout || compute_step->ordinal >= layout->passes.size()) return;

	for (const ComputeDispatch& dispatch : layout->passes[compute_step->ordinal]) {
		glm::uvec3 elements{ 1, 1, 1 };
		if (dispatch.dispatch_func) {
			DispatchSizeBinder dispatch_binder{};
			dispatch_binder.frame = pass_frame;
			dispatch.dispatch_func(dispatch_binder, dispatch_data_raw);
			elements = dispatch_binder.element_count;
		}

		if (elements.x == 0 || elements.y == 0 || elements.z == 0) continue;

		{
			const PushInput push_in{ push_data_raw, nullptr };
			for (const PushInstruction& pi : dispatch.push_instructions)
				pi.fn(PushConstantBinder{ cb, pi.stage, pi.uniform_slot, pass_frame }, push_in);
		}

		std::vector<SDL_GPUStorageBufferReadWriteBinding> storage_buffer_bindings =
			bm->BuildBindGPUComputeRWBuffers(dispatch.rw_storage_buffers, pass_frame);

		std::vector<SDL_GPUStorageTextureReadWriteBinding> rw_textures;
		rw_textures.reserve(dispatch.rw_storage_textures.size());
		for (const auto& r : dispatch.rw_storage_textures)
			rw_textures.push_back({ r.atlas->texture_binding.texture, r.mip_level, r.layer, false });

		SDL_GPUComputePass* cmp = SDL_BeginGPUComputePass(cb,
			rw_textures.data(), safe_u32(rw_textures.size()),
			storage_buffer_bindings.data(), safe_u32(storage_buffer_bindings.size()));
		if (!cmp) {
			Log::Warn("ComputePassStandardBody: compute pass '{}' failed to begin: {}", compute_step->debug_name, SDL_GetError());
			continue;
		}

		SDL_BindGPUComputePipeline(cmp, dispatch.pipeline.get());
		if (!dispatch.texture_binding.empty()) {
			std::vector<SDL_GPUTextureSamplerBinding> samplers;
			samplers.reserve(dispatch.texture_binding.size());
			for (TextureAtlas* a : dispatch.texture_binding)
				samplers.push_back(a->texture_binding);
			SDL_BindGPUComputeSamplers(cmp, 0, samplers.data(), safe_u32(samplers.size()));
		}
		if (!dispatch.ro_storage_textures.empty()) {
			std::vector<SDL_GPUTexture*> ro_textures;
			ro_textures.reserve(dispatch.ro_storage_textures.size());
			for (TextureAtlas* a : dispatch.ro_storage_textures)
				ro_textures.push_back(a->texture_binding.texture);
			SDL_BindGPUComputeStorageTextures(cmp, 0, ro_textures.data(), safe_u32(ro_textures.size()));
		}
		if (!dispatch.ro_storage_buffers.empty()) {
			bm->BindGPUComputeRO_Buffers(cmp, 0, dispatch.ro_storage_buffers, pass_frame);
		}

		const uint32_t gx = (elements.x + dispatch.threadcount_x - 1) / dispatch.threadcount_x;
		const uint32_t gy = (elements.y + dispatch.threadcount_y - 1) / dispatch.threadcount_y;
		const uint32_t gz = (elements.z + dispatch.threadcount_z - 1) / dispatch.threadcount_z;
		SDL_DispatchGPUCompute(cmp, gx, gy, gz);

		SDL_EndGPUComputePass(cmp);
	}
}

void PassManager::CreateRegionCountInstruction(const RenderPassName& name, std::function<uint32_t(uint8_t)> fn)
{
	const RenderPassId id = render_steps.Find(name);
	if (!id) {
		Log::Warn("PassManager::CreateRegionCountInstruction: render pass '{}' not found - instruction is not registered.", name);
		return;
	}
	region_count_instructions[id] = std::move(fn);
}

void PassManager::StampRegions(uint8_t slot, const BatchLayout* layout)
{
	PassRegions& stamped = regions[slot];
	stamped.per_pass.clear();
	stamped.total_commands = 0;
	if (!layout) return;

	stamped.per_pass.resize(layout->passes.size());

	for (uint32_t i = 0; i < stamped.per_pass.size(); ++i) {
		PassRegion& region = stamped.per_pass[i];
		region.command_blocks_count = 1;
		region.commands = layout->passes[i].num_commands;
	}

	for (const auto& [id, count_fn] : region_count_instructions) {
		if (!count_fn) continue;
		RenderPassStep* rp = render_steps.Get(id);
		if (!rp || rp->ordinal >= stamped.per_pass.size()) continue;
		stamped.per_pass[rp->ordinal].command_blocks_count = count_fn(slot);
	}

	uint32_t cmd_base = 0;
	for (PassRegion& region : stamped.per_pass) {
		region.cmd_base = cmd_base;
		cmd_base += region.command_blocks_count * region.commands;
	}

	stamped.total_commands = cmd_base;
}

RenderPassStep* PassManager::GetRenderPassStep(const RenderPassName& name, bool no_log)
{
	if (RenderPassStep* rp = render_steps.Get(render_steps.Find(name)))
		return rp;
	if (!no_log) Log::Warn("Render pass '{}' not found.", name);
	return nullptr;
}

PassManager::~PassManager()
{
}

inline void PassManager::ExecuteRenderBatches(SDL_GPUCommandBuffer* cb, SDL_GPURenderPass* rp, const RenderPassStep& render_pass_step, BufferManager* bm, TextureManager* tm, uint32_t additional_offset, const void* push_data_raw)
{
	if (!render_layout || render_pass_step.ordinal >= render_layout->passes.size()) return;
	const PassBatches& pass_list = render_layout->passes[render_pass_step.ordinal];

	SDL_GPUBuffer* indirect_buf = bm->_GetGPUBufferForFrame(render_layout->indirectBuffer, render_frame);
	if (!indirect_buf) {
		Log::Warn("ExecuteRenderBatches: indirect buffer is missing - pass draw list skipped");
		return;
	}

	const uint32_t global_sampler_count = safe_u32(pass_list.global_atlases.size());

	int draw_calls = 0;
	for (const auto& [_, shader_batch] : pass_list.shader_batches)
	{
		SDL_BindGPUGraphicsPipeline(rp, shader_batch.pipeline.get());
		tm->BindGPUFragmentSamplers(rp, 0, pass_list.global_atlases);

		if (!bm->BindGPUVertexBuffers(rp, shader_batch.vertexBuffers)) {
			Log::Warn("ExecuteRenderBatches: vertex stream bind failed - shader batch skipped");
			continue;
		}
		if (!bm->BindGPUIndexBuffer(rp, shader_batch.indexBuffer, 0)) {
			Log::Warn("ExecuteRenderBatches: index buffer bind failed - shader batch skipped");
			continue;
		}

		for (const auto& [_, res_batch] : shader_batch.resource_batches) {
			if (!res_batch.vertexStorageBuffers.empty()) {
				bm->BindGPUVertexStorageBuffers(rp, 0, res_batch.vertexStorageBuffers, render_frame);
			}
			if (!res_batch.fragmentStorageBuffers.empty()) {
				bm->BindGPUFragmentStorageBuffers(rp, 0, res_batch.fragmentStorageBuffers, render_frame);
			}
			tm->BindGPUFragmentSamplers(rp, global_sampler_count, res_batch.slot_atlases);
			for (const auto& [_, texture_batch] : res_batch.texture_batches) {
				const PushInput push_in{ push_data_raw, &texture_batch };
				for (const PushInstruction& pi : texture_batch.push_instructions)
					pi.fn(PushConstantBinder{ cb, pi.stage, pi.uniform_slot, render_frame }, push_in);

				SDL_DrawGPUIndexedPrimitivesIndirect(rp,
					indirect_buf,
					safe_u32(additional_offset +
						texture_batch.indirect_command_index * sizeof(SDL_GPUIndexedIndirectDrawCommand)),
					texture_batch.draw_count
				);
				draw_calls++;

			}
		}
	}
}

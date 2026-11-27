#pragma once
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL.h>
#include <string_view>
#include <vector>
#include <list>
#include <optional>
#include <unordered_map>
#include <functional>
#include <variant>
#include "TextureData.h"
#include "RenderCommandData.h"
#include "ResourceRegistry.h"
#include "Aliases.h"
#include "config.h"

struct Material;
namespace RenderSnap { struct BatchLayout; struct ComputeLayout; }

struct PassRegion {
    uint32_t command_blocks_count = 0;
    uint32_t commands = 0;
    uint32_t cmd_base = 0;
};

struct PassRegions {
    std::vector<PassRegion> per_pass;
    uint32_t total_commands = 0;
};

struct PassAnchor {
    static PassAnchor ChainStart() { return {}; }
    static PassAnchor After(std::string pass_name) { return PassAnchor{ std::move(pass_name) }; }
    std::optional<std::string> after_pass;
};

using FrameStep = std::variant<RenderPassStep*, ComputePassStep*, BlitPassStep*>;

struct RenderPassCell  { std::string name; std::unique_ptr<RenderPassStep>  object; };
struct ComputePassCell { std::string name; std::unique_ptr<ComputePassStep> object; };
struct BlitPassCell    { std::string name; std::unique_ptr<BlitPassStep>    object; };

using RenderPassRegistry  = ResourceRegistry<RenderPassCell,  RenderPassId>;
using ComputePassRegistry = ResourceRegistry<ComputePassCell, ComputePassId>;
using BlitPassRegistry    = ResourceRegistry<BlitPassCell,    BlitPassId>;

class MaterialManager;
class PipeManager;
class ObjectManager;
class BufferManager;

class PassManager
{
public:
    PassManager();
	RenderPassStep* CreateRenderPass(const RenderPassName& name, std::function<void(SDL_GPUCommandBuffer*, PassManager*, RenderPassStep&)> render_function, RenderPassTexturesInfo&& rptd, const PassAnchor& anchor);
	ComputePassStep* CreateComputePass(const ComputePassName& name, std::function<void(SDL_GPUCommandBuffer*, PassManager*, ComputePassStep&, uint8_t)> compute_function, const PassAnchor& anchor);
	ComputePassStep* CreateComputePrepass(const ComputePrepassName& name, std::function<void(SDL_GPUCommandBuffer*, PassManager*, ComputePassStep&, uint8_t)> compute_function, const PassAnchor& anchor);

	BlitPassStep* CreateBlitPass(const BlitPassName& name, TextureAtlas* src, TextureAtlas* dst, const PassAnchor& anchor,
		SDL_GPUFilter filter = SDL_GPU_FILTER_NEAREST, SDL_GPULoadOp load_op = SDL_GPU_LOADOP_DONT_CARE);

	void SetSwapchain(SDL_GPUTexture* tex, uint32_t w, uint32_t h);
	TextureAtlas* GetSwapchainAtlas() { return &swapchain_atlas; }
	void ResolveAllTextureTargets();

	void FillRenderPasses();
	void ExecutePassesSteps(SDL_GPUCommandBuffer* cb, uint8_t pass_frame);
	void ExecutePrepassesSteps(SDL_GPUCommandBuffer* cb, uint8_t pass_frame);
	void RenderPassStandardBody(SDL_GPUCommandBuffer* cb, RenderPassStep* render_pass, BufferManager* bm, TextureManager* tm, uint32_t region_index, const void* push_data_raw);
	void ComputePassStandardBody(SDL_GPUCommandBuffer* cb, ComputePassStep* compute_pass, BufferManager* bm, const void* push_data_raw, const void* dispatch_data_raw, uint8_t pass_frame);
	void BlitPassStandardBody(SDL_GPUCommandBuffer* cb, BlitPassStep& blit_pass);

	void SetRenderFrame(uint8_t frame, const RenderSnap::BatchLayout* layout) { render_frame = frame; render_layout = layout; }
	uint8_t RenderFrame() const { return render_frame; }

	void CreateRegionCountInstruction(const RenderPassName& name, std::function<uint32_t(uint8_t)> fn);

	void StampRegions(uint8_t slot, const RenderSnap::BatchLayout* layout);
	const PassRegions& AskRegions(uint8_t slot) const { return regions[slot]; }
	void StampComputeLayout(uint8_t slot, const RenderSnap::ComputeLayout* layout) { compute_layouts[slot] = layout; }
	RenderPassStep* GetRenderPassStep(const RenderPassName& name, bool no_log = false);
	RenderPassStep*  GetRenderPassStep(RenderPassId id) const   { return render_steps.Get(id); }
	ComputePassStep* GetComputePassStep(ComputePassId id) const { return compute_steps.Get(id); }
	BlitPassStep*    GetBlitPassStep(BlitPassId id) const       { return blit_steps.Get(id); }

	RenderPassId  RenderPassIdOf(const RenderPassName& name) const   { return render_steps.Find(name); }
	ComputePassId ComputePassIdOf(const ComputePassName& name) const { return compute_steps.Find(name); }
	BlitPassId    BlitPassIdOf(const BlitPassName& name) const       { return blit_steps.Find(name); }
	const std::string& RenderPassNameOf(RenderPassId id) const   { return render_steps.NameOf(id); }
	const std::string& ComputePassNameOf(ComputePassId id) const { return compute_steps.NameOf(id); }

	const RenderPassRegistry&  GetRenderPasses() const  { return render_steps; }
	const ComputePassRegistry& GetComputePasses() const { return compute_steps; }

	const std::vector<RenderPassStep*>& GetOrderedRenderPasses() { return ordered_passes; }
	const std::vector<ComputePassStep*>& GetOrderedComputePasses() { return ordered_compute_steps; }
	const std::list<ComputePassStep*>& GetOrderedComputePrepasses() { return ordered_compute_prepass_steps; }
	std::vector<std::string> OrderedPassNames() const;

	~PassManager();

private:
	bool IsPassNameTaken(const std::string& name) const;
	bool CanCreatePass(const std::string& name, const char* caller) const;
	std::optional<FrameStep> FindFrameStep(const std::string& name) const;
	std::optional<std::list<FrameStep>::iterator> FrameInsertPosition(const PassAnchor& anchor, const std::string& name, const char* caller);
	std::optional<std::list<ComputePassStep*>::iterator> PrepassInsertPosition(const PassAnchor& anchor, const std::string& name, const char* caller);

	void ExecuteRenderBatches(SDL_GPUCommandBuffer* cb, SDL_GPURenderPass* SDL_rp, const RenderPassStep& rp, BufferManager* bm, TextureManager* tm, uint32_t additional_offset, const void* push_data_raw);
	RenderPassRegistry  render_steps;
	ComputePassRegistry compute_steps;
	BlitPassRegistry    blit_steps;

	std::vector<RenderPassStep*> ordered_passes;
	std::vector<ComputePassStep*> ordered_compute_steps;
	std::list<ComputePassStep*> ordered_compute_prepass_steps;
	std::list<FrameStep> ordered_execution;

	TextureAtlas swapchain_atlas{};

	uint8_t render_frame = 0;
	const RenderSnap::BatchLayout* render_layout = nullptr;

	std::unordered_map<RenderPassId, std::function<uint32_t(uint8_t)>> region_count_instructions;
	PassRegions regions[BUFFERING_LEVEL];
	const RenderSnap::ComputeLayout* compute_layouts[BUFFERING_LEVEL] = {};

	bool passes_filled = false;
};
#pragma once
#include <unordered_map>
#include <memory>
#include <optional>
#include <vector>
#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include "config.h"
#include "ShaderManager.h"

class PassManager;

// Шейдер в ключе — данными (VSD/FSD), а не SDL_GPUShader: GPU-шейдер общий у вершинников с одним
// байткодом, а раскладка вершин у них разная. Пара «id + адрес» ломается, если в одну ячейку дважды
// положить новый объект между пересборками словаря (WARNINGS.md).
struct GraphicsPipelineKey {
	VertexShaderId            vs_id;
	const VertexShaderData*   vsd = nullptr;
	FragmentShaderId          fs_id;
	const FragmentShaderData* fsd = nullptr;
	ShaderProgramDescription  spd;
	std::vector<SDL_GPUTextureFormat> color_formats;
	SDL_GPUTextureFormat      depth_format = SDL_GPU_TEXTUREFORMAT_INVALID;

	bool operator==(const GraphicsPipelineKey&) const = default;
};

struct GraphicsPipelineKeyHash {
	size_t operator()(const GraphicsPipelineKey& k) const;
};

// Та же пара «id + адрес», что у графического ключа, с той же граблей.
struct ComputePipelineKey {
	ComputeShaderId          cs_id;
	const ComputeShaderData* csd = nullptr;

	bool operator==(const ComputePipelineKey&) const = default;
};

struct ComputePipelineKeyHash {
	size_t operator()(const ComputePipelineKey& k) const;
};

class PipeManager
{
public:
	PipeManager(SDL_GPUDevice* device, SDL_Window* win);
	void CreateGraphicsPipelines(const ShaderProgramRegistry& shader_programs, ShaderManager* sm, PassManager* pass_manager);
	void CreateComputePipelines(const ComputeProgramRegistry& compute_shader_programs, ShaderManager* sm);

	SDL_GPUColorTargetDescription MakeNoColorTarget();

	std::shared_ptr<SDL_GPUGraphicsPipeline> GetGraphicsPipeline(const ShaderProgram& sp, ShaderManager* sm, PassManager* pass_manager, bool no_log = false) const;
	std::shared_ptr<SDL_GPUComputePipeline> GetComputePipeline(const ComputeShaderProgram& csp, ShaderManager* sm, bool no_log = false) const;

	SDL_GPUDepthStencilTargetInfo depthTargetInfo{};

private:
	std::optional<GraphicsPipelineKey> MakeGraphicsPipelineKey(const ShaderProgram& sp, ShaderManager* sm, PassManager* pass_manager) const;
	std::shared_ptr<SDL_GPUGraphicsPipeline> CreateGraphicsPipeline(const GraphicsPipelineKey& key);
	std::optional<ComputePipelineKey> MakeComputePipelineKey(const ComputeShaderProgram& csp, ShaderManager* sm) const;
	std::shared_ptr<SDL_GPUComputePipeline> CreateComputePipeline(const ComputePipelineKey& key);

	std::unordered_map<GraphicsPipelineKey, std::shared_ptr<SDL_GPUGraphicsPipeline>, GraphicsPipelineKeyHash> graphics_pipelines;
	std::unordered_map<ComputePipelineKey, std::shared_ptr<SDL_GPUComputePipeline>, ComputePipelineKeyHash> compute_pipelines;

	SDL_Window* win;
	SDL_GPUDevice* dev;

};


#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>
#include <SDL3/SDL_gpu.h>
#include "ResourceId.h"
#include "RenderCommandData.h"

struct BufferData;
struct TextureAtlas;

namespace BatchKeys {
	using CommandBatchKey = uint64_t;
	using TextureBatchKey = uint64_t;
	using GpuResourceBatchKey = uint64_t;
	using ShaderBatchKey = uint64_t;
	using MatSpKey = uint64_t;
	using InstanceGroupKey = uint64_t;
};

struct SubMeshDraw {
    uint32_t index_count = 0;
    uint32_t index_offset = 0;
    uint32_t vertex_offset = 0;
};

// Сущности, которые в проходе рисуются одинаковым набором команд. Все листы группы делят её
// записи PIB: first_instance/num_instances у них общие.
struct InstanceGroup {
    uint8_t  lod_count = 1;
    ModelId  root_model;
};

struct CommandBatch {
    // Сквозной номер группы, как в InstanceGroupTable::group_of: индекс её диапазона в DrawPopulation::Ranges().
    uint32_t    group = 0;
    uint8_t     level = 0;
    SubMeshDraw submesh;
};

struct TextureBatch {
    std::unordered_map<BatchKeys::CommandBatchKey, CommandBatch> command_batches;
    std::vector<UVL_Block> texture_uvl;
    VariantLayout variant_layout;
    // Тот же блоб, что у материала, а не копия: правку слайдером в инспекторе видно сразу.
    // Ссылка ВЛАДЕЮЩАЯ, поэтому материал вправе умереть раньше слепка (см. SpBinding::params).
    std::shared_ptr<std::vector<uint8_t>> params;
    PushInstructions push_instructions;
    uint32_t indirect_command_index = 0;
    uint32_t draw_count = 0;
    bool enabled = true;
};

struct GpuResourceBatch {
    std::unordered_map<BatchKeys::TextureBatchKey, TextureBatch> texture_batches;
    std::vector<BufferData*> vertexStorageBuffers;
    std::vector<BufferData*> fragmentStorageBuffers;
    std::vector<TextureAtlas*> slot_atlases;
    bool enabled = true;
};

struct ShaderBatch {
    std::unordered_map<BatchKeys::GpuResourceBatchKey, GpuResourceBatch> resource_batches;
    std::vector<BufferData*> vertexBuffers;
    BufferData* indexBuffer = nullptr;
    std::shared_ptr<SDL_GPUGraphicsPipeline> pipeline;
    bool enabled = true;
};

struct PassBatches {
    std::unordered_map<BatchKeys::ShaderBatchKey, ShaderBatch> shader_batches;
    std::vector<InstanceGroup> instance_groups;
    std::vector<TextureAtlas*> global_atlases;
    uint32_t num_commands = 0;
    bool enabled = true;
};

struct BatchLayout {
    std::vector<PassBatches> passes;
    BufferData* indirectBuffer = nullptr;
};

struct ComputeDispatch {
    std::shared_ptr<SDL_GPUComputePipeline> pipeline;
    PushInstructions push_instructions;
    std::function<void(DispatchSizeBinder&, const void*)> dispatch_func;
    std::vector<BufferData*> ro_storage_buffers;
    std::vector<BufferData*> rw_storage_buffers;
    std::vector<TextureAtlas*> ro_storage_textures;
    std::vector<ComputeRWStorageTextureRef> rw_storage_textures;
    std::vector<TextureAtlas*> texture_binding;
    uint32_t threadcount_x = 1;
    uint32_t threadcount_y = 1;
    uint32_t threadcount_z = 1;
};

struct ComputeLayout {
    std::vector<std::vector<ComputeDispatch>> passes;
};

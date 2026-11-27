#pragma once
#include <vector>
#include <string>
#include <cstddef>
#include <functional>
#include <memory>
#include <SDL3/SDL_gpu.h>
#include "SDL3_shadercross/SDL_shadercross.h"
#include "ShaderTypes.h"
#include "Aliases.h"
#include "ResourceId.h"
#include "ResourceTags.h"


struct BufferData;
struct RenderPassStep;
struct ComputePassStep;
struct TextureAtlas;

namespace ShaderBase {
    struct StageVar
    {
        Uint32 location = 0;
        SDL_ShaderCross_IOVarType type = SDL_SHADERCROSS_IOVAR_TYPE_UNKNOWN;
        Uint32 components = 0;
    };

    struct ShaderData
    {
        std::shared_ptr<SDL_GPUShader> shader;
        size_t shader_size = 0;
        Uint8* shader_code = nullptr;
        SDL_ShaderCross_GraphicsShaderResourceInfo resources{};
        std::vector<StageVar> inputs;
        std::vector<StageVar> outputs;
        bool declares_point_size = false;
    };
}

struct VertexShaderData {
    ShaderBase::ShaderData shader_data;
    std::vector<SDL_GPUVertexAttribute> attributes;
    std::vector<SDL_GPUVertexBufferDescription> vbs;
    std::string source_path;
    std::vector<BufferId> vertex_buffer_ids;
    std::string    pool_name;
    std::vector<VertexFieldId> vertex_field_ids;
    BufferId       index_buffer_id;
    std::vector<ShaderDefine> defines;
    std::vector<PushKindId> push_kind_ids;
    ResourceTag tags = ResourceTag::None;
};

struct FragmentShaderData {
    ShaderBase::ShaderData shader_data;
    std::string source_path;
    std::vector<ShaderDefine> defines;
    std::vector<PushKindId> push_kind_ids;
    ResourceTag tags = ResourceTag::None;
};

struct ComputeShaderData {
	Uint8* spv_code = nullptr;
	size_t spv_size = 0;
    std::string source_path;
    std::vector<ShaderDefine> defines;
    Uint32 threadcount_x = 1;
    Uint32 threadcount_y = 1;
    Uint32 threadcount_z = 1;
    Uint32 num_samplers = 0;
    Uint32 num_readonly_storage_textures = 0;
    Uint32 num_readonly_storage_buffers = 0;
    Uint32 num_readwrite_storage_textures = 0;
    Uint32 num_readwrite_storage_buffers = 0;
    Uint32 num_uniform_buffers = 0;
    std::vector<PushKindId> push_kind_ids;
    ResourceTag tags = ResourceTag::None;
};

struct ShaderProgram {
    VertexShaderId vs_id;
    std::vector<BufferId> vertex_shader_buffer_ids;

    FragmentShaderId fs_id;
    std::vector<BufferId> fragment_shader_buffer_ids;

    std::vector<TextureSlotRole> required_slots;

	ShaderProgramDescription spd;
    RenderPassId render_pass_id;

    std::string debug_name;
    ResourceTag tags = ResourceTag::None;
};


struct ComputeShaderProgram {
    ComputeShaderId cs_id;
    std::vector<BufferId> rw_storage_buffer_ids;
    std::vector<BufferId> ro_storage_buffer_ids;
    std::vector<ComputeRWTextureBinding> rw_storage_textures;
    std::vector<AtlasId> ro_storage_texture_ids;
    std::vector<AtlasId> texture_sampler_ids;

    ComputePassId compute_pass_id;
    std::shared_ptr<SDL_GPUComputePipeline> pipeline;
    ResourceTag tags = ResourceTag::None;
    std::string debug_name;
};

struct ShaderProgramCell {
    std::string name;
    std::unique_ptr<ShaderProgram> object;
};

struct ComputeProgramCell {
    std::string name;
    std::unique_ptr<ComputeShaderProgram> object;
};

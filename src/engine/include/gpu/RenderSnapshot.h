#pragma once
#include <cstdint>
#include <vector>
#include <array>
#include <memory>
#include <functional>
#include <SDL3/SDL_gpu.h>
#include "RenderCommandData.h"

struct BufferData;
struct PushConstantBinder;

namespace RenderSnap {

    struct ShadowCam {
        float   max_range = 0.0f;
        uint8_t is_ortho = 0;
    };

    struct LightCams {
        std::vector<ShadowCam> cams;
        // Число ИСТОЧНИКОВ, а не камер.
        uint32_t num_lights = 0;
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
}

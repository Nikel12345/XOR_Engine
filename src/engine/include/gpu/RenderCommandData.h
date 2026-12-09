#pragma once
#include <bit>
#include <cassert>
#include <cstddef>
#include <vector>
#include <unordered_map>
#include <memory>
#include <typeindex>
#include <SDL3/SDL_gpu.h>
#include "Aliases.h"
#include "ShaderTypes.h"
#include "TextureData.h"

struct BufferData;
struct TextureData;
struct TextureAtlas;

class PassManager;

// Строки трансформа нет: сущность transformless (её vs строит позицию сам) либо запись ещё не
// заполнена. Оба случая читаются одинаково.
inline constexpr uint32_t kPibNoRow = 0xFFFFFFFFu;

// Должно совпадать с TextureData из texture_batch.hlsli: шейдер читает блок как uint4 и распаковывает
// unpackUnorm2x16, поэтому пары x/y обязаны лежать в одном слове.
struct alignas(16) UVL_Block {
    uint16_t uv_offset_x = 0;
    uint16_t uv_offset_y = 0;
    uint16_t uv_scale_x = 0;
    uint16_t uv_scale_y = 0;
    uint32_t layer = 0;
};
static_assert(std::endian::native == std::endian::little,
              "UVL_Block ложится в GPU-слова побайтно");
static_assert(sizeof(UVL_Block) == 4 * sizeof(uint32_t));

inline UVL_Block MakeUVL(const TextureData& placement) {
    return { placement.uv_offset_x, placement.uv_offset_y,
             placement.uv_scale_x,  placement.uv_scale_y, placement.layer };
}

// Должно совпадать с material_api.hlsl.
struct SlotWord {
    uint8_t  count = 0;
    uint8_t  cell  = 0;
    uint16_t base  = 0;
};
static_assert(std::endian::native == std::endian::little,
              "SlotWord ложится в GPU-слово побайтно");
static_assert(sizeof(SlotWord) == sizeof(uint32_t) && alignof(SlotWord) <= alignof(uint32_t));

// Должно совпадать с texture_batch.hlsli: там слоты лежат по четыре в uint4, а структура занимает
// целое число 16-байтных регистров, и таблица UVL в блоке начинается сразу за ней.
static_assert(MAX_SLOTS % 4 == 0, "slot_layout в шейдере — uint4 на четыре слота");
struct alignas(16) VariantLayout {
    SlotWord slot[MAX_SLOTS] = {};
    uint32_t material_index = 0;
};

// TextureUVLBlock из texture_batch.hlsli. Пушится целиком: хвост таблицы за заполненными записями — нули.
struct TextureUVLPush {
    VariantLayout variants;
    UVL_Block     textures[MAX_UVL_BLOCKS];
};
static_assert(offsetof(TextureUVLPush, textures) == MAX_SLOTS * sizeof(SlotWord) + 16,
              "в HLSL таблица начинается со следующего регистра за material_index");

// Потолок SDL (MAX_COLOR_TARGET_BINDINGS в его исходниках).
inline constexpr uint32_t MAX_COLOR_TARGETS = 8;

struct ColorTarget {
    SDL_GPUColorTargetInfo info{};
    TextureAtlas*          atlas = nullptr;
};

struct RenderPassTexturesInfo {
    // append-only: каждый вызов добавляет НОВЫЙ color target, то есть ещё один выход фрагментника
    void CreateColorTextureInfo(TextureAtlas* atlas, SDL_GPULoadOp load_op, SDL_GPUStoreOp store_op, SDL_FColor color);
    void CreateDepthTextureInfo(TextureAtlas* atlas, SDL_GPULoadOp load_op, SDL_GPUStoreOp store_op);
    void ResolveTargets();

    void SetColorTargetInfoLayer(uint32_t layer, uint32_t index = 0) { color_targets[index].info.layer_or_depth_plane = layer; };
    uint32_t CollectColorTargetInfos(SDL_GPUColorTargetInfo* out, uint32_t capacity) const;

    std::vector<ColorTarget> color_targets;
    SDL_GPUDepthStencilTargetInfo depthTargetInfo{};
    TextureAtlas*      depth_atlas = nullptr;
private:
};

struct RenderPassStep {
    RenderPassTexturesInfo renderPassTexsData;
    std::function<void(SDL_GPUCommandBuffer*, PassManager*, RenderPassStep&)> render_function;

    std::vector<TextureAtlas*> global_texture_bindings;
    void SetGlobalTextures(std::vector<TextureAtlas*> atlases);

    // ПОТОКИ: пишет render-поток (тело прохода) и он же UI — UI рисуется внутри RenderFunc.
    std::vector<uint8_t> state;
    std::type_index      state_struct = typeid(void);
    std::string          state_type;
    template<class T> T* State() {
        return state.size() >= sizeof(T) ? reinterpret_cast<T*>(state.data()) : nullptr;
    }
    std::string debug_name;
    uint32_t ordinal = 0;
};

struct BlitPassStep {
    TextureAtlas* src = nullptr;
    TextureAtlas* dst = nullptr;
    uint32_t src_mip = 0;
    uint32_t src_layer = 0;
    SDL_GPUFilter filter = SDL_GPU_FILTER_NEAREST;
    SDL_GPULoadOp load_op = SDL_GPU_LOADOP_DONT_CARE;
    std::string debug_name;
};

struct ComputeRWStorageTextureRef {
    TextureAtlas* atlas = nullptr;
    uint32_t mip_level = 0;
    uint32_t layer = 0;
};

struct ComputePassStep {
    std::function<void(SDL_GPUCommandBuffer*, PassManager*, ComputePassStep&, uint8_t)> compute_function;
    std::vector<uint8_t> state;
    std::type_index      state_struct = typeid(void);
    std::string          state_type;
    template<class T> T* State() {
        return state.size() >= sizeof(T) ? reinterpret_cast<T*>(state.data()) : nullptr;
    }
    std::string debug_name;
    uint32_t ordinal = UINT32_MAX;
};

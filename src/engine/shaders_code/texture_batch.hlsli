#ifndef TEXTURE_BATCH_HLSLI
#define TEXTURE_BATCH_HLSLI

// Каждый шейдер с маркером uvl объявляет блок TextureUVLBlock из VariantLayout variants и
// TextureData textures[MAX_UVL_BLOCKS], со своим регистром. Зеркало TextureUVLPush из
// RenderCommandData.h.

// Приходят ДЕФАЙНАМИ (DefaultShaderProgramSet::SetDefaultShaders, они же в ключе кэша .spv).
// Дефолты держат шейдеры, собранные без них, и обязаны совпадать с C++ (ShaderTypes.h).
#ifndef MAX_SLOTS
#define MAX_SLOTS 12
#endif
#ifndef MAX_UVL_BLOCKS
#define MAX_UVL_BLOCKS 32
#endif

struct TextureData { uint4 data; };

struct VariantLayout {
    uint4 slot_layout[MAX_SLOTS / 4];   // (base<<16)|(cell<<8)|count на слот
    uint  material_index;
};

#endif

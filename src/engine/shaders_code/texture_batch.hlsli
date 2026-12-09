#ifndef TEXTURE_BATCH_HLSLI
#define TEXTURE_BATCH_HLSLI

// Блок текстурного батча: раскладка вариантов, за ней таблица UVL. Его объявляет каждый шейдер,
// которому пушится `uvl`, — со своим регистром, но с этими полями в этом порядке:
//
//   //@push uvl
//   cbuffer TextureUVLBlock : register(bN, space3) {
//       VariantLayout variants;
//       TextureData   textures[MAX_UVL_BLOCKS];
//   };
//
// Зеркало TextureUVLPush из RenderCommandData.h. Таблица начинается за раскладкой, поэтому шейдер,
// не читающий варианты, всё равно объявляет поле variants.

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

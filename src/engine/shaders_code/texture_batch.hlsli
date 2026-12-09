#ifndef TEXTURE_BATCH_HLSLI
#define TEXTURE_BATCH_HLSLI

// Каждый шейдер с маркером uvl объявляет блок TextureUVLBlock из VariantLayout variants и
// TextureData textures[MAX_UVL_BLOCKS], со своим регистром. Зеркало TextureUVLPush из
// RenderCommandData.h.

#ifndef MAX_SLOTS
#error "MAX_SLOTS is not defined: the engine passes it to every shader (ShaderTypes.h)"
#endif
#ifndef MAX_UVL_BLOCKS
#error "MAX_UVL_BLOCKS is not defined: the engine passes it to every shader (ShaderTypes.h)"
#endif

struct TextureData { uint4 data; };

struct VariantLayout {
    uint4 slot_layout[MAX_SLOTS / 4];   // (base<<16)|(cell<<8)|count на слот
    uint  material_index;
};

#endif

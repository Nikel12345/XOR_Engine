#ifndef TRANSPARENT_MATERIAL_BLOCK_HLSLI
#define TRANSPARENT_MATERIAL_BLOCK_HLSLI

// Раскладка — TransparentMaterialParams (MaterialParams.h): поле, изменённое только с одной
// стороны, сдвигает байты всем поверхностям с этим блоком без ошибки компиляции.
#ifndef MATERIAL_BLOCK_REGISTER
#error "MATERIAL_BLOCK_REGISTER is not defined: include the pass prologue (material_api.hlsl) before the material block"
#endif

cbuffer MaterialBlock : MATERIAL_BLOCK_REGISTER {
    float alpha;   // множитель прозрачности
};

#endif

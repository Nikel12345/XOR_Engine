#ifndef OPAQUE_MATERIAL_BLOCK_HLSLI
#define OPAQUE_MATERIAL_BLOCK_HLSLI

// Раскладка — OpaqueMaterialParams (MaterialParams.h): поле, изменённое только с одной стороны,
// сдвигает байты всем поверхностям с этим блоком без ошибки компиляции.
#ifndef MATERIAL_BLOCK_REGISTER
#error "MATERIAL_BLOCK_REGISTER is not defined: include the pass prologue (material_api.hlsl) before the material block"
#endif

cbuffer MaterialBlock : MATERIAL_BLOCK_REGISTER {
    float4 baseColor;
    float3 emissive;
    float  emissiveStrength;
    float  metallic;
    float  roughness;
    float  heightScale;       // глубина POM (0 = выключен); альфа normal-карты = ВЫСОТА (depth = 1-A)
    float  pomBias;           // префильтр POM к крупным деталям (нужны мипы у normal-атласа)
};

#endif

#ifndef TRANSPARENT_SURFACE_HLSL
#define TRANSPARENT_SURFACE_HLSL

// ПОЛЬЗОВАТЕЛЬСКАЯ часть прозрачного материала. Движковый контракт — из пролога; здесь
// только блок параметров + логика поверхности.
#include "transparent_pass/material_api.hlsl"
#include "transparent_pass/transparent_material_block.hlsli"

SurfaceData getSurface(PSInput input, bool isFrontFace)
{
    SurfaceData s;
    float4 alb  = SampleAlbedo(input.v_uv);
    s.baseColor = alb.rgb;
    s.normal    = SampleNormalWorld(input, input.v_uv, isFrontFace);
    s.alpha     = alb.a * alpha * input.v_alpha;   // текстура × per-material × per-instance
    return s;
}

// База пасса (свет + main) подключается В КОНЦЕ — это обычный фрагментный шейдер, штатный
// CreateFragmentShader, без движковой склейки.
#include "transparent_pass/transparent.frag.hlsl"

#endif

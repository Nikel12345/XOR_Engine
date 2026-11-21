#include "main_pass/pass_targets.hlsl"

struct PSInput
{
    float4 sv_pos : SV_Position;
    [[vk::location(0)]] float2 v_uv : TEXCOORD0;
};

struct PSOutput
{
    MAIN_PASS_TARGETS
};

PSOutput main(PSInput input)
{
    const uint2 cell = uint2(floor(frac(input.v_uv) * 4.0));
    const bool  red  = ((cell.x + cell.y) & 1u) == 0u;

    PSOutput o;
    o.color    = float4(red ? 1.0 : 0.0, 0.0, 0.0, 1.0);
    o.emission = float4(0.0, 0.0, 0.0, 0.0);
    o.ambient  = float4(0.0, 0.0, 0.0, 0.0);
    return o;
}

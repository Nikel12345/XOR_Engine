#ifndef MAIN_PASS_VARYINGS_HLSLI
#define MAIN_PASS_VARYINGS_HLSLI

// Выход вершинника основного прохода и вход фрагментника всех его прологов (main, transparent,
// untextured) — одна структура: место члена задаёт его location с обеих сторон.
struct MainPassVaryings
{
    float4 position                             : SV_Position;
    [[vk::location(0)]] float2 v_uv             : TEXCOORD0;
    [[vk::location(1)]] float3 v_worldPos       : TEXCOORD1;
    [[vk::location(2)]] float3 v_worldNormal    : TEXCOORD2;
    [[vk::location(3)]] float3 v_worldTangent   : TEXCOORD3;
    [[vk::location(4)]] float3 v_worldBitangent : TEXCOORD4;
    [[vk::location(5)]] float  v_alpha          : TEXCOORD5;
    // Строка трансформа этого инстанса (-1 = строки нет). Нужна фрагментнику, чтобы
    // прочитать префикс состояний вариантов; сам буфер вершинник НЕ читает — иначе его обязана
    // была бы биндить КАЖДАЯ sp с этим вершинником, включая чужие (теневые, фрактальные игровые).
    // nointerpolation: это индекс, а не величина.
    [[vk::location(6)]] nointerpolation int v_row : TEXCOORD6;
#ifdef VERTEX_POINT_SIZE
    // Vulkan размер точки не подразумевает: без записи он не определён.
    [[vk::builtin("PointSize")]] float psize : PSIZE;
#endif
};

#endif

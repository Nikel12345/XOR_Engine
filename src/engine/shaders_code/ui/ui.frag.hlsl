// UI-фрагментник: обычный текстурный (albedo как main_pass, но БЕЗ освещения) + композит текста.
// Фон = bg_color × albedo. Текст = text_color, замаскированный покрытием глифа из TextAtlas
// (разреженный канал по row). depth_write включён, поэтому прозрачные пиксели ОТБРАСЫВАЕМ (clip),
// чтобы перекрытие решала z, а не порядок отрисовки (см. решение по прозрачности UI).

#include "ui/glyph_text.hlsli"

struct PSInput
{
    float4 sv_pos                    : SV_Position;
    [[vk::location(0)]] float2 v_uv  : TEXCOORD0;
    [[vk::location(1)]] float  v_alpha : TEXCOORD1;
    [[vk::location(2)]] nointerpolation uint v_row : TEXCOORD2;
};

// Глобалка прохода: TextAtlas (R8, покрытие/ глифов) — слот 0.
[[vk::combinedImageSampler]] Texture2DArray<float> u_glyph        : register(t0, space2);
[[vk::combinedImageSampler]] SamplerState          u_glyphSampler : register(s0, space2);
// Слот материала: фон (albedo) — слот 1 (после глобалки).
[[vk::combinedImageSampler]] Texture2DArray u_albedo        : register(t1, space2);
[[vk::combinedImageSampler]] SamplerState   u_albedoSampler : register(s1, space2);

// ── Storage-буферы (нумеруются ПОСЛЕ сэмплеров: 2 сэмплера → t2..). Разреженный текст-канал. ──
SPARSE_CHANNEL(Text, t2, space2)                               // → TextWords, TextRank(row)
// На текст-элемент, индекс = rank. Размеры — в высотах строки. Только скаляры: шаг буфера обязан
// совпадать с пятью uint32 на запись в UI_DataModule.
struct TextSpan { uint offset; uint count; float width; float height; float indent; };
StructuredBuffer<TextSpan> TextIndex : register(t3, space2);
StructuredBuffer<uint>  TextPool  : register(t4, space2);      // коды глифов подряд
StructuredBuffer<uint4> GlyphUVL  : register(t5, space2);      // code → UVL глифа (.w = advance-биты)

// ── Потолки раскладки вариантов ──
// Приходят ДЕФАЙНАМИ (DefaultShaderProgramSet::SetDefaultShaders, они же в ключе кэша .spv).
// Дефолты держат сборку без них и ОБЯЗАНЫ совпадать с C++ (ShaderTypes.h).
#ifndef MAX_SLOTS
#define MAX_SLOTS 12
#endif
#ifndef MAX_VARIATIVE_SLOTS
#define MAX_VARIATIVE_SLOTS 4
#endif
#ifndef MAX_UVL_BLOCKS
#define MAX_UVL_BLOCKS 32
#endif
#ifndef UI_LINE_BREAK_CODE
#error "UI_LINE_BREAK_CODE is not defined: ui_fs gets it from DefaultShaderSet (FontManager.h)"
#endif

// ── Униформы (space3): b0 = UVL слотов материала (albedo), b1 = MaterialBlock (UIMaterialParams),
//    b2 = раскладка таблицы UVL (варианты). Порядок фиксирован пушем в ExecuteRenderBatches. ──
struct TextureData { uint4 data; };
// Таблица СГРУППИРОВАНА ПО СЛОТАМ: подряд все блоки слота, внутри группы [0] — дефолт. Индекс
// блока слота НЕ равен номеру слота — только через TexIndex. У материала без вариантов
// вырождается в прежний плотный UVL по required_slots (у UI это один albedo).
//@push uvl
cbuffer TextureUVLBlock : register(b0, space3) { TextureData textures[MAX_UVL_BLOCKS]; };
//@push material_params
cbuffer MaterialBlock   : register(b1, space3) { float4 bg_color; float4 text_color; float4 text_params; };
// text_params.x = text_height (доля высоты ректа под строку), .y = text_anchor (0=верх..1=низ).
//@push variant_layout
cbuffer VariantLayoutBlock : register(b2, space3) {
    uint4 slot_layout[MAX_SLOTS / 4];   // (base<<16)|(cell<<8)|count на слот
    uint  material_index;               // offset 48 — массив кончается на 16-байтной границе
};

// ПЕРЕКЛЮЧЕНИЕ вариантов — opt-in по TEXTURE_VARIANTS (ставит Engine своим ui_fs). Без него
// шейдер собирается без обоих буферов и показывает ДЕФОЛТ слота: адресация через base остаётся
// (она в пуше), пропадает только выбор. Симметрично прологу main-пасса.
#ifdef TEXTURE_VARIANTS
// 2 сэмплера + 4 текст-буфера (t2..t5) → канал состояний t6..t8. Тот же механизм, что у текста
// строкой выше. Строку трансформа вершинник уже отдаёт (v_row — он же адресует текст-канал),
// новых полей не нужно.
SPARSE_CHANNEL(TexState, t6, space2)                            // → TexStateWords, TexStateRank(row)
StructuredBuffer<uint> TexStateIndex : register(t7, space2);    // смещение ячеек носителя
StructuredBuffer<uint> TexState      : register(t8, space2);

// -1 = переключать нечего (строка не носитель). Дальше по коду важен только знак.
int TexStateOfs(int row)
{
    const int r = TexStateRank(row);
    return (r < 0) ? -1 : int(TexStateIndex[r]);
}
#endif

// Индекс блока UVL для слота s. Три проверки с разными ролями: g_stateOfs >= 0 — безопасность
// (нет элемента → индекс ушёл бы в минус), v >= count — корректность (номер протух), count > 1 —
// стоимость (иначе storage читал бы каждый пиксель каждого материала). См. main_pass/material_api.
uint TexIndex(uint s, int state_ofs)
{
    uint L     = slot_layout[s >> 2][s & 3];
    uint count = L & 0xFFu;
    uint v = 0u;
#ifdef TEXTURE_VARIANTS
    if (count > 1u && state_ofs >= 0)
        v = TexState[state_ofs + material_index * MAX_VARIATIVE_SLOTS + ((L >> 8) & 0xFFu)];
    if (v >= count) v = 0u;
#endif
    return (L >> 16) + v;
}

float4 sampleAlbedo(float2 uv, int row)
{
    // Префикс читаем здесь, а не в вершиннике: буфер в ВЕРШИННОМ списке обязана была бы биндить
    // каждая sp с этим вершинником. row у нас уже есть — им же адресуется текст-канал.
#ifdef TEXTURE_VARIANTS
    const int state_ofs = TexStateOfs(row);
#else
    const int state_ofs = -1;
#endif
    const uint b = TexIndex(0, state_ofs);   // 0 — единственный слот UI-материала (Albedo)
    float2 off = unpackUnorm2x16(textures[b].data.x);
    float2 scl = unpackUnorm2x16(textures[b].data.y);
    uint   lay = textures[b].data.z;
    return u_albedo.Sample(u_albedoSampler, float3(uv * scl + off, float(lay)));
}

float4 main(PSInput input) : SV_Target0
{
    // Фон: albedo × тинт.
    float4 bg = sampleAlbedo(input.v_uv, int(input.v_row)) * bg_color;
    bg.a *= input.v_alpha;

    // Текст: покрытие глифа из разреженного канала по row.
    float coverage = 0.0;
    const int text_rank = TextRank(int(input.v_row));

    if (text_rank >= 0) {
        const TextSpan span = TextIndex[text_rank];
        // Переносы уже в потоке (UI_Yoga), поэтому текст лежит размером шрифта от левого верхнего
        // угла узла со сдвигом indent: pen — позиция пикселя в высотах строки, в тех же единицах, что
        // advance в GlyphUVL[code].w. Что не легло в узел, не рисуется.
        const float2 pen = saturate(input.v_uv) * float2(span.width, span.height) - float2(span.indent, 0.0);
        if (span.count > 0u && pen.x >= 0.0) {
            const uint   targetLine = uint(pen.y);
            const float  localY     = pen.y - float(targetLine);
            uint  lineIndex = 0u;
            float accum     = 0.0;
            [loop] for (uint i = 0u; i < span.count; ++i) {
                uint code = TextPool[span.offset + i];
                if (code == UI_LINE_BREAK_CODE) {
                    if (lineIndex == targetLine) break;
                    ++lineIndex;
                    continue;
                }
                if (lineIndex != targetLine) continue;
                float a = asfloat(GlyphUVL[code].w);
                if (pen.x < accum + a) {
                    float localX = (a > 0.0) ? (pen.x - accum) / a : 0.0;   // 0..1 в advance-слоте
                    coverage = UIGlyphCoverage(u_glyph, u_glyphSampler, GlyphUVL[code], float2(localX, localY));
                    break;
                }
                accum += a;
            }
        }
    }

    // Композит: текст поверх фона, замаскирован покрытием.
    const float text_alpha = coverage * text_color.a * input.v_alpha;
    float3 rgb = lerp(bg.rgb, text_color.rgb, text_alpha);
    float  a   = max(bg.a, text_alpha);

    clip(a - 0.004);   // depth_write ON → прозрачные пиксели не пишут ни глубину, ни цвет
    return float4(rgb, a);
}

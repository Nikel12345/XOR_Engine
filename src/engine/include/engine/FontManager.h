#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <unordered_map>
#include "TextureData.h"
#include "ResourceRegistry.h"

// SDL_ttf держим ТОЛЬКО в .cpp: заголовок форвардит opaque-тип шрифта.
struct TTF_Font;
class TextureManager;
class BufferManager;
struct TextureAtlas;
struct UploadTask;

// Один растеризованный глиф в глиф-атласе. Всё об атлас-ячейке — в handle (единый источник):
// атлас = handle->atlas, UVL = handle->texture_data (валиден ПОСЛЕ коммита заливки), пиксельный
// размер = handle->width/height. Дублировать их тут не нужно.
struct GlyphInfo {
	uint32_t       codepoint = 0;
	TextureHandle* handle    = nullptr;   // владелец — TextureManager; nullptr у пустого глифа (пробел)
	int            advance   = 0;         // сдвиг пера после глифа, px (для пропорциональной раскладки)
};

// GPU-раскладка одной записи UI_FONT_UVL_BUFFER (в шейдере — uint4, см. ui/glyph_text.hlsli).
// Своя, а не общая с UVL_Block батча: четвёртое слово здесь ЗНАЧИМО — advance, нормированный на
// line_height, — и имя обязано это говорить. Общего у них только 12 байт UVL, и те приходят из
// TextureData; сводить их в один тип значит снова завести слово с двумя хозяевами.
struct alignas(16) GlyphUVL {
	uint16_t uv_offset_x  = 0;
	uint16_t uv_offset_y  = 0;
	uint16_t uv_scale_x   = 0;
	uint16_t uv_scale_y   = 0;
	uint32_t layer        = 0;
	uint32_t advance_bits = 0;   // биты float: advance / line_height
};
static_assert(sizeof(GlyphUVL) == 16, "GlyphUVL using in shader as uint4");

// Код в потоке глифов (UITextComponent.glyphs), который не глиф, а перенос строки. ui_fs получает
// его дефайном UI_LINE_BREAK_CODE и обязан проверять до чтения GlyphUVL[code] — индекс за буфером.
inline constexpr uint32_t UI_LINE_BREAK_CODE = 0xFFFFFFFEu;

// Растеризованный шрифт: глиф-атлас + метрики + карта codepoint→glyph_index + GlyphUVL.
// Топ-левел (не вложен в FontManager) — чтобы EngineContext возвращал FontData* форвардом,
// как TextureHandle*/Material* (заголовок фасада не тянет FontManager.h).
struct FontData {
	TTF_Font*     ttf = nullptr;         // владелец — FontManager (TTF_CloseFont в его dtor)
	float         px  = 0.0f;
	bool          sdf = false;
	int           line_height = 0;
	TextureAtlas* atlas = nullptr;        // владелец — TextureManager

	std::vector<GlyphInfo>                  glyphs;        // индекс = glyph_index
	std::unordered_map<uint32_t, uint32_t>  cp_to_index;  // codepoint → glyph_index
	uint32_t                                missing_glyph = 0;
};

struct FontCell { std::string name; std::unique_ptr<FontData> object; };
using FontRegistry = ResourceRegistry<FontCell, FontId>;

// FontManager — растеризация шрифтов в глиф-атлас. РЕСУРСНЫЙ менеджер (не покадровый модуль:
// растеризация однократна, как загрузка текстуры/модели). НЕ владеет другими менеджерами —
// TextureManager/BufferManager приходят ПАРАМЕТРАМИ из EngineContext::CreateFont (см. CLAUDE.md).
// TTF_Init/Quit живут в его ctor/dtor.
class FontManager {
public:
	FontManager();
	~FontManager();

	// Растеризует шрифт в НОВЫЙ глиф-атлас. tm — чужой менеджер, приходит параметром (владение у
	// EngineContext, FM его не хранит). Набор кодпоинтов сейчас фикс: ASCII + кириллица (что есть в
	// шрифте — TTF_FontHasGlyph). Возвращает FontData* (владелец — FontManager) или nullptr.
	FontData* CreateFont(TextureManager* tm, const std::string& name, const char* path, float px, bool sdf = false);

	FontData* GetFont(const std::string& name) const { return fonts_.Get(fonts_.Find(name)); }
	FontData* GetFont(FontId id) const              { return fonts_.Get(id); }
	FontId    FontIdOf(const std::string& name) const { return fonts_.Find(name); }
	FontId    InternFont(const std::string& name)     { return fonts_.Intern(name); }

	// glyph_index по кодпоинту (0xFFFFFFFF — нет глифа в шрифте).
	uint32_t GlyphIndex(const FontData* font, uint32_t codepoint) const;

	// UTF-8 строка → коды глифов (glyph_index) для UITextComponent.glyphs. '\n' → UI_LINE_BREAK_CODE,
	// кодпоинт вне атласа → FontData::missing_glyph. Продвинутый shaping (кернинг/лигатуры)
	// — позже; сейчас codepoint→index.
	std::vector<uint32_t> ShapeString(const FontData* font, const std::string& utf8) const;

	// Размер GlyphUVL-буфера в байтах (для size-фазы UpdateInstruction при проводке).
	uint32_t GlyphUvlBytes(const FontData* font) const;
	// Залить GlyphUVL (code=glyph_index → handle->texture_data) в общий UI_FONT_UVL_BUFFER.
	// UVL читается ПРЯМО из хэндлов (единый источник) — ВАЛИДНО только ПОСЛЕ коммита заливки. Отдельной
	// CPU-копии нет. Заводится при проводке (UpdateInstruction на UI_FONT_UVL_BUFFER).
	void StoreGlyphUVL(FontData* font, BufferManager* bm, UploadTask* task);

private:
	FontRegistry fonts_;
	bool ttf_ready_ = false;
};

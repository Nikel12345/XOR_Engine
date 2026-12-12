#include "PCH.h"
#include "FontManager.h"
#include "Utils.h"
#include "TextureManager.h"
#include "BufferManager.h"
#include <SDL3_ttf/SDL_ttf.h>
#include <bit>

FontManager::FontManager()
{
	ttf_ready_ = TTF_Init();
	if (!ttf_ready_) Log::Warn("FontManager: TTF_Init failed: {}", SDL_GetError());
}

FontManager::~FontManager()
{
	for (int32_t i = 0; i < fonts_.Count(); ++i)
		if (const FontData* fd = fonts_.At(i).object.get(); fd && fd->ttf) TTF_CloseFont(fd->ttf);
	if (ttf_ready_) TTF_Quit();
}

void FontManager::SetFontAtlas(AtlasId atlas)
{
	for (int32_t i = 0; i < fonts_.Count(); ++i)
		if (fonts_.At(i).object) {
			Log::Warn("FontManager::SetFontAtlas: fonts are already rasterized into the current atlas - atlas NOT changed");
			return;
		}
	font_atlas = atlas;
}

FontData* FontManager::CreateFont(TextureManager* tm,
                                  const std::string& name, const char* path, float px, bool sdf)
{
	if (!ttf_ready_) { Log::Warn("FontManager::CreateFont: TTF not initialized"); return nullptr; }
	if (name.empty()) { Log::Warn("FontManager::CreateFont: empty name - font NOT created"); return nullptr; }
	if (FontData* existing = GetFont(name)) { Log::Warn("FontManager::CreateFont: '{}' already exists", name); return existing; }

	TextureAtlas* atlas = tm->GetTextureAtlas(font_atlas);
	if (!atlas) { Log::Warn("FontManager::CreateFont: font atlas is not set - '{}' NOT created", name); return nullptr; }
	if (atlas->tci.format != SDL_GPU_TEXTUREFORMAT_R8_UNORM) {
		Log::Warn("FontManager::CreateFont: atlas '{}' is not R8_UNORM - '{}' NOT created", tm->AtlasNameOf(atlas), name);
		return nullptr;
	}

	TTF_Font* ttf = TTF_OpenFont(path, px);
	if (!ttf) { Log::Warn("FontManager::CreateFont: TTF_OpenFont('{}') failed: {}", path, SDL_GetError()); return nullptr; }
	if (sdf) TTF_SetFontSDF(ttf, true);   // SDF — resolution-independence; шейдер интерпретирует альфу как SDF

	FontData fd;
	fd.ttf  = ttf;
	fd.px   = px;
	fd.sdf  = sdf;
	fd.line_height = TTF_GetFontHeight(ttf);
	fd.atlas = atlas;
	for (int32_t i = 0; i < fonts_.Count(); ++i)
		if (const FontData* created = fonts_.At(i).object.get()) fd.first_code += safe_u32(created->glyphs.size());

	// Растеризация диапазона кодпоинтов в глиф-атлас через штатный путь текстур: каждый глиф —
	// CreateTexture, UVL ему даст коммит заливки (в кадре).
	const SDL_Color WHITE{ 255, 255, 255, 255 };
	// Шрифт не назначает этой кодовой точке глиф, и SDL_ttf отдаёт за неё .notdef.
	constexpr uint32_t kNoGlyphCodepoint = 0xFFFF;
	auto rasterize_glyph = [&](uint32_t cp) {
		GlyphInfo g{};
		g.codepoint = cp;
		TTF_GetGlyphMetrics(ttf, cp, nullptr, nullptr, nullptr, nullptr, &g.advance);   // advance для пропорц. раскладки

		SDL_Surface* s = TTF_RenderGlyph_Blended(ttf, cp, WHITE);
		if (s && s->w > 0 && s->h > 0) {
			// Blended кладёт ПОКРЫТИЕ в АЛЬФУ (RGB=белый). Атлас R8 — вытаскиваем альфу в один
			// канал R. Пиксельный размер осядет в handle->width/height (свой в GlyphInfo не держим).
			if (SDL_Surface* bgra = SDL_ConvertSurface(s, SDL_PIXELFORMAT_BGRA32)) {
				const size_t width = static_cast<size_t>(bgra->w);
				const UploadRegion r8 = tm->ReserveUpload(safe_u32(width * bgra->h));
				std::byte* dst = tm->UploadBytes(r8);
				for (int y = 0; y < bgra->h; ++y) {
					const std::byte* row = static_cast<const std::byte*>(bgra->pixels) + static_cast<size_t>(y) * bgra->pitch;
					for (size_t x = 0; x < width; ++x)
						dst[static_cast<size_t>(y) * width + x] = row[x * 4 + 3];   // альфа BGRA (index 3) → R
				}
				SDL_DestroySurface(bgra);
				// имена глиф-текстур с "__" (движковая инфраструктура; в textures.json не пишутся)
				g.handle = tm->CreateTexture("glyph_" + name + "_" + std::to_string(cp),
				                             font_atlas, static_cast<uint32_t>(s->w), static_cast<uint32_t>(s->h),
				                             r8);
				if (g.handle) g.handle->tags = ResourceTag::CodeOwned | ResourceTag::Default | ResourceTag::System;
			}
			else Log::Warn("FontManager::CreateFont: SDL_ConvertSurface failed: {}", SDL_GetError());
		}
		if (s) SDL_DestroySurface(s);   // пробел/пустой глиф: без пикселей, остаётся advance

		fd.cp_to_index[cp] = fd.first_code + safe_u32(fd.glyphs.size());
		fd.glyphs.push_back(g);
	};
	auto rasterize_range = [&](uint32_t lo, uint32_t hi) {
		for (uint32_t cp = lo; cp <= hi; ++cp) {
			if (!TTF_FontHasGlyph(ttf, cp)) continue;   // глиф — дело ШРИФТА, не библиотеки
			rasterize_glyph(cp);
		}
	};
	rasterize_range(0x0020, 0x007E);   // ASCII печатные
	rasterize_range(0x0400, 0x04FF);   // кириллица
	rasterize_glyph(kNoGlyphCodepoint);
	fd.missing_glyph = fd.cp_to_index[kNoGlyphCodepoint];

	// GlyphUVL заливается в общий UI_FONT_UVL_BUFFER при проводке (StoreGlyphUVL читает UVL прямо
	// из хэндлов после коммита заливки — отдельной CPU-копии нет).

	const FontId id = fonts_.Intern(name);
	fonts_.Put(id, std::make_unique<FontData>(std::move(fd)));
	FontData* font = fonts_.Get(id);
	Log::Info("FontManager: font '{}' rasterized - {} glyphs into '{}'",
	        name, font->glyphs.size(), tm->AtlasNameOf(atlas));
	return font;
}

uint32_t FontManager::GlyphIndex(const FontData* font, uint32_t codepoint) const
{
	if (!font) return 0xFFFFFFFFu;
	auto it = font->cp_to_index.find(codepoint);
	return it == font->cp_to_index.end() ? 0xFFFFFFFFu : it->second;
}

// Минимальный UTF-8 → кодпоинты (без валидации сверх необходимого): ведущий байт задаёт длину,
// продолжения 10xxxxxx подклеиваются. Бракованные последовательности пропускаются.
std::vector<uint32_t> FontManager::ShapeString(const FontData* font, const std::string& utf8) const
{
	std::vector<uint32_t> codes;
	if (!font) return codes;
	codes.reserve(utf8.size());

	for (size_t i = 0; i < utf8.size(); ) {
		const uint8_t c = static_cast<uint8_t>(utf8[i]);
		uint32_t cp; int len;
		if      (c < 0x80) { cp = c;          len = 1; }
		else if ((c >> 5) == 0x6) { cp = c & 0x1F; len = 2; }
		else if ((c >> 4) == 0xE) { cp = c & 0x0F; len = 3; }
		else if ((c >> 3) == 0x1E){ cp = c & 0x07; len = 4; }
		else { ++i; continue; }   // битый ведущий байт

		if (i + len > utf8.size()) break;
		bool ok = true;
		for (int k = 1; k < len; ++k) {
			const uint8_t cc = static_cast<uint8_t>(utf8[i + k]);
			if ((cc >> 6) != 0x2) { ok = false; break; }   // не продолжение 10xxxxxx
			cp = (cp << 6) | (cc & 0x3F);
		}
		i += len;
		if (!ok) continue;
		if (cp == '\n') { codes.push_back(UI_LINE_BREAK_CODE); continue; }

		const uint32_t gi = GlyphIndex(font, cp);
		codes.push_back(gi != 0xFFFFFFFFu ? gi : font->missing_glyph);
	}
	return codes;
}

uint32_t FontManager::GlyphUvlBytes() const
{
	size_t glyph_count = 0;
	for (int32_t i = 0; i < fonts_.Count(); ++i)
		if (const FontData* font = fonts_.At(i).object.get()) glyph_count += font->glyphs.size();
	return safe_u32(glyph_count * sizeof(GlyphUVL));
}

void FontManager::StoreGlyphUVL(BufferManager* bm, UploadTask* task)
{
	// Запись глифа ложится по его коду, а заливка пишет подряд, поэтому шрифты идут по first_code, а не
	// по ячейкам: ячейку, заведённую InternFont заранее, шрифт займёт позже соседей.
	uint32_t written = 0;
	for (int32_t next = 0; next < fonts_.Count(); ++next) {
		const FontData* font = nullptr;
		for (int32_t i = 0; i < fonts_.Count() && !font; ++i)
			if (const FontData* candidate = fonts_.At(i).object.get(); candidate && candidate->first_code == written)
				font = candidate;
		if (!font) return;

		// UVL прямо из хэндлов (валидно после коммита заливки). advance НОРМИРУЕМ на line_height (биты
		// float) — FS суммирует их и получает пропорции ШРИФТА (ширина строки в единицах её высоты),
		// чтобы un-squish'ить текст под форму ректа без пикселей.
		// Пустой глиф (пробел): UVL нулевой, но advance есть → корректный пробел.
		const float inv_lh = font->line_height > 0 ? 1.0f / static_cast<float>(font->line_height) : 0.0f;
		for (const GlyphInfo& g : font->glyphs) {
			const TextureData td = g.handle ? g.handle->texture_data : TextureData{};
			GlyphUVL entry{ td.uv_offset_x, td.uv_offset_y, td.uv_scale_x, td.uv_scale_y, td.layer,
			                std::bit_cast<uint32_t>(static_cast<float>(g.advance) * inv_lh) };
			bm->UploadToTransferBuffer(task, sizeof(GlyphUVL), &entry);
		}
		written += safe_u32(font->glyphs.size());
	}
}

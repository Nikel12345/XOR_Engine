#include "PCH.h"
#include "UI_Text.h"
#include "FontManager.h"

std::vector<UITextShape::Glyph> ShapeUIText(const FontData* font, const FontManager* font_manager, const std::string& utf8)
{
    std::vector<UITextShape::Glyph> glyphs;
    for (uint32_t code : font_manager->ShapeString(font, utf8)) {
        const uint32_t index = code - font->first_code;
        const GlyphInfo* glyph = index < font->glyphs.size() ? &font->glyphs[index] : nullptr;
        glyphs.push_back({ code, glyph ? safe_sint32_f(glyph->advance) : 0.0f, glyph && glyph->codepoint == ' ' });
    }
    return glyphs;
}

// wrapped == nullptr — только замер.
UIWrappedSize WrapUIText(const UITextShape& shape, float max_width, std::vector<uint32_t>* wrapped,
                         std::vector<UIGlyphPlace>* places)
{
    const std::vector<UITextShape::Glyph>& glyphs = shape.glyphs;
    UIWrappedSize size;
    float line_width    = 0.0f;
    float pen           = 0.0f;
    bool  line_has_word = false;
    const auto place = [&](size_t index) {
        if (places) places->push_back({ safe_u32(wrapped->size()), size.lines - 1, pen });
        pen += glyphs[index].advance;
    };
    const auto write = [&](size_t index) {
        place(index);
        if (wrapped) wrapped->push_back(glyphs[index].code);
    };

    size_t i = 0;
    while (i < glyphs.size()) {
        if (glyphs[i].code == UI_LINE_BREAK_CODE) {
            size.width    = std::max(size.width, line_width);
            line_width    = 0.0f;
            line_has_word = false;
            write(i);
            pen = 0.0f;
            ++size.lines;
            ++i;
            continue;
        }

        const size_t spaces_begin = i;
        float spaces_width = 0.0f;
        for (; i < glyphs.size() && glyphs[i].space; ++i) spaces_width += glyphs[i].advance;
        const size_t word_begin = i;
        float word_width = 0.0f;
        for (; i < glyphs.size() && !glyphs[i].space && glyphs[i].code != UI_LINE_BREAK_CODE; ++i)
            word_width += glyphs[i].advance;
        if (word_begin == i) {
            for (size_t k = spaces_begin; k < word_begin; ++k) place(k);
            continue;
        }

        if (line_has_word && line_width + spaces_width + word_width > max_width) {
            for (size_t k = spaces_begin; k < word_begin; ++k) place(k);
            size.width = std::max(size.width, line_width);
            line_width = word_width;
            pen        = 0.0f;
            ++size.lines;
            if (wrapped) wrapped->push_back(UI_LINE_BREAK_CODE);
        } else {
            line_width += spaces_width + word_width;
            for (size_t k = spaces_begin; k < word_begin; ++k) write(k);
        }
        for (size_t k = word_begin; k < i; ++k) write(k);
        line_has_word = true;
    }
    size.width = std::max(size.width, line_width);
    if (places) places->push_back({ safe_u32(wrapped->size()), size.lines - 1, pen });
    return size;
}

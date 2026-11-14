#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct FontData;
class FontManager;

struct UITextShape {
    struct Glyph {
        uint32_t code;
        float    advance;
        bool     space;
        bool operator==(const Glyph&) const = default;
    };
    std::vector<Glyph> glyphs;
    float              line_height = 0.0f;
};

struct UIGlyphPlace {
    uint32_t wrapped_index = 0;
    int      line = 0;
    float    x = 0.0f;
};

struct UIWrappedSize {
    float width = 0.0f;
    int   lines = 1;
};

std::vector<UITextShape::Glyph> ShapeUIText(const FontData* font, const FontManager* font_manager, const std::string& utf8);
UIWrappedSize WrapUIText(const UITextShape& shape, float max_width, std::vector<uint32_t>* wrapped,
                         std::vector<UIGlyphPlace>* places);

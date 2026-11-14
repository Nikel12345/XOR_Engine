#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

struct YGNode;

enum class UIDisplay : uint8_t { Flex, None };
enum class UIDir     : uint8_t { Row, Column };
enum class UIJustify : uint8_t { Start, Center, End, SpaceBetween };
enum class UIAlign   : uint8_t { Start, Center, End, Stretch };
enum class UISize    : uint8_t { Auto, Points, Percent, Grow };
enum class UILimit   : uint8_t { None, Points, Percent };
enum class UIOverflow : uint8_t { Visible, Hidden, Scroll, Auto };
enum class UIAxis    : uint8_t { X, Y };

struct UIEdges {
    float top = 0.0f, right = 0.0f, bottom = 0.0f, left = 0.0f;
    bool operator==(const UIEdges&) const = default;
};

struct UIStyle {
    UIDisplay display     = UIDisplay::Flex;
    UIDir     direction   = UIDir::Column;
    UIJustify justify     = UIJustify::Start;
    UIAlign   align       = UIAlign::Stretch;
    UISize    width_mode  = UISize::Auto;
    float     width       = 0.0f;
    UISize    height_mode = UISize::Auto;
    float     height      = 0.0f;
    UILimit   min_width_mode  = UILimit::None;
    float     min_width       = 0.0f;
    UILimit   max_width_mode  = UILimit::None;
    float     max_width       = 0.0f;
    UILimit   min_height_mode = UILimit::None;
    float     min_height      = 0.0f;
    UILimit   max_height_mode = UILimit::None;
    float     max_height      = 0.0f;
    float     grow        = 0.0f;
    float     shrink      = 0.0f;
    UIEdges   padding;
    UIEdges   margin;
    float     gap         = 0.0f;
    UIOverflow overflow_x = UIOverflow::Visible;
    UIOverflow overflow_y = UIOverflow::Visible;
    UISize    caret_width_mode = UISize::Points;
    float     caret_width      = 2.0f;
    UISize    caret_gap_mode   = UISize::Points;
    float     caret_gap        = 0.0f;

    float FlexGrow() const
    {
        if (grow > 0.0f)                                  return grow;
        if (height_mode == UISize::Grow && height > 0.0f) return height;
        if (width_mode == UISize::Grow)                   return width > 0.0f ? width : 1.0f;
        return 0.0f;
    }

    bool Clips() const { return overflow_x != UIOverflow::Visible || overflow_y != UIOverflow::Visible; }
    bool ScrollsX() const { return overflow_x == UIOverflow::Scroll || overflow_x == UIOverflow::Auto; }
    bool ScrollsY() const { return overflow_y == UIOverflow::Scroll || overflow_y == UIOverflow::Auto; }
    bool Scrolls() const { return ScrollsX() || ScrollsY(); }
};

enum class UIProperty : uint8_t {
    Display, FlexDirection, JustifyContent, AlignItems, Width, Height,
    MinWidth, MaxWidth, MinHeight, MaxHeight, FlexGrow, FlexShrink, Gap,
    PaddingTop, PaddingRight, PaddingBottom, PaddingLeft,
    MarginTop, MarginRight, MarginBottom, MarginLeft,
    OverflowX, OverflowY,
    Material,
    Count
};

constexpr uint32_t UIPropertyBit(UIProperty property) { return 1u << std::to_underlying(property); }

struct UIThumbMaterials {
    std::string idle;
    std::string hovered;
    std::string grabbed;
};

struct UIDeclaredValues {
    UIStyle          style;
    std::string      material, quad, font_family, caret_material, caret_quad, thumb_quad;
    UIThumbMaterials thumb_materials;
};

enum class UIDeclarationResult : uint8_t { Applied, UnknownProperty, InvalidValue };

UIDeclarationResult ApplyUIDeclaration(std::string_view property, std::string_view value, UIDeclaredValues& values);
std::string_view    UIPropertyName(UIProperty property);
bool                UIPropertyCovers(std::string_view declared, UIProperty property);
std::string         FormatUIProperty(const UIStyle& style, UIProperty property);
std::string         FormatUIMaterial(const std::string& material);
void                ApplyUIStyle(YGNode* yoga_node, const UIStyle& style, bool parked);

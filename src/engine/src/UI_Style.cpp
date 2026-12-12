#include "PCH.h"
#include "UI_Style.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <iterator>
#include <yoga/Yoga.h>

static bool ParseFloat(std::string_view value, float& number)
{
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
    return !value.empty() && error == std::errc{} && end == value.data() + value.size() && std::isfinite(number);
}

static bool ParseLength(std::string_view value, float& px)
{
    if (value == "0") { px = 0.0f; return true; }
    return value.ends_with("px") && ParseFloat(value.substr(0, value.size() - 2), px);
}

static bool ParseSize(std::string_view value, UISize& mode, float& size)
{
    if (value == "auto") { mode = UISize::Auto; size = 0.0f; return true; }
    if (value.ends_with('%')) {
        if (!ParseFloat(value.substr(0, value.size() - 1), size) || size < 0.0f) return false;
        mode = UISize::Percent;
        return true;
    }
    if (!ParseLength(value, size) || size < 0.0f) return false;
    mode = UISize::Points;
    return true;
}

static bool ParseCaretLength(std::string_view value, UISize& mode, float& length)
{
    return ParseSize(value, mode, length) && mode != UISize::Auto;
}

static constexpr std::string_view kNoMinimum = "auto";
static constexpr std::string_view kNoMaximum = "none";

static bool ParseLimit(std::string_view value, std::string_view no_limit, UILimit& mode, float& limit)
{
    if (value == no_limit) { mode = UILimit::None; limit = 0.0f; return true; }
    UISize size_mode = UISize::Auto;
    if (!ParseSize(value, size_mode, limit) || size_mode == UISize::Auto) return false;
    mode = size_mode == UISize::Percent ? UILimit::Percent : UILimit::Points;
    return true;
}

static bool ParseEdge(std::string_view value, float& px, bool allow_negative)
{
    return ParseLength(value, px) && (allow_negative || px >= 0.0f);
}

static bool ParseEdges(std::string_view value, UIEdges& edges, bool allow_negative)
{
    float lengths[4] = {};
    size_t count = 0;
    while (true) {
        const size_t begin = value.find_first_not_of(" \t\r\n\f");
        if (begin == std::string_view::npos) break;
        value.remove_prefix(begin);
        const size_t end = std::min(value.find_first_of(" \t\r\n\f"), value.size());
        if (count == 4 || !ParseEdge(value.substr(0, end), lengths[count], allow_negative)) return false;
        ++count;
        value.remove_prefix(end);
    }
    switch (count) {
        case 1:  edges = { lengths[0], lengths[0], lengths[0], lengths[0] }; return true;
        case 2:  edges = { lengths[0], lengths[1], lengths[0], lengths[1] }; return true;
        case 3:  edges = { lengths[0], lengths[1], lengths[2], lengths[1] }; return true;
        case 4:  edges = { lengths[0], lengths[1], lengths[2], lengths[3] }; return true;
        default: return false;
    }
}

template <class Value>
struct UIKeyword {
    std::string_view name;
    Value            value;
};

// Первое имя значения — то, что пишет Save; следующие с тем же значением — синонимы для разбора.
static constexpr UIKeyword<UIDisplay> kDisplayNames[] = { { "flex", UIDisplay::Flex }, { "none", UIDisplay::None } };
static constexpr UIKeyword<UIDir>     kDirectionNames[] = { { "row", UIDir::Row }, { "column", UIDir::Column } };
static constexpr UIKeyword<UIJustify> kJustifyNames[] = {
    { "flex-start", UIJustify::Start }, { "center", UIJustify::Center }, { "flex-end", UIJustify::End },
    { "space-between", UIJustify::SpaceBetween }, { "start", UIJustify::Start }, { "end", UIJustify::End },
};
static constexpr UIKeyword<UIAlign> kAlignNames[] = {
    { "flex-start", UIAlign::Start }, { "center", UIAlign::Center }, { "flex-end", UIAlign::End },
    { "stretch", UIAlign::Stretch }, { "start", UIAlign::Start }, { "end", UIAlign::End },
};
static constexpr UIKeyword<UIOverflow> kOverflowNames[] = {
    { "visible", UIOverflow::Visible }, { "hidden", UIOverflow::Hidden }, { "scroll", UIOverflow::Scroll },
    { "auto", UIOverflow::Auto },
};

template <class Value, size_t Count>
static bool ParseKeyword(std::string_view text, const UIKeyword<Value> (&names)[Count], Value& value)
{
    for (const UIKeyword<Value>& keyword : names)
        if (keyword.name == text) { value = keyword.value; return true; }
    return false;
}

template <class Value, size_t Count>
static std::string_view KeywordOf(const UIKeyword<Value> (&names)[Count], Value value)
{
    for (const UIKeyword<Value>& keyword : names)
        if (keyword.value == value) return keyword.name;
    return {};
}

static bool ParseOverflow(std::string_view value, UIOverflow& overflow_x, UIOverflow& overflow_y)
{
    UIOverflow overflows[2] = {};
    size_t count = 0;
    while (true) {
        const size_t begin = value.find_first_not_of(" \t\r\n\f");
        if (begin == std::string_view::npos) break;
        value.remove_prefix(begin);
        const size_t end = std::min(value.find_first_of(" \t\r\n\f"), value.size());
        if (count == 2 || !ParseKeyword(value.substr(0, end), kOverflowNames, overflows[count])) return false;
        ++count;
        value.remove_prefix(end);
    }
    if (count == 0) return false;
    overflow_x = overflows[0];
    overflow_y = overflows[count - 1];
    return true;
}

static bool ParseName(std::string_view value, std::string& name)
{
    if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
        value = value.substr(1, value.size() - 2);
    name = value;
    return !name.empty();
}

UIDeclarationResult ApplyUIDeclaration(std::string_view property, std::string_view value, UIDeclaredValues& values)
{
    UIStyle& style = values.style;
    bool valid = true;
    if      (property == "display")         valid = ParseKeyword(value, kDisplayNames,   style.display);
    else if (property == "flex-direction")  valid = ParseKeyword(value, kDirectionNames, style.direction);
    else if (property == "justify-content") valid = ParseKeyword(value, kJustifyNames,   style.justify);
    else if (property == "align-items")     valid = ParseKeyword(value, kAlignNames,     style.align);
    else if (property == "width")           valid = ParseSize(value, style.width_mode, style.width);
    else if (property == "height")          valid = ParseSize(value, style.height_mode, style.height);
    else if (property == "min-width")       valid = ParseLimit(value, kNoMinimum, style.min_width_mode,  style.min_width);
    else if (property == "max-width")       valid = ParseLimit(value, kNoMaximum, style.max_width_mode,  style.max_width);
    else if (property == "min-height")      valid = ParseLimit(value, kNoMinimum, style.min_height_mode, style.min_height);
    else if (property == "max-height")      valid = ParseLimit(value, kNoMaximum, style.max_height_mode, style.max_height);
    else if (property == "flex-grow")       valid = ParseFloat(value, style.grow) && style.grow >= 0.0f;
    else if (property == "flex-shrink")     valid = ParseFloat(value, style.shrink) && style.shrink >= 0.0f;
    else if (property == "gap")             valid = ParseEdge(value, style.gap, false);
    else if (property == "padding")         valid = ParseEdges(value, style.padding, false);
    else if (property == "padding-top")     valid = ParseEdge(value, style.padding.top,    false);
    else if (property == "padding-right")   valid = ParseEdge(value, style.padding.right,  false);
    else if (property == "padding-bottom")  valid = ParseEdge(value, style.padding.bottom, false);
    else if (property == "padding-left")    valid = ParseEdge(value, style.padding.left,   false);
    else if (property == "margin")          valid = ParseEdges(value, style.margin, true);
    else if (property == "margin-top")      valid = ParseEdge(value, style.margin.top,    true);
    else if (property == "margin-right")    valid = ParseEdge(value, style.margin.right,  true);
    else if (property == "margin-bottom")   valid = ParseEdge(value, style.margin.bottom, true);
    else if (property == "margin-left")     valid = ParseEdge(value, style.margin.left,   true);
    else if (property == "overflow")        valid = ParseOverflow(value, style.overflow_x, style.overflow_y);
    else if (property == "overflow-x")      valid = ParseKeyword(value, kOverflowNames, style.overflow_x);
    else if (property == "overflow-y")      valid = ParseKeyword(value, kOverflowNames, style.overflow_y);
    else if (property == "material") {
        valid = ParseName(value, values.material);
        if (values.material == "none") values.material.clear();
    }
    else if (property == "quad")            valid = ParseName(value, values.quad);
    else if (property == "font-family")     valid = ParseName(value, values.font_family);
    else if (property == "caret-material")  valid = ParseName(value, values.caret_material);
    else if (property == "caret-quad")      valid = ParseName(value, values.caret_quad);
    else if (property == "caret-width")     valid = ParseCaretLength(value, style.caret_width_mode, style.caret_width);
    else if (property == "caret-gap")       valid = ParseCaretLength(value, style.caret_gap_mode, style.caret_gap);
    else if (property == "thumb-material")        valid = ParseName(value, values.thumb_materials.idle);
    else if (property == "thumb-hover-material")  valid = ParseName(value, values.thumb_materials.hovered);
    else if (property == "thumb-active-material") valid = ParseName(value, values.thumb_materials.grabbed);
    else if (property == "thumb-quad")            valid = ParseName(value, values.thumb_quad);
    else return UIDeclarationResult::UnknownProperty;
    return valid ? UIDeclarationResult::Applied : UIDeclarationResult::InvalidValue;
}

static constexpr UIKeyword<UIProperty> kPropertyNames[] = {
    { "display", UIProperty::Display }, { "flex-direction", UIProperty::FlexDirection },
    { "justify-content", UIProperty::JustifyContent }, { "align-items", UIProperty::AlignItems },
    { "width", UIProperty::Width }, { "height", UIProperty::Height },
    { "min-width", UIProperty::MinWidth }, { "max-width", UIProperty::MaxWidth },
    { "min-height", UIProperty::MinHeight }, { "max-height", UIProperty::MaxHeight },
    { "flex-grow", UIProperty::FlexGrow }, { "flex-shrink", UIProperty::FlexShrink }, { "gap", UIProperty::Gap },
    { "padding-top", UIProperty::PaddingTop }, { "padding-right", UIProperty::PaddingRight },
    { "padding-bottom", UIProperty::PaddingBottom }, { "padding-left", UIProperty::PaddingLeft },
    { "margin-top", UIProperty::MarginTop }, { "margin-right", UIProperty::MarginRight },
    { "margin-bottom", UIProperty::MarginBottom }, { "margin-left", UIProperty::MarginLeft },
    { "overflow-x", UIProperty::OverflowX }, { "overflow-y", UIProperty::OverflowY },
    { "material", UIProperty::Material },
};
static_assert(std::size(kPropertyNames) == std::to_underlying(UIProperty::Count));
static_assert([] {
    for (size_t i = 0; i < std::size(kPropertyNames); ++i)
        if (std::to_underlying(kPropertyNames[i].value) != i) return false;
    return true;
}(), "kPropertyNames: entry i must name UIProperty i");

std::string_view UIPropertyName(UIProperty property) { return kPropertyNames[std::to_underlying(property)].name; }

bool UIPropertyCovers(std::string_view declared, UIProperty property)
{
    const std::string_view name = UIPropertyName(property);
    return declared == name || (declared == "padding" && name.starts_with("padding-")) ||
           (declared == "margin" && name.starts_with("margin-")) || (declared == "overflow" && name.starts_with("overflow-"));
}

static std::string FormatNumber(float value)
{
    char buffer[32];
    // to_chars пишет -0 как "-0".
    const std::to_chars_result result = std::to_chars(buffer, buffer + sizeof(buffer), value == 0.0f ? 0.0f : value);
    return std::string(buffer, result.ptr);
}

static std::string FormatLength(float px) { return FormatNumber(px) + "px"; }

static std::string FormatSize(UISize mode, float size)
{
    switch (mode) {
        case UISize::Points:  return FormatLength(size);
        case UISize::Percent: return FormatNumber(size) + "%";
        default:              return "auto";   // режим Grow в файле — flex-grow
    }
}

static std::string FormatLimit(UILimit mode, float limit, std::string_view no_limit)
{
    switch (mode) {
        case UILimit::Points:  return FormatLength(limit);
        case UILimit::Percent: return FormatNumber(limit) + "%";
        default:               return std::string(no_limit);
    }
}

std::string FormatUIProperty(const UIStyle& style, UIProperty property)
{
    switch (property) {
        case UIProperty::Display:        return std::string(KeywordOf(kDisplayNames,   style.display));
        case UIProperty::FlexDirection:  return std::string(KeywordOf(kDirectionNames, style.direction));
        case UIProperty::JustifyContent: return std::string(KeywordOf(kJustifyNames,   style.justify));
        case UIProperty::AlignItems:     return std::string(KeywordOf(kAlignNames,     style.align));
        case UIProperty::Width:          return FormatSize(style.width_mode,  style.width);
        case UIProperty::Height:         return FormatSize(style.height_mode, style.height);
        case UIProperty::MinWidth:       return FormatLimit(style.min_width_mode,  style.min_width,  kNoMinimum);
        case UIProperty::MaxWidth:       return FormatLimit(style.max_width_mode,  style.max_width,  kNoMaximum);
        case UIProperty::MinHeight:      return FormatLimit(style.min_height_mode, style.min_height, kNoMinimum);
        case UIProperty::MaxHeight:      return FormatLimit(style.max_height_mode, style.max_height, kNoMaximum);
        case UIProperty::FlexGrow:       return FormatNumber(style.FlexGrow());
        case UIProperty::FlexShrink:     return FormatNumber(style.shrink);
        case UIProperty::Gap:            return FormatLength(style.gap);
        case UIProperty::PaddingTop:     return FormatLength(style.padding.top);
        case UIProperty::PaddingRight:   return FormatLength(style.padding.right);
        case UIProperty::PaddingBottom:  return FormatLength(style.padding.bottom);
        case UIProperty::PaddingLeft:    return FormatLength(style.padding.left);
        case UIProperty::MarginTop:      return FormatLength(style.margin.top);
        case UIProperty::MarginRight:    return FormatLength(style.margin.right);
        case UIProperty::MarginBottom:   return FormatLength(style.margin.bottom);
        case UIProperty::MarginLeft:     return FormatLength(style.margin.left);
        case UIProperty::OverflowX:      return std::string(KeywordOf(kOverflowNames, style.overflow_x));
        case UIProperty::OverflowY:      return std::string(KeywordOf(kOverflowNames, style.overflow_y));
        default:                         return {};
    }
}

std::string FormatUIMaterial(const std::string& material) { return material.empty() ? "none" : material; }

static void ApplyEdges(YGNodeRef yoga_node, void (*set_edge)(YGNodeRef, YGEdge, float), const UIEdges& edges)
{
    set_edge(yoga_node, YGEdgeTop,    edges.top);
    set_edge(yoga_node, YGEdgeRight,  edges.right);
    set_edge(yoga_node, YGEdgeBottom, edges.bottom);
    set_edge(yoga_node, YGEdgeLeft,   edges.left);
}

static void ApplyLimit(YGNodeRef yoga_node, void (*set_points)(YGNodeRef, float), void (*set_percent)(YGNodeRef, float),
                       UILimit mode, float limit)
{
    switch (mode) {
        case UILimit::Points:  set_points(yoga_node, limit);       break;
        case UILimit::Percent: set_percent(yoga_node, limit);      break;
        default:               set_points(yoga_node, YGUndefined); break;
    }
}

void ApplyUIStyle(YGNode* yoga_node, const UIStyle& style, bool parked)
{
    YGNodeStyleSetDisplay(yoga_node, style.display == UIDisplay::None || parked ? YGDisplayNone : YGDisplayFlex);
    YGNodeStyleSetFlexDirection(yoga_node, style.direction == UIDir::Row ? YGFlexDirectionRow : YGFlexDirectionColumn);

    switch (style.justify) {
        case UIJustify::Start:        YGNodeStyleSetJustifyContent(yoga_node, YGJustifyFlexStart);    break;
        case UIJustify::Center:       YGNodeStyleSetJustifyContent(yoga_node, YGJustifyCenter);       break;
        case UIJustify::End:          YGNodeStyleSetJustifyContent(yoga_node, YGJustifyFlexEnd);      break;
        case UIJustify::SpaceBetween: YGNodeStyleSetJustifyContent(yoga_node, YGJustifySpaceBetween); break;
    }
    switch (style.align) {
        case UIAlign::Start:   YGNodeStyleSetAlignItems(yoga_node, YGAlignFlexStart); break;
        case UIAlign::Center:  YGNodeStyleSetAlignItems(yoga_node, YGAlignCenter);    break;
        case UIAlign::End:     YGNodeStyleSetAlignItems(yoga_node, YGAlignFlexEnd);   break;
        case UIAlign::Stretch: YGNodeStyleSetAlignItems(yoga_node, YGAlignStretch);   break;
    }

    // Каждое поле пишется явно, и умолчание тоже: стиль применяется повторно к живому узлу
    // (SetNodeStyle), и поле, сброшенное в Auto или 0, обязано сброситься и в Yoga.
    switch (style.width_mode) {
        case UISize::Points:  YGNodeStyleSetWidth(yoga_node, style.width);        break;
        case UISize::Percent: YGNodeStyleSetWidthPercent(yoga_node, style.width); break;
        default:              YGNodeStyleSetWidthAuto(yoga_node);                 break;
    }
    switch (style.height_mode) {
        case UISize::Points:  YGNodeStyleSetHeight(yoga_node, style.height);        break;
        case UISize::Percent: YGNodeStyleSetHeightPercent(yoga_node, style.height); break;
        default:              YGNodeStyleSetHeightAuto(yoga_node);                  break;
    }
    ApplyLimit(yoga_node, YGNodeStyleSetMinWidth,  YGNodeStyleSetMinWidthPercent,  style.min_width_mode,  style.min_width);
    ApplyLimit(yoga_node, YGNodeStyleSetMaxWidth,  YGNodeStyleSetMaxWidthPercent,  style.max_width_mode,  style.max_width);
    ApplyLimit(yoga_node, YGNodeStyleSetMinHeight, YGNodeStyleSetMinHeightPercent, style.min_height_mode, style.min_height);
    ApplyLimit(yoga_node, YGNodeStyleSetMaxHeight, YGNodeStyleSetMaxHeightPercent, style.max_height_mode, style.max_height);

    YGNodeStyleSetFlexGrow(yoga_node, style.FlexGrow());
    YGNodeStyleSetFlexShrink(yoga_node, style.shrink);
    ApplyEdges(yoga_node, YGNodeStyleSetPadding, style.padding);
    ApplyEdges(yoga_node, YGNodeStyleSetMargin,  style.margin);
    YGNodeStyleSetGap(yoga_node, YGGutterAll, style.gap);

    // YGOverflowHidden Yoga раскладывает как visible: текст в полосе сжался бы под её ширину и
    // перенёсся. Детей по содержимому вдоль главной оси меряет только YGOverflowScroll.
    const UIOverflow main_axis_overflow = style.direction == UIDir::Row ? style.overflow_x : style.overflow_y;
    YGNodeStyleSetOverflow(yoga_node, main_axis_overflow == UIOverflow::Visible ? YGOverflowVisible : YGOverflowScroll);
}

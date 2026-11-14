#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <glm/glm.hpp>
#include "Aliases.h"
#include "ComponentStorage.h"
#include "ResourceId.h"
#include "UI_Index.h"
#include "UI_Style.h"
#include "UI_Text.h"

struct YGNode;

using UISlot = std::variant<UINodeIndex, UILoopIndex>;

struct UIContentBox {
    float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;

    bool Contains(float x, float y) const { return x >= left && x <= right && y >= top && y <= bottom; }
};

struct UIScrollView {
    UINodeIndex node;
    float       scroll_x = 0.0f, scroll_y = 0.0f;
    float       range_x = 0.0f, range_y = 0.0f;
};

struct UIThumbPlace {
    UIAxis axis = UIAxis::Y;
    float  track_begin = 0.0f, track_length = 0.0f;
    float  thumb_begin = 0.0f, thumb_length = 0.0f;
    float  page = 0.0f, range = 0.0f;
};

struct UIBoxData {};

struct UITextData {
    std::unique_ptr<UITextShape> shape;
    FontId                       font;
    std::vector<uint32_t>        wrapped_glyphs;
    std::vector<UIGlyphPlace>    glyph_places;
};

struct UIInputData {
    UITextData  text;
    std::string caret_material;
    std::string caret_quad;
    Entity      caret_entity = 0;
};

enum class UIThumbState : uint8_t { Idle, Hovered, Grabbed };

struct UIScrollbarData {
    UIAxis           axis = UIAxis::Y;
    UINodeIndex      target;
    UIThumbMaterials thumb_materials;
    std::string      thumb_quad;
    UIThumbState     thumb_state = UIThumbState::Idle;
    Entity           thumb_entity = 0;

    bool HasThumb() const { return !thumb_materials.idle.empty() && !thumb_quad.empty(); }
    const std::string& ThumbMaterial() const;
};

using UINodeKind = std::variant<UIBoxData, UITextData, UIInputData, UIScrollbarData>;

struct UINode {
    YGNode*                  yoga_node = nullptr;
    UIStyle                  style;
    UINodeKind               kind;
    bool                     draws = false;
    std::string              material;
    std::string              quad;
    std::string              id;
    std::vector<std::string> classes;
    UIElementIndex           element;
    UIVarKey                 instance;
    uint32_t                 bound_properties = 0;
    UINodeIndex              parent;
    std::vector<UINodeIndex> children;
    std::vector<UISlot>      slots;
    float                    offset_x = 0.0f, offset_y = 0.0f, offset_z = 0.0f;
    glm::mat4                local{ 1.0f };
    float                    ndc_center_x = 0.0f, ndc_center_y = 0.0f, ndc_z = 0.5f;
    float                    layout_left = 0.0f, layout_top = 0.0f;
    float                    layout_width = 0.0f, layout_height = 0.0f;
    bool                     emitted = false;
    bool                     shown = false;
    bool                     parked = false;
    Entity                   entity = 0;
    bool                     has_entity = false;

    const UITextData* TextData() const
    {
        if (const UITextData* text = std::get_if<UITextData>(&kind))    return text;
        if (const UIInputData* input = std::get_if<UIInputData>(&kind)) return &input->text;
        return nullptr;
    }
    UITextData* TextData() { return const_cast<UITextData*>(std::as_const(*this).TextData()); }

    bool HasRenderable() const { return draws && !quad.empty(); }
    bool ClipsChildren() const { return std::holds_alternative<UIBoxData>(kind) && style.Clips(); }
    bool Scrolls() const { return std::holds_alternative<UIBoxData>(kind) && style.Scrolls(); }
    UIContentBox ContentBox() const;
};

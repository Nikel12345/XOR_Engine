#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include "Aliases.h"
#include "ResourceId.h"
#include "UI_Index.h"
#include "UI_Markup.h"
#include "UI_Style.h"

class FontManager;

struct UILoopIndexReference {
    uint32_t depth = 0;
};

using UIKeyIndex = std::variant<uint32_t, UILoopIndexReference>;

struct UIVarReference {
    UIVarId                 var;
    std::vector<UIKeyIndex> key;
};

using UITemplatePart = std::variant<std::string, UIVarReference, UILoopIndexReference>;

struct UIDeclaration {
    std::string                 property;
    std::vector<UITemplatePart> value;
    uint32_t                    line = 0;
    UIMarkupSpan                span;
    bool                        from_style_attribute = false;
};

struct UIEdit {
    UIProperty  property = UIProperty::Display;
    std::string value;
};

struct UIElementStyle {
    std::string                 id;
    std::vector<std::string>    classes;
    std::vector<UIDeclaration>  declarations;
    uint32_t                    bound_properties = 0;
    std::vector<UIEdit>         edits;
    std::optional<UIMarkupSpan> style_value;
    uint32_t                    attributes_end = 0;

    bool HasBoundDeclarations() const;
};

struct UIRootElement  { UIElementStyle style; std::vector<UIElementIndex> children; };
struct UIBoxElement   { UIElementStyle style; std::vector<UIElementIndex> children; };
struct UITextElement  { UIElementStyle style; std::vector<UITemplatePart> text; };
struct UIInputElement { UIElementStyle style; std::vector<UITemplatePart> text; };
struct UILoopElement  { std::vector<UITemplatePart> count; std::vector<UIElementIndex> children; };

struct UIScrollbarElement {
    UIElementStyle style;
    std::string    target;
    uint32_t       target_loop_depth = 0;
    UIAxis         axis = UIAxis::Y;
};

using UIElementKind = std::variant<UIRootElement, UIBoxElement, UITextElement, UIInputElement, UILoopElement, UIScrollbarElement>;

struct UIElement {
    uint32_t      line = 0;
    UIElementKind kind;

    const UIElementStyle* Style() const
    {
        if (const UIRootElement* root = std::get_if<UIRootElement>(&kind))    return &root->style;
        if (const UIBoxElement* box = std::get_if<UIBoxElement>(&kind))       return &box->style;
        if (const UITextElement* text = std::get_if<UITextElement>(&kind))    return &text->style;
        if (const UIInputElement* input = std::get_if<UIInputElement>(&kind)) return &input->style;
        if (const UIScrollbarElement* scrollbar = std::get_if<UIScrollbarElement>(&kind)) return &scrollbar->style;
        return nullptr;
    }
    UIElementStyle* Style() { return const_cast<UIElementStyle*>(std::as_const(*this).Style()); }

    const std::vector<UITemplatePart>* Text() const
    {
        if (const UITextElement* text = std::get_if<UITextElement>(&kind))    return &text->text;
        if (const UIInputElement* input = std::get_if<UIInputElement>(&kind)) return &input->text;
        return nullptr;
    }

    const std::vector<UIElementIndex>* Children() const
    {
        if (const UIRootElement* root = std::get_if<UIRootElement>(&kind)) return &root->children;
        if (const UIBoxElement* box = std::get_if<UIBoxElement>(&kind))    return &box->children;
        if (const UILoopElement* loop = std::get_if<UILoopElement>(&kind)) return &loop->children;
        return nullptr;
    }
    std::vector<UIElementIndex>* Children() { return const_cast<std::vector<UIElementIndex>*>(std::as_const(*this).Children()); }
};

struct UIDocumentVar {
    std::string name;
    std::string default_value;
    std::string value;
    UIVarId     id;
};

using UIValueOf = std::function<std::string(const UITemplatePart&)>;

std::vector<UIDocumentVar> ReadUIVars(const UIMarkupDocument& document, const std::string& path, std::vector<std::string>& errors);
std::vector<UIElement>     LoadUIElements(const UIMarkupDocument& document, const std::string& path,
                                          const std::vector<UIDocumentVar>& vars, const FontManager* font_manager,
                                          std::vector<std::string>& errors);
std::string                PatchUISource(const std::string& source, const std::vector<UIElement>& elements);

bool             HasUIVars(const std::vector<UITemplatePart>& parts);
std::string      RenderUITemplate(const std::vector<UITemplatePart>& parts, const UIValueOf& value_of);
UIDeclaredValues RenderUIDeclarations(const std::vector<UIDeclaration>& declarations, const UIValueOf& value_of,
                                      const std::string& path);
UIDeclaredValues RenderUIStyle(const UIElementStyle& style, const UIValueOf& value_of, const std::string& path);
bool             ReadUILoopCount(const UIElement& element, const UIValueOf& value_of, const std::string& path, uint32_t& count);
UIVarKey         ResolveUIKey(const std::vector<UIKeyIndex>& key, const UIVarKey& instance);

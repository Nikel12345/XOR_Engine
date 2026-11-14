#include "PCH.h"
#include "UI_Document.h"
#include "FontManager.h"
#include <algorithm>
#include <charconv>

static std::string_view TrimSpaces(std::string_view value)
{
    const size_t begin = value.find_first_not_of(" \t\r\n\f");
    if (begin == std::string_view::npos) return {};
    return value.substr(begin, value.find_last_not_of(" \t\r\n\f") + 1 - begin);
}

static std::vector<std::string> SplitClasses(std::string_view value)
{
    std::vector<std::string> classes;
    while (true) {
        const size_t begin = value.find_first_not_of(" \t\r\n\f");
        if (begin == std::string_view::npos) return classes;
        value.remove_prefix(begin);
        const size_t end = std::min(value.find_first_of(" \t\r\n\f"), value.size());
        classes.emplace_back(value.substr(0, end));
        value.remove_prefix(end);
    }
}

static bool IsVarNameChar(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static bool IsVarName(std::string_view name)
{
    return !name.empty() && !(name[0] >= '0' && name[0] <= '9') && std::ranges::all_of(name, IsVarNameChar);
}

static bool ParseUnsigned(std::string_view text, uint32_t& number)
{
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    return !text.empty() && error == std::errc{} && end == text.data() + text.size();
}

static size_t NameLength(std::string_view text)
{
    size_t length = 0;
    while (length < text.size() && IsVarNameChar(text[length])) ++length;
    return length;
}

static bool IsVarReference(const UITemplatePart& part) { return std::holds_alternative<UIVarReference>(part); }

bool HasUIVars(const std::vector<UITemplatePart>& parts)
{
    return std::ranges::any_of(parts, IsVarReference);
}

static bool HasSubstitutions(const std::vector<UITemplatePart>& parts)
{
    return std::ranges::any_of(parts, [](const UITemplatePart& part) { return !std::holds_alternative<std::string>(part); });
}

bool UIElementStyle::HasBoundDeclarations() const
{
    return std::ranges::any_of(declarations, [](const UIDeclaration& declaration) { return HasUIVars(declaration.value); });
}

static const UIDeclaration* WinningDeclaration(const std::vector<UIDeclaration>& declarations, UIProperty property)
{
    for (size_t i = declarations.size(); i-- > 0;)
        if (UIPropertyCovers(declarations[i].property, property)) return &declarations[i];
    return nullptr;
}

static uint32_t BoundPropertiesOf(const std::vector<UIDeclaration>& declarations)
{
    uint32_t bound = 0;
    for (uint8_t index = 0; index < std::to_underlying(UIProperty::Count); ++index) {
        const UIProperty property{ index };
        const UIDeclaration* winner = WinningDeclaration(declarations, property);
        if (winner && HasSubstitutions(winner->value)) bound |= UIPropertyBit(property);
    }
    return bound;
}

std::string RenderUITemplate(const std::vector<UITemplatePart>& parts, const UIValueOf& value_of)
{
    std::string out;
    for (const UITemplatePart& part : parts) out += value_of(part);
    return out;
}

UIDeclaredValues RenderUIDeclarations(const std::vector<UIDeclaration>& declarations, const UIValueOf& value_of,
                                      const std::string& path)
{
    UIDeclaredValues values;
    for (const UIDeclaration& declaration : declarations) {
        const std::string value = RenderUITemplate(declaration.value, value_of);
        // Разбор пишет в поле до проверки диапазона: неверное значение применяется к копии.
        UIDeclaredValues candidate = values;
        if (ApplyUIDeclaration(declaration.property, value, candidate) == UIDeclarationResult::Applied)
            values = std::move(candidate);
        else
            SDL_Log("UI_Manager: %s:%u: invalid value '%s' for '%s'", path.c_str(), declaration.line, value.c_str(),
                    declaration.property.c_str());
    }
    return values;
}

UIDeclaredValues RenderUIStyle(const UIElementStyle& style, const UIValueOf& value_of, const std::string& path)
{
    UIDeclaredValues values = RenderUIDeclarations(style.declarations, value_of, path);
    for (const UIEdit& edit : style.edits) ApplyUIDeclaration(UIPropertyName(edit.property), edit.value, values);
    return values;
}

UIVarKey ResolveUIKey(const std::vector<UIKeyIndex>& key, const UIVarKey& instance)
{
    UIVarKey resolved;
    resolved.reserve(key.size());
    for (const UIKeyIndex& index : key) {
        if (const uint32_t* number = std::get_if<uint32_t>(&index))
            resolved.push_back(*number);
        else if (const UILoopIndexReference* loop_index = std::get_if<UILoopIndexReference>(&index))
            resolved.push_back(instance[loop_index->depth]);
        else
            assert(false && "ResolveKey: key index of unknown kind");
    }
    return resolved;
}

bool ReadUILoopCount(const UIElement& element, const UIValueOf& value_of, const std::string& path, uint32_t& count)
{
    const UILoopElement* loop = std::get_if<UILoopElement>(&element.kind);
    if (!loop) return false;
    const std::string value = RenderUITemplate(loop->count, value_of);
    if (ParseUnsigned(value, count)) return true;
    SDL_Log("UI_Manager: %s:%u: invalid loop count '%s'", path.c_str(), element.line, value.c_str());
    return false;
}

static void AddError(std::vector<std::string>& errors, const std::string& path, uint32_t line, const std::string& message)
{
    errors.push_back(path + ":" + std::to_string(line) + ": " + message);
}

struct UILoadState {
    const std::string&                path;
    const UIMarkupDocument&           document;
    const FontManager*                font_manager;
    const std::vector<UIDocumentVar>& vars;
    std::vector<std::string>&         errors;
    std::vector<UIElement>            elements;
    std::vector<std::string>          loop_indices;

    void Error(uint32_t line, const std::string& message) { AddError(errors, path, line, message); }

    const UIDocumentVar* FindVar(std::string_view name) const
    {
        for (const UIDocumentVar& var : vars) if (var.name == name) return &var;
        return nullptr;
    }

    std::optional<UILoopIndexReference> FindLoopIndex(std::string_view name) const
    {
        for (size_t depth = loop_indices.size(); depth-- > 0;)
            if (loop_indices[depth] == name) return UILoopIndexReference{ safe_u32(depth) };
        return std::nullopt;
    }

    std::string ValueOf(const UITemplatePart& part) const
    {
        if (const std::string* literal = std::get_if<std::string>(&part)) return *literal;
        if (const UIVarReference* reference = std::get_if<UIVarReference>(&part)) {
            for (const UIDocumentVar& var : vars)
                if (var.id == reference->var) return reference->key.empty() ? var.value : var.default_value;
            return {};
        }
        if (std::holds_alternative<UILoopIndexReference>(part)) return "0";
        assert(false && "UILoadState::ValueOf: template part of unknown kind");
        return {};
    }
};

static bool ParseReference(UILoadState& state, std::string_view text, uint32_t line, UITemplatePart& part)
{
    text = TrimSpaces(text);
    const std::string source(text);
    const auto fail = [&state, line](const std::string& message) { state.Error(line, message); return false; };

    const std::string_view name = text.substr(0, NameLength(text));
    if (!IsVarName(name)) return fail("'" + source + "' must start with a variable or a loop index");
    text.remove_prefix(name.size());
    const std::optional<UILoopIndexReference> loop_index = state.FindLoopIndex(name);
    const UIDocumentVar* var = loop_index ? nullptr : state.FindVar(name);
    if (!loop_index && !var) return fail("variable '" + std::string(name) + "' is not declared with <var>");

    std::vector<UIKeyIndex> key;
    for (text = TrimSpaces(text); !text.empty(); text = TrimSpaces(text)) {
        const size_t close = text.find(']');
        if (text.front() != '[' || close == std::string_view::npos) return fail("malformed index in '" + source + "'");
        const std::string_view index = TrimSpaces(text.substr(1, close - 1));
        text.remove_prefix(close + 1);
        uint32_t number = 0;
        if (const std::optional<UILoopIndexReference> key_loop_index = state.FindLoopIndex(index))
            key.push_back(*key_loop_index);
        else if (ParseUnsigned(index, number))
            key.push_back(number);
        else
            return fail("index '" + std::string(index) + "' in '" + source + "' must be a loop index or a number");
    }

    if (loop_index) {
        if (!key.empty()) return fail("loop index '" + std::string(name) + "' takes no [ ]");
        part = *loop_index;
    }
    else
        part = UIVarReference{ var->id, std::move(key) };
    return true;
}

static bool ParseTemplate(UILoadState& state, std::string_view source, uint32_t line, std::vector<UITemplatePart>& parts)
{
    parts.clear();
    while (true) {
        const size_t open = source.find("{{");
        const std::string_view literal = source.substr(0, open);
        if (!literal.empty()) parts.push_back(std::string(literal));
        if (open == std::string_view::npos) return true;
        const size_t close = source.find("}}", open + 2);
        if (close == std::string_view::npos) { state.Error(line, "'{{' is not closed with '}}'"); return false; }
        UITemplatePart reference;
        if (!ParseReference(state, source.substr(open + 2, close - open - 2), line, reference)) return false;
        parts.push_back(std::move(reference));
        source.remove_prefix(close + 2);
    }
}

static bool ParseLoopHeader(UILoadState& state, const UIMarkupNode& markup, std::string& index_name,
                            std::vector<UITemplatePart>& count)
{
    std::string_view rest = markup.header;
    const auto take_word = [&rest] {
        rest = TrimSpaces(rest);
        const std::string_view word = rest.substr(0, NameLength(rest));
        rest.remove_prefix(word.size());
        return word;
    };
    const std::string_view name    = take_word();
    const std::string_view keyword = take_word();
    const std::string_view range   = take_word();
    rest = TrimSpaces(rest);
    if (!IsVarName(name) || keyword != "in" || range != "range" || !rest.starts_with('(') || !rest.ends_with(')')) {
        state.Error(markup.line, "<for> takes 'NAME in range(COUNT)', not '" + markup.header + "'");
        return false;
    }

    index_name = name;
    if (index_name != "_" && state.FindVar(index_name)) {
        state.Error(markup.line, "loop index '" + index_name + "' hides variable '" + index_name + "'");
        return false;
    }
    if (state.FindLoopIndex(index_name)) {
        state.Error(markup.line, "loop index '" + index_name + "' hides the index of an outer loop");
        return false;
    }

    const std::string_view operand = TrimSpaces(rest.substr(1, rest.size() - 2));
    count.clear();
    uint32_t number = 0;
    if (ParseUnsigned(operand, number)) { count.push_back(std::string(operand)); return true; }
    UITemplatePart reference;
    if (!ParseReference(state, operand, markup.line, reference)) return false;
    count.push_back(std::move(reference));
    return true;
}

static void LoadDeclarations(UILoadState& state, const UIMarkupNode& markup, UIElementStyle& style, UIDeclaredValues& values,
                             bool& material_bound)
{
    const auto value_of = [&state](const UITemplatePart& part) { return state.ValueOf(part); };
    const std::vector<const UIMarkupDeclaration*> resolved = ResolveUIStyle(state.document, markup);
    // ResolveUIStyle кладёт объявления атрибута style последними.
    const size_t first_from_style_attribute = resolved.size() - markup.style.size();
    for (size_t index = 0; index < resolved.size(); ++index) {
        const UIMarkupDeclaration* declaration = resolved[index];
        UIDeclaration& entry = style.declarations.emplace_back(UIDeclaration{
            declaration->property, {}, declaration->line, declaration->span, index >= first_from_style_attribute });
        if (!ParseTemplate(state, declaration->value, declaration->line, entry.value)) continue;
        const bool substituted = HasSubstitutions(entry.value);
        if (substituted && (entry.property == "quad" || entry.property == "font-family" ||
                            entry.property == "caret-material" || entry.property == "caret-quad" ||
                            entry.property == "thumb-material" || entry.property == "thumb-hover-material" ||
                            entry.property == "thumb-active-material" || entry.property == "thumb-quad")) {
            state.Error(declaration->line, "'" + entry.property + "' takes no {{ }}: it is read once at load");
            continue;
        }
        material_bound = material_bound || (substituted && entry.property == "material");

        const std::string value = RenderUITemplate(entry.value, value_of);
        switch (ApplyUIDeclaration(entry.property, value, values)) {
            case UIDeclarationResult::Applied:
                break;
            case UIDeclarationResult::UnknownProperty:
                state.Error(declaration->line, "unknown property '" + entry.property + "'");
                break;
            case UIDeclarationResult::InvalidValue:
                state.Error(declaration->line, "invalid value '" + value + "' for '" + entry.property + "'" +
                                               (substituted ? " from '" + declaration->value + "'" : ""));
                break;
        }
    }
}

static void LoadLoop(UILoadState& state, const UIMarkupNode& markup, UIElementIndex parent);

static void AddChildElement(UILoadState& state, UIElementIndex parent, UIElementIndex child)
{
    std::vector<UIElementIndex>* children = state.elements[parent.value].Children();
    assert(children && "AddChildElement: the parent element holds no elements");
    children->push_back(child);
}

static void LoadElement(UILoadState& state, const UIMarkupNode& markup, UIElementIndex parent)
{
    if (!parent) {
        if (markup.tag != "ui") { state.Error(markup.line, "root element must be <ui>, not <" + markup.tag + ">"); return; }
    }
    else if (markup.tag == "for") { LoadLoop(state, markup, parent); return; }
    else if (markup.tag == "var") {
        if (!std::holds_alternative<UIRootElement>(state.elements[parent.value].kind))
            state.Error(markup.line, "<var> belongs directly in <ui>");
        return;
    }
    else if (markup.tag == "br") { state.Error(markup.line, "<br/> belongs in <text> or <input>"); return; }
    else if (markup.tag != "box" && markup.tag != "text" && markup.tag != "input" && markup.tag != "scrollbar") {
        state.Error(markup.line, "unknown tag <" + markup.tag + ">");
        return;
    }
    const bool text_leaf = markup.tag == "text" || markup.tag == "input";
    const bool scrollbar = markup.tag == "scrollbar";

    for (const UIMarkupAttribute& attribute : markup.attributes) {
        const bool scrollbar_attribute = scrollbar && (attribute.name == "for" || attribute.name == "axis");
        if (attribute.name != "id" && attribute.name != "class" && !scrollbar_attribute)
            state.Error(attribute.line, "attribute '" + attribute.name + "' is not supported on <" + markup.tag + ">");
        else if (attribute.value.find("{{") != std::string::npos)
            state.Error(attribute.line, "attribute '" + attribute.name + "' takes no {{ }}");
    }
    UIElementStyle style;
    if (const UIMarkupAttribute* id = markup.Attribute("id")) style.id = id->value;
    if (const UIMarkupAttribute* classes = markup.Attribute("class")) style.classes = SplitClasses(classes->value);
    style.style_value    = markup.style_value;
    style.attributes_end = markup.attributes_end;

    UIDeclaredValues values;
    bool material_bound = false;
    LoadDeclarations(state, markup, style, values, material_bound);
    style.bound_properties = BoundPropertiesOf(style.declarations);

    std::vector<UITemplatePart> text;
    if (text_leaf) {
        for (const UIMarkupNode& child : markup.children)
            if (!child.IsText() && child.tag != "br")
                state.Error(child.line, "<" + markup.tag + "> holds only text and <br/>, not <" + child.tag + ">");
        ParseTemplate(state, UIMarkupText(markup), markup.line, text);
        if (markup.tag == "input") {
            if (std::ranges::count_if(text, IsVarReference) != 1)
                state.Error(markup.line, "<input> needs exactly one {{variable}}");
            if (values.caret_material.empty()) state.Error(markup.line, "<input> needs caret-material");
            if (values.caret_quad.empty())     state.Error(markup.line, "<input> needs caret-quad");
        }
        if (values.font_family.empty())
            state.Error(markup.line, "<" + markup.tag + "> needs font-family");
        else if (!state.font_manager->FontIdOf(values.font_family))
            state.Error(markup.line, "font '" + values.font_family + "' is not created");
        if (values.material.empty()) state.Error(markup.line, "<" + markup.tag + "> needs material");
        if (values.quad.empty())     state.Error(markup.line, "<" + markup.tag + "> needs quad");
    }
    else if ((markup.tag == "box" || scrollbar) && (!values.material.empty() || material_bound) && values.quad.empty())
        state.Error(markup.line, "<" + markup.tag + "> with material needs quad");

    std::string target;
    UIAxis      axis = UIAxis::Y;
    if (scrollbar) {
        if (!markup.children.empty()) state.Error(markup.line, "<scrollbar> holds nothing");
        if (const UIMarkupAttribute* target_attribute = markup.Attribute("for")) target = target_attribute->value;
        if (target.empty()) state.Error(markup.line, "<scrollbar> needs for: the id of the box it scrolls");
        if (const UIMarkupAttribute* axis_attribute = markup.Attribute("axis")) {
            if      (axis_attribute->value == "x") axis = UIAxis::X;
            else if (axis_attribute->value == "y") axis = UIAxis::Y;
            else state.Error(axis_attribute->line, "axis takes x or y, not '" + axis_attribute->value + "'");
        }
        if (values.thumb_materials.idle.empty()) state.Error(markup.line, "<scrollbar> needs thumb-material");
        if (values.thumb_quad.empty())           state.Error(markup.line, "<scrollbar> needs thumb-quad");
    }

    UIElement element{ markup.line };
    if (!parent)                    element.kind = UIRootElement{ std::move(style) };
    else if (markup.tag == "box")   element.kind = UIBoxElement{ std::move(style) };
    else if (scrollbar)             element.kind = UIScrollbarElement{ std::move(style), std::move(target), 0, axis };
    else if (markup.tag == "text")  element.kind = UITextElement{ std::move(style), std::move(text) };
    else                            element.kind = UIInputElement{ std::move(style), std::move(text) };

    const UIElementIndex index{ safe_u32(state.elements.size()) };
    if (parent) AddChildElement(state, parent, index);
    state.elements.push_back(std::move(element));
    if (text_leaf || scrollbar) return;
    for (const UIMarkupNode& child : markup.children) {
        if (child.IsText()) { state.Error(child.line, "text belongs in <text>"); continue; }
        LoadElement(state, child, index);
    }
}

static void LoadLoop(UILoadState& state, const UIMarkupNode& markup, UIElementIndex parent)
{
    UILoopElement loop;
    std::string index_name;
    if (ParseLoopHeader(state, markup, index_name, loop.count)) {
        const std::string count = RenderUITemplate(loop.count, [&state](const UITemplatePart& part) { return state.ValueOf(part); });
        uint32_t number = 0;
        if (!ParseUnsigned(count, number))
            state.Error(markup.line, "invalid loop count '" + count + "' from '" + markup.header + "'");
    }

    const UIElementIndex index{ safe_u32(state.elements.size()) };
    AddChildElement(state, parent, index);
    state.elements.push_back(UIElement{ markup.line, std::move(loop) });

    state.loop_indices.push_back(index_name == "_" ? std::string() : index_name);
    for (const UIMarkupNode& child : markup.children) {
        if (child.IsText()) { state.Error(child.line, "text belongs in <text>"); continue; }
        LoadElement(state, child, index);
    }
    state.loop_indices.pop_back();
}

struct UIElementPlace {
    UIElementIndex              element;
    std::vector<UIElementIndex> ancestors;
};

static void CollectPlaces(const std::vector<UIElement>& elements, UIElementIndex index, std::vector<UIElementIndex>& ancestors,
                          std::unordered_map<std::string, UIElementPlace>& places_by_id, std::vector<UIElementPlace>& scrollbars)
{
    const UIElement& element = elements[index.value];
    if (const UIElementStyle* style = element.Style(); style && !style->id.empty())
        places_by_id.emplace(style->id, UIElementPlace{ index, ancestors });
    if (std::holds_alternative<UIScrollbarElement>(element.kind)) scrollbars.push_back({ index, ancestors });
    const std::vector<UIElementIndex>* children = element.Children();
    if (!children) return;
    ancestors.push_back(index);
    for (UIElementIndex child : *children) CollectPlaces(elements, child, ancestors, places_by_id, scrollbars);
    ancestors.pop_back();
}

static void LinkScrollbars(UILoadState& state)
{
    std::unordered_map<std::string, UIElementPlace> places_by_id;
    std::vector<UIElementPlace> scrollbars;
    std::vector<UIElementIndex> ancestors;
    CollectPlaces(state.elements, UIElementIndex{ 0 }, ancestors, places_by_id, scrollbars);

    const auto value_of = [&state](const UITemplatePart& part) { return state.ValueOf(part); };
    for (const UIElementPlace& place : scrollbars) {
        UIElement& element = state.elements[place.element.value];
        UIScrollbarElement* scrollbar = std::get_if<UIScrollbarElement>(&element.kind);
        assert(scrollbar && "LinkScrollbars: the place is not a scrollbar");
        const std::string& id = scrollbar->target;
        const auto list = places_by_id.find(id);
        if (list == places_by_id.end()) {
            state.Error(element.line, "<scrollbar for=\"" + id + "\">: no element has this id");
            continue;
        }
        const UIElement& list_element = state.elements[list->second.element.value];
        if (!std::holds_alternative<UIBoxElement>(list_element.kind) && !std::holds_alternative<UIRootElement>(list_element.kind)) {
            state.Error(element.line, "<scrollbar for=\"" + id + "\">: only <box> and <ui> scroll");
            continue;
        }
        if (std::ranges::find(place.ancestors, list->second.element) != place.ancestors.end()) {
            state.Error(element.line, "<scrollbar> inside '" + id + "' would scroll away with its content");
            continue;
        }
        UIElementIndex list_loop;
        uint32_t       list_loop_depth = 0;
        for (UIElementIndex ancestor : list->second.ancestors) {
            if (!std::holds_alternative<UILoopElement>(state.elements[ancestor.value].kind)) continue;
            list_loop = ancestor;
            ++list_loop_depth;
        }
        if (list_loop && std::ranges::find(place.ancestors, list_loop) == place.ancestors.end()) {
            state.Error(element.line, "'" + id + "' repeats in a <for> the scrollbar is outside of: which copy it scrolls is unclear");
            continue;
        }
        const UIStyle    style = RenderUIDeclarations(list_element.Style()->declarations, value_of, state.path).style;
        const bool       vertical = scrollbar->axis == UIAxis::Y;
        const std::string axis_name = vertical ? "y" : "x";
        if (!(vertical ? style.ScrollsY() : style.ScrollsX())) {
            state.Error(element.line, "'" + id + "' does not scroll along " + axis_name + ": overflow-" + axis_name +
                                      " is neither scroll nor auto");
            continue;
        }
        scrollbar->target_loop_depth = list_loop_depth;
    }
}

std::vector<UIDocumentVar> ReadUIVars(const UIMarkupDocument& document, const std::string& path, std::vector<std::string>& errors)
{
    std::vector<UIDocumentVar> vars;
    for (const UIMarkupNode& element : document.root.children) {
        if (element.tag != "var") continue;
        for (const UIMarkupAttribute& attribute : element.attributes)
            if (attribute.name != "name" && attribute.name != "default")
                AddError(errors, path, attribute.line, "attribute '" + attribute.name + "' is not supported on <var>");
        if (!element.children.empty()) AddError(errors, path, element.line, "<var> holds nothing: the value goes in default");

        const UIMarkupAttribute* name = element.Attribute("name");
        if (!name) { AddError(errors, path, element.line, "<var> needs name"); continue; }
        if (!IsVarName(name->value)) {
            AddError(errors, path, name->line,
                     "variable name '" + name->value + "' must be letters, digits and _, not starting with a digit");
            continue;
        }
        if (std::ranges::any_of(vars, [name](const UIDocumentVar& var) { return var.name == name->value; })) {
            AddError(errors, path, name->line, "variable '" + name->value + "' is declared twice");
            continue;
        }
        UIDocumentVar& var = vars.emplace_back();
        var.name = name->value;
        if (const UIMarkupAttribute* default_value = element.Attribute("default")) var.default_value = default_value->value;
    }
    return vars;
}

std::vector<UIElement> LoadUIElements(const UIMarkupDocument& document, const std::string& path,
                                      const std::vector<UIDocumentVar>& vars, const FontManager* font_manager,
                                      std::vector<std::string>& errors)
{
    UILoadState state{ path, document, font_manager, vars, errors };
    LoadElement(state, document.root, {});
    if (errors.empty()) LinkScrollbars(state);
    return std::move(state.elements);
}

struct UISourcePatch {
    uint32_t    offset = 0;
    uint32_t    length = 0;
    std::string text;
};

// Правка заменяет объявление атрибута style, если оно и решает значение свойства, а иначе дописывается в конец
// атрибута: он последний в каскаде и перекрывает любые правила. Правила <style> не меняются.
std::string PatchUISource(const std::string& source, const std::vector<UIElement>& elements)
{
    std::vector<UISourcePatch> patches;
    for (const UIElement& element : elements) {
        const UIElementStyle* element_style = element.Style();
        if (!element_style) continue;
        std::string appended;
        for (const UIEdit& edit : element_style->edits) {
            const std::string_view property = UIPropertyName(edit.property);
            const UIDeclaration* winner = WinningDeclaration(element_style->declarations, edit.property);
            if (winner && winner->from_style_attribute && winner->property == property && !HasSubstitutions(winner->value)) {
                patches.push_back({ winner->span.offset, winner->span.length, edit.value });
                continue;
            }
            if (!appended.empty()) appended += "; ";
            appended.append(property).append(": ").append(edit.value);
        }
        if (appended.empty()) continue;

        if (!element_style->style_value) {
            patches.push_back({ element_style->attributes_end, 0, " style=\"" + appended + "\"" });
            continue;
        }
        const UIMarkupSpan span = *element_style->style_value;
        const std::string_view style = std::string_view(source).substr(span.offset, span.length);
        const size_t last = style.find_last_not_of(" \t\r\n\f");
        if (last == std::string_view::npos) { patches.push_back({ span.offset, 0, appended }); continue; }
        patches.push_back({ span.offset + safe_u32(last + 1), 0, (style[last] == ';' ? " " : "; ") + appended });
    }

    // С конца файла: замена другой длины сдвигает всё, что за ней.
    std::ranges::sort(patches, std::ranges::greater{}, &UISourcePatch::offset);
    std::string patched = source;
    for (const UISourcePatch& patch : patches) patched.replace(patch.offset, patch.length, patch.text);
    return patched;
}

#include "PCH.h"
#include "UI_Manager.h"
#include "UI_Markup.h"
#include "FontManager.h"
#include <yoga/Yoga.h>
#include "yyjson.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>

// Значение встаёт в атрибут style как есть: кавычка закрыла бы атрибут, а ';' и скобки — объявление.
static bool IsWritableValue(std::string_view value)
{
    return !value.empty() && value.find_first_of("\"';{}") == std::string_view::npos;
}

static bool ReadTextFile(const std::string& path, std::string& text)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return !file.bad();
}

// Запись идёт во временный файл, который затем подменяет исходник: оборванная запись не испортит рукописный файл.
static bool WriteTextFile(const std::string& path, const std::string& text)
{
    const std::string temporary = path + ".tmp";
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file.write(text.data(), safe_size_ss(text.size()));
    file.close();
    if (!file) return false;
    std::error_code error;
    std::filesystem::rename(temporary, path, error);
    return !error;
}

static YGSize MeasureText(YGNodeConstRef yoga_node, float width, YGMeasureMode width_mode, float, YGMeasureMode)
{
    const UITextShape& shape = *static_cast<const UITextShape*>(YGNodeGetContext(yoga_node));
    const float max_width = width_mode == YGMeasureModeUndefined ? std::numeric_limits<float>::infinity() : width;
    const UIWrappedSize size = WrapUIText(shape, max_width, nullptr, nullptr);
    return { size.width, safe_sint32_f(size.lines) * shape.line_height };
}

static std::optional<UITextData> MakeTextData(YGNodeRef yoga_node, const std::string& utf8, FontId font,
                                              const FontManager* font_manager)
{
    const FontData* font_data = font_manager ? font_manager->GetFont(font) : nullptr;
    if (!font_data) return std::nullopt;
    UITextData text{ std::make_unique<UITextShape>(), font };
    text.shape->line_height = safe_sint32_f(font_data->line_height);
    text.shape->glyphs      = ShapeUIText(font_data, font_manager, utf8);
    // Адрес shape — контекст measure-функции, поэтому shape живёт отдельной аллокацией: nodes
    // переезжает при росте.
    YGNodeSetContext(yoga_node, text.shape.get());
    YGNodeSetMeasureFunc(yoga_node, MeasureText);
    return text;
}

bool UI_Manager::Load(const FontManager* font_manager, const std::string& path)
{
    std::string source;
    if (!ReadTextFile(path, source)) { Log::Warn("UI_Manager::Load: cannot open '{}'", path); return false; }
    return LoadSource(font_manager, path, source);
}

bool UI_Manager::Save(const FontManager* font_manager, const std::string& path)
{
    if (document_path.empty()) return true;
    if (unsaved_edits > 0) {
        // LoadSource через Clear чистит document_path.
        const std::string loaded_path = document_path;
        if (!LoadSource(font_manager, loaded_path, PatchUISource(document_source, elements))) {
            Log::Warn("UI_Manager::Save: the edited file does not load, '{}' is not written", path);
            return false;
        }
    }
    if (!WriteTextFile(path, document_source)) { Log::Warn("UI_Manager::Save: cannot write '{}'", path); return false; }
    return true;
}

bool UI_Manager::LoadSource(const FontManager* font_manager, const std::string& path, const std::string& source)
{
    if (!font_manager) { Log::Warn("UI_Manager::Load: no FontManager"); return false; }
    const auto document = ParseUIMarkup(source);
    if (!document) {
        Log::Warn("UI_Manager::Load: {}:{}: {}", path, document.error().line, document.error().message);
        return false;
    }

    std::vector<std::string> errors;
    std::vector<UIVarUse>    var_uses;
    const UIInternVar intern_var = [this](std::string_view name) {
        const UIVarId id = variables.Intern(name);
        if (id && !variables.Get(id)) variables.Put(id, std::make_unique<UIVar>());
        return id;
    };
    std::vector<UIElement> loaded = LoadUIElements(*document, path, intern_var, font_manager, var_uses, errors);
    if (!errors.empty()) {
        for (const std::string& error : errors) Log::Warn("UI_Manager::Load: {}", error);
        return false;
    }

    // Стиль корня читает переменные — только после Clear, который сбрасывает их значения.
    Clear();
    for (const UIVarUse& use : var_uses) variables.Get(use.id)->in_document = true;
    document_var_uses = std::move(var_uses);
    const UIVarKey no_instance;
    const auto value_of = [this, &no_instance](const UITemplatePart& part) { return PartValue(part, no_instance); };
    const UIElementIndex root_element{ 0 };
    const UIStyle root_values = RenderUIDeclarations(loaded[root_element.value].Style()->declarations, value_of, path).style;
    root = MakeNode({});
    SetNodeStyle(root, root_values);
    elements        = std::move(loaded);
    document_path   = path;
    document_source = source;
    const UIElementStyle& root_style = *elements[root_element.value].Style();
    nodes[root.value].id               = root_style.id;
    nodes[root.value].classes          = root_style.classes;
    nodes[root.value].element          = root_element;
    nodes[root.value].bound_properties = root_style.bound_properties;
    if (root_style.HasBoundDeclarations())
        AddBinding({ .target = UIStyleBinding{ root }, .element = root_element });
    std::vector<UISlot> slots = BuildItems(root_element, root, no_instance, font_manager);
    nodes[root.value].slots = std::move(slots);
    ResolveScrollbarTargets();
    for (const auto& [id, click] : click_instructions)
        if (std::ranges::none_of(elements, [&id](const UIElement& element) { const UIElementStyle* style = element.Style(); return style && style->id == id; }))
            Log::Warn("UI_Manager::Load: OnClick '{}' has no element in '{}'", id, path);
    return true;
}

std::optional<std::string> UI_Manager::PartValue(const UITemplatePart& part, const UIVarKey& instance) const
{
    if (const std::string* literal = std::get_if<std::string>(&part)) return *literal;
    if (const UIVarReference* reference = std::get_if<UIVarReference>(&part)) {
        const UIVar* var = variables.Get(reference->var);
        if (!var) return std::nullopt;
        const auto element = var->elements.find(ResolveUIKey(reference->key, instance));
        if (element != var->elements.end() && element->second.assigned) return element->second.value;
        if (!var->created_by_code) return std::nullopt;
        return var->default_value;
    }
    if (const UILoopIndexReference* loop_index = std::get_if<UILoopIndexReference>(&part))
        return std::to_string(instance[loop_index->depth]);
    assert(false && "UI_Manager::PartValue: template part of unknown kind");
    return std::nullopt;
}

UINodeIndex UI_Manager::MakeNode(UINodeIndex parent)
{
    const UINodeIndex node{ safe_u32(nodes.size()) };
    nodes.push_back(UINode{ YGNodeNewWithConfig(yoga_config) });   // может реаллоцировать: ссылки на узлы — только после него
    nodes[node.value].parent = parent;
    if (parent) {
        UINode& parent_entry = nodes[parent.value];
        YGNodeInsertChild(parent_entry.yoga_node, nodes[node.value].yoga_node, YGNodeGetChildCount(parent_entry.yoga_node));
        parent_entry.children.push_back(node);
    }
    emit_needed     = true;
    recreate_needed = true;
    return node;
}

std::vector<UISlot> UI_Manager::BuildItems(UIElementIndex element, UINodeIndex parent, const UIVarKey& instance,
                                           const FontManager* font_manager)
{
    std::vector<UISlot> slots;
    const std::vector<UIElementIndex>* children = elements[element.value].Children();
    if (!children) return slots;
    const auto value_of = [this, &instance](const UITemplatePart& part) { return PartValue(part, instance); };
    for (UIElementIndex child : *children) {
        const UIElement& child_element = elements[child.value];
        if (const UILoopElement* loop_element = std::get_if<UILoopElement>(&child_element.kind)) {
            const UILoopIndex loop{ safe_u32(loops.size()) };
            loops.push_back(UILoop{ child, parent, instance });
            if (HasUIVars(loop_element->count))
                AddBinding({ .target = UICountBinding{ loop }, .element = child, .instance = instance });
            uint32_t count = 0;
            if (ReadLoopCount(loop, count)) loops[loop.value].count = count;
            BuildInstances(loop, loops[loop.value].count, font_manager);
            slots.push_back(loop);
            continue;
        }

        const UIElementStyle* style = child_element.Style();
        assert(style && "UI_Manager::BuildItems: the element does not become a node");
        UIDeclaredValues values = RenderUIStyle(*style, value_of, document_path);
        const std::vector<UITemplatePart>* text      = child_element.Text();
        const UIScrollbarElement*          scrollbar = std::get_if<UIScrollbarElement>(&child_element.kind);
        assert((text || scrollbar || std::holds_alternative<UIBoxElement>(child_element.kind)) &&
               "UI_Manager::BuildItems: element of unknown kind");
        if (text) {
            // ui.frag рисует текст от угла рамки узла и об отступе внутри неё не знает.
            values.style.padding    = {};
            values.style.overflow_x = UIOverflow::Visible;
            values.style.overflow_y = UIOverflow::Visible;
        }

        const UINodeIndex node = MakeNode(parent);
        UINode& entry = nodes[node.value];
        entry.material         = values.material;
        entry.quad             = values.quad;
        entry.draws            = text || !values.material.empty();
        entry.id               = style->id;
        entry.classes          = style->classes;
        entry.element          = child;
        entry.instance         = instance;
        entry.bound_properties = style->bound_properties;
        if (scrollbar)
            entry.kind = UIScrollbarData{ scrollbar->axis, {}, values.thumb_materials, values.thumb_quad };
        else if (text) {
            std::optional<UITextData> shaped = MakeTextData(entry.yoga_node, RenderUITemplate(*text, value_of),
                                                            font_manager->FontIdOf(values.font_family), font_manager);
            if (shaped && std::holds_alternative<UIInputElement>(child_element.kind))
                entry.kind = UIInputData{ std::move(*shaped), values.caret_material, values.caret_quad };
            else if (shaped)
                entry.kind = std::move(*shaped);
        }
        SetNodeStyle(node, values.style);

        if (text && HasUIVars(*text))
            AddBinding({ .target = UITextBinding{ node }, .element = child, .instance = instance });
        if (style->HasBoundDeclarations())
            AddBinding({ .target = UIStyleBinding{ node }, .element = child, .instance = instance });
        slots.push_back(node);
        std::vector<UISlot> child_slots = BuildItems(child, node, instance, font_manager);
        nodes[node.value].slots = std::move(child_slots);
    }
    return slots;
}

void UI_Manager::BuildInstances(UILoopIndex loop, uint32_t count, const FontManager* font_manager)
{
    while (loops[loop.value].instances.size() < count) {
        UIVarKey instance = loops[loop.value].outer;
        instance.push_back(safe_u32(loops[loop.value].instances.size()));
        std::vector<UISlot> slots = BuildItems(loops[loop.value].element, loops[loop.value].parent, instance, font_manager);
        loops[loop.value].instances.push_back({ std::move(slots) });
    }
}

bool UI_Manager::ReadLoopCount(UILoopIndex loop, uint32_t& count) const
{
    const UIVarKey& outer = loops[loop.value].outer;
    return ReadUILoopCount(elements[loops[loop.value].element.value],
                           [this, &outer](const UITemplatePart& part) { return PartValue(part, outer); }, document_path, count);
}

void UI_Manager::UpdateParking(UILoopIndex loop)
{
    for (uint32_t index = 0; index < loops[loop.value].instances.size(); ++index) {
        const bool parked = loops[loop.value].parked || index >= loops[loop.value].count;
        for (const UISlot& slot : loops[loop.value].instances[index].slots) {
            if (const UINodeIndex* node = std::get_if<UINodeIndex>(&slot)) {
                UINode& entry = nodes[node->value];
                if (entry.parked == parked) continue;
                entry.parked = parked;
                ApplyUIStyle(entry.yoga_node, entry.style, parked);
                emit_needed = true;
                if (parked)
                    std::erase_if(scroll_views, [this, node](const UIScrollView& view) {
                        for (UINodeIndex ancestor = view.node; ancestor; ancestor = nodes[ancestor.value].parent)
                            if (ancestor == *node) return true;
                        return false;
                    });
            }
            else if (const UILoopIndex* inner_loop = std::get_if<UILoopIndex>(&slot)) {
                loops[inner_loop->value].parked = parked;
                UpdateParking(*inner_loop);
            }
            else
                assert(false && "UI_Manager::UpdateParking: slot of unknown kind");
        }
    }
}

void UI_Manager::AppendSlotNodes(const std::vector<UISlot>& slots, std::vector<UINodeIndex>& out) const
{
    for (const UISlot& slot : slots) {
        if (const UINodeIndex* node = std::get_if<UINodeIndex>(&slot))
            out.push_back(*node);
        else if (const UILoopIndex* loop = std::get_if<UILoopIndex>(&slot))
            for (const UILoopInstance& instance : loops[loop->value].instances) AppendSlotNodes(instance.slots, out);
        else
            assert(false && "UI_Manager::AppendSlotNodes: slot of unknown kind");
    }
}

void UI_Manager::AddBinding(UIBinding binding)
{
    const UIBindingIndex index{ safe_u32(bindings.size()) };
    const auto link = [this, index, &binding](const std::vector<UITemplatePart>& parts) {
        for (const UITemplatePart& part : parts) {
            const UIVarReference* reference = std::get_if<UIVarReference>(&part);
            UIVar* var = reference ? variables.Get(reference->var) : nullptr;
            if (!var) continue;
            std::vector<UIBindingIndex>& linked = var->elements[ResolveUIKey(reference->key, binding.instance)].bindings;
            if (linked.empty() || linked.back() != index) linked.push_back(index);
        }
    };
    const UIElement&                   element = elements[binding.element.value];
    const std::vector<UITemplatePart>* text    = element.Text();
    const UIElementStyle*              style   = element.Style();
    const UILoopElement*               loop    = std::get_if<UILoopElement>(&element.kind);
    if (std::holds_alternative<UITextBinding>(binding.target) && text)
        link(*text);
    else if (std::holds_alternative<UIStyleBinding>(binding.target) && style)
        for (const UIDeclaration& declaration : style->declarations) link(declaration.value);
    else if (std::holds_alternative<UICountBinding>(binding.target) && loop)
        link(loop->count);
    else
        assert(false && "UI_Manager::AddBinding: the binding does not match its element");
    bindings.push_back(std::move(binding));
}

void UI_Manager::ResolveScrollbarTargets()
{
    for (UINode& entry : nodes) {
        UIScrollbarData* scrollbar = std::get_if<UIScrollbarData>(&entry.kind);
        if (!scrollbar || scrollbar->target || entry.element.value >= elements.size()) continue;
        const UIScrollbarElement* element = std::get_if<UIScrollbarElement>(&elements[entry.element.value].kind);
        if (!element) continue;
        assert(element->target_loop_depth <= entry.instance.size() && "ResolveScrollbarTargets: the list sits in loops the scrollbar is outside of");
        const UIVarKey list_instance(entry.instance.begin(), entry.instance.begin() + element->target_loop_depth);
        scrollbar->target = FindNode(element->target, list_instance);
    }
}

UIVarId UI_Manager::InternVar(const std::string& name)
{
    const UIVarId id = variables.Intern(name);
    if (!id) return id;
    if (!variables.Get(id)) variables.Put(id, std::make_unique<UIVar>());
    UIVar& var = *variables.Get(id);
    if (var.created_by_code) return id;
    var.created_by_code = true;
    for (const auto& [key, element] : var.elements)
        if (!element.assigned) QueueBindings(element);
    return id;
}

UIVarId UI_Manager::InternVar(const std::string& name, std::string_view default_value, ResourceTag tags, UIVarFlag flags)
{
    const UIVarId id = InternVar(name);
    if (!id) return id;
    UIVar& var = *variables.Get(id);
    var.tags |= tags;
    const bool becomes_setting = HasFlag(flags, UIVarFlag::Setting) && !HasFlag(var.flags, UIVarFlag::Setting);
    var.flags |= flags;
    if (var.default_value != default_value) {
        var.default_value = default_value;
        for (const auto& [key, element] : var.elements)
            if (!element.assigned) QueueBindings(element);
    }
    if (becomes_setting) {
        if (!HasTag(var.tags, ResourceTag::CodeOwned))
            Log::Warn("UI_Manager::InternVar: setting '{}' is not CodeOwned - loading a scene resets it to the default", name);
        if (const auto saved = saved_settings.find(name); saved != saved_settings.end())
            SetVar(id, saved->second);
    }
    return id;
}

void UI_Manager::LoadSettings(const std::string& path)
{
    settings_path = path;
    if (!std::filesystem::exists(path)) return;
    yyjson_read_err error;
    yyjson_doc* doc  = yyjson_read_file(path.c_str(), 0, nullptr, &error);
    yyjson_val* root = doc ? yyjson_doc_get_root(doc) : nullptr;
    if (!yyjson_is_obj(root)) {
        Log::Warn("UI_Manager::LoadSettings: '{}' is not a json object ({}) - settings start from defaults and the file will be rewritten",
            path, doc ? "root is not an object" : error.msg);
        yyjson_doc_free(doc);
        return;
    }
    size_t index, count;
    yyjson_val *key, *value;
    yyjson_obj_foreach(root, index, count, key, value) {
        if (yyjson_is_str(value)) saved_settings[yyjson_get_str(key)] = yyjson_get_str(value);
        else Log::Warn("UI_Manager::LoadSettings: '{}': value of '{}' is not a string - skipped", path, yyjson_get_str(key));
    }
    yyjson_doc_free(doc);
}

void UI_Manager::SaveSettings()
{
    if (settings_path.empty()) return;
    bool changed = false;
    for (int32_t i = 0; i < variables.Count(); ++i) {
        const UIVar* var = variables.Get(UIVarId{ i });
        if (!var || !HasFlag(var->flags, UIVarFlag::Setting)) continue;
        std::string value = GetVar(UIVarId{ i });
        const auto [saved, inserted] = saved_settings.try_emplace(variables.NameOf(UIVarId{ i }), value);
        if (!inserted) {
            if (saved->second == value) continue;
            saved->second = std::move(value);
        }
        changed = true;
    }
    if (!changed) return;

    yyjson_mut_doc* doc  = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    for (const auto& [name, value] : saved_settings)
        yyjson_mut_obj_add_strncpy(doc, root, name.c_str(), value.data(), value.size());
    size_t length = 0;
    char*  text   = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY, &length);
    yyjson_mut_doc_free(doc);
    if (!text || !WriteTextFile(settings_path, std::string(text, length)))
        Log::Warn("UI_Manager::SaveSettings: cannot write '{}'", settings_path);
    free(text);
}

void UI_Manager::QueueBindings(const UIVarElement& element)
{
    for (UIBindingIndex index : element.bindings) {
        UIBinding& binding = bindings[index.value];
        if (binding.queued) continue;
        binding.queued = true;
        dirty_bindings.push_back(index);
    }
}

void UI_Manager::ReportVarsWithoutCode() const
{
    for (const UIVarUse& use : document_var_uses) {
        const UIVar* var = variables.Get(use.id);
        if (!var || var->created_by_code) continue;
        const std::string& name = variables.NameOf(use.id);
        if (reported_names.insert("code " + name).second)
            Log::Warn("UI_Manager: {}:{}: variable '{}' is not created by code (InternVar) - it stays empty",
                document_path, use.line, name);
    }
}

std::string UI_Manager::GetVar(UIVarId id, const UIVarKey& key) const
{
    const UIVar* var = variables.Get(id);
    if (!var) return {};
    const auto element = var->elements.find(key);
    return element != var->elements.end() && element->second.assigned ? element->second.value : var->default_value;
}

void UI_Manager::SetVar(UIVarId id, const UIVarKey& key, std::string_view value)
{
    UIVar* var = variables.Get(id);
    if (!var) return;
    UIVarElement& element = var->elements[key];
    if (element.bindings.empty() && !document_path.empty()) {
        // Элемент без связей при длине ключа, которую файл читает, — экземпляр, который ещё не построен.
        size_t read_length = key.size();
        for (const auto& [read_key, read_element] : var->elements) {
            if (read_element.bindings.empty()) continue;
            read_length = read_key.size();
            if (read_length == key.size()) break;
        }
        const std::string& name = variables.NameOf(id);
        const bool unused = !var->in_document && !HasTag(var->tags, ResourceTag::CodeOwned);
        if ((unused || read_length != key.size()) && reported_names.insert("var " + name).second) {
            if (unused)
                Log::Warn("UI_Manager::SetVar: variable '{}' is not used in '{}'", name, document_path);
            else
                Log::Warn("UI_Manager::SetVar: '{}' is written with {} indices, '{}' reads it with {}",
                    name, key.size(), document_path, read_length);
        }
    }
    const bool had_value = element.assigned || var->created_by_code;
    const bool unchanged = had_value && (element.assigned ? element.value : var->default_value) == value;
    element.assigned = true;
    element.value    = value;
    if (!unchanged) QueueBindings(element);
}

void UI_Manager::ApplyDirtyBindings(const FontManager* font_manager, std::mutex& structure_mutex)
{
    // Рост цикла сверх запаса добавляет узлы, а панели редактора ходят по ним с рендер-потока: рост идёт под
    // тем же мьютексом, что и загрузка файла.
    std::unique_lock<std::mutex> structure_lock(structure_mutex, std::defer_lock);
    for (size_t i = 0; i < dirty_bindings.size(); ++i) {
        bindings[dirty_bindings[i].value].queued = false;
        // Копия: постройка экземпляров добавляет связи, и вектор связей переезжает.
        const UIBinding  binding = bindings[dirty_bindings[i].value];
        const UIElement& element = elements[binding.element.value];
        const auto value_of = [this, &binding](const UITemplatePart& part) { return PartValue(part, binding.instance); };
        const std::vector<UITemplatePart>* text  = element.Text();
        const UIElementStyle*              style = element.Style();
        if (const UITextBinding* text_binding = std::get_if<UITextBinding>(&binding.target); text_binding && text) {
            UINode&         entry  = nodes[text_binding->node.value];
            UITextData*     shaped = entry.TextData();
            const FontData* font   = shaped && font_manager ? font_manager->GetFont(shaped->font) : nullptr;
            if (!font) continue;
            std::vector<UITextShape::Glyph> glyphs = ShapeUIText(font, font_manager, RenderUITemplate(*text, value_of));
            if (glyphs == shaped->shape->glyphs) continue;
            shaped->shape->glyphs = std::move(glyphs);
            // Yoga кэширует замер узла с measure-функцией и без пометки не спросит размер заново.
            YGNodeMarkDirty(entry.yoga_node);
            emit_needed = true;
        }
        else if (const UIStyleBinding* style_binding = std::get_if<UIStyleBinding>(&binding.target); style_binding && style) {
            // Стиль собирается заново из всех объявлений узла: связанное объявление может перекрываться
            // следующими, в том числе частично (padding и padding-left).
            const UIDeclaredValues values = RenderUIStyle(*style, value_of, document_path);
            SetNodeStyle(style_binding->node, values.style);
            SetNodeMaterial(style_binding->node, values.material);
        }
        else if (const UICountBinding* count_binding = std::get_if<UICountBinding>(&binding.target)) {
            const UILoopIndex loop = count_binding->loop;
            uint32_t count = 0;
            if (!ReadLoopCount(loop, count)) continue;
            const bool grows = count > loops[loop.value].instances.size();
            if (grows && !structure_lock.owns_lock()) structure_lock.lock();
            loops[loop.value].count = count;
            if (grows) {
                BuildInstances(loop, count, font_manager);
                const UINodeIndex parent = loops[loop.value].parent;
                std::vector<UINodeIndex> order;
                AppendSlotNodes(nodes[parent.value].slots, order);
                std::vector<YGNodeRef> yoga_children;
                yoga_children.reserve(order.size());
                for (UINodeIndex child : order) yoga_children.push_back(nodes[child.value].yoga_node);
                YGNodeSetChildren(nodes[parent.value].yoga_node, yoga_children.data(), yoga_children.size());
                nodes[parent.value].children = std::move(order);
                emit_needed = true;
                ResolveScrollbarTargets();
            }
            UpdateParking(loop);
        }
        else
            assert(false && "UI_Manager::ApplyDirtyBindings: the binding does not match its element");
    }
    dirty_bindings.clear();
}

// У экземпляров цикла один элемент на всех: правку одного экземпляра файл не выражает.
UIElementStyle* UI_Manager::EditableStyle(UINodeIndex node)
{
    const bool from_file = node.value < nodes.size() && nodes[node.value].element.value < elements.size();
    if (!from_file || !nodes[node.value].instance.empty()) return nullptr;
    return elements[nodes[node.value].element.value].Style();
}

void UI_Manager::SetEdit(UIElementStyle& style, UIProperty property, std::string value, const std::string& file_value)
{
    const auto edit = std::ranges::find(style.edits, property, &UIEdit::property);
    if (value == file_value) {
        if (edit == style.edits.end()) return;
        style.edits.erase(edit);
        --unsaved_edits;
        return;
    }
    if (edit != style.edits.end()) { edit->value = std::move(value); return; }
    style.edits.push_back({ property, std::move(value) });
    ++unsaved_edits;
}

void UI_Manager::EditNodeStyle(UINodeIndex node, const UIStyle& style)
{
    if (node.value >= nodes.size()) return;
    if (UIElementStyle* element_style = EditableStyle(node)) {
        const UIVarKey no_instance;
        const auto value_of = [this, &no_instance](const UITemplatePart& part) { return PartValue(part, no_instance); };
        const UIStyle file_style = RenderUIDeclarations(element_style->declarations, value_of, document_path).style;
        for (uint8_t index = 0; index < std::to_underlying(UIProperty::Count); ++index) {
            const UIProperty property{ index };
            if (property == UIProperty::Material || (element_style->bound_properties & UIPropertyBit(property))) continue;
            std::string value = FormatUIProperty(style, property);
            if (value != FormatUIProperty(nodes[node.value].style, property))
                SetEdit(*element_style, property, std::move(value), FormatUIProperty(file_style, property));
        }
    }
    SetNodeStyle(node, style);
}

void UI_Manager::EditNodeMaterial(UINodeIndex node, const std::string& material)
{
    if (node.value >= nodes.size() || (nodes[node.value].TextData() && material.empty())) return;
    UIElementStyle* element_style = EditableStyle(node);
    if (element_style && !(element_style->bound_properties & UIPropertyBit(UIProperty::Material))) {
        const UIVarKey no_instance;
        const auto value_of = [this, &no_instance](const UITemplatePart& part) { return PartValue(part, no_instance); };
        std::string value = FormatUIMaterial(material);
        if (IsWritableValue(value))
            SetEdit(*element_style, UIProperty::Material, std::move(value),
                    FormatUIMaterial(RenderUIDeclarations(element_style->declarations, value_of, document_path).material));
        else
            Log::Warn("UI_Manager: material '{}' cannot be written to the UI file", material);
    }
    SetNodeMaterial(node, material);
}

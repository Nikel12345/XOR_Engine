#include "PCH.h"
#include "UI_Manager.h"
#include <yoga/Yoga.h>

static UIStyle ScrollbarStyle(UIStyle style, UIAxis axis)
{
    constexpr float kThickness = 14.0f;
    UISize& mode      = axis == UIAxis::Y ? style.width_mode : style.height_mode;
    float&  thickness = axis == UIAxis::Y ? style.width : style.height;
    if (mode == UISize::Auto) {
        mode      = UISize::Points;
        thickness = kThickness;
    }
    return style;
}

UIContentBox UINode::ContentBox() const
{
    return UIContentBox{ layout_left + YGNodeLayoutGetPadding(yoga_node, YGEdgeLeft),
                         layout_top  + YGNodeLayoutGetPadding(yoga_node, YGEdgeTop),
                         layout_left + layout_width  - YGNodeLayoutGetPadding(yoga_node, YGEdgeRight),
                         layout_top  + layout_height - YGNodeLayoutGetPadding(yoga_node, YGEdgeBottom) };
}

const std::string& UIScrollbarData::ThumbMaterial() const
{
    if (thumb_state == UIThumbState::Grabbed && !thumb_materials.grabbed.empty()) return thumb_materials.grabbed;
    if (thumb_state != UIThumbState::Idle && !thumb_materials.hovered.empty()) return thumb_materials.hovered;
    return thumb_materials.idle;
}

static const char* KindName(const UINodeKind& kind)
{
    if (std::holds_alternative<UIBoxData>(kind))   return "box";
    if (std::holds_alternative<UITextData>(kind))  return "text";
    if (std::holds_alternative<UIInputData>(kind)) return "input";
    if (std::holds_alternative<UIScrollbarData>(kind)) return "scrollbar";
    assert(false && "KindName: node of unknown kind");
    return "?";
}

UI_Manager::UI_Manager() : yoga_config(YGConfigNew()) {}

UI_Manager::~UI_Manager()
{
    Clear();
    if (yoga_config) YGConfigFree(yoga_config);
}

UINodeIndex UI_Manager::RootNode() const { return root; }

const UINode* UI_Manager::GetNode(UINodeIndex node) const
{
    return node.value < nodes.size() ? &nodes[node.value] : nullptr;
}

std::string UI_Manager::NodeLabel(UINodeIndex node) const
{
    if (node.value >= nodes.size()) return "<invalid>";
    const UINode& entry = nodes[node.value];
    std::string label = node == root ? "ui" : KindName(entry.kind);
    if (!entry.id.empty()) label += "#" + entry.id;
    for (const std::string& name : entry.classes) label += "." + name;
    for (uint32_t index : entry.instance) label += "[" + std::to_string(index) + "]";
    return label;
}

UINodeIndex UI_Manager::FindNode(std::string_view id, const UIVarKey& instance) const
{
    if (id.empty()) return {};
    const UINode* built_node = nullptr;
    bool          built_with_this_length = false;
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].id != id) continue;
        if (nodes[i].instance == instance) return UINodeIndex{ safe_u32(i) };
        built_node = &nodes[i];
        built_with_this_length = built_with_this_length || nodes[i].instance.size() == instance.size();
    }
    // Промах при верной длине ключа, как и элемент файла без единого узла, — экземпляр ещё не построен.
    if (document_path.empty() || built_with_this_length) return {};
    const bool in_file = std::ranges::any_of(elements, [id](const UIElement& element) {
        const UIElementStyle* style = element.Style();
        return style && style->id == id;
    });
    if (in_file && !built_node) return {};
    if (!reported_names.insert("node " + std::string(id)).second) return {};
    if (!in_file)
        Log::Warn("UI_Manager::FindNode: no element '{}' in '{}'", id, document_path);
    else
        Log::Warn("UI_Manager::FindNode: '{}' is looked up with {} loop indices, its nodes have {}",
            id, instance.size(), built_node->instance.size());
    return {};
}

bool UI_Manager::IsNodeShown(UINodeIndex node) const
{
    return node.value < nodes.size() && nodes[node.value].emitted && nodes[node.value].shown;
}

glm::vec2 UI_Manager::NodePoint(UINodeIndex node, float window_x, float window_y) const
{
    const UINode& entry = nodes[node.value];
    const float center_x = (entry.ndc_center_x + 1.0f) * 0.5f * last_screen_width;
    const float center_y = (1.0f - entry.ndc_center_y) * 0.5f * last_screen_height;
    // local работает в пикселях с осью y вверх (как NDC), а окно считает y вниз.
    return glm::inverse(glm::mat2(entry.local)) * glm::vec2(window_x - center_x, center_y - window_y);
}

bool UI_Manager::InsideClippers(UINodeIndex node, float window_x, float window_y) const
{
    for (UINodeIndex ancestor = nodes[node.value].parent; ancestor; ancestor = nodes[ancestor.value].parent) {
        const UINode& clipper = nodes[ancestor.value];
        if (!clipper.ClipsChildren()) continue;
        const UIContentBox content = clipper.ContentBox();
        if (clipper.style.overflow_x != UIOverflow::Visible && (window_x < content.left || window_x > content.right))
            return false;
        if (clipper.style.overflow_y != UIOverflow::Visible && (window_y < content.top || window_y > content.bottom))
            return false;
    }
    return true;
}

bool UI_Manager::NodeContains(UINodeIndex node, float window_x, float window_y) const
{
    if (!IsNodeShown(node)) return false;
    const UINode& entry = nodes[node.value];
    if (glm::determinant(glm::mat2(entry.local)) == 0.0f) return false;
    if (!InsideClippers(node, window_x, window_y)) return false;

    const glm::vec2 point = NodePoint(node, window_x, window_y);
    return std::abs(point.x) <= 0.5f * entry.layout_width && std::abs(point.y) <= 0.5f * entry.layout_height;
}

void UI_Manager::NudgeNode(UINodeIndex node, float delta_x, float delta_y, float delta_z)
{
    if (node.value >= nodes.size()) return;
    UINode& entry = nodes[node.value];
    entry.offset_x += delta_x;
    entry.offset_y += delta_y;
    entry.offset_z += delta_z;
    emit_needed = true;
}

void UI_Manager::SetNodeTransform(UINodeIndex node, const float matrix[16])
{
    if (node.value >= nodes.size()) return;
    nodes[node.value].local = glm::make_mat4(matrix);
    emit_needed = true;
}

void UI_Manager::SetNodeStyle(UINodeIndex node, const UIStyle& style)
{
    if (node.value >= nodes.size()) return;
    UINode& entry = nodes[node.value];
    const bool clipped_children = entry.ClipsChildren();
    entry.style = style;
    if (entry.TextData()) {
        entry.style.padding    = {};
        entry.style.overflow_x = UIOverflow::Visible;
        entry.style.overflow_y = UIOverflow::Visible;
    }
    if (const UIScrollbarData* scrollbar = std::get_if<UIScrollbarData>(&entry.kind))
        entry.style = ScrollbarStyle(entry.style, scrollbar->axis);
    ApplyUIStyle(entry.yoga_node, entry.style, entry.parked);
    emit_needed = true;
    // Рамка обрезки — компонент энтити контейнера и его потомков, а переноса энтити между
    // архетипами нет: компонент появляется и пропадает только с пересозданием.
    if (entry.ClipsChildren() != clipped_children) recreate_needed = true;
    if (!entry.Scrolls())
        std::erase_if(scroll_views, [node](const UIScrollView& view) { return view.node == node; });
}

UIScrollView* UI_Manager::ScrollViewOf(UINodeIndex node)
{
    return const_cast<UIScrollView*>(std::as_const(*this).ScrollViewOf(node));
}

const UIScrollView* UI_Manager::ScrollViewOf(UINodeIndex node) const
{
    for (const UIScrollView& view : scroll_views)
        if (view.node == node) return &view;
    return nullptr;
}

void UI_Manager::SetNodeMaterial(UINodeIndex node, const std::string& material)
{
    if (node.value >= nodes.size()) return;
    UINode& entry = nodes[node.value];
    if (entry.material == material || (entry.TextData() && material.empty())) return;
    entry.material = material;

    const bool draws = entry.TextData() || !material.empty();
    if (draws != entry.draws) {
        entry.draws     = draws;
        emit_needed     = true;
        recreate_needed = true;
    }
    else if (entry.has_entity) {
        material_changes.push_back({ entry.entity, material });
    }
}

void UI_Manager::Clear()
{
    // Каждый узел, кроме корня, вставлен в родителя, поэтому free корня освобождает всё дерево.
    if (root && nodes[root.value].yoga_node) YGNodeFreeRecursive(nodes[root.value].yoga_node);
    nodes.clear();
    root            = {};
    press.node       = {};
    press.drag       = {};
    focus.node       = {};
    focus.caret_node = {};
    wheel.target     = {};
    emit_needed     = true;
    recreate_needed = true;
    scroll_views.clear();

    elements.clear();
    unsaved_edits = 0;
    loops.clear();
    bindings.clear();
    dirty_bindings.clear();
    for (int32_t i = 0; i < variables.Count(); ++i)
        if (UIVar* var = variables.Get(UIVarId{ i })) {
            if (HasTag(var->tags, ResourceTag::CodeOwned)) {
                std::erase_if(var->elements, [](const auto& element) { return !element.second.assigned; });
                for (auto& [key, element] : var->elements) element.bindings.clear();
            }
            else var->elements.clear();
            var->in_document = false;
        }
    document_path.clear();
    document_var_uses.clear();
    reported_names.clear();
}

void UI_Manager::Reset()
{
    Clear();
    document_source.clear();
    created_entities.clear();   // энтити не удаляем: их уже нет, id принадлежат новой сцене
    click_instructions.clear();
    pending_clicks.clear();
}

UIThumbPlace UI_Manager::ThumbPlaceOf(const UINode& entry, const UIScrollbarData& scrollbar) const
{
    constexpr float kThumbMinLength = 12.0f;

    const bool vertical = scrollbar.axis == UIAxis::Y;
    const UIContentBox track = entry.ContentBox();
    UIThumbPlace place;
    place.axis         = scrollbar.axis;
    place.track_begin  = vertical ? track.top : track.left;
    place.track_length = std::max(vertical ? track.bottom - track.top : track.right - track.left, 0.0f);

    float scroll = 0.0f;
    if (const UIScrollView* view = scrollbar.target ? ScrollViewOf(scrollbar.target) : nullptr) {
        const UIContentBox list = nodes[scrollbar.target.value].ContentBox();
        place.page  = vertical ? list.bottom - list.top : list.right - list.left;
        place.range = vertical ? view->range_y  : view->range_x;
        scroll      = vertical ? view->scroll_y : view->scroll_x;
    }
    const float share  = place.range > 0.0f && place.page > 0.0f ? place.page / (place.page + place.range) : 1.0f;
    place.thumb_length = std::min(std::max(place.track_length * share, kThumbMinLength), place.track_length);
    place.thumb_begin  = place.track_begin;
    if (place.range > 0.0f) place.thumb_begin += (place.track_length - place.thumb_length) * scroll / place.range;
    return place;
}

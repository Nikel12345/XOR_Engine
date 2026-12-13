#include "PCH.h"
#include "UI_Manager.h"
#include "EngineContext.h"
#include "MaterialManager.h"
#include "ModelManager.h"
#include "ObjectManager.h"
#include "BaseComponents.h"
#include <yoga/Yoga.h>

static void WritePositions(ObjectManager* object_manager, SceneData* scene, Entity entity, const PositionProxy16& matrix)
{
    SoAElement<Positions> element = object_manager->GetComponent<Positions>(scene, entity);
    Positions& columns = element.container();
    const size_t row = element.i();
    columns.scale_x[row] = matrix.scale_x; columns.rot_xy[row]  = matrix.rot_xy;  columns.rot_xz[row]  = matrix.rot_xz;  columns.last_row_x[row] = matrix.last_row_x;
    columns.rot_yx[row]  = matrix.rot_yx;  columns.scale_y[row] = matrix.scale_y; columns.rot_yz[row]  = matrix.rot_yz;  columns.last_row_y[row] = matrix.last_row_y;
    columns.rot_zx[row]  = matrix.rot_zx;  columns.rot_zy[row]  = matrix.rot_zy;  columns.scale_z[row] = matrix.scale_z; columns.last_row_z[row] = matrix.last_row_z;
    columns.x[row]       = matrix.x;       columns.y[row]       = matrix.y;       columns.z[row]       = matrix.z;       columns.last_row_w[row] = matrix.last_row_w;
}

static UITextComponent MakeTextComponent(const UITextData& text, float width, float height)
{
    const float line_height = text.shape->line_height;
    return UITextComponent{ text.wrapped_glyphs, text.font, width / line_height, height / line_height };
}

static constexpr float kNodeZStep = 0.00001f;

static glm::mat4 NodeMatrix(const glm::mat4& local, float left, float top, float width, float height, float ndc_z,
                            float screen_width, float screen_height)
{
    const glm::mat3 to_ndc(glm::vec3(2.0f / screen_width, 0.0f, 0.0f),
                           glm::vec3(0.0f, 2.0f / screen_height, 0.0f),
                           glm::vec3(0.0f, 0.0f, 2.0f / screen_height));
    const glm::mat3 size(glm::vec3(width, 0.0f, 0.0f), glm::vec3(0.0f, height, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    glm::mat4 transform(to_ndc * glm::mat3(local) * size);
    transform[3] = glm::vec4(((left + 0.5f * width) / screen_width) * 2.0f - 1.0f + local[3][0] * 2.0f / screen_width,
                             1.0f - ((top + 0.5f * height) / screen_height) * 2.0f + local[3][1] * 2.0f / screen_height,
                             ndc_z, 1.0f);
    return transform;
}

static PositionProxy16 PositionsOf(const glm::mat4& transform)
{
    return PositionProxy16{
        .scale_x = transform[0][0], .rot_xy  = transform[0][1], .rot_xz  = transform[0][2], .last_row_x = transform[0][3],
        .rot_yx  = transform[1][0], .scale_y = transform[1][1], .rot_yz  = transform[1][2], .last_row_y = transform[1][3],
        .rot_zx  = transform[2][0], .rot_zy  = transform[2][1], .scale_z = transform[2][2], .last_row_z = transform[2][3],
        .x       = transform[3][0], .y       = transform[3][1], .z       = transform[3][2], .last_row_w = transform[3][3] };
}

struct UIClipArea {
    uint32_t index = 0;
    float    left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;
};

static UIClipRectComponent MakeClipRect(const UIClipArea& area, float screen_width, float screen_height)
{
    return UIClipRectComponent{ area.index,
                                area.left  / screen_width * 2.0f - 1.0f, 1.0f - area.top    / screen_height * 2.0f,
                                area.right / screen_width * 2.0f - 1.0f, 1.0f - area.bottom / screen_height * 2.0f };
}

template <class... Components>
static Entity CreateWithClipRect(EngineContext* ctx, const SceneName& scene_name,
                                 const std::optional<UIClipRectComponent>& clip_rect, Components&&... components)
{
    if (clip_rect) return ctx->CreateEntity(scene_name, UIClipRectComponent{ *clip_rect }, std::forward<Components>(components)...);
    return ctx->CreateEntity(scene_name, std::forward<Components>(components)...);
}

template <class... Components>
static Entity CreateNodeEntity(EngineContext* ctx, const SceneName& scene_name, const std::optional<UIClipComponent>& clip,
                               const std::optional<UIClipRectComponent>& clip_rect, Components&&... components)
{
    if (clip)
        return CreateWithClipRect(ctx, scene_name, clip_rect, UIClipComponent{ *clip }, std::forward<Components>(components)...);
    return CreateWithClipRect(ctx, scene_name, clip_rect, std::forward<Components>(components)...);
}

static void WriteClip(ObjectManager* object_manager, SceneData* scene, Entity entity, const std::optional<UIClipComponent>& clip,
                      const std::optional<UIClipRectComponent>& clip_rect)
{
    if (clip && object_manager->Has<UIClipComponent>(scene, entity))
        object_manager->GetComponent<UIClipComponent>(scene, entity) = *clip;
    if (clip_rect && object_manager->Has<UIClipRectComponent>(scene, entity))
        object_manager->GetComponent<UIClipRectComponent>(scene, entity) = *clip_rect;
}

static std::optional<UIClipComponent> ClipOf(ObjectManager* object_manager, SceneData* scene, Entity entity)
{
    if (!object_manager->Has<UIClipComponent>(scene, entity)) return std::nullopt;
    return object_manager->GetComponent<UIClipComponent>(scene, entity);
}

static float CaretLength(UISize mode, float length, float line_height)
{
    return mode == UISize::Percent ? line_height * length / 100.0f : length;
}

void UI_Manager::Emit(EngineContext* ctx, float screen_width, float screen_height)
{
    if (!ctx) return;

    ObjectManager* object_manager = ctx->GetObjectManager();
    SceneData*     scene          = object_manager->GetActiveScene();
    // Без сцены выходим до гашения emit_needed и записи размера окна: иначе сцена, появившаяся позже,
    // осталась бы без UI до следующего структурного изменения.
    if (!scene) return;
    const SceneName scene_name = object_manager->GetActiveSceneName();

    const bool screen_changed = screen_width != last_screen_width || screen_height != last_screen_height;
    bool tree_emitted    = false;
    bool create_entities = false;
    if (emit_needed || screen_changed) {
        last_screen_width  = screen_width;
        last_screen_height = screen_height;
        emit_needed        = false;

        if (!root || screen_width <= 0.0f || screen_height <= 0.0f) {
            // Без пометки окно, вернувшее размер, осталось бы без энтитей до следующей структурной правки.
            DeleteCreatedEntities(ctx, scene_name);
            recreate_needed = true;
        }
        else {
            YGNodeCalculateLayout(nodes[root.value].yoga_node, screen_width, screen_height, YGDirectionLTR);

            // Пересоздание — только на структурной правке: каждый кадр оно было бы структурной мутацией
            // ECS под обходом редактора с UI-потока.
            create_entities = recreate_needed;
            if (create_entities) {
                DeleteCreatedEntities(ctx, scene_name);
                recreate_needed = false;
            }
            int      order      = 0;
            uint32_t clip_count = 0;
            EmitNode(ctx, object_manager, scene, scene_name, root, 0.0f, 0.0f, true, screen_width, screen_height, nullptr,
                     order, clip_count, create_entities);
            EmitThumbs(ctx, object_manager, scene, scene_name, create_entities);
            tree_emitted = true;
        }
    }

    for (const UIMaterialChange& change : material_changes) ctx->ChangeMaterial(change.entity, change.material);
    material_changes.clear();

    EmitCaret(ctx, object_manager, scene, scene_name, tree_emitted, create_entities);
}

void UI_Manager::EmitNode(EngineContext* ctx, ObjectManager* object_manager, SceneData* scene, const SceneName& scene_name,
                          UINodeIndex node, float parent_x, float parent_y, bool parent_shown, float screen_width, float screen_height,
                          const UIClipArea* clip, int& order, uint32_t& clip_count, bool create_entities)
{
    UINode& entry = nodes[node.value];
    const float left   = parent_x + YGNodeLayoutGetLeft(entry.yoga_node) + entry.offset_x;
    const float top    = parent_y + YGNodeLayoutGetTop(entry.yoga_node)  + entry.offset_y;
    const float width  = YGNodeLayoutGetWidth(entry.yoga_node);
    const float height = YGNodeLayoutGetHeight(entry.yoga_node);
    const float ndc_z  = 0.5f - safe_sint32_f(order++) * kNodeZStep + entry.offset_z;
    // Шаг z за полосой — бегунка: без пропуска он делил бы глубину со следующим узлом.
    if (std::holds_alternative<UIScrollbarData>(entry.kind)) ++order;

    const glm::mat4 transform = NodeMatrix(entry.local, left, top, width, height, ndc_z, screen_width, screen_height);
    entry.ndc_center_x  = transform[3][0];
    entry.ndc_center_y  = transform[3][1];
    entry.ndc_z         = ndc_z;
    entry.layout_left   = left;
    entry.layout_top    = top;
    entry.layout_width  = width;
    entry.layout_height = height;
    entry.emitted       = true;
    entry.shown         = parent_shown && entry.style.display != UIDisplay::None && !entry.parked;

    UITextData* text = entry.TextData();
    if (text) {
        // Yoga округляет раскладку до пикселя, и ширина узла расходится с той, по которой мерил
        // MeasureText, на долю пикселя: без запаса строка, влезшая при замере, здесь перенеслась бы.
        constexpr float kWrapSlack = 1.0f;
        text->wrapped_glyphs.clear();
        text->glyph_places.clear();
        WrapUIText(*text->shape, width + kWrapSlack, &text->wrapped_glyphs, &text->glyph_places);
    }

    UIClipArea                         area = clip ? *clip : UIClipArea{ 0, 0.0f, 0.0f, screen_width, screen_height };
    const UIClipArea*                  children_clip = clip;
    std::optional<UIClipRectComponent> clip_rect;
    if (entry.ClipsChildren()) {
        const UIContentBox content = entry.ContentBox();
        area.index = clip_count++;
        if (entry.style.overflow_x != UIOverflow::Visible) {
            area.left  = std::max(area.left,  content.left);
            area.right = std::min(area.right, content.right);
        }
        if (entry.style.overflow_y != UIOverflow::Visible) {
            area.top    = std::max(area.top,    content.top);
            area.bottom = std::min(area.bottom, content.bottom);
        }
        children_clip = &area;
        clip_rect     = MakeClipRect(area, screen_width, screen_height);
    }
    glm::vec2 scroll(0.0f);
    if (entry.Scrolls()) {
        UIScrollView* view = ScrollViewOf(node);
        if (!view) view = &scroll_views.emplace_back(UIScrollView{ node });
        // Yoga обнуляет раскладку поддерева с display: none, и предел скрытого узла стал бы нулём вместе с
        // позицией: после показа список стоял бы в начале.
        if (entry.shown) {
            float content_right = 0.0f, content_bottom = 0.0f;
            for (UINodeIndex child : entry.children) {
                const YGNodeConstRef yoga_child = nodes[child.value].yoga_node;
                if (YGNodeStyleGetDisplay(yoga_child) == YGDisplayNone) continue;
                content_right  = std::max(content_right,  YGNodeLayoutGetLeft(yoga_child) + YGNodeLayoutGetWidth(yoga_child) +
                                                          YGNodeLayoutGetMargin(yoga_child, YGEdgeRight));
                content_bottom = std::max(content_bottom, YGNodeLayoutGetTop(yoga_child) + YGNodeLayoutGetHeight(yoga_child) +
                                                          YGNodeLayoutGetMargin(yoga_child, YGEdgeBottom));
            }
            const float visible_right  = entry.layout_width  - YGNodeLayoutGetPadding(entry.yoga_node, YGEdgeRight);
            const float visible_bottom = entry.layout_height - YGNodeLayoutGetPadding(entry.yoga_node, YGEdgeBottom);
            view->range_x  = entry.style.ScrollsX() ? std::max(content_right  - visible_right,  0.0f) : 0.0f;
            view->range_y  = entry.style.ScrollsY() ? std::max(content_bottom - visible_bottom, 0.0f) : 0.0f;
            view->scroll_x = std::clamp(view->scroll_x, 0.0f, view->range_x);
            view->scroll_y = std::clamp(view->scroll_y, 0.0f, view->range_y);
        }
        // Yoga кладёт узлы на целые пиксели, а колесо тачпада даёт дробный сдвиг: текст между пикселями
        // размылся бы.
        scroll = glm::vec2(std::round(view->scroll_x), std::round(view->scroll_y));
    }

    const bool renders = entry.HasRenderable();
    std::optional<UIClipComponent> clip_component;
    if (clip) clip_component = UIClipComponent{ clip->index };
    const PositionProxy16 positions = PositionsOf(transform);

    if (create_entities) {
        // GeneratedComponent: узлы пересоздаёт Emit, их копия в scene.sheaf дала бы дубли при загрузке.
        // TextureStateComponent ставится всегда: тег вешается только при создании, а материал узлу
        // могут сменить на вариативный позже.
        if (!renders)
            entry.entity = CreateNodeEntity(ctx, scene_name, clip_component, clip_rect, UIComponent{}, GeneratedComponent{});
        else if (text)
            entry.entity = CreateNodeEntity(ctx, scene_name, clip_component, clip_rect,
                RenderableProxy::Single(ctx->GetModelManager()->InternModel(entry.quad),
                                        { ctx->GetMaterialManager()->InternMaterial(entry.material) }, entry.shown),
                positions, UIComponent{}, GeneratedComponent{}, TextureStateComponent{},
                MakeTextComponent(*text, width, height));
        else
            entry.entity = CreateNodeEntity(ctx, scene_name, clip_component, clip_rect,
                RenderableProxy::Single(ctx->GetModelManager()->InternModel(entry.quad),
                                        { ctx->GetMaterialManager()->InternMaterial(entry.material) }, entry.shown),
                positions, UIComponent{}, GeneratedComponent{}, TextureStateComponent{});
        entry.has_entity = true;
        created_entities.push_back(entry.entity);
    }
    else if (entry.has_entity) {
        if (renders && object_manager->Has<Positions>(scene, entry.entity)) {
            WritePositions(object_manager, scene, entry.entity, positions);
            ctx->HideEntity(scene_name, entry.entity, entry.shown);
            if (text && object_manager->Has<UITextComponent>(scene, entry.entity))
                object_manager->GetComponent<UITextComponent>(scene, entry.entity) = MakeTextComponent(*text, width, height);
        }
        WriteClip(object_manager, scene, entry.entity, clip_component, clip_rect);
    }

    for (UINodeIndex child : entry.children)
        EmitNode(ctx, object_manager, scene, scene_name, child, left - scroll.x, top - scroll.y, entry.shown, screen_width,
                 screen_height, children_clip, order, clip_count, create_entities);
}

// Список, стоящий в дереве после своей полосы, пересчитывает предел позже неё: бегунок, записанный при
// обходе полосы, отставал бы на одну раскладку.
void UI_Manager::EmitThumbs(EngineContext* ctx, ObjectManager* object_manager, SceneData* scene, const SceneName& scene_name,
                            bool create_entities)
{
    for (UINode& entry : nodes) {
        UIScrollbarData* scrollbar = std::get_if<UIScrollbarData>(&entry.kind);
        if (!scrollbar || !scrollbar->HasThumb() || !entry.has_entity) continue;
        const std::optional<UIClipComponent> clip = ClipOf(object_manager, scene, entry.entity);
        // Бегунок без ParentComponent: у полосы без материала нет Positions, и иерархия трансформов
        // пропустила бы его.
        if (create_entities) {
            scrollbar->thumb_entity = CreateNodeEntity(ctx, scene_name, clip, std::nullopt,
                RenderableProxy::Single(ctx->GetModelManager()->InternModel(scrollbar->thumb_quad),
                                        { ctx->GetMaterialManager()->InternMaterial(scrollbar->ThumbMaterial()) }, entry.shown),
                PositionProxy16{}, UIComponent{}, GeneratedComponent{}, TextureStateComponent{});
            created_entities.push_back(scrollbar->thumb_entity);
        }
        else
            WriteClip(object_manager, scene, scrollbar->thumb_entity, clip, std::nullopt);

        if (!object_manager->Has<Positions>(scene, scrollbar->thumb_entity)) continue;
        const bool drawn = entry.shown && entry.layout_width > 0.0f && entry.layout_height > 0.0f;
        ctx->HideEntity(scene_name, scrollbar->thumb_entity, drawn);
        if (!drawn) continue;

        const bool vertical = scrollbar->axis == UIAxis::Y;
        const UIContentBox track = entry.ContentBox();
        const UIThumbPlace place = ThumbPlaceOf(entry, *scrollbar);
        const float begin  = std::round(place.thumb_begin);
        const float end    = std::round(place.thumb_begin + place.thumb_length);

        const float left   = vertical ? track.left   : begin;
        const float right  = vertical ? track.right  : end;
        const float top    = vertical ? begin : track.top;
        const float bottom = vertical ? end   : track.bottom;

        glm::mat4 thumb(1.0f);
        thumb[0][0] = (right - left) / entry.layout_width;
        thumb[1][1] = (bottom - top) / entry.layout_height;
        thumb[3][0] = (0.5f * (left + right) - entry.layout_left) / entry.layout_width - 0.5f;
        thumb[3][1] = 0.5f - (0.5f * (top + bottom) - entry.layout_top) / entry.layout_height;
        thumb[3][2] = -kNodeZStep * 0.5f * last_screen_height;
        const glm::mat4 bar = NodeMatrix(entry.local, entry.layout_left, entry.layout_top, entry.layout_width,
                                         entry.layout_height, entry.ndc_z, last_screen_width, last_screen_height);
        WritePositions(object_manager, scene, scrollbar->thumb_entity, PositionsOf(bar * thumb));
    }
}

void UI_Manager::EmitCaret(EngineContext* ctx, ObjectManager* object_manager, SceneData* scene, const SceneName& scene_name,
                           bool tree_emitted, bool create_entities)
{
    constexpr uint64_t kBlinkPeriodMs  = 1200;
    constexpr uint64_t kBlinkVisibleMs = 800;
    // Впереди всех узлов, но не на ближней плоскости: округление увело бы каретку за неё.
    constexpr float kCaretNdcZ = 0.001f;

    if (tree_emitted)
        for (UINode& entry : nodes) {
            UIInputData* input = std::get_if<UIInputData>(&entry.kind);
            if (!input || !entry.has_entity || !entry.HasRenderable()) continue;
            const std::optional<UIClipComponent> clip = ClipOf(object_manager, scene, entry.entity);
            // Каретку удаляет каскад вместе с полем: в created_entities её удалили бы дважды.
            if (create_entities)
                input->caret_entity = CreateNodeEntity(ctx, scene_name, clip, std::nullopt,
                    RenderableProxy::Single(ctx->GetModelManager()->InternModel(input->caret_quad),
                                            { ctx->GetMaterialManager()->InternMaterial(input->caret_material) }, false),
                    PositionProxy16{}, ParentComponent{ entry.entity }, LocalMatrixProxy16{},
                    UIComponent{}, GeneratedComponent{}, TextureStateComponent{}, UITextComponent{ {}, input->text.font });
            else
                WriteClip(object_manager, scene, input->caret_entity, clip, std::nullopt);
        }

    // Каретку получает только поле с Renderable: у поля без модели caret_entity не задан, и под этим
    // номером может оказаться чужая энтить.
    if (focus.caret_node != focus.node && focus.caret_node && nodes[focus.caret_node.value].has_entity &&
        nodes[focus.caret_node.value].HasRenderable())
        if (const UIInputData* previous = std::get_if<UIInputData>(&nodes[focus.caret_node.value].kind))
            ctx->HideEntity(scene_name, previous->caret_entity, false);
    focus.caret_node = focus.node;
    if (!focus.node) return;

    const UINode& entry = nodes[focus.node.value];
    const UIInputData* input = std::get_if<UIInputData>(&entry.kind);
    if (!input || !entry.has_entity || !entry.HasRenderable() || !object_manager->Has<LocalMatrices>(scene, input->caret_entity))
        return;
    if (entry.layout_width <= 0.0f || entry.layout_height <= 0.0f) return;
    ctx->HideEntity(scene_name, input->caret_entity, true);

    const std::vector<UIGlyphPlace>& places = input->text.glyph_places;
    const UIGlyphPlace& place = places[std::min(focus.prefix + focus.caret, places.size() - 1)];
    const float line_height = input->text.shape->line_height;
    const float width = CaretLength(entry.style.caret_width_mode, entry.style.caret_width, line_height);
    const float gap   = CaretLength(entry.style.caret_gap_mode,   entry.style.caret_gap,   line_height);
    const float left  = std::min(place.x - gap, std::max(entry.layout_width - width, 0.0f));
    const float top  = safe_sint32_f(place.line) * line_height;

    SoAElement<LocalMatrices> local = object_manager->GetComponent<LocalMatrices>(scene, input->caret_entity);
    LocalMatrices& columns = local.container();
    const size_t   row     = local.i();
    columns.scale_x[row] = width / entry.layout_width;
    columns.scale_y[row] = line_height / entry.layout_height;
    columns.x[row]       = (left + 0.5f * width) / entry.layout_width - 0.5f;
    columns.y[row]       = 0.5f - (top + 0.5f * line_height) / entry.layout_height;
    columns.z[row]       = (kCaretNdcZ - entry.ndc_z) * 0.5f * last_screen_height;

    UITextComponent& text = object_manager->GetComponent<UITextComponent>(scene, input->caret_entity);
    text.glyphs.assign(input->text.wrapped_glyphs.begin() + place.wrapped_index, input->text.wrapped_glyphs.end());
    text.width_lines  = width / line_height;
    text.height_lines = 1.0f;
    text.indent_lines = (place.x - left) / line_height;

    const bool lit = (SDL_GetTicks() - focus.blink_start) % kBlinkPeriodMs < kBlinkVisibleMs;
    SoAElement<Renderable> renderable = object_manager->GetComponent<Renderable>(scene, input->caret_entity);
    renderable.container().alpha[renderable.i()] = lit ? 1.0f : 0.0f;
}

void UI_Manager::DeleteCreatedEntities(EngineContext* ctx, const SceneName& scene_name)
{
    for (Entity entity : created_entities) ctx->DeleteEntity(scene_name, entity);
    created_entities.clear();
    for (UINode& entry : nodes) entry.has_entity = false;
    // Смена материала, записанная для удалённой энтити, досталась бы новой энтити с тем же номером.
    material_changes.clear();
}

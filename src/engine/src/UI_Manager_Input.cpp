#include "PCH.h"
#include "UI_Manager.h"
#include "InputManager.h"
#include <algorithm>
#include <limits>

struct UIHit {
    float       z = std::numeric_limits<float>::max();
    UINodeIndex node;
    UINodeIndex clickable;
};

static bool IsContinuationByte(char byte)
{
    constexpr char kContinuationMask = '\xC0';
    constexpr char kContinuationBits = '\x80';
    return (byte & kContinuationMask) == kContinuationBits;
}

static size_t CharacterCount(const std::string& value)
{
    size_t count = 0;
    for (char byte : value)
        if (!IsContinuationByte(byte)) ++count;
    return count;
}

static size_t ByteOffset(const std::string& value, size_t character)
{
    for (size_t offset = 0; offset < value.size(); ++offset) {
        if (IsContinuationByte(value[offset])) continue;
        if (character == 0) return offset;
        --character;
    }
    return value.size();
}

static void EraseCharacter(std::string& value, size_t character)
{
    const size_t begin = ByteOffset(value, character);
    value.erase(begin, ByteOffset(value, character + 1) - begin);
}

void UI_Manager::HandleInput(InputManager* input_manager, bool editor_has_mouse)
{
    const InputSnapshot& input = input_manager->GetSDL_Input();
    // Захват держится весь тик: Enter, снявший фокус, иначе дошёл бы до приложения как его клавиша.
    keyboard_captured = bool(focus.node);

    glm::vec2 turn(0.0f), turn_point(0.0f);
    for (const InputEvent& event : input.events) {
        switch (event.sdl.type) {
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            const SDL_MouseButtonEvent& button = event.sdl.button;
            if (button.button != SDL_BUTTON_LEFT) break;
            if (editor_has_mouse) {
                press      = {};
                focus.node = {};
            }
            else if (button.down) PressAt(button.x, button.y, (event.mods & SDL_KMOD_SHIFT) != 0);
            else {
                const UINodeIndex released = HitAt(button.x, button.y).clickable;
                if (released && released == press.node)
                    pending_clicks.push_back({ nodes[released.value].id, nodes[released.value].instance });
                press = {};
            }
            break;
        }
        case SDL_EVENT_MOUSE_WHEEL: {
            if (editor_has_mouse) break;
            glm::vec2 step(event.sdl.wheel.x, event.sdl.wheel.y);
#if !defined(SDL_PLATFORM_APPLE)
            // macOS сам переводит Shift+колесо в горизонтальное: второй обмен вернул бы его в вертикаль.
            if (event.mods & SDL_KMOD_SHIFT) step = glm::vec2(-step.y, 0.0f);
#endif
            turn      += step;
            turn_point = glm::vec2(event.sdl.wheel.mouse_x, event.sdl.wheel.mouse_y);
            break;
        }
        default: break;
        }
    }
    ScrollByWheel(turn, turn_point);
    TypeIntoFocused(input.events);
    keyboard_captured = keyboard_captured || focus.node;
    UpdateScrollbars(input.mouse_x, input.mouse_y);
    input_manager->SetTextInputWanted(bool(focus.node));
}

void UI_Manager::OnClick(const std::string& node_id, UIClickFunc fn)
{
    if (!document_path.empty() && std::ranges::none_of(elements, [&node_id](const UIElement& element) {
            const UIElementStyle* style = element.Style();
            return style && style->id == node_id; }))
        Log::Warn("UI_Manager::OnClick: no element '{}' in '{}'", node_id, document_path);
    click_instructions[node_id] = std::move(fn);
}

static float& AxisScroll(UIScrollView& view, UIAxis axis)
{
    return axis == UIAxis::Y ? view.scroll_y : view.scroll_x;
}

static float Along(glm::vec2 point, UIAxis axis)
{
    return axis == UIAxis::Y ? point.y : point.x;
}

static float PageDirection(const UIThumbPlace& place, float point)
{
    if (point < place.thumb_begin) return -1.0f;
    if (point > place.thumb_begin + place.thumb_length) return 1.0f;
    return 0.0f;
}

void UI_Manager::PressAt(float window_x, float window_y, bool shift)
{
    constexpr uint64_t kPageRepeatDelayMs = 275;

    if (!mouse_enabled) return;
    const UIHit hit = HitAt(window_x, window_y);
    const bool on_scrollbar = hit.node && std::holds_alternative<UIScrollbarData>(nodes[hit.node.value].kind);
    press.on_ui = bool(hit.node);
    press.node  = on_scrollbar ? UINodeIndex{} : hit.clickable;
    focus.node  = {};

    UIThumbPlace  place;
    UIScrollView* view = on_scrollbar ? DraggableView(hit.node, place) : nullptr;
    if (view) {
        const float point     = Along(LayoutPoint(hit.node, window_x, window_y), place.axis);
        const float direction = PageDirection(place, point);
        if (shift || direction == 0.0f) {
            const float offset = shift ? 0.5f * place.thumb_length : point - place.thumb_begin;
            press.drag = UIScrollbarDrag{ hit.node, UIThumbGrab{ offset } };
            DragScrollbar(window_x, window_y);
        }
        else {
            press.drag = UIScrollbarDrag{ hit.node, UIPageRepeat{ direction, SDL_GetTicks() + kPageRepeatDelayMs } };
            SetScroll(*view, place, AxisScroll(*view, place.axis) + direction * place.page);
        }
    }

    // Набирается значение первой переменной в тексте поля. Подпись перед ней — префикс: каретка в него не заходит.
    const UINode*                      entry = press.node ? &nodes[press.node.value] : nullptr;
    const UIInputData*                 input = entry ? std::get_if<UIInputData>(&entry->kind) : nullptr;
    const std::vector<UITemplatePart>* text  = input ? elements[entry->element.value].Text() : nullptr;
    if (!text) return;
    const UIVarReference* reference = nullptr;
    size_t                prefix    = 0;
    for (const UITemplatePart& part : *text) {
        reference = std::get_if<UIVarReference>(&part);
        if (reference) break;
        prefix += CharacterCount(PartValue(part, entry->instance).value_or(std::string()));
    }
    if (!reference) return;
    focus.node        = press.node;
    focus.var         = reference->var;
    focus.key         = ResolveUIKey(reference->key, entry->instance);
    focus.prefix      = prefix;
    focus.blink_start = SDL_GetTicks();

    const std::vector<UIGlyphPlace>& places = input->text.glyph_places;
    const glm::vec2 point = NodePoint(focus.node, window_x, window_y);
    const float x = point.x + 0.5f * entry->layout_width;
    const float y = 0.5f * entry->layout_height - point.y;
    const int line = std::clamp(safe_sint32(y / input->text.shape->line_height), 0, places.back().line);

    size_t record = places.size() - 1;
    for (size_t i = 0; i + 1 < places.size(); ++i) {
        if (places[i].line < line) continue;
        if (places[i + 1].line != line || x < 0.5f * (places[i].x + places[i + 1].x)) { record = i; break; }
    }
    const size_t length = CharacterCount(GetVar(focus.var, focus.key));
    focus.caret = std::clamp(record, focus.prefix, focus.prefix + length) - focus.prefix;
}

void UI_Manager::SetMouseEnabled(bool enabled)
{
    mouse_enabled = enabled;
    if (!enabled) press = {};
}

bool UI_Manager::WantCaptureMouse(float window_x, float window_y) const
{
    if (!mouse_enabled) return false;
    return press.on_ui || focus.node || HitAt(window_x, window_y).node;
}

bool UI_Manager::WantCaptureKeyboard() const
{
    return keyboard_captured;
}

void UI_Manager::TypeIntoFocused(const std::vector<InputEvent>& events)
{
    if (focus.node && !IsNodeShown(focus.node)) focus.node = {};
    if (!focus.node) return;

    for (const InputEvent& event : events) {
        const bool typed = event.sdl.type == SDL_EVENT_TEXT_INPUT;
        if (!typed && event.sdl.type != SDL_EVENT_KEY_DOWN) continue;
        focus.blink_start = SDL_GetTicks();
        std::string value = GetVar(focus.var, focus.key);
        focus.caret = std::min(focus.caret, CharacterCount(value));
        if (typed) {
            value.insert(ByteOffset(value, focus.caret), event.text);
            focus.caret += CharacterCount(event.text);
        } else switch (event.sdl.key.scancode) {
            case SDL_SCANCODE_RETURN:    focus.node = {}; return;
            case SDL_SCANCODE_BACKSPACE: if (focus.caret > 0) EraseCharacter(value, --focus.caret); break;
            case SDL_SCANCODE_DELETE:    EraseCharacter(value, focus.caret); break;
            case SDL_SCANCODE_LEFT:      if (focus.caret > 0) --focus.caret; break;
            case SDL_SCANCODE_RIGHT:     if (focus.caret < CharacterCount(value)) ++focus.caret; break;
            case SDL_SCANCODE_HOME:      focus.caret = 0; break;
            case SDL_SCANCODE_END:       focus.caret = CharacterCount(value); break;
            default: break;
        }
        SetVar(focus.var, focus.key, value);
    }
}

void UI_Manager::ScrollByWheel(glm::vec2 turn, glm::vec2 point)
{
    constexpr float kAverageSamples     = 30.0f;
    constexpr float kTargetHoldMs       = 700.0f;
    constexpr float kTargetHoldDistance = 6.0f;
    constexpr float kStepX              = 26.0f;
    constexpr float kStepY              = 64.0f;
    constexpr float kStepShareLimit     = 0.67f;

    wheel.average += (glm::abs(turn) - wheel.average) / kAverageSamples;
    if (!mouse_enabled || (turn.x == 0.0f && turn.y == 0.0f)) return;

    const uint64_t now = SDL_GetTicks();
    if (wheel.target && (now >= wheel.release || glm::distance(point, wheel.point) > kTargetHoldDistance ||
                         !IsNodeShown(wheel.target) || !ScrollViewOf(wheel.target)))
        wheel.target = {};

    UINodeIndex target = wheel.target;
    if (!target) {
        UINodeIndex target_x, target_y;
        UINodeIndex start = HitAt(point.x, point.y).node;
        if (const UIScrollbarData* scrollbar = start ? std::get_if<UIScrollbarData>(&nodes[start.value].kind) : nullptr)
            if (IsNodeShown(scrollbar->target)) start = scrollbar->target;
        for (UINodeIndex node = start; node; node = nodes[node.value].parent) {
            const UIScrollView* view = ScrollViewOf(node);
            if (!view) continue;
            if (!target_x && turn.x != 0.0f && view->range_x > 0.0f) target_x = node;
            if (!target_y && turn.y != 0.0f && view->range_y > 0.0f) target_y = node;
        }
        if (target_x && target_y) target = wheel.average.x > wheel.average.y ? target_x : target_y;
        else                      target = target_x ? target_x : target_y;
    }
    UIScrollView* view = target ? ScrollViewOf(target) : nullptr;
    if (!view) return;

    bool scroll_x = turn.x != 0.0f && view->range_x > 0.0f;
    bool scroll_y = turn.y != 0.0f && view->range_y > 0.0f;
    if (scroll_x && scroll_y) {
        if (wheel.average.x > wheel.average.y) scroll_y = false;
        else                                   scroll_x = false;
    }
    if (!scroll_x && !scroll_y) return;

    const UIContentBox content = nodes[target.value].ContentBox();
    if (scroll_x) {
        const float step = std::trunc(std::min(kStepX, kStepShareLimit * (content.right - content.left)));
        view->scroll_x = std::clamp(view->scroll_x + turn.x * step, 0.0f, view->range_x);
    }
    if (scroll_y) {
        const float step = std::trunc(std::min(kStepY, kStepShareLimit * (content.bottom - content.top)));
        view->scroll_y = std::clamp(view->scroll_y - turn.y * step, 0.0f, view->range_y);
    }
    emit_needed = true;

    if (target != wheel.target) {
        wheel.target  = target;
        wheel.point   = point;
        wheel.release = now;
    }
    const float    turn_size = std::min(std::abs(scroll_x ? turn.x : turn.y), 1.0f);
    const uint64_t remaining = wheel.release > now ? wheel.release - now : 0;
    wheel.release = now + std::min<uint64_t>(remaining + safe_f_u32(std::round(turn_size * kTargetHoldMs)),
                                                    safe_f_u32(kTargetHoldMs));
}

UIScrollView* UI_Manager::DraggableView(UINodeIndex bar, UIThumbPlace& place)
{
    if (!IsNodeShown(bar)) return nullptr;
    const UINode& entry = nodes[bar.value];
    const UIScrollbarData* scrollbar = std::get_if<UIScrollbarData>(&entry.kind);
    assert(scrollbar);
    if (glm::determinant(glm::mat2(entry.local)) == 0.0f || !IsNodeShown(scrollbar->target)) return nullptr;
    UIScrollView* view = ScrollViewOf(scrollbar->target);
    place = ThumbPlaceOf(entry, *scrollbar);
    return view && place.range > 0.0f && place.thumb_length < place.track_length ? view : nullptr;
}

glm::vec2 UI_Manager::LayoutPoint(UINodeIndex node, float window_x, float window_y) const
{
    const UINode& entry = nodes[node.value];
    const glm::vec2 point = NodePoint(node, window_x, window_y);
    return glm::vec2(entry.layout_left + 0.5f * entry.layout_width  + point.x,
                     entry.layout_top  + 0.5f * entry.layout_height - point.y);
}

void UI_Manager::DragScrollbar(float window_x, float window_y)
{
    constexpr uint64_t kPageRepeatRateMs = 50;

    if (!press.drag.bar) return;
    UIThumbPlace place;
    UIScrollView* view = DraggableView(press.drag.bar, place);
    if (!view) { press.drag = {}; return; }
    const float point = Along(LayoutPoint(press.drag.bar, window_x, window_y), place.axis);

    if (const UIThumbGrab* grab = std::get_if<UIThumbGrab>(&press.drag.mode)) {
        const float share = (point - grab->offset - place.track_begin) / (place.track_length - place.thumb_length);
        SetScroll(*view, place, std::clamp(share, 0.0f, 1.0f) * place.range);
    } else {
        UIPageRepeat* repeat = std::get_if<UIPageRepeat>(&press.drag.mode);
        assert(repeat);
        const uint64_t now = SDL_GetTicks();
        if (now < repeat->next_ms || PageDirection(place, point) != repeat->direction) return;
        repeat->next_ms = now + kPageRepeatRateMs;
        SetScroll(*view, place, AxisScroll(*view, place.axis) + repeat->direction * place.page);
    }
}

void UI_Manager::SetScroll(UIScrollView& view, const UIThumbPlace& place, float scroll)
{
    float& current = AxisScroll(view, place.axis);
    const float clamped = std::clamp(scroll, 0.0f, place.range);
    if (clamped == current) return;
    current     = clamped;
    emit_needed = true;
}

void UI_Manager::UpdateScrollbars(float window_x, float window_y)
{
    DragScrollbar(window_x, window_y);

    UINodeIndex       hovered;
    const UINodeIndex under_cursor = mouse_enabled ? HitAt(window_x, window_y).node : UINodeIndex{};
    if (const UIScrollbarData* scrollbar = under_cursor ? std::get_if<UIScrollbarData>(&nodes[under_cursor.value].kind) : nullptr) {
        const UIThumbPlace place = ThumbPlaceOf(nodes[under_cursor.value], *scrollbar);
        UIContentBox thumb = nodes[under_cursor.value].ContentBox();
        const float thumb_end = place.thumb_begin + place.thumb_length;
        if (scrollbar->axis == UIAxis::Y) { thumb.top  = place.thumb_begin; thumb.bottom = thumb_end; }
        else                              { thumb.left = place.thumb_begin; thumb.right  = thumb_end; }
        const glm::vec2 point = LayoutPoint(under_cursor, window_x, window_y);
        if (place.thumb_length < place.track_length && thumb.Contains(point.x, point.y)) hovered = under_cursor;
    }
    const UINodeIndex grabbed = std::holds_alternative<UIThumbGrab>(press.drag.mode) ? press.drag.bar : UINodeIndex{};
    for (size_t index = 0; index < nodes.size(); ++index) {
        UIScrollbarData* scrollbar = std::get_if<UIScrollbarData>(&nodes[index].kind);
        if (!scrollbar) continue;
        const UINodeIndex bar{ safe_u32(index) };
        const UIThumbState state = bar == grabbed ? UIThumbState::Grabbed
                                 : bar == hovered ? UIThumbState::Hovered : UIThumbState::Idle;
        if (state == scrollbar->thumb_state) continue;
        const std::string& previous = scrollbar->ThumbMaterial();
        scrollbar->thumb_state = state;
        if (nodes[index].has_entity && scrollbar->HasThumb() && scrollbar->ThumbMaterial() != previous)
            material_changes.push_back({ scrollbar->thumb_entity, scrollbar->ThumbMaterial() });
    }
}

void UI_Manager::ExecuteClicks()
{
    std::vector<UIClick> clicks;
    clicks.swap(pending_clicks);
    for (const UIClick& click : clicks) {
        const auto instruction = click_instructions.find(click.id);
        if (instruction == click_instructions.end()) continue;
        // Копия: функтор может загрузить сцену, а Reset очищает реестр вместе с исполняемым функтором.
        const UIClickFunc click_handler = instruction->second;
        click_handler(click.instance);
    }
}

UIHit UI_Manager::HitAt(float window_x, float window_y) const
{
    UIHit hit;
    if (root) FindHit(root, {}, window_x, window_y, hit);
    return hit;
}

void UI_Manager::FindHit(UINodeIndex node, UINodeIndex clickable_ancestor, float window_x, float window_y, UIHit& hit) const
{
    if (!IsNodeShown(node)) return;
    const UINode& entry = nodes[node.value];
    const bool takes_click = click_instructions.contains(entry.id) || std::holds_alternative<UIInputData>(entry.kind);
    const bool visible     = entry.HasRenderable() || std::holds_alternative<UIScrollbarData>(entry.kind);
    const UINodeIndex nearest_clickable = takes_click ? node : clickable_ancestor;

    if (entry.ndc_z < hit.z && (((visible || takes_click) && NodeContains(node, window_x, window_y)) ||
                                (entry.Scrolls() && InsideClippers(node, window_x, window_y) &&
                                 entry.ContentBox().Contains(window_x, window_y))))
        hit = UIHit{ entry.ndc_z, node, nearest_clickable };
    for (UINodeIndex child : entry.children)
        FindHit(child, nearest_clickable, window_x, window_y, hit);
}

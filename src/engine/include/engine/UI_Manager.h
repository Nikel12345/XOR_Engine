#pragma once
#include <charconv>
#include <concepts>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>
#include <glm/glm.hpp>
#include "Aliases.h"
#include "ComponentStorage.h"
#include "ResourceId.h"
#include "ResourceRegistry.h"
#include "ResourceTags.h"
#include "UI_Document.h"
#include "UI_Index.h"
#include "UI_Interaction.h"
#include "UI_Node.h"
#include "UI_Style.h"

class EngineContext;
class FontManager;
class InputManager;
class ObjectManager;
struct SceneData;
struct YGNode;
struct YGConfig;
struct UIClipArea;
struct UIHit;
struct InputEvent;

struct UITextBinding  { UINodeIndex node; };
struct UIStyleBinding { UINodeIndex node; };
struct UICountBinding { UILoopIndex loop; };

using UIBindingTarget = std::variant<UITextBinding, UIStyleBinding, UICountBinding>;

struct UIBinding {
    UIBindingTarget target;
    UIElementIndex  element;
    UIVarKey        instance;
    bool            queued = false;
};

struct UIVarElement {
    std::string                 value;
    bool                        assigned = false;
    std::vector<UIBindingIndex> bindings;
};

enum class UIVarFlag : uint32_t {
    None    = 0,
    // Настройка игрока: значение без индексов пишется в файл настроек и в следующем запуске заменяет умолчание.
    Setting = 1u << 0,
};

constexpr UIVarFlag operator|(UIVarFlag a, UIVarFlag b)
{
    return static_cast<UIVarFlag>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
constexpr UIVarFlag& operator|=(UIVarFlag& a, UIVarFlag b) { a = a | b; return a; }

constexpr bool HasFlag(UIVarFlag flags, UIVarFlag f)
{
    return (static_cast<uint32_t>(flags) & static_cast<uint32_t>(f)) != 0;
}

struct UIVar {
    std::string                      default_value;
    std::map<UIVarKey, UIVarElement> elements;
    bool                             in_document     = false;
    bool                             created_by_code = false;
    ResourceTag                      tags            = ResourceTag::None;
    UIVarFlag                        flags           = UIVarFlag::None;
};

struct UIVarCell { std::string name; std::unique_ptr<UIVar> object; };
using UIVarRegistry = ResourceRegistry<UIVarCell, UIVarId>;

struct UILoopInstance {
    std::vector<UISlot> slots;
};

struct UILoop {
    UIElementIndex              element;
    UINodeIndex                 parent;
    UIVarKey                    outer;
    uint32_t                    count = 0;
    bool                        parked = false;
    std::vector<UILoopInstance> instances;
};

struct UIThumbGrab {
    float offset = 0.0f;
};

struct UIPageRepeat {
    float    direction = 0.0f;
    uint64_t next_ms = 0;
};

struct UIScrollbarDrag {
    UINodeIndex                             bar;
    std::variant<UIThumbGrab, UIPageRepeat> mode;
};

struct UIPress {
    UINodeIndex     node;
    bool            on_ui = false;
    UIScrollbarDrag drag;
};

struct UIFocus {
    UINodeIndex node;
    UIVarId     var;
    UIVarKey    key;
    size_t      prefix = 0;
    size_t      caret = 0;
    UINodeIndex caret_node;
    uint64_t    blink_start = 0;
};

struct UIWheel {
    UINodeIndex target;
    glm::vec2   point{ 0.0f };
    uint64_t    release = 0;
    glm::vec2   average{ 0.0f };
};

struct UIMaterialChange {
    Entity      entity = 0;
    std::string material;
};

class UI_Manager {
public:
    UI_Manager();
    ~UI_Manager();

    bool Load(const FontManager* font_manager, const std::string& path);
    bool Save(const FontManager* font_manager, const std::string& path);
    bool HasUnsavedChanges() const { return unsaved_edits > 0; }
    void Reset();

    UIVarId InternVar(const std::string& name);
    UIVarId InternVar(const std::string& name, std::string_view default_value, ResourceTag tags = ResourceTag::None,
                      UIVarFlag flags = UIVarFlag::None);
    UIVarId VarIdOf(std::string_view name) const { return variables.Find(name); }
    void    SetVar(UIVarId var, const UIVarKey& key, std::string_view value);
    void    SetVar(UIVarId var, std::string_view value) { SetVar(var, UIVarKey{}, value); }
    std::string GetVar(UIVarId var, const UIVarKey& key = {}) const;
    template <class Number> requires std::integral<Number> || std::floating_point<Number>
    void    SetVar(UIVarId var, const UIVarKey& key, Number value)
    {
        char buffer[32];
        const std::to_chars_result result = std::to_chars(buffer, buffer + sizeof(buffer), value);
        SetVar(var, key, std::string_view(buffer, result.ptr));
    }
    template <class Number> requires std::integral<Number> || std::floating_point<Number>
    void    SetVar(UIVarId var, Number value) { SetVar(var, UIVarKey{}, value); }
    void    OnClick(const std::string& node_id, UIClickFunc fn);
    void    ReportVarsWithoutCode() const;
    // Звать до того, как код заведёт настройки: InternVar с Setting берёт значение из прочитанного файла.
    void    LoadSettings(const std::string& path);
    // Пишет файл, только если значение настройки разошлось с ним.
    void    SaveSettings();

    void HandleInput(InputManager* input_manager, bool editor_has_mouse);
    void ExecuteClicks();
    void SetMouseEnabled(bool enabled);
    bool WantCaptureMouse(float window_x, float window_y) const;
    bool WantCaptureKeyboard() const;

    void ApplyDirtyBindings(const FontManager* font_manager, std::mutex& structure_mutex);
    void Emit(EngineContext* ctx, float screen_width, float screen_height);

    UINodeIndex   RootNode() const;
    UINodeIndex   FindNode(std::string_view id, const UIVarKey& instance = {}) const;
    const UINode* GetNode(UINodeIndex node) const;
    bool          NodeContains(UINodeIndex node, float window_x, float window_y) const;
    std::string   NodeLabel(UINodeIndex node) const;

    void EditNodeStyle(UINodeIndex node, const UIStyle& style);
    void EditNodeMaterial(UINodeIndex node, const std::string& material);
    void NudgeNode(UINodeIndex node, float delta_x, float delta_y, float delta_z);
    void SetNodeTransform(UINodeIndex node, const float matrix[16]);

private:
    void Clear();
    UINodeIndex MakeNode(UINodeIndex parent);
    void SetNodeStyle(UINodeIndex node, const UIStyle& style);
    void SetNodeMaterial(UINodeIndex node, const std::string& material);
    void AppendSlotNodes(const std::vector<UISlot>& slots, std::vector<UINodeIndex>& out) const;

    std::optional<std::string> PartValue(const UITemplatePart& part, const UIVarKey& instance) const;
    void                QueueBindings(const UIVarElement& element);
    std::vector<UISlot> BuildItems(UIElementIndex element, UINodeIndex parent, const UIVarKey& instance, const FontManager* font_manager);
    void                BuildInstances(UILoopIndex loop, uint32_t count, const FontManager* font_manager);
    bool                ReadLoopCount(UILoopIndex loop, uint32_t& count) const;
    void                UpdateParking(UILoopIndex loop);
    void                AddBinding(UIBinding binding);
    void                ResolveScrollbarTargets();

    bool            LoadSource(const FontManager* font_manager, const std::string& path, const std::string& source);
    UIElementStyle* EditableStyle(UINodeIndex node);
    void            SetEdit(UIElementStyle& style, UIProperty property, std::string value, const std::string& file_value);

    bool IsNodeShown(UINodeIndex node) const;
    glm::vec2 NodePoint(UINodeIndex node, float window_x, float window_y) const;
    bool InsideClippers(UINodeIndex node, float window_x, float window_y) const;
    UIHit HitAt(float window_x, float window_y) const;
    void PressAt(float window_x, float window_y, bool shift);
    void FindHit(UINodeIndex node, UINodeIndex clickable_ancestor, float window_x, float window_y, UIHit& hit) const;
    void TypeIntoFocused(const std::vector<InputEvent>& events);

    UIScrollView*       ScrollViewOf(UINodeIndex node);
    const UIScrollView* ScrollViewOf(UINodeIndex node) const;
    void                ScrollByWheel(glm::vec2 turn, glm::vec2 point);
    UIThumbPlace        ThumbPlaceOf(const UINode& entry, const UIScrollbarData& scrollbar) const;
    UIScrollView*       DraggableView(UINodeIndex bar, UIThumbPlace& place);
    glm::vec2           LayoutPoint(UINodeIndex node, float window_x, float window_y) const;
    void                DragScrollbar(float window_x, float window_y);
    void                UpdateScrollbars(float window_x, float window_y);
    void                SetScroll(UIScrollView& view, const UIThumbPlace& place, float scroll);

    void DeleteCreatedEntities(EngineContext* ctx, const SceneName& scene_name);
    void EmitNode(EngineContext* ctx, ObjectManager* object_manager, SceneData* scene, const SceneName& scene_name,
                  UINodeIndex node, float parent_x, float parent_y, bool parent_shown, float screen_width, float screen_height,
                  const UIClipArea* clip, int& order, uint32_t& clip_count, bool create_entities);
    void EmitThumbs(EngineContext* ctx, ObjectManager* object_manager, SceneData* scene, const SceneName& scene_name,
                    bool create_entities);
    void EmitCaret(EngineContext* ctx, ObjectManager* object_manager, SceneData* scene, const SceneName& scene_name,
                   bool tree_emitted, bool create_entities);

    YGConfig*          yoga_config = nullptr;
    std::vector<UINode> nodes;
    std::vector<Entity> created_entities;
    std::vector<UIMaterialChange> material_changes;
    UINodeIndex         root;
    float               last_screen_width = -1.0f, last_screen_height = -1.0f;
    bool                emit_needed = true;
    bool                recreate_needed = true;

    UIVarRegistry               variables;
    std::vector<UIElement>      elements;
    std::vector<UILoop>         loops;
    std::vector<UIBinding>      bindings;
    std::vector<UIBindingIndex> dirty_bindings;
    std::string                 document_path;
    std::string                 document_source;
    std::vector<UIVarUse>       document_var_uses;
    uint32_t                    unsaved_edits = 0;
    // mutable: пишет и константный FindNode.
    mutable std::set<std::string> reported_names;
    std::string                        settings_path;
    // Содержимое файла настроек. Строки, которые в этом запуске никто не завёл, пишутся обратно как есть.
    std::map<std::string, std::string> saved_settings;

    std::unordered_map<std::string, UIClickFunc> click_instructions;
    std::vector<UIClick>                         pending_clicks;
    bool                                         mouse_enabled = true;
    UIPress                                      press;
    UIFocus                                      focus;
    bool                                         keyboard_captured = false;
    UIWheel                                      wheel;

    std::vector<UIScrollView>                    scroll_views;
};

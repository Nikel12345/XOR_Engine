#pragma once
#include <string>
#include "ComponentStorage.h"
#include "ResourceTags.h"
#include "ShaderTypes.h"
#include "UI_Index.h"

namespace ui {

enum class SelKind { None, Entity, Camera, Material, Texture, Model, LodChain, Shader, Compute, Pass,
                     Vsd, Fsd, Csd,
                     UINode,
                     Count };

struct Selection {
    SelKind     kind    = SelKind::None;
    Entity      entity  = kNoEntity;
    int         index   = -1;
    std::string name;
    std::string pending_name;   // имя из отправленной правки; её могут отклонить
    UINodeIndex ui_node;
};

extern Selection   g_sel;
extern bool        g_show_internal;
extern std::string g_gizmo_component;

template <class Cell>
bool ShownInLists(const Cell& cell) {
    return cell.object && (g_show_internal || !HasTag(cell.object->tags, ResourceTag::System));
}

constexpr float kPanelBgAlpha = 0.0f;

}

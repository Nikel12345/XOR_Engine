#pragma once
#include <string>
#include "ComponentStorage.h"
#include "ShaderTypes.h"
#include "UI_Index.h"

namespace ui {

enum class SelKind { None, Entity, Camera, Material, Texture, Model, LodChain, Shader, Compute,
                     Vsd, Fsd, Csd,
                     Pass,
                     UINode };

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

constexpr float kPanelBgAlpha = 0.0f;

}

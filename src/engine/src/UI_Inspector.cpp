#include "PCH.h"
#include "BaseComponents.h"
#include "UI_ImGui.h"
#include "UI_Internal.h"
#include "UI_Widgets.h"
#include "imgui_internal.h"
#include "EngineContext.h"
#include "InputManager.h"
#include "InputCommands.h"
#include "ObjectManager.h"
#include "CameraManager.h"
#include "BufferManager.h"
#include "TextureManager.h"
#include "MaterialManager.h"
#include "ModelManager.h"
#include "ShaderManager.h"
#include "BatchBuilder.h"
#include "ParamsSpec.h"
#include "ComponentSerializer.h"
#include "UI_ComponentEditor.h"
#include "PassManager.h"
#include "DefaultRenderPassSet.h"
#include "UI_Manager.h"
#include "ImGuizmo.h"
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cstring>
#include <mutex>
#include <atomic>
#include <filesystem>

#include <SDL3/SDL_dialog.h>

using namespace ui;

namespace {
    ImGuizmo::OPERATION g_gizmo_op   = ImGuizmo::TRANSLATE;
    ImGuizmo::MODE      g_gizmo_mode = ImGuizmo::WORLD;

    // Камера UI-узла стоит точно напротив его центра, и кольца X и Y видны ребром: ухватить их
    // нельзя. Поэтому у узла только плоские операции.
    ImGuizmo::OPERATION UINodeGizmoOp(ImGuizmo::OPERATION op)
    {
        switch (op) {
        case ImGuizmo::ROTATE: return ImGuizmo::ROTATE_Z;
        case ImGuizmo::SCALE:  return ImGuizmo::SCALE_X  | ImGuizmo::SCALE_Y;
        case ImGuizmo::SCALEU: return ImGuizmo::SCALE_XU | ImGuizmo::SCALE_YU;
        default:               return ImGuizmo::TRANSLATE_X | ImGuizmo::TRANSLATE_Y;
        }
    }

    // Команда доходит до sim-потока не раньше следующего кадра, а драг прибавляет приращение к тому,
    // что видит в этом кадре: со стилем, заново прочитанным из узла, шаги драга терялись бы. Поэтому
    // пока поле держат (и кадр после правки) инспектор правит свою копию.
    void InspectUINodeStyle(EngineContext* ctx, UI_Manager* ui_manager, UINodeIndex n)
    {
        static UINodeIndex edited_node;
        static UIStyle       edited;
        const UINode* node = ui_manager->GetNode(n);
        if (!node) return;
        UIStyle style = edited_node == n ? edited : node->style;

        const float layout_w = node->emitted ? node->layout_width  : 0.0f;
        const float layout_h = node->emitted ? node->layout_height : 0.0f;

        // Значение связанного свойства решает переменная: литерал из инспектора оборвал бы связь.
        const uint32_t bound = node->bound_properties;
        auto bits = [](auto... properties) { return (UIPropertyBit(properties) | ...); };
        auto begin_locked = [bound](uint32_t property_bits) { ImGui::BeginDisabled((bound & property_bits) != 0); };

        bool changed = false, active = false;
        auto track = [&](bool edited_now) { changed |= edited_now; active |= ImGui::IsItemActive(); };
        auto enum_combo = [&](const char* label, auto& value, const char* const* names, int count, UIProperty property) {
            begin_locked(bits(property));
            int index = static_cast<int>(value);
            if (ImGui::Combo(label, &index, names, count)) {
                value = static_cast<std::remove_reference_t<decltype(value)>>(index);
                changed = true;
            }
            ImGui::EndDisabled();
        };

        // Колонка считается по этому списку: строка размера с подписью не из него выбьется из колонки.
        static const char* const kSizeLabels[] = { "Width", "Height", "Min width", "Max width", "Min height", "Max height" };
        float widest_label = 0.0f;
        for (const char* label : kSizeLabels) widest_label = std::max(widest_label, ImGui::CalcTextSize(label).x);
        const float box_column = ImGui::GetCursorPosX() + widest_label + ImGui::GetStyle().ItemSpacing.x;
        auto begin_size_row = [&](const char* label) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::SameLine(box_column);
            const float box_width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            ImGui::SetNextItemWidth(box_width);
            return box_width;
        };

        static const char* kSizeModes[] = { "Auto", "Points", "Percent", "Grow" };
        auto size_row = [&](const char* label, UISize& mode, float& value, float layout_px, UIProperty property) {
            begin_locked(bits(property));
            ImGui::PushID(label);
            const float box_width = begin_size_row(label);
            int index = static_cast<int>(mode);
            if (ImGui::Combo("##mode", &index, kSizeModes, IM_ARRAYSIZE(kSizeModes))) {
                mode  = static_cast<UISize>(index);
                // Points стартует с текущего размера, чтобы узел не прыгнул.
                value = mode == UISize::Points ? layout_px : mode == UISize::Percent ? 100.0f : 1.0f;
                changed = true;
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(box_width);
            if (mode == UISize::Auto) {
                float shown = layout_px;   // размер считает раскладка, править нечего
                ImGui::BeginDisabled();
                ImGui::DragFloat("##value", &shown, 1.0f, 0.0f, 0.0f, "%.0f px");
                ImGui::EndDisabled();
            }
            else
                track(ImGui::DragFloat("##value", &value, mode == UISize::Grow ? 0.01f : 1.0f, 0.0f, FLT_MAX,
                                       mode == UISize::Points ? "%.0f px" : mode == UISize::Percent ? "%.1f %%" : "%.2f"));
            ImGui::PopID();
            ImGui::EndDisabled();
        };

        static const char* kLimitModes[] = { "None", "Points", "Percent" };
        auto limit_row = [&](const char* label, UILimit& mode, float& value, float layout_px, UIProperty property) {
            begin_locked(bits(property));
            ImGui::PushID(label);
            const float box_width = begin_size_row(label);
            int index = static_cast<int>(mode);
            if (ImGui::Combo("##mode", &index, kLimitModes, IM_ARRAYSIZE(kLimitModes))) {
                mode  = static_cast<UILimit>(index);
                value = mode == UILimit::Points ? layout_px : mode == UILimit::Percent ? 100.0f : 0.0f;
                changed = true;
            }
            if (mode != UILimit::None) {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(box_width);
                track(ImGui::DragFloat("##value", &value, 1.0f, 0.0f, FLT_MAX, mode == UILimit::Points ? "%.0f px" : "%.1f %%"));
            }
            ImGui::PopID();
            ImGui::EndDisabled();
        };

        // Границы 0..0 ImGui понимает как «без ограничений»: внешний отступ бывает отрицательным.
        auto edges_row = [&](const char* label, UIEdges& edges, bool non_negative, uint32_t property_bits) {
            begin_locked(property_bits);
            float values[4] = { edges.top, edges.right, edges.bottom, edges.left };
            if (ImGui::DragFloat4(label, values, 0.5f, 0.0f, non_negative ? FLT_MAX : 0.0f, "%.0f")) {
                edges = { values[0], values[1], values[2], values[3] };
                changed = true;
            }
            active |= ImGui::IsItemActive();
            ImGui::EndDisabled();
        };

        static const char* kDisplay[] = { "Flex", "None" };
        enum_combo("Display", style.display, kDisplay, IM_ARRAYSIZE(kDisplay), UIProperty::Display);
        ImGui::Text("Layout size: %.0f x %.0f px", layout_w, layout_h);
        size_row("Width",  style.width_mode,  style.width,  layout_w, UIProperty::Width);
        size_row("Height", style.height_mode, style.height, layout_h, UIProperty::Height);
        const bool has_limit = style.min_width_mode  != UILimit::None || style.max_width_mode  != UILimit::None ||
                               style.min_height_mode != UILimit::None || style.max_height_mode != UILimit::None;
        ImGui::PushID(safe_u32t_i(n.value));
        if (has_limit) ImGui::SetNextItemOpen(true, ImGuiCond_Once);
        if (ImGui::TreeNodeEx("Min / max size", ImGuiTreeNodeFlags_NoTreePushOnOpen)) {
            limit_row("Min width",  style.min_width_mode,  style.min_width,  layout_w, UIProperty::MinWidth);
            limit_row("Max width",  style.max_width_mode,  style.max_width,  layout_w, UIProperty::MaxWidth);
            limit_row("Min height", style.min_height_mode, style.min_height, layout_h, UIProperty::MinHeight);
            limit_row("Max height", style.max_height_mode, style.max_height, layout_h, UIProperty::MaxHeight);
        }
        ImGui::PopID();
        begin_locked(bits(UIProperty::FlexGrow));
        track(ImGui::DragFloat("Grow",   &style.grow,   0.01f, 0.0f, FLT_MAX, "%.2f"));
        ImGui::EndDisabled();
        begin_locked(bits(UIProperty::FlexShrink));
        track(ImGui::DragFloat("Shrink", &style.shrink, 0.01f, 0.0f, FLT_MAX, "%.2f"));
        ImGui::EndDisabled();
        edges_row("Margin T R B L", style.margin, false,
                  bits(UIProperty::MarginTop, UIProperty::MarginRight, UIProperty::MarginBottom, UIProperty::MarginLeft));
        if (!node->TextData()) {
            edges_row("Padding T R B L", style.padding, true,
                      bits(UIProperty::PaddingTop, UIProperty::PaddingRight, UIProperty::PaddingBottom, UIProperty::PaddingLeft));
            begin_locked(bits(UIProperty::Gap));
            track(ImGui::DragFloat("Gap",     &style.gap,     0.5f, 0.0f, FLT_MAX, "%.0f px"));
            ImGui::EndDisabled();
            static const char* kDirs[]    = { "Row", "Column" };
            static const char* kJustify[] = { "Start", "Center", "End", "SpaceBetween" };
            static const char* kAlign[]   = { "Start", "Center", "End", "Stretch" };
            enum_combo("Direction", style.direction, kDirs,    IM_ARRAYSIZE(kDirs),    UIProperty::FlexDirection);
            enum_combo("Justify",   style.justify,   kJustify, IM_ARRAYSIZE(kJustify), UIProperty::JustifyContent);
            enum_combo("Align",     style.align,     kAlign,   IM_ARRAYSIZE(kAlign),   UIProperty::AlignItems);
            static const char* kOverflow[] = { "Visible", "Hidden", "Scroll", "Auto" };
            enum_combo("Overflow X", style.overflow_x, kOverflow, IM_ARRAYSIZE(kOverflow), UIProperty::OverflowX);
            enum_combo("Overflow Y", style.overflow_y, kOverflow, IM_ARRAYSIZE(kOverflow), UIProperty::OverflowY);
        }

        if (changed)
            cmd::Push<CommandId::SetUINodeStyle>(ctx->GetInputManager(), n, style);
        edited_node = (active || changed) ? n : UINodeIndex{};
        edited      = style;
    }

    // Текущий материал читается из Renderable энтити узла, а не из имени в узле: имя — std::string,
    // и sim-поток, переписывая его, может освободить буфер под читающим UI-потоком.
    void InspectUINodeMaterial(EngineContext* ctx, UI_Manager* ui_manager, UINodeIndex n)
    {
        MaterialManager* mm = ctx->GetMaterialManager();
        ObjectManager*   om = ctx->GetObjectManager();
        SceneData*    scene = om->GetActiveScene();
        const UINode* node = ui_manager->GetNode(n);
        if (!node) return;
        std::string current;
        if (scene && node->has_entity && om->Has<Renderable>(scene, node->entity)) {
            SoAElement<Renderable> rend = om->GetComponent<Renderable>(scene, node->entity);
            const std::vector<MaterialSlot>& parts = rend.container().materials[rend.i()];
            if (!parts.empty()) current = mm->MaterialNameOf(parts[0].per_lod[0]);
        }

        ImGui::BeginDisabled((node->bound_properties & UIPropertyBit(UIProperty::Material)) != 0);
        if (ImGui::BeginCombo("Material", current.empty() ? "(none)" : current.c_str())) {
            if (!node->TextData() && ImGui::Selectable("(none)", current.empty()))
                cmd::Push<CommandId::SetUINodeMaterial>(ctx->GetInputManager(), n, std::string{});
            const MaterialRegistry& mreg = mm->Materials();
            for (int32_t mi = 0; mi < mreg.Count(); ++mi) {
                const MaterialCell& mc = mreg.At(mi);
                if (!ShownInLists(mc)) continue;
                if (ImGui::Selectable(mc.name.c_str(), mc.name == current))
                    cmd::Push<CommandId::SetUINodeMaterial>(ctx->GetInputManager(), n, mc.name);
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
    }

    glm::mat4 ReadPositionsMatrix(const Positions& P, size_t i)
    {
        glm::mat4 m;
        m[0] = glm::vec4(P.scale_x[i], P.rot_xy[i],  P.rot_xz[i],  P.last_row_x[i]);
        m[1] = glm::vec4(P.rot_yx[i],  P.scale_y[i], P.rot_yz[i],  P.last_row_y[i]);
        m[2] = glm::vec4(P.rot_zx[i],  P.rot_zy[i],  P.scale_z[i], P.last_row_z[i]);
        m[3] = glm::vec4(P.x[i],       P.y[i],       P.z[i],       P.last_row_w[i]);
        return m;
    }

    const char* ConvName(ChannelConvention c)
    {
        switch (c) {
        case ChannelConvention::AsIs:              return "AsIs";
        case ChannelConvention::SmoothnessInGreen: return "SmoothnessInGreen";
        case ChannelConvention::DepthInAlpha:      return "DepthInAlpha";
        default:                                   return "AsIs";
        }
    }

    const char* AnchorName(AnchorShift a)
    {
        switch (a) {
        case AnchorShift::Keep:   return "Keep";
        case AnchorShift::Center: return "Center";
        case AnchorShift::LBB:    return "LBB";
        case AnchorShift::RBB:    return "RBB";
        case AnchorShift::LTB:    return "LTB";
        case AnchorShift::RTB:    return "RTB";
        case AnchorShift::LBF:    return "LBF";
        case AnchorShift::RBF:    return "RBF";
        case AnchorShift::LTF:    return "LTF";
        case AnchorShift::RTF:    return "RTF";
        default:                  return "Keep";
        }
    }

    void BufferListEditor(const char* label, std::vector<BufferDataName>& list, const std::vector<BufferDataName>& avail);
    void RoleListEditor(std::vector<TextureSlotRole>& list);

    void InspectEntity(EngineContext* ctx, ObjectManager* om, SceneData* scene, Entity e)
    {
        ImGui::Text("Entity %u", static_cast<unsigned>(e));

        if (DangerButton("Delete", ImVec2(120.0f, 0.0f))) {
            ctx->GetInputManager()->PushCommand(CommandId::DeleteEntity,
                reinterpret_cast<const void*>(static_cast<uintptr_t>(e)));
            g_sel = Selection{};
            return;
        }

        // row и find по таблицам сцены — на весь кадр, а удаление и рост сцены на sim их сдвигают
        // (WARNINGS.md, «Панель держит ссылку в живое состояние»).
        auto location_it = scene->entity_location.find(e);
        if (location_it == scene->entity_location.end()) return;
        Archetype& arch = *location_it->second.archetype;
        const size_t row = location_it->second.row;

        auto kids_it = scene->children.find(e);
        if (kids_it != scene->children.end() && !kids_it->second.empty()) {
            ImGui::SeparatorText("Debug colliders");
            for (Entity c : kids_it->second) {
                if (!om->Has<Renderable>(scene, c)) continue;
                SoAElement<Renderable> rend = om->GetComponent<Renderable>(scene, c);
                bool visible = rend.container().visible[rend.i()] != 0;
                char clabel[40]; snprintf(clabel, sizeof(clabel), "visible (collider %u)", static_cast<unsigned>(c));
                if (ImGui::Checkbox(clabel, &visible))
                    cmd::Push<CommandId::HideEntity>(ctx->GetInputManager(),
                        c, "Renderable", "visible", visible ? 1.0 : 0.0);
            }
        }

        DrawEntityComponents(EditTarget{ ctx, e }, arch, row);
    }

    void InspectMaterial(EngineContext* ctx, const std::string& matName, const Material* mat)
    {
        if (!mat) { ImGui::TextUnformatted("Material not found."); return; }

        ShaderManager* sm = ctx->GetShaderManager();
        InputManager*  im = ctx->GetInputManager();

        static char nameBuf[128] = "";
        static std::string nameFor = "\x01";
        if (matName != nameFor) { nameFor = matName; std::snprintf(nameBuf, sizeof nameBuf, "%s", matName.c_str()); }
        ImGui::InputText("Name", nameBuf, sizeof nameBuf);
        ImGui::SameLine();
        const bool nameChanged = nameBuf[0] && (matName != nameBuf)
            && !ctx->GetMaterialManager()->MaterialIdOf(nameBuf);
        {
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            const float  sz = ImGui::GetFrameHeight();
            ImGui::BeginDisabled(!nameChanged);
            const bool apply = ImGui::Button("##rename", ImVec2(sz, sz));
            ImGui::EndDisabled();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImU32 col = ImGui::GetColorU32(nameChanged ? ImGuiCol_Text : ImGuiCol_TextDisabled);
            dl->AddLine({ p0.x + sz*0.24f, p0.y + sz*0.52f }, { p0.x + sz*0.42f, p0.y + sz*0.70f }, col, 2.0f);
            dl->AddLine({ p0.x + sz*0.42f, p0.y + sz*0.70f }, { p0.x + sz*0.78f, p0.y + sz*0.30f }, col, 2.0f);
            if (apply) {
                cmd::Push<CommandId::RenameMaterial>(im, matName, nameBuf);
                g_sel.name = nameBuf;
            }
        }

        ImGui::SeparatorText("Shaders");
        const auto& specs = ParamsSpecRegistry::Materials().All();

        std::vector<std::string> texNames;
        const TextureRegistry& treg = ctx->GetTextureManager()->Textures();
        for (int32_t ti = 0; ti < treg.Count(); ++ti) {
            const TextureCell& c = treg.At(ti);
            if (ShownInLists(c)) texNames.push_back(c.name);
        }
        std::sort(texNames.begin(), texNames.end());

        // Ссылки в материал и программу живут весь блок, а sim перестраивает их посреди кадра
        // (WARNINGS.md, «Панель держит ссылку в живое состояние»).
        // Вариант роли ложится в таблицу UVL каждой программы материала, которая читает эту роль.
        auto full_program_for = [&](TextureSlotRole role) -> std::string {
            for (const SpBinding& other : mat->shader_programs) {
                const ShaderProgram* program = sm->GetShaderProgram(other.sp);
                if (!program || std::ranges::find(program->required_slots, role) == program->required_slots.end()) continue;
                uint32_t blocks = 0;
                for (TextureSlotRole r : program->required_slots) {
                    auto rit = mat->textures.find(r);
                    blocks += (rit == mat->textures.end() || rit->second.empty()) ? 1u : safe_u32(rit->second.size());
                }
                if (blocks >= MAX_UVL_BLOCKS) return sm->ShaderProgramNameOf(other.sp);
            }
            return {};
        };
        for (size_t si = 0; si < mat->shader_programs.size(); ++si) {
            const SpBinding& binding = mat->shader_programs[si];
            const std::string spName = sm->ShaderProgramNameOf(binding.sp);
            ImGui::PushID(safe_size_i(si));

            if (ImGui::SmallButton("x"))
                cmd::Push<CommandId::RemoveMaterialShader>(im, matName, spName);
            ImGui::SameLine();
            ImGui::TextUnformatted(spName.c_str());

            const ShaderProgram* sp = sm->GetShaderProgram(binding.sp);
            if (!sp) MissingRefMark("shader program not found — renders with fallback");

            if (sp) {
                const VariativeRoles cells = CollectVariativeRoles(*mat);
                auto has_cell = [&cells](TextureSlotRole r) {
                    for (uint32_t c = 0; c < cells.count; ++c) if (cells.role[c] == r) return true;
                    return false;
                };

                for (TextureSlotRole role : sp->required_slots) {
                    auto it = mat->textures.find(role);
                    const uint32_t n = (it != mat->textures.end()) ? safe_u32(it->second.size()) : 0u;
                    ImGui::PushID(static_cast<int>(role));

                    // Показанный номер — состояние формы, и кламп нужен каждый кадр: список
                    // могли укоротить кнопкой, командой со стороны или загрузкой сцены.
                    ImGuiStorage* store = ImGui::GetStateStorage();
                    const ImGuiID  vkey = ImGui::GetID("variant_view");
                    uint32_t v = safe_i_u32(store->GetInt(vkey, 0));
                    if (n == 0)      v = 0;
                    else if (v >= n) v = n - 1;

                    ImGui::TextUnformatted(TextureSlotRoleName(role, "Role"));
                    if (n > 1 && !has_cell(role))
                        MissingRefMark("too many variative slots for MAX_VARIATIVE_SLOTS - "
                                       "this one is not switchable, it always shows variant 0");

                    ImGui::SameLine();
                    ImGui::BeginDisabled(v == 0);
                    if (ImGui::ArrowButton("prev", ImGuiDir_Left)) --v;
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::Text("%u", v);
                    ImGui::SameLine();
                    ImGui::BeginDisabled(v + 1 >= n);
                    if (ImGui::ArrowButton("next", ImGuiDir_Right)) ++v;
                    ImGui::EndDisabled();

                    const std::string full_program = full_program_for(role);
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!full_program.empty());
                    if (ImGui::SmallButton("+")) {
                        cmd::Push<CommandId::AddMaterialTextureVariant>(im, matName, static_cast<uint32_t>(role), 0u);
                        v = n;
                    }
                    ImGui::EndDisabled();
                    if (!full_program.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip("UVL table of shader program '%s' is full (MAX_UVL_BLOCKS = %u)",
                            full_program.c_str(), MAX_UVL_BLOCKS);

                    ImGui::SameLine();
                    ImGui::BeginDisabled(v == 0);
                    if (ImGui::SmallButton("x")) {
                        cmd::Push<CommandId::RemoveMaterialTextureVariant>(im, matName, static_cast<uint32_t>(role), v);
                        --v;   // отклик в ЭТОМ же кадре: команда исполнится на sim позже, а кламп
                    }
                    ImGui::EndDisabled();

                    store->SetInt(vkey, safe_u32t_i(v));

                    const TextureId current_id = (v < n) ? it->second[v] : TextureId{};
                    const std::string current = ctx->GetTextureManager()->TextureNameOf(current_id);
                    if (ImGui::BeginCombo("##variant", current.c_str())) {
                        for (const std::string& tn : texNames) {
                            bool is_cur = (tn == current);
                            if (ImGui::Selectable(tn.c_str(), is_cur) && !is_cur)
                                cmd::Push<CommandId::SetMaterialTexture>(im, matName, static_cast<uint32_t>(role), v, tn);
                            if (is_cur) ImGui::SetItemDefaultFocus();
                        }
                        ImGui::EndCombo();
                    }
                    if (current_id && !ctx->GetTextureManager()->GetTextureHandle(current_id))
                        MissingRefMark("texture not found - dummy is used");
                    ImGui::PopID();
                }
            }

            const ParamsSpec* cur = ParamsSpecRegistry::Materials().ByName(binding.params_type);
            const bool unknown_type = !binding.params_type.empty() && !cur;
            if (ImGui::BeginCombo("Params", cur ? cur->name.c_str()
                                                : (unknown_type ? binding.params_type.c_str() : "(none)"))) {
                if (ImGui::Selectable("(none)", binding.params_type.empty()) && !binding.params_type.empty())
                    cmd::Push<CommandId::SetMaterialParamsType>(im, matName, spName, std::string{});
                for (const ParamsSpec& s : specs) {
                    const bool is_cur = (&s == cur);
                    if (ImGui::Selectable(s.name.c_str(), is_cur) && !is_cur)
                        cmd::Push<CommandId::SetMaterialParamsType>(im, matName, spName, s.name);
                    if (is_cur) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            if (unknown_type)
                MissingRefMark("params type is not registered — fields cannot be edited and will NOT be saved");

            if (!binding.params || binding.params->empty()) ImGui::TextDisabled("(no params)");
            else if (!cur)             ImGui::TextDisabled("(%zu bytes, unknown layout)", binding.params->size());
            else if (cur->custom_edit) cur->custom_edit(binding.params->data());
            else                       DrawParamsFields(*cur, *binding.params);

            ImGui::PopID();
            ImGui::Separator();
        }

        if (ImGui::BeginCombo("+ Shader", "(add)")) {
            const ShaderProgramRegistry& spreg = sm->ShaderPrograms();
            for (int32_t i = 0; i < spreg.Count(); ++i) {
                const ShaderProgramCell& spc = spreg.At(i);
                if (!ShownInLists(spc)) continue;
                bool present = false;
                for (auto& b : mat->shader_programs) if (b.sp == ShaderProgramId{ i }) { present = true; break; }
                if (present) continue;
                if (ImGui::Selectable(spc.name.c_str()))
                    cmd::Push<CommandId::AddMaterialShader>(im, matName, spc.name);
            }
            ImGui::EndCombo();
        }
    }

    void InspectCamera(Camera* cam)
    {
        if (!cam) { ImGui::TextUnformatted("No such camera."); return; }
        glm::vec3 pos = cam->GetPosition();
        glm::vec3 tgt = cam->GetTarget();
        if (ImGui::DragFloat3("Cam Position", &pos.x, 0.05f))
            cam->SetPosition(pos);
        if (ImGui::DragFloat3("Cam Target", &tgt.x, 0.05f))
            cam->SetView(pos, tgt, glm::vec3(0.0f, 1.0f, 0.0f));
    }

    // Колбэк файл-диалога может прийти из ДРУГОГО потока, поэтому путь кладётся через
    // мьютекс+atomic, а UI забирает его у себя на кадре.
    // Путь ресурса хранится ОТНОСИТЕЛЬНО корня проекта, иначе сцена не переносится: файл снаружи
    // проекта копируется внутрь (второй диалог), и сохраняется путь до копии.
    enum class PickTarget { None, TexPath, ModelVert, ModelIndex, ShaderVert, ShaderFrag, ShaderComp };
    PickTarget        g_pick_target = PickTarget::None;
    std::mutex        g_pick_mtx;
    std::string       g_picked_path;
    std::atomic<bool> g_picked_ready{ false };

    std::string       g_raw_path;
    std::atomic<bool> g_raw_ready{ false };
    std::string       g_copy_src;
    std::string       g_folder_path;
    std::atomic<bool> g_folder_ready{ false };

    const SDL_DialogFileFilter* g_dialog_filters  = nullptr;
    int                         g_dialog_nfilters = 0;
    std::string                 g_folder_root;

    void SDLCALL OnFilePicked(void*, const char* const* filelist, int)
    {
        if (filelist && filelist[0]) {
            std::lock_guard<std::mutex> lk(g_pick_mtx);
            g_raw_path = filelist[0];
            g_raw_ready.store(true, std::memory_order_release);
        }
    }

    void SDLCALL OnFolderPicked(void*, const char* const* filelist, int)
    {
        std::lock_guard<std::mutex> lk(g_pick_mtx);
        g_folder_path = (filelist && filelist[0]) ? filelist[0] : std::string();
        g_folder_ready.store(true, std::memory_order_release);
    }

    // SDL требует main-поток.
    void OpenFileDialog(PickTarget target, const SDL_DialogFileFilter* filters, int nfilters)
    {
        g_pick_target     = target;
        g_dialog_filters  = filters;
        g_dialog_nfilters = nfilters;
        SDL_RunOnMainThread([](void*) {
            SDL_ShowOpenFileDialog(OnFilePicked, nullptr, nullptr, g_dialog_filters, g_dialog_nfilters, nullptr, false);
        }, nullptr, false);
    }

    std::filesystem::path PathFromU8(const std::string& s)
    {
        return std::filesystem::path(reinterpret_cast<const char8_t*>(s.c_str()));
    }
    std::string U8FromPath(const std::filesystem::path& p)
    {
        std::u8string u = p.generic_u8string();
        return std::string(u.begin(), u.end());
    }

    std::string RelativeInsideProject(const std::filesystem::path& p, const std::filesystem::path& root)
    {
        std::error_code ec;
        std::filesystem::path rel = std::filesystem::relative(p, root, ec);
        if (ec) return {};
        std::string s = U8FromPath(rel);
        if (s.empty() || s.rfind("..", 0) == 0) return {};
        return s;
    }

    void ProcessPendingPick()
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path root = fs::current_path(ec);

        if (g_raw_ready.exchange(false, std::memory_order_acquire)) {
            std::string raw;
            { std::lock_guard<std::mutex> lk(g_pick_mtx); raw = g_raw_path; }

            std::string rel = RelativeInsideProject(PathFromU8(raw), root);
            if (!rel.empty()) {
                std::lock_guard<std::mutex> lk(g_pick_mtx);
                g_picked_path = rel;
                g_picked_ready.store(true, std::memory_order_release);
            } else {
                Log::Warn("[Path] '{}' is outside the project ({}) - pick a folder INSIDE the project to copy it into",
                        raw, U8FromPath(root));
                { std::lock_guard<std::mutex> lk(g_pick_mtx); g_copy_src = raw; }
                g_folder_root = root.string();
                SDL_RunOnMainThread([](void*) {
                    SDL_ShowOpenFolderDialog(OnFolderPicked, nullptr, nullptr, g_folder_root.c_str(), false);
                }, nullptr, false);
            }
        }

        if (g_folder_ready.exchange(false, std::memory_order_acquire)) {
            std::string src, folder;
            { std::lock_guard<std::mutex> lk(g_pick_mtx); src = g_copy_src; folder = g_folder_path; g_copy_src.clear(); }

            if (folder.empty()) {
                Log::Info("[Path] copy cancelled - path left unset");
                g_pick_target = PickTarget::None;
                return;
            }
            fs::path srcP = PathFromU8(src);
            fs::path dstP = PathFromU8(folder) / srcP.filename();
            fs::copy_file(srcP, dstP, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                Log::Warn("[Path] copy failed: {} -> {} ({})",
                        src, U8FromPath(dstP), ec.message());
                g_pick_target = PickTarget::None;
                return;
            }
            std::string rel = RelativeInsideProject(dstP, root);
            if (rel.empty()) {
                Log::Warn("[Path] chosen folder is outside the project - path not stored (file copied to {})",
                        U8FromPath(dstP));
                g_pick_target = PickTarget::None;
                return;
            }
            Log::Info("[Path] copied: {} -> {}", src, rel);
            std::lock_guard<std::mutex> lk(g_pick_mtx);
            g_picked_path = rel;
            g_picked_ready.store(true, std::memory_order_release);
        }
    }

    bool IsCubeAtlas(const TextureAtlas* a) {
        return a && (a->tci.type == SDL_GPU_TEXTURETYPE_CUBE
                  || a->tci.type == SDL_GPU_TEXTURETYPE_CUBE_ARRAY);
    }

    bool ResourceExists(EngineContext* ctx, SelKind kind, const std::string& name)
    {
        const ShaderManager* sm = ctx->GetShaderManager();
        const PassManager* pm = ctx->GetPassManager();
        switch (kind) {
        case SelKind::Material: return static_cast<bool>(ctx->GetMaterialManager()->MaterialIdOf(name));
        case SelKind::Texture:  return static_cast<bool>(ctx->GetTextureManager()->TextureIdOf(name));
        case SelKind::Model:    return static_cast<bool>(ctx->GetModelManager()->ModelIdOf(name));
        case SelKind::LodChain: return static_cast<bool>(ctx->GetModelManager()->LodChainIdOf(name));
        case SelKind::Shader:   return static_cast<bool>(sm->ShaderProgramIdOf(name));
        case SelKind::Compute:  return static_cast<bool>(sm->ComputeProgramIdOf(name));
        case SelKind::Vsd:      return static_cast<bool>(sm->VertexShaders().Find(name));
        case SelKind::Fsd:      return static_cast<bool>(sm->FragmentShaders().Find(name));
        case SelKind::Csd:      return static_cast<bool>(sm->ComputeShaders().Find(name));
        case SelKind::Pass:     return pm->RenderPassIdOf(name) || pm->ComputePassIdOf(name) || pm->BlitPassIdOf(name);
        case SelKind::None:
        case SelKind::Entity:
        case SelKind::Camera:
        case SelKind::UINode:
        case SelKind::Count:    return false;
        }
        return false;
    }

    bool NameTaken(EngineContext* ctx, const char* name)
    {
        return g_sel.name != name && ResourceExists(ctx, g_sel.kind, name);
    }

    void TextureEditor(EngineContext* ctx)
    {
        static char        nameBuf[128] = "";
        static char        pathBuf[512] = "";
        static std::string atlasSel;
        static ChannelConvention convSel = ChannelConvention::AsIs;
        static bool        cubeSel = false;
        static std::string syncedFor = "\x01";

        if (g_sel.name != syncedFor) {
            syncedFor = g_sel.name;
            std::snprintf(nameBuf, sizeof nameBuf, "%s", g_sel.name.c_str());
            if (!g_sel.name.empty()) {
                if (const TextureHandle* h = ctx->GetTextureManager()->GetTextureHandle(g_sel.name)) {
                    atlasSel = ctx->GetTextureManager()->AtlasNameOf(h->atlas_id);
                    std::snprintf(pathBuf, sizeof pathBuf, "%s", h->source_path.c_str());
                    convSel = h->conv;
                    cubeSel = IsCubeAtlas(ctx->GetTextureManager()->GetTextureAtlas(h->atlas_id));
                }
            }
            else pathBuf[0] = '\0';
        }

        if (g_pick_target == PickTarget::TexPath && g_picked_ready.exchange(false, std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(g_pick_mtx);
            std::snprintf(pathBuf, sizeof pathBuf, "%s", g_picked_path.c_str());
            g_pick_target = PickTarget::None;
        }

        ImGui::TextDisabled("Texture (create / edit)");
        ImGui::InputText("Name", nameBuf, sizeof nameBuf);

        int kind = cubeSel ? 1 : 0;
        ImGui::RadioButton("Flat", &kind, 0);
        ImGui::SameLine();
        ImGui::RadioButton("Cube (cross 4x3)", &kind, 1);
        if ((kind == 1) != cubeSel) { cubeSel = (kind == 1); atlasSel.clear(); }

        if (ImGui::BeginCombo("Atlas", atlasSel.empty() ? "(select)" : atlasSel.c_str())) {
            const AtlasRegistry& areg = ctx->GetTextureManager()->Atlases();
            for (int32_t ai = 0; ai < areg.Count(); ++ai) {
                const AtlasCell& c = areg.At(ai);
                if (!ShownInLists(c)) continue;
                if (IsCubeAtlas(c.object.get()) != cubeSel) continue;
                bool sel = (c.name == atlasSel);
                if (ImGui::Selectable(c.name.c_str(), sel)) atlasSel = c.name;
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        ImGui::InputText("Path", pathBuf, sizeof pathBuf);
        ImGui::SameLine();
        if (ImGui::Button("Browse...")) {
            static const SDL_DialogFileFilter filters[] = {
                { "Images", "png;jpg;jpeg;bmp;tga" }, { "All files", "*" }
            };
            OpenFileDialog(PickTarget::TexPath, filters, 2);
        }

        static const ChannelConvention kConvs[] = {
            ChannelConvention::AsIs, ChannelConvention::SmoothnessInGreen, ChannelConvention::DepthInAlpha
        };
        if (!cubeSel && ImGui::BeginCombo("Channels", ConvName(convSel))) {
            for (ChannelConvention c : kConvs) {
                bool sel = (c == convSel);
                if (ImGui::Selectable(ConvName(c), sel)) convSel = c;
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        const bool taken = NameTaken(ctx, nameBuf);
        const bool ready = nameBuf[0] && !taken && !atlasSel.empty() && pathBuf[0];
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button("Recreate", ImVec2(160, 0))) {
            cmd::Push<CommandId::UpsertTexture>(ctx->GetInputManager(), nameBuf, atlasSel, pathBuf,
                                                cubeSel ? 0u : static_cast<uint32_t>(convSel),
                                                g_sel.name, cubeSel);
            g_sel.pending_name = nameBuf;
        }
        ImGui::EndDisabled();
        if (taken) { ImGui::SameLine(); ImGui::TextDisabled("(name taken)"); }

        if (!g_sel.name.empty()) {
            ImGui::SameLine();
            const bool del = DangerButton("Delete");
            if (del) {
                cmd::Push<CommandId::DeleteTexture>(ctx->GetInputManager(), g_sel.name);
                g_sel = Selection{};
            }
        }
    }

    void ModelEditor(EngineContext* ctx)
    {
        static char        nameBuf[128] = "";
        static char        vertBuf[512] = "";
        static char        indexBuf[512] = "";
        static AnchorShift anchorSel = AnchorShift::Keep;
        static std::string poolSel;
        static std::string chainSel;
        static bool        chainDeleted = false;
        static std::string syncedFor = "\x01";

        ModelManager* mm = ctx->GetModelManager();
        if (g_sel.name != syncedFor) {
            syncedFor = g_sel.name;
            std::snprintf(nameBuf, sizeof nameBuf, "%s", g_sel.name.c_str());
            vertBuf[0] = indexBuf[0] = '\0';
            poolSel.clear();
            chainSel.clear();
            chainDeleted = false;
            if (const ModelData* m = g_sel.name.empty() ? nullptr : mm->GetModel(g_sel.name, true)) {
                std::snprintf(vertBuf, sizeof vertBuf, "%s", m->model_path.c_str());
                std::snprintf(indexBuf, sizeof indexBuf, "%s", m->index_path.c_str());
                anchorSel = m->anchor;
                poolSel = m->pool_name;
                chainSel = mm->LodChainNameOf(m->lod_chain);
                chainDeleted = m->lod_chain && chainSel.empty();
            }
        }

        if ((g_pick_target == PickTarget::ModelVert || g_pick_target == PickTarget::ModelIndex)
            && g_picked_ready.exchange(false, std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(g_pick_mtx);
            char* dst = (g_pick_target == PickTarget::ModelVert) ? vertBuf : indexBuf;
            std::snprintf(dst, 512, "%s", g_picked_path.c_str());
            g_pick_target = PickTarget::None;
        }

        static const SDL_DialogFileFilter filters[] = { { "Model (.bin)", "bin" }, { "All files", "*" } };

        ImGui::TextDisabled("Model (create / edit)");
        ImGui::InputText("Name", nameBuf, sizeof nameBuf);

        const auto& pools = mm->GetPools();
        if (ImGui::BeginCombo("Pool", poolSel.c_str())) {
            for (const auto& [pool_name, pool] : pools)
                if (ImGui::Selectable(pool_name.c_str(), pool_name == poolSel)) poolSel = pool_name;
            ImGui::EndCombo();
        }

        ImGui::InputText("Vertices", vertBuf, sizeof vertBuf);
        ImGui::SameLine();
        if (ImGui::Button("Browse...##v")) OpenFileDialog(PickTarget::ModelVert, filters, 2);

        ImGui::InputText("Indices", indexBuf, sizeof indexBuf);
        ImGui::SameLine();
        if (ImGui::Button("Browse...##i")) OpenFileDialog(PickTarget::ModelIndex, filters, 2);

        if (ImGui::BeginCombo("LOD chain", chainSel.empty() ? "(none)" : chainSel.c_str())) {
            if (ImGui::Selectable("(none)", chainSel.empty())) { chainSel.clear(); chainDeleted = false; }
            const LodChainRegistry& chains = mm->LodChains();
            for (int32_t i = 0; i < chains.Count(); ++i) {
                const LodChainCell& c = chains.At(i);
                if (!ShownInLists(c)) continue;
                if (ImGui::Selectable(c.name.c_str(), c.name == chainSel)) { chainSel = c.name; chainDeleted = false; }
            }
            ImGui::EndCombo();
        }
        if (chainDeleted) MissingRefMark("the LOD chain was deleted - the model is drawn with level 0 only");
        else if (!chainSel.empty() && !mm->LodChainIdOf(chainSel))
            MissingRefMark("LOD chain not found - the model is drawn with level 0 only; pick an existing chain to Recreate");

        static const AnchorShift kAnchors[] = {
            AnchorShift::Keep, AnchorShift::Center, AnchorShift::LBB, AnchorShift::RBB,
            AnchorShift::LTB, AnchorShift::RTB, AnchorShift::LBF, AnchorShift::RBF,
            AnchorShift::LTF, AnchorShift::RTF
        };
        if (ImGui::BeginCombo("Anchor", AnchorName(anchorSel))) {
            for (AnchorShift a : kAnchors) {
                bool sel = (a == anchorSel);
                if (ImGui::Selectable(AnchorName(a), sel)) anchorSel = a;
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        const bool taken = NameTaken(ctx, nameBuf);
        const bool ready = nameBuf[0] != '\0' && !taken && pools.contains(poolSel) && vertBuf[0] && indexBuf[0]
            && (chainSel.empty() || mm->LodChainIdOf(chainSel));
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button("Recreate", ImVec2(160, 0))) {
            cmd::Push<CommandId::UpsertModel>(ctx->GetInputManager(), nameBuf, vertBuf, indexBuf,
                                              static_cast<uint32_t>(anchorSel), g_sel.name, poolSel, chainSel);
            g_sel.pending_name = nameBuf;
        }
        ImGui::EndDisabled();
        if (taken) { ImGui::SameLine(); ImGui::TextDisabled("(name taken)"); }
    }

    void LodChainEditor(EngineContext* ctx)
    {
        struct LevelBuf { std::string model; float switch_px = 0.0f; };
        static char                  nameBuf[128] = "";
        static std::vector<LevelBuf> levels;
        static std::string           syncedFor = "\x01";

        ModelManager* mm = ctx->GetModelManager();
        if (g_sel.name != syncedFor) {
            syncedFor = g_sel.name;
            std::snprintf(nameBuf, sizeof nameBuf, "%s", g_sel.name.c_str());
            levels.clear();
            // Sim переприсваивает уровни цепочки и удаляет её посреди кадра
            // (WARNINGS.md, «Панель держит ссылку в живое состояние»).
            if (const LodChain* chain = g_sel.name.empty() ? nullptr : mm->GetLodChain(mm->LodChainIdOf(g_sel.name)))
                for (const LodLevel& level : chain->levels) levels.push_back({ mm->ModelNameOf(level.model), level.switch_px });
        }

        ImGui::TextDisabled("LOD chain (create / edit)");
        ImGui::InputText("Name", nameBuf, sizeof nameBuf);
        ImGui::TextDisabled("Level 0 is the model that picks the chain.");

        for (size_t i = 0; i < levels.size(); ++i) {
            LevelBuf& level = levels[i];
            ImGui::PushID(safe_size_i(i));
            ImGui::SeparatorText(("Level " + std::to_string(i + 1)).c_str());
            if (ImGui::BeginCombo("Model", level.model.empty() ? "(none)" : level.model.c_str())) {
                for (int32_t m = 0; m < mm->Models().Count(); ++m) {
                    const ModelCell& c = mm->Models().At(m);
                    if (!ShownInLists(c)) continue;
                    if (ImGui::Selectable(c.name.c_str(), c.name == level.model)) level.model = c.name;
                }
                ImGui::EndCombo();
            }
            if (!mm->ModelIdOf(level.model)) MissingRefMark("no model - the level is not drawn");
            if (mm->LevelCount(mm->ModelIdOf(level.model)) > 1)
                ImGui::TextDisabled("its base geometry, own LOD chain is ignored");
            ImGui::DragFloat("Switch px", &level.switch_px, 0.5f, 0.0f, 16384.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::PopID();
        }

        const bool full = levels.size() >= MAX_MODEL_LODS - 1;
        ImGui::BeginDisabled(full);
        if (ImGui::SmallButton("+")) levels.push_back({ {}, levels.empty() ? 128.0f : levels.back().switch_px * 0.5f });
        ImGui::EndDisabled();
        if (full && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("At most %u levels after level 0 (MAX_MODEL_LODS = %u)", MAX_MODEL_LODS - 1, MAX_MODEL_LODS);
        ImGui::SameLine();
        ImGui::BeginDisabled(levels.empty());
        if (ImGui::SmallButton("-")) levels.pop_back();
        ImGui::EndDisabled();

        const bool taken = NameTaken(ctx, nameBuf);
        bool ready = nameBuf[0] != '\0' && !taken;
        for (const LevelBuf& level : levels) ready = ready && static_cast<bool>(mm->ModelIdOf(level.model));
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button("Recreate", ImVec2(160, 0))) {
            std::vector<std::pair<ModelName, float>> sent;
            for (const LevelBuf& level : levels) sent.emplace_back(level.model, level.switch_px);
            cmd::Push<CommandId::UpsertLodChain>(ctx->GetInputManager(), nameBuf, g_sel.name, std::move(sent));
            g_sel.pending_name = nameBuf;
        }
        ImGui::EndDisabled();
        if (taken) { ImGui::SameLine(); ImGui::TextDisabled("(name taken)"); }
        if (!g_sel.name.empty()) {
            ImGui::SameLine();
            if (DangerButton("Delete")) {
                cmd::Push<CommandId::DeleteLodChain>(ctx->GetInputManager(), g_sel.name);
                g_sel = Selection{};
            }
        }
    }

    // У sp, созданной из UI, push-констант нет: push и dispatch — это код.
    // Состояние прохода ищется по имени в реестре ПРОХОДОВ, а не материалов. Правка мутирует
    // байты на месте: UI-поток и есть рендер-поток, поэтому команда тут не нужна.
    void DrawPassState(std::vector<uint8_t>& state, const std::string& state_type)
    {
        if (state_type.empty()) {
            ImGui::TextDisabled("(no editable state; push/dispatch are code)");
            return;
        }
        const ParamsSpec* spec = ParamsSpecRegistry::Passes().ByName(state_type);
        if (!spec) {
            ImGui::TextDisabled("state type '%s' is not registered", state_type.c_str());
            return;
        }
        ImGui::SeparatorText(state_type.c_str());
        DrawParamsFields(*spec, state);
    }

    void InspectPass(EngineContext* ctx, const std::string& name)
    {
        PassManager* pmgr = ctx->GetPassManager();
        ImGui::Text("Pass: %s", name.c_str());

        if (RenderPassStep* rp = pmgr->GetRenderPassStep(pmgr->RenderPassIdOf(name))) {
            ImGui::TextDisabled("render pass");
            DrawPassState(rp->state, rp->state_type);
            return;
        }
        if (ComputePassStep* cp = pmgr->GetComputePassStep(pmgr->ComputePassIdOf(name))) {
            const auto& prepasses = pmgr->GetOrderedComputePrepasses();
            ImGui::TextDisabled(std::ranges::find(prepasses, cp) != prepasses.end() ? "compute prepass" : "compute pass");
            DrawPassState(cp->state, cp->state_type);
            return;
        }
        if (pmgr->GetBlitPassStep(pmgr->BlitPassIdOf(name))) {
            ImGui::TextDisabled("blit pass");
            return;
        }
        ImGui::TextDisabled("(pass not found)");
    }

    void ShaderInspector(EngineContext* ctx, const std::string& spName)
    {
        const ShaderProgram* sp = spName.empty() ? nullptr : ctx->GetShaderManager()->GetShaderProgram(spName, true);
        const bool creating = (sp == nullptr);
        InputManager* im = ctx->GetInputManager();
        if (creating) ImGui::TextUnformatted("Shader: (new)");
        else          ImGui::Text("Shader: %s", spName.c_str());

        ShaderManager* smgr = ctx->GetShaderManager();
        static char        nameBuf[128] = "";
        static std::string vsSel, fsSel, passSel;
        static std::vector<BufferDataName> vsBufSel, fsBufSel;
        static std::vector<TextureSlotRole> slotsSel;
        static ShaderProgramDescription spdBuf;
        static std::string syncedFor = "\x01";

        if (spName != syncedFor) {
            syncedFor = spName;
            std::snprintf(nameBuf, sizeof nameBuf, "%s", spName.c_str());
            if (sp) {
                vsSel = smgr->VertexShaders().NameOf(sp->vs_id);
                fsSel = smgr->FragmentShaders().NameOf(sp->fs_id);
                passSel = ctx->GetPassManager()->RenderPassNameOf(sp->render_pass_id);
                spdBuf = sp->spd;
                BufferManager* bmgr = ctx->GetBufferManager();
                vsBufSel.clear(); fsBufSel.clear();
                for (BufferId b : sp->vertex_shader_buffer_ids)   vsBufSel.push_back(bmgr->BufferNameOf(b));
                for (BufferId b : sp->fragment_shader_buffer_ids) fsBufSel.push_back(bmgr->BufferNameOf(b));
                slotsSel = sp->required_slots;
            }
            else {
                vsSel.clear(); fsSel.clear(); passSel.clear();
                spdBuf = ShaderProgramDescription{};
                vsBufSel.clear(); fsBufSel.clear(); slotsSel.clear();
            }
        }

        ImGui::TextDisabled(creating ? "Shader program (create)" : "Shader program (compose / rename = recreate)");
        ImGui::InputText("Name", nameBuf, sizeof nameBuf);

        if (ImGui::BeginCombo("Vertex", vsSel.c_str())) {
            const VertexShaderRegistry& vreg = smgr->VertexShaders();
            for (int32_t i = 0; i < vreg.Count(); ++i) {
                const VertexShaderCell& c = vreg.At(i);
                if (!ShownInLists(c)) continue;
                bool is_cur = (c.name == vsSel);
                if (ImGui::Selectable(c.name.c_str(), is_cur)) vsSel = c.name;
                if (is_cur) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        if (ImGui::BeginCombo("Fragment", fsSel.c_str())) {
            const FragmentShaderRegistry& freg = smgr->FragmentShaders();
            for (int32_t i = 0; i < freg.Count(); ++i) {
                const FragmentShaderCell& c = freg.At(i);
                if (!ShownInLists(c)) continue;
                bool is_cur = (c.name == fsSel);
                if (ImGui::Selectable(c.name.c_str(), is_cur)) fsSel = c.name;
                if (is_cur) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        std::vector<BufferDataName> bufNames;
        const BufferDataRegistry& breg = ctx->GetBufferManager()->GetBuffersData();
        for (int32_t i = 0; i < breg.Count(); ++i) {
            const BufferDataCell& c = breg.At(i);
            if (ShownInLists(c)) bufNames.push_back(c.name);
        }
        std::sort(bufNames.begin(), bufNames.end());
        BufferListEditor("Vertex buffers",   vsBufSel, bufNames);
        BufferListEditor("Fragment buffers", fsBufSel, bufNames);

        RoleListEditor(slotsSel);

        ImGui::SeparatorText("Pass");
        if (ImGui::BeginCombo("Pass", passSel.empty() ? "(none)" : passSel.c_str())) {
            const RenderPassRegistry& passes = ctx->GetPassManager()->GetRenderPasses();
            for (int32_t i = 0; i < passes.Count(); ++i) {
                const RenderPassCell& c = passes.At(i);
                if (!c.object) continue;
                bool is_cur = (c.name == passSel);
                if (ImGui::Selectable(c.name.c_str(), is_cur)) passSel = c.name;
                if (is_cur) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        ImGui::SeparatorText("Pipeline state (spd)");
        {
            ShaderProgramDescription& d = spdBuf;
            { const char* names[] = { "None", "Front", "Back" }; int v = static_cast<int>(d.cull_mode);
              if (ImGui::Combo("Cull mode", &v, names, 3)) d.cull_mode = static_cast<SDL_GPUCullMode>(v); }
            { const char* names[] = { "Fill", "Wireframe" }; int v = static_cast<int>(d.fill_mode);
              if (ImGui::Combo("Fill mode", &v, names, 2)) d.fill_mode = static_cast<SDL_GPUFillMode>(v); }
            { const char* names[] = { "TriangleList", "TriangleStrip", "LineList", "LineStrip", "PointList" };
              int v = static_cast<int>(d.primitive_type);
              if (ImGui::Combo("Primitive", &v, names, 5)) d.primitive_type = static_cast<SDL_GPUPrimitiveType>(v); }
            ImGui::Checkbox("Depth test",   &d.depth_test);
            ImGui::Checkbox("Depth write",  &d.depth_write);
            ImGui::Checkbox("Depth clip",   &d.depth_clip);
            ImGui::Checkbox("Color blend",  &d.color_blend);
            ImGui::Checkbox("Depth bias", &d.rasterizer_bias.enable_depth_bias);
            if (d.rasterizer_bias.enable_depth_bias) {
                ImGui::DragFloat("Bias constant", &d.rasterizer_bias.depth_bias_constant_factor, 0.05f);
                ImGui::DragFloat("Bias slope",    &d.rasterizer_bias.depth_bias_slope_factor, 0.05f);
                ImGui::DragFloat("Bias clamp",    &d.rasterizer_bias.depth_bias_clamp, 0.05f);
            }
        }

        ImGui::Separator();
        const bool taken = NameTaken(ctx, nameBuf);
        const bool ready = nameBuf[0] && !taken && !vsSel.empty() && !fsSel.empty() && !passSel.empty();
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button(creating ? "Create" : "Apply / Recreate", ImVec2(160, 0))) {
            cmd::Push<CommandId::RecreateShader>(im, spName, nameBuf, vsSel, fsSel, passSel,
                                                spdBuf, vsBufSel, fsBufSel, slotsSel);
            g_sel.pending_name = nameBuf;
        }
        ImGui::EndDisabled();
        if (taken) { ImGui::SameLine(); ImGui::TextDisabled("(name taken)"); }

        if (!creating) {
            ImGui::Separator();
            if (DangerButton("Delete shader")) {
                cmd::Push<CommandId::DeleteShader>(im, spName);
                g_sel = Selection{};
                return;
            }
        }
    }
    void BufferListEditor(const char* label, std::vector<BufferDataName>& list,
                          const std::vector<BufferDataName>& avail)
    {
        ImGui::PushID(label);
        ImGui::SeparatorText(label);
        int rm_at = -1;
        for (int i = 0; i < safe_size_i(list.size()); ++i) {
            ImGui::PushID(i);
            ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
            if (ImGui::BeginCombo("##buf", list[i].c_str())) {
                for (const BufferDataName& b : avail) {
                    bool is_cur = (b == list[i]);
                    if (ImGui::Selectable(b.c_str(), is_cur)) list[i] = b;
                    if (is_cur) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) rm_at = i;
            ImGui::PopID();
        }
        if (rm_at >= 0) list.erase(list.begin() + rm_at);

        if (ImGui::BeginCombo("+ buffer", "(add)")) {
            for (const BufferDataName& b : avail)
                if (ImGui::Selectable(b.c_str())) list.push_back(b);
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }

    void RoleListEditor(std::vector<TextureSlotRole>& list)
    {
        ImGui::PushID("roles");
        ImGui::SeparatorText("Texture slots");
        auto used_elsewhere = [&](TextureSlotRole r, int self) {
            for (int j = 0; j < safe_size_i(list.size()); ++j) if (j != self && list[j] == r) return true;
            return false;
        };
        int rm_at = -1;
        for (int i = 0; i < safe_size_i(list.size()); ++i) {
            ImGui::PushID(i);
            ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
            if (ImGui::BeginCombo("##role", TextureSlotRoleName(list[i], "Role"))) {
                for (const auto& [r, role_name] : kTextureSlotRoles) {
                    if (used_elsewhere(r, i)) continue;
                    bool is_cur = (r == list[i]);
                    if (ImGui::Selectable(role_name, is_cur)) list[i] = r;
                    if (is_cur) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) rm_at = i;
            ImGui::PopID();
        }
        if (rm_at >= 0) list.erase(list.begin() + rm_at);

        if (ImGui::BeginCombo("+ slot", "(add)")) {
            for (const auto& [r, role_name] : kTextureSlotRoles) {
                if (std::find(list.begin(), list.end(), r) != list.end()) continue;
                if (ImGui::Selectable(role_name)) list.push_back(r);
            }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }

    bool TakePickedPath(PickTarget want, char* dst, size_t n)
    {
        if (g_pick_target == want && g_picked_ready.exchange(false, std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(g_pick_mtx);
            std::snprintf(dst, n, "%s", g_picked_path.c_str());
            g_pick_target = PickTarget::None;
            return true;
        }
        return false;
    }

    static const SDL_DialogFileFilter kHlslFilters[] = { { "HLSL", "hlsl" }, { "All files", "*" } };

    std::string DefinesToStr(const std::vector<ShaderDefine>& defs)
    {
        std::string s;
        for (const ShaderDefine& d : defs) {
            if (!s.empty()) s += ' ';
            s += d.name;
            if (!d.value.empty()) { s += '='; s += d.value; }
        }
        return s;
    }

    ShaderDefines DefinesFromStr(const char* s)
    {
        ShaderDefines out;
        for (const char* p = s; *p; ) {
            while (*p == ' ' || *p == '	') ++p;
            const char* b = p;
            while (*p && *p != ' ' && *p != '	') ++p;
            if (p == b) continue;
            const std::string tok(b, p - b);
            const size_t eq = tok.find('=');
            if (eq == std::string::npos) out.push_back({ tok, {} });
            else                         out.push_back({ tok.substr(0, eq), tok.substr(eq + 1) });
        }
        return out;
    }

    void DefinesField(char* buf, size_t n)
    {
        ImGui::InputText("Defines", buf, n);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("NAME=VALUE, space separated. Without =VALUE the define equals 1.");
    }

    void FsdEditor(EngineContext* ctx)
    {
        static char nameBuf[128] = "", pathBuf[512] = "", defsBuf[512] = "";
        static std::string syncedFor = "\x01";
        if (g_sel.name != syncedFor) {
            syncedFor = g_sel.name;
            std::snprintf(nameBuf, sizeof nameBuf, "%s", g_sel.name.c_str());
            FragmentShaderData* d = ctx->GetShaderManager()->GetFragmentShader(g_sel.name);
            std::snprintf(pathBuf, sizeof pathBuf, "%s", d ? d->source_path.c_str() : "");
            std::snprintf(defsBuf, sizeof defsBuf, "%s", d ? DefinesToStr(d->defines).c_str() : "");
        }
        TakePickedPath(PickTarget::ShaderFrag, pathBuf, sizeof pathBuf);

        ImGui::TextDisabled("Fragment shader (create / edit)");
        ImGui::InputText("Name", nameBuf, sizeof nameBuf);
        ImGui::InputText("Path", pathBuf, sizeof pathBuf);
        ImGui::SameLine();
        if (ImGui::Button("Browse...##fsd")) OpenFileDialog(PickTarget::ShaderFrag, kHlslFilters, 2);
        DefinesField(defsBuf, sizeof defsBuf);

        const bool taken = NameTaken(ctx, nameBuf);
        const bool ready = nameBuf[0] && !taken && pathBuf[0];
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button("Recreate", ImVec2(160, 0))) {
            cmd::Push<CommandId::UpsertFragmentShader>(ctx->GetInputManager(),
                nameBuf, pathBuf, g_sel.name, DefinesFromStr(defsBuf));
            g_sel.pending_name = nameBuf;
        }
        ImGui::EndDisabled();
        if (taken) { ImGui::SameLine(); ImGui::TextDisabled("(name taken)"); }
        if (!g_sel.name.empty()) {
            ImGui::SameLine();
            const bool used = ctx->GetShaderManager()->IsFragmentShaderUsed(ctx->GetShaderManager()->FragmentShaders().Find(g_sel.name));
            ImGui::BeginDisabled(used);
            if (DangerButton("Delete")) {
                cmd::Push<CommandId::DeleteFragmentShader>(ctx->GetInputManager(), g_sel.name);
                g_sel = Selection{};
            }
            ImGui::EndDisabled();
            if (used) { ImGui::SameLine(); ImGui::TextDisabled("(used by sp)"); }
        }
    }

    void CsdEditor(EngineContext* ctx)
    {
        static char nameBuf[128] = "", pathBuf[512] = "", defsBuf[512] = "";
        static std::string syncedFor = "\x01";
        if (g_sel.name != syncedFor) {
            syncedFor = g_sel.name;
            std::snprintf(nameBuf, sizeof nameBuf, "%s", g_sel.name.c_str());
            ComputeShaderData* d = ctx->GetShaderManager()->GetComputeShader(g_sel.name);
            std::snprintf(pathBuf, sizeof pathBuf, "%s", d ? d->source_path.c_str() : "");
            std::snprintf(defsBuf, sizeof defsBuf, "%s", d ? DefinesToStr(d->defines).c_str() : "");
        }
        TakePickedPath(PickTarget::ShaderComp, pathBuf, sizeof pathBuf);

        ImGui::TextDisabled("Compute shader (create / edit)");
        ImGui::InputText("Name", nameBuf, sizeof nameBuf);
        ImGui::InputText("Path", pathBuf, sizeof pathBuf);
        ImGui::SameLine();
        if (ImGui::Button("Browse...##csd")) OpenFileDialog(PickTarget::ShaderComp, kHlslFilters, 2);
        DefinesField(defsBuf, sizeof defsBuf);

        const bool taken = NameTaken(ctx, nameBuf);
        const bool ready = nameBuf[0] && !taken && pathBuf[0];
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button("Recreate", ImVec2(160, 0))) {
            cmd::Push<CommandId::UpsertComputeShader>(ctx->GetInputManager(),
                nameBuf, pathBuf, g_sel.name, DefinesFromStr(defsBuf));
            g_sel.pending_name = nameBuf;
        }
        ImGui::EndDisabled();
        if (taken) { ImGui::SameLine(); ImGui::TextDisabled("(name taken)"); }
        if (!g_sel.name.empty()) {
            ImGui::SameLine();
            const bool used = ctx->GetShaderManager()->IsComputeShaderUsed(ctx->GetShaderManager()->ComputeShaders().Find(g_sel.name));
            ImGui::BeginDisabled(used);
            if (DangerButton("Delete")) {
                cmd::Push<CommandId::DeleteComputeShader>(ctx->GetInputManager(), g_sel.name);
                g_sel = Selection{};
            }
            ImGui::EndDisabled();
            if (used) { ImGui::SameLine(); ImGui::TextDisabled("(used by sp)"); }
        }
    }

    void VsdEditor(EngineContext* ctx)
    {
        static char nameBuf[128] = "", pathBuf[512] = "", defsBuf[512] = "";
        static std::vector<VertexFieldName> fields;
        static std::string poolSel;
        static std::string syncedFor = "\x01";
        if (g_sel.name != syncedFor) {
            syncedFor = g_sel.name;
            std::snprintf(nameBuf, sizeof nameBuf, "%s", g_sel.name.c_str());
            VertexShaderData* d = ctx->GetShaderManager()->GetVertexShader(g_sel.name);
            std::snprintf(pathBuf, sizeof pathBuf, "%s", d ? d->source_path.c_str() : "");
            std::snprintf(defsBuf, sizeof defsBuf, "%s", d ? DefinesToStr(d->defines).c_str() : "");
            poolSel = d ? d->pool_name : std::string();
            fields.clear();
            if (d) if (const GeometryPool* own = ctx->GetModelManager()->GetPool(d->pool_name))
                for (VertexFieldId field : d->vertex_field_ids) fields.push_back(own->FieldNameOf(field));
        }
        TakePickedPath(PickTarget::ShaderVert, pathBuf, sizeof pathBuf);

        ImGui::TextDisabled("Vertex shader (create / edit)");
        ImGui::InputText("Name", nameBuf, sizeof nameBuf);
        ImGui::InputText("Path", pathBuf, sizeof pathBuf);
        ImGui::SameLine();
        if (ImGui::Button("Browse...##vsd")) OpenFileDialog(PickTarget::ShaderVert, kHlslFilters, 2);
        DefinesField(defsBuf, sizeof defsBuf);

        ModelManager* mm = ctx->GetModelManager();
        if (poolSel.empty()) poolSel = mm->DefaultPoolName();
        GeometryPool* pool = nullptr;
        if (auto pit = mm->GetPools().find(poolSel); pit != mm->GetPools().end()) pool = pit->second.get();

        if (ImGui::BeginCombo("Pool", poolSel.c_str())) {
            for (auto& [pname, pp] : mm->GetPools())
                if (ImGui::Selectable(pname.c_str(), pname == poolSel)) poolSel = pname;
            ImGui::EndCombo();
        }

        ImGui::SeparatorText("Vertex fields (row = shader input location)");
        int rm_at = -1;
        for (int i = 0; i < safe_size_i(fields.size()); ++i) {
            ImGui::PushID(i);
            ImGui::Text("%d", i);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
            if (ImGui::BeginCombo("##field", fields[i].c_str())) {
                if (pool) for (const GeometryPool::Field& field : pool->Fields()) {
                    const bool is_cur = field.name == fields[i];
                    if (ImGui::Selectable(field.name.c_str(), is_cur)) fields[i] = field.name;
                    if (is_cur) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) rm_at = i;
            if (const VertexFieldId field = pool ? pool->FieldIdOf(fields[i]) : VertexFieldId{}) {
                const BufferId buffer = pool->Streams()[pool->Fields()[safe_i_u32(field.v)].stream].buffer;
                ImGui::TextDisabled("   <- %s", ctx->GetBufferManager()->BufferNameOf(buffer).c_str());
            }
            else ImGui::TextDisabled("   <- no such field in the pool");
            ImGui::PopID();
        }
        if (rm_at >= 0) fields.erase(fields.begin() + rm_at);

        if (pool && ImGui::BeginCombo("+ field", "(add)")) {
            for (const GeometryPool::Field& field : pool->Fields())
                if (ImGui::Selectable(field.name.c_str())) fields.push_back(field.name);
            ImGui::EndCombo();
        }

        const bool taken = NameTaken(ctx, nameBuf);
        const bool ready = nameBuf[0] && !taken && pathBuf[0] && !fields.empty() && pool;
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button("Recreate", ImVec2(160, 0))) {
            cmd::Push<CommandId::UpsertVertexShader>(ctx->GetInputManager(),
                nameBuf, pathBuf, g_sel.name, poolSel, fields, DefinesFromStr(defsBuf));
            g_sel.pending_name = nameBuf;
        }
        ImGui::EndDisabled();
        if (taken) { ImGui::SameLine(); ImGui::TextDisabled("(name taken)"); }
        if (!g_sel.name.empty()) {
            ImGui::SameLine();
            const bool used = ctx->GetShaderManager()->IsVertexShaderUsed(ctx->GetShaderManager()->VertexShaders().Find(g_sel.name));
            ImGui::BeginDisabled(used);
            if (DangerButton("Delete")) {
                cmd::Push<CommandId::DeleteVertexShader>(ctx->GetInputManager(), g_sel.name);
                g_sel = Selection{};
            }
            ImGui::EndDisabled();
            if (used) { ImGui::SameLine(); ImGui::TextDisabled("(used by sp)"); }
        }
    }
}

void UI_ImGui::DrawInspector(EngineContext* ctx)
{
    ImGui::SetNextWindowBgAlpha(kPanelBgAlpha);
    ImGui::Begin("Inspector");

    ProcessPendingPick();

    ObjectManager* om = ctx->GetObjectManager();
    SceneData* scene = om->GetActiveScene();

    bool entity_gizmo = false;
    if (g_sel.kind == SelKind::Entity && scene) {
        auto location_it = scene->entity_location.find(g_sel.entity);
        size_t gizmo_first = 0;
        entity_gizmo = location_it != scene->entity_location.end() && GizmoTarget(*location_it->second.archetype, gizmo_first);
    }
    if (entity_gizmo || g_sel.kind == SelKind::UINode) {
        ImGui::TextUnformatted("Gizmo:");

        const ImGuiStyle& st = ImGui::GetStyle();
        const float square = ImGui::GetFrameHeight();
        const float right_x = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        auto radio_w  = [&](const char* s) { return square + st.ItemInnerSpacing.x + ImGui::CalcTextSize(s).x; };
        auto button_w = [&](const char* s) { return ImGui::CalcTextSize(s).x + st.FramePadding.x * 2.0f; };
        auto keep_or_wrap = [&](float next_w) {
            if (ImGui::GetItemRectMax().x + st.ItemSpacing.x + next_w < right_x)
                ImGui::SameLine();
        };

        keep_or_wrap(radio_w("Move"));
        if (ImGui::RadioButton("Move",    g_gizmo_op == ImGuizmo::TRANSLATE)) g_gizmo_op = ImGuizmo::TRANSLATE;
        keep_or_wrap(radio_w("Rotate"));
        if (ImGui::RadioButton("Rotate",  g_gizmo_op == ImGuizmo::ROTATE))    g_gizmo_op = ImGuizmo::ROTATE;
        keep_or_wrap(radio_w("Scale"));
        if (ImGui::RadioButton("Scale",   g_gizmo_op == ImGuizmo::SCALE))     g_gizmo_op = ImGuizmo::SCALE;
        keep_or_wrap(radio_w("Uniform"));
        if (ImGui::RadioButton("Uniform", g_gizmo_op == ImGuizmo::SCALEU))    g_gizmo_op = ImGuizmo::SCALEU;
        keep_or_wrap(radio_w("World"));
        if (ImGui::RadioButton("World",   g_gizmo_mode == ImGuizmo::WORLD))   g_gizmo_mode = ImGuizmo::WORLD;
        keep_or_wrap(radio_w("Local"));
        if (ImGui::RadioButton("Local",   g_gizmo_mode == ImGuizmo::LOCAL))   g_gizmo_mode = ImGuizmo::LOCAL;
        keep_or_wrap(button_w("Deselect"));
        if (ImGui::SmallButton("Deselect")) g_sel = Selection{};
        ImGui::Separator();
    }

    const bool waiting = !g_sel.pending_name.empty() && ctx->GetInputManager()->HasPendingCommands();
    if (!waiting && !g_sel.pending_name.empty()) {
        if (ResourceExists(ctx, g_sel.kind, g_sel.pending_name)) g_sel.name = g_sel.pending_name;
        g_sel.pending_name.clear();
    }

    ImGui::BeginDisabled(waiting);
    switch (g_sel.kind)
    {
    case SelKind::Entity:
        if (scene) InspectEntity(ctx, om, scene, g_sel.entity);
        break;

    case SelKind::Camera:
        // Поиск по номеру читает карту блоков deque, которую переносит камера, созданная на sim
        // (WARNINGS.md, «Панель держит ссылку в живое состояние»).
        InspectCamera(ctx->GetCameraManager()->GetCamera(g_sel.index));
        break;

    case SelKind::Material:
        InspectMaterial(ctx, g_sel.name, ctx->GetMaterialManager()->GetMaterial(g_sel.name));
        break;

    case SelKind::Texture:
        TextureEditor(ctx);
        break;

    case SelKind::Model:
        ModelEditor(ctx);
        break;

    case SelKind::LodChain:
        LodChainEditor(ctx);
        break;

    case SelKind::Shader:
        ShaderInspector(ctx, g_sel.name);
        break;

    case SelKind::Compute:
        ImGui::Text("Compute: %s", g_sel.name.c_str());
        ImGui::TextDisabled("(no editable pipeline state; push/dispatch are code)");
        break;

    case SelKind::Pass:
        InspectPass(ctx, g_sel.name);
        break;

    case SelKind::Vsd: VsdEditor(ctx); break;
    case SelKind::Fsd: FsdEditor(ctx); break;
    case SelKind::Csd: CsdEditor(ctx); break;

    case SelKind::UINode:
    {
        UI_Manager* ui_manager = ctx->GetUIManager();
        if (!ui_manager) { ImGui::TextDisabled("no UI tree"); break; }
        const UINodeIndex n = g_sel.ui_node;
        const UINode* node = ui_manager->GetNode(n);
        if (!node) { ImGui::TextDisabled("Nothing selected."); break; }
        ImGui::Text("UI node: %s", ui_manager->NodeLabel(n).c_str());
        ImGui::Text("Offset: X=%.0f  Y=%.0f px", node->offset_x, node->offset_y);
        // У экземпляров цикла один элемент файла на всех, и правку одного экземпляра Save записать не может.
        const bool loop_instance = !node->instance.empty();
        if (loop_instance) ImGui::TextDisabled("Loop instance: style is edited in the file");
        ImGui::BeginDisabled(loop_instance);
        InspectUINodeMaterial(ctx, ui_manager, n);
        ImGui::Separator();
        InspectUINodeStyle(ctx, ui_manager, n);
        ImGui::EndDisabled();
        ImGui::Separator();
        static constexpr int kLine[16] = { 0, 1, 2, 12,  4, 5, 6, 13,  8, 9, 10, 14,  3, 7, 11, 15 };
        // Своя копия, пока строки держат, — по той же причине, что у стиля (InspectUINodeStyle).
        static UINodeIndex edited_local_node;
        static glm::mat4   edited_local;
        glm::mat4 local = edited_local_node == n ? edited_local : node->local;
        float* local_values = glm::value_ptr(local);
        float lines[16];
        for (int k = 0; k < 16; ++k) lines[k] = local_values[kLine[k]];
        bool changed = false, active = false;
        ImGui::PushID("ui_local");
        static const char* kLabel[4] = { "x y z w", "a b c d", "e f g h", "i j k l" };
        for (int r = 0; r < 4; ++r) {
            changed |= ImGui::DragFloat4(kLabel[r], lines + r * 4, 0.01f, 0.0f, 0.0f, "%.3f");
            active  |= ImGui::IsItemActive();
        }
        ImGui::PopID();
        if (ImGui::SmallButton("Identity")) {
            local   = glm::mat4(1.0f);
            changed = true;
        }
        else if (changed) {
            for (int k = 0; k < 16; ++k) local_values[kLine[k]] = lines[k];
        }
        if (changed) {
            UINodeTransformCmd payload{ n };
            std::memcpy(payload.matrix, local_values, sizeof(payload.matrix));
            cmd::Push<CommandId::SetUINodeTransform>(ctx->GetInputManager(), payload);
        }
        edited_local_node = (active || changed) ? n : UINodeIndex{};
        edited_local      = local;
        ImGui::Separator();
        auto nudge_z = [&](float ddz) {
            cmd::Push<CommandId::NudgeUINode>(ctx->GetInputManager(), n, 0.0f, 0.0f, ddz);
        };
        ImGui::Text("Z %.3f", node->offset_z);
        ImGui::SameLine();
        if (ImGui::SmallButton("-"))         nudge_z(+0.01f);
        ImGui::SameLine();
        if (ImGui::SmallButton("+"))         nudge_z(-0.01f);
        break;
    }

    case SelKind::None:
    case SelKind::Count:
        ImGui::TextDisabled("Nothing selected.");
        break;
    }
    ImGui::EndDisabled();

    ImGui::End();
}

void UI_ImGui::DrawGizmo(EngineContext* ctx)
{
    // ui.vert смотрит на каждый узел своей камерой-обскурой напротив его центра и затем сдвигает
    // картинку на место узла. Гизмо смотрит той же камерой: прямоугольник ImGuizmo центрирован на
    // узле, а камера стоит там, откуда fov UI-прохода накрывает высоту окна. Единицы — пиксели
    // раскладки, Y вверх. Сдвиг уходит в offset узла, поворот и масштаб — в его local.
    if (g_sel.kind == SelKind::UINode) {
        // Копия на время драга — docs/editor.md, «Гизмо правит матрицу компонента».
        static UINodeIndex dragged_node;
        static glm::mat4   dragged_local;
        static glm::vec2   drag_center;
        static glm::vec2   drag_shift;

        UI_Manager* ui_manager = ctx->GetUIManager();
        if (!ui_manager) return;
        const UINodeIndex n = g_sel.ui_node;
        const UINode* node = ui_manager->GetNode(n);
        if (!node || !node->shown) return;
        const bool dragging = dragged_node == n;
        const glm::mat4 local  = dragging ? dragged_local : node->local;
        const glm::vec2 center = dragging ? drag_center : glm::vec2(node->ndc_center_x, node->ndc_center_y);
        const glm::vec2 shift  = dragging ? drag_shift : glm::vec2(0.0f);

        DefaultRenderPassNamespace::UICameraPassState ui_camera;
        const RenderPassStep* ui_pass = ctx->GetPassManager()->GetRenderPassStep(DefaultRenderPassNamespace::UI_PASS);
        if (ui_pass && ui_pass->state.size() >= sizeof(ui_camera))
            std::memcpy(&ui_camera, ui_pass->state.data(), sizeof(ui_camera));

        ImGuiIO& io = ImGui::GetIO();
        const float W = io.DisplaySize.x, H = io.DisplaySize.y;
        const float camera_distance = 0.5f * H / std::tan(0.5f * ui_camera.fov);
        const glm::mat4 view = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -camera_distance));
        const glm::mat4 proj = glm::perspective(ui_camera.fov, W / H, 1.0f, 4.0f * camera_distance);
        glm::mat4 model = local;
        model[3] = glm::vec4(shift, 0.0f, 1.0f);

        const float center_x = (center.x * 0.5f + 0.5f) * W;
        const float center_y = (0.5f - center.y * 0.5f) * H;
        ImGuizmo::SetOrthographic(false);
        ImGuizmo::SetDrawlist(ImGui::GetBackgroundDrawList());
        ImGuizmo::SetRect(center_x - 0.5f * W, center_y - 0.5f * H, W, H);

        ImGuizmo::Manipulate(glm::value_ptr(view), glm::value_ptr(proj),
                             UINodeGizmoOp(g_gizmo_op), g_gizmo_mode, glm::value_ptr(model));
        glm::mat4 edited = model;
        edited[3] = local[3];
        const glm::vec2 moved = glm::vec2(model[3]) - shift;
        // Поворот и масштаб ImGuizmo продолжает «держать», если кнопку отпустили над другим окном.
        if (ImGuizmo::IsUsing() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            dragged_node  = n;
            dragged_local = edited;
            drag_center   = center;
            drag_shift    = glm::vec2(model[3]);
        }
        else dragged_node = UINodeIndex{};

        // Результат Manipulate гаснет на приращении, равном прошлому, а матрицу ImGuizmo всё равно
        // сдвигает, поэтому команда идёт по фактической разнице.
        if (moved.x != 0.0f || moved.y != 0.0f)
            cmd::Push<CommandId::NudgeUINode>(ctx->GetInputManager(), n, moved.x, -moved.y, 0.0f);   // offset растёт вниз
        if (edited != local) {
            UINodeTransformCmd payload{ n };
            std::memcpy(payload.matrix, glm::value_ptr(edited), sizeof(payload.matrix));
            cmd::Push<CommandId::SetUINodeTransform>(ctx->GetInputManager(), payload);
        }
        return;
    }

    if (g_sel.kind != SelKind::Entity) return;
    const Entity selected = g_sel.entity;

    ObjectManager* om = ctx->GetObjectManager();
    SceneData* scene = om->GetActiveScene();
    if (!scene) return;

    Camera* cam = ctx->GetCameraManager()->GetActiveCamera();
    if (!cam) return;
    glm::mat4 view = cam->GetView();
    glm::mat4 proj = cam->GetProj();

    // Строка и архетип — до записи матрицы, а удаление и рост сцены на sim их сдвигают
    // (WARNINGS.md, «Панель держит ссылку в живое состояние»).
    auto location_it = scene->entity_location.find(selected);
    if (location_it == scene->entity_location.end()) return;
    Archetype& arch = *location_it->second.archetype;
    const size_t row = location_it->second.row;

    size_t first = 0;
    const ComponentSpec* spec = GizmoTarget(arch, first);
    if (!spec) return;

    glm::mat4 frame(1.0f);
    if (spec->fields[first].group == FieldGroup::LocalMat4 && om->Has<ParentComponent>(scene, selected)) {
        const Entity parent = om->GetComponent<ParentComponent>(scene, selected).parent;
        if (parent != selected && om->Has<Positions>(scene, parent)) {
            SoAElement<Positions> parent_el = om->GetComponent<Positions>(scene, parent);
            frame = ReadPositionsMatrix(parent_el.container(), parent_el.i());
        }
    }
    if (glm::determinant(frame) == 0.0f) return;

    glm::mat4 matrix;
    float* matrix_values = glm::value_ptr(matrix);
    for (size_t k = 0; k < 16; ++k) matrix_values[k] = safe_d_f(spec->fields[first + k].get_num(arch, row));
    glm::mat4 model = frame * matrix;

    ImGuiIO& io = ImGui::GetIO();
    ImGuizmo::SetOrthographic(false);
    ImGuizmo::SetDrawlist(ImGui::GetBackgroundDrawList());
    ImGuizmo::SetRect(0.0f, 0.0f, io.DisplaySize.x, io.DisplaySize.y);

    if (!ImGuizmo::Manipulate(glm::value_ptr(view), glm::value_ptr(proj),
                              g_gizmo_op, g_gizmo_mode, glm::value_ptr(model)))
        return;

    const glm::mat4 edited = glm::inverse(frame) * model;
    const float* edited_values = glm::value_ptr(edited);
    double values[16];
    for (size_t k = 0; k < 16; ++k) values[k] = edited_values[k];
    if (WriteFields(EditTarget{ ctx, selected }, *spec, arch, row, first, values, 16) && spec->after_edit)
        spec->after_edit(arch, row);
}

#include "PCH.h"
#include "BaseComponents.h"
#include "UI_ImGui.h"
#include "UI_Internal.h"
#include "UI_Widgets.h"
#include "imgui.h"
#include "ObjectManager.h"
#include "EngineContext.h"
#include "CameraManager.h"
#include "InputManager.h"
#include "InputCommands.h"
#include "ComponentSerializer.h"
#include "UI_ComponentEditor.h"
#include "UI_Manager.h"
#include <set>
#include <algorithm>
#include <filesystem>

using namespace ui;

// Черновик формы — НАСТОЯЩАЯ энтити в собственной сцене формы, которой нет в ObjectManager: её не
// видят ни дата-модули с батчами, ни снос сцен в LoadScene, поэтому UI-поток правит её монопольно.
// Create уходит командой в sim.
namespace {
    std::vector<std::string> g_scene_dirs;
    double g_scene_dirs_time = -1.0;
    char   g_new_scene_name[64] = {};

    void RescanSceneDirs()
    {
        g_scene_dirs.clear();
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(UserPath(kScenesRoot), ec)) {
            if (e.is_directory(ec)) g_scene_dirs.push_back(e.path().filename().string());
        }
        std::sort(g_scene_dirs.begin(), g_scene_dirs.end());
        g_scene_dirs_time = ImGui::GetTime();
    }

    bool      g_ce_open   = false;
    SceneData g_ce_scene;
    Entity    g_ce_entity = kNoEntity;
    std::set<std::string> g_ce_checked;

    constexpr int kEntWindow = 10;

    std::vector<const ComponentSpec*> CheckedSpecs()
    {
        std::vector<const ComponentSpec*> out;
        for (const ComponentSpec& s : ComponentSpecRegistry::Get().All())
            if (g_ce_checked.count(s.name)) out.push_back(&s);
        return out;
    }

    void RebuildStaging(ObjectManager* om, SceneData* stg)
    {
        const Entity old_e = g_ce_entity;
        std::vector<const ComponentSpec*> specs = CheckedSpecs();
        if (specs.empty()) {
            if (old_e != kNoEntity) om->DeleteEntity(stg, old_e);
            g_ce_entity = kNoEntity;
            return;
        }
        const Entity ne = om->CreateEntityFromSpecs(stg, specs);
        if (old_e != kNoEntity) {
            Archetype* oa = stg->entity_location[old_e].archetype;
            const size_t orow = stg->entity_location[old_e].row;
            Archetype* na = stg->entity_location[ne].archetype;
            const size_t nrow = stg->entity_location[ne].row;
            for (const ComponentSpec* s : specs) {
                if (!oa->components.count(s->sig_type)) continue;
                for (const FieldSpec& f : s->fields) {
                    if (f.get_num && f.set_num)      f.set_num(*na, nrow, f.get_num(*oa, orow));
                    else if (f.get_str && f.set_str) f.set_str(*na, nrow, f.get_str(*oa, orow));
                }
                if (s->sig_type == typeid(Renderable)) {
                    const Renderable& from = oa->get_array<Renderable>()->data;
                    Renderable& to = na->get_array<Renderable>()->data;
                    to.model[nrow]     = from.model[orow];
                    to.materials[nrow] = from.materials[orow];
                }
            }
            om->DeleteEntity(stg, old_e);
        }
        g_ce_entity = ne;
    }

    bool AllowedInForm(const ComponentSpec& s) { return s.name != "Parent"; }

    void DrawCreateEntityForm(EngineContext* ctx, ObjectManager* om)
    {
        SceneData* stg = &g_ce_scene;

        ImGui::BeginChild("create_entity_form", ImVec2(0, 0),
                          ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);

        ImGui::TextDisabled("Components");
        ImGui::PushID("ce_set");
        bool set_changed = false;
        for (const ComponentSpec& s : ComponentSpecRegistry::Get().All()) {
            if (!AllowedInForm(s)) continue;
            bool on = g_ce_checked.count(s.name) != 0;
            if (ImGui::Checkbox(s.name.c_str(), &on)) {
                if (on) g_ce_checked.insert(s.name); else g_ce_checked.erase(s.name);
                set_changed = true;
            }
        }
        ImGui::PopID();
        if (set_changed) RebuildStaging(om, stg);

        if (g_ce_entity != kNoEntity) {
            if (auto location_it = stg->entity_location.find(g_ce_entity); location_it != stg->entity_location.end()) {
                ImGui::Separator();
                DrawEntityComponents(EditTarget{ ctx }, *location_it->second.archetype, location_it->second.row);
            }
        }

        ImGui::Separator();
        const SceneName target = om->GetActiveSceneName();
        ImGui::BeginDisabled(g_ce_entity == kNoEntity || target.empty());
        if (ImGui::Button("Create")) {
            std::vector<uint8_t> bytes = om->SaveScene(stg);
            cmd::Push<CommandId::CreateEntity>(ctx->GetInputManager(), target, std::move(bytes));
            om->DeleteEntity(stg, g_ce_entity);
            g_ce_entity = kNoEntity;
            g_ce_open = false;
        }
        ImGui::EndDisabled();
        if (target.empty()) { ImGui::SameLine(); ImGui::TextDisabled("(no active scene)"); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            if (g_ce_entity != kNoEntity) om->DeleteEntity(stg, g_ce_entity);
            g_ce_entity = kNoEntity;
            g_ce_open = false;
        }

        ImGui::EndChild();
    }
}

static void DrawUITree(UI_Manager* ui_manager, UINodeIndex n)
{
    const UINode* node = ui_manager->GetNode(n);
    if (!node) return;
    const std::string label = ui_manager->NodeLabel(n);

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen
                             | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (node->children.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
    const bool selected = (g_sel.kind == SelKind::UINode && g_sel.ui_node == n);
    if (selected) flags |= ImGuiTreeNodeFlags_Selected;

    const bool open = ImGui::TreeNodeEx(reinterpret_cast<void*>(static_cast<uintptr_t>(n.value)), flags, "%s", label.c_str());
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
        if (selected) g_sel = Selection{};
        else g_sel = Selection{ .kind = SelKind::UINode, .ui_node = n };
    }
    if (open) {
        for (size_t i = 0; i < node->children.size(); ++i)
            DrawUITree(ui_manager, node->children[i]);
        ImGui::TreePop();
    }
}

void UI_ImGui::DrawHierarchy(EngineContext* ctx)
{
    ImGui::SetNextWindowBgAlpha(kPanelBgAlpha);
    ImGui::Begin("Hierarchy");

    ImGui::Text("FPS: %.1f", ImGui::GetIO().Framerate);
    ImGui::Separator();

    ObjectManager* om = ctx->GetObjectManager();
    SceneData* scene = om->GetActiveScene();

    if (ImGui::CollapsingHeader("Scenes", ImGuiTreeNodeFlags_DefaultOpen))
    {
        const SceneName active = om->GetActiveSceneName();
        if (g_scene_dirs_time < 0.0 || ImGui::GetTime() - g_scene_dirs_time > 1.0) RescanSceneDirs();

        float name_width = ImGui::GetFontSize() * 6.0f;
        for (const std::string& name : g_scene_dirs) name_width = std::max(name_width, ImGui::CalcTextSize(name.c_str()).x);

        InputManager* im = ctx->GetInputManager();
        ImGui::SetNextItemWidth(name_width);
        ImGui::InputText("##new_scene", g_new_scene_name, sizeof(g_new_scene_name));
        ImGui::SameLine();
        ImGui::BeginDisabled(g_new_scene_name[0] == '\0');
        if (ImGui::SmallButton("Save##new_scene")) {
            cmd::Push<CommandId::SaveScene>(im, std::string(g_new_scene_name), UserPath(kScenesRoot));
            g_scene_dirs_time = -1.0;
        }
        ImGui::EndDisabled();

        for (const std::string& name : g_scene_dirs) {
            ImGui::PushID(name.c_str());
            ImGui::Selectable(name.c_str(), name == active, ImGuiSelectableFlags_None, ImVec2(name_width, 0.0f));
            ImGui::SameLine();
            ImGui::BeginDisabled(name != active);
            if (ImGui::SmallButton("Save"))
                cmd::Push<CommandId::SaveScene>(im, name, UserPath(kScenesRoot));
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::SmallButton("Load"))
                cmd::Push<CommandId::LoadScene>(im, name, UserPath(kScenesRoot));
            ImGui::PopID();
        }
    }

    if (!scene) {
        ImGui::TextDisabled("No active scene");
        ImGui::End();
        return;
    }

    if (ImGui::CollapsingHeader("Entities", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (ImGui::Button(g_ce_open ? "- create entity" : "+ create entity")) {
            g_ce_open = !g_ce_open;
            if (g_ce_open) {
                if (g_ce_checked.empty())
                    g_ce_checked = { "Transform", "Renderable" };
                if (g_ce_entity == kNoEntity) RebuildStaging(om, &g_ce_scene);
            }
        }
        if (g_ce_open) DrawCreateEntityForm(ctx, om);

        // Сигнатура и фильтры — свойства АРХЕТИПА, поэтому список собирается диапазонами, а не
        // сканом по энтити: пер-энтити проход на 1М стоил сотни мс на UI-потоке каждый кадр.
        struct EntRange { Archetype* arch; int base; };
        std::vector<EntRange> ranges;
        int total = 0;
        // Новый архетип на sim вставляется посреди обхода (WARNINGS.md, «Панель держит ссылку в живое состояние»).
        for (auto& [sig, arch] : scene->archetypes) {
            if (!arch.get_array<Positions>() || !arch.get_array<Renderable>()) continue;
            if (arch.get_array<EditorHiddenComponent>()) continue;
            if (arch.get_array<UIComponent>()) continue;
            if (arch.entities.empty()) continue;
            ranges.push_back({ &arch, total });
            total += safe_size_i(arch.entities.size());
        }
        ImGui::Text("entities: %d", total);

        const float row_h = ImGui::GetTextLineHeightWithSpacing();
        const int   rows  = std::max(1, std::min(total, kEntWindow));
        ImGui::BeginChild("ent_list", ImVec2(0.0f, row_h * rows + ImGui::GetStyle().FramePadding.y * 2.0f), true);

        ImGuiListClipper clipper;
        clipper.Begin(total, row_h);
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                const EntRange* r = nullptr;
                for (const EntRange& rr : ranges)
                    if (row < rr.base + safe_size_i(rr.arch->entities.size())) { r = &rr; break; }
                if (!r) break;
                Entity e = r->arch->entities[row - r->base];
                char label[32];
                snprintf(label, sizeof(label), "Entity %u", static_cast<unsigned>(e));
                bool selected = (g_sel.kind == SelKind::Entity && g_sel.entity == e);
                if (ImGui::Selectable(label, selected)) {
                    if (selected) g_sel = Selection{};
                    else g_sel = Selection{ .kind = SelKind::Entity, .entity = e };
                }
            }
        }
        ImGui::EndChild();
    }

    if (ImGui::CollapsingHeader("UI", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (ImGui::SmallButton("Load")) {
            // Загрузка нумерует узлы заново: выделение указало бы на чужой узел.
            if (g_sel.kind == SelKind::UINode) g_sel = Selection{};
            cmd::Push<CommandId::LoadUI>(ctx->GetInputManager());
        }
        ImGui::SameLine();
        UI_Manager* ui_manager = ctx->GetUIManager();
        ImGui::BeginDisabled(!ui_manager || !ui_manager->HasUnsavedChanges());
        if (ImGui::SmallButton("Save")) {
            // Save перезагружает файл с правками, и узлы нумеруются заново.
            if (g_sel.kind == SelKind::UINode) g_sel = Selection{};
            cmd::Push<CommandId::SaveUI>(ctx->GetInputManager());
        }
        ImGui::EndDisabled();

        if (ui_manager) {
            const UINodeIndex root = ui_manager->RootNode();
            if (!root) ImGui::TextDisabled("(no UI tree)");
            else DrawUITree(ui_manager, root);
        }
    }

    if (ImGui::CollapsingHeader("Lights"))
    {
        om->ForEach<Positions, SpotLightComponent>(scene,
            [&](Entity e, SoAElement<Positions>, SpotLightComponent&)
        {
            char label[32]; snprintf(label, sizeof(label), "Spot (e%u)", static_cast<unsigned>(e));
            bool selected = (g_sel.kind == SelKind::Entity && g_sel.entity == e);
            if (ImGui::Selectable(label, selected)) {
                if (selected) g_sel = Selection{};
                else g_sel = Selection{ .kind = SelKind::Entity, .entity = e };
            }
        });
        om->ForEach<Positions, SphereLightComponent>(scene,
            [&](Entity e, SoAElement<Positions>, SphereLightComponent&)
        {
            char label[32]; snprintf(label, sizeof(label), "Sphere (e%u)", static_cast<unsigned>(e));
            bool selected = (g_sel.kind == SelKind::Entity && g_sel.entity == e);
            if (ImGui::Selectable(label, selected)) {
                if (selected) g_sel = Selection{};
                else g_sel = Selection{ .kind = SelKind::Entity, .entity = e };
            }
        });
        om->ForEach<DirectLightComponent>(scene,
            [&](Entity e, DirectLightComponent&)
        {
            char label[32]; snprintf(label, sizeof(label), "Directional (e%u)", static_cast<unsigned>(e));
            bool selected = (g_sel.kind == SelKind::Entity && g_sel.entity == e);
            if (ImGui::Selectable(label, selected)) {
                if (selected) g_sel = Selection{};
                else g_sel = Selection{ .kind = SelKind::Entity, .entity = e };
            }
        });
    }

    if (ImGui::CollapsingHeader("Cameras"))
    {
        CameraManager* cm = ctx->GetCameraManager();
        // Камера, созданная на sim, переносит карту блоков deque посреди обхода
        // (WARNINGS.md, «Панель держит ссылку в живое состояние»).
        const int count = cm->CameraCount();
        const Camera* active = count > 0 ? cm->GetActiveCamera() : nullptr;
        for (int i = 0; i < count; ++i) {
            char label[32]; snprintf(label, sizeof(label), "Camera %d%s", i, cm->GetCamera(i) == active ? " (active)" : "");
            bool selected = (g_sel.kind == SelKind::Camera && g_sel.index == i);
            if (ImGui::Selectable(label, selected)) {
                if (selected) g_sel = Selection{};
                else g_sel = Selection{ .kind = SelKind::Camera, .index = i };
            }
        }
    }

    ImGui::End();
}

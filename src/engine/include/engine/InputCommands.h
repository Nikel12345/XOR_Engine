#pragma once
#include <array>
#include <string>
#include <vector>
#include <optional>
#include <cstdint>
#include <utility>
#include "ShaderTypes.h"
#include "Aliases.h"
#include "InputManager.h"
#include "UI_Index.h"
#include "UI_Style.h"

template<CommandId Id> struct CommandPayload;
template<CommandId Id> using CommandPayloadT = typename CommandPayload<Id>::type;

namespace cmd {

    template<CommandId Id, class... Args>
    void Push(InputManager* im, Args&&... args)
    {
        im->PushCommand(Id, new CommandPayloadT<Id>{ std::forward<Args>(args)... });
    }

    template<CommandId Id, class Fn>
    void Register(InputManager& im, Fn&& fn)
    {
        im.RegisterCommand(Id, [fn = std::forward<Fn>(fn)](EngineContext* ctx, const void* data)
        {
            const CommandPayloadT<Id>* payload = static_cast<const CommandPayloadT<Id>*>(data);
            fn(ctx, *payload);
            delete payload;
        });
    }

}

// Скаляры ниже — uint32_t, а не Entity/AnchorShift/ChannelConvention: заголовок не тянет ни ECS,
// ни ModelData/TextureData.

// Нагрузку полей схемы (FieldSpec::cmd) пушит generic-редактор компонентов РАНТАЙМНЫМ id —
// единственный путь мимо cmd::Push, то есть единственное место, где пару никто не проверит.
struct FieldEditCmd {
    uint32_t    entity;
    std::string component;
    std::string field;
    double      num = 0.0;
    std::string str;
};
template<> struct CommandPayload<CommandId::HideEntity>         { using type = FieldEditCmd; };

struct ModelLodPaths {
    std::string vertex_path;
    std::string index_path;
};
struct ModelLodCmd {
    std::string                  model;   // ссылка по имени; не читается, если заданы files
    float                        switch_px = 0.0f;
    std::optional<ModelLodPaths> files;
};

struct EntityModelCmd {
    uint32_t    entity;
    std::string model;
};
template<> struct CommandPayload<CommandId::SetEntityModel> { using type = EntityModelCmd; };

struct EntityMaterialCmd {
    uint32_t    entity;
    uint32_t    mat_index;
    uint32_t    lod;
    std::string material;
};
template<> struct CommandPayload<CommandId::SetEntityMaterial> { using type = EntityMaterialCmd; };

struct ShaderProgramNameCmd { std::string shader; };
template<> struct CommandPayload<CommandId::DeleteShader> { using type = ShaderProgramNameCmd; };

struct RecreateShaderCmd {
    std::string oldName;
    std::string newName;
    // Пустое поле = оставить прежнее.
    std::string vsName;
    std::string fsName;
    std::string passName;
    ShaderProgramDescription spd;
    std::vector<BufferDataName> vsBuffers;   // порядок = слоты бинда
    std::vector<BufferDataName> fsBuffers;
    std::vector<TextureSlotRole> slots;
};
template<> struct CommandPayload<CommandId::RecreateShader> { using type = RecreateShaderCmd; };

struct UpsertVertexShaderCmd   { std::string name, path, oldName, pool; std::vector<VertexFieldName> fields; ShaderDefines defines; };
template<> struct CommandPayload<CommandId::UpsertVertexShader> { using type = UpsertVertexShaderCmd; };
struct UpsertFragmentShaderCmd { std::string name, path, oldName; ShaderDefines defines; };
template<> struct CommandPayload<CommandId::UpsertFragmentShader> { using type = UpsertFragmentShaderCmd; };
struct UpsertComputeShaderCmd  { std::string name, path, oldName; ShaderDefines defines; };
template<> struct CommandPayload<CommandId::UpsertComputeShader> { using type = UpsertComputeShaderCmd; };
struct ShaderDataNameCmd       { std::string name; };
template<> struct CommandPayload<CommandId::DeleteVertexShader>   { using type = ShaderDataNameCmd; };
template<> struct CommandPayload<CommandId::DeleteFragmentShader> { using type = ShaderDataNameCmd; };
template<> struct CommandPayload<CommandId::DeleteComputeShader>  { using type = ShaderDataNameCmd; };

struct UpsertModelCmd {
    std::string name;
    std::string model_path;
    std::string index_path;
    uint32_t    anchor = 0;
    std::string old_name;   // != name → переименование ячейки реестра
    std::string pool;
    std::vector<ModelLodCmd> lods;
};
template<> struct CommandPayload<CommandId::UpsertModel> { using type = UpsertModelCmd; };

struct CreateMaterialCmd { std::string name; };
template<> struct CommandPayload<CommandId::CreateMaterial> { using type = CreateMaterialCmd; };

struct RenameMaterialCmd { std::string oldName; std::string newName; };
template<> struct CommandPayload<CommandId::RenameMaterial> { using type = RenameMaterialCmd; };

struct MaterialShaderCmd {
    std::string material;
    std::string shader;
};
template<> struct CommandPayload<CommandId::AddMaterialShader>    { using type = MaterialShaderCmd; };
template<> struct CommandPayload<CommandId::RemoveMaterialShader> { using type = MaterialShaderCmd; };

struct MaterialParamsTypeCmd {
    std::string material;
    std::string shader;
    std::string params_type;   // пусто — снять тип вместе с блобом
};
template<> struct CommandPayload<CommandId::SetMaterialParamsType> { using type = MaterialParamsTypeCmd; };

struct UpsertTextureCmd {
    std::string name;
    std::string atlas;
    std::string path;
    uint32_t    conv = 0;
    std::string old_name;   // != name → переименование (старую снять)
    // Кубмапа-крест 4x3. Приходит из формы, а НЕ выводится из типа атласа: атлас выбирает тот же
    // человек, и молча менять смысл его выбора команда не должна.
    bool        cube = false;
};
template<> struct CommandPayload<CommandId::UpsertTexture> { using type = UpsertTextureCmd; };

struct DeleteTextureCmd { std::string name; };
template<> struct CommandPayload<CommandId::DeleteTexture> { using type = DeleteTextureCmd; };

struct SetMaterialTextureCmd {
    std::string material;
    uint32_t    role;
    uint32_t    variant;   // 0 — дефолт, то, что рисуется без переключения
    std::string texture;
};
template<> struct CommandPayload<CommandId::SetMaterialTexture> { using type = SetMaterialTextureCmd; };

struct MaterialVariantCmd {
    std::string material;
    uint32_t    role;
    uint32_t    variant;   // у Add игнорируется (всегда в конец), у Remove — что убрать
};
template<> struct CommandPayload<CommandId::AddMaterialTextureVariant>    { using type = MaterialVariantCmd; };
template<> struct CommandPayload<CommandId::RemoveMaterialTextureVariant> { using type = MaterialVariantCmd; };

struct EntityTextureVariantCmd {
    uint32_t entity;
    uint32_t mat_index;   // какой материал сущности (= submesh.material_index)
    uint32_t role;
    uint32_t variant;     // 0 = дефолт; запись нуля УБИРАЕТ пару из states (список разреженный)
};
template<> struct CommandPayload<CommandId::SetEntityTextureVariant> { using type = EntityTextureVariantCmd; };

struct SceneIOCmd {
    std::string scene;
    std::string path;
    std::string slot;
};
template<> struct CommandPayload<CommandId::SaveScene> { using type = SceneIOCmd; };
template<> struct CommandPayload<CommandId::LoadScene> { using type = SceneIOCmd; };

struct UILoadCmd {};
template<> struct CommandPayload<CommandId::LoadUI> { using type = UILoadCmd; };

struct UISaveCmd {};
template<> struct CommandPayload<CommandId::SaveUI> { using type = UISaveCmd; };

struct CreateEntityCmd {
    std::string          scene;
    std::vector<uint8_t> sheaf;   // черновик формы создания, записанный ObjectManager::SaveScene
};
template<> struct CommandPayload<CommandId::CreateEntity> { using type = CreateEntityCmd; };

struct SetTransformCmd {
    uint32_t entity;
    float    matrix[16];   // мировой трансформ в column-major раскладке glm (то, что даёт ImGuizmo)
};
template<> struct CommandPayload<CommandId::SetTransform> { using type = SetTransformCmd; };

struct UINodeNudgeCmd {
    UINodeIndex node;
    float       ddx, ddy, ddz;   // XY в пикселях раскладки (не NDC), Z — bias слоя
};
template<> struct CommandPayload<CommandId::NudgeUINode> { using type = UINodeNudgeCmd; };

struct UINodeTransformCmd {
    UINodeIndex node;
    float       matrix[16];
};
template<> struct CommandPayload<CommandId::SetUINodeTransform> { using type = UINodeTransformCmd; };

struct UINodeStyleCmd {
    UINodeIndex node;
    UIStyle     style;
};
template<> struct CommandPayload<CommandId::SetUINodeStyle> { using type = UINodeStyleCmd; };

struct UINodeMaterialCmd {
    UINodeIndex node;
    std::string material;   // "" — снять материал
};
template<> struct CommandPayload<CommandId::SetUINodeMaterial> { using type = UINodeMaterialCmd; };

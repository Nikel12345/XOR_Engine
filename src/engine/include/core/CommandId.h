#pragma once
#include <cstdint>

// Лист без зависимостей: его видит EngineEcs (FieldSpec::cmd), а нагрузки команд — уровнем выше,
// в InputCommands.h. Слить их в один заголовок значит утянуть туда же весь словарь структур.
enum class CommandId : uint32_t {
    None,

    DeleteEntity,
    HideEntity,
    SetEntityModel,
    SetEntityMaterial,
    SaveScene,
    LoadScene,
    SetMaterialTexture,
    UpsertTexture,
    DeleteTexture,
    CreateMaterial,
    AddMaterialShader,
    RemoveMaterialShader,
    SetMaterialParamsType,
    AddMaterialTextureVariant,
    RemoveMaterialTextureVariant,
    SetEntityTextureVariant,
    RenameMaterial,
    UpsertModel,
    UpsertLodChain,
    DeleteLodChain,
    DeleteShader,
    RecreateShader,
    UpsertVertexShader,
    UpsertFragmentShader,
    UpsertComputeShader,
    DeleteVertexShader,
    DeleteFragmentShader,
    DeleteComputeShader,
    CreateEntity,
    NudgeUINode,
    SetUINodeTransform,
    SetUINodeStyle,
    SetUINodeMaterial,
    LoadUI,
    SaveUI,

    COUNT
};

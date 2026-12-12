#pragma once
#include <cstdint>
#include <functional>

struct TextureIdTag;
struct AtlasIdTag;
struct MaterialIdTag;
struct ModelIdTag;
struct LodChainIdTag;
struct ShaderProgramIdTag;
struct ComputeProgramIdTag;
struct VertexShaderIdTag;
struct FragmentShaderIdTag;
struct ComputeShaderIdTag;
struct RecipeIdTag;
struct FontIdTag;
struct UIVarIdTag;
struct BufferIdTag;
struct RenderPassIdTag;
struct ComputePassIdTag;
struct BlitPassIdTag;
struct PushKindIdTag;
struct VertexFieldIdTag;

// -1, а не 0: нулевая ячейка реестра — обычный ресурс, заглушки под «ссылки нет» в нём нет.
template <class Tag>
struct ResourceId {
	int32_t v = -1;
	explicit operator bool() const { return v >= 0; }
	bool operator==(const ResourceId&) const = default;
};

template <class Tag> struct std::hash<ResourceId<Tag>> {
	size_t operator()(ResourceId<Tag> id) const noexcept { return std::hash<int32_t>{}(id.v); }
};

using TextureId        = ResourceId<TextureIdTag>;
using AtlasId          = ResourceId<AtlasIdTag>;
using MaterialId       = ResourceId<MaterialIdTag>;
using ModelId          = ResourceId<ModelIdTag>;
using LodChainId       = ResourceId<LodChainIdTag>;
using ShaderProgramId  = ResourceId<ShaderProgramIdTag>;
using ComputeProgramId = ResourceId<ComputeProgramIdTag>;
using VertexShaderId   = ResourceId<VertexShaderIdTag>;
using FragmentShaderId = ResourceId<FragmentShaderIdTag>;
using ComputeShaderId  = ResourceId<ComputeShaderIdTag>;
using RecipeId         = ResourceId<RecipeIdTag>;
using FontId           = ResourceId<FontIdTag>;
using UIVarId          = ResourceId<UIVarIdTag>;
using BufferId         = ResourceId<BufferIdTag>;
using RenderPassId     = ResourceId<RenderPassIdTag>;
using ComputePassId    = ResourceId<ComputePassIdTag>;
using BlitPassId       = ResourceId<BlitPassIdTag>;
using PushKindId       = ResourceId<PushKindIdTag>;
// Номер поля внутри своего пула геометрии: в чужом пуле тот же номер — другое поле.
using VertexFieldId    = ResourceId<VertexFieldIdTag>;

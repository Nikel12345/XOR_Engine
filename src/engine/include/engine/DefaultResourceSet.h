#pragma once

class EngineContext;
class BufferManager;
class TextureManager;

namespace DefaultBuffersNames {
	inline constexpr const char* DEFAULT_TRANSFORM_BUFFER = "DefaultTransformBuffer";
	inline constexpr const char* DEFAULT_CAMERA_BUFFER = "cameraBuffer";
	inline constexpr const char* DEFAULT_LIGHT_BUFFER = "lightBuffer";
	inline constexpr const char* DEFAULT_POSITION_INDEX_BUFFER = "DefaultPositionIndexBuffer";
	inline constexpr const char* DEFAULT_INSTANCE_BUFFER = "DefaultInstanceBuffer";
	inline constexpr const char* DEFAULT_LIGHT_CAMERA_BUFFER = "DefaultLightCameraBuffer";

	inline constexpr const char* DEFAULT_TEX_STATE_RANK_BUFFER   = "DefaultTexStateRankBuffer";
	inline constexpr const char* DEFAULT_TEX_STATE_INDEX_BUFFER  = "DefaultTexStateIndexBuffer";
	inline constexpr const char* DEFAULT_TEX_STATE_BUFFER        = "DefaultTexStateBuffer";

	inline constexpr const char* DEFAULT_OUT_PIB_BUFFER = "DefaultOutPibBuffer";
	inline constexpr const char* DEFAULT_CULL_COUNTERS_BUFFER = "DefaultCullCountersBuffer";
	inline constexpr const char* DEFAULT_CULL_RECORD_TO_GROUP_BUFFER = "DefaultCullRecordToGroupBuffer";
	inline constexpr const char* DEFAULT_CULL_GROUP_LAYOUT_BUFFER = "DefaultCullGroupLayoutBuffer";
	inline constexpr const char* DEFAULT_CULL_COMMAND_TO_GROUP_LEVEL_BUFFER = "DefaultCullCommandToGroupLevelBuffer";
	inline constexpr const char* DEFAULT_CULL_MODEL_BUFFER = "DefaultCullModelBuffer";

	inline constexpr const char* UI_TEXT_RANK_BUFFER     = "UITextRank";
	inline constexpr const char* UI_TEXT_INDEX_BUFFER    = "UITextIndex";
	inline constexpr const char* UI_TEXT_BUFFER          = "UITextBuffer";

	inline constexpr const char* UI_CLIP_RANK_BUFFER     = "UIClipRank";
	inline constexpr const char* UI_CLIP_INDEX_BUFFER    = "UIClipIndex";
	inline constexpr const char* UI_CLIP_RECT_BUFFER     = "UIClipRect";

	inline constexpr const char* UI_FONT_UVL_BUFFER      = "FontUVL";
};

namespace DefaultSamplersNames {
	inline constexpr const char* DEFAULT_SAMPLER = "DefaultSampler";
	inline constexpr const char* DEFAULT_SHADOW_SAMPLER = "DefaultShadowSampler";
	inline constexpr const char* VSM_SAMPLER = "VsmSampler";
	inline constexpr const char* ENV_SAMPLER = "EnvSampler";
	inline constexpr const char* SIMPLE_SAMPLER = "SimpleSampler";
};

namespace DefaultAtlasNames {
	inline constexpr const char* TEXT_ATLAS = "TextAtlas";
};

namespace DefaultResourceSet
{
    void SetDefaultResources(EngineContext* ctx);
    void CreateDefaultBuffers(BufferManager* bm);
    void CreateDefaultTextureResources(TextureManager* tm);
}

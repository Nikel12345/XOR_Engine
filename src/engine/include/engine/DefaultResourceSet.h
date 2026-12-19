#pragma once
#include <SDL3/SDL_gpu.h>

class EngineContext;
class BufferManager;
class TextureManager;
class UI_Manager;
struct EngineConfig;
enum class WindowMode : uint8_t;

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

// Переменные UI с настройками движка для игрока; значения — словами, которые подставляются в ui.html.
namespace DefaultSettingsNames {
	inline constexpr const char* FPS_LIMIT     = "engine_fps_limit";       // число, 0 — без лимита
	inline constexpr const char* PRESENT_MODE  = "engine_present_mode";    // vsync / mailbox / immediate
	inline constexpr const char* WINDOW_WIDTH     = "engine_window_width";
	inline constexpr const char* WINDOW_HEIGHT    = "engine_window_height";
	inline constexpr const char* WINDOW_MODE      = "engine_window_mode";      // windowed / borderless / fullscreen
	inline constexpr const char* WINDOW_MAXIMIZED = "engine_window_maximized"; // on / off, пишет только окно

	const char* PresentModeName(SDL_GPUPresentMode mode);
	const char* WindowModeName(WindowMode mode);
};

namespace DefaultResourceSet
{
    void SetDefaultResources(EngineContext* ctx);
    void SetDefaultSettings(UI_Manager* ui, const EngineConfig& cfg);
    void CreateDefaultBuffers(BufferManager* bm);
    void CreateDefaultTextureResources(TextureManager* tm);
}

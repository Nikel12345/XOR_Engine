#pragma once
#include <SDL3/SDL.h>
#include <vector>
#include <string>
#include <algorithm>
#include <cstddef>
#include <deque>
#include <string_view>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <functional>
#include "config.h"
#include "TransferManager.h"
#include "TextureData.h"
#include "ResourceTags.h"
#include "PreviewPacker.h"
#include "ResourceRegistry.h"
#include "CpuUploadBuffer.h"

struct UploadTaskTexture {
	SDL_GPUTextureRegion dst{};
	UploadRegion region;
	std::string name;
	TextureId id;
	TextureHandle* target_handle = nullptr;
	TextureAtlas* atlas = nullptr;
	TextureData placement{};
	Uint32 preview_x = 0, preview_y = 0;
	Uint32 offset = 0;
	// size и dst.w/dst.h — в transfer-буфере, width/height — в регионе; у мип-атласа первые больше на рамку.
	Uint32 size = 0;
	Uint32 width = 0, height = 0, pitch = 0;
	Uint32 layer_span = 1;
	UploadStage stage = UploadStage::Waiting;
};


struct AtlasPacker;

struct TextureCell {
	std::string name;
	std::shared_ptr<TextureHandle> object;
};
struct AtlasCell {
	std::string name;
	std::unique_ptr<TextureAtlas> object;
};

using TextureRegistry = ResourceRegistry<TextureCell, TextureId>;
using AtlasRegistry   = ResourceRegistry<AtlasCell, AtlasId>;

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

struct PendingTextureDestroy {
	SDL_GPUTexture* tex;
	uint64_t ready_at = 0;
};

struct SceneTextureEntry {
	std::string name;
	std::string atlas;
	std::string path;
	ChannelConvention conv = ChannelConvention::AsIs;
	bool cube = false;
};

class TextureManager
{
public:
	TextureManager(SDL_GPUDevice* device);

	TextureAtlas* CreateTextureAtlas(const std::string& name, SDL_GPUTextureCreateInfo tci, SDL_GPUSampler* sampler, ResourceTag tags = ResourceTag::None);
	TextureAtlas* CreateTextureAtlas(const std::string& name, TextureAtlas* existing_atlas, SDL_GPUSampler* sampler, ResourceTag tags = ResourceTag::None);
	TextureHandle* CreateTexture(const std::string& name, const std::string& atlas_name, uint32_t w, uint32_t h, UploadRegion pixels, uint32_t layer_span = 1, ResourceTag tags = ResourceTag::None);
	TextureHandle* CreateTexture(const std::string& name, TextureAtlas* atlas, uint32_t w, uint32_t h, UploadRegion pixels, uint32_t layer_span = 1, ResourceTag tags = ResourceTag::None);

	UploadRegion ReserveUpload(uint32_t size) { return upload_buffer.Reserve(size); }
	// Указатель живёт до следующего ReserveUpload: рост буфера переаллоцирует его.
	std::byte*   UploadBytes(UploadRegion region) { return upload_buffer.Bytes(region); }
	void         ReleaseUpload(UploadRegion region) { upload_buffer.Release(region); }

	SDL_GPUTexture* CreateGPU_Texture(SDL_GPUTextureCreateInfo tci);

	UploadRegion SurfaceToPixels(SDL_Surface* surface, SDL_PixelFormat format);


	void BakePending();

	void GenerateMipmaps(SDL_GPUCommandBuffer* cb);

	TransferBufferData* ExecuteUploadTasks(SDL_GPUCopyPass* copy_pass, TransferManager* trm);

	void RequestAtlasUploads(const TextureAtlas* atlas);
	void PackAtlases() { _ReleasePendingRegions(); _BuildUploadTasks(); }

	SDL_GPUSampler* CreateSampler(const std::string& name, SDL_GPUSamplerCreateInfo sci);
	SDL_GPUSampler* GetSampler(const std::string& name, bool no_log = false);

	void BindGPUFragmentSamplers(SDL_GPURenderPass* rp, Uint32 first_slot, const std::vector<TextureAtlas*>& atlases) const;
	
	void DeleteTexture(SDL_GPUTexture* texture);

	bool DeleteTextureHandle(TextureId id, NameSlot slot);
	bool RenameTexture(TextureId id, const std::string& new_name);
	bool MoveTexture(TextureId from, TextureId to);

	size_t LoadSceneTextures(const std::vector<SceneTextureEntry>& entries,
		const std::function<TextureHandle*(const SceneTextureEntry&)>& create_from_file);

	size_t ClearSceneTextures();

	void QueueDeleteTexture(SDL_GPUTexture* texture);
	void TrashTextures(uint64_t fences_done);
	void TrashGrownTextures(uint64_t fences_done);

	using TextureResizeFunc = std::function<void(TextureManager&, uint32_t new_width, uint32_t new_height)>;
	void CreateResizeInstruction(const std::string& key, TextureResizeFunc fn);
	void ExecuteResizeInstructions(uint32_t new_width, uint32_t new_height);

	void RecreateAtlasTexture(TextureAtlas* atlas, SDL_GPUTextureCreateInfo tci);

	bool IsDirty() const {
		return std::ranges::any_of(texture_upload_tasks,
				[](const UploadTaskTexture& task) { return task.stage != UploadStage::Waiting; })
			|| !mip_tasks.empty() || preview.HasPendingBlits();
	}

	void BlitPendingPreviews(SDL_GPUCommandBuffer* cb) { preview.Blit(cb); }
	SDL_GPUTexture* GetPreviewAtlasTexture() const { return preview.Texture(); }
	PreviewPacker::UV GetPreviewUV(TextureId id) const { return preview.GetUV(id); }
	void ReleasePreview(TextureId id) { preview.Release(id); }

	~TextureManager();

public:
	const TextureHandle* GetTextureHandle(TextureId id) const { return handles_data.Get(id); }
	const TextureHandle* GetTextureHandle(const std::string& name, bool no_log = false) const {
		const TextureHandle* h = handles_data.Get(handles_data.Find(name));
		if (!h && !no_log) Log::Warn("Texture '{}' not found.", name);
		return h;
	}
	TextureId          TextureIdOf(const std::string& name) const { return handles_data.Find(name); }
	TextureId          InternTexture(const std::string& name)     { return handles_data.Intern(name); }
	const std::string& TextureNameOf(TextureId id) const          { return handles_data.NameOf(id); }
	const TextureRegistry& Textures() const { return handles_data; }

	TextureAtlas* GetTextureAtlas(AtlasId id) const { return atlases_data.Get(id); }
	TextureAtlas* GetTextureAtlas(const std::string& name, bool no_log = false) const {
		TextureAtlas* a = atlases_data.Get(atlases_data.Find(name));
		if (!a && !no_log) Log::Warn("Texture atlas '{}' not found.", name);
		return a;
	}
	AtlasId            AtlasIdOf(const std::string& name) const { return atlases_data.Find(name); }
	AtlasId            InternAtlas(const std::string& name)     { return atlases_data.Intern(name); }
	const std::string& AtlasNameOf(AtlasId id) const            { return atlases_data.NameOf(id); }
	const std::string& AtlasNameOf(const TextureAtlas* atlas) const {
		for (int32_t i = 0; i < atlases_data.Count(); ++i)
			if (atlases_data.At(i).object.get() == atlas) return atlases_data.At(i).name;
		return atlases_data.NameOf(AtlasId{});
	}
	const AtlasRegistry& Atlases() const { return atlases_data; }
private:
	void CreateUploadTask(TextureId id, TextureHandle* handle, uint32_t w, uint32_t h, UploadRegion pixels, const std::string& name, uint32_t layer_span);

	void _ReleasePendingRegions();
	void _BuildUploadTasks();
	bool _PlaceTask(UploadTaskTexture& task);
	void _CommitUploadTasks();
	void _ReleasePlacement(TextureAtlas* atlas, const TextureData& placement);
	void _EnsureAtlasCapacity(SDL_GPUCopyPass* copy_pass, TextureAtlas* atlas, Uint32 required_layers);
	void _GiveTextureToSharers(const TextureAtlas* source);
	AtlasRegistry atlases_data;
	TextureRegistry handles_data;
	std::unordered_map<std::string, SDL_GPUSampler*> samplers_data;
	std::unordered_map<TextureAtlas*, std::unique_ptr<AtlasPacker>> atlas_packers;

	std::vector<std::pair<TextureAtlas*, uint32_t>> pending_region_release_;

	std::unordered_set<SDL_GPUTexture*> mip_tasks;
	std::vector<UploadTaskTexture> texture_upload_tasks;
	CpuUploadBuffer upload_buffer;

	PreviewPacker preview;

	std::unordered_map<std::string, TextureResizeFunc> resize_instructions_;

	std::deque<PendingTextureDestroy> texture_trash;
	std::deque<PendingTextureDestroy> grown_texture_trash;


	std::vector<TextureAtlas*> pending_atlas_bakes;

	SDL_GPUDevice* dev = nullptr;
};


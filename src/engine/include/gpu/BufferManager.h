#pragma once
#pragma warning(disable: 26495)
#include <functional>
#include <deque>
#include <string_view>
#include <string>
#include <span>
#include <unordered_map>
#include <memory>
#include <atomic>
#include "Aliases.h"
#include "ResourceRegistry.h"
#include "TransferManager.h"
#include "BufferData.h"
#include "BufferUpdateStruct.h"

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

	inline constexpr const char* DEFAULT_INDIRECT_BUFFER = "DefaultIndirectBuffer";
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

struct PendingDestroy {
	SDL_GPUBuffer* buf;
	uint64_t ready_at = 0;
};

struct BufferDataCell { std::string name; std::unique_ptr<BufferData> object; };
using BufferDataRegistry = ResourceRegistry<BufferDataCell, BufferId>;

class BufferManager
{
public:
	BufferManager(SDL_GPUDevice* device);
	BufferData* CreateBufferData(const BufferDataName& name, Uint32 size, BufferDataType type, ResizeBehaviour resize_behaviour = ResizeBehaviour::RESIZE_ONLY, ResourceTag tags = ResourceTag::None);

	void BakePending();

	void CreatePrePassUpdateInstruction(BufferData& buffer_data, UpdateInstructionUpdaterFunc fn, UpdateInstructionSizeFunc size_fn);
	void CreatePrePassUpdateInstruction(const BufferDataName& name, UpdateInstructionUpdaterFunc fn, UpdateInstructionSizeFunc size_fn);

	// updater не зовётся в двух случаях: size_fn вернула 0 (этим и выражают гейт по ревизии) и
	// у буфера ещё нет тела — BakePending не создал его, пока usage никто не объявил. Во втором
	// случае инструкция пропускается целиком и оживает сама, как только тело появится.
	void CreateUpdateInstruction(BufferData& buffer_data, UpdateInstructionUpdaterFunc fn, UpdateInstructionSizeFunc size_fn, UpdateInstructionOffsetFunc offset_fn = nullptr);
	void CreateUpdateInstruction(const BufferDataName& name, UpdateInstructionUpdaterFunc fn, UpdateInstructionSizeFunc size_fn, UpdateInstructionOffsetFunc offset_fn = nullptr);

	void CreateReadBackInstruction(BufferData& buffer_data, ReadBackInstructionReaderFunc fn, ReadBackInstructionSizeFunc size_fn);
	void CreateReadBackInstruction(const BufferDataName& name, ReadBackInstructionReaderFunc fn, ReadBackInstructionSizeFunc size_fn);

	void CreatePostReadbackUpdateInstruction(BufferData& buffer_data, UpdateInstructionUpdaterFunc fn, UpdateInstructionSizeFunc size_fn);
	void CreatePostReadbackUpdateInstruction(const BufferDataName& name, UpdateInstructionUpdaterFunc fn, UpdateInstructionSizeFunc size_fn);

	TransferBufferData* ExecutePrePassUpdateInstruction(SDL_GPUCopyPass* cp, TransferManager* trm);
	void ExecutePrePassUploadTasks(SDL_GPUCopyPass* cp, uint8_t idx);

	TransferBufferData* ExecuteUpdateInstructions(SDL_GPUCopyPass* cp, TransferManager* trm);
	void ExecuteUploadTasks(SDL_GPUCopyPass* cp, uint8_t idx);

	TransferBufferData* ExecuteReadBackInstructionsSize(TransferManager* trm);
	void ExecuteDownloadTasks(SDL_GPUCopyPass* cp, uint8_t idx);
	void ExecuteReadBackInstructionsReader();

	TransferBufferData* ExecutePostReadbackInstructions(SDL_GPUCopyPass* cp, TransferManager* trm);
	void ExecutePostreadBackUploadTasks(SDL_GPUCopyPass* cp, uint8_t idx);

	bool BindGPUIndexBuffer(SDL_GPURenderPass* rp, const BufferData* buffer_data, Uint32 offset);
	bool BindGPUVertexBuffers(SDL_GPURenderPass* rp, const std::vector<BufferData*>& buffers_data);
	void BindGPUVertexStorageBuffers(SDL_GPURenderPass* rp, Uint32 offset, const std::vector<BufferData*>& buffers_data, uint8_t render_frame);
	void BindGPUVertexStorageBuffers(SDL_GPURenderPass* rp, Uint32 offset, std::initializer_list<const char*> names, uint8_t render_frame);

	void BindGPUFragmentStorageBuffers(SDL_GPURenderPass* rp, Uint32 slot, const std::vector<BufferData*>& buffers_data, uint8_t render_frame);
	void BindGPUFragmentStorageBuffers(SDL_GPURenderPass* rp, Uint32 slot, std::initializer_list<const char*> names, uint8_t render_frame);
	std::vector<SDL_GPUStorageBufferReadWriteBinding> BuildBindGPUComputeRWBuffers(const std::vector<BufferData*>& buffers_data, uint8_t render_frame);
	std::vector<SDL_GPUStorageBufferReadWriteBinding> BuildBindGPUComputeRWBuffers(std::initializer_list<const char*> names, uint8_t render_frame);

	void BindGPUComputeRO_Buffers(SDL_GPUComputePass* cmp, uint32_t slot, const std::vector<BufferData*>& buffers_data, uint8_t frame);

	void UploadToTransferBuffer(UploadTask* task, Uint32 size, const void* data);
	// ⚠️ ПО УМОЛЧАНИЮ НЕ ИСПОЛЬЗУЙ (в т.ч. нейросети): это перф-КОМПРОМИСС для ГОРЯЧЕГО пути с
	// большими объёмами (transform/instance/bound-sphere — тысячи-миллионы строк за кадр), где
	// лишний memcpy и промежуточный буфер реально стоят. Для обычной/редкой заливки бери
	// UploadToTransferBuffer — проще и безопаснее. Подводные камни прямого указателя: mapped-память
	// может быть write-combined (ТОЛЬКО писать, не читать — чтение медленное/некогерентное), и легко
	// ошибиться с размером/выравниванием (никто не проверит за тебя).
	void* AcquireTransferWritePtr(UploadTask* task, Uint32 size);
	std::span<const std::byte> ReadFromTransferBuffer(ReadBackTask* task, uint32_t size);

	void TrashBuffers(uint64_t fences_done);

	BufferData* GetBufferData(BufferId id) const { return buffers_data.Get(id); }
	BufferData* GetBufferData(const BufferDataName& name, bool no_log = false);
	BufferId           BufferIdOf(const BufferDataName& name) const { return buffers_data.Find(name); }
	const std::string& BufferNameOf(BufferId id) const               { return buffers_data.NameOf(id); }
	const BufferDataRegistry& GetBuffersData() const { return buffers_data; }
	~BufferManager();

	std::atomic<uint8_t> logic_index{ 0 };

	inline SDL_GPUBuffer* _GetGPUBufferForFrame(const BufferData* data, uint8_t any_frame) const
	{
		if (!data) return nullptr;
		return data->buffers[data->type == BufferDataType::Static ? 0 : any_frame];
	};

private:
	void _CreateUpdateInstruction(BufferData* buffer_data, std::vector<UpdateInstruction>& target_vector, UpdateInstructionUpdaterFunc fn = nullptr, UpdateInstructionSizeFunc size_fn = nullptr, UpdateInstructionOffsetFunc offset_fn = nullptr);
	TransferBufferData* _ExecuteUpdateInstructions(SDL_GPUCopyPass* cp, TransferManager* trm, std::vector<UpdateInstruction>& target_instr_vector, std::vector<UploadTask>& target_task_vector);
	TransferBufferData* _BuildUploadTasks(SDL_GPUCopyPass* cp, TransferManager* trm, std::vector<UploadTask>& target_vector);
	TransferBufferData* _BuildDownloadTasks(TransferManager* trm);
	void _ExecuteUploadTasks(SDL_GPUCopyPass* cp, std::vector<UploadTask>& target_vector, uint8_t idx);

	SDL_GPUBuffer* CreateBuffer(Uint32 size, SDL_GPUBufferUsageFlags usage);

	SDL_GPUDevice* dev = nullptr;
	std::vector<BufferData*> pending_bakes;
	BufferDataRegistry buffers_data;

	std::vector<UploadTask> prepass_upload_tasks;
	std::vector<UploadTask> post_readback_upload_tasks;
	std::vector<UploadTask> upload_tasks;
	std::vector<ReadBackTask> download_tasks;

	std::vector<UpdateInstruction> prepass_update_instructions;
	std::vector<UpdateInstruction> post_readback_update_instructions;
	std::vector<UpdateInstruction> update_instructions;
	std::vector<ReadBackInstruction> readback_instructions;

	std::deque<PendingDestroy> trash;

	// Потокобезопасность — EnsureBufferCapacity:
	//
	// ЗАПРЕЩЕНО: один BufferData* в Undepended UI + любом Depended UI
	//   → Undepended (update_instructions)  || Depended (prepass_update_instructions)
	//   → Undepended (update_instructions)  || Depended (post_readback_instructions)
	//
	// РАЗРЕШЕНО: один BufferData* внутри Depended UI
	//   → prepass_update_instructions → ... → post_readback_instructions
	//   Гарантировано последовательным выполнением PrepareFuncPrepassDepended
	
	// THREAD SAFETY — EnsureBufferCapacity:
	// PROHIBITED: One BufferData* in an Undependent UI + any Depended UI
	// → Undependent (update_instructions) || Depended (prepass_update_instructions)
	// → Undependent (update_instructions) || Depended (post_readback_instructions)
	//
	// ALLOWED: One BufferData* within a Depended UI
	// → prepass_update_instructions → ... → post_readback_instructions
	// Guaranteed by sequential execution of PrepareFuncPrepassDepended
	void EnsureBufferCapacity(SDL_GPUCopyPass* cp, BufferData* buffer_data, Uint32 size, uint8_t idx);
};


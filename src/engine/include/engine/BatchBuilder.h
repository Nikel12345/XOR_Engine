#pragma once
#include <vector>
#include <memory>
#include <atomic>
#include <string>
#include <cstdint>
#include "config.h"
#include "ResourceId.h"
#include "BatchData.h"
#include "DrawPopulation.h"

namespace RenderSnap { struct ComputeLayout; }

class ObjectManager;
class PipeManager;
class PassManager;
class TextureManager;
class ShaderManager;
class BufferManager;
class ModelManager;
class MaterialManager;
struct SceneData;
struct MatSpLayout;
struct Material;
struct SpBinding;

class BatchBuilder {
public:
	BatchBuilder();
	void UpdateRenderBatches(PipeManager* pm, PassManager* pass_manager, ObjectManager* om,
		TextureManager* tm, ShaderManager* sm, BufferManager* bm,
		ModelManager* mdm, MaterialManager* mtm, DrawPopulation* population, SceneData* scene);
	void BuildComputeBatches(PassManager* pass_manager, PipeManager* pm, ShaderManager* sm,
		BufferManager* bm, TextureManager* tm);

	uint64_t BatchesRevision() const { return batches_revision; }
	uint64_t RebuildEpoch() const { return rebuild_epoch; }
	void SetDirtyBatches(bool state) { dirty_batches = state; };
	void SetDirtyComputeBatches(bool state) { dirty_compute_batches = state; }

	const std::vector<PassBatches>& GetPassBatches() const;

	void StampLayoutSnapshot(uint8_t slot);
	// Счётчиков по всей раскладке здесь нет намеренно: размеры буферов, диспатчи и смещения дроу
	// считаются ПО ПРОХОДАМ (PassManager::StampRegions), а сумма по всем проходам ни для одного из
	// них не ответ.
	const BatchLayout* AskLayout(uint8_t slot) const { return slot_layouts[slot].get(); }

	void StampComputeSnapshot(uint8_t slot);
	const RenderSnap::ComputeLayout* AskComputeLayout(uint8_t slot) const { return slot_compute_layouts[slot].get(); }

	void SetDummyTexture(const std::string& name, TextureManager* tm);
	TextureId DummyTexture() const { return dummy_texture; }
	void SetFallbackShader(ShaderProgramId id) { fallback_sp = id; };

private:
	void BuildRenderBatches(PipeManager* pm, PassManager* pass_manager, TextureManager* tm,
		ShaderManager* sm, BufferManager* bm, ModelManager* mdm, MaterialManager* mtm, const DrawPopulation& population);

	MatSpLayout BuildMatSpLayout(PipeManager* pm, PassManager* pass_manager, TextureManager* tm,
		ShaderManager* sm, const Material& material, const std::string& material_name, const SpBinding& binding) const;

	TextureId dummy_texture;
	ShaderProgramId fallback_sp;

	InstanceGroupTable group_table;

	std::shared_ptr<const BatchLayout> current_layout;
	std::shared_ptr<const BatchLayout> slot_layouts[BUFFERING_LEVEL];

	std::shared_ptr<const RenderSnap::ComputeLayout> current_compute_layout;
	std::shared_ptr<const RenderSnap::ComputeLayout> slot_compute_layouts[BUFFERING_LEVEL];

	uint64_t batches_revision = 0;
	uint64_t rebuild_epoch = 0;
	std::atomic<bool> dirty_batches{ true };
	std::atomic<bool> dirty_compute_batches{ true };
};

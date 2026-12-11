#include "PCH.h"
#include "BaseComponents.h"
#include "UI_DataModule.h"
#include "Utils.h"
#include "BufferManager.h"
#include "ObjectManager.h"
#include "SparseRankChannel.h"
#include "TransformRows.h"
#include <bit>

UI_DataModule::UI_DataModule()
{
	for (uint64_t& r : last_rank_revision) r = ~0ull;
}

void UI_DataModule::BuildStaging(ObjectManager* om)
{
	SceneData* scene = om ? om->GetActiveScene() : nullptr;
	if (!scene) return;

	hit_rows_.clear();
	index_.clear();
	text_.clear();
	rows_ = 0;
	rank_size_ = index_size_ = text_size_ = 0;

	const TransformRows transform_rows = CollectTransformRows(om, scene);
	rows_ = transform_rows.count;
	if (rows_ == 0) return;

	om->ForEach<Renderable, UIComponent, UITextComponent>(scene,
		[&](SoAElement<Renderable> renderable, UIComponent&, UITextComponent& txt)
		{
			const std::optional<uint32_t> row = TransformRowOf(transform_rows, renderable);
			if (!row) return;
			hit_rows_.push_back(*row);

			const uint32_t offset = safe_u32(text_.size());
			const uint32_t count  = safe_u32(txt.glyphs.size());
			text_.insert(text_.end(), txt.glyphs.begin(), txt.glyphs.end());
			index_.push_back(offset);
			index_.push_back(count);
			index_.push_back(std::bit_cast<uint32_t>(txt.width_lines));
			index_.push_back(std::bit_cast<uint32_t>(txt.height_lines));
			index_.push_back(std::bit_cast<uint32_t>(txt.indent_lines));
		});

	rank_size_  = SparseRankBytes(rows_);
	index_size_ = safe_u32(index_.size() * sizeof(uint32_t));
	text_size_  = safe_u32(text_.size()  * sizeof(uint32_t));
}

uint32_t UI_DataModule::CalcRankSize(uint64_t revision, uint8_t slot) const
{
	return revision == last_rank_revision[slot] ? 0 : rank_size_;
}

uint32_t UI_DataModule::CalcIndexSize() const { return index_size_; }
uint32_t UI_DataModule::CalcTextSize()  const { return text_size_; }

void UI_DataModule::StoreRank(BufferManager* bm, UploadTask* task, uint64_t revision, uint8_t slot)
{
	if (revision == last_rank_revision[slot]) return;
	last_rank_revision[slot] = revision;
	StoreSparseRank(bm, task, rows_, hit_rows_);
}

void UI_DataModule::StoreIndex(BufferManager* bm, UploadTask* task)
{
	if (index_.empty()) return;
	bm->UploadToTransferBuffer(task, CalcIndexSize(), index_.data());
}

void UI_DataModule::StoreText(BufferManager* bm, UploadTask* task)
{
	if (text_.empty()) return;
	bm->UploadToTransferBuffer(task, CalcTextSize(), text_.data());
}

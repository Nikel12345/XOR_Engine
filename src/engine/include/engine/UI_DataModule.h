#pragma once
#include <cstdint>
#include <vector>
#include "config.h"

class BufferManager;
class ObjectManager;
struct UploadTask;

class UI_DataModule {
public:
	UI_DataModule();

	void BuildStaging(ObjectManager* om);

	uint32_t CalcRankSize(uint64_t revision, uint8_t slot) const;
	uint32_t CalcIndexSize() const;
	uint32_t CalcTextSize()  const;

	void StoreRank(BufferManager* bm, UploadTask* task, uint64_t revision, uint8_t slot);
	void StoreIndex(BufferManager* bm, UploadTask* task);
	void StoreText(BufferManager* bm, UploadTask* task);

private:
	std::vector<uint32_t> hit_rows_;
	uint32_t              rows_ = 0;
	std::vector<uint32_t> index_;
	std::vector<uint32_t> text_;

	uint32_t rank_size_  = 0;
	uint32_t index_size_ = 0;
	uint32_t text_size_  = 0;

	uint64_t last_rank_revision[BUFFERING_LEVEL];
};

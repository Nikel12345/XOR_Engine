#pragma once
#include <cstdint>
#include <vector>
#include "config.h"

class BufferManager;
class ObjectManager;
struct UploadTask;

class UI_ClipDataModule {
public:
	UI_ClipDataModule();

	void BuildStaging(ObjectManager* om);

	uint32_t CalcRankSize(uint64_t revision, uint8_t slot) const;
	uint32_t CalcIndexSize() const;
	uint32_t CalcRectSize()  const;

	void StoreRank(BufferManager* bm, UploadTask* task, uint64_t revision, uint8_t slot);
	void StoreIndex(BufferManager* bm, UploadTask* task);
	void StoreRect(BufferManager* bm, UploadTask* task);

private:
	std::vector<uint32_t> hit_rows;
	uint32_t              rows = 0;
	std::vector<uint32_t> indices;
	std::vector<float>    rects;

	uint32_t rank_size  = 0;
	uint32_t index_size = 0;
	uint32_t rect_size  = 0;

	uint64_t last_rank_revision[BUFFERING_LEVEL];
};

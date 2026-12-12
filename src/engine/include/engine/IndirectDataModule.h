#pragma once
#include <cstdint>
#include <vector>
#include "config.h"

class BufferManager;
struct UploadTask;
struct PassRegions;
struct PassBatches;
struct GroupRange;

class IndirectDataModule
{
public:
	IndirectDataModule();
	uint32_t CalculateIndirectSize(const PassRegions& regions, uint64_t revision, uint8_t slot);
	void StoreIndirect(BufferManager* bm, const std::vector<PassBatches>& passes, const std::vector<GroupRange>& ranges, UploadTask* task,
	                   const PassRegions& regions, uint64_t revision, uint8_t slot);
private:
	uint64_t last_revision[BUFFERING_LEVEL];
	std::vector<PassRegions> last_regions;
	uint32_t total_size = 0;
};

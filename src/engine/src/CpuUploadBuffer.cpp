#include "PCH.h"
#include "CpuUploadBuffer.h"

UploadRegion CpuUploadBuffer::Reserve(uint32_t size)
{
    const GeometryRange range = units.Allocate(safe_u32((size_t(size) + kUnitBytes - 1) / kUnitBytes));
    const size_t end = (size_t(range.first) + range.count) * kUnitBytes;
    if (end > storage.size())
        storage.resize(std::max(end, storage.size() * 2));
    return { safe_u32(size_t(range.first) * kUnitBytes), size };
}

std::byte* CpuUploadBuffer::Bytes(UploadRegion region)
{
    assert(size_t(region.offset) + region.size <= storage.size());
    return storage.data() + region.offset;
}

void CpuUploadBuffer::Release(UploadRegion region)
{
    units.Free({ region.offset / kUnitBytes, safe_u32((size_t(region.size) + kUnitBytes - 1) / kUnitBytes) });
}

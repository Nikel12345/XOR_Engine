#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include "RangeAllocator.h"

struct UploadRegion {
    uint32_t offset = 0;
    uint32_t size = 0;
};

enum class UploadStage : uint8_t {
    Waiting,
    Requested,
    Placed,
    Uploaded,
    Rejected,
};

class CpuUploadBuffer
{
public:
    // Регион начинается на границе kUnitBytes от начала вектора, а вектор выровнен не хуже, поэтому
    // float вершин и Uint32 индексов читаются из региона на месте.
    static constexpr uint32_t kUnitBytes = 16;
    static_assert(__STDCPP_DEFAULT_NEW_ALIGNMENT__ >= kUnitBytes);

    UploadRegion Reserve(uint32_t size);
    // Указатель живёт до следующего Reserve этого буфера: рост переаллоцирует вектор.
    std::byte* Bytes(UploadRegion region);
    void Release(UploadRegion region);

private:
    std::vector<std::byte> storage;
    RangeAllocator units;
};

#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

// Диапазон в буферах пула, В ЭЛЕМЕНТАХ.
struct GeometryRange {
    uint32_t first = 0;
    uint32_t count = 0;
};

class RangeAllocator
{
public:
    GeometryRange Allocate(uint32_t count)
    {
        if (count == 0) return {};

        for (size_t i = 0; i < free_.size(); ++i) {
            if (free_[i].count < count) continue;
            GeometryRange out{ free_[i].first, count };
            if (free_[i].count == count) free_.erase(free_.begin() + i);
            else { free_[i].first += count; free_[i].count -= count; }
            return out;
        }

        GeometryRange out{ top_, count };
        top_ += count;
        return out;
    }

    void Free(GeometryRange r)
    {
        if (r.count == 0) return;

        auto it = std::lower_bound(free_.begin(), free_.end(), r.first,
            [](const GeometryRange& a, uint32_t f) { return a.first < f; });
        it = free_.insert(it, r);

        // Сначала правый сосед, потом левый: после слияния с правым блок вырастает, и левый должен
        // видеть уже итоговую границу — иначе цепочка из трёх смежных дыр слипнется не полностью.
        if (it + 1 != free_.end() && it->first + it->count == (it + 1)->first) {
            it->count += (it + 1)->count;
            free_.erase(it + 1);
        }
        if (it != free_.begin() && (it - 1)->first + (it - 1)->count == it->first) {
            (it - 1)->count += it->count;
            free_.erase(it);
        }

        // Дыра, дошедшая до вершины, дырой не хранится: вершина опускается, и освободившийся хвост
        // буфера снова считается свободным местом.
        if (!free_.empty() && free_.back().first + free_.back().count == top_) {
            top_ = free_.back().first;
            free_.pop_back();
        }
    }

private:
    std::vector<GeometryRange> free_;
    uint32_t top_ = 0;
};

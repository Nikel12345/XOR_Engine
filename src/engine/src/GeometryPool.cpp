#include "PCH.h"
#include "GeometryPool.h"
#include "BufferManager.h"

using namespace ShaderBase;

static constexpr uint32_t BASE_VERTEX_COUNT = 1024;   // вершин на стрим, байты = count * stride
static constexpr uint32_t BASE_INDEX_COUNT = 4096;    // индексов uint32

static const char* SemSuffix(VertexSemantic s)
{
    switch (s) {
    case POSITION: return "Pos";
    case UV:       return "UV";
    case NORMAL:   return "Norm";
    case TANGENT:  return "Tan";
    }
    return "Attr";
}

GeometryPool::GeometryPool(BufferManager& bm, const std::string& name, uint32_t vertex_size, const std::vector<StreamDesc>& descs)
{
    debug_name_ = name;
    vertex_size_ = vertex_size;

    if (descs.empty() || vertex_size == 0) {
        SDL_Log("GeometryPool::GeometryPool: '%s' has an empty stream list or zero vertex size.",
            name.c_str());
        assert(false && "GeometryPool: empty layout");
        return;
    }

    // Форматы заполняются ПОЛНОСТЬЮ до сборки streams_: те держат на них указатели.
    formats_.reserve(descs.size());
    streams_.reserve(descs.size());

    // Индексы descs и formats_ после первого же skip разъезжаются, поэтому src_offset'ы
    // принятых копим отдельно.
    std::vector<uint32_t> accepted_src;
    std::vector<BufferDataName> accepted_names;
    accepted_src.reserve(descs.size());
    accepted_names.reserve(descs.size());

    for (const StreamDesc& d : descs) {
        if (d.attrs.empty() || d.stride == 0) {
            SDL_Log("GeometryPool::GeometryPool: '%s' declares a stream without attributes or with "
                "zero stride.", name.c_str());
            assert(false && "GeometryPool: empty stream");
            continue;
        }
        if (d.src_offset + d.stride > vertex_size) {
            SDL_Log("GeometryPool::GeometryPool: '%s' stream [%u, +%u) does not fit into a %u-byte "
                "layout vertex.", name.c_str(), d.src_offset, d.stride, vertex_size);
            assert(false && "GeometryPool: stream outside the layout vertex");
            continue;
        }
        for (const VertexAttr& a : d.attrs)
            if (a.offset >= d.stride) {
                SDL_Log("GeometryPool::GeometryPool: '%s' attribute offset %u is outside its own "
                    "%u-byte stream vertex.", name.c_str(), a.offset, d.stride);
                assert(false && "GeometryPool: attribute outside its stream");
            }

        accepted_names.push_back(name + "_" + SemSuffix(d.attrs.front().semantic));
        VertexFormat fmt;
        fmt.attrs = d.attrs;
        fmt.stride = d.stride;
        formats_.push_back(std::move(fmt));
        accepted_src.push_back(d.src_offset);
    }

    for (size_t i = 0; i < formats_.size(); ++i) {
        bm.CreateBufferData(accepted_names[i], BASE_VERTEX_COUNT * formats_[i].stride,
                            BufferDataType::Static, ResizeBehaviour::RESIZE_AND_COPY);
        Stream s{};
        s.buffer = bm.BufferIdOf(accepted_names[i]);
        s.format = &formats_[i];
        s.src_offset = accepted_src[i];
        streams_.push_back(s);
    }
    if (streams_.empty()) return;

    const BufferDataName index_name = name + "_Index";
    bm.CreateBufferData(index_name, BASE_INDEX_COUNT * safe_u32(sizeof(Uint32)),
                        BufferDataType::Static, ResizeBehaviour::RESIZE_AND_COPY);
    index_buffer_ = bm.BufferIdOf(index_name);

    for (size_t i = 0; i < streams_.size(); ++i)
        for (size_t j = i + 1; j < streams_.size(); ++j) {
            // Семантика в двух стримах сделала бы неоднозначным резолв pull в слоты.
            for (const VertexAttr& a : streams_[i].format->attrs)
                if (streams_[j].format->Find(a.semantic)) {
                    SDL_Log("GeometryPool::GeometryPool: '%s' declares semantic %u in two streams.",
                        name.c_str(), (unsigned)a.semantic);
                    assert(false && "GeometryPool: semantic in two streams");
                }
            const uint32_t a0 = streams_[i].src_offset, a1 = a0 + streams_[i].format->stride;
            const uint32_t b0 = streams_[j].src_offset, b1 = b0 + streams_[j].format->stride;
            if (a1 > b0 && b1 > a0) {
                SDL_Log("GeometryPool::GeometryPool: '%s' streams [%u,%u) and [%u,%u) overlap in the "
                    "layout vertex.", name.c_str(), a0, a1, b0, b1);
                assert(false && "GeometryPool: streams overlap");
            }
        }

    for (const Stream& s : streams_)
        if (const VertexAttr* a = s.format->Find(POSITION)) {
            if (a->format == SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3)
                position_offset_ = s.src_offset + a->offset;
            break;
        }
}

std::vector<const GeometryPool::Stream*> GeometryPool::StreamsForSemantics(const std::vector<VertexSemantic>& pull) const
{
    std::vector<const Stream*> out;
    out.reserve(streams_.size());
    for (const Stream& s : streams_)
        for (VertexSemantic sem : pull)
            if (s.format->Find(sem)) { out.push_back(&s); break; }
    return out;
}

std::vector<VertexSemantic> GeometryPool::AvailableSemantics() const
{
    std::vector<VertexSemantic> out;
    for (const Stream& s : streams_)
        for (const VertexAttr& a : s.format->attrs)
            out.push_back(a.semantic);   // дублей быть не может — проверено в конструкторе
    return out;
}

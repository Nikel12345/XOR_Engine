#include "PCH.h"
#include "GeometryPool.h"
#include "BufferManager.h"

static constexpr uint32_t BASE_VERTEX_COUNT = 1024;   // вершин на стрим, байты = count * stride
static constexpr uint32_t BASE_INDEX_COUNT = 4096;    // индексов uint32

// «_Vertex» не даёт полю по имени Index занять буфер индексов.
static BufferDataName StreamBufferName(const std::string& pool_name, const GeometryPool::StreamDesc& stream)
{
    BufferDataName name = pool_name + "_Vertex";
    for (const GeometryPool::FieldDesc& field : stream.fields) name += "_" + field.name;
    return name;
}

bool GeometryPool::Accepts(const std::string& pool_name, const Layout& layout)
{
    bool accepted = true;
    if (layout.streams.empty()) {
        Log::Warn("Pool '{}': layout has no streams - pool NOT created.", pool_name);
        accepted = false;
    }

    std::unordered_set<std::string_view> names;
    std::unordered_set<BufferDataName> buffer_names;
    for (size_t i = 0; i < layout.streams.size(); ++i) {
        const StreamDesc& stream = layout.streams[i];
        if (stream.fields.empty()) {
            Log::Warn("Pool '{}': stream {} has no fields - pool NOT created.", pool_name, i);
            accepted = false;
        }
        if (stream.stride == 0) {
            Log::Warn("Pool '{}': stream {} has zero stride - pool NOT created.", pool_name, i);
            accepted = false;
        }
        const uint32_t begin = stream.src_offset, end = stream.src_offset + stream.stride;
        if (end > layout.vertex_size) {
            Log::Warn("Pool '{}': stream {} takes bytes [{}, {}) of a {}-byte vertex - pool NOT created.",
                pool_name, i, begin, end, layout.vertex_size);
            accepted = false;
        }
        for (const FieldDesc& field : stream.fields) {
            if (field.name.empty()) {
                Log::Warn("Pool '{}': stream {} has a field without a name - pool NOT created.", pool_name, i);
                accepted = false;
            }
            else if (!names.insert(field.name).second) {
                Log::Warn("Pool '{}': field '{}' is declared twice - pool NOT created.", pool_name, field.name);
                accepted = false;
            }
            if (field.offset >= stream.stride) {
                Log::Warn("Pool '{}': field '{}' starts at byte {} of a {}-byte stream vertex - pool NOT created.",
                    pool_name, field.name, field.offset, stream.stride);
                accepted = false;
            }
        }
        // Потоки {A, B} и {A_B} сложились бы в одно имя и получили бы один буфер на двоих.
        if (const BufferDataName buffer_name = StreamBufferName(pool_name, stream); !buffer_names.insert(buffer_name).second) {
            Log::Warn("Pool '{}': two streams get the same buffer name '{}' - pool NOT created.", pool_name, buffer_name);
            accepted = false;
        }
        for (size_t j = 0; j < i; ++j) {
            const StreamDesc& other = layout.streams[j];
            const uint32_t other_begin = other.src_offset, other_end = other.src_offset + other.stride;
            if (end <= other_begin || other_end <= begin) continue;
            Log::Warn("Pool '{}': streams {} [{}, {}) and {} [{}, {}) overlap in the vertex - pool NOT created.",
                pool_name, j, other_begin, other_end, i, begin, end);
            accepted = false;
        }
    }
    return accepted;
}

GeometryPool::GeometryPool(BufferManager& bm, const std::string& name, const Layout& layout)
    : debug_name(name), vertex_type(layout.vertex_type), vertex_size(layout.vertex_size),
      read_position(layout.read_position), write_position(layout.write_position)
{
    for (const StreamDesc& desc : layout.streams) {
        const uint32_t stream = safe_u32(streams.size());
        for (const FieldDesc& field : desc.fields) fields.push_back({ field, stream });

        const BufferDataName buffer_name = StreamBufferName(name, desc);
        bm.CreateBufferData(buffer_name, BASE_VERTEX_COUNT * desc.stride,
                            BufferDataType::Static, ResizeBehaviour::RESIZE_AND_COPY)
            ->usage |= SDL_GPU_BUFFERUSAGE_VERTEX;
        streams.push_back({ bm.BufferIdOf(buffer_name), desc.stride, desc.src_offset });
    }

    const BufferDataName index_name = name + "_Index";
    bm.CreateBufferData(index_name, BASE_INDEX_COUNT * safe_u32(sizeof(Uint32)),
                        BufferDataType::Static, ResizeBehaviour::RESIZE_AND_COPY)
        ->usage |= SDL_GPU_BUFFERUSAGE_INDEX;
    index_buffer = bm.BufferIdOf(index_name);
}

VertexFieldId GeometryPool::FieldIdOf(std::string_view name) const
{
    for (size_t i = 0; i < fields.size(); ++i)
        if (fields[i].name == name) return VertexFieldId{ safe_size_i(i) };
    return {};
}

const VertexFieldName& GeometryPool::FieldNameOf(VertexFieldId id) const
{
    return fields[safe_i_u32(id.v)].name;
}

GeometryPool::VertexInput GeometryPool::InputFor(const std::vector<VertexFieldId>& field_ids) const
{
    VertexInput input;
    std::vector<uint32_t> slot_streams;
    for (size_t location = 0; location < field_ids.size(); ++location) {
        const Field& field = fields[safe_i_u32(field_ids[location].v)];
        const Stream& stream = streams[field.stream];

        const auto found = std::ranges::find(slot_streams, field.stream);
        const Uint32 slot = safe_u32(static_cast<size_t>(found - slot_streams.begin()));
        if (found == slot_streams.end()) {
            slot_streams.push_back(field.stream);
            input.vbs.push_back({ .slot = slot, .pitch = stream.stride, .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX });
            input.buffers.push_back(stream.buffer);
        }
        input.attributes.push_back({ .location = safe_u32(location), .buffer_slot = slot,
                                     .format = field.format, .offset = field.offset });
    }
    return input;
}

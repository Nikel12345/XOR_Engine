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

static uint32_t VertexFormatSize(SDL_GPUVertexElementFormat format)
{
    switch (format) {
    case SDL_GPU_VERTEXELEMENTFORMAT_BYTE2:
    case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE2:
    case SDL_GPU_VERTEXELEMENTFORMAT_BYTE2_NORM:
    case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE2_NORM:
        return 2;
    case SDL_GPU_VERTEXELEMENTFORMAT_INT:
    case SDL_GPU_VERTEXELEMENTFORMAT_UINT:
    case SDL_GPU_VERTEXELEMENTFORMAT_FLOAT:
    case SDL_GPU_VERTEXELEMENTFORMAT_BYTE4:
    case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4:
    case SDL_GPU_VERTEXELEMENTFORMAT_BYTE4_NORM:
    case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM:
    case SDL_GPU_VERTEXELEMENTFORMAT_SHORT2:
    case SDL_GPU_VERTEXELEMENTFORMAT_USHORT2:
    case SDL_GPU_VERTEXELEMENTFORMAT_SHORT2_NORM:
    case SDL_GPU_VERTEXELEMENTFORMAT_USHORT2_NORM:
    case SDL_GPU_VERTEXELEMENTFORMAT_HALF2:
        return 4;
    case SDL_GPU_VERTEXELEMENTFORMAT_INT2:
    case SDL_GPU_VERTEXELEMENTFORMAT_UINT2:
    case SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2:
    case SDL_GPU_VERTEXELEMENTFORMAT_SHORT4:
    case SDL_GPU_VERTEXELEMENTFORMAT_USHORT4:
    case SDL_GPU_VERTEXELEMENTFORMAT_SHORT4_NORM:
    case SDL_GPU_VERTEXELEMENTFORMAT_USHORT4_NORM:
    case SDL_GPU_VERTEXELEMENTFORMAT_HALF4:
        return 8;
    case SDL_GPU_VERTEXELEMENTFORMAT_INT3:
    case SDL_GPU_VERTEXELEMENTFORMAT_UINT3:
    case SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3:
        return 12;
    case SDL_GPU_VERTEXELEMENTFORMAT_INT4:
    case SDL_GPU_VERTEXELEMENTFORMAT_UINT4:
    case SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4:
        return 16;
    default:
        return 0;   // INVALID или число вне перечисления
    }
}

static uint32_t VertexComponentSize(SDL_GPUVertexElementFormat format)
{
    switch (format) {
    case SDL_GPU_VERTEXELEMENTFORMAT_BYTE2:
    case SDL_GPU_VERTEXELEMENTFORMAT_BYTE4:
    case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE2:
    case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4:
    case SDL_GPU_VERTEXELEMENTFORMAT_BYTE2_NORM:
    case SDL_GPU_VERTEXELEMENTFORMAT_BYTE4_NORM:
    case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE2_NORM:
    case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM:
        return 1;
    case SDL_GPU_VERTEXELEMENTFORMAT_SHORT2:
    case SDL_GPU_VERTEXELEMENTFORMAT_SHORT4:
    case SDL_GPU_VERTEXELEMENTFORMAT_USHORT2:
    case SDL_GPU_VERTEXELEMENTFORMAT_USHORT4:
    case SDL_GPU_VERTEXELEMENTFORMAT_SHORT2_NORM:
    case SDL_GPU_VERTEXELEMENTFORMAT_SHORT4_NORM:
    case SDL_GPU_VERTEXELEMENTFORMAT_USHORT2_NORM:
    case SDL_GPU_VERTEXELEMENTFORMAT_USHORT4_NORM:
    case SDL_GPU_VERTEXELEMENTFORMAT_HALF2:
    case SDL_GPU_VERTEXELEMENTFORMAT_HALF4:
        return 2;
    default:
        return 4;   // INT*, UINT*, FLOAT*
    }
}

static std::pair<uint32_t, uint32_t> StreamBytes(const GeometryPool::StreamDesc& stream)
{
    uint32_t begin = UINT32_MAX, end = 0;
    for (const GeometryPool::FieldDesc& field : stream.fields) {
        begin = std::min(begin, field.offset);
        end = std::max(end, field.offset + VertexFormatSize(field.format));
    }
    return { begin, end };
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
    std::vector<const FieldDesc*> by_offset;
    for (size_t i = 0; i < layout.streams.size(); ++i) {
        const StreamDesc& stream = layout.streams[i];
        if (stream.fields.empty()) {
            Log::Warn("Pool '{}': stream {} has no fields - pool NOT created.", pool_name, i);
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
            if (VertexFormatSize(field.format) == 0) {
                Log::Warn("Pool '{}': field '{}' has no vertex format - pool NOT created.", pool_name, field.name);
                accepted = false;
            }
            else by_offset.push_back(&field);
        }
        // Потоки {A, B} и {A_B} сложились бы в одно имя и получили бы один буфер на двоих.
        if (const BufferDataName buffer_name = StreamBufferName(pool_name, stream); !buffer_names.insert(buffer_name).second) {
            Log::Warn("Pool '{}': two streams get the same buffer name '{}' - pool NOT created.", pool_name, buffer_name);
            accepted = false;
        }
    }

    std::ranges::sort(by_offset, {}, &FieldDesc::offset);
    for (size_t k = 0; k < by_offset.size(); ++k) {
        const FieldDesc& field = *by_offset[k];
        const uint64_t end = uint64_t{ field.offset } + VertexFormatSize(field.format);
        if (k + 1 < by_offset.size()) {
            const FieldDesc& next = *by_offset[k + 1];
            if (end <= next.offset) continue;
            Log::Warn("Pool '{}': field '{}' takes bytes [{}, {}), but field '{}' starts at byte {} - pool NOT created.",
                pool_name, field.name, field.offset, end, next.name, next.offset);
        }
        else {
            if (end <= layout.vertex_size) continue;
            Log::Warn("Pool '{}': field '{}' takes bytes [{}, {}) of a {}-byte vertex - pool NOT created.",
                pool_name, field.name, field.offset, end, layout.vertex_size);
        }
        accepted = false;
    }
    if (!accepted) return false;

    for (size_t i = 0; i < layout.streams.size(); ++i) {
        const StreamDesc& stream = layout.streams[i];
        const auto [begin, end] = StreamBytes(stream);
        for (size_t j = 0; j < i; ++j) {
            const auto [other_begin, other_end] = StreamBytes(layout.streams[j]);
            if (end <= other_begin || other_end <= begin) continue;
            Log::Warn("Pool '{}': streams {} [{}, {}) and {} [{}, {}) overlap in the vertex - pool NOT created.",
                pool_name, j, other_begin, other_end, i, begin, end);
            accepted = false;
        }

        bool aligned = true;
        std::map<uint32_t, std::string, std::greater<>> names_by_component_size;
        for (const FieldDesc& field : stream.fields) {
            const uint32_t component_size = VertexComponentSize(field.format);
            std::string& names = names_by_component_size[component_size];
            names += (names.empty() ? "" : ", ") + field.name;
            if ((end - begin) % component_size == 0 && (field.offset - begin) % component_size == 0) continue;
            Log::Warn("Pool '{}': field '{}' reads {}-byte numbers from byte {} of stream {} with stride {}; the GPU needs both to be multiples of {} - pool NOT created.",
                pool_name, field.name, component_size, field.offset - begin, i, end - begin, component_size);
            aligned = false;
        }
        std::string groups;
        for (const auto& [component_size, names] : names_by_component_size)
            groups += std::format("{}{}-byte: {}", groups.empty() ? "" : "; ", component_size, names);

        if (!aligned) {
            accepted = false;
            if (names_by_component_size.size() > 1)
                Log::Info("Pool '{}': stream {} mixes numbers of different sizes ({}) - put each size into its own stream.",
                    pool_name, i, groups);
            continue;
        }

        std::vector<const FieldDesc*> in_order;
        for (const FieldDesc& field : stream.fields) in_order.push_back(&field);
        std::ranges::sort(in_order, {}, &FieldDesc::offset);
        uint32_t padding = 0;
        std::string gaps;
        for (size_t k = 1; k < in_order.size(); ++k) {
            const uint32_t previous_end = in_order[k - 1]->offset + VertexFormatSize(in_order[k - 1]->format);
            const FieldDesc& field = *in_order[k];
            const uint32_t gap = field.offset - previous_end;
            const bool left_by_alignment = gap > 0 && gap < VertexComponentSize(field.format);
            if (!left_by_alignment) continue;
            padding += gap;
            gaps += std::format("{}[{}, {}) before '{}'", gaps.empty() ? "" : ", ", previous_end, field.offset, field.name);
        }
        if (padding > 0)
            Log::Info("Pool '{}': stream {} carries {} unused bytes per vertex left by alignment ({}) - put each number size into its own stream ({}).",
                pool_name, i, padding, gaps, groups);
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

        const auto [begin, end] = StreamBytes(desc);
        const BufferDataName buffer_name = StreamBufferName(name, desc);
        bm.CreateBufferData(buffer_name, BASE_VERTEX_COUNT * (end - begin),
                            BufferDataType::Static, ResizeBehaviour::RESIZE_AND_COPY)
            ->usage |= SDL_GPU_BUFFERUSAGE_VERTEX;
        streams.push_back({ bm.BufferIdOf(buffer_name), end - begin, begin });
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
                                     .format = field.format, .offset = field.offset - stream.src_offset });
    }
    return input;
}

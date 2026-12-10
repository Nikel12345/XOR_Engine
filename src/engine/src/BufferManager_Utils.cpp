#include "PCH.h"
#include "BufferManager.h"

void BufferManager::EnsureBufferCapacity(SDL_GPUCopyPass* cp, BufferData* data, Uint32 req_buffer_size, uint8_t li)
{
    if (!data)
        Log::Error("EnsureBufferCapacity: buffer data is null");

    const uint8_t body = data->type == BufferDataType::Static ? 0 : li;
    SDL_GPUBuffer* old_buffer = data->buffers[body];
    const Uint32 old_size = data->buffer_size[body];
    const bool grows = old_size < req_buffer_size;
    const bool lacks_usage = old_buffer && (data->usage & ~data->body_usage[body]);
    if (!grows && !lacks_usage) return;

    const Uint32 new_size = grows ? req_buffer_size : old_size;
    Log::Info("BM: Recreating {} buffer '{}' [{}]: size {} -> {}, usage 0x{:x} -> 0x{:x}",
        data->type == BufferDataType::Static ? "STATIC" : "DYNAMIC",
        data->debug_name, (Uint32)body, old_size, new_size, data->body_usage[body], data->usage);

    SDL_GPUBuffer* new_buffer = CreateBuffer(new_size, data->usage);
    if (!new_buffer)
        Log::Error("EnsureBufferCapacity: buffer '{}' failed to recreate ({} bytes, usage 0x{:x})",
            data->debug_name, new_size, data->usage);

    Uint32 copy_size = 0;
    if (!grows) copy_size = old_size;
    else if (data->resize_behaviour == ResizeBehaviour::RESIZE_AND_COPY)
        copy_size = SDL_min(data->used_buffer_size[body], old_size);
    if (cp && old_buffer && copy_size > 0) {
        SDL_GPUBufferLocation src{ old_buffer, 0 };
        SDL_GPUBufferLocation dst{ new_buffer, 0 };
        SDL_CopyGPUBufferToBuffer(cp, &src, &dst, copy_size, false);
    }

    data->buffers[body] = new_buffer;
    data->buffer_size[body] = new_size;
    data->body_usage[body] = data->usage;

    trash.push_back({ old_buffer });
}

BufferData* BufferManager::GetBufferData(const BufferDataName& name, bool no_log)
{
    if (BufferData* data = buffers_data.Get(buffers_data.Find(name)))
        return data;

    if (!no_log) Log::Warn("Buffer '{}' not found.", name);
    return nullptr;
}

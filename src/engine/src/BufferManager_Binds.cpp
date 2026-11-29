#include "PCH.h"
#include "BufferManager.h"

bool BufferManager::BindGPUIndexBuffer(SDL_GPURenderPass* rp, const BufferData* buffer_data, Uint32 offset)
{
    if (!buffer_data || buffer_data->type != BufferDataType::Static || !buffer_data->buffers[0]) {
        Log::Warn("BindGPUIndexBuffer: index buffer '{}' is missing/not static/null - bind skipped",
            buffer_data ? buffer_data->debug_name : "<null>");
        return false;
    }

    SDL_GPUBufferBinding ibind{};
    ibind.buffer = buffer_data->buffers[0];
    ibind.offset = offset;

    SDL_BindGPUIndexBuffer(rp, &ibind, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    return true;
}

bool BufferManager::BindGPUVertexBuffers(SDL_GPURenderPass* rp, const std::vector<BufferData*>& buffers_data_vec)
{
    if (buffers_data_vec.empty()) {
        Log::Warn("BindGPUVertexBuffers: empty vertex stream list");
        return false;
    }

    std::vector<SDL_GPUBufferBinding> binds;
    binds.reserve(buffers_data_vec.size());
    for (const BufferData* data : buffers_data_vec)
    {
        if (!data || data->type != BufferDataType::Static || !data->buffers[0]) {
            Log::Warn("BindGPUVertexBuffers: vertex stream '{}' is missing/not static/null - bind skipped",
                data ? data->debug_name : "<null>");
            return false;
        }
        SDL_GPUBufferBinding vbind{};
        vbind.buffer = data->buffers[0];
        vbind.offset = 0;
        binds.push_back(vbind);
    }

    SDL_BindGPUVertexBuffers(rp, 0, binds.data(), safe_u32(binds.size()));
    return true;
}


void BufferManager::BindGPUVertexStorageBuffers(SDL_GPURenderPass* rp, Uint32 slot, const std::vector<BufferData*>& buffers_data_vec, uint8_t frame)
{
    std::vector<SDL_GPUBuffer*> buffers;
    buffers.reserve(buffers_data_vec.size());

    for (const BufferData* data : buffers_data_vec)
    {
        SDL_GPUBuffer* buf = _GetGPUBufferForFrame(data, frame);
        if (!buf)
            Log::Error("BindGPUVertexStorageBuffers: buffer '{}' has no GPU buffer", data ? data->debug_name : "<null>");
        buffers.push_back(buf);
    }

    SDL_BindGPUVertexStorageBuffers(rp, slot, buffers.data(), safe_u32(buffers.size()));
}


void BufferManager::BindGPUVertexStorageBuffers(SDL_GPURenderPass* rp, Uint32 slot, std::initializer_list<const char*> names, uint8_t frame)
{
    std::vector<SDL_GPUBuffer*> buffers;
    buffers.reserve(names.size());

    for (const char* name : names)
    {
        const BufferData* data = GetBufferData(BufferIdOf(name));
        SDL_GPUBuffer* buf = _GetGPUBufferForFrame(data, frame);
        if (!buf)
            Log::Error("BindGPUVertexStorageBuffers: buffer '{}' {}", name, data ? "has no GPU buffer" : "not found");
        buffers.push_back(buf);
    }

    SDL_BindGPUVertexStorageBuffers(rp, slot, buffers.data(), safe_u32(buffers.size()));
}


void BufferManager::BindGPUFragmentStorageBuffers(
    SDL_GPURenderPass* rp,
    Uint32 slot,
    const std::vector<BufferData*>& buffers_data_vec,
    uint8_t render_frame)
{
    std::vector<SDL_GPUBuffer*> buffers;
    buffers.reserve(buffers_data_vec.size());

    for (const BufferData* data : buffers_data_vec)
    {
        SDL_GPUBuffer* buf = _GetGPUBufferForFrame(data, render_frame);
        if (!buf)
            Log::Error("BindGPUFragmentStorageBuffers: buffer '{}' has no GPU buffer", data ? data->debug_name : "<null>");
        buffers.push_back(buf);
    }

    SDL_BindGPUFragmentStorageBuffers(rp, slot, buffers.data(), safe_u32(buffers.size()));
}


void BufferManager::BindGPUFragmentStorageBuffers(SDL_GPURenderPass* rp, Uint32 slot, std::initializer_list<const char*> names, uint8_t frame)
{
    std::vector<SDL_GPUBuffer*> buffers;
    buffers.reserve(names.size());

    for (const char* name : names)
    {
        const BufferData* data = GetBufferData(BufferIdOf(name));
        SDL_GPUBuffer* buf = _GetGPUBufferForFrame(data, frame);
        if (!buf)
            Log::Error("BindGPUFragmentStorageBuffers: buffer '{}' {}", name, data ? "has no GPU buffer" : "not found");
        buffers.push_back(buf);
    }

    SDL_BindGPUFragmentStorageBuffers(rp, slot, buffers.data(), safe_u32(buffers.size()));
}

std::vector<SDL_GPUStorageBufferReadWriteBinding> BufferManager::BuildBindGPUComputeRWBuffers(const std::vector<BufferData*>& buffers_data, uint8_t render_frame)
{
	std::vector<SDL_GPUStorageBufferReadWriteBinding> buffers;
	buffers.reserve(buffers_data.size());

    for (const BufferData* data : buffers_data)
    {
        SDL_GPUBuffer* buf = _GetGPUBufferForFrame(data, render_frame);
        if (!buf)
            Log::Error("BuildBindGPUComputeRWBuffers: buffer '{}' has no GPU buffer", data ? data->debug_name : "<null>");
        buffers.emplace_back(buf, false);
	}
    return buffers;
}

std::vector<SDL_GPUStorageBufferReadWriteBinding> BufferManager::BuildBindGPUComputeRWBuffers(std::initializer_list<const char*> names, uint8_t render_frame)
{
	std::vector<SDL_GPUStorageBufferReadWriteBinding> buffers;
	buffers.reserve(names.size());

    for (const char* name : names)
    {
        const BufferData* data = GetBufferData(BufferIdOf(name));
        SDL_GPUBuffer* buf = _GetGPUBufferForFrame(data, render_frame);
        if (!buf)
            Log::Error("BuildBindGPUComputeRWBuffers: buffer '{}' {}", name, data ? "has no GPU buffer" : "not found");
        buffers.push_back({ buf, false });
	}
	return buffers;
}

void BufferManager::BindGPUComputeRO_Buffers(SDL_GPUComputePass* cmp, uint32_t slot, const std::vector<BufferData*>& buffers_data, uint8_t frame)
{
    std::vector<SDL_GPUBuffer*> buffers;
    buffers.reserve(buffers_data.size());
    for (const BufferData* data : buffers_data) {
        SDL_GPUBuffer* buf = _GetGPUBufferForFrame(data, frame);
        if (!buf) Log::Error("BindGPUComputeRO_Buffers: buffer '{}' has no GPU buffer", data ? data->debug_name : "<null>");
        buffers.push_back(buf);
    }

    SDL_BindGPUComputeStorageBuffers(cmp, slot, buffers.data(), safe_u32(buffers.size()));
}
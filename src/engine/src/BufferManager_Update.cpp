#include "PCH.h"
#include "BufferManager.h"
#include "EngineProfiler.h"

void BufferManager::CreatePrePassUpdateInstruction(BufferData& buffer_data, UpdateInstructionUpdaterFunc fn = nullptr, UpdateInstructionSizeFunc size_fn = nullptr)
{
    _CreateUpdateInstruction(&buffer_data, prepass_update_instructions, fn, size_fn);
}

void BufferManager::CreatePrePassUpdateInstruction(const BufferDataName& name, UpdateInstructionUpdaterFunc fn = nullptr, UpdateInstructionSizeFunc size_fn = nullptr)
{
    BufferData* bd = this->GetBufferData(name, true);
    if (!bd) {
        Log::Warn("CreatePrePassUpdateInstruction: buffer '{}' not found - instruction not created.", name);
        return;
    }
    _CreateUpdateInstruction(bd, prepass_update_instructions, fn, size_fn);
}

void BufferManager::CreateUpdateInstruction(BufferData& buffer_data, UpdateInstructionUpdaterFunc fn = nullptr, UpdateInstructionSizeFunc size_fn = nullptr, UpdateInstructionOffsetFunc offset_fn)
{
    _CreateUpdateInstruction(&buffer_data, update_instructions, fn, size_fn, offset_fn);
}

void BufferManager::CreateUpdateInstruction(const BufferDataName& name, UpdateInstructionUpdaterFunc fn = nullptr, UpdateInstructionSizeFunc size_fn = nullptr, UpdateInstructionOffsetFunc offset_fn)
{
    BufferData* bd = this->GetBufferData(name, true);
    if (!bd) {
        Log::Warn("CreateUpdateInstruction: buffer '{}' not found - instruction not created.", name);
        return;
    }
    _CreateUpdateInstruction(bd, update_instructions, fn, size_fn, offset_fn);
}

void BufferManager::CreateReadBackInstruction(BufferData& buffer_data, ReadBackInstructionReaderFunc fn = nullptr, ReadBackInstructionSizeFunc size_fn = nullptr)
{
    ReadBackInstruction instr;
    instr.buffer_data = &buffer_data;
    instr.reader = std::move(fn);
    instr.size_fn = std::move(size_fn);
    readback_instructions.push_back(std::move(instr));
}

void BufferManager::CreateReadBackInstruction(const BufferDataName& name, ReadBackInstructionReaderFunc fn = nullptr, ReadBackInstructionSizeFunc size_fn = nullptr)
{
    BufferData* bd = this->GetBufferData(name, true);
    if (!bd) {
        Log::Warn("CreateReadBackInstruction: buffer '{}' not found - instruction not created.", name);
        return;
    }
    CreateReadBackInstruction(*bd, std::move(fn), std::move(size_fn));
}

void BufferManager::CreatePostReadbackUpdateInstruction(BufferData& buffer_data, UpdateInstructionUpdaterFunc fn, UpdateInstructionSizeFunc size_fn)
{
    _CreateUpdateInstruction(&buffer_data, post_readback_update_instructions, fn, size_fn);
}

void BufferManager::CreatePostReadbackUpdateInstruction(const BufferDataName& name, UpdateInstructionUpdaterFunc fn, UpdateInstructionSizeFunc size_fn)
{
    BufferData* bd = this->GetBufferData(name, true);
    if (!bd) {
        Log::Warn("CreatePostReadbackUpdateInstruction: buffer '{}' not found - instruction not created.", name);
        return;
    }
    CreatePostReadbackUpdateInstruction(*bd, fn, size_fn);
}

TransferBufferData* BufferManager::ExecutePrePassUpdateInstruction(SDL_GPUCopyPass* cp, TransferManager* trm)
{
    return _ExecuteUpdateInstructions(cp, trm, prepass_update_instructions, prepass_upload_tasks);
}

TransferBufferData* BufferManager::ExecuteUpdateInstructions(SDL_GPUCopyPass* cp, TransferManager* trm)
{
    return _ExecuteUpdateInstructions(cp, trm, update_instructions, upload_tasks);
}

void BufferManager::ExecutePrePassUploadTasks(SDL_GPUCopyPass* cp, uint8_t idx)
{
    _ExecuteUploadTasks(cp, prepass_upload_tasks, idx);
}

void BufferManager::ExecuteUploadTasks(SDL_GPUCopyPass* cp, uint8_t idx) {
    _ExecuteUploadTasks(cp, upload_tasks, idx);
}

void BufferManager::_CreateUpdateInstruction(BufferData* buffer_data, std::vector<UpdateInstruction>& target_vector, UpdateInstructionUpdaterFunc fn, UpdateInstructionSizeFunc size_fn, UpdateInstructionOffsetFunc offset_fn)
{
    UpdateInstruction instr;
    instr.buffer_data = buffer_data;
    instr.updater = std::move(fn);
    instr.size_fn = std::move(size_fn);
    instr.offset_fn = std::move(offset_fn);
    target_vector.push_back(std::move(instr));
}

TransferBufferData* BufferManager::_ExecuteUpdateInstructions(SDL_GPUCopyPass* cp, TransferManager* trm, std::vector<UpdateInstruction>& target_instr_vector, std::vector<UploadTask>& target_task_vector)
{
    target_task_vector.clear();
    target_task_vector.reserve(target_instr_vector.size());

    const uint8_t li = logic_index.load();
    for (auto& instr : target_instr_vector) {
        UploadTask task{};
        task.dst_buffer_data = instr.buffer_data;
        if (!_GetGPUBufferForFrame(instr.buffer_data, li)) {
            target_task_vector.push_back(task);
            continue;
        }
        {
            const char* nm = instr.buffer_data ? instr.buffer_data->debug_name.c_str() : "?";
            const size_t ph = Prof::Sim().Push((std::string(nm) + " .size").c_str());
            auto t = Prof::Clock::now();
            task.size = instr.size_fn ? instr.size_fn() : 0;
            Prof::Sim().Pop(ph, Prof::MsSince(t), task.size);
        }
        task.dst_offset = instr.offset_fn ? instr.offset_fn() : 0;
        if (!instr.updater) {
            task.resize_dst_buf_only = true;
        }
        target_task_vector.push_back(task);
    }

    TransferBufferData* tbd;
    {
        auto t = Prof::Clock::now();
        tbd = _BuildUploadTasks(cp, trm, target_task_vector);
        Prof::Sim().Add("  [build_tasks + ensure_capacity]", Prof::MsSince(t));
    }

    // Размер вызов апдейтера не гейтит (см. UpdateInstructionSizeFunc): снаружи его отменяет
    // только отсутствие тела у назначения.
    for (size_t i = 0; i < target_instr_vector.size(); ++i) {
        auto& instr = target_instr_vector[i];
        auto& task = target_task_vector[i];
        if (instr.updater && _GetGPUBufferForFrame(instr.buffer_data, li)) {
            const char* nm = instr.buffer_data ? instr.buffer_data->debug_name.c_str() : "?";
            const size_t ph = Prof::Sim().Push((std::string(nm) + " .store").c_str());
            auto t = Prof::Clock::now();
            instr.updater(cp, this, task);
            Prof::Sim().Pop(ph, Prof::MsSince(t));
            if (task.written_size < task.size)
                Log::Warn("Buffer '{}': size function promised {} bytes, store wrote {} - only the written bytes are uploaded.",
                    nm, task.size, task.written_size);
        }
    }
    return tbd;
}
TransferBufferData* BufferManager::_BuildUploadTasks(SDL_GPUCopyPass* cp, TransferManager* trm, std::vector<UploadTask>& target_vector)
{
    uint8_t li = logic_index.load();
    std::unordered_map<BufferData*, std::vector<std::pair<uint32_t, uint32_t>>> buffers_pieces;
    std::unordered_map<BufferData*, uint32_t> buffers_req_size;
    uint32_t tb_size = 0;

    for (auto& task : target_vector) {
        const uint32_t end = task.dst_offset + task.size;
        uint32_t& req = buffers_req_size[task.dst_buffer_data];
        if (end > req) req = end;

        if (task.size > 0) {
            std::vector<std::pair<uint32_t, uint32_t>>& pieces = buffers_pieces[task.dst_buffer_data];
            for (const auto& [begin, piece_end] : pieces)
                if (task.dst_offset < piece_end && begin < end)
                    Log::Warn("Buffer '{}': bytes [{}, {}) overlap bytes [{}, {}) of an earlier task this frame.",
                        task.dst_buffer_data->debug_name, task.dst_offset, end, begin, piece_end);
            pieces.emplace_back(task.dst_offset, end);
        }

        if (task.resize_dst_buf_only) {
            task.tb_offset = 0;
            continue;
        }
        task.tb_offset = tb_size;
        tb_size += task.size;
    }

    for (int32_t i = 0; i < buffers_data.Count(); ++i)
        if (BufferData* buffer_data = buffers_data.At(i).object.get()) {
            const auto required = buffers_req_size.find(buffer_data);
            EnsureBufferCapacity(cp, buffer_data, required == buffers_req_size.end() ? 0 : required->second, li);
        }

    TransferBufferData* tbd = trm->AcquireUploadTB(tb_size);
    for (auto& task : target_vector)
        if (!task.resize_dst_buf_only)
            task.tbd = tbd;
    return tbd;
}

void BufferManager::_ExecuteUploadTasks(SDL_GPUCopyPass* cp, std::vector<UploadTask>& target_vector, uint8_t idx)
{
    for (auto task : target_vector) {
        if (task.written_size == 0 || task.resize_dst_buf_only || !task.tbd) continue;
        BufferData* buffer_data = task.dst_buffer_data;
        SDL_GPUBuffer* target_buffer = _GetGPUBufferForFrame(buffer_data, idx);
        if (!target_buffer) continue;
        SDL_GPUTransferBufferLocation src = { task.tbd->tb, task.tb_offset };
        SDL_GPUBufferRegion dstReg = { target_buffer, task.dst_offset, task.written_size };
        SDL_UploadToGPUBuffer(cp, &src, &dstReg, false);
    }
    target_vector.clear();
}

void* BufferManager::AcquireTransferWritePtr(UploadTask* task, Uint32 size)
{
    if (size == 0) return nullptr;

    BufferData* dst_data = task->dst_buffer_data;
    if (size > task->size - task->written_size)
        Log::Error("Buffer '{}': store asks for {} more bytes, but its size function promised {} and {} are already written.",
            dst_data->debug_name, size, task->size, task->written_size);
    if (!task->tbd || !task->tbd->mapped)
        Log::Error("Buffer '{}': no mapped transfer buffer for its {} bytes - the transfer buffer of this upload phase was not created or mapped.",
            dst_data->debug_name, task->size);

    uint8_t li = logic_index.load();
    const uint8_t body = dst_data->type == BufferDataType::Static ? 0 : li;
    const Uint32 dst_capacity = dst_data->buffer_size[body];
    if (task->dst_offset + task->written_size + size > dst_capacity)
        Log::Error("Buffer '{}': write at offset {} + {} exceeds its capacity {}.",
            dst_data->debug_name, task->dst_offset + task->written_size, size, dst_capacity);

    std::byte* dst = static_cast<std::byte*>(task->tbd->mapped) + task->tb_offset + task->written_size;
    task->written_size += size;

    const Uint32 used = task->dst_offset + task->written_size;
    if (used > dst_data->used_buffer_size[body])
        dst_data->used_buffer_size[body] = used;

    return dst;
}

void BufferManager::UploadToTransferBuffer(UploadTask* task, Uint32 size, const void* data)
{
    void* dst = AcquireTransferWritePtr(task, size);
    if (!dst) return;
    SDL_memcpy(dst, data, size);
}

TransferBufferData* BufferManager::ExecuteReadBackInstructionsSize(TransferManager* trm)
{
    download_tasks.clear();
    download_tasks.reserve(readback_instructions.size());

    const uint8_t li = logic_index.load();
    for (auto& instr : readback_instructions) {
        ReadBackTask task{};
        task.src_buffer_data = instr.buffer_data;
        task.size = instr.size_fn && _GetGPUBufferForFrame(instr.buffer_data, li) ? instr.size_fn() : 0;
        download_tasks.push_back(task);
    }

    return _BuildDownloadTasks(trm);
}

TransferBufferData* BufferManager::_BuildDownloadTasks(TransferManager* trm) {
    std::unordered_map<BufferData*, uint32_t> buffers_used_data_size;
    uint32_t tb_size = 0;

    for (auto& task : download_tasks) {
        task.tb_offset = tb_size;
        task.src_offset = buffers_used_data_size[task.src_buffer_data];
        buffers_used_data_size[task.src_buffer_data] += task.size;
        tb_size += task.size;
    }

    TransferBufferData* tbd = trm->AcquireDownloadTB(tb_size);
    for (auto& task : download_tasks)
        task.tbd = tbd;
    return tbd;
}

void BufferManager::ExecuteReadBackInstructionsReader()
{
    for (size_t i = 0; i < readback_instructions.size(); ++i) {
        auto& instr = readback_instructions[i];
        auto& task = download_tasks[i];
        if (instr.reader && task.size > 0) {
            instr.reader(this, task);
        }
    }
    download_tasks.clear();
}

TransferBufferData* BufferManager::ExecutePostReadbackInstructions(SDL_GPUCopyPass* cp, TransferManager* trm)
{
    return _ExecuteUpdateInstructions(cp, trm, post_readback_update_instructions, post_readback_upload_tasks);
}

void BufferManager::ExecutePostreadBackUploadTasks(SDL_GPUCopyPass* cp, uint8_t idx)
{
    _ExecuteUploadTasks(cp, post_readback_upload_tasks, idx);
}

void BufferManager::ExecuteDownloadTasks(SDL_GPUCopyPass* cp, uint8_t idx) {
    for (auto task : download_tasks) {
        if (task.size == 0 || !task.tbd) continue;
        BufferData* buffer_data = task.src_buffer_data;
        SDL_GPUBuffer* source_buffer = _GetGPUBufferForFrame(buffer_data, idx);
        if (!source_buffer)
            Log::Error("ExecuteDownloadTasks: buffer '{}' has no GPU buffer", buffer_data ? buffer_data->debug_name : "<null>");
        SDL_GPUBufferRegion srcReg = { source_buffer, task.src_offset, task.size };
        SDL_GPUTransferBufferLocation dst = { task.tbd->tb, task.tb_offset };

        SDL_DownloadFromGPUBuffer(cp, &srcReg, &dst);
    }
}

std::span<const std::byte> BufferManager::ReadFromTransferBuffer(ReadBackTask* task, uint32_t size)
{
    const std::byte* dummy = nullptr;
    if (!task->tbd || !task->tbd->mapped) {
        Log::Warn("ReadFromTransferBuffer: task has no mapped transfer buffer");
        return { dummy, 0 };
    }
    if (size > task->size - task->read_size) {
        Log::Warn("ReadFromTransferBuffer: size exceeds task size");
        return { dummy, 0 };
    }
    const std::byte* p = static_cast<const std::byte*>(task->tbd->mapped)
        + task->tb_offset + task->read_size;

    task->read_size += size;
    return { p, size };
}
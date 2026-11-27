#include "PCH.h"
#include "TransferManager.h"

TransferManager::TransferManager(SDL_GPUDevice* device) : dev(device) {}

TransferManager::~TransferManager()
{
    for (auto& tbd : upload_pool)
        if (tbd->tb) SDL_ReleaseGPUTransferBuffer(dev, tbd->tb);
    for (auto& tbd : download_pool)
        if (tbd->tb) SDL_ReleaseGPUTransferBuffer(dev, tbd->tb);
}

static uint32_t SizeClass(uint32_t size)
{
    uint32_t c = BASE_TB_SIZE;
    while (c < size) c *= 2;
    return c;
}

TransferBufferData* TransferManager::AcquireUploadTB(uint32_t size)
{
    return AcquireTB(upload_pool, size, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD);
}

TransferBufferData* TransferManager::AcquireDownloadTB(uint32_t size)
{
    return AcquireTB(download_pool, size, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD);
}

void TransferManager::MarkReturnable(TransferBufferData* tbd)
{
    if (tbd) tbd->returnable.store(true, std::memory_order_relaxed);
}

void TransferManager::DrainReturnable(std::vector<std::unique_ptr<TransferBufferData>>& pool)
{
    for (auto& entry : pool) {
        if (!entry->returnable.load(std::memory_order_relaxed)) continue;
        entry->returnable.store(false, std::memory_order_relaxed);
        ReleaseTB(entry.get());
    }
}

TransferBufferData* TransferManager::AcquireTB(std::vector<std::unique_ptr<TransferBufferData>>& pool, uint32_t size, SDL_GPUTransferBufferUsage usage)
{
    if (size == 0) return nullptr;

    DrainReturnable(pool);

    TransferBufferData* tbd = EnsureTBCapacity(pool, size, usage);   // уже помечен busy
    if (!tbd) return nullptr;

    tbd->mapped = SDL_MapGPUTransferBuffer(dev, tbd->tb, false);
    if (!tbd->mapped)
    {
        Log::Warn("Failed to map transfer buffer ({} bytes): {}", tbd->size, SDL_GetError());
        ReleaseTB(tbd);
        return nullptr;
    }
    return tbd;
}

TransferBufferData* TransferManager::EnsureTBCapacity(std::vector<std::unique_ptr<TransferBufferData>>& pool, uint32_t size, SDL_GPUTransferBufferUsage usage)
{
    // Наименьший подходящий свободный — чтобы большие буферы не разбазаривались на мелочь.
    TransferBufferData* best = nullptr;
    for (auto& entry : pool)
        if (!entry->busy && entry->size >= size && (!best || entry->size < best->size))
            best = entry.get();
    if (best) { best->busy = true; return best; }

    SDL_GPUTransferBufferCreateInfo info{};
    info.size = SizeClass(size);
    info.usage = usage;

    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(dev, &info);
    if (!tb)
    {
        Log::Warn("Failed to create transfer buffer ({} bytes): {}", info.size, SDL_GetError());
        return nullptr;
    }

    auto entry = std::make_unique<TransferBufferData>();
    entry->tb = tb;
    entry->size = info.size;
    entry->busy = true;
    TransferBufferData* tbd = entry.get();

    pool.push_back(std::move(entry));
    Log::Info("TransferManager: new {} transfer buffer {} bytes (pool size {})",
        usage == SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD ? "upload" : "download",
        info.size, (uint32_t)pool.size());
    return tbd;
}

void TransferManager::ReleaseTB(TransferBufferData* tbd)
{
    if (!tbd) return;

    if (!tbd->busy)
    {
        Log::Warn("TransferManager: release of a non-acquired transfer buffer");
        return;
    }
    if (tbd->mapped)
    {
        SDL_UnmapGPUTransferBuffer(dev, tbd->tb);
        tbd->mapped = nullptr;
    }
    tbd->busy = false;
}

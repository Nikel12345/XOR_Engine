#include "PCH.h"
#include "ThreadController.h"
#include "SlotController.h"
#include "EngineProfiler.h"

ThreadController::ThreadController(SlotController* slot_controller, bool frame_skip)
{
    this->slot_controller = slot_controller;
    // Без рендера слоты не освобождаются, и sim без пропуска кадров встал бы навсегда.
    this->frame_skip = frame_skip || DISABLE_RENDER;
    fps_counter = new AvgRateCounter("FPS", 20);
    ups_counter = new AvgRateCounter("UPS", 20);
}

void ThreadController::SetComputeCallback(ComputeCallback cb)
{
    compute_callback = std::move(cb);
}

void ThreadController::SetGameIterationCallback(GameIterCallback cb)
{
    game_iter_callback = std::move(cb);
}

void ThreadController::SetPrepareCallback(PrepareCallback cb)
{
    prepare_callback = std::move(cb);
}

void ThreadController::SetUploadCallback(UploadCallback cb)
{
    upload_callback = std::move(cb);
}

void ThreadController::SetRenderCallback(RenderCallback cb)
{
    render_callback = std::move(cb);
}

void ThreadController::SetFenceCallback(FenceCallback cb)
{
    fence_callback = std::move(cb);
}

void ThreadController::StartThreads()
{
    if (!game_iter_callback || !prepare_callback || !upload_callback || !compute_callback || !render_callback || !fence_callback) {
        if (!game_iter_callback) {
            Log::Warn("No game_iter");
        }
        if (!prepare_callback) {
            Log::Warn("No prep");
        }
        if (!upload_callback) {
            Log::Warn("No upload");
        }
        if (!compute_callback) {
            Log::Warn("No compute");
        }
        if (!render_callback) {
            Log::Warn("No render");
        }
        if (!fence_callback) {
            Log::Warn("No fence");
        }
        return;
    }
    running.store(true);
    game_n_prep_iter_thread = std::thread(&ThreadController::SimulationThread, this);

    // Для дебага
    if (!DISABLE_UPLOAD)
        upload_thread = std::thread(&ThreadController::UploadThread, this);
    compute_thread = std::thread(&ThreadController::ComputeThread, this);
    if (!DISABLE_RENDER) {
        render_thread = std::thread(&ThreadController::RenderThread, this);
        fence_thread  = std::thread(&ThreadController::FenceThread, this);
    }
    if (DISABLE_RENDER || DISABLE_UPLOAD)
        Log::Warn("ThreadController: DIAG mode - DISABLE_RENDER={} DISABLE_UPLOAD={}",
                (int)DISABLE_RENDER, (int)DISABLE_UPLOAD);
}

ThreadController::~ThreadController()
{
    Shutdown();
}

void ThreadController::Shutdown()
{
    running.store(false);
    // ДО join'ов: поток на condvar слота сам по себе выключения running не увидит.
    if (slot_controller)
        slot_controller->NotifyShutdown();
    if (game_n_prep_iter_thread.joinable())
        game_n_prep_iter_thread.join();
    if (upload_thread.joinable())
        upload_thread.join();
    if (compute_thread.joinable())
        compute_thread.join();
    if (render_thread.joinable())
        render_thread.join();
    if (fence_thread.joinable())
        fence_thread.join();
}

void ThreadController::SimulationThread()
{
    while (running.load())
    {
        auto frame_start = std::chrono::high_resolution_clock::now();

        ups_counter->start();

        uint8_t slot;
        {
            PROF_SCOPE(Sim, "slot_wait (waiting for a free slot)");
            slot = slot_controller->GetFreeSlotIndex(frame_skip);
            if (!frame_skip and slot == INVALID_SLOT)
            {
                slot = slot_controller->WaitFreeSlotIndex(frame_skip);
            }
        }

        if (!running.load(std::memory_order_relaxed))
            break;

        {
            PROF_SCOPE(Sim, "game_iter (Game::MainIterate)");
            game_iter_callback();
        }
        if (slot != INVALID_SLOT) {
            PROF_SCOPE(Sim, "prepare_total (Engine::PrepareFunc)");
            prepare_callback(slot);
        }
        ups_counter->end();
        PROF_FRAME(Sim);

        const uint32_t limit = ups_limit.load(std::memory_order_relaxed);
        if (limit == 0)
        {
            continue;
        }
        auto frame_end = std::chrono::high_resolution_clock::now();
        double elapsed_ms = std::chrono::duration<double, std::milli>(frame_end - frame_start).count();
        const double period_ms = 1000.0 / limit;

        if (elapsed_ms < period_ms)
        {
            // Не дробный остаток: sleep_for в MSVC округлит его вверх до миллисекунды, и при лимите 60 выйдет
            // около 57.
            std::this_thread::sleep_for(std::chrono::floor<std::chrono::milliseconds>(
                std::chrono::duration<double, std::milli>(period_ms - elapsed_ms)));
        }
    }
}


void ThreadController::UploadThread()
{
    while (running.load(std::memory_order_relaxed))
    {
        bool processed = false;

        for (uint8_t slot = 0; slot < BUFFERING_LEVEL; ++slot)
        {
            if (!slot_controller->IsUploadingSlot(slot)) {
                continue;
            }
            // Фенсы ставятся ДО перевода в UPLOADING — проверка защитная.
            if (slot_controller->GetSlotsData()[slot].upload.Empty()) {
                continue;
            }

            upload_callback(slot);
            processed = true;
        }

        if (!processed)
        {
            // Пока конвейер полон, цикл сюда не попадает: стадия стоит в kernel-wait.
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
    }
}

void ThreadController::ComputeThread()
{
    while (running.load())
    {
        uint8_t slot = slot_controller->WaitComputableSlot(frame_skip);
        if (slot == INVALID_SLOT)   // останов
            break;

        compute_callback(slot);
    }
}

void ThreadController::RenderThread()
{
    if (!render_callback) {
        Log::Warn("ThreadController::RenderThread: no render callback set");
        return;
    }

    while (running.load())
    {
        auto frame_start = std::chrono::high_resolution_clock::now();

        uint8_t slot = slot_controller->WaitRenderableSlot(frame_skip);
        if (slot == INVALID_SLOT)   // останов
            break;
        fps_counter->start();

        while (running.load())
        {
            if (render_callback(slot))
            {
                fps_counter->end();
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }

        const uint32_t limit = fps_limit.load(std::memory_order_relaxed);
        if (limit == 0)
        {
            continue;
        }
        auto frame_end = std::chrono::high_resolution_clock::now();
        double elapsed_ms = std::chrono::duration<double, std::milli>(
            frame_end - frame_start
        ).count();
        const double period_ms = 1000.0 / limit;

        if (elapsed_ms < period_ms)
        {
            // Целые миллисекунды вниз — по той же причине, что в SimulationThread.
            std::this_thread::sleep_for(std::chrono::floor<std::chrono::milliseconds>(
                std::chrono::duration<double, std::milli>(period_ms - elapsed_ms)));
        }
    }
}

void ThreadController::FenceThread()
{
    while (running.load(std::memory_order_relaxed))
    {
        bool processed = false;

        for (uint8_t slot = 0; slot < BUFFERING_LEVEL; ++slot)
        {
            if (!slot_controller->IsRenderingSlot(slot)) {
                continue;
            }
            if (slot_controller->GetSlotsData()[slot].render.Empty()) {
                continue;
            }

            fence_callback(slot);
            processed = true;
        }

        if (!processed)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
}

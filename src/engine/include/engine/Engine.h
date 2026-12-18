#pragma once
#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include "config.h"
#include "Aliases.h"

class QueueManager;
class TransferManager;
class BufferManager;
class TextureManager;
class ShaderManager;
class PipeManager;
class ModelManager;
class PassManager;
class ObjectManager;
class CameraManager;
class SlotController;
class ThreadController;
class MaterialManager;
class InputManager;
class TextureLoader;
class FontManager;
class BatchBuilder;
class DrawPopulation;
class PIB_DataModule;
class CullingDataModule;
class TransformDataModule;
class InstanceDataModule;
class LightDataModule;
class IndirectDataModule;
class TextureStateDataModule;
class UI_DataModule;
class UI_ClipDataModule;
class TransformHierarchySystem;
class UI_Manager;
class EngineContext;
struct TransferBufferData;
struct PrepassTimingReport;
struct ImDrawData;

struct EngineSizeState {
    // Размер, полноэкранность и CHANGED в одном слове. Прочитанные порознь, они дают дрейну новый размер
    // без CHANGED, и дрейн отправляет окну старый размер: ресайз игрока откатывается.
    std::atomic<uint64_t> window{ 0 };
    // Поручение окну от дрейна: Pack с SET_SIZE и SET_FULLSCREEN, 0 — пусто. Пишет дрейн, новое заменяет
    // старое; main выполняет и очищает.
    std::atomic<uint64_t> window_request{ 0 };
    // Желаемый режим презентации; render сверяет его со своим применённым перед acquire.
    std::atomic<SDL_GPUPresentMode> present_mode{ SDL_GPU_PRESENTMODE_VSYNC };
    // Режимы, которые поддерживает окно: бит 1 << SDL_GPUPresentMode. Поверхность опрашивают только
    // InitPlatform до старта потоков и render: опрос с другого потока, совпавший с пересозданием
    // свопчейна, нарушает внешнюю синхронизацию поверхности Vulkan.
    std::atomic<uint32_t>           supported_present_modes{ 0 };
    // Поддержка могла смениться: окно переехало на другой монитор (ставит main) или режим не встал
    // (ставит render). Снимает render, опросив поверхность заново.
    std::atomic<bool>               present_modes_stale{ false };

    // Ширина и высота — по 30 бит: ширина в битах 32–61, высота в 0–29.
    static constexpr uint32_t MAX_SIZE       = (1u << 30) - 1;
    static constexpr uint64_t SET_SIZE       = 1ull << 30;
    static constexpr uint64_t FULLSCREEN     = 1ull << 31;
    static constexpr uint64_t SET_FULLSCREEN = 1ull << 62;
    // Окно разошлось с переменными окна: игрок, ОС или поручение, которое окно не приняло в точности.
    // Ставит main (OnWindowChanged), снимает дрейн.
    static constexpr uint64_t CHANGED        = 1ull << 63;

    static uint64_t Pack(uint32_t w, uint32_t h, bool fullscreen) {
        return (static_cast<uint64_t>(w) << 32) | h | (fullscreen ? FULLSCREEN : 0);
    }
    static uint32_t W(uint64_t v) { return static_cast<uint32_t>((v >> 32) & MAX_SIZE); }
    static uint32_t H(uint64_t v) { return static_cast<uint32_t>(v & MAX_SIZE); }
    static bool     Fullscreen(uint64_t v) { return (v & FULLSCREEN) != 0; }

    float WindowW() const { return static_cast<float>(W(window.load(std::memory_order_relaxed))); }
    float WindowH() const { return static_cast<float>(H(window.load(std::memory_order_relaxed))); }
};

struct EngineConfig {
    const char* title = "SDL_Engine";
    uint32_t width = 800;
    uint32_t height = 600;
    SDL_WindowFlags window_flags = SDL_WINDOW_RESIZABLE;
    // ЖЕЛАЕМЫЕ: неподдержанные молча падают на VSYNC/SDR (устройство спрашивается в InitPlatform).
    SDL_GPUPresentMode present_mode = SDL_GPU_PRESENTMODE_MAILBOX;
    SDL_GPUSwapchainComposition composition = SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
    uint32_t fps_limit = 60;   // 0 — без лимита
    uint32_t ups_limit = 60;   // 0 — без лимита
    bool frame_skip = false;   // false — lockstep: sim ждёт показа каждого кадра, true — skip
#ifdef NDEBUG
    bool gpu_debug = false;
#else
    bool gpu_debug = true;
#endif
    uint32_t vulkan_major = 1;
    uint32_t vulkan_minor = 2;
};

class Engine
{
public:
    explicit Engine(const EngineConfig& cfg);
    bool IsValid() const { return init_ok; }
    QueueManager* GetQueueManager() const { return queue_manager; }
    TransferManager* GetTransferManager() const { return transfer_manager; }
    BufferManager* GetBufferManager() const { return buffer_manager; }
    TextureManager* GetTextureManager() const { return texture_manager; }
    ShaderManager* GetShaderManager() const { return shader_manager; }
    PipeManager* GetPipeManager() const { return pipe_manager; }
    ModelManager* GetModelManager() const { return model_manager; }
    PassManager* GetPassManager() const { return pass_manager; }
    ObjectManager* GetObjectManager() const { return object_manager; }
    CameraManager* GetCameraManager() const { return camera_manager; }
    MaterialManager* GetMaterialManager() const { return material_manager; }
    BatchBuilder* GetBatchBuilder() const { return batch_builder; }

    EngineContext* GetEngineContext() { return engine_context; }

    ThreadController* GetThreadController() const { return thread_controller; }

    InputManager* GetInputManager() const { return input_manager; }

    PIB_DataModule* GetPIBDataModule() const { return pib_data_module; }
    TransformDataModule* GetTransformDataModule() const { return transform_data_module; }
    LightDataModule* GetLightDataModule() const { return light_data_module; }
    CullingDataModule* GetCullingDataModule() const { return culling_data_module; }
    UI_DataModule* GetUIDataModule() const { return ui_data_module; }
    UI_Manager* GetUIManager() const { return ui_manager; }


    void SaveScene(const SceneName& scene_name, const std::string& scenes_root, const std::string& slot);
    void LoadScene(const SceneName& scene_name, const std::string& scenes_root, const std::string& slot);
    void LoadUI();
    void SaveUI();

    void TickFunc();

    void PrepareFunc(uint8_t idx);

    void UploadFunc(uint8_t slot);

    void ComputeFunc(uint8_t slot);

    bool RenderFunc(uint8_t idx);

    void FenceFunc(uint8_t slot);

    void BeginImGuiFrame();

    void EndImGuiFrame();

    // Колбэк зовёт SIM-поток. Задавать ДО Run().
    void SetGameIterate(std::function<void()> cb);

    // ОБЯЗАН зваться с main-потока: очередь сообщений окна привязана к потоку-создателю. Блокирует
    // до выхода; к возврату потоки конвейера уже остановлены и присоединены.
    int Run();

    // Можно с любого потока; насос заметит на следующей итерации.
    void RequestQuit() { running.store(false, std::memory_order_relaxed); }

    // Размер ОКНА и единственный размер, который движок знает. Во сколько пикселей рисуется сама
    // сцена, решает набор проходов, и знать это движку незачем: кому нужны настоящие пиксели —
    // берёт их с таргета, с которым работает.
    float GetWindowWidth()  const { return size_state.WindowW(); }
    float GetWindowHeight() const { return size_state.WindowH(); }

    ~Engine();

private:
    // Шаг LoadScene: сносит всё загруженное — ресурсы без CodeOwned, сущности всех сцен, активность
    // сцены, дерево UI с ui_path и выделение редактора.
    void ClearScenes();

    void UpdateTextInput();

    bool InitPlatform(const EngineConfig& cfg);
    void DrainSettings();
    // Звать с MAIN-потока. Публикует размер и полноэкранность окна, и только их: таргеты пересоздаст
    // гейт RenderFunc. CHANGED — если окно разошлось с shown, тем, что уже показывают переменные окна.
    void OnWindowChanged(uint64_t shown);

    void PrepareFuncPrepassUndepended(uint8_t idx);
    void PrepareFuncPrepassDepended(uint8_t idx);

    void InitDefaultBufferUpdaters();
    void InitPasses();

    EngineSizeState size_state;
    std::function<void()> game_iterate;

    // Рендер-поток стоит на всю загрузку сцены: компромисс «редактор читает живой ECS без замков»
    std::mutex scene_swap_mutex;
    std::mutex imgui_input_mutex;

    SDL_Window* win = nullptr;
    bool        text_input_was_wanted = false;
    SDL_GPUDevice* dev = nullptr;
    // Параметры свопчейна, выставленные в SDL: обратно SDL их не отдаёт. После InitPlatform — только render.
    SDL_GPUSwapchainComposition swapchain_composition  = SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
    SDL_GPUPresentMode          swapchain_present_mode = SDL_GPU_PRESENTMODE_VSYNC;
    QueueManager* queue_manager = nullptr;
    TransferManager* transfer_manager = nullptr;
    BufferManager* buffer_manager = nullptr;
    TextureManager* texture_manager = nullptr;
    ShaderManager* shader_manager = nullptr;
    PipeManager* pipe_manager = nullptr;
    ModelManager* model_manager = nullptr;
    PassManager* pass_manager = nullptr;
    ObjectManager* object_manager = nullptr;
    CameraManager* camera_manager = nullptr;
    SlotController* slot_controller = nullptr;
    ThreadController* thread_controller = nullptr;
    MaterialManager* material_manager = nullptr;
    InputManager* input_manager = nullptr;
    TextureLoader* texture_loader = nullptr;
    FontManager* font_manager = nullptr;

    BatchBuilder* batch_builder = nullptr;
    DrawPopulation* draw_population = nullptr;

    PIB_DataModule* pib_data_module = nullptr;
    CullingDataModule* culling_data_module = nullptr;
    TransformDataModule* transform_data_module = nullptr;
    InstanceDataModule* instance_data_module = nullptr;
    LightDataModule* light_data_module = nullptr;
    IndirectDataModule* indirect_data_module = nullptr;
    TextureStateDataModule* tex_state_data_module = nullptr;
    UI_DataModule* ui_data_module = nullptr;
    UI_ClipDataModule* ui_clip_data_module = nullptr;
    TransformHierarchySystem* transform_hierarchy = nullptr;
    UI_Manager* ui_manager = nullptr;
    std::string ui_path;

    EngineContext* engine_context = nullptr;
    bool init_ok = false;
    std::atomic<bool> running{ false };
    ImDrawData* imgui_draw_data = nullptr;

    TransferBufferData* pending_upload_tbs[BUFFERING_LEVEL] = {};
    TransferBufferData* pending_texture_tbs[BUFFERING_LEVEL] = {};

    std::chrono::steady_clock::time_point last_frame_done_time{};
    bool last_frame_done_valid = false;
};

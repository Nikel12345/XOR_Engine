#pragma once
#include <atomic>
#include <deque>
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include "CameraStruct.h"
#include "Utils.h"

struct UploadTask;
struct BufferData;
class BufferManager;

class CameraManager {
public:
    CameraManager() = default;
    Camera* CreateCamera(float width, float height, float fov_y = Camera::DEFAULT_FOV_Y, float near_plane = Camera::DEFAULT_NEAR_PLANE, float far_plane = Camera::DEFAULT_FAR_PLANE);
    int CameraCount() const { return safe_size_i(cameras.size()); }
    Camera* GetCamera(int index);
    void SetActiveCamera(int index);
    Camera* GetActiveCamera();
    
    uint32_t CalculateCameraSize();
    void StoreActiveCamera(BufferManager* bm, UploadTask* task);
    void StoreActiveCamera(BufferManager* bm, SDL_GPUCopyPass* cp);

private:
    // deque: CreateCamera отдаёт указатель на элемент, и добавление в конец его не двигает.
    std::deque<Camera> cameras;
    // Рендер-поток (инспектор) берёт активную камеру, пока sim может создавать новые: перебор
    // контейнера читал бы его карту блоков в момент её переезда.
    std::atomic<Camera*> active = nullptr;
};
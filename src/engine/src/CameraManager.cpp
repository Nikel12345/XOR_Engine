#include "PCH.h"
#include "CameraManager.h"
#include "BufferManager.h"

Camera* CameraManager::CreateCamera(float width, float height, float fov_y, float near_plane, float far_plane)
{
    cameras.emplace_back(width, height, fov_y, near_plane, far_plane);
    Camera* camera = &cameras.back();
    if (!active) active = camera;
    return camera;
}

Camera* CameraManager::GetCamera(int index)
{
    if (index < 0 || index >= CameraCount()) return nullptr;
    return &cameras[safe_i_u32(index)];
}

void CameraManager::SetActiveCamera(int index)
{
    if (index < 0 || index >= safe_size_i(cameras.size())) {
        Log::Warn("SetActiveCamera: camera {} does not exist ({} cameras) - active camera unchanged.", index, cameras.size());
        return;
    }
    active = &cameras[safe_i_u32(index)];
}

Camera* CameraManager::GetActiveCamera()
{
    Camera* camera = active;
    if (!camera) Log::Warn("No active camera");
    return camera;
}

uint32_t CameraManager::CalculateCameraSize()
{
	return active ? sizeof(CameraData) : 0;
}

void CameraManager::StoreActiveCamera(BufferManager* bm, UploadTask* task)
{
    Camera* cam = active;
    if (!cam) return;

    CameraData data;
    data.view = cam->GetView();
    data.proj = cam->GetProj();

	bm->UploadToTransferBuffer(task, sizeof(CameraData), &data);
}

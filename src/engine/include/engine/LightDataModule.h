#pragma once
#include <string>
#include <vector>
#include <glm/glm.hpp>
#include "LightStruct.h"
#include "RenderSnapshot.h"
#include "config.h"
#include "Utils.h"

struct UploadTask;
struct SceneData;
class BufferManager;
class ObjectManager;
class Camera;

struct LightCamera {
    glm::mat4 view;
    glm::mat4 proj;
};

class LightDataModule {
public:
    static constexpr uint32_t SHADOW_LAYER_LIMIT = 8;

    LightDataModule();
    void StampShadowCameras(ObjectManager* om, SceneData* scene, uint8_t slot);
    uint32_t CalculateLightSize(uint8_t slot) const;
    void StoreLightData(BufferManager* bm, UploadTask* task, uint8_t slot) const;
    uint32_t CalculateLightCamerasSize(uint8_t slot) const;
    void StoreLightCameras(BufferManager* bm, UploadTask* task, uint8_t slot) const;

    uint32_t AskNumLightCameras(uint8_t slot) const {
        return safe_u32(snapshots[slot].cams.size());
    }
    uint32_t AskNumLights(uint8_t slot) const { return snapshots[slot].num_lights; }
    const std::vector<RenderSnap::ShadowCam>& AskShadowCameras(uint8_t slot) const {
        return snapshots[slot].cams;
    }

    // Занят ли слой теневого массива камерой в ЭТОМ слоте. Слоёв в атласе фиксированное число, а
    // камер столько, сколько дала сцена, поэтому хвост слоёв держит мусор прошлой сцены — его не
    // читают (проход рисует только num_cams слоёв) и обрабатывать не должны.
    bool IsShadowLayerUsed(uint8_t slot, uint32_t layer) const {
        return layer < snapshots[slot].cams.size();
    }

private:
    RenderSnap::LightCams snapshots[BUFFERING_LEVEL];
    std::vector<LightLayout> light_layouts[BUFFERING_LEVEL];
    std::vector<LightCamera> light_cameras[BUFFERING_LEVEL];
    std::string unfit_shadow_lights;
};

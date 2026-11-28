#include "PCH.h"
#include "LightDataModule.h"
#include "BaseComponents.h"
#include "Utils.h"
#include "BufferManager.h"
#include "CameraStruct.h"
#include "ObjectManager.h"

static constexpr int SPOT_LIGHT_CAMERAS = 1;
static constexpr int SPHERE_LIGHT_CAMERAS = 6;

LightDataModule::LightDataModule()
{
}

uint32_t LightDataModule::CalculateLightSize(ObjectManager* om, SceneData* scene)
{
    total_size = 0;

    om->ForEachArchetype<Positions, SpotLightComponent>(
        scene,
        [&](ComponentArray<Positions, void>* posArr,
            ComponentArray<SpotLightComponent, void>*)
        {
            total_size += safe_u32(posArr->size()) * sizeof(LightLayout);
        }
    );
    om->ForEachArchetype<Positions, SphereLightComponent>(
        scene,
        [&](ComponentArray<Positions, void>* posArr,
            ComponentArray<SphereLightComponent, void>*)
        {
            total_size += safe_u32(posArr->size()) * sizeof(LightLayout);
        }
    );
    // Directional: позиции нет, считаем по самому компоненту. Один LightLayout на источник.
    om->ForEachArchetype<DirectLightComponent>(
        scene,
        [&](ComponentArray<DirectLightComponent, void>* arr)
        {
            total_size += safe_u32(arr->size()) * sizeof(LightLayout);
        }
    );

    return total_size;
}

void LightDataModule::StoreLightData(BufferManager* bm, UploadTask* task, ObjectManager* om, SceneData* scene) {
    // Порядок типов или отбор не как в StampShadowCameras — смещение укажет на чужой слой тени.
    constexpr int no_camera = -1;
    int offset = 0;
    om->ForEach<DirectLightComponent>(scene,
        [&](DirectLightComponent& light) {
            DirectLightComponent::DirectLightData& d = light.light_data;

            glm::vec3 dir = glm::normalize(glm::vec3(d.dir_x, d.dir_y, d.dir_z));

            LightLayout light_layout{};
            // Позиции у directional нет — x/y/z не используются шейдером.
            light_layout.x = 0.0f;
            light_layout.y = 0.0f;
            light_layout.z = 0.0f;
            // w (source_radius) простаивает у directional → переиспользуем под число каскадов.
            light_layout.w = static_cast<float>(d.cascade_count);
            light_layout.dir_x = dir.x;
            light_layout.dir_y = dir.y;
            light_layout.dir_z = dir.z;
            light_layout.angle_tan = 0.0f;
            light_layout.r = d.r;
            light_layout.g = d.g;
            light_layout.b = d.b;
            light_layout.power = d.power;
            light_layout.max_range = 0.0f;
            light_layout.type = static_cast<int>(LightTypes::DIRECT);
            light_layout.offset = d.HasShadowLayers() ? offset : no_camera;
            light_layout.padding = 0;
            if (d.HasShadowLayers()) offset += d.cascade_count;
            bm->UploadToTransferBuffer(task, sizeof(LightLayout), &light_layout);
        });

    om->ForEach<Positions, SpotLightComponent>(scene,
        [&](SoAElement<Positions> pos_el, SpotLightComponent& light) {
            Positions& P = pos_el.container();
            size_t i = pos_el.i();

            LightLayout light_layout{};
            light_layout.x = P.x[i];
            light_layout.y = P.y[i];
            light_layout.z = P.z[i];
            light_layout.w = light.light_data.source_radius;
            light_layout.dir_x = light.light_data.dir_x;
            light_layout.dir_y = light.light_data.dir_y;
            light_layout.dir_z = light.light_data.dir_z;
            light_layout.angle_tan = light.light_data.source_angle;
            light_layout.r = light.light_data.r;
            light_layout.g = light.light_data.g;
            light_layout.b = light.light_data.b;
            light_layout.power = light.light_data.power;
            light_layout.max_range = light.light_data.GetMaxDistance();
            light_layout.type = static_cast<int>(LightTypes::SPOT);
            light_layout.offset = light.light_data.HasShadowLayers() ? offset : no_camera;
            light_layout.padding = 0;
            if (light.light_data.HasShadowLayers()) offset += SPOT_LIGHT_CAMERAS;
            bm->UploadToTransferBuffer(task, sizeof(LightLayout), &light_layout);
        });

    om->ForEach<Positions, SphereLightComponent>(scene,
        [&](SoAElement<Positions> pos_el, SphereLightComponent& light) {
            Positions& P = pos_el.container();
            size_t i = pos_el.i();

            LightLayout light_layout{};
            light_layout.x = P.x[i];
            light_layout.y = P.y[i];
            light_layout.z = P.z[i];
            light_layout.w = light.light_data.source_radius;
            light_layout.dir_x = 0.0f;
            light_layout.dir_y = 0.0f;
            light_layout.dir_z = 0.0f;
            light_layout.angle_tan = 0.0f;
            light_layout.r = light.light_data.r;
            light_layout.g = light.light_data.g;
            light_layout.b = light.light_data.b;
            light_layout.power = light.light_data.power;
            light_layout.max_range = light.light_data.GetMaxDistance();
            light_layout.type = static_cast<int>(LightTypes::SPHERE);
            light_layout.offset = light.light_data.HasShadowLayers() ? offset : no_camera;
            light_layout.padding = 0;
            if (light.light_data.HasShadowLayers()) offset += SPHERE_LIGHT_CAMERAS;
            bm->UploadToTransferBuffer(task, sizeof(LightLayout), &light_layout);
        });
}

uint32_t LightDataModule::CalculateLightCamerasSize(uint8_t slot) const
{
    return safe_u32(snapshots[slot].cams.size()) * safe_u32(sizeof(LightCamera));
}

void LightDataModule::FitShadowLayers(ObjectManager* om, SceneData* scene)
{
    const int limit = safe_u32t_i(SHADOW_LAYER_LIMIT);
    int used = 0;
    std::string unfit;
    auto fit = [&](Entity e, bool& has_layers, int cameras, const char* kind) {
        has_layers = false;
        if (!om->Has<ShadowCasterComponent>(scene, e)) return;
        if (used + cameras > limit) {
            unfit += std::format("{}{} {} needs {}, {} free", unfit.empty() ? "" : "; ", kind, e, cameras, limit - used);
            return;
        }
        has_layers = true;
        used += cameras;
    };
    om->ForEach<DirectLightComponent>(scene,
        [&](Entity e, DirectLightComponent& light) { fit(e, light.light_data.has_shadow_layers, light.light_data.cascade_count, "sun"); });
    om->ForEach<Positions, SpotLightComponent>(scene,
        [&](Entity e, SoAElement<Positions>, SpotLightComponent& light) { fit(e, light.light_data.has_shadow_layers, SPOT_LIGHT_CAMERAS, "spot"); });
    om->ForEach<Positions, SphereLightComponent>(scene,
        [&](Entity e, SoAElement<Positions>, SphereLightComponent& light) { fit(e, light.light_data.has_shadow_layers, SPHERE_LIGHT_CAMERAS, "sphere"); });

    if (unfit == unfit_shadow_lights) return;
    unfit_shadow_lights = unfit;
    if (!unfit.empty())
        Log::Warn("LightDataModule: not enough shadow layers ({} in total), lit without shadow: {}.", limit, unfit);
}

void LightDataModule::StampShadowCameras(ObjectManager* om, SceneData* scene, uint8_t slot)
{
    std::vector<RenderSnap::ShadowCam>& cams = snapshots[slot].cams;
    cams.clear();   // capacity переживает кадры — аллокаций в steady state нет
    uint32_t& num_lights = snapshots[slot].num_lights;
    num_lights = 0;
    if (!scene) return;

    // Дальность читают и этот слепок, и StoreLightData того же кадра — пересчёт до обоих.
    om->ForEach<SpotLightComponent>(scene, [](SpotLightComponent& light) { light.light_data.ResolveDistance(); });
    om->ForEach<SphereLightComponent>(scene, [](SphereLightComponent& light) { light.light_data.ResolveDistance(); });

    FitShadowLayers(om, scene);

    om->ForEachArchetype<Positions, SpotLightComponent>(scene,
        [&](ComponentArray<Positions, void>* posArr, ComponentArray<SpotLightComponent, void>*) {
            num_lights += safe_u32(posArr->size());
        });
    om->ForEachArchetype<Positions, SphereLightComponent>(scene,
        [&](ComponentArray<Positions, void>* posArr, ComponentArray<SphereLightComponent, void>*) {
            num_lights += safe_u32(posArr->size());
        });
    om->ForEachArchetype<DirectLightComponent>(scene,
        [&](ComponentArray<DirectLightComponent, void>* arr) {
            num_lights += safe_u32(arr->size());
        });

    om->ForEach<DirectLightComponent, ShadowCasterComponent>(scene,
        [&](DirectLightComponent& light, ShadowCasterComponent&) {
            if (!light.light_data.HasShadowLayers()) return;
            for (int c = 0; c < light.light_data.cascade_count; ++c)
                cams.push_back({ light.light_data.CascadeFar(c), 1 });
        });
    om->ForEach<Positions, SpotLightComponent, ShadowCasterComponent>(scene,
        [&](SoAElement<Positions>, SpotLightComponent& light, ShadowCasterComponent) {
            if (!light.light_data.HasShadowLayers()) return;
            cams.push_back({ light.light_data.GetMaxDistance(), 0 });
        });
    om->ForEach<Positions, SphereLightComponent, ShadowCasterComponent>(scene,
        [&](SoAElement<Positions>, SphereLightComponent& light, ShadowCasterComponent) {
            if (!light.light_data.HasShadowLayers()) return;
            for (int face = 0; face < SPHERE_LIGHT_CAMERAS; ++face)
                cams.push_back({ light.light_data.GetMaxDistance(), 0 });
        });
}

inline void StoreSpotLightCamera(BufferManager* bm, UploadTask* task, Positions& P, size_t i, SpotLightComponent::SpotLightData& light) {

    glm::vec3 position = glm::vec3(P.x[i], P.y[i], P.z[i]);

    glm::vec3 dir = glm::normalize(glm::vec3(
        light.dir_x, light.dir_y, light.dir_z));

    glm::vec3 up = (std::abs(dir.y) > 0.99f)
        ? glm::vec3(1.0f, 0.0f, 0.0f)
        : glm::vec3(0.0f, 1.0f, 0.0f);

    glm::mat4 view = glm::lookAt(position, position + dir, up);

    float fov = 2.0f * std::atan(light.source_angle);
    glm::mat4 proj = glm::perspectiveZO(
        fov, 1.0f, 0.05f, light.GetMaxDistance());

    LightCamera lc{};
    lc.view = view;
    lc.proj = proj;

    bm->UploadToTransferBuffer(task, sizeof(LightCamera), &lc);
}

static const glm::vec3 cubeDirs[6] = {
    { 1,  0,  0}, {-1,  0,  0},  // +X, -X
    { 0,  1,  0}, { 0, -1,  0},  // +Y, -Y
    { 0,  0,  1}, { 0,  0, -1}   // +Z, -Z
};
// Выводится из Vulkan spec cubemap UV convention
static const glm::vec3 cubeUps[6] = {
    { 0, 1,  0},  // +X: cam_x=-rz, cam_y=-ry 
    { 0, 1,  0},  // -X: cam_x=+rz, cam_y=-ry 
    { 0,  0,  1},  // +Y: cam_x=+rx, cam_y=+rz 
    { 0,  0, -1},  // -Y: cam_x=+rx, cam_y=-rz 
    { 0, 1,  0},  // +Z: cam_x=+rx, cam_y=-ry 
    { 0, 1,  0},  // -Z: cam_x=-rx, cam_y=-ry 
};


inline void StoreSphereLightCameras(BufferManager* bm, UploadTask* task, Positions& P, size_t i, SphereLightComponent::SphereLightData& light) {
	glm::vec3 position = glm::vec3(P.x[i], P.y[i], P.z[i]);
    glm::mat4 proj = glm::perspectiveZO(
		glm::radians(91.0f), 1.0f, 0.05f, light.GetMaxDistance());
    for (int face = 0; face < 6; ++face)
    {
        glm::mat4 view = glm::lookAt(
            position, position + cubeDirs[face], cubeUps[face]);
        LightCamera lc{};
        lc.view = view;
        lc.proj = proj;
        bm->UploadToTransferBuffer(task, sizeof(LightCamera), &lc);
	}
}

inline void StoreDirectionalCascades(BufferManager* bm, UploadTask* task,
    DirectLightComponent::DirectLightData& d) {
    glm::vec3 dir = glm::normalize(glm::vec3(d.dir_x, d.dir_y, d.dir_z));
    glm::vec3 center = glm::vec3(d.center_x, d.center_y, d.center_z);
    glm::vec3 up = (std::abs(dir.y) > 0.99f)
        ? glm::vec3(1.0f, 0.0f, 0.0f)
        : glm::vec3(0.0f, 1.0f, 0.0f);

    for (int c = 0; c < d.cascade_count; ++c) {
        float he    = d.CascadeExtent(c);
        float depth = d.CascadeDepth(c);
        glm::vec3 eye = center - dir * depth;
        glm::mat4 view = glm::lookAt(eye, eye + dir, up);
        glm::mat4 proj = glm::orthoZO(
            -he, he,
            -he, he,
            0.0f, 2.0f * depth);

        LightCamera lc{};
        lc.view = view;
        lc.proj = proj;
        bm->UploadToTransferBuffer(task, sizeof(LightCamera), &lc);
    }
}

void LightDataModule::StoreLightCameras(BufferManager* bm, UploadTask* task, ObjectManager* om, SceneData* scene) {
    // Порядок или отбор не как в StampShadowCameras — камеры следующих источников съедут на чужие
    // слои, а лишние не влезут в буфер (его размер — число камер слепка).
    om->ForEach<DirectLightComponent, ShadowCasterComponent>(scene,
        [&](DirectLightComponent& light, ShadowCasterComponent) {
            if (!light.light_data.HasShadowLayers()) return;
            StoreDirectionalCascades(bm, task, light.light_data);
        });
    om->ForEach<Positions, SpotLightComponent, ShadowCasterComponent>(scene,
        [&](SoAElement<Positions> pos_el, SpotLightComponent& light, ShadowCasterComponent) {
            if (!light.light_data.HasShadowLayers()) return;
            StoreSpotLightCamera(bm, task, pos_el.container(), pos_el.i(), light.light_data);
        });
    om->ForEach<Positions, SphereLightComponent, ShadowCasterComponent>(scene,
        [&](SoAElement<Positions> pos_el, SphereLightComponent& light, ShadowCasterComponent) {
            if (!light.light_data.HasShadowLayers()) return;
            StoreSphereLightCameras(bm, task, pos_el.container(), pos_el.i(), light.light_data);
        });
}


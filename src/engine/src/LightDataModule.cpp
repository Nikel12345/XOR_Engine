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

uint32_t LightDataModule::CalculateLightSize(uint8_t slot) const
{
    return safe_u32(light_layouts[slot].size()) * safe_u32(sizeof(LightLayout));
}

void LightDataModule::StoreLightData(BufferManager* bm, UploadTask* task, uint8_t slot) const
{
    bm->UploadToTransferBuffer(task, CalculateLightSize(slot), light_layouts[slot].data());
}

uint32_t LightDataModule::CalculateLightCamerasSize(uint8_t slot) const
{
    return safe_u32(light_cameras[slot].size()) * safe_u32(sizeof(LightCamera));
}

void LightDataModule::StoreLightCameras(BufferManager* bm, UploadTask* task, uint8_t slot) const
{
    bm->UploadToTransferBuffer(task, CalculateLightCamerasSize(slot), light_cameras[slot].data());
}

inline LightCamera SpotLightCamera(Positions& P, size_t i, SpotLightComponent::SpotLightData& light) {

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
    return lc;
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


inline LightCamera SphereLightCamera(Positions& P, size_t i, SphereLightComponent::SphereLightData& light, int face) {
	glm::vec3 position = glm::vec3(P.x[i], P.y[i], P.z[i]);
    LightCamera lc{};
    lc.view = glm::lookAt(
        position, position + cubeDirs[face], cubeUps[face]);
    lc.proj = glm::perspectiveZO(
		glm::radians(91.0f), 1.0f, 0.05f, light.GetMaxDistance());
    return lc;
}

inline LightCamera DirectionalCascadeCamera(DirectLightComponent::DirectLightData& d, int c) {
    glm::vec3 dir = glm::normalize(glm::vec3(d.dir_x, d.dir_y, d.dir_z));
    glm::vec3 center = glm::vec3(d.center_x, d.center_y, d.center_z);
    glm::vec3 up = (std::abs(dir.y) > 0.99f)
        ? glm::vec3(1.0f, 0.0f, 0.0f)
        : glm::vec3(0.0f, 1.0f, 0.0f);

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
    return lc;
}

void LightDataModule::StampShadowCameras(ObjectManager* om, SceneData* scene, uint8_t slot)
{
    std::vector<RenderSnap::ShadowCam>& cams = snapshots[slot].cams;
    std::vector<LightCamera>& cameras = light_cameras[slot];
    std::vector<LightLayout>& layouts = light_layouts[slot];
    cams.clear();   // capacity переживает кадры — аллокаций в steady state нет
    cameras.clear();
    layouts.clear();
    snapshots[slot].num_lights = 0;
    if (!scene) return;

    // Дальность читают камеры и раскладка ниже — пересчёт до них.
    om->ForEach<SpotLightComponent>(scene, [](SpotLightComponent& light) { light.light_data.ResolveDistance(); });
    om->ForEach<SphereLightComponent>(scene, [](SphereLightComponent& light) { light.light_data.ResolveDistance(); });

    // Поля источника пишет редактор с UI-потока: место в слоях, камеры и раскладка берут их из одного
    // прочтения, иначе число камер и смещения источников разойдутся между буферами и слепком.
    constexpr int no_camera = -1;
    const int limit = safe_u32t_i(SHADOW_LAYER_LIMIT);
    std::string unfit;
    auto fit = [&](Entity e, int needed, const char* kind) -> int {
        if (!om->Has<ShadowCasterComponent>(scene, e)) return no_camera;
        const int used = safe_u32t_i(safe_u32(cams.size()));
        if (used + needed > limit) {
            unfit += std::format("{}{} {} needs {}, {} free", unfit.empty() ? "" : "; ", kind, e, needed, limit - used);
            return no_camera;
        }
        return used;
    };

    om->ForEach<DirectLightComponent>(scene,
        [&](Entity e, DirectLightComponent& light) {
            DirectLightComponent::DirectLightData& d = light.light_data;
            const int cascades = d.cascade_count;
            const int offset = fit(e, cascades, "sun");
            if (offset != no_camera)
                for (int c = 0; c < cascades; ++c) {
                    cams.push_back({ d.CascadeFar(c), 1 });
                    cameras.push_back(DirectionalCascadeCamera(d, c));
                }

            glm::vec3 dir = glm::normalize(glm::vec3(d.dir_x, d.dir_y, d.dir_z));

            LightLayout light_layout{};
            // Позиции у directional нет — x/y/z не используются шейдером.
            light_layout.x = 0.0f;
            light_layout.y = 0.0f;
            light_layout.z = 0.0f;
            // w (source_radius) простаивает у directional → переиспользуем под число каскадов.
            light_layout.w = static_cast<float>(cascades);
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
            light_layout.offset = offset;
            light_layout.padding = 0;
            layouts.push_back(light_layout);
        });

    om->ForEach<Positions, SpotLightComponent>(scene,
        [&](Entity e, SoAElement<Positions> pos_el, SpotLightComponent& light) {
            Positions& P = pos_el.container();
            size_t i = pos_el.i();
            const int offset = fit(e, SPOT_LIGHT_CAMERAS, "spot");
            if (offset != no_camera) {
                cams.push_back({ light.light_data.GetMaxDistance(), 0 });
                cameras.push_back(SpotLightCamera(P, i, light.light_data));
            }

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
            light_layout.offset = offset;
            light_layout.padding = 0;
            layouts.push_back(light_layout);
        });

    om->ForEach<Positions, SphereLightComponent>(scene,
        [&](Entity e, SoAElement<Positions> pos_el, SphereLightComponent& light) {
            Positions& P = pos_el.container();
            size_t i = pos_el.i();
            const int offset = fit(e, SPHERE_LIGHT_CAMERAS, "sphere");
            if (offset != no_camera)
                for (int face = 0; face < SPHERE_LIGHT_CAMERAS; ++face) {
                    cams.push_back({ light.light_data.GetMaxDistance(), 0 });
                    cameras.push_back(SphereLightCamera(P, i, light.light_data, face));
                }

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
            light_layout.offset = offset;
            light_layout.padding = 0;
            layouts.push_back(light_layout);
        });

    snapshots[slot].num_lights = safe_u32(layouts.size());

    if (unfit == unfit_shadow_lights) return;
    unfit_shadow_lights = unfit;
    if (!unfit.empty())
        Log::Warn("LightDataModule: not enough shadow layers ({} in total), lit without shadow: {}.", limit, unfit);
}

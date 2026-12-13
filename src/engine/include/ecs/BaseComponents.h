#pragma once
#include "ComponentStorage.h"
#include "ResourceId.h"
#include "config.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <initializer_list>
#include <SDL3/SDL.h>

struct Accelerations : SoAProxyAddable<Accelerations> {
    using soa_tag = void;
    std::vector<float> x, y, z;
    size_t size() const { return x.size(); }
    auto columns() { return std::tie(x, y, z); }
};

struct AccelerationProxy {
    float x = 0, y = 0, z = 0;
    using related_soa = Accelerations;

    template<class SoA>
    void emplace_to(SoA& soa) const {
        soa.x.push_back(x);  soa.y.push_back(y);  soa.z.push_back(z);
    }
};

struct Velocities3 {
    float x = 0, y = 0, z = 0;
};
struct Velocities : SoAProxyAddable<Velocities> {
    using soa_tag = void;

    std::vector<float> x, y, z;
    size_t size() const { return x.size(); }
    auto columns() { return std::tie(x, y, z); }

    void MoveByAccelerations(const std::vector<float>& ax, const std::vector<float>& ay, const std::vector<float>& az);

};
struct VelocityProxy {
    float x = 0, y = 0, z = 0;
    using related_soa = Velocities;

    template<class SoA>
    void emplace_to(SoA& soa) const {
        soa.x.push_back(x);  soa.y.push_back(y);  soa.z.push_back(z);
    }
};

struct Positions : SoAProxyAddable<Positions> {
    using soa_tag = void;

    std::vector<float> scale_x, rot_xy, rot_xz, last_row_x,
                       rot_yx, scale_y, rot_yz, last_row_y,
                       rot_zx, rot_zy, scale_z, last_row_z,
                       x, y, z, last_row_w;
    size_t size() const { return x.size(); }
    auto columns() {
        return std::tie(scale_x, rot_xy, rot_xz, last_row_x, rot_yx, scale_y, rot_yz, last_row_y,
                        rot_zx, rot_zy, scale_z, last_row_z, x, y, z, last_row_w);
    }

    void MoveByVelocities(const std::vector<float>& vx, const std::vector<float>& vy, const std::vector<float>& vz);

};
struct PositionProxy16 {
    float scale_x = 1, rot_xy = 0,  rot_xz = 0,  last_row_x = 0,
          rot_yx = 0,  scale_y = 1, rot_yz = 0,  last_row_y = 0,
          rot_zx = 0,  rot_zy = 0,  scale_z = 1, last_row_z = 0,
          x = 0,       y = 0,       z = 0,       last_row_w = 1;
    using related_soa = Positions;

    template<class SoA>
    void emplace_to(SoA& soa) const {
        soa.scale_x.push_back(scale_x); soa.rot_xy.push_back(rot_xy);   soa.rot_xz.push_back(rot_xz);   soa.last_row_x.push_back(last_row_x);
        soa.rot_yx.push_back(rot_yx);   soa.scale_y.push_back(scale_y); soa.rot_yz.push_back(rot_yz);   soa.last_row_y.push_back(last_row_y);
        soa.rot_zx.push_back(rot_zx);   soa.rot_zy.push_back(rot_zy);   soa.scale_z.push_back(scale_z); soa.last_row_z.push_back(last_row_z);
        soa.x.push_back(x);             soa.y.push_back(y);             soa.z.push_back(z);             soa.last_row_w.push_back(last_row_w);
    }

};

struct Positions16 {
    float scale_x = 1, rot_xy = 0,  rot_xz = 0,  last_row_x = 0,
          rot_yx = 0,  scale_y = 1, rot_yz = 0,  last_row_y = 0,
          rot_zx = 0,  rot_zy = 0,  scale_z = 1, last_row_z = 0,
          x = 0,       y = 0,       z = 0,       last_row_w = 1;
};

struct Parents : SoAProxyAddable<Parents> {
    using soa_tag = void;
    std::vector<Entity> parent;
    size_t size() const { return parent.size(); }
    auto columns() { return std::tie(parent); }
};

struct ParentProxy {
    Entity parent;
    using related_soa = Parents;

    template<class SoA>
    void emplace_to(SoA& soa) const {
        soa.parent.push_back(parent);
    }
};

// Иерархия: родитель сущности лежит здесь, а её матрица ОТНОСИТЕЛЬНО него — в LocalMatrices,
// с полями и порядком чисел как у Positions. Каждый тик
// TransformHierarchySystem пишет Positions = матрица_родителя x эта.
struct ParentComponent {
    Entity parent = kNoEntity;
};

struct EditorHiddenComponent {};

struct GeneratedComponent {};

struct LocalMatrices : SoAProxyAddable<LocalMatrices> {
    using soa_tag = void;
    std::vector<float> scale_x, rot_xy, rot_xz, last_row_x,
                       rot_yx, scale_y, rot_yz, last_row_y,
                       rot_zx, rot_zy, scale_z, last_row_z,
                       x, y, z, last_row_w;
    size_t size() const { return x.size(); }
    auto columns() {
        return std::tie(scale_x, rot_xy, rot_xz, last_row_x, rot_yx, scale_y, rot_yz, last_row_y,
                        rot_zx, rot_zy, scale_z, last_row_z, x, y, z, last_row_w);
    }
};
struct LocalMatrixProxy16 {
    float scale_x = 1, rot_xy = 0,  rot_xz = 0,  last_row_x = 0,
          rot_yx = 0,  scale_y = 1, rot_yz = 0,  last_row_y = 0,
          rot_zx = 0,  rot_zy = 0,  scale_z = 1, last_row_z = 0,
          x = 0,       y = 0,       z = 0,       last_row_w = 1;
    using related_soa = LocalMatrices;
    template<class SoA>
    void emplace_to(SoA& soa) const {
        soa.scale_x.push_back(scale_x); soa.rot_xy.push_back(rot_xy);   soa.rot_xz.push_back(rot_xz);   soa.last_row_x.push_back(last_row_x);
        soa.rot_yx.push_back(rot_yx);   soa.scale_y.push_back(scale_y); soa.rot_yz.push_back(rot_yz);   soa.last_row_y.push_back(last_row_y);
        soa.rot_zx.push_back(rot_zx);   soa.rot_zy.push_back(rot_zy);   soa.scale_z.push_back(scale_z); soa.last_row_z.push_back(last_row_z);
        soa.x.push_back(x);             soa.y.push_back(y);             soa.z.push_back(z);             soa.last_row_w.push_back(last_row_w);
    }
};

struct LocalOffsets : SoAProxyAddable<LocalOffsets> {
    using soa_tag = void;
    std::vector<float> ox, oy, oz;
    size_t size() const { return ox.size(); }
    auto columns() { return std::tie(ox, oy, oz); }
};

struct LocalOffsetProxy {
    float ox, oy, oz;
    using related_soa = LocalOffsets;

    template<class SoA>
    void emplace_to(SoA& soa) const {
        soa.ox.push_back(ox);
        soa.oy.push_back(oy);
        soa.oz.push_back(oz);
    }
};

enum class TextureSlotRole;

// Индекс в Renderable::materials = SubMeshData::material_index сабмеша ЛЮБОГО уровня модели: модели
// уровней обязаны договориться о номерах частей.
struct MaterialSlot {
    MaterialId                                        per_lod[MAX_MODEL_LODS];   // пустой = часть на уровне не рисуется
    std::vector<std::pair<TextureSlotRole, uint32_t>> states;
};

// Пуш VariantLayout (BatchBuilder) и раскладка ячеек (TextureStateDataModule) обязаны считать
// секцию одинаково — только через эту функцию.
inline uint32_t StateSection(uint32_t material_index, uint32_t /*L*/) { return material_index; }

struct RecipeIdTag;
using RecipeId = ResourceId<RecipeIdTag>;

// recipe — кэш пары model + materials[i].per_lod, пустой пересчитывает DrawPopulation. Прямая запись
// model или per_lod кэш не сбросит, и сущность продолжит рисоваться старым сочетанием: правка идёт
// через EngineContext::ChangeModel/ChangeMaterial.
struct Renderable : SoAProxyAddable<Renderable> {
    using soa_tag = void;
    std::vector<uint8_t>                   visible;
    std::vector<float>                     alpha;
    std::vector<uint32_t>                  flags;
    std::vector<ModelId>                   model;
    std::vector<std::vector<MaterialSlot>> materials;
    std::vector<RecipeId>                  recipe;
    size_t size() const { return visible.size(); }
    auto columns() { return std::tie(visible, alpha, flags, model, materials, recipe); }
};

struct RenderableProxy {
    bool                      visible = true;
    float                     alpha = 1.0f;
    uint32_t                  flags = 0;
    ModelId                   model;
    std::vector<MaterialSlot> materials;
    using related_soa = Renderable;

    static RenderableProxy Single(ModelId model, std::initializer_list<MaterialId> mats, bool visible = true)
    {
        RenderableProxy p;
        p.visible = visible;
        p.model = model;
        p.materials.reserve(mats.size());
        for (MaterialId m : mats) { MaterialSlot s; s.per_lod[0] = m; p.materials.push_back(std::move(s)); }
        return p;
    }

    static RenderableProxy Lods(ModelId model, std::initializer_list<MaterialId> per_level, bool visible = true)
    {
        assert(per_level.size() <= MAX_MODEL_LODS);
        RenderableProxy p;
        p.visible = visible;
        p.model = model;
        MaterialSlot s;
        std::copy_n(per_level.begin(), std::min<size_t>(per_level.size(), MAX_MODEL_LODS), s.per_lod);
        p.materials.push_back(std::move(s));
        return p;
    }

    template<class SoA>
    void emplace_to(SoA& soa) const {
        soa.visible.push_back(visible ? 1 : 0);  soa.alpha.push_back(alpha);  soa.flags.push_back(flags);
        soa.model.push_back(model);              soa.materials.push_back(materials);
        soa.recipe.push_back(RecipeId{});
    }
};

struct TextureStateComponent {};

enum class LightTypes {
    SPOT,
    SPHERE,
    DIRECT
};

struct SpotLightComponent {
    struct SpotLightData {
        float source_radius = 0;
        float dir_x = 0, dir_y = 0, dir_z = 1;
        float source_angle = 0.3f;
        float r = 1, g = 1, b = 1;
        float power = 1;
        float attenuation = 1.0f;

        SpotLightData(
            float source_radius = 0,
            float dir_x = 0, float dir_y = 0, float dir_z = 1,
            float source_angle = 0.3f,
            float r = 1, float g = 1, float b = 1,
            float power = 1,
            float attenuation = 1.0f
        )
            : source_radius(source_radius),
            dir_x(dir_x), dir_y(dir_y), dir_z(dir_z),
            source_angle(source_angle),
            r(r), g(g), b(b),
            power(power),
            attenuation(attenuation) {
        }

        void ResolveDistance() {
            if (cached_attenuation != attenuation
                || cached_power != power
                || cached_source_angle != source_angle) {
                max_distance = std::sqrt(power * attenuation) / std::tan(source_angle);
                cached_attenuation = attenuation;
                cached_power = power;
                cached_source_angle = source_angle;
            }
        }

        float GetMaxDistance() const { return max_distance; }

    private:
        float max_distance = 0.0f;
        float cached_attenuation = -1.0f;
        float cached_power = -1.0f;
        float cached_source_angle = -1.0f;
    } light_data;
    bool needsUpdate = true;
};

struct SphereLightComponent {
    struct SphereLightData {
        float source_radius = 0;
        float r = 1, g = 1, b = 1;
        float power = 1;
        float attenuation = 1.0f;

        SphereLightData(
            float source_radius = 0,
            float r = 1, float g = 1, float b = 1,
            float power = 1,
            float attenuation = 1.0f
        )
            : source_radius(source_radius),
            r(r), g(g), b(b),
            power(power),
            attenuation(attenuation) {
        }

        void ResolveDistance() {
            if (cached_attenuation != attenuation || cached_power != power) {
                max_distance = std::sqrt(power * attenuation);
                cached_attenuation = attenuation;
                cached_power = power;
            }
        }

        float GetMaxDistance() const { return max_distance; }

    private:
        float max_distance = 0.0f;
        float cached_attenuation = -1.0f;
        float cached_power = -1.0f;
    } light_data;
    bool needsUpdate = true;
};

struct DirectLightComponent {
    struct DirectLightData {
        float dir_x = 0, dir_y = -1, dir_z = 0;
        float r = 1, g = 1, b = 1;
        float power = 1;

        float center_x = 0, center_y = 0, center_z = 0;
        float half_extent = 20.0f;
        float half_depth = 20.0f;

        static constexpr int MAX_CASCADES = 4;
        int   cascade_count = 3;
        float cascade_ratio = 3.0f;

        float CascadeExtent(int c) const {
            float e = half_extent;
            for (int k = 0; k < c; ++k) e *= cascade_ratio;
            return e;
        }

        float CascadeDepth(int c) const {
            float e = half_depth;
            for (int k = 0; k < c; ++k) e *= cascade_ratio;
            return e;
        }

        float CascadeFar(int c) const { return 2.0f * CascadeDepth(c); }

        DirectLightData(
            float dir_x = 0, float dir_y = -1, float dir_z = 0,
            float r = 1, float g = 1, float b = 1,
            float power = 1,
            float center_x = 0, float center_y = 0, float center_z = 0,
            float half_extent = 20.0f,
            float half_depth = 20.0f,
            int cascade_count = 3,
            float cascade_ratio = 3.0f)
            : dir_x(dir_x), dir_y(dir_y), dir_z(dir_z),
            r(r), g(g), b(b),
            power(power),
            center_x(center_x), center_y(center_y), center_z(center_z),
            half_extent(half_extent), half_depth(half_depth),
            cascade_count(cascade_count), cascade_ratio(cascade_ratio) {
        }
    } light_data;
    bool needsUpdate = true;
};
struct ShadowCasterComponent{};

struct ShadowComponent {};

struct UIComponent {};

struct UITextComponent {
	std::vector<uint32_t> glyphs;
	FontId                font;
	// Размер прямоугольника узла в высотах строки: ui.frag рисует текст размером шрифта от его
	// левого верхнего угла, а не растягивает по прямоугольнику.
	float                 width_lines  = 0.0f;
	float                 height_lines = 0.0f;
	float                 indent_lines = 0.0f;
};

struct UIClipComponent {
	uint32_t rect_index = 0;
};

struct UIClipRectComponent {
	uint32_t index  = 0;
	float    left   = 0.0f;
	float    top    = 0.0f;
	float    right  = 0.0f;
	float    bottom = 0.0f;
};

struct TestComponent {};

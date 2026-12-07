#include "PCH.h"
#include "TransformHierarchySystem.h"
#include "BaseComponents.h"
#include "ObjectManager.h"
#include <algorithm>
#include <unordered_map>

#if !defined(TDM_SIMD_X86)
    #if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
        #define TDM_SIMD_X86 1
    #else
        #define TDM_SIMD_X86 0
    #endif
#endif

#if TDM_SIMD_X86
    #include <immintrin.h>
#endif

static void LoadPositionMatrix(const Positions& P, size_t i, float* m)
{
    m[0]  = P.scale_x[i]; m[1]  = P.rot_xy[i];  m[2]  = P.rot_xz[i];  m[3]  = P.last_row_x[i];
    m[4]  = P.rot_yx[i];  m[5]  = P.scale_y[i]; m[6]  = P.rot_yz[i];  m[7]  = P.last_row_y[i];
    m[8]  = P.rot_zx[i];  m[9]  = P.rot_zy[i];  m[10] = P.scale_z[i]; m[11] = P.last_row_z[i];
    m[12] = P.x[i];       m[13] = P.y[i];       m[14] = P.z[i];       m[15] = P.last_row_w[i];
}

static void StorePositionMatrix(Positions& P, size_t i, const float* m)
{
    P.scale_x[i] = m[0];  P.rot_xy[i]  = m[1];  P.rot_xz[i]  = m[2];  P.last_row_x[i] = m[3];
    P.rot_yx[i]  = m[4];  P.scale_y[i] = m[5];  P.rot_yz[i]  = m[6];  P.last_row_y[i] = m[7];
    P.rot_zx[i]  = m[8];  P.rot_zy[i]  = m[9];  P.scale_z[i] = m[10]; P.last_row_z[i] = m[11];
    P.x[i]       = m[12]; P.y[i]       = m[13]; P.z[i]       = m[14]; P.last_row_w[i] = m[15];
}

static void LoadLocalMatrix(const LocalMatrices& L, size_t i, float* m)
{
    m[0]  = L.m0[i];  m[1]  = L.m1[i];  m[2]  = L.m2[i];  m[3]  = L.m3[i];
    m[4]  = L.m4[i];  m[5]  = L.m5[i];  m[6]  = L.m6[i];  m[7]  = L.m7[i];
    m[8]  = L.m8[i];  m[9]  = L.m9[i];  m[10] = L.m10[i]; m[11] = L.m11[i];
    m[12] = L.m12[i]; m[13] = L.m13[i]; m[14] = L.m14[i]; m[15] = L.m15[i];
}

// lhs = lhs * rhs, column-major. Все четыре столбца lhs снимаются ДО первой записи: каждый
// столбец результата — комбинация всех столбцов lhs, и запись нулевого затёрла бы данные,
// нужные остальным.
#if TDM_SIMD_X86
static inline void MulMat4InPlace(float* lhs, const float* rhs)
{
    const __m128 c0 = _mm_loadu_ps(lhs + 0);
    const __m128 c1 = _mm_loadu_ps(lhs + 4);
    const __m128 c2 = _mm_loadu_ps(lhs + 8);
    const __m128 c3 = _mm_loadu_ps(lhs + 12);

    for (int j = 0; j < 4; ++j) {
        const float* b = rhs + j * 4;
        __m128 col =          _mm_mul_ps(c0, _mm_set1_ps(b[0]));
        col = _mm_add_ps(col, _mm_mul_ps(c1, _mm_set1_ps(b[1])));
        col = _mm_add_ps(col, _mm_mul_ps(c2, _mm_set1_ps(b[2])));
        col = _mm_add_ps(col, _mm_mul_ps(c3, _mm_set1_ps(b[3])));
        _mm_storeu_ps(lhs + j * 4, col);
    }
}
#else
static inline void MulMat4InPlace(float* lhs, const float* rhs)
{
    float a[16];
    for (int k = 0; k < 16; ++k) a[k] = lhs[k];

    for (int j = 0; j < 4; ++j) {
        const float b0 = rhs[j * 4 + 0], b1 = rhs[j * 4 + 1];
        const float b2 = rhs[j * 4 + 2], b3 = rhs[j * 4 + 3];
        for (int i = 0; i < 4; ++i)
            lhs[j * 4 + i] = a[i] * b0 + a[4 + i] * b1 + a[8 + i] * b2 + a[12 + i] * b3;
    }
}
#endif

// Цикл в ParentComponent зациклил бы подъём, поэтому глубина ограничена числом звеньев.
static uint32_t DepthOf(const std::unordered_map<Entity, Entity>& parent_of, Entity entity)
{
    uint32_t depth = 0;
    for (auto entry = parent_of.find(entity); entry != parent_of.end() && depth <= parent_of.size(); entry = parent_of.find(entry->second))
        ++depth;
    return depth;
}

void TransformHierarchySystem::Tick(ObjectManager* om, SceneData* scene)
{
    const uint64_t rev = om->EntityRevision();
    if (rev != links_revision) {
        links_revision = rev;
        links.clear();
        std::unordered_map<Entity, Entity> parent_of;
        std::vector<Entity> link_children;
        om->ForEach<Positions, ParentComponent, LocalMatrices>(scene,
            [&](Entity child, SoAElement<Positions> pos_el, ParentComponent& parent_component, SoAElement<LocalMatrices> local_el)
        {
            // Ссылка на себя — метка «без родителя» из загрузки сцены; звеном она дала бы P = P x L каждый тик.
            if (parent_component.parent == child) return;
            auto arch_it = scene->entity_to_archetype.find(parent_component.parent);
            if (arch_it == scene->entity_to_archetype.end() || !arch_it->second) return;
            auto* parent_positions = arch_it->second->get_array<Positions>();
            if (!parent_positions) return;
            auto idx_it = scene->entity_to_index.find(parent_component.parent);
            if (idx_it == scene->entity_to_index.end()) return;

            links.push_back(LocalXformLink{
                pos_el.soa, local_el.soa, &parent_positions->data,
                pos_el.index, local_el.index, idx_it->second, 0 });
            link_children.push_back(child);
            parent_of.emplace(child, parent_component.parent);
        });

        for (size_t i = 0; i < links.size(); ++i)
            links[i].depth = DepthOf(parent_of, link_children[i]);
        std::ranges::stable_sort(links, {}, &LocalXformLink::depth);
    }

    for (const LocalXformLink& link : links) {
        float world[16], local[16];
        LoadPositionMatrix(*link.parent_pos, link.parent_i, world);
        LoadLocalMatrix(*link.local, link.local_i, local);
        MulMat4InPlace(world, local);
        StorePositionMatrix(*link.child_pos, link.child_i, world);
    }
}

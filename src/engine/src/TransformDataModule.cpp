#include "PCH.h"
#include "TransformDataModule.h"
#include "BaseComponents.h"
#include "BufferManager.h"
#include "ObjectManager.h"

// Платформенный гейт SIMD. Сборка может выключить его сама (-DTDM_SIMD_X86=0); под платформу
// без x86-интринсиков модуль собирается со скалярными заготовками ниже.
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

uint32_t TransformDataModule::CalculateTransformSize(ObjectManager* om, SceneData* scene)
{
    const uint64_t rev = om->EntityRevision();
    if (rev == size_revision_) {
        return total_size;
    }
    size_revision_ = rev;
    total_size = 0;

    om->ForEachArchetype<Positions, Renderable>(scene,
        [&](ComponentArray<Positions, void>* posArr, ComponentArray<Renderable, void>*)
    {
        total_size += safe_u32(posArr->size()) * sizeof(PositionProxy16);
    });

    return total_size;
}

static void GatherPositionStreams(const Positions& P, const float* src[16])
{
    src[0]  = P.scale_x.data(); src[1]  = P.rot_xy.data();  src[2]  = P.rot_xz.data();  src[3]  = P.last_row_x.data();
    src[4]  = P.rot_yx.data();  src[5]  = P.scale_y.data(); src[6]  = P.rot_yz.data();  src[7]  = P.last_row_y.data();
    src[8]  = P.rot_zx.data();  src[9]  = P.rot_zy.data();  src[10] = P.scale_z.data(); src[11] = P.last_row_z.data();
    src[12] = P.x.data();       src[13] = P.y.data();       src[14] = P.z.data();       src[15] = P.last_row_w.data();
}

static void TransposeScalar(const float* const src[16], float* dst, size_t first, size_t last)
{
    for (size_t e = first; e < last; ++e) {
        float* m = dst + e * 16;
        for (size_t s = 0; s < 16; ++s)
            m[s] = src[s][e];
    }
}

#if TDM_SIMD_X86
static inline void Transpose8x8(__m256 r[8])
{
    __m256 t0 = _mm256_unpacklo_ps(r[0], r[1]);
    __m256 t1 = _mm256_unpackhi_ps(r[0], r[1]);
    __m256 t2 = _mm256_unpacklo_ps(r[2], r[3]);
    __m256 t3 = _mm256_unpackhi_ps(r[2], r[3]);
    __m256 t4 = _mm256_unpacklo_ps(r[4], r[5]);
    __m256 t5 = _mm256_unpackhi_ps(r[4], r[5]);
    __m256 t6 = _mm256_unpacklo_ps(r[6], r[7]);
    __m256 t7 = _mm256_unpackhi_ps(r[6], r[7]);

    __m256 u0 = _mm256_shuffle_ps(t0, t2, _MM_SHUFFLE(1, 0, 1, 0));
    __m256 u1 = _mm256_shuffle_ps(t0, t2, _MM_SHUFFLE(3, 2, 3, 2));
    __m256 u2 = _mm256_shuffle_ps(t1, t3, _MM_SHUFFLE(1, 0, 1, 0));
    __m256 u3 = _mm256_shuffle_ps(t1, t3, _MM_SHUFFLE(3, 2, 3, 2));
    __m256 u4 = _mm256_shuffle_ps(t4, t6, _MM_SHUFFLE(1, 0, 1, 0));
    __m256 u5 = _mm256_shuffle_ps(t4, t6, _MM_SHUFFLE(3, 2, 3, 2));
    __m256 u6 = _mm256_shuffle_ps(t5, t7, _MM_SHUFFLE(1, 0, 1, 0));
    __m256 u7 = _mm256_shuffle_ps(t5, t7, _MM_SHUFFLE(3, 2, 3, 2));

    r[0] = _mm256_permute2f128_ps(u0, u4, 0x20);
    r[1] = _mm256_permute2f128_ps(u1, u5, 0x20);
    r[2] = _mm256_permute2f128_ps(u2, u6, 0x20);
    r[3] = _mm256_permute2f128_ps(u3, u7, 0x20);
    r[4] = _mm256_permute2f128_ps(u0, u4, 0x31);
    r[5] = _mm256_permute2f128_ps(u1, u5, 0x31);
    r[6] = _mm256_permute2f128_ps(u2, u6, 0x31);
    r[7] = _mm256_permute2f128_ps(u3, u7, 0x31);
}

// Укладывает блоками по 8 сущностей и возвращает, сколько уложено; остаток добирает вызывающий.
// Ручной AVX здесь не украшение, не векторизуется.
static size_t TransposeBlocks(const float* const src[16], float* dst, size_t n)
{
    size_t e = 0;
    for (; e + 8 <= n; e += 8) {
        __m256 lo[8], hi[8];
        for (int s = 0; s < 8; ++s) {
            lo[s] = _mm256_loadu_ps(src[s] + e);
            hi[s] = _mm256_loadu_ps(src[s + 8] + e);
        }
        Transpose8x8(lo);
        Transpose8x8(hi);

        float* out = dst + e * 16;
        for (int m = 0; m < 8; ++m) {
            _mm256_storeu_ps(out + m * 16,     lo[m]);
            _mm256_storeu_ps(out + m * 16 + 8, hi[m]);
        }
    }
    return e;
}
#else
static size_t TransposeBlocks(const float* const[16], float*, size_t)
{
    static bool logged = false;
    if (!logged) {
        Log::Warn("TransformDataModule: no SIMD transpose on this platform - scalar path");
        logged = true;
    }
    return 0;
}
#endif

static void TransposeSoAToMatrices(const float* const src[16], float* dst, size_t n)
{
    TransposeScalar(src, dst, TransposeBlocks(src, dst, n), n);
}

void TransformDataModule::StoreTransforms(BufferManager* bm, UploadTask* task, ObjectManager* om, SceneData* scene)
{
    om->ForEachArchetype<Positions, Renderable>(scene,
        [&](ComponentArray<Positions, void>* posArr, ComponentArray<Renderable, void>*)
    {
        const Positions& P = posArr->data;
        const size_t n = P.size();
        if (n == 0) return;

        float* dst = static_cast<float*>(
            bm->AcquireTransferWritePtr(task, safe_u32(n * 16 * sizeof(float))));
        if (!dst) return;

        const float* src[16];
        GatherPositionStreams(P, src);
        TransposeSoAToMatrices(src, dst, n);
    });
}

uint32_t TransformDataModule::AskNumTransform(ObjectManager* om, SceneData* scene)
{
    uint32_t num_transform = 0;

    om->ForEachArchetype<Positions, Renderable>(scene,
        [&](ComponentArray<Positions, void>* posArr, ComponentArray<Renderable, void>*)
    {
        num_transform += safe_u32(posArr->size());
    });

    return num_transform;
}

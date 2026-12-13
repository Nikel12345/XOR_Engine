#pragma once
#include <SDL3/SDL.h>
#include <cstdint>

// 3, не 2: при асинхронной загрузке слотов нужно одновременно A = на рендере (lr),
// B = загрузка в полёте (UPLOADING), C = слот, который готовит sim. При 2x async
// вырождается в синхронный — «следующего» слота просто нет, он занят под lr.
static constexpr int BUFFERING_LEVEL = 3;

inline constexpr uint32_t MAX_MODEL_LODS = 4;

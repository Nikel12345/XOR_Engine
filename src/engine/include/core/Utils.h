#pragma once
#include <cassert>
#include <limits>
#include <cstddef>
#include <cstdint>
#include <SDL3/SDL.h>
#include <cmath>
#include <mutex>
#include <iostream>

inline Sint32 safe_sint32(float val) {
    assert(std::isfinite(val));
    assert(val >= static_cast<float>(std::numeric_limits<Sint32>::min()));
    assert(val <= static_cast<float>(std::numeric_limits<Sint32>::max()));
    return static_cast<Sint32>(val);
}

inline Uint32 safe_u32(size_t val) {
    assert(val <= std::numeric_limits<Uint32>::max());
    return static_cast<Uint32>(val);
}

inline Uint32 safe_f_u32(float val) {
    assert(std::isfinite(val));
    assert(val >= 0.0f);
    assert(val <= static_cast<float>(std::numeric_limits<Uint32>::max()));
    assert(std::floor(val) == val);
    return static_cast<Uint32>(val);
}

inline int32_t safe_size_i(size_t val) {
    assert(val <= static_cast<size_t>(std::numeric_limits<int32_t>::max()));
    return static_cast<int32_t>(val);
}

inline int safe_u32t_i(uint32_t val) {
    constexpr uint32_t Imax = static_cast<uint32_t>(std::numeric_limits<int>::max());
    assert(val <= Imax);
    return static_cast<int>(val);
}

inline uint32_t safe_i_u32(int val) {
    assert(val >= 0);
    return static_cast<uint32_t>(val);
}

inline uint8_t safe_i_u8(int val) {
    assert(val >= 0);
    assert(val <= static_cast<int>(std::numeric_limits<uint8_t>::max()));
    return static_cast<uint8_t>(val);
}

inline uint8_t safe_u32_u8(uint32_t val) {
    assert(val <= std::numeric_limits<uint8_t>::max());
    return static_cast<uint8_t>(val);
}

inline uint16_t safe_u32_u16(uint32_t val) {
    assert(val <= std::numeric_limits<uint16_t>::max());
    return static_cast<uint16_t>(val);
}

inline float safe_sint32_f(Sint32 val) {
    return static_cast<float>(val);
}

inline uint32_t safe_d_u32(double val) {
    assert(std::isfinite(val));
    assert(val >= 0.0);
    assert(val <= static_cast<double>(std::numeric_limits<uint32_t>::max()));
    assert(std::floor(val) == val);
    return static_cast<uint32_t>(val);
}

inline int safe_d_i(double val) {
    assert(std::isfinite(val));
    assert(val >= static_cast<double>(std::numeric_limits<int>::min()));
    assert(val <= static_cast<double>(std::numeric_limits<int>::max()));
    return static_cast<int>(val);
}

inline std::streamsize safe_size_ss(size_t val) {
    assert(val <= static_cast<size_t>(std::numeric_limits<std::streamsize>::max()));
    return static_cast<std::streamsize>(val);
}

inline size_t safe_ss_size(std::streamoff val) {
    assert(val >= 0);
    return static_cast<size_t>(val);
}

inline float safe_d_f(double val) {
    assert(!std::isfinite(val) || std::fabs(val) <= static_cast<double>(std::numeric_limits<float>::max()));
    return static_cast<float>(val);
}

#define VEC_HOT(name) ((void)0)

#pragma once
#include <vector>
#include <cstddef>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <SDL3/SDL.h>
#include "GeometryPool.h"
#include "Utils.h"

struct PosUVNormal {
    float x, y, z;       // позиция
    float u, v;          // UV
    float nx, ny, nz;    // normal
    float tx, ty, tz;    // tangent

    glm::vec3 GetPosition() const                    { return { x, y, z }; }
    void      SetPosition(const glm::vec3& position) { x = position.x; y = position.y; z = position.z; }

    // Normal и Tangent объединены в ОДИН стрим намеренно: они потребляются строго вместе
    static std::vector<GeometryPool::StreamDesc> Layout()
    {
        return {
            { { { "POSITION", safe_u32(offsetof(PosUVNormal, x)),  SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3 } } },
            { { { "UV",       safe_u32(offsetof(PosUVNormal, u)),  SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2 } } },
            { { { "NORMAL",   safe_u32(offsetof(PosUVNormal, nx)), SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3 },
                { "TANGENT",  safe_u32(offsetof(PosUVNormal, tx)), SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3 } } },
        };
    }
};
struct PosOnly { float x, y, z; };

inline constexpr const char* POS_UV_NORM_POOL = "PosUVNorm";

#pragma once
#include <vector>
#include <string>
#include <optional>
#include <functional>
#include <cassert>
#include <cstddef>
#include <cstring>
#include <SDL3/SDL_stdinc.h>
#include <glm/glm.hpp>
#include "ResourceTags.h"
#include "ResourceId.h"

// Диапазон в буферах пула, В ЭЛЕМЕНТАХ.
struct GeometryRange {
    uint32_t first = 0;
    uint32_t count = 0;
};

using ModelGeneratorFn = std::function<void(std::vector<std::byte>&, std::vector<Uint32>&)>;

template<class V>
inline void WriteVertices(std::vector<std::byte>& out, const std::vector<V>& src)
{
    const size_t base = out.size();
    out.resize(base + src.size() * sizeof(V));
    if (!src.empty()) std::memcpy(out.data() + base, src.data(), src.size() * sizeof(V));
}

struct SubMeshData {
    Uint32 vertexOffset = 0;
    Uint32 indexOffset = 0;
    Uint32 vertexCount = 0;
    Uint32 indexCount = 0;
	uint32_t material_index = 0;
    glm::vec4 sphere;
    glm::vec3 aabb_center = glm::vec3(0.0f);
    glm::vec3 aabb_half   = glm::vec3(0.0f);
};

// L/R = X min/max, B/T = Y min/max (Bottom/Top), B/F = Z min/max (Back/Front).
enum class AnchorShift { Keep, Center, LBB, RBB, LTB, RTB, LBF, RBF, LTF, RTF };

inline constexpr uint32_t MAX_MODEL_LODS = 4;

struct LodFiles {
    std::string vertex_path;
    std::string index_path;
};

// Уровень детализации начиная с 1; уровень 0 — сама модель.
struct ModelLod {
    ModelId                 model;             // от неё берётся уровень 0, её собственная цепочка не читается
    float                   switch_px = 0.0f;  // экранный радиус, ниже которого предыдущий уровень уступает этому
    std::optional<LodFiles> files;             // есть: model — служебная модель из этих файлов, нет: ссылка
};

struct ModelData {
    std::vector<SubMeshData> submeshes;
    std::vector<ModelLod>    lods;
    AnchorShift anchor = AnchorShift::Keep;

    std::string pool_name;

    // При placed == false отсчитывается от начала стейджинга, дальше — от начала буфера.
    GeometryRange vertex_range;
    GeometryRange index_range;
    bool          placed = false;

    // Пусты у процедурных моделей: из файла они не пересоздаются.
    std::string model_path;
    std::string index_path;
    ResourceTag tags = ResourceTag::None;
};
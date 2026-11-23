#pragma once
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <vector>
#include <SDL3/SDL_gpu.h>
#include <glm/glm.hpp>
#include "Aliases.h"
#include "ResourceId.h"
#include "Utils.h"

class BufferManager;

template<class V>
concept VertexWithPosition = requires(const V& from, V& to, const glm::vec3& position) {
    { from.GetPosition() } -> std::convertible_to<glm::vec3>;
    to.SetPosition(position);
};

template<class V>
concept VertexWithoutPosition = requires { requires V::NO_POSITION; };

class GeometryPool
{
public:
    struct FieldDesc {
        VertexFieldName            name;
        uint32_t                   offset = 0;
        SDL_GPUVertexElementFormat format = SDL_GPU_VERTEXELEMENTFORMAT_INVALID;
    };

    struct StreamDesc {
        // Два разных отсчёта: offset у поля — внутри вершины СТРИМА, src_offset — внутри
        // вершины РАСКЛАДКИ.
        std::vector<FieldDesc> fields;
        uint32_t stride = 0;
        uint32_t src_offset = 0;
    };

    struct Layout {
        std::type_index         vertex_type;
        uint32_t                vertex_size = 0;
        std::vector<StreamDesc> streams;
        glm::vec3 (*read_position)(const std::byte* vertex) = nullptr;
        void      (*write_position)(std::byte* vertex, const glm::vec3& position) = nullptr;
    };

    struct Stream {
        BufferId buffer;
        uint32_t stride = 0;
        uint32_t src_offset = 0;
    };

    struct Field : FieldDesc {
        uint32_t stream = 0;
    };

    struct VertexInput {
        std::vector<SDL_GPUVertexAttribute>         attributes;
        std::vector<SDL_GPUVertexBufferDescription> vbs;
        std::vector<BufferId>                       buffers;
    };

    template<class V>
    static Layout LayoutOf()
    {
        static_assert(std::is_trivially_copyable_v<V>, "vertex type must be trivially copyable");
        static_assert(VertexWithPosition<V> != VertexWithoutPosition<V>,
            "vertex type must have 'GetPosition() const' and 'SetPosition(glm::vec3)', "
            "or 'static constexpr bool NO_POSITION = true' - exactly one of the two");

        Layout layout{ typeid(V), safe_u32(sizeof(V)), V::Layout() };
        if constexpr (VertexWithPosition<V>) {
            // memcpy, а не разыменование: выравнивание вершины в байтах стейджинга не гарантировано.
            layout.read_position = [](const std::byte* vertex) -> glm::vec3 {
                V v;
                std::memcpy(&v, vertex, sizeof(V));
                return v.GetPosition();
            };
            layout.write_position = [](std::byte* vertex, const glm::vec3& position) {
                V v;
                std::memcpy(&v, vertex, sizeof(V));
                v.SetPosition(position);
                std::memcpy(vertex, &v, sizeof(V));
            };
        }
        return layout;
    }

    static bool Accepts(const std::string& pool_name, const Layout& layout);

    // Раскладка обязана пройти Accepts.
    GeometryPool(BufferManager& bm, const std::string& name, const Layout& layout);

    const std::string&         Name()        const { return debug_name; }
    std::type_index            VertexType()  const { return vertex_type; }
    uint32_t                   VertexSize()  const { return vertex_size; }
    BufferId                   IndexBuffer() const { return index_buffer; }
    const std::vector<Stream>& Streams()     const { return streams; }
    const std::vector<Field>&  Fields()      const { return fields; }

    VertexFieldId          FieldIdOf(std::string_view name) const;
    const VertexFieldName& FieldNameOf(VertexFieldId id) const;

    // Место поля в списке — location входа шейдера. Один стрим занимает один слот, сколько бы
    // полей из него ни взяли.
    VertexInput InputFor(const std::vector<VertexFieldId>& field_ids) const;

    bool      HasPosition() const { return read_position != nullptr; }
    glm::vec3 ReadPosition(const std::byte* vertex) const { return read_position(vertex); }
    void      WritePosition(std::byte* vertex, const glm::vec3& position) const { write_position(vertex, position); }

private:
    std::string         debug_name;
    std::type_index     vertex_type;
    uint32_t            vertex_size = 0;
    std::vector<Stream> streams;
    std::vector<Field>  fields;
    BufferId            index_buffer;

    glm::vec3 (*read_position)(const std::byte* vertex) = nullptr;
    void      (*write_position)(std::byte* vertex, const glm::vec3& position) = nullptr;
};

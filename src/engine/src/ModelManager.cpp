#include "PCH.h"
#include <fstream>
#include <iostream>
#include <cstring>
#include <optional>
#include "ModelManager.h"
#include <algorithm>
#include "BufferManager.h"

ModelManager::ModelManager() {};

class RangeAllocator
{
public:
    GeometryRange Allocate(uint32_t count)
    {
        if (count == 0) return {};

        for (size_t i = 0; i < free_.size(); ++i) {
            if (free_[i].count < count) continue;
            GeometryRange out{ free_[i].first, count };
            if (free_[i].count == count) free_.erase(free_.begin() + i);
            else { free_[i].first += count; free_[i].count -= count; }
            return out;
        }

        GeometryRange out{ top_, count };
        top_ += count;
        return out;
    }

    void Free(GeometryRange r)
    {
        if (r.count == 0) return;

        auto it = std::lower_bound(free_.begin(), free_.end(), r.first,
            [](const GeometryRange& a, uint32_t f) { return a.first < f; });
        it = free_.insert(it, r);

        // Сначала правый сосед, потом левый: после слияния с правым блок вырастает, и левый должен
        // видеть уже итоговую границу — иначе цепочка из трёх смежных дыр слипнется не полностью.
        if (it + 1 != free_.end() && it->first + it->count == (it + 1)->first) {
            it->count += (it + 1)->count;
            free_.erase(it + 1);
        }
        if (it != free_.begin() && (it - 1)->first + (it - 1)->count == it->first) {
            (it - 1)->count += it->count;
            free_.erase(it);
        }

        // Дыра, дошедшая до вершины, дырой не хранится: вершина опускается, и освободившийся хвост
        // буфера снова считается свободным местом.
        if (!free_.empty() && free_.back().first + free_.back().count == top_) {
            top_ = free_.back().first;
            free_.pop_back();
        }
    }

private:
    std::vector<GeometryRange> free_;
    uint32_t top_ = 0;
};


struct StagedMesh {
    ModelData*    model = nullptr;   // nullptr: модель удалена или перезалита до размещения
    GeometryRange verts;
    GeometryRange index;
};

struct PoolResidency {
    // БАЙТЫ раскладки пула: вершина i начинается с i * VertexSize().
    std::vector<std::byte> staging_vertices;
    std::vector<Uint32>    staging_indices;
    bool dirty = false;

    RangeAllocator verts;
    RangeAllocator index;

    GeometryRange batch_verts;
    GeometryRange batch_index;
    bool batch_allocated = false;
    std::vector<StagedMesh> batch;

    std::vector<std::pair<GeometryRange, GeometryRange>> pending_free;
};

struct SubMeshFileEntry {
    uint32_t vertexOffset;
    uint32_t indexOffset;
    uint32_t vertexCount;
    uint32_t indexCount;
    uint32_t material_index;
};

struct MeshSource {
    std::vector<SubMeshFileEntry> submeshes;
    std::vector<std::byte>        vertices;
    std::vector<Uint32>           indices;
};

static std::optional<MeshSource> ReadMeshFile(const std::string& path_vert, const std::string& path_ind, const GeometryPool& pool)
{
    std::ifstream vertex_file(path_vert, std::ios::binary | std::ios::ate);
    std::ifstream index_file(path_ind, std::ios::binary | std::ios::ate);
    if (!vertex_file || !index_file) {
        Log::Warn("Model file '{}' cannot be opened - model NOT loaded.", vertex_file ? path_ind : path_vert);
        return std::nullopt;
    }
    const size_t vertex_file_bytes = safe_ss_size(vertex_file.tellg());
    const size_t index_bytes = safe_ss_size(index_file.tellg());
    vertex_file.seekg(0);
    index_file.seekg(0);

    uint32_t submesh_count = 0;
    vertex_file.read(reinterpret_cast<char*>(&submesh_count), sizeof(submesh_count));
    const size_t table_bytes = size_t(submesh_count) * sizeof(SubMeshFileEntry);
    const size_t header_bytes = sizeof(submesh_count) + table_bytes;
    if (submesh_count == 0 || header_bytes > vertex_file_bytes) {
        Log::Warn("Model file '{}': a table of {} submeshes does not fit {} bytes of the file - model NOT loaded.",
            path_vert, submesh_count, vertex_file_bytes);
        return std::nullopt;
    }

    MeshSource mesh;
    mesh.submeshes.resize(submesh_count);
    vertex_file.read(reinterpret_cast<char*>(mesh.submeshes.data()), safe_size_ss(table_bytes));

    uint64_t vertex_count = 0, index_count = 0;
    for (const SubMeshFileEntry& e : mesh.submeshes) {
        vertex_count = std::max(vertex_count, uint64_t{ e.vertexOffset } + e.vertexCount);
        index_count = std::max(index_count, uint64_t{ e.indexOffset } + e.indexCount);
    }
    const size_t vertex_bytes = vertex_file_bytes - header_bytes;
    if (vertex_bytes == 0 || vertex_bytes != vertex_count * pool.VertexSize()) {
        Log::Warn("Model file '{}': header describes {} vertices, {} bytes each in pool '{}', but the file holds {} bytes of vertices - model NOT loaded.",
            path_vert, vertex_count, pool.VertexSize(), pool.Name(), vertex_bytes);
        return std::nullopt;
    }
    if (index_bytes == 0 || index_bytes != index_count * sizeof(Uint32)) {
        Log::Warn("Model file '{}': header of '{}' describes {} indices, but the file holds {} bytes - model NOT loaded.",
            path_ind, path_vert, index_count, index_bytes);
        return std::nullopt;
    }

    mesh.vertices.resize(vertex_bytes);
    mesh.indices.resize(index_count);
    vertex_file.read(reinterpret_cast<char*>(mesh.vertices.data()), safe_size_ss(vertex_bytes));
    index_file.read(reinterpret_cast<char*>(mesh.indices.data()), safe_size_ss(index_bytes));
    if (!vertex_file || !index_file) {
        Log::Warn("Model file '{}' is not read to the end - model NOT loaded.", vertex_file ? path_ind : path_vert);
        return std::nullopt;
    }
    for (const SubMeshFileEntry& e : mesh.submeshes) {
        const auto first = mesh.indices.begin() + e.indexOffset;
        const auto last = first + e.indexCount;
        const auto outside = std::find_if(first, last, [&e](Uint32 index) { return index >= e.vertexCount; });
        if (outside == last) continue;
        Log::Warn("Model file '{}': index {} points outside a submesh of {} vertices - model NOT loaded.",
            path_ind, *outside, e.vertexCount);
        return std::nullopt;
    }
    return mesh;
}

// Вершина без позиции законна: сабмеши получают вырожденную сферу w = -1, и отсев
// трактует такую модель как видимую всегда.
static void BuildSubmeshes(ModelData& model, const MeshSource& mesh, const GeometryPool& pool, uint32_t vbase, uint32_t ibase)
{
    const uint32_t vsize = pool.VertexSize();

    model.submeshes.clear();
    model.submeshes.reserve(mesh.submeshes.size());
    for (const SubMeshFileEntry& e : mesh.submeshes) {
        SubMeshData sub{};
        sub.vertexOffset = vbase + e.vertexOffset;
        sub.indexOffset = ibase + e.indexOffset;
        sub.vertexCount = e.vertexCount;
        sub.indexCount = e.indexCount;
        sub.material_index = e.material_index;
        sub.sphere = glm::vec4(0.0f, 0.0f, 0.0f, -1.0f);

        if (e.vertexCount > 0 && pool.HasPosition()) {
            const std::byte* first = mesh.vertices.data() + size_t(e.vertexOffset) * vsize;
            const glm::vec3 p0 = pool.ReadPosition(first);
            glm::vec3 center(0.0f);
            glm::vec3 mn = p0, mx = p0;
            for (uint32_t k = 0; k < e.vertexCount; ++k) {
                const glm::vec3 p = pool.ReadPosition(first + size_t(k) * vsize);
                center += p;
                mn = glm::min(mn, p);
                mx = glm::max(mx, p);
            }
            center /= static_cast<float>(e.vertexCount);

            float radius = 0.0f;
            for (uint32_t k = 0; k < e.vertexCount; ++k) {
                float d = glm::distance(center, pool.ReadPosition(first + size_t(k) * vsize));
                if (d > radius) radius = d;
            }
            sub.sphere = glm::vec4(center, radius);
            sub.aabb_center = (mn + mx) * 0.5f;
            sub.aabb_half = (mx - mn) * 0.5f;
        }
        model.submeshes.push_back(sub);
    }
}

// Вызывается ДО BuildSubmeshes: тогда сфера и AABB сабмешей считаются уже от нового origin.
// Возвращает применённый сдвиг.
static AnchorShift ApplyAnchorShift(MeshSource& mesh, const GeometryPool& pool, AnchorShift anchor, const std::string& model)
{
    if (anchor == AnchorShift::Keep) return AnchorShift::Keep;
    if (!pool.HasPosition()) {
        Log::Warn("Model '{}': vertices of pool '{}' have no position - anchor shift ignored.", model, pool.Name());
        return AnchorShift::Keep;
    }

    const uint32_t vsize = pool.VertexSize();
    const size_t vcount = mesh.vertices.size() / vsize;
    std::byte* first = mesh.vertices.data();

    glm::vec3 mn = pool.ReadPosition(first), mx = mn;
    for (size_t k = 1; k < vcount; ++k) {
        const glm::vec3 p = pool.ReadPosition(first + k * vsize);
        mn = glm::min(mn, p);
        mx = glm::max(mx, p);
    }

    glm::vec3 q;
    switch (anchor) {
    case AnchorShift::Center: q = (mn + mx) * 0.5f;  break;
    case AnchorShift::LBB: q = { mn.x, mn.y, mn.z };  break;
    case AnchorShift::RBB: q = { mx.x, mn.y, mn.z };  break;
    case AnchorShift::LTB: q = { mn.x, mx.y, mn.z };  break;
    case AnchorShift::RTB: q = { mx.x, mx.y, mn.z };  break;
    case AnchorShift::LBF: q = { mn.x, mn.y, mx.z };  break;
    case AnchorShift::RBF: q = { mx.x, mn.y, mx.z };  break;
    case AnchorShift::LTF: q = { mn.x, mx.y, mx.z };  break;
    case AnchorShift::RTF: q = { mx.x, mx.y, mx.z };  break;
    default: q = glm::vec3(0.0f);                     break;
    }

    for (size_t k = 0; k < vcount; ++k) {
        std::byte* vertex = first + k * vsize;
        pool.WritePosition(vertex, pool.ReadPosition(vertex) - q);
    }
    return anchor;
}


GeometryPool* ModelManager::CreateGeometryPool(BufferManager* bm, const std::string& name, const GeometryPool::Layout& layout)
{
    if (auto it = pools.find(name); it != pools.end()) {
        Log::Warn("Geometry pool '{}' already exists, returning existing pool.", name);
        return it->second.get();
    }
    if (!bm || name.empty()) {
        Log::Warn("CreateGeometryPool: null BufferManager or empty name.");
        return nullptr;
    }

    if (!GeometryPool::Accepts(name, layout)) return nullptr;

    auto owned = std::make_unique<GeometryPool>(*bm, name, layout);
    GeometryPool* pool = owned.get();
    pools[name] = std::move(owned);
    _Residency(pool);
    if (!default_pool) default_pool = pool;

    // Порядок регистрации = порядок исполнения, поэтому индексная инструкция идёт последней и
    // закрывает цикл дозагрузки.
    ModelManager* mm = this;
    for (const GeometryPool::Stream& s : pool->Streams()) {
        const uint32_t src_offset = s.src_offset;
        const uint32_t stride = s.stride;
        bm->CreateUpdateInstruction(*bm->GetBufferData(s.buffer),
            [mm, pool, src_offset, stride](SDL_GPUCopyPass*, BufferManager* b, UploadTask& task)
        {
            mm->UploadModelVertexStream(b, &task, pool, src_offset, stride);
        },
            [mm, pool, stride]() -> uint32_t { return mm->CalculateModelsVerticesSize(pool, stride); },
            [mm, pool, stride]() -> uint32_t { return mm->GetVertexBaseOffset(pool, stride); });
    }
    bm->CreateUpdateInstruction(*bm->GetBufferData(pool->IndexBuffer()),
        [mm, pool](SDL_GPUCopyPass*, BufferManager* b, UploadTask& task)
    {
        mm->UploadModelIndexBuffer(b, &task, pool);
    },
        [mm, pool]() -> uint32_t { return mm->CalculateModelsIndicesSize(pool); },
        [mm, pool]() -> uint32_t { return mm->GetIndexBaseOffset(pool); });

    Log::Info("Geometry pool '{}' created: {} streams, {}-byte layout vertex.",
        name, pool->Streams().size(), pool->VertexSize());
    return pool;
}

ModelData* ModelManager::GetModel(const std::string& name, bool no_log) const
{
    ModelData* model = models_data.Get(models_data.Find(name));
    if (!model && !no_log) Log::Warn("Model '{}' not found.", name);
    return model;
}

ModelData* ModelManager::GetModel(ModelId id, bool no_log) const
{
    ModelData* model = models_data.Get(id);
    if (!model && !no_log) Log::Warn("Model '{}' not found.", models_data.NameOf(id));
    return model;
}

GeometryPool* ModelManager::GetPool(const std::string& name, bool no_log)
{
    if (name.empty()) return default_pool;
    auto it = pools.find(name);
    if (it != pools.end()) return it->second.get();
    if (!no_log) Log::Warn("Geometry pool '{}' not found.", name);
    return nullptr;
}

PoolResidency& ModelManager::_Residency(const GeometryPool* pool)
{
    std::unique_ptr<PoolResidency>& slot = residency[pool];
    if (!slot) slot = std::make_unique<PoolResidency>();
    return *slot;
}

const PoolResidency* ModelManager::_FindResidency(const GeometryPool* pool) const
{
    auto it = residency.find(pool);
    return it != residency.end() ? it->second.get() : nullptr;
}


ModelData* ModelManager::CreateModel(const std::string& name, const std::string& path_vert, const std::string& path_ind, AnchorShift anchor, GeometryPool* pool, ResourceTag tags)
{
    const ModelId id = models_data.Intern(name);
    if (!id) {
        Log::Warn("Model of file '{}': empty name - model NOT created.", path_vert);
        return nullptr;
    }
    if (ModelData* existing = models_data.Get(id)) {
        Log::Warn("Model '{}' already exists, returning existing model data.", name);
        return existing;
    }

    auto model = std::make_unique<ModelData>();
    model->tags = tags;
    if (!_LoadModelFile(*model, name, pool, path_vert, path_ind, anchor)) return nullptr;
    ModelData* ptr = model.get();
    models_data.Put(id, std::move(model));
    return ptr;
}

// Перезагрузка идёт В ТОТ ЖЕ объект: сырой указатель на модель может быть у кода игры.
ModelData* ModelManager::LoadModelFromFile(const std::string& name, const std::string& path_vert, const std::string& path_ind, AnchorShift anchor, GeometryPool* pool)
{
    ModelData* ptr = models_data.Get(models_data.Find(name));   // старая геометрия остаётся в буфере
    if (!ptr) return CreateModel(name, path_vert, path_ind, anchor, pool);
    return _LoadModelFile(*ptr, name, pool, path_vert, path_ind, anchor) ? ptr : nullptr;
}

bool ModelManager::DeleteModel(ModelId id, NameSlot slot)
{
    ModelData* m = models_data.Get(id);
    if (!m) return false;

    _ReleaseModelRanges(m);
    return slot == NameSlot::Release ? models_data.Drop(id) : models_data.Clear(id);
}

bool ModelManager::RenameModel(ModelId id, const std::string& new_name)
{
    if (!models_data.Get(id) || new_name.empty()) return false;
    return models_data.Rename(id, new_name);
}

bool ModelManager::MoveModel(ModelId from, ModelId to)
{
    if (!models_data.Get(from) || !to || from == to) return false;
    DeleteModel(to, NameSlot::Keep);
    ++spheres_revision;
    return models_data.Move(from, to);
}

void ModelManager::SetModelLods(ModelId id, std::vector<ModelLod> lods)
{
    ModelData* m = models_data.Get(id);
    if (!m) return;
    if (lods.size() + 1 > MAX_MODEL_LODS) lods.resize(MAX_MODEL_LODS - 1);

    for (size_t i = 0; i < lods.size(); ++i) {
        ModelLod& lod = lods[i];
        if (!lod.files || lod.model) continue;
        const std::string level_name = LevelModelName(models_data.NameOf(id), i + 1);
        lod.model = models_data.Intern(level_name);
        if (ModelData* level = LoadModelFromFile(level_name, lod.files->vertex_path, lod.files->index_path, m->anchor, GetPool(m->pool_name)))
            level->tags |= ResourceTag::System;
    }

    const std::vector<ModelLod> old = std::exchange(m->lods, std::move(lods));
    for (const ModelLod& lod : old)
        if (lod.files && std::ranges::find(m->lods, lod.model, &ModelLod::model) == m->lods.end())
            DeleteModel(lod.model, NameSlot::Release);
    ++spheres_revision;
}

uint32_t ModelManager::LevelCount(ModelId id) const
{
    const ModelData* m = models_data.Get(id);
    return m ? 1u + static_cast<uint32_t>(m->lods.size()) : 1u;
}

ModelId ModelManager::LevelModel(ModelId id, uint32_t level) const
{
    if (level == 0) return id;
    const ModelData* m = models_data.Get(id);
    return (m && level - 1 < m->lods.size()) ? m->lods[level - 1].model : ModelId{};
}

size_t ModelManager::ClearSceneModels()
{
    size_t removed = 0;
    for (int32_t i = 0; i < models_data.Count(); ++i) {
        const ModelData* m = models_data.At(i).object.get();
        if (m && !HasTag(m->tags, ResourceTag::CodeOwned))
            removed += DeleteModel(ModelId{ i }, NameSlot::Release) ? 1 : 0;
    }
    return removed;
}

size_t ModelManager::LoadSceneModels(const std::vector<SceneModelEntry>& entries)
{
    size_t loaded = 0;
    for (const SceneModelEntry& e : entries) {
        if (e.name.empty() || e.vertex_path.empty() || e.index_path.empty()) {
            Log::Warn("LoadSceneModels: incomplete entry ('{}') - skipped", e.name);
            continue;
        }
        if (const ModelData* live = models_data.Get(models_data.Find(e.name));
            live && HasTag(live->tags, ResourceTag::CodeOwned)) {
            Log::Warn("LoadSceneModels: '{}' is code-owned - entry skipped", e.name);
            continue;
        }
        GeometryPool* pool = GetPool(e.pool);
        // Битый файл стирает прежнюю геометрию: замена под тем же именем — это снос и создание.
        DeleteModel(models_data.Find(e.name), NameSlot::Keep);
        if (!CreateModel(e.name, e.vertex_path, e.index_path, e.anchor, pool)) continue;
        if (!e.lods.empty()) SetModelLods(models_data.Find(e.name), e.lods);
        ++loaded;
    }
    return loaded;
}

bool ModelManager::_LoadModelFile(ModelData& model, const std::string& name, const GeometryPool* pool,
    const std::string& path_vert, const std::string& path_ind, AnchorShift anchor)
{
    if (!pool) {
        Log::Warn("Model '{}': no geometry pool - model NOT loaded.", name);
        return false;
    }
    std::optional<MeshSource> mesh = ReadMeshFile(path_vert, path_ind, *pool);
    if (!mesh) return false;

    model.model_path = path_vert;
    model.index_path = path_ind;
    StageMesh(model, name, *pool, *mesh, anchor);
    return true;
}

void ModelManager::StageMesh(ModelData& model, const std::string& name, const GeometryPool& pool, MeshSource& mesh, AnchorShift anchor)
{
    _ReleaseModelRanges(&model);

    PoolResidency& res = _Residency(&pool);
    const uint32_t vsize = pool.VertexSize();
    const GeometryRange verts{ safe_u32(res.staging_vertices.size() / vsize), safe_u32(mesh.vertices.size() / vsize) };
    const GeometryRange index{ safe_u32(res.staging_indices.size()), safe_u32(mesh.indices.size()) };

    model.pool_name = pool.Name();
    model.anchor = ApplyAnchorShift(mesh, pool, anchor, name);
    BuildSubmeshes(model, mesh, pool, verts.first, index.first);

    res.staging_vertices.insert(res.staging_vertices.end(), mesh.vertices.begin(), mesh.vertices.end());
    res.staging_indices.insert(res.staging_indices.end(), mesh.indices.begin(), mesh.indices.end());
    _PushBatchEntry(res, &model, verts, index);
    res.dirty = true;
    ++spheres_revision;
}

ModelData* ModelManager::CreateModel(const std::string& name, std::type_index vertex_type, ModelGeneratorFn generator,
    AnchorShift anchor, GeometryPool* pool, ResourceTag tags)
{
    const ModelId id = models_data.Intern(name);
    if (!id) {
        Log::Warn("Generated model: empty name - model NOT created.");
        return nullptr;
    }
    if (ModelData* existing = models_data.Get(id)) {
        Log::Warn("Model '{}' already exists, returning existing model data.", name);
        return existing;
    }

    if (!pool) {
        Log::Warn("Model '{}': no geometry pool - model NOT created.", name);
        return nullptr;
    }
    if (vertex_type != pool->VertexType()) {
        Log::Warn("Model '{}': generator makes '{}', pool '{}' stores '{}' - model NOT created.",
            name, vertex_type.name(), pool->Name(), pool->VertexType().name());
        return nullptr;
    }

    MeshSource mesh;
    if (generator) generator(mesh.vertices, mesh.indices);
    if (mesh.vertices.empty() || mesh.indices.empty() || mesh.vertices.size() % pool->VertexSize() != 0) {
        Log::Warn("Model '{}': generator made {} bytes of vertices ({} bytes each in pool '{}') and {} indices - model NOT created.",
            name, mesh.vertices.size(), pool->VertexSize(), pool->Name(), mesh.indices.size());
        return nullptr;
    }
    const uint32_t vertex_count = safe_u32(mesh.vertices.size() / pool->VertexSize());
    const auto outside = std::ranges::find_if(mesh.indices, [vertex_count](Uint32 index) { return index >= vertex_count; });
    if (outside != mesh.indices.end()) {
        Log::Warn("Model '{}': generator made index {} for {} vertices - model NOT created.", name, *outside, vertex_count);
        return nullptr;
    }
    mesh.submeshes.push_back({ 0, 0, vertex_count, safe_u32(mesh.indices.size()), 0 });

    auto model = std::make_unique<ModelData>();
    model->tags = tags;
    StageMesh(*model, name, *pool, mesh, anchor);
    ModelData* ptr = model.get();
    models_data.Put(id, std::move(model));
    return ptr;
}


uint32_t ModelManager::CalculateModelsVerticesSize(const GeometryPool* pool, uint32_t stream_stride)
{
    const PoolResidency* res = _FindResidency(pool);
    if (!res || !res->dirty) return 0;
    return safe_u32(res->staging_vertices.size() / pool->VertexSize() * stream_stride);
}

uint32_t ModelManager::CalculateModelsIndicesSize(const GeometryPool* pool)
{
    const PoolResidency* res = _FindResidency(pool);
    if (!res || !res->dirty) return 0;
    return safe_u32(res->staging_indices.size() * sizeof(Uint32));
}

uint32_t ModelManager::GetVertexBaseOffset(const GeometryPool* pool, uint32_t stream_stride)
{
    _EnsureBatchAllocation(pool);
    const PoolResidency* res = _FindResidency(pool);
    return (res && res->batch_allocated) ? res->batch_verts.first * stream_stride : 0;
}

uint32_t ModelManager::GetIndexBaseOffset(const GeometryPool* pool)
{
    _EnsureBatchAllocation(pool);
    const PoolResidency* res = _FindResidency(pool);
    // Аллокатор считает В ЭЛЕМЕНТАХ, а заливке нужны БАЙТЫ.
    return (res && res->batch_allocated) ? res->batch_index.first * safe_u32(sizeof(Uint32)) : 0;
}

void ModelManager::PackModels()
{
    for (auto& [pool, slot] : residency) {
        PoolResidency& res = *slot;
        _EnsureBatchAllocation(pool);
        if (!res.batch_allocated) continue;

        for (const StagedMesh& staged : res.batch) {
            const GeometryRange verts{ res.batch_verts.first + staged.verts.first, staged.verts.count };
            const GeometryRange index{ res.batch_index.first + staged.index.first, staged.index.count };
            if (!staged.model) {
                res.pending_free.push_back({ verts, index });
                continue;
            }
            for (SubMeshData& s : staged.model->submeshes) {
                s.vertexOffset += res.batch_verts.first;
                s.indexOffset += res.batch_index.first;
            }
            staged.model->vertex_range = verts;
            staged.model->index_range = index;
            staged.model->placed = true;
        }
        res.batch.clear();
    }
}

void ModelManager::_EnsureBatchAllocation(const GeometryPool* pool)
{
    PoolResidency& res = _Residency(pool);
    if (res.batch_allocated || !res.dirty || res.staging_vertices.empty()) return;

    res.batch_verts = res.verts.Allocate(safe_u32(res.staging_vertices.size() / pool->VertexSize()));
    res.batch_index = res.index.Allocate(safe_u32(res.staging_indices.size()));
    res.batch_allocated = true;
}

void ModelManager::_PushBatchEntry(PoolResidency& res, ModelData* model,
    GeometryRange verts, GeometryRange index)
{
    model->vertex_range = verts;   // стейджинг-относительные до PackModels
    model->index_range = index;
    model->placed = false;
    res.batch.push_back({ model, verts, index });
}

void ModelManager::_ReleaseModelRanges(ModelData* model)
{
    if (!model) return;
    auto pit = pools.find(model->pool_name);
    if (pit == pools.end()) return;   // пул не резолвится — место вернуть некуда

    PoolResidency& res = _Residency(pit->second.get());
    if (!model->placed) {
        for (StagedMesh& staged : res.batch)
            if (staged.model == model) staged.model = nullptr;
        return;
    }
    res.pending_free.push_back({ model->vertex_range, model->index_range });
    model->vertex_range = {};
    model->index_range = {};
    model->placed = false;
}

void ModelManager::ReclaimRanges()
{
    for (auto& [pool, slot] : residency) {
        PoolResidency& res = *slot;
        for (const auto& [verts, index] : res.pending_free) {
            res.verts.Free(verts);
            res.index.Free(index);
        }
        res.pending_free.clear();
    }
}

void ModelManager::UploadModelVertexStream(BufferManager* bm, UploadTask* task, const GeometryPool* pool,
    uint32_t src_offset, uint32_t stream_stride)
{
    PoolResidency& res = _Residency(pool);
    if (!res.dirty || res.staging_vertices.empty()) return;

    // Гатер прямо в mapped transfer-буфер: он write-combined, читать из него нельзя.
    const uint32_t vsize = pool->VertexSize();
    const size_t   count = res.staging_vertices.size() / vsize;
    const uint32_t bytes = safe_u32(count * stream_stride);
    std::byte* dst = static_cast<std::byte*>(bm->AcquireTransferWritePtr(task, bytes));
    if (!dst) return;
    const std::byte* src = res.staging_vertices.data() + src_offset;
    for (size_t i = 0; i < count; ++i)
        SDL_memcpy(dst + i * stream_stride, src + i * vsize, stream_stride);
}

void ModelManager::UploadModelIndexBuffer(BufferManager* bm, UploadTask* task, const GeometryPool* pool)
{
    PoolResidency& res = _Residency(pool);
    if (!res.dirty || res.staging_indices.empty()) return;

    uint32_t ibytes = safe_u32(res.staging_indices.size() * sizeof(Uint32));
    bm->UploadToTransferBuffer(task, ibytes, res.staging_indices.data());

    // Идёт после ВСЕХ стрим-заливок этого пула — закрываем цикл. Размещение уже сделал PackModels.
    res.batch_allocated = false;
    res.batch_verts = {};
    res.batch_index = {};

    res.staging_vertices.clear();
    res.staging_vertices.shrink_to_fit();
    res.staging_indices.clear();
    res.staging_indices.shrink_to_fit();

    res.dirty = false;
}

bool ModelManager::CheckDirty() const
{
    for (const auto& [pool, slot] : residency)
        if (slot->dirty) return true;
    return false;
}

ModelData* ModelManager::operator[](const std::string& name)
{
    ModelData* m = models_data.Get(models_data.Find(name));
    if (!m) Log::Warn("Model '{}' not found", name);
    return m;
}

ModelManager::~ModelManager()
{
    residency.clear();
    pools.clear();
}

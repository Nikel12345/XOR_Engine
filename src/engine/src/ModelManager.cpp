#include "PCH.h"
#include <fstream>
#include <iostream>
#include <cstring>
#include <optional>
#include <span>
#include "ModelManager.h"
#include <algorithm>
#include "BufferManager.h"
#include "RangeAllocator.h"

ModelManager::ModelManager() {};


struct UploadTaskModel {
    // nullptr: модель удалена или перезалита после размещения. Store её всё равно пишет: пропуск
    // сдвинул бы следующие задачи пачки.
    ModelData*   model = nullptr;
    UploadRegion region;   // вершины в раскладке пула, за ними индексы с IndicesAt
    uint32_t     vertex_count = 0;
    uint32_t     index_count = 0;
    UploadStage  stage = UploadStage::Waiting;
};

struct PoolResidency {
    RangeAllocator verts;
    RangeAllocator index;

    // Место идущей пачки: Placed-задачи занимают его подряд в порядке tasks.
    GeometryRange batch_verts;
    GeometryRange batch_index;
    std::vector<UploadTaskModel> tasks;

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
    UploadRegion                  region;
    std::span<std::byte>          vertices;
    std::span<Uint32>             indices;
};

static size_t IndicesAt(size_t vertex_bytes)
{
    return (vertex_bytes + sizeof(Uint32) - 1) / sizeof(Uint32) * sizeof(Uint32);
}

// Виды живут до следующего Reserve этого буфера.
static MeshSource ReserveMesh(CpuUploadBuffer& buffer, size_t vertex_bytes, size_t index_count)
{
    MeshSource mesh;
    const size_t indices_at = IndicesAt(vertex_bytes);
    mesh.region = buffer.Reserve(safe_u32(indices_at + index_count * sizeof(Uint32)));
    std::byte* bytes = buffer.Bytes(mesh.region);
    mesh.vertices = { bytes, vertex_bytes };
    mesh.indices = { reinterpret_cast<Uint32*>(bytes + indices_at), index_count };
    return mesh;
}

static std::optional<MeshSource> ReadMeshFile(CpuUploadBuffer& buffer, const std::string& path_vert, const std::string& path_ind,
    const std::string& pool_name, const GeometryPool& pool)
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

    std::vector<SubMeshFileEntry> submeshes(submesh_count);
    vertex_file.read(reinterpret_cast<char*>(submeshes.data()), safe_size_ss(table_bytes));

    uint64_t vertex_count = 0, index_count = 0;
    for (const SubMeshFileEntry& e : submeshes) {
        vertex_count = std::max(vertex_count, uint64_t{ e.vertexOffset } + e.vertexCount);
        index_count = std::max(index_count, uint64_t{ e.indexOffset } + e.indexCount);
    }
    const size_t vertex_bytes = vertex_file_bytes - header_bytes;
    if (vertex_bytes == 0 || vertex_bytes != vertex_count * pool.VertexSize()) {
        Log::Warn("Model file '{}': header describes {} vertices, {} bytes each in pool '{}', but the file holds {} bytes of vertices - model NOT loaded.",
            path_vert, vertex_count, pool.VertexSize(), pool_name, vertex_bytes);
        return std::nullopt;
    }
    if (index_bytes == 0 || index_bytes != index_count * sizeof(Uint32)) {
        Log::Warn("Model file '{}': header of '{}' describes {} indices, but the file holds {} bytes - model NOT loaded.",
            path_ind, path_vert, index_count, index_bytes);
        return std::nullopt;
    }

    MeshSource mesh = ReserveMesh(buffer, vertex_bytes, index_count);
    mesh.submeshes = std::move(submeshes);
    vertex_file.read(reinterpret_cast<char*>(mesh.vertices.data()), safe_size_ss(vertex_bytes));
    index_file.read(reinterpret_cast<char*>(mesh.indices.data()), safe_size_ss(index_bytes));
    if (!vertex_file || !index_file) {
        Log::Warn("Model file '{}' is not read to the end - model NOT loaded.", vertex_file ? path_ind : path_vert);
        buffer.Release(mesh.region);
        return std::nullopt;
    }
    for (const SubMeshFileEntry& e : mesh.submeshes) {
        const auto first = mesh.indices.begin() + e.indexOffset;
        const auto last = first + e.indexCount;
        const auto outside = std::find_if(first, last, [&e](Uint32 index) { return index >= e.vertexCount; });
        if (outside == last) continue;
        Log::Warn("Model file '{}': index {} points outside a submesh of {} vertices - model NOT loaded.",
            path_ind, *outside, e.vertexCount);
        buffer.Release(mesh.region);
        return std::nullopt;
    }
    return mesh;
}

// Вершина без позиции законна: сабмеши получают вырожденную сферу w = -1, и отсев
// трактует такую модель как видимую всегда.
static void BuildSubmeshes(ModelData& model, const MeshSource& mesh, const GeometryPool& pool)
{
    const uint32_t vsize = pool.VertexSize();

    model.submeshes.clear();
    model.submeshes.reserve(mesh.submeshes.size());
    for (const SubMeshFileEntry& e : mesh.submeshes) {
        SubMeshData sub{};
        sub.vertexOffset = e.vertexOffset;
        sub.indexOffset = e.indexOffset;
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
static AnchorShift ApplyAnchorShift(MeshSource& mesh, const std::string& pool_name, const GeometryPool& pool, AnchorShift anchor, const std::string& model)
{
    if (anchor == AnchorShift::Keep) return AnchorShift::Keep;
    if (!pool.HasPosition()) {
        Log::Warn("Model '{}': vertices of pool '{}' have no position - anchor shift ignored.", model, pool_name);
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
    if (default_pool_name.empty()) default_pool_name = name;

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

const ModelData* ModelManager::GetModel(const std::string& name, bool no_log) const
{
    const ModelData* model = models_data.Get(models_data.Find(name));
    if (!model && !no_log) Log::Warn("Model '{}' not found.", name);
    return model;
}

const ModelData* ModelManager::GetModel(ModelId id, bool no_log) const
{
    const ModelData* model = models_data.Get(id);
    if (!model && !no_log) Log::Warn("Model '{}' not found.", models_data.NameOf(id));
    return model;
}

GeometryPool* ModelManager::GetPool(const std::string& name, bool no_log)
{
    const std::string key = PoolNameOrDefault(name);
    auto it = pools.find(key);
    if (it != pools.end()) return it->second.get();
    if (!no_log && !key.empty()) Log::Warn("Geometry pool '{}' not found.", key);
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


ModelData* ModelManager::CreateModel(const std::string& name, const std::string& path_vert, const std::string& path_ind, AnchorShift anchor, const std::string& pool_name, ResourceTag tags)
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
    if (!_LoadModelFile(*model, name, PoolNameOrDefault(pool_name), path_vert, path_ind, anchor)) return nullptr;
    ModelData* ptr = model.get();
    models_data.Put(id, std::move(model));
    return ptr;
}

// Перезагрузка идёт В ТОТ ЖЕ объект: сырой указатель на модель может быть у кода игры.
ModelData* ModelManager::LoadModelFromFile(const std::string& name, const std::string& path_vert, const std::string& path_ind, AnchorShift anchor, const std::string& pool_name)
{
    ModelData* ptr = models_data.Get(models_data.Find(name));   // старая геометрия остаётся в буфере
    if (!ptr) return CreateModel(name, path_vert, path_ind, anchor, pool_name);
    return _LoadModelFile(*ptr, name, PoolNameOrDefault(pool_name), path_vert, path_ind, anchor) ? ptr : nullptr;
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
    return models_data.Move(from, to);
}

static bool LevelsFit(const std::string& chain, const std::vector<LodLevel>& levels)
{
    if (levels.size() > MAX_MODEL_LODS - 1) {
        Log::Warn("LOD chain '{}': {} levels, at most {} - chain NOT set.", chain, levels.size(), MAX_MODEL_LODS - 1);
        return false;
    }
    for (size_t i = 0; i < levels.size(); ++i)
        if (!levels[i].model) Log::Warn("LOD chain '{}': level {} has no model - it is not drawn.", chain, i + 1);
    return true;
}

LodChain* ModelManager::CreateLodChain(const std::string& name, std::vector<LodLevel> levels, ResourceTag tags)
{
    const LodChainId id = lod_chains.Intern(name);
    if (!id) {
        Log::Warn("LOD chain: empty name - chain NOT created.");
        return nullptr;
    }
    if (LodChain* existing = lod_chains.Get(id)) {
        Log::Warn("LOD chain '{}' already exists, returning existing chain.", name);
        return existing;
    }
    if (!LevelsFit(name, levels)) return nullptr;

    auto chain = std::make_unique<LodChain>();
    chain->levels = std::move(levels);
    chain->tags = tags;
    LodChain* ptr = chain.get();
    lod_chains.Put(id, std::move(chain));
    return ptr;
}

bool ModelManager::SetLodChainLevels(LodChainId id, std::vector<LodLevel> levels)
{
    LodChain* chain = lod_chains.Get(id);
    if (!chain || !LevelsFit(lod_chains.NameOf(id), levels)) return false;
    chain->levels = std::move(levels);
    return true;
}

bool ModelManager::RenameLodChain(LodChainId id, const std::string& new_name)
{
    if (!lod_chains.Get(id) || new_name.empty()) return false;
    return lod_chains.Rename(id, new_name);
}

bool ModelManager::DeleteLodChain(LodChainId id, NameSlot slot)
{
    return slot == NameSlot::Release ? lod_chains.Drop(id) : lod_chains.Clear(id);
}

bool ModelManager::SetModelLodChain(ModelId model, LodChainId chain)
{
    ModelData* m = models_data.Get(model);
    if (!m) return false;
    m->lod_chain = chain;
    return true;
}

size_t ModelManager::LoadSceneLodChains(const std::vector<SceneLodChainEntry>& entries)
{
    size_t loaded = 0;
    for (const SceneLodChainEntry& e : entries) {
        if (const LodChain* live = lod_chains.Get(lod_chains.Find(e.name));
            live && HasTag(live->tags, ResourceTag::CodeOwned)) {
            Log::Warn("LoadSceneLodChains: '{}' is code-owned - entry skipped", e.name);
            continue;
        }
        DeleteLodChain(lod_chains.Find(e.name), NameSlot::Keep);
        if (CreateLodChain(e.name, e.levels)) ++loaded;
    }
    return loaded;
}

size_t ModelManager::ClearSceneLodChains()
{
    size_t removed = 0;
    for (int32_t i = 0; i < lod_chains.Count(); ++i) {
        const LodChain* chain = lod_chains.At(i).object.get();
        if (chain && !HasTag(chain->tags, ResourceTag::CodeOwned))
            removed += DeleteLodChain(LodChainId{ i }, NameSlot::Release) ? 1 : 0;
    }
    return removed;
}

uint32_t ModelManager::LevelCount(ModelId id) const
{
    const ModelData* m = models_data.Get(id);
    const LodChain* chain = m ? lod_chains.Get(m->lod_chain) : nullptr;
    return chain ? 1u + safe_u32(chain->levels.size()) : 1u;
}

ModelId ModelManager::LevelModel(ModelId id, uint32_t level) const
{
    if (level == 0) return id;
    const ModelData* m = models_data.Get(id);
    const LodChain* chain = m ? lod_chains.Get(m->lod_chain) : nullptr;
    return (chain && level - 1 < chain->levels.size()) ? chain->levels[level - 1].model : ModelId{};
}

float ModelManager::LevelSwitch(ModelId id, uint32_t level) const
{
    const ModelData* m = models_data.Get(id);
    const LodChain* chain = m ? lod_chains.Get(m->lod_chain) : nullptr;
    return (chain && level >= 1 && level - 1 < chain->levels.size()) ? chain->levels[level - 1].switch_px : 0.0f;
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
        // Битый файл стирает прежнюю геометрию: замена под тем же именем — это снос и создание.
        DeleteModel(models_data.Find(e.name), NameSlot::Keep);
        if (!CreateModel(e.name, e.vertex_path, e.index_path, e.anchor, e.pool)) continue;
        SetModelLodChain(models_data.Find(e.name), e.lod_chain);
        ++loaded;
    }
    return loaded;
}

bool ModelManager::_LoadModelFile(ModelData& model, const std::string& name, const std::string& pool_name,
    const std::string& path_vert, const std::string& path_ind, AnchorShift anchor)
{
    const GeometryPool* pool = GetPool(pool_name, true);
    if (!pool) {
        Log::Warn("Model '{}': no geometry pool '{}' - model NOT loaded.", name, pool_name);
        return false;
    }
    std::optional<MeshSource> mesh = ReadMeshFile(upload_buffer, path_vert, path_ind, pool_name, *pool);
    if (!mesh) return false;

    model.model_path = path_vert;
    model.index_path = path_ind;
    StageMesh(model, name, pool_name, *pool, *mesh, anchor);
    return true;
}

void ModelManager::StageMesh(ModelData& model, const std::string& name, const std::string& pool_name, const GeometryPool& pool, MeshSource& mesh, AnchorShift anchor)
{
    _ReleaseModelRanges(&model);

    model.pool_name = pool_name;
    model.anchor = ApplyAnchorShift(mesh, pool_name, pool, anchor, name);
    BuildSubmeshes(model, mesh, pool);
    _Residency(&pool).tasks.push_back({ &model, mesh.region,
        safe_u32(mesh.vertices.size() / pool.VertexSize()), safe_u32(mesh.indices.size()) });
}

ModelData* ModelManager::CreateModel(const std::string& name, std::type_index vertex_type, ModelGeneratorFn generator,
    AnchorShift anchor, const std::string& pool_name, ResourceTag tags)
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

    const std::string pool_key = PoolNameOrDefault(pool_name);
    const GeometryPool* pool = GetPool(pool_key, true);
    if (!pool) {
        Log::Warn("Model '{}': no geometry pool '{}' - model NOT created.", name, pool_key);
        return nullptr;
    }
    if (vertex_type != pool->VertexType()) {
        Log::Warn("Model '{}': generator makes '{}', pool '{}' stores '{}' - model NOT created.",
            name, vertex_type.name(), pool_key, pool->VertexType().name());
        return nullptr;
    }

    std::vector<std::byte> vertices;
    std::vector<Uint32> indices;
    if (generator) generator(vertices, indices);
    if (vertices.empty() || indices.empty() || vertices.size() % pool->VertexSize() != 0) {
        Log::Warn("Model '{}': generator made {} bytes of vertices ({} bytes each in pool '{}') and {} indices - model NOT created.",
            name, vertices.size(), pool->VertexSize(), pool_key, indices.size());
        return nullptr;
    }
    const uint32_t vertex_count = safe_u32(vertices.size() / pool->VertexSize());
    const auto outside = std::ranges::find_if(indices, [vertex_count](Uint32 index) { return index >= vertex_count; });
    if (outside != indices.end()) {
        Log::Warn("Model '{}': generator made index {} for {} vertices - model NOT created.", name, *outside, vertex_count);
        return nullptr;
    }

    MeshSource mesh = ReserveMesh(upload_buffer, vertices.size(), indices.size());
    std::ranges::copy(vertices, mesh.vertices.begin());
    std::ranges::copy(indices, mesh.indices.begin());
    mesh.submeshes.push_back({ 0, 0, vertex_count, safe_u32(indices.size()), 0 });

    auto model = std::make_unique<ModelData>();
    model->tags = tags;
    StageMesh(*model, name, pool_key, *pool, mesh, anchor);
    ModelData* ptr = model.get();
    models_data.Put(id, std::move(model));
    return ptr;
}


uint32_t ModelManager::CalculateModelsVerticesSize(const GeometryPool* pool, uint32_t stream_stride)
{
    const PoolResidency* res = _FindResidency(pool);
    return res ? safe_u32(size_t(res->batch_verts.count) * stream_stride) : 0;
}

uint32_t ModelManager::CalculateModelsIndicesSize(const GeometryPool* pool)
{
    const PoolResidency* res = _FindResidency(pool);
    return res ? safe_u32(size_t(res->batch_index.count) * sizeof(Uint32)) : 0;
}

uint32_t ModelManager::GetVertexBaseOffset(const GeometryPool* pool, uint32_t stream_stride)
{
    const PoolResidency* res = _FindResidency(pool);
    return res ? res->batch_verts.first * stream_stride : 0;
}

uint32_t ModelManager::GetIndexBaseOffset(const GeometryPool* pool)
{
    const PoolResidency* res = _FindResidency(pool);
    // Аллокатор считает В ЭЛЕМЕНТАХ, а заливке нужны БАЙТЫ.
    return res ? res->batch_index.first * safe_u32(sizeof(Uint32)) : 0;
}

void ModelManager::RequestPoolUploads(const GeometryPool* pool)
{
    auto it = residency.find(pool);
    if (it == residency.end()) return;
    for (UploadTaskModel& task : it->second->tasks)
        if (task.stage == UploadStage::Waiting) task.stage = UploadStage::Requested;
}

void ModelManager::PackModels()
{
    for (auto& [pool, slot] : residency) {
        PoolResidency& res = *slot;
        uint32_t vertex_count = 0, index_count = 0;
        for (const UploadTaskModel& task : res.tasks)
            if (task.stage == UploadStage::Requested) {
                vertex_count += task.vertex_count;
                index_count += task.index_count;
            }
        res.batch_verts = {};
        res.batch_index = {};
        if (vertex_count == 0) continue;
        res.batch_verts = res.verts.Allocate(vertex_count);
        res.batch_index = res.index.Allocate(index_count);

        uint32_t vertex_first = res.batch_verts.first, index_first = res.batch_index.first;
        for (UploadTaskModel& task : res.tasks) {
            if (task.stage != UploadStage::Requested) continue;
            for (SubMeshData& s : task.model->submeshes) {
                s.vertexOffset += vertex_first;
                s.indexOffset += index_first;
            }
            task.model->vertex_range = { vertex_first, task.vertex_count };
            task.model->index_range = { index_first, task.index_count };
            task.model->placed = true;
            task.stage = UploadStage::Placed;
            vertex_first += task.vertex_count;
            index_first += task.index_count;
        }
    }
}

bool ModelManager::CommitUploadTasks()
{
    bool place_returned = false;
    for (auto& [pool, slot] : residency) {
        PoolResidency& res = *slot;
        for (UploadTaskModel& task : res.tasks) {
            if (task.stage == UploadStage::Placed && task.model) {
                Log::Warn("Pool '{}': a model of {} vertices was not uploaded - placement rolled back, the model stays empty",
                    task.model->pool_name, task.vertex_count);
                res.pending_free.push_back({ task.model->vertex_range, task.model->index_range });
                task.model->vertex_range = {};
                task.model->index_range = {};
                task.model->placed = false;
                place_returned = true;
            }
            if (task.stage != UploadStage::Waiting) upload_buffer.Release(task.region);
        }
        std::erase_if(res.tasks, [](const UploadTaskModel& task) { return task.stage != UploadStage::Waiting; });
    }
    return place_returned;
}

void ModelManager::_ReleaseModelRanges(ModelData* model)
{
    if (!model) return;
    auto pit = pools.find(model->pool_name);
    if (pit == pools.end()) return;   // пул не резолвится — место вернуть некуда

    PoolResidency& res = _Residency(pit->second.get());
    for (UploadTaskModel& task : res.tasks) {
        if (task.model != model) continue;
        if (task.stage == UploadStage::Placed) task.model = nullptr;
        else upload_buffer.Release(task.region);
    }
    std::erase_if(res.tasks, [model](const UploadTaskModel& task) { return task.model == model; });

    if (!model->placed) return;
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
    // Гатер прямо в mapped transfer-буфер: он write-combined, читать из него нельзя.
    const uint32_t vsize = pool->VertexSize();
    for (const UploadTaskModel& model_task : _Residency(pool).tasks) {
        if (model_task.stage != UploadStage::Placed) continue;
        std::byte* dst = static_cast<std::byte*>(
            bm->AcquireTransferWritePtr(task, safe_u32(size_t(model_task.vertex_count) * stream_stride)));
        const std::byte* src = upload_buffer.Bytes(model_task.region) + src_offset;
        for (uint32_t i = 0; i < model_task.vertex_count; ++i)
            SDL_memcpy(dst + size_t(i) * stream_stride, src + size_t(i) * vsize, stream_stride);
    }
}

void ModelManager::UploadModelIndexBuffer(BufferManager* bm, UploadTask* task, const GeometryPool* pool)
{
    // Идёт после ВСЕХ стрим-заливок этого пула, поэтому задача записана целиком.
    const size_t vsize = pool->VertexSize();
    for (UploadTaskModel& model_task : _Residency(pool).tasks) {
        if (model_task.stage != UploadStage::Placed) continue;
        const std::byte* region = upload_buffer.Bytes(model_task.region);
        bm->UploadToTransferBuffer(task, safe_u32(size_t(model_task.index_count) * sizeof(Uint32)),
            region + IndicesAt(model_task.vertex_count * vsize));
        model_task.stage = UploadStage::Uploaded;
    }
}

bool ModelManager::CheckDirty() const
{
    for (const auto& [pool, slot] : residency)
        if (std::ranges::any_of(slot->tasks, [](const UploadTaskModel& task) { return task.stage == UploadStage::Placed; }))
            return true;
    return false;
}

const ModelData* ModelManager::operator[](const std::string& name) const
{
    const ModelData* m = models_data.Get(models_data.Find(name));
    if (!m) Log::Warn("Model '{}' not found", name);
    return m;
}

ModelManager::~ModelManager()
{
    residency.clear();
    pools.clear();
}

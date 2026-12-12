#pragma once
#include <vector>
#include <unordered_map>
#include <string>
#include <memory>
#include <cstddef>
#include <functional>
#include <typeindex>
#include "PositionStructure.h"
#include "ModelData.h"
#include "ResourceRegistry.h"
#include "CpuUploadBuffer.h"

class BufferManager;
struct UploadTask;
struct PoolResidency;
struct MeshSource;

struct SceneModelEntry {
	std::string name;
	std::string vertex_path;
	std::string index_path;
	AnchorShift anchor = AnchorShift::Keep;
	std::string pool;
	LodChainId  lod_chain;
};

struct SceneLodChainEntry {
	std::string           name;
	std::vector<LodLevel> levels;
};

struct ModelCell { std::string name; std::unique_ptr<ModelData> object; };
using ModelRegistry = ResourceRegistry<ModelCell, ModelId>;

struct LodChainCell { std::string name; std::unique_ptr<LodChain> object; };
using LodChainRegistry = ResourceRegistry<LodChainCell, LodChainId>;

class ModelManager
{
public:
	ModelManager();

	GeometryPool* CreateGeometryPool(BufferManager* bm, const std::string& name, const GeometryPool::Layout& layout);
	GeometryPool* GetPool(const std::string& name, bool no_log = false);
	GeometryPool* DefaultPool() { return GetPool({}, true); }
	const std::string& DefaultPoolName() const { return default_pool_name; }
	std::string PoolNameOrDefault(const std::string& name) const { return name.empty() ? default_pool_name : name; }
	const std::unordered_map<std::string, std::unique_ptr<GeometryPool>>& GetPools() const { return pools; }

	ModelData* CreateModel(const std::string& name, const std::string& path, const std::string& path_ind,
	                       AnchorShift anchor, const std::string& pool_name, ResourceTag tags = ResourceTag::None);

	// vertex_type — тип, байты которого пишет генератор.
	ModelData* CreateModel(const std::string& name, std::type_index vertex_type, ModelGeneratorFn generator,
	                       AnchorShift anchor, const std::string& pool_name, ResourceTag tags = ResourceTag::None);

	ModelData* LoadModelFromFile(const std::string& name, const std::string& path, const std::string& path_ind,
	                             AnchorShift anchor, const std::string& pool_name);


	bool DeleteModel(ModelId id, NameSlot slot);
	bool RenameModel(ModelId id, const std::string& new_name);
	bool MoveModel(ModelId from, ModelId to);

	size_t LoadSceneModels(const std::vector<SceneModelEntry>& entries);

	size_t ClearSceneModels();

	uint32_t CalculateModelsVerticesSize(const GeometryPool* pool, uint32_t stream_stride);
	uint32_t CalculateModelsIndicesSize(const GeometryPool* pool);

	uint32_t GetVertexBaseOffset(const GeometryPool* pool, uint32_t stream_stride);
	uint32_t GetIndexBaseOffset(const GeometryPool* pool);

	void UploadModelVertexStream(BufferManager* bm, UploadTask* task, const GeometryPool* pool,
	                             uint32_t src_offset, uint32_t stream_stride);
	// Идёт ПОСЛЕДНЕЙ инструкцией своего пула: переводит записанные задачи в Uploaded.
	void UploadModelIndexBuffer(BufferManager* bm, UploadTask* task, const GeometryPool* pool);


	void ReclaimRanges();
	void RequestPoolUploads(const GeometryPool* pool);
	void PackModels();
	// true — модель потеряла место, которое дерево этого кадра уже скопировало: нужна пересборка батчей.
	bool CommitUploadTasks();

	bool CheckDirty() const;

	LodChain* CreateLodChain(const std::string& name, std::vector<LodLevel> levels, ResourceTag tags = ResourceTag::None);
	bool SetLodChainLevels(LodChainId id, std::vector<LodLevel> levels);
	bool RenameLodChain(LodChainId id, const std::string& new_name);
	bool DeleteLodChain(LodChainId id, NameSlot slot);
	bool SetModelLodChain(ModelId model, LodChainId chain);
	size_t LoadSceneLodChains(const std::vector<SceneLodChainEntry>& entries);
	size_t ClearSceneLodChains();
	const LodChain*         GetLodChain(LodChainId id) const              { return lod_chains.Get(id); }
	LodChainId              LodChainIdOf(const std::string& name) const   { return lod_chains.Find(name); }
	LodChainId              InternLodChain(const std::string& name)       { return lod_chains.Intern(name); }
	const std::string&      LodChainNameOf(LodChainId id) const           { return lod_chains.NameOf(id); }
	const LodChainRegistry& LodChains() const                             { return lod_chains; }

	uint32_t LevelCount(ModelId model) const;
	ModelId  LevelModel(ModelId model, uint32_t level) const;
	float    LevelSwitch(ModelId model, uint32_t level) const;
	const ModelData* operator[](const std::string& name) const;
	// Тихий резолв: промах не логируется. Нужен там, где промах законен или част — резолв на
	// каждую сущность при сборке батчей. Кто ждёт модель наверняка, берёт operator[].
	const ModelData* GetModel(const std::string& name, bool no_log = false) const;
	const ModelData* GetModel(ModelId id, bool no_log = false) const;
	ModelId            ModelIdOf(const std::string& name) const { return models_data.Find(name); }
	ModelId            InternModel(const std::string& name)     { return models_data.Intern(name); }
	const std::string& ModelNameOf(ModelId id) const            { return models_data.NameOf(id); }
	const ModelRegistry& Models() const { return models_data; }
	~ModelManager();

private:
	bool _LoadModelFile(ModelData& model, const std::string& name, const std::string& pool_name,
	                    const std::string& path_vert, const std::string& path_ind, AnchorShift anchor);
	void StageMesh(ModelData& model, const std::string& name, const std::string& pool_name, const GeometryPool& pool, MeshSource& mesh, AnchorShift anchor);

	void _ReleaseModelRanges(ModelData* model);
	PoolResidency& _Residency(const GeometryPool* pool);
	const PoolResidency* _FindResidency(const GeometryPool* pool) const;

	ModelRegistry models_data;
	LodChainRegistry lod_chains;
	std::unordered_map<std::string, std::unique_ptr<GeometryPool>> pools;
	std::unordered_map<const GeometryPool*, std::unique_ptr<PoolResidency>> residency;
	std::string default_pool_name;
	CpuUploadBuffer upload_buffer;
};

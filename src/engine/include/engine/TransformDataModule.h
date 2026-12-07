#pragma once
#include <cstdint>

class BufferManager;
class ObjectManager;
struct SceneData;
struct BufferData;
struct UploadTask;

class TransformDataModule
{
public:
	uint32_t CalculateTransformSize(ObjectManager* objectManager, SceneData* scene);
	void StoreTransforms(BufferManager* bufferManager, UploadTask* task, ObjectManager* objectManager, SceneData* scene);
	uint32_t AskNumTransform(ObjectManager* objectManager, SceneData* scene);
private:
	uint32_t total_size = 0;
	uint64_t size_revision_ = ~0ull;
};

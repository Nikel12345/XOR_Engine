#pragma once
#include <cstdint>
#include <vector>

class ObjectManager;
struct SceneData;
struct Positions;
struct LocalMatrices;

class TransformHierarchySystem
{
public:
	void Tick(ObjectManager* om, SceneData* scene);
private:
	struct LocalXformLink {
		Positions*           child_pos;
		const LocalMatrices* local;
		const Positions*     parent_pos;
		size_t   child_i;
		size_t   local_i;
		size_t   parent_i;
		uint32_t depth;
	};
	uint64_t links_revision = ~0ull;
	std::vector<LocalXformLink> links;
};

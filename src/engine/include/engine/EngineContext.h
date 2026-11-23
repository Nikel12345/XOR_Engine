#pragma once
#include "ComponentStorage.h"
struct Renderable;
struct RenderableProxy;
#include <SDL3/SDL_gpu.h>
#include <array>
#include <functional>
#include <vector>
#include <string>
#include <utility>
#include <initializer_list>
#include <typeindex>
#include "Aliases.h"
#include "ResourceTags.h"
#include "ObjectManager.h"
#include "BatchBuilder.h"
#include "ShaderTypes.h"
#include "ParamsSpec.h"
#include "TextureData.h"
#include "ModelData.h"
#include "GeometryPool.h"
#include "GpuContext.h"

class BufferManager;
class TextureManager;
class PassManager;
class MaterialManager;
class ShaderManager;
class ModelManager;
class CameraManager;
class PipeManager;
struct ShaderProgram;
struct ComputeShaderProgram;
class InputManager;
class TextureLoader;
class FontManager;
struct FontData;
class UI_Manager;
class Engine;
class DrawPopulation;

inline constexpr const char* kScenesRoot = "saved_scene";

class EngineContext {
public:
	EngineContext(BufferManager* bm, TextureManager* tm, PassManager* pass, MaterialManager* mm, ObjectManager* om, ShaderManager* sm, ModelManager* md, CameraManager* cm, PipeManager* pipe, BatchBuilder* bb, TextureLoader* tl);
	~EngineContext();

	// Единственный вход в GPU-ярус снаружи: через него модуль (физика) получает контекст,
	// не линкуя Engine.
	GpuContext* GetGpuContext() { return gpu_ctx; }

	TextureAtlas* CreateTextureAtlas(const AtlasName& name, SDL_GPUTextureCreateInfo tci, const std::string& sampler_name, ResourceTag tags = ResourceTag::None);
	TextureAtlas* CreateTextureAtlas(const AtlasName& name, const AtlasName& existing_atlas_name, const std::string& sampler_name, ResourceTag tags = ResourceTag::None);
	TextureHandle* CreateTextureFromFile(const TextureName& name, const AtlasName& atlas_name, const char* path, ChannelConvention conv = ChannelConvention::AsIs, ResourceTag tags = ResourceTag::None);
	TextureHandle* CreateCubeMapTexture(const TextureName& name, const AtlasName& atlas_name, const char* path, ResourceTag tags = ResourceTag::None);
	TextureAtlas* GetTextureAtlas(const AtlasName& name) const;

	Material* CreateMaterial(std::string name, std::initializer_list<std::pair<TextureSlotRole, std::vector<TextureName>>> textures, std::initializer_list<ShaderName> shaders, ResourceTag tags = ResourceTag::None);

	// T обязан совпадать с раскладкой cbuffer MaterialBlock ИМЕННО ЭТОЙ sp.
	template<class T>
	void SetMaterialParams(Material* m, const ShaderName& sp_name, const T& p) { ::SetMaterialParams(m, InternShaderProgram(sp_name), sp_name, p); }
	ShaderProgramId InternShaderProgram(const std::string& name);

	// variant == 0 УБИРАЕТ запись: states разреженные, и «сбросить в дефолт» здесь то же самое,
	// что «записи нет».
	void SetEntityTextureVariant(Entity e, uint32_t mat_index, TextureSlotRole role, uint32_t variant);

	// Записью в компонент не заменяется: вместе с моделью меняются длина
	// Renderable::materials и место сущности в дереве батчей.
	void ChangeModel(Entity e, const ModelName& model_name);

	void ChangeMaterial(Entity e, const MaterialName& material_name, uint32_t mat_index = 0, uint32_t lod = 0);

	// После смены модели или её уровней: частей столько, сколько просит самая широкая модель уровней,
	// а материал уровня у части, которую модель этого уровня не берёт, снимается.
	void FitRenderableParts(Renderable& r, size_t row) const;

	FontData* CreateFont(const std::string& name, const char* path, float px, bool sdf = false);

	GeometryPool* CreateGeometryPool(const std::string& name, const GeometryPool::Layout& layout);
	template<typename V>
	GeometryPool* CreateGeometryPool(const std::string& name) { return CreateGeometryPool(name, GeometryPool::LayoutOf<V>()); }

	ModelData* CreateModel(const ModelName& name, const char* model_path, const char* index_path,
		AnchorShift anchor = AnchorShift::Keep, const std::string& pool_name = {});
	ModelData* CreateModel(const ModelName& name, std::type_index vertex_type, ModelGeneratorFn generator,
		AnchorShift anchor = AnchorShift::Keep, ResourceTag tags = ResourceTag::None, const std::string& pool_name = {});

	template<typename V, typename Fn>
	ModelData* CreateModel(const ModelName& name, Fn&& generator, AnchorShift anchor = AnchorShift::Keep,
		ResourceTag tags = ResourceTag::None, const std::string& pool_name = {})
	{
		return CreateModel(name, std::type_index(typeid(V)), ModelGeneratorFn(
			[gen = std::forward<Fn>(generator)](std::vector<std::byte>& out, std::vector<Uint32>& indices) {
				std::vector<V> verts;
				gen(verts, indices);
				WriteVertices(out, verts);
			}), anchor, tags, pool_name);
	}

	void CreateGraphicsPipelines();
	void CreateComputePipelines();

	template<typename... Components>
	Entity CreateEntity(const std::string& scene_name, Components&&... comps) {
		return object_manager->CreateEntity(scene_name, std::forward<Components>(comps)...);
	}
	void DeleteEntity(const SceneName& scene_name, Entity e);
	// Строка трансформа остаётся на месте, индексы соседей не сдвигаются.
	void HideEntity(const SceneName& scene_name, Entity e, bool visible);
	void SetActiveScene(const SceneName& name);

	void SaveScene(const SceneName& scene_name, const std::string& scenes_root = kScenesRoot);
	void LoadScene(const SceneName& scene_name, const std::string& scenes_root = kScenesRoot);
	void LoadUI();
	void SaveUI();
	void ExecuteSceneGenerators();
	void ExecuteSceneDestructors();
	// Сущности сносятся у названной сцены.
	void ClearScene(const SceneName& scene_name);

	void RegisterSceneGenerator(const SceneName& scene_name, SceneGenerator generator);
	void RegisterSceneDestructor(const SceneName& scene_name, SceneDestructor destructor);

	bool WantCaptureMouse() const;
	bool WantCaptureKeyboard() const;

	void CreateFragmentShader(const std::string& name, const char* hlsl_path, ResourceTag tags = ResourceTag::None, const ShaderDefines& defines = {});
	void CreateVertexShader(const std::string& name, const char* hlsl_path, const std::string& pool_name,
		std::initializer_list<VertexFieldName> fields, ResourceTag tags = ResourceTag::None, const ShaderDefines& defines = {});
	void CreateVertexShaderFromSPV(const std::string& name, const char* spv_path, const std::string& pool_name,
		std::initializer_list<VertexFieldName> fields, std::initializer_list<std::string> pushes, ResourceTag tags = ResourceTag::None);
	void CreateFragmentShaderFromSPV(const std::string& name, const char* spv_path, std::initializer_list<std::string> pushes, ResourceTag tags = ResourceTag::None);
	void CreateComputeShaderFromSPV(const std::string& name, const char* spv_path, std::initializer_list<std::string> pushes, ResourceTag tags = ResourceTag::None);
	ShaderProgram* CreateShaderProgram(const std::string& name, const ShaderProgramDescription& spd, const RenderPassName& associated_pass_name,
		const std::string& vs_name, std::initializer_list<BufferDataName> vertex_shader_buffers,
		const std::string& fs_name, std::initializer_list<BufferDataName> fragment_shader_buffers,
		std::initializer_list<TextureSlotRole> texture_slots, ResourceTag tags = ResourceTag::None);

	void CreateComputeShader(const std::string& name, const char* hlsl_path, ResourceTag tags = ResourceTag::None, const ShaderDefines& defines = {});
	ComputeShaderProgram* CreateComputeShaderProgram(const std::string& name,
		const std::string& cs_name,
		std::initializer_list<BufferDataName> rw_storage_buffers,
		std::initializer_list<BufferDataName> ro_storage_buffers,
		std::initializer_list<ComputeRWTextureBindingParametr> rw_storage_textures,
		std::initializer_list<AtlasName> ro_storage_textures,
		std::initializer_list<AtlasName> texture_samplers,
		const ComputePassName& associated_compute_pass, ResourceTag tags = ResourceTag::None);

	BufferManager* GetBufferManager() const { return gpu_ctx->GetBufferManager(); }
	TextureManager* GetTextureManager() const { return texture_manager; }
	ShaderManager* GetShaderManager() const { return shader_manager; }
	ModelManager* GetModelManager() const { return model_manager; }
	PassManager* GetPassManager() const { return gpu_ctx->GetPassManager(); }
	ObjectManager* GetObjectManager() const { return object_manager; }
	CameraManager* GetCameraManager() const { return camera_manager; }
	MaterialManager* GetMaterialManager() const { return material_manager; }

	BatchBuilder* GetBatchBuilder() const { return batch_builder; }

	void SetDrawPopulation(DrawPopulation* population) { draw_population = population; }
	DrawPopulation* GetDrawPopulation() const { return draw_population; }

	void SetInputManager(InputManager* im) { input_manager = im; }
	InputManager* GetInputManager() const { return input_manager; }

	void SetFontManager(FontManager* fm) { font_manager = fm; }
	FontManager* GetFontManager() const { return font_manager; }

	void SetUIManager(UI_Manager* manager) { ui_manager = manager; }
	UI_Manager* GetUIManager() const { return ui_manager; }

	void SetEngine(Engine* e) { engine = e; }
	float GetWindowWidth() const;
	float GetWindowHeight() const;

private:
	TextureManager* texture_manager = nullptr;
	MaterialManager* material_manager = nullptr;
	ObjectManager* object_manager = nullptr;
	ShaderManager* shader_manager = nullptr;
	ModelManager* model_manager = nullptr;
	CameraManager* camera_manager = nullptr;

	BatchBuilder* batch_builder = nullptr;
	DrawPopulation* draw_population = nullptr;

	InputManager* input_manager = nullptr;
	TextureLoader* texture_loader = nullptr;
	FontManager* font_manager = nullptr;
	UI_Manager* ui_manager = nullptr;
	Engine* engine = nullptr;

	GpuContext* gpu_ctx = nullptr;
};

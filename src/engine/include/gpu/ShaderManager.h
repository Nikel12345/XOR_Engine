#pragma once
#include "ShaderData.h"
#include "SDL3_shadercross/SDL_shadercross.h"
#include "ResourceRegistry.h"
#include <unordered_map>
#include <cstdint>
#include <string>
#include <optional>
#include <typeindex>
#include "SDL3/SDL_gpu.h"
#include <memory>


class BufferManager;
class TextureManager;
class PassManager;
class GeometryPool;
struct RenderPassStep;

struct VertexShaderCell   { std::string name; std::unique_ptr<VertexShaderData>   object; };
struct FragmentShaderCell { std::string name; std::unique_ptr<FragmentShaderData> object; };
struct ComputeShaderCell  { std::string name; std::unique_ptr<ComputeShaderData>  object; };

struct PushKindCell { std::string name; std::unique_ptr<PushFunc> object; };

template <class ProgramId>
struct ProgramPush { ProgramId program; PushKindId kind; PushFunc fn; };

using VertexShaderRegistry   = ResourceRegistry<VertexShaderCell,   VertexShaderId>;
using FragmentShaderRegistry = ResourceRegistry<FragmentShaderCell, FragmentShaderId>;
using ComputeShaderRegistry  = ResourceRegistry<ComputeShaderCell,  ComputeShaderId>;
using ShaderProgramRegistry  = ResourceRegistry<ShaderProgramCell,  ShaderProgramId>;
using ComputeProgramRegistry = ResourceRegistry<ComputeProgramCell, ComputeProgramId>;
using PushKindRegistry       = ResourceRegistry<PushKindCell,       PushKindId>;

class ShaderManager
{
public:
	ShaderManager(SDL_GPUDevice* device, std::string spirv_target_env);
	// Повтор с тем же именем заменяет шейдер в ячейке, если новый подходит всем программам на ней.
	VertexShaderData* CreateVertexShader(const std::string& name, const char* hlsl_path, const GeometryPool* pool,
	                                     const std::vector<VertexFieldName>& fields, PassManager* pm,
	                                     const ShaderDefines& defines = {}, ResourceTag tags = ResourceTag::None);
	FragmentShaderData* CreateFragmentShader(const std::string& name, const char* path, PassManager* pm, const ShaderDefines& defines = {}, ResourceTag tags = ResourceTag::None);

	// pushes — имена пушей по порядку uniform-блоков с b0: маркеров «//@push» в .spv нет.
	// Шейдер всегда CodeOwned: сцена хранит только путь, и на загрузке .spv ушёл бы в компилятор HLSL.
	VertexShaderData* CreateVertexShaderFromSPV(const std::string& name, const char* spv_path, const GeometryPool* pool,
	                                            const std::vector<VertexFieldName>& fields, std::vector<std::string> pushes,
	                                            PassManager* pm, ResourceTag tags = ResourceTag::None);
	FragmentShaderData* CreateFragmentShaderFromSPV(const std::string& name, const char* spv_path, std::vector<std::string> pushes,
	                                                PassManager* pm, ResourceTag tags = ResourceTag::None);
	ComputeShaderData* CreateComputeShaderFromSPV(const std::string& name, const char* spv_path, std::vector<std::string> pushes,
	                                              ResourceTag tags = ResourceTag::None);

	ShaderProgram* CreateShaderProgram(
		const std::string& name, const ShaderProgramDescription& spd, const RenderPassName& render_pass_name,
		const std::string& vs_name, std::vector<BufferDataName> vertex_shader_buffer_names,
		const std::string& fs_name, std::vector<BufferDataName> fragment_shader_buffer_names,
		const std::vector<TextureSlotRole>& texture_slots, BufferManager* bm, PassManager* pm, ResourceTag tags = ResourceTag::None);

	ComputeShaderData* CreateComputeShader(const std::string& name, const char* path, const ShaderDefines& defines = {}, ResourceTag tags = ResourceTag::None);

	ComputeShaderProgram* CreateComputeShaderProgram(const std::string& name, const std::string& cs_name,
		std::vector<BufferDataName> rw_storage_buffers,
		std::vector<BufferDataName> ro_storage_buffers,
		std::vector<ComputeRWTextureBindingParametr> rw_storage_textures,
		std::vector<AtlasName> ro_storage_textures,
		std::vector<AtlasName> texture_samplers,
		const ComputePassName& compute_pass_name,
		BufferManager* bm, TextureManager* tm, PassManager* pm, ResourceTag tags = ResourceTag::None);

	size_t ClearSceneShaders();

	VertexShaderData*   GetVertexShader(VertexShaderId id) const   { return vertex_shaders.Get(id); }
	FragmentShaderData* GetFragmentShader(FragmentShaderId id) const { return fragment_shaders.Get(id); }
	ComputeShaderData*  GetComputeShader(ComputeShaderId id) const   { return compute_shaders.Get(id); }
	VertexShaderData*   GetVertexShader(const std::string& name);
	FragmentShaderData* GetFragmentShader(const std::string& name);
	ComputeShaderData*  GetComputeShader(const std::string& name);

	VertexShaderId   InternVertexShader(const std::string& name)   { return vertex_shaders.Intern(name); }
	FragmentShaderId InternFragmentShader(const std::string& name) { return fragment_shaders.Intern(name); }
	ComputeShaderId  InternComputeShader(const std::string& name)  { return compute_shaders.Intern(name); }

	const VertexShaderRegistry&   VertexShaders() const   { return vertex_shaders; }
	const FragmentShaderRegistry& FragmentShaders() const { return fragment_shaders; }
	const ComputeShaderRegistry&  ComputeShaders() const  { return compute_shaders; }

	bool IsVertexShaderUsed(VertexShaderId id) const {
		for (int32_t i = 0; i < shader_programs.Count(); ++i)
			if (const ShaderProgram* sp = shader_programs.At(i).object.get(); sp && sp->vs_id == id) return true;
		return false;
	}
	bool IsFragmentShaderUsed(FragmentShaderId id) const {
		for (int32_t i = 0; i < shader_programs.Count(); ++i)
			if (const ShaderProgram* sp = shader_programs.At(i).object.get(); sp && sp->fs_id == id) return true;
		return false;
	}
	bool IsComputeShaderUsed(ComputeShaderId id) const {
		for (int32_t i = 0; i < compute_shader_programs.Count(); ++i)
			if (const ComputeShaderProgram* p = compute_shader_programs.At(i).object.get(); p && p->cs_id == id) return true;
		return false;
	}

	bool DeleteVertexShader(VertexShaderId id, NameSlot slot) {
		if (IsVertexShaderUsed(id)) { Log::Warn("ShaderManager: vertex shader '{}' is used by a shader program — delete refused", vertex_shaders.NameOf(id)); return false; }
		return Release(vertex_shaders, id, slot);
	}
	bool DeleteFragmentShader(FragmentShaderId id, NameSlot slot) {
		if (IsFragmentShaderUsed(id)) { Log::Warn("ShaderManager: fragment shader '{}' is used by a shader program — delete refused", fragment_shaders.NameOf(id)); return false; }
		return Release(fragment_shaders, id, slot);
	}
	bool DeleteComputeShader(ComputeShaderId id, NameSlot slot);

	bool RenameVertexShader(VertexShaderId id, const std::string& new_name)   { return Rename(vertex_shaders, id, new_name); }
	bool RenameFragmentShader(FragmentShaderId id, const std::string& new_name) { return Rename(fragment_shaders, id, new_name); }
	bool RenameComputeShader(ComputeShaderId id, const std::string& new_name)  { return Rename(compute_shaders, id, new_name); }

	ShaderProgram* GetShaderProgram(const ShaderName& name, bool no_log = false);
	ShaderProgram* GetShaderProgram(ShaderProgramId id) const { return shader_programs.Get(id); }
	ShaderProgramId    ShaderProgramIdOf(const std::string& name) const { return shader_programs.Find(name); }
	ShaderProgramId    InternShaderProgram(const std::string& name)     { return shader_programs.Intern(name); }
	const std::string& ShaderProgramNameOf(ShaderProgramId id) const    { return shader_programs.NameOf(id); }
	bool DeleteShaderProgram(ShaderProgramId id, NameSlot slot) { return Release(shader_programs, id, slot); }
	bool RenameShaderProgram(ShaderProgramId id, const std::string& new_name) { return Rename(shader_programs, id, new_name); }
	bool MoveShaderProgram(ShaderProgramId from, ShaderProgramId to);

	ComputeShaderProgram* GetComputeShaderProgram(const std::string& name);
	ComputeShaderProgram* GetComputeShaderProgram(ComputeProgramId id) const { return compute_shader_programs.Get(id); }
	ComputeProgramId   ComputeProgramIdOf(const std::string& name) const { return compute_shader_programs.Find(name); }
	const std::string& ComputeProgramNameOf(ComputeProgramId id) const   { return compute_shader_programs.NameOf(id); }

	using PushFunc     = ::PushFunc;
	using DispatchFunc = std::function<void(DispatchSizeBinder&, const void*)>;

	// Перекрывает функцию RegisterPushKind у одной программы и удаляется вместе с ней. Программе
	// сцены его ставят в генераторе сцены: загрузка пересоздаёт программу, а генератор идёт следом.
	void CreatePushInstruction(const std::string& sp_name, const std::string& kind, PushFunc fn);
	template<typename T, typename Fn> void CreatePushInstruction(const std::string& sp_name, const std::string& kind, Fn&& fn) {
		CreatePushInstruction(sp_name, kind, PushFunc([fn = std::forward<Fn>(fn)](const PushConstantBinder& b, const PushInput& in) {
			fn(b, *static_cast<const T*>(in.pass_state));
		}));
	}

	void CreateComputePushInstruction(const std::string& csp_name, const std::string& kind, PushFunc fn);
	template<typename T, typename Fn> void CreateComputePushInstruction(const std::string& csp_name, const std::string& kind, Fn&& fn) {
		CreateComputePushInstruction(csp_name, kind, PushFunc([fn = std::forward<Fn>(fn)](const PushConstantBinder& b, const PushInput& in) {
			fn(b, *static_cast<const T*>(in.pass_state));
		}));
	}

	void CreateDispatchInstruction(const std::string& csp_name, DispatchFunc fn);
	template<typename T, typename Fn> void CreateDispatchInstruction(const std::string& csp_name, Fn&& fn) {
		CreateDispatchInstruction(csp_name, DispatchFunc([fn = std::forward<Fn>(fn)](DispatchSizeBinder& b, const void* raw) {
			fn(b, *static_cast<const T*>(raw));
		}));
	}


	void RegisterPushKind(const std::string& kind, PushFunc fn);
	template<typename T, typename Fn> void RegisterPushKind(const std::string& kind, Fn&& fn) {
		RegisterPushKind(kind, PushFunc([fn = std::forward<Fn>(fn)](const PushConstantBinder& b, const PushInput& in) {
			fn(b, *static_cast<const T*>(in.pass_state));
		}));
		if (const PushKindId id = push_kinds.Find(kind)) push_state_structs.insert_or_assign(id, std::type_index(typeid(T)));
	}

	std::optional<PushInstructions> CollectPushInstructions(const std::string& sp_name, std::type_index pass_state_struct) const;
	std::optional<PushInstructions> CollectComputePushInstructions(const std::string& csp_name, std::type_index pass_state_struct) const;
	DispatchFunc     GetDispatchInstruction(const std::string& csp_name) const;

	void ReportOrphanCodeBindings();

	ShaderProgramRegistry&  ShaderPrograms()  { return shader_programs; }
	ComputeProgramRegistry& ComputePrograms() { return compute_shader_programs; }

	bool IsDirtyGraphicsPipelines() const { return dirty_graphics_pipelines; }
	void SetDirtyGraphicsPipelines(bool dirty) { dirty_graphics_pipelines = dirty; }
	bool IsDirtyComputePipelines() const { return dirty_compute_pipelines; }
	void SetDirtyComputePipelines(bool dirty) { dirty_compute_pipelines = dirty; }
	bool IsDirtyComputeBatches() const { return dirty_compute_batches; }
	void SetDirtyComputeBatches(bool dirty) { dirty_compute_batches = dirty; }

	~ShaderManager();

private:
	struct ShaderSource {
		std::string path;
		std::unique_ptr<Uint8, void(*)(void*)> spv{ nullptr, SDL_free };
		size_t spv_size = 0;
		std::vector<std::string> pushes;
		std::vector<ShaderDefine> defines;
	};
	std::optional<ShaderSource> LoadOrCompileSPIRV(const char* hlsl_path, SDL_ShaderCross_ShaderStage stage, const ShaderDefines& defines);
	std::optional<ShaderSource> ReadSPIRV(const char* spv_path, SDL_ShaderCross_ShaderStage stage, std::vector<std::string>&& pushes);

	VertexShaderData* RegisterVertexShader(const std::string& name, std::optional<ShaderSource> source, const GeometryPool* pool,
	                                       const std::vector<VertexFieldName>& fields, PassManager* pm, ResourceTag tags);
	FragmentShaderData* RegisterFragmentShader(const std::string& name, std::optional<ShaderSource> source, PassManager* pm, ResourceTag tags);
	ComputeShaderData* RegisterComputeShader(const std::string& name, std::optional<ShaderSource> source, ResourceTag tags);

	std::optional<VertexShaderData> DescribeVertexShader(const Uint8* spv, size_t spv_size, const char* dbg_name);
	std::optional<FragmentShaderData> DescribeFragmentShader(const Uint8* spv, size_t spv_size, const char* dbg_name);
	std::optional<ComputeShaderData> DescribeComputeShader(const Uint8* spv, size_t spv_size, const char* dbg_name);
	bool ReflectGraphicsShader(const Uint8* spv, size_t spv_size, const char* dbg_name, ShaderBase::ShaderData& out);
	std::shared_ptr<SDL_GPUShader> CreateGpuShader(const Uint8* spv, size_t spv_size, SDL_ShaderCross_ShaderStage stage,
		const ShaderBase::ShaderData& sd, const char* dbg_name);

	bool ShaderProgramFits(const std::string& sp_name, const ShaderProgram& sp,
		const VertexShaderData& vs, const FragmentShaderData& fs, PassManager* pm) const;
	bool ComputeProgramFits(const std::string& csp_name, const ComputeShaderProgram& csp, const ComputeShaderData& cs) const;

	std::string BuildCachePath(const char* source_path, uint64_t hash) const;

	std::vector<PushKindId> InternPushKinds(const std::vector<std::string>& names);
	template <class ProgramId>
	bool AddKindInstructions(PushInstructions& out, PushStage stage, const std::vector<PushKindId>& kinds,
		const std::vector<ProgramPush<ProgramId>>& overrides, ProgramId program, std::type_index pass_state_struct,
		const std::string& program_name, const std::string& shader_name) const;

	std::shared_ptr<SDL_GPUShader> LookupGpuShader(uint64_t key) const;
	std::shared_ptr<SDL_GPUShader> RegisterGpuShader(uint64_t key, SDL_GPUShader* raw);

	std::string m_cacheBasePath;
	std::string m_spirvTargetEnv;
	SDL_PropertiesID m_compileProps = 0;
	uint32_t m_dxcVersion[3] = {};

	ShaderProgramRegistry  shader_programs;
	ComputeProgramRegistry compute_shader_programs;

	// compute_shaders владеет сырым spv_code: free в деструкторе идёт отсюда.
	VertexShaderRegistry   vertex_shaders;
	FragmentShaderRegistry fragment_shaders;
	ComputeShaderRegistry  compute_shaders;

	template <class Registry, class Id>
	static bool Rename(Registry& reg, Id id, const std::string& new_name) {
		if (!reg.Get(id) || new_name.empty()) return false;
		if (!reg.Rename(id, new_name)) { Log::Warn("ShaderManager: name '{}' is already taken", new_name); return false; }
		return true;
	}

	template <class Registry, class Id>
	static bool Release(Registry& reg, Id id, NameSlot slot) {
		return slot == NameSlot::Release ? reg.Drop(id) : reg.Clear(id);
	}

	SDL_GPUDevice* dev;

	PushKindRegistry push_kinds;
	std::unordered_map<PushKindId, std::type_index> push_state_structs;

	std::vector<ProgramPush<ShaderProgramId>>  program_pushes;
	std::vector<ProgramPush<ComputeProgramId>> compute_program_pushes;
	std::unordered_map<std::string, DispatchFunc> dispatch_instructions_;

	std::unordered_map<uint64_t, std::weak_ptr<SDL_GPUShader>> gpu_shaders;

	bool dirty_graphics_pipelines = true;
	bool dirty_compute_pipelines = true;
	bool dirty_compute_batches = true;
};


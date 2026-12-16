#include "PCH.h"
#include "BaseComponents.h"
#include "EngineContext.h"
#include "Engine.h"
#include "TextureLoader.h"
#include "PassManager.h"
#include "EngineProfiler.h"
#include "GpuContext.h"
#include "TextureManager.h"
#include "MaterialManager.h"
#include "ModelManager.h"
#include "BufferManager.h"
#include "ShaderManager.h"
#include "PipeManager.h"
#include "FontManager.h"
#include "InputManager.h"
#include "UI_ImGui.h"
#include "UI_Manager.h"

using namespace ShaderBase;

EngineContext::EngineContext(BufferManager* bm, TextureManager* tm, PassManager* pass, MaterialManager* mm, ObjectManager* om, ShaderManager* sm, ModelManager* md, CameraManager* cm, PipeManager* pipe, BatchBuilder* bb, TextureLoader* tl)
{
	gpu_ctx = new GpuContext(bm, sm, pass, pipe, tm);
	this->texture_manager = tm;
	this->material_manager = mm;
	this->object_manager = om;
	this->shader_manager = sm;
	this->model_manager = md;
	this->camera_manager = cm;

	this->batch_builder = bb;
	this->texture_loader = tl;
}

EngineContext::~EngineContext()
{
	delete gpu_ctx;
}

ShaderProgramId EngineContext::InternShaderProgram(const std::string& name)
{
	return gpu_ctx->InternShaderProgram(name);
}

TextureAtlas* EngineContext::GetTextureAtlas(const AtlasName& name) const
{
	return gpu_ctx->GetTextureAtlas(name);
}

TextureAtlas* EngineContext::CreateTextureAtlas(const AtlasName& name, SDL_GPUTextureCreateInfo tci, const std::string& sampler_name, ResourceTag tags)
{
	return gpu_ctx->CreateTextureAtlas(name, tci, sampler_name, tags);
}

TextureAtlas* EngineContext::CreateTextureAtlas(const AtlasName& name, const AtlasName& existing_atlas_name, const std::string& sampler_name, ResourceTag tags)
{
	return gpu_ctx->CreateTextureAtlas(name, existing_atlas_name, sampler_name, tags);
}

static const char* DefaultTextureForRole(TextureSlotRole r)
{
	switch (r) {
	case TextureSlotRole::Albedo:   return "default_albedo";
	case TextureSlotRole::Normal:   return "default_normal";
	case TextureSlotRole::ORM:      return "default_orm";
	case TextureSlotRole::Emissive: return "default_emissive";
	default:                        return "NoTextureDummy";
	}
}

static SDL_PixelFormat PixelFormatForGpuFormat(SDL_GPUTextureFormat fmt)
{
	switch (fmt) {
	case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM:
	case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB:
		return SDL_PIXELFORMAT_BGRA32;
	case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM:
	case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB:
		return SDL_PIXELFORMAT_RGBA32;
	default:
		Log::Warn("EngineContext: no CPU pixel format mapping for GPU texture format {}, defaulting to BGRA32", (int)fmt);
		return SDL_PIXELFORMAT_BGRA32;
	}
}

TextureHandle* EngineContext::CreateTextureFromFile(const TextureName& name, const AtlasName& atlas_name, const char* path, ChannelConvention conv, ResourceTag tags) {
	TextureAtlas* atlas = texture_manager->GetTextureAtlas(atlas_name);
	if (!atlas) return nullptr;

	const SDL_PixelFormat format = PixelFormatForGpuFormat(atlas->tci.format);
	SDL_Surface* surface = texture_loader->LoadFromFile(path, format);
	if (!surface) {
		Log::Warn("EngineContext::CreateTextureFromFile failed to load '{}'", path);
		return nullptr;
	}

	// Сторону-степень-двойки ужимаем на 2P, чтобы след «контент + рамка» остался степенью двойки и
	// тайлился впритык. Условие обязано совпадать с условием рамки в _PlaceTask.
	const uint32_t P = atlas->padding;
	if (P > 0) {
		auto is_pot = [](uint32_t v) { return v && (v & (v - 1)) == 0; };
		const uint32_t w = safe_i_u32(surface->w), h = safe_i_u32(surface->h);
		const uint32_t shrink = 2 * P;
		const uint32_t nw = (is_pot(w) && w < atlas->tci.width  && w > shrink) ? w - shrink : w;
		const uint32_t nh = (is_pot(h) && h < atlas->tci.height && h > shrink) ? h - shrink : h;
		if (nw != w || nh != h) {
			if (SDL_Surface* scaled = SDL_ScaleSurface(surface, safe_u32t_i(nw), safe_u32t_i(nh), SDL_SCALEMODE_LINEAR)) {
				SDL_DestroySurface(surface);
				surface = scaled;
			} else {
				Log::Warn("EngineContext::CreateTextureFromFile: pot-fit scale failed for '{}': {}", path, SDL_GetError());
			}
		}
	}

	const uint32_t width = safe_i_u32(surface->w), height = safe_i_u32(surface->h);
	const UploadRegion pixels = texture_manager->SurfaceToPixels(surface, format);
	SDL_DestroySurface(surface);

	std::byte* bytes = texture_manager->UploadBytes(pixels);
	if (conv == ChannelConvention::SmoothnessInGreen) {
		for (size_t i = 1; i < pixels.size; i += 4)
			bytes[i] = std::byte{ static_cast<unsigned char>(255 - std::to_integer<int>(bytes[i])) };
	}
	else if (conv == ChannelConvention::DepthInAlpha) {
		for (size_t i = 3; i < pixels.size; i += 4)
			bytes[i] = std::byte{ static_cast<unsigned char>(255 - std::to_integer<int>(bytes[i])) };
	}

	TextureHandle* h = texture_manager->CreateTexture(name, texture_manager->AtlasIdOf(atlas_name), width, height, pixels, 1, tags);
	if (h) { h->source_path = path; h->conv = conv; batch_builder->SetDirtyBatches(true); }
	return h;
}

TextureHandle* EngineContext::CreateCubeMapTexture(const TextureName& name, const AtlasName& atlas_name, const char* path, ResourceTag tags) {
	TextureAtlas* atlas = texture_manager->GetTextureAtlas(atlas_name);
	if (!atlas) return nullptr;

	if (atlas->tci.type != SDL_GPU_TEXTURETYPE_CUBE
	 && atlas->tci.type != SDL_GPU_TEXTURETYPE_CUBE_ARRAY) {
		Log::Warn("EngineContext::CreateCubeMapTexture: atlas '{}' is not a cube map (texture_type={})", atlas_name, (int)atlas->tci.type);
		return nullptr;
	}
	if (atlas->tci.width != atlas->tci.height) {
		Log::Warn("EngineContext::CreateCubeMapTexture: cube atlas '{}' must be square ({}x{})", atlas_name, atlas->tci.width, atlas->tci.height);
		return nullptr;
	}
	if (atlas->tci.layer_count_or_depth < 6) {
		Log::Warn("EngineContext::CreateCubeMapTexture: cube atlas '{}' has {} layers, a cube needs 6", atlas_name, atlas->tci.layer_count_or_depth);
		return nullptr;
	}

	const SDL_PixelFormat format = PixelFormatForGpuFormat(atlas->tci.format);
	const uint32_t face_size = atlas->tci.width;
	const UploadRegion pixels = texture_manager->ReserveUpload(safe_u32((size_t)face_size * face_size * SDL_BYTESPERPIXEL(format) * 6));
	if (!texture_loader->LoadCubeMapFromFile(path, face_size, format, texture_manager->UploadBytes(pixels))) {
		texture_manager->ReleaseUpload(pixels);
		Log::Warn("EngineContext::CreateCubeMapTexture: failed to decode cube faces from '{}'", path);
		return nullptr;
	}

	TextureHandle* h = texture_manager->CreateTexture(name, texture_manager->AtlasIdOf(atlas_name), face_size, face_size, pixels, 6, tags);
	if (h) { h->source_path = path; batch_builder->SetDirtyBatches(true); }
	return h;
}

void EngineContext::UpsertTexture(const TextureName& name, const AtlasName& atlas_name, const std::string& path, ChannelConvention conv,
	const TextureName& old_name, bool cube)
{
	if (name.empty() || atlas_name.empty() || path.empty()) return;
	const TextureId edited = texture_manager->TextureIdOf(old_name);
	if (const TextureId taken = texture_manager->TextureIdOf(name); taken && taken != edited) {
		Log::Warn("UpsertTexture: '{}' is taken by another texture - refused", name);
		return;
	}
	const TextureHandle* prev = texture_manager->GetTextureHandle(edited);
	const ResourceTag keep = prev ? prev->tags : ResourceTag::None;
	const std::string created = prev ? kDraftName : name;
	const TextureHandle* handle = cube
		? CreateCubeMapTexture(created, atlas_name, path.c_str(), keep)
		: CreateTextureFromFile(created, atlas_name, path.c_str(), conv, keep);
	if (!handle) {
		Log::Warn("UpsertTexture '{}': not applied.", name);
		return;
	}
	if (prev) {
		texture_manager->MoveTexture(texture_manager->TextureIdOf(kDraftName), edited);
		texture_manager->RenameTexture(edited, name);
	}
	batch_builder->SetDirtyBatches(true);
}

void EngineContext::DeleteTexture(const TextureName& name)
{
	const TextureId id = texture_manager->TextureIdOf(name);
	if (!texture_manager->DeleteTextureHandle(id, NameSlot::Release)) return;
	texture_manager->ReleasePreview(id);   // реальное удаление → освободить превью-ячейку
	batch_builder->SetDirtyBatches(true);
}

Material* EngineContext::CreateMaterial(std::string name, std::initializer_list<std::pair<TextureSlotRole, std::vector<TextureName>>> textures, std::initializer_list<ShaderName> shaders, ResourceTag tags)
{
	std::vector<std::pair<TextureSlotRole, std::vector<TextureId>>> texture_ids;
	texture_ids.reserve(textures.size());
	for (const auto& [role, names] : textures) {
		std::vector<TextureId> ids;
		ids.reserve(names.size());
		for (const TextureName& tn : names)
			ids.push_back(texture_manager ? texture_manager->InternTexture(tn) : TextureId{});
		texture_ids.emplace_back(role, std::move(ids));
	}
	std::vector<ShaderName> shader_names(shaders.begin(), shaders.end());
	std::vector<ShaderProgramId> shader_ids;
	shader_ids.reserve(shader_names.size());
	for (const ShaderName& sn : shader_names) shader_ids.push_back(shader_manager->InternShaderProgram(sn));

	for (const auto& shader_name : shader_names) {
		const ShaderProgram* sp = shader_manager->GetShaderProgram(shader_name, true);
		if (!sp) {
			Log::Warn("EngineContext::Material '{}' references non existing shader program '{}'", name, shader_name);
			continue;
		}
		for (const auto& required_role : sp->required_slots) {
			bool found = false;
			for (const auto& [role, tex_ids] : texture_ids)
				if (role == required_role) { found = true; break; }
			if (!found)
				Log::Warn("Material '{}': missing texture for required slot {}", name, static_cast<int>(required_role));
		}
	}
	Material* m = material_manager->CreateMaterial(std::move(name), std::move(texture_ids), std::move(shader_ids), tags);
	material_manager->CollectSamplerUsage(m, texture_manager);
	if (m) batch_builder->SetDirtyBatches(true);
	return m;
}

void EngineContext::SetMaterialParamsType(const MaterialName& material, const ShaderName& shader, const std::string& params_type)
{
	if (!material_manager->GetMaterial(material)) return;
	const ParamsSpec* spec = params_type.empty() ? nullptr : ParamsSpecRegistry::Materials().ByName(params_type);
	if (!params_type.empty() && !spec) {
		Log::Warn("SetMaterialParamsType: params type '{}' is not registered, material '{}' shader '{}' unchanged",
			params_type, material, shader);
		return;
	}
	if (material_manager->SetParamsType(material_manager->MaterialIdOf(material), shader_manager->ShaderProgramIdOf(shader), spec))
		batch_builder->SetDirtyBatches(true);
}

// UVL текстуры запечён в батче — правки id мало, нужна ПЕРЕСБОРКА.
void EngineContext::SetMaterialTexture(const MaterialName& material, TextureSlotRole role, uint32_t variant, const TextureName& texture)
{
	const Material* m = material_manager->GetMaterial(material);
	if (!m || !material_manager->SetTexture(material_manager->MaterialIdOf(material), role, variant, texture_manager->InternTexture(texture))) return;
	material_manager->CollectSamplerUsage(m, texture_manager);
	batch_builder->SetDirtyBatches(true);
}

void EngineContext::AddMaterialTextureVariant(const MaterialName& material, TextureSlotRole role)
{
	const Material* m = material_manager->GetMaterial(material);
	if (!m || !material_manager->AddTextureVariant(material_manager->MaterialIdOf(material), role)) return;
	material_manager->CollectSamplerUsage(m, texture_manager);
	batch_builder->SetDirtyBatches(true);
}

void EngineContext::RemoveMaterialTextureVariant(const MaterialName& material, TextureSlotRole role, uint32_t variant)
{
	if (!material_manager->GetMaterial(material)) return;
	if (material_manager->RemoveTextureVariant(material_manager->MaterialIdOf(material), role, variant))
		batch_builder->SetDirtyBatches(true);
}

void EngineContext::AddMaterialShader(const MaterialName& material, const ShaderName& shader)
{
	const Material* m = material_manager->GetMaterial(material);
	if (!m) return;
	std::vector<std::pair<TextureSlotRole, TextureId>> role_textures;
	if (const ShaderProgram* sp = shader_manager->GetShaderProgram(shader))
		for (TextureSlotRole role : sp->required_slots)
			role_textures.emplace_back(role, texture_manager->InternTexture(DefaultTextureForRole(role)));
	if (!material_manager->AddShader(material_manager->MaterialIdOf(material), shader_manager->InternShaderProgram(shader), role_textures)) return;
	material_manager->CollectSamplerUsage(m, texture_manager);
	batch_builder->SetDirtyBatches(true);
}

void EngineContext::RemoveMaterialShader(const MaterialName& material, const ShaderName& shader)
{
	if (!material_manager->GetMaterial(material)) return;
	if (material_manager->RemoveShader(material_manager->MaterialIdOf(material), shader_manager->ShaderProgramIdOf(shader)))
		batch_builder->SetDirtyBatches(true);
}

void EngineContext::RenameMaterial(const MaterialName& old_name, const MaterialName& new_name)
{
	if (material_manager->RenameMaterial(material_manager->MaterialIdOf(old_name), new_name))
		batch_builder->SetDirtyBatches(true);
}

void EngineContext::SetEntityTextureVariant(Entity e, uint32_t mat_index, TextureSlotRole role, uint32_t variant)
{
	SceneData* scene = object_manager ? object_manager->GetActiveScene() : nullptr;
	if (!scene || !object_manager->Has<Renderable>(scene, e)) return;
	SoAElement<Renderable> r = object_manager->GetComponent<Renderable>(scene, e);
	auto& mats = r.container().materials[r.i()];
	if (mat_index >= mats.size()) return;

	auto& st = mats[mat_index].states;
	auto it = std::find_if(st.begin(), st.end(), [role](const auto& p) { return p.first == role; });
	if (variant == 0) { if (it != st.end()) st.erase(it); }
	else if (it != st.end()) it->second = variant;
	else st.emplace_back(role, variant);
}

void EngineContext::ChangeModel(Entity e, const ModelName& model_name)
{
	SceneData* scene = object_manager ? object_manager->GetActiveScene() : nullptr;
	if (!scene || !object_manager->Has<Renderable>(scene, e)) return;
	SoAElement<Renderable> r = object_manager->GetComponent<Renderable>(scene, e);
	Renderable& rc = r.container();
	const size_t i = r.i();

	rc.model[i] = model_manager->InternModel(model_name);
	FitRenderableParts(rc, i);
	draw_population->MarkDirty();
}

void EngineContext::ChangeMaterial(Entity e, const MaterialName& material_name, uint32_t mat_index, uint32_t lod)
{
	SceneData* scene = object_manager ? object_manager->GetActiveScene() : nullptr;
	if (!scene || lod >= MAX_MODEL_LODS || !object_manager->Has<Renderable>(scene, e)) return;
	SoAElement<Renderable> r = object_manager->GetComponent<Renderable>(scene, e);
	auto& mats = r.container().materials[r.i()];
	if (mat_index >= mats.size()) return;

	mats[mat_index].per_lod[lod] = material_manager->InternMaterial(material_name);
	if (lod == 0) mats[mat_index].states.clear();
	r.container().recipe[r.i()] = RecipeId{};

	draw_population->MarkDirty();
}

void EngineContext::FitRenderableParts(Renderable& r, size_t row) const
{
	std::vector<MaterialSlot>& parts = r.materials[row];
	std::array<std::vector<bool>, MAX_MODEL_LODS> used;
	std::array<bool, MAX_MODEL_LODS> known{};
	const ModelData* root = model_manager->GetModel(r.model[row], true);
	const bool chain_known = root && (!root->lod_chain || model_manager->GetLodChain(root->lod_chain));
	const uint32_t levels = std::min(model_manager->LevelCount(r.model[row]), MAX_MODEL_LODS);
	size_t count = 0;
	for (uint32_t L = 0; L < MAX_MODEL_LODS; ++L) {
		if (L >= levels) { known[L] = chain_known; continue; }
		const ModelData* m = model_manager->GetModel(model_manager->LevelModel(r.model[row], L), true);
		if (!m) continue;
		known[L] = true;
		for (const SubMeshData& sm : m->submeshes) {
			if (used[L].size() <= sm.material_index) used[L].resize(sm.material_index + 1, false);
			used[L][sm.material_index] = true;
		}
		count = std::max(count, used[L].size());
	}
	if (!std::ranges::all_of(known, [](bool level_known) { return level_known; })) count = std::max(count, parts.size());
	parts.resize(count);
	for (size_t k = 0; k < count; ++k)
		for (uint32_t L = 0; L < MAX_MODEL_LODS; ++L)
			if (known[L] && (k >= used[L].size() || !used[L][k])) parts[k].per_lod[L] = MaterialId{};
	r.recipe[row] = RecipeId{};
}

FontData* EngineContext::CreateFont(const std::string& name, const char* path, float px, bool sdf)
{
	if (!font_manager) { Log::Warn("EngineContext::CreateFont: font_manager not set"); return nullptr; }
	return font_manager->CreateFont(texture_manager, name, path, px, sdf);
}

GeometryPool* EngineContext::CreateGeometryPool(const std::string& name, const GeometryPool::Layout& layout)
{
	return model_manager->CreateGeometryPool(gpu_ctx->GetBufferManager(), name, layout);
}

ModelData* EngineContext::CreateModel(const ModelName& name, const char* model_path, const char* index_path, AnchorShift anchor,
	ResourceTag tags, const std::string& pool_name)
{
	ModelData* model = model_manager->CreateModel(name, model_path, index_path, anchor, pool_name, tags);
	if (model) batch_builder->SetDirtyBatches(true);
	return model;
}

ModelData* EngineContext::CreateModel(const ModelName& name, std::type_index vertex_type, ModelGeneratorFn generator,
	AnchorShift anchor, ResourceTag tags, const std::string& pool_name)
{
	ModelData* model = model_manager->CreateModel(name, vertex_type, std::move(generator), anchor, pool_name, tags);
	if (model) batch_builder->SetDirtyBatches(true);
	return model;
}

bool EngineContext::DeleteModel(const ModelName& name, NameSlot slot)
{
	const bool deleted = model_manager->DeleteModel(model_manager->ModelIdOf(name), slot);
	if (deleted) batch_builder->SetDirtyBatches(true);
	return deleted;
}

static std::vector<LodLevel> LevelsByName(ModelManager* mm, const std::vector<std::pair<ModelName, float>>& levels)
{
	std::vector<LodLevel> out;
	out.reserve(levels.size());
	for (const auto& [model, switch_px] : levels) out.push_back({ mm->InternModel(model), switch_px });
	return out;
}

static auto ModelsOfChain(const ModelManager* mm, LodChainId chain)
{
	return [mm, chain](ModelId model) {
		const ModelData* m = mm->GetModel(model, true);
		return m && m->lod_chain == chain;
	};
}

const LodChain* EngineContext::CreateLodChain(const LodChainName& name, const std::vector<std::pair<ModelName, float>>& levels,
	ResourceTag tags)
{
	const bool existed = static_cast<bool>(model_manager->LodChainIdOf(name));
	const LodChain* chain = model_manager->CreateLodChain(name, LevelsByName(model_manager, levels), tags);
	if (chain && !existed) {
		FitRenderablesOfModels(ModelsOfChain(model_manager, model_manager->LodChainIdOf(name)));
		batch_builder->SetDirtyBatches(true);
	}
	return chain;
}

void EngineContext::UpsertLodChain(const LodChainName& name, const std::vector<std::pair<ModelName, float>>& levels,
	const LodChainName& old_name)
{
	if (name.empty()) return;
	const LodChainId edited = model_manager->LodChainIdOf(old_name);
	if (const LodChainId taken = model_manager->LodChainIdOf(name); taken && taken != edited) {
		Log::Warn("UpsertLodChain: '{}' is taken by another LOD chain - refused", name);
		return;
	}
	if (!edited) {
		CreateLodChain(name, levels);
		return;
	}
	if (!model_manager->SetLodChainLevels(edited, LevelsByName(model_manager, levels))) return;
	model_manager->RenameLodChain(edited, name);
	FitRenderablesOfModels(ModelsOfChain(model_manager, edited));
	batch_builder->SetDirtyBatches(true);
}

void EngineContext::DeleteLodChain(const LodChainName& name)
{
	const LodChainId id = model_manager->LodChainIdOf(name);
	if (!id) return;
	std::vector<ModelId> users;
	const ModelRegistry& models = model_manager->Models();
	for (int32_t i = 0; i < models.Count(); ++i)
		if (const ModelData* m = models.At(i).object.get(); m && m->lod_chain == id) users.push_back(ModelId{ i });
	for (ModelId model : users) model_manager->SetModelLodChain(model, LodChainId{});
	model_manager->DeleteLodChain(id, NameSlot::Release);

	FitRenderablesOfModels([&users](ModelId model) { return std::ranges::find(users, model) != users.end(); });
	batch_builder->SetDirtyBatches(true);
}

void EngineContext::SetModelLodChain(const ModelName& model, const LodChainName& chain)
{
	const ModelId id = model_manager->ModelIdOf(model);
	if (!model_manager->SetModelLodChain(id, chain.empty() ? LodChainId{} : model_manager->InternLodChain(chain))) {
		Log::Warn("SetModelLodChain: model '{}' not found - LOD chain not set.", model);
		return;
	}
	FitRenderablesOfModels([id](ModelId m) { return m == id; });
	batch_builder->SetDirtyBatches(true);
}

void EngineContext::FitRenderablesOfModels(const std::function<bool(ModelId)>& model_affected)
{
	object_manager->ForEachArchetype<Renderable>(object_manager->GetActiveScene(), [this, &model_affected](ComponentArray<Renderable>* arr) {
		for (size_t i = 0; i < arr->data.size(); ++i)
			if (model_affected(arr->data.model[i])) FitRenderableParts(arr->data, i);
	});
}

void EngineContext::DeleteEntity(const SceneName& scene_name, Entity e)
{
	SceneData* target_scene = object_manager->GetScene(scene_name);
	if (!target_scene) return;

	if (target_scene == object_manager->GetActiveScene()) {
		auto drawn = [&](auto& self, Entity x) -> bool {
			if (object_manager->Has<Renderable>(target_scene, x)) return true;
			auto it = target_scene->children.find(x);
			return it != target_scene->children.end()
				&& std::ranges::any_of(it->second, [&](Entity child) { return self(self, child); });
		};
		if (drawn(drawn, e)) draw_population->MarkDirty();
	}
	object_manager->DeleteEntity(target_scene, e);
}

void EngineContext::HideEntity(const SceneName& scene_name, Entity e, bool visible)
{
	SceneData* target_scene = object_manager->GetScene(scene_name);
	if (!target_scene) return;

	if (!object_manager->Has<Renderable>(target_scene, e)) return;
	SoAElement<Renderable> r = object_manager->GetComponent<Renderable>(target_scene, e);
	uint8_t& flag = r.container().visible[r.i()];
	if ((flag != 0) == visible) return;

	flag = visible ? 1 : 0;

	if (target_scene == object_manager->GetActiveScene()) draw_population->MarkDirty();
}

void EngineContext::RegisterSceneGenerator(const SceneName& scene_name, SceneGenerator generator)
{
	SceneData* scene = object_manager->GetScene(scene_name, true);
	if (!scene) { Log::Warn("RegisterSceneGenerator: scene '{}' not found (CreateScene first)", scene_name); return; }
	scene->generators.push_back(std::move(generator));
}

void EngineContext::RegisterSceneDestructor(const SceneName& scene_name, SceneDestructor destructor)
{
	SceneData* scene = object_manager->GetScene(scene_name, true);
	if (!scene) { Log::Warn("RegisterSceneDestructor: scene '{}' not found (CreateScene first)", scene_name); return; }
	scene->destructors.push_back(std::move(destructor));
}

bool EngineContext::WantCaptureMouse() const
{
	const InputSnapshot& input = input_manager->GetSDL_Input();
	return UI_ImGui::WantCaptureMouse() || ui_manager->WantCaptureMouse(input.mouse_x, input.mouse_y);
}

bool EngineContext::WantCaptureKeyboard() const
{
	return UI_ImGui::WantCaptureKeyboard() || ui_manager->WantCaptureKeyboard();
}

void EngineContext::SaveScene(const SceneName& scene_name, const std::string& scenes_root, const std::string& slot)
{
	if (engine) engine->SaveScene(scene_name, scenes_root, slot);
	else Log::Warn("SaveScene: engine back-pointer not set");
}

void EngineContext::LoadScene(const SceneName& scene_name, const std::string& scenes_root, const std::string& slot)
{
	if (engine) engine->LoadScene(scene_name, scenes_root, slot);
	else Log::Warn("LoadScene: engine back-pointer not set");
}

void EngineContext::LoadUI()
{
	if (engine) engine->LoadUI();
	else Log::Warn("LoadUI: engine back-pointer not set");
}

void EngineContext::SaveUI()
{
	if (engine) engine->SaveUI();
	else Log::Warn("SaveUI: engine back-pointer not set");
}

float EngineContext::GetWindowWidth() const
{
	return engine ? engine->GetWindowWidth() : 0.0f;
}

float EngineContext::GetWindowHeight() const
{
	return engine ? engine->GetWindowHeight() : 0.0f;
}

void EngineContext::ExecuteSceneGenerators()
{
	auto scene = object_manager->GetActiveScene();
	if (!scene) return;
	for (auto& g : scene->generators)
		if (g) g();

	batch_builder->SetDirtyBatches(true);
}

void EngineContext::ExecuteSceneDestructors()
{
	auto scene = object_manager->GetActiveScene();
	if (!scene) return;
	for (auto d = scene->destructors.rbegin(); d != scene->destructors.rend(); ++d)
		if (*d) (*d)();

	batch_builder->SetDirtyBatches(true);
}

void EngineContext::CreateGraphicsPipelines() { gpu_ctx->CreateGraphicsPipelines(); }
void EngineContext::CreateComputePipelines()  { gpu_ctx->CreateComputePipelines(); }

void EngineContext::RequestUploads()
{
	const AtlasRegistry& atlases = texture_manager->Atlases();
	for (int32_t i = 0; i < atlases.Count(); ++i)
		if (const TextureAtlas* atlas = atlases.At(i).object.get(); atlas && atlas->texture_binding.texture)
			texture_manager->RequestAtlasUploads(atlas);

	const BufferManager* bm = GetBufferManager();
	const uint8_t frame = bm->logic_index.load();
	auto has_body = [bm, frame](BufferId id) { return bm->_GetGPUBufferForFrame(bm->GetBufferData(id), frame) != nullptr; };
	for (const auto& [name, pool] : model_manager->GetPools())
		if (has_body(pool->IndexBuffer())
		 && std::ranges::all_of(pool->Streams(), [&](const GeometryPool::Stream& s) { return has_body(s.buffer); }))
			model_manager->RequestPoolUploads(pool.get());
}

// tags ставятся здесь, после создания: промах Get*Shader законен — компиляция могла не пройти.
const FragmentShaderData* EngineContext::CreateFragmentShader(const std::string& name, const char* path, ResourceTag tags, const ShaderDefines& defines) {
	return gpu_ctx->CreateFragmentShader(name, path, tags, defines);
}

const VertexShaderData* EngineContext::CreateVertexShader(const std::string& name, const char* hlsl_path, const std::string& pool_name,
	std::initializer_list<VertexFieldName> fields, ResourceTag tags, const ShaderDefines& defines) {
	const std::string pool = model_manager->PoolNameOrDefault(pool_name);
	return gpu_ctx->CreateVertexShader(name, hlsl_path, pool, model_manager->GetPool(pool), fields, tags, defines);
}

const VertexShaderData* EngineContext::CreateVertexShaderFromSPV(const std::string& name, const char* spv_path, const std::string& pool_name,
	std::initializer_list<VertexFieldName> fields, std::initializer_list<std::string> pushes, ResourceTag tags) {
	const std::string pool = model_manager->PoolNameOrDefault(pool_name);
	return gpu_ctx->CreateVertexShaderFromSPV(name, spv_path, pool, model_manager->GetPool(pool), fields, pushes, tags);
}

const FragmentShaderData* EngineContext::CreateFragmentShaderFromSPV(const std::string& name, const char* spv_path, std::initializer_list<std::string> pushes, ResourceTag tags) {
	return gpu_ctx->CreateFragmentShaderFromSPV(name, spv_path, pushes, tags);
}

const ComputeShaderData* EngineContext::CreateComputeShaderFromSPV(const std::string& name, const char* spv_path, std::initializer_list<std::string> pushes, ResourceTag tags) {
	return gpu_ctx->CreateComputeShaderFromSPV(name, spv_path, pushes, tags);
}

ShaderProgram* EngineContext::CreateShaderProgram(const std::string& name, const ShaderProgramDescription& spd, const RenderPassName& associated_pass_name,
	const std::string& vs_name, std::initializer_list<BufferDataName> vertex_shader_buffers,
	const std::string& fs_name, std::initializer_list<BufferDataName> fragment_shader_buffers,
	std::initializer_list<TextureSlotRole> texture_slots, ResourceTag tags) {
	ShaderProgram* sp = gpu_ctx->CreateShaderProgram(name, spd, associated_pass_name, vs_name, vertex_shader_buffers, fs_name, fragment_shader_buffers, texture_slots, tags);
	if (sp) batch_builder->SetDirtyBatches(true);
	return sp;
}

const ComputeShaderData* EngineContext::CreateComputeShader(const std::string& name, const char* hlsl_path, ResourceTag tags, const ShaderDefines& defines) {
	return gpu_ctx->CreateComputeShader(name, hlsl_path, tags, defines);
}

ComputeShaderProgram* EngineContext::CreateComputeShaderProgram(const std::string& name, const std::string& cs_name,
	std::initializer_list<BufferDataName> rw_storage_buffers,
	std::initializer_list<BufferDataName> ro_storage_buffers,
	std::initializer_list<ComputeRWTextureBindingParametr> rw_storage_textures,
	std::initializer_list<AtlasName> ro_storage_textures,
	std::initializer_list<AtlasName> texture_samplers,
	const ComputePassName& associated_compute_pass, ResourceTag tags)
{
	ComputeShaderProgram* csp = gpu_ctx->CreateComputeShaderProgram(name, cs_name, rw_storage_buffers, ro_storage_buffers, rw_storage_textures, ro_storage_textures, texture_samplers, associated_compute_pass, tags);
	if (csp) batch_builder->SetDirtyComputeBatches(true);
	return csp;
}

void EngineContext::RecreateShaderProgram(const ShaderName& old_name, const ShaderName& new_name, const std::string& vs_name, const std::string& fs_name,
	const RenderPassName& pass_name, const ShaderProgramDescription& spd,
	std::vector<BufferDataName> vs_buffers, std::vector<BufferDataName> fs_buffers, std::vector<TextureSlotRole> slots)
{
	const ShaderProgramId old_id = shader_manager->ShaderProgramIdOf(old_name);
	const ShaderProgram* old = shader_manager->GetShaderProgram(old_id);   // nullptr = создание с нуля

	const std::string& final_name = old && new_name.empty() ? old_name : new_name;
	if (final_name.empty()) return;
	if (const ShaderProgramId taken = shader_manager->ShaderProgramIdOf(final_name); taken && taken != old_id) {
		Log::Warn("RecreateShader: '{}' is taken by another program - refused.", final_name);
		return;
	}

	PassManager* pm = GetPassManager();
	const RenderPassName pass = !pm->RenderPassIdOf(pass_name) && old ? pm->RenderPassNameOf(old->render_pass_id) : pass_name;
	const std::string vs = !vs_name.empty() ? vs_name : (old ? shader_manager->VertexShaders().NameOf(old->vs_id) : std::string());
	const std::string fs = !fs_name.empty() ? fs_name : (old ? shader_manager->FragmentShaders().NameOf(old->fs_id) : std::string());

	const ResourceTag keep = old ? old->tags : ResourceTag::None;
	if (!shader_manager->CreateShaderProgram(old ? kDraftName : final_name, spd, pass, vs, std::move(vs_buffers), fs, std::move(fs_buffers), slots,
		GetBufferManager(), pm, keep)) {
		Log::Warn("RecreateShader '{}': not applied.", final_name);
		return;
	}
	if (old) {
		shader_manager->MoveShaderProgram(shader_manager->ShaderProgramIdOf(kDraftName), old_id);
		shader_manager->RenameShaderProgram(old_id, final_name);
	}
	gpu_ctx->SetDirtyGraphicsPipelines(true);
	batch_builder->SetDirtyBatches(true);
}

void EngineContext::DeleteShaderProgram(const ShaderName& name)
{
	if (shader_manager->DeleteShaderProgram(shader_manager->ShaderProgramIdOf(name), NameSlot::Release))
		batch_builder->SetDirtyBatches(true);
}

void EngineContext::UpsertVertexShader(const std::string& name, const std::string& path, const std::string& old_name, const std::string& pool_name,
	const std::vector<VertexFieldName>& fields, const ShaderDefines& defines)
{
	if (name.empty() || path.empty()) return;
	const VertexShaderId edited = shader_manager->VertexShaders().Find(old_name);
	if (const VertexShaderId taken = shader_manager->VertexShaders().Find(name); taken && taken != edited) {
		Log::Warn("UpsertVertexShader: '{}' is taken by another shader - refused", name);
		return;
	}
	const VertexShaderData* prev = shader_manager->GetVertexShader(edited);
	const ResourceTag keep = prev ? prev->tags : ResourceTag::None;
	const std::string pool = model_manager->PoolNameOrDefault(pool_name);
	if (!shader_manager->CreateVertexShader(prev ? kDraftName : name, path.c_str(), pool, model_manager->GetPool(pool), fields, keep, defines)
		|| (prev && !shader_manager->MoveVertexShader(shader_manager->VertexShaders().Find(kDraftName), edited, GetPassManager()))) {
		Log::Warn("UpsertVertexShader '{}': not applied.", name);
		return;
	}
	shader_manager->RenameVertexShader(edited, name);
	gpu_ctx->SetDirtyGraphicsPipelines(true);
	batch_builder->SetDirtyBatches(true);
}

void EngineContext::UpsertFragmentShader(const std::string& name, const std::string& path, const std::string& old_name, const ShaderDefines& defines)
{
	if (name.empty() || path.empty()) return;
	const FragmentShaderId edited = shader_manager->FragmentShaders().Find(old_name);
	if (const FragmentShaderId taken = shader_manager->FragmentShaders().Find(name); taken && taken != edited) {
		Log::Warn("UpsertFragmentShader: '{}' is taken by another shader - refused", name);
		return;
	}
	const FragmentShaderData* prev = shader_manager->GetFragmentShader(edited);
	const ResourceTag keep = prev ? prev->tags : ResourceTag::None;
	if (!shader_manager->CreateFragmentShader(prev ? kDraftName : name, path.c_str(), keep, defines)
		|| (prev && !shader_manager->MoveFragmentShader(shader_manager->FragmentShaders().Find(kDraftName), edited, GetPassManager()))) {
		Log::Warn("UpsertFragmentShader '{}': not applied.", name);
		return;
	}
	shader_manager->RenameFragmentShader(edited, name);
	gpu_ctx->SetDirtyGraphicsPipelines(true);
	batch_builder->SetDirtyBatches(true);
}

void EngineContext::UpsertComputeShader(const std::string& name, const std::string& path, const std::string& old_name, const ShaderDefines& defines)
{
	if (name.empty() || path.empty()) return;
	const ComputeShaderId edited = shader_manager->ComputeShaders().Find(old_name);
	if (const ComputeShaderId taken = shader_manager->ComputeShaders().Find(name); taken && taken != edited) {
		Log::Warn("UpsertComputeShader: '{}' is taken by another shader - refused", name);
		return;
	}
	const ComputeShaderData* prev = shader_manager->GetComputeShader(edited);
	const ResourceTag keep = prev ? prev->tags : ResourceTag::None;
	if (!shader_manager->CreateComputeShader(prev ? kDraftName : name, path.c_str(), keep, defines)
		|| (prev && !shader_manager->MoveComputeShader(shader_manager->ComputeShaders().Find(kDraftName), edited))) {
		Log::Warn("UpsertComputeShader '{}': not applied.", name);
		return;
	}
	shader_manager->RenameComputeShader(edited, name);
	gpu_ctx->SetDirtyComputePipelines(true);
	batch_builder->SetDirtyComputeBatches(true);
}

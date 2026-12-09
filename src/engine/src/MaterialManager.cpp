#include "PCH.h"
#include "MaterialManager.h"
#include "TextureData.h"
#include "TextureManager.h"
#include "ShaderManager.h"

MaterialManager::MaterialManager()
{
}

Material* MaterialManager::CreateMaterial(std::string name, std::vector<std::pair<TextureSlotRole, std::vector<TextureId>>> textures, std::vector<ShaderProgramId> shaders, ResourceTag tags)
{
	const MaterialId id = materials.Intern(name);
	if (!id) {
		Log::Warn("CreateMaterial: empty name - material NOT created.");
		return nullptr;
	}
	if (Material* existing = materials.Get(id)) {
		Log::Warn("Material '{}' already exists.", name);
		return existing;
	}

	auto data = std::make_unique<Material>();
	data->tags = tags;
	data->shader_programs.reserve(shaders.size());
	for (ShaderProgramId sp_id : shaders) data->shader_programs.push_back(SpBinding{ sp_id, nullptr, {} });
	for (auto& [role, tex_ids] : textures) {
		data->textures[role] = std::move(tex_ids);
	}
	Material* ptr = data.get();
	materials.Put(id, std::move(data));
	return ptr;
}

size_t MaterialManager::ClearSceneMaterials()
{
	size_t removed = 0;
	for (int32_t i = 0; i < materials.Count(); ++i) {
		const Material* m = materials.At(i).object.get();
		if (m && !HasTag(m->tags, ResourceTag::CodeOwned)) removed += materials.Drop(MaterialId{ i }) ? 1 : 0;
	}
	return removed;
}

size_t MaterialManager::LoadSceneMaterials(const std::vector<SceneMaterialEntry>& entries, TextureManager* tm, ShaderManager* sm)
{
	size_t n = 0;
	for (const SceneMaterialEntry& e : entries) {
		if (e.name.empty()) continue;
		Material* m = materials.Get(materials.Find(e.name));
		if (m && HasTag(m->tags, ResourceTag::CodeOwned)) {
			Log::Warn("LoadSceneMaterials: '{}' is code-owned - entry skipped", e.name);
			continue;
		}
		if (!m) m = CreateMaterial(e.name, {}, {});
		if (!m) continue;
		m->textures.clear();
		for (const auto& [role, tex_names] : e.textures) {
			std::vector<TextureId>& ids = m->textures[role];
			ids.reserve(tex_names.size());
			for (const TextureName& tn : tex_names) ids.push_back(tm ? tm->InternTexture(tn) : TextureId{});
		}
		m->shader_programs.clear();
		m->shader_programs.reserve(e.shaders.size());
		for (const SceneShaderEntry& se : e.shaders) {
			SpBinding b;
			b.sp = sm ? sm->InternShaderProgram(se.name) : ShaderProgramId{};
			b.params_type = se.params_type;
			if (!se.params.empty()) b.params = std::make_shared<std::vector<uint8_t>>(se.params);
			m->shader_programs.push_back(std::move(b));
		}
		m->tags = ResourceTag::None;
		++n;
	}
	return n;
}

void MaterialManager::CollectSamplerUsage(const Material* m, TextureManager* tm, const std::string& material_name)
{
	if (!m || !tm) return;
	for (const auto& [role, tex_ids] : m->textures)
	for (TextureId tex_id : tex_ids) {
		const TextureHandle* h = tm->GetTextureHandle(tex_id);
		if (!h) continue;
		TextureAtlas* atlas = h->atlas;
		if (!atlas) continue;

		// Забейканный атлас без SAMPLER уже не исправить, и бинд убьёт процесс ассертом SDL, не
		// назвав ресурса. Проверка стоит ДО доливки флага ниже — иначе ей нечего было бы ловить.
		if (atlas->texture_binding.texture && !(atlas->tci.usage & SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
			SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
				"USAGE VIOLATION: atlas '%s' is sampled by material '%s' (slot %d, texture '%s') "
				"but its GPU texture was ALREADY CREATED without SDL_GPU_TEXTUREUSAGE_SAMPLER - "
				"usage can no longer change, the bind WILL abort. "
				"Declare SAMPLER at atlas creation (use a material-atlas preset).",
				tm->AtlasNameOf(atlas).c_str(),
				material_name.empty() ? "<unnamed>" : material_name.c_str(),
				static_cast<int>(role), tm->TextureNameOf(tex_id).c_str());
		}

		atlas->tci.usage |= SDL_GPU_TEXTUREUSAGE_SAMPLER;
	}
}

const Material* MaterialManager::GetMaterial(const std::string& name, bool no_log) const
{
	const Material* m = materials.Get(materials.Find(name));
	if (!m && !no_log) Log::Warn("Material '{}' not found.", name);
	return m;
}

bool MaterialManager::SetTexture(MaterialId id, TextureSlotRole role, uint32_t variant, TextureId texture)
{
	Material* m = materials.Get(id);
	if (!m) return false;
	std::vector<TextureId>& variants = m->textures[role];
	// Вне диапазона — тихо мимо: список успели укоротить между кадром UI и исполнением.
	if (variants.empty()) variants.push_back(texture);
	else if (variant < variants.size()) variants[variant] = texture;
	else return false;
	return true;
}

// Потолок MAX_UVL_BLOCKS не здесь: он на пару (материал, sp), и считает его BatchBuilder.
bool MaterialManager::AddTextureVariant(MaterialId id, TextureSlotRole role)
{
	Material* m = materials.Get(id);
	if (!m) return false;
	std::vector<TextureId>& variants = m->textures[role];
	variants.push_back(variants.empty() ? TextureId{} : variants[0]);
	return true;
}

// Ноль — ДЕФОЛТ слота, его не убрать («убрать текстуру у слота» — другая операция, её тут нет).
// Протухшие номера на сущностях не подрезаем: кламп v >= count в шейдере вернёт дефолт.
bool MaterialManager::RemoveTextureVariant(MaterialId id, TextureSlotRole role, uint32_t variant)
{
	Material* m = materials.Get(id);
	if (!m) return false;
	auto it = m->textures.find(role);
	if (it == m->textures.end() || variant == 0 || variant >= it->second.size()) return false;
	it->second.erase(it->second.begin() + variant);
	return true;
}

bool MaterialManager::AddShader(MaterialId id, ShaderProgramId sp, const std::vector<std::pair<TextureSlotRole, TextureId>>& role_textures)
{
	Material* m = materials.Get(id);
	if (!m || m->FindBinding(sp)) return false;
	// params пустые: раскладку cbuffer движок не выводит — тип выбирают в инспекторе.
	m->shader_programs.push_back(SpBinding{ sp, nullptr, {} });
	for (const auto& [role, texture] : role_textures)
		if (!m->textures.count(role)) m->textures[role] = { texture };
	return true;
}

// Leftover-роли в textures не чистим — безвредны, просто не используются.
bool MaterialManager::RemoveShader(MaterialId id, ShaderProgramId sp)
{
	Material* m = materials.Get(id);
	if (!m) return false;
	auto& sps = m->shader_programs;
	for (size_t i = 0; i < sps.size(); ++i) if (sps[i].sp == sp) {
		sps.erase(sps.begin() + i);
		return true;
	}
	return false;
}

bool MaterialManager::SetParamsType(MaterialId id, ShaderProgramId sp, const ParamsSpec* spec)
{
	Material* m = materials.Get(id);
	SpBinding* b = m ? m->FindBinding(sp) : nullptr;
	if (!b) return false;
	if (spec) ApplyMaterialParamsSpec(b, *spec);
	else ClearMaterialParams(b);
	return true;
}

MaterialManager::~MaterialManager()
{
}

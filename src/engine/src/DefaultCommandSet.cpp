#include "PCH.h"
#include "BaseComponents.h"
#include "DefaultCommandSet.h"
#include "InputManager.h"
#include "InputCommands.h"
#include "EngineContext.h"
#include "MaterialParams.h"
#include "PositionStructure.h"
#include "MaterialManager.h"
#include "ShaderManager.h"
#include "TextureManager.h"
#include "ModelManager.h"
#include "PipeManager.h"
#include "PassManager.h"
#include "UI_Manager.h"

using namespace ShaderBase;

// Имя, под которым строится замена, пока прежний ресурс жив. С управляющим символом: поле ввода
// редактора такой не принимает, и ресурс с этим именем завести нельзя.
static constexpr const char* kDraftName = "\x01" "draft";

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

void DefaultCommandSet::SetEntityCommands(InputManager& im)
{
	im.RegisterCommand(CommandId::DeleteEntity,
		[](EngineContext* ctx, const void* data)
		{
			Entity e = static_cast<Entity>(reinterpret_cast<uintptr_t>(data));
			ctx->DeleteEntity(ctx->GetObjectManager()->GetActiveSceneName(), e);
		});

	cmd::Register<CommandId::HideEntity>(im,
		[](EngineContext* ctx, const FieldEditCmd& c)
		{
			ctx->HideEntity(ctx->GetObjectManager()->GetActiveSceneName(), c.entity, c.num != 0.0);
		});

	cmd::Register<CommandId::SetEntityModel>(im,
		[](EngineContext* ctx, const EntityModelCmd& c)
		{
			ctx->ChangeModel(c.entity, c.model);
		});

	cmd::Register<CommandId::SetEntityMaterial>(im,
		[](EngineContext* ctx, const EntityMaterialCmd& c)
		{
			ctx->ChangeMaterial(c.entity, c.material, c.mat_index, c.lod);
		});


	cmd::Register<CommandId::SetTransform>(im,
		[](EngineContext* ctx, const SetTransformCmd& c)
		{
			ObjectManager* om = ctx->GetObjectManager();
			SceneData* scene = om->GetActiveScene();
			// Сущность могла быть удалена между push и исполнением — Has это отсекает.
			if (scene && om->Has<Positions>(scene, c.entity))
			{
				SoAElement<Positions> el = om->GetComponent<Positions>(scene, c.entity);
				Positions& P = el.container();
				const size_t i = el.i();
				const float* m = c.matrix;   // ImGuizmo даёт column-major: m[col*4 + row]
				P.scale_x[i] = m[0];  P.rot_xy[i]  = m[1];  P.rot_xz[i]  = m[2];  P.last_row_x[i] = m[3];
				P.rot_yx[i]  = m[4];  P.scale_y[i] = m[5];  P.rot_yz[i]  = m[6];  P.last_row_y[i] = m[7];
				P.rot_zx[i]  = m[8];  P.rot_zy[i]  = m[9];  P.scale_z[i] = m[10]; P.last_row_z[i] = m[11];
				P.x[i]       = m[12]; P.y[i]       = m[13]; P.z[i]       = m[14]; P.last_row_w[i] = m[15];
			}
		});

	// Энтити здесь не трогаем: их пересоздаст ближайший Emit по dirty, который взводит NudgeNode.
	cmd::Register<CommandId::NudgeUINode>(im,
		[](EngineContext* ctx, const UINodeNudgeCmd& c)
		{
			if (UI_Manager* ui_manager = ctx->GetUIManager())
				ui_manager->NudgeNode(c.node, c.ddx, c.ddy, c.ddz);
		});

	cmd::Register<CommandId::SetUINodeTransform>(im,
		[](EngineContext* ctx, const UINodeTransformCmd& c)
		{
			if (UI_Manager* ui_manager = ctx->GetUIManager())
				ui_manager->SetNodeTransform(c.node, c.matrix);
		});

	cmd::Register<CommandId::SetUINodeStyle>(im,
		[](EngineContext* ctx, const UINodeStyleCmd& c)
		{
			if (UI_Manager* ui_manager = ctx->GetUIManager())
				ui_manager->EditNodeStyle(c.node, c.style);
		});

	cmd::Register<CommandId::SetUINodeMaterial>(im,
		[](EngineContext* ctx, const UINodeMaterialCmd& c)
		{
			if (UI_Manager* ui_manager = ctx->GetUIManager())
				ui_manager->EditNodeMaterial(c.node, c.material);
		});

	cmd::Register<CommandId::CreateEntity>(im,
		[](EngineContext* ctx, const CreateEntityCmd& c)
		{
			ObjectManager* om = ctx->GetObjectManager();
			if (!om->GetScene(c.scene)) return;
			const auto created = om->LoadScene(c.scene, c.sheaf);
			if (!created) Log::Warn("CreateEntity: {}", created.error());
		});
}

void DefaultCommandSet::SetSceneCommands(InputManager& im)
{
	cmd::Register<CommandId::SaveScene>(im,
		[](EngineContext* ctx, const SceneIOCmd& c)
		{
			ctx->SaveScene(c.scene, c.path, c.slot);
		});

	cmd::Register<CommandId::LoadScene>(im,
		[](EngineContext* ctx, const SceneIOCmd& c)
		{
			ctx->LoadScene(c.scene, c.path, c.slot);
		});

	cmd::Register<CommandId::LoadUI>(im,
		[](EngineContext* ctx, const UILoadCmd&)
		{
			ctx->LoadUI();
		});

	cmd::Register<CommandId::SaveUI>(im,
		[](EngineContext* ctx, const UISaveCmd&)
		{
			ctx->SaveUI();
		});
}

void DefaultCommandSet::SetMaterialCommands(InputManager& im)
{
	// UVL текстуры запечён в батче — правки id мало, нужна ПЕРЕСБОРКА.
	cmd::Register<CommandId::SetMaterialTexture>(im,
		[](EngineContext* ctx, const SetMaterialTextureCmd& c)
		{
			if (Material* m = ctx->GetMaterialManager()->GetMaterial(c.material)) {
				const TextureId tid = ctx->GetTextureManager()->InternTexture(c.texture);
				std::vector<TextureId>& variants = m->textures[static_cast<TextureSlotRole>(c.role)];
				// Вне диапазона — тихо мимо: список успели укоротить между кадром UI и исполнением.
				if (variants.empty()) variants.push_back(tid);
				else if (c.variant < variants.size()) variants[c.variant] = tid;
				ctx->GetMaterialManager()->CollectSamplerUsage(m, ctx->GetTextureManager(), c.material);
			}
			ctx->GetBatchBuilder()->SetDirtyBatches(true);
		});

	cmd::Register<CommandId::CreateMaterial>(im,
		[](EngineContext* ctx, const CreateMaterialCmd& c)
		{
			ShaderProgram* sp = ctx->GetShaderManager()->GetShaderProgram("Lit");
			std::vector<std::pair<TextureSlotRole, std::vector<TextureId>>> texs;
			if (sp) for (TextureSlotRole role : sp->required_slots)
				texs.emplace_back(role, std::vector<TextureId>{ ctx->GetTextureManager()->InternTexture(DefaultTextureForRole(role)) });
			Material* m = ctx->GetMaterialManager()->CreateMaterial(c.name, std::move(texs), std::vector<ShaderProgramId>{ ctx->GetShaderManager()->InternShaderProgram("Lit") });
			if (m) ctx->SetMaterialParams(m, "Lit", OpaqueMaterialParams{});
			ctx->GetMaterialManager()->CollectSamplerUsage(m, ctx->GetTextureManager(), c.name);
			ctx->GetBatchBuilder()->SetDirtyBatches(true);
		});

	cmd::Register<CommandId::AddMaterialShader>(im,
		[](EngineContext* ctx, const MaterialShaderCmd& c)
		{
			if (Material* m = ctx->GetMaterialManager()->GetMaterial(c.material)) {
				const ShaderProgramId sp_id = ctx->GetShaderManager()->InternShaderProgram(c.shader);
				bool present = false;
				for (auto& b : m->shader_programs) if (b.sp == sp_id) { present = true; break; }
				if (!present) {
					// params пустые: раскладку cbuffer движок не выводит — тип выбирают в инспекторе.
					m->shader_programs.push_back(SpBinding{ sp_id, nullptr, {} });
					if (ShaderProgram* sp = ctx->GetShaderManager()->GetShaderProgram(c.shader))
						for (TextureSlotRole role : sp->required_slots)
							if (!m->textures.count(role)) m->textures[role] = { ctx->GetTextureManager()->InternTexture(DefaultTextureForRole(role)) };
					ctx->GetMaterialManager()->CollectSamplerUsage(m, ctx->GetTextureManager(), c.material);
					ctx->GetBatchBuilder()->SetDirtyBatches(true);
				}
			}
		});

	// Leftover-роли в textures не чистим — безвредны, просто не используются.
	cmd::Register<CommandId::RemoveMaterialShader>(im,
		[](EngineContext* ctx, const MaterialShaderCmd& c)
		{
			if (Material* m = ctx->GetMaterialManager()->GetMaterial(c.material)) {
				auto& sps = m->shader_programs;
				const ShaderProgramId sp_id = ctx->GetShaderManager()->ShaderProgramIdOf(c.shader);
				for (size_t i = 0; i < sps.size(); ++i) if (sps[i].sp == sp_id) {
					sps.erase(sps.begin() + i);
					break;
				}
				ctx->GetBatchBuilder()->SetDirtyBatches(true);
			}
		});

	cmd::Register<CommandId::SetMaterialParamsType>(im,
		[](EngineContext* ctx, const MaterialParamsTypeCmd& c)
		{
			Material* m = ctx->GetMaterialManager()->GetMaterial(c.material);
			if (!m) return;
			const ShaderProgramId sp_id = ctx->GetShaderManager()->ShaderProgramIdOf(c.shader);
			for (SpBinding& b : m->shader_programs) if (b.sp == sp_id) {
				if (c.params_type.empty()) ClearMaterialParams(&b);
				else if (const ParamsSpec* s = ParamsSpecRegistry::Materials().ByName(c.params_type)) ApplyMaterialParamsSpec(&b, *s);
				else {
					Log::Warn("SetMaterialParamsType: params type '{}' is not registered, material '{}' shader '{}' unchanged",
						c.params_type, c.material, c.shader);
					return;
				}
				ctx->GetBatchBuilder()->SetDirtyBatches(true);
				return;
			}
		});

	// Потолок MAX_UVL_BLOCKS не здесь: он на пару (материал, sp), и считает его BatchBuilder.
	cmd::Register<CommandId::AddMaterialTextureVariant>(im,
		[](EngineContext* ctx, const MaterialVariantCmd& c)
		{
			if (Material* m = ctx->GetMaterialManager()->GetMaterial(c.material)) {
				std::vector<TextureId>& variants = m->textures[static_cast<TextureSlotRole>(c.role)];
				variants.push_back(variants.empty() ? TextureId{} : variants[0]);
				ctx->GetMaterialManager()->CollectSamplerUsage(m, ctx->GetTextureManager(), c.material);
				ctx->GetBatchBuilder()->SetDirtyBatches(true);
			}
		});

	// Ноль — ДЕФОЛТ слота, его не убрать («убрать текстуру у слота» — другая операция, её тут нет).
	// Протухшие номера на сущностях не подрезаем: кламп v >= count в шейдере вернёт дефолт.
	cmd::Register<CommandId::RemoveMaterialTextureVariant>(im,
		[](EngineContext* ctx, const MaterialVariantCmd& c)
		{
			if (Material* m = ctx->GetMaterialManager()->GetMaterial(c.material)) {
				auto it = m->textures.find(static_cast<TextureSlotRole>(c.role));
				if (it != m->textures.end() && c.variant > 0 && c.variant < it->second.size()) {
					it->second.erase(it->second.begin() + c.variant);
					ctx->GetBatchBuilder()->SetDirtyBatches(true);
				}
			}
		});

	// Единственная правка материала БЕЗ пересборки, и это намеренно: номер варианта лежит в
	// сущности, батч от него не зависит — два куба с одним материалом остаются в одном инстансе.
	cmd::Register<CommandId::SetEntityTextureVariant>(im,
		[](EngineContext* ctx, const EntityTextureVariantCmd& c)
		{
			ctx->SetEntityTextureVariant(c.entity, c.mat_index,
				static_cast<TextureSlotRole>(c.role), c.variant);
		});

	cmd::Register<CommandId::RenameMaterial>(im,
		[](EngineContext* ctx, const RenameMaterialCmd& c)
		{
			MaterialManager* mtm = ctx->GetMaterialManager();
			if (mtm->RenameMaterial(mtm->MaterialIdOf(c.oldName), c.newName))
				ctx->GetBatchBuilder()->SetDirtyBatches(true);
		});
}

void DefaultCommandSet::SetTextureCommands(InputManager& im)
{
	cmd::Register<CommandId::UpsertTexture>(im,
		[](EngineContext* ctx, const UpsertTextureCmd& c)
		{
			if (!c.name.empty() && !c.atlas.empty() && !c.path.empty()) {
				TextureManager* tm = ctx->GetTextureManager();
				const TextureId edited = tm->TextureIdOf(c.old_name);
				if (const TextureId taken = tm->TextureIdOf(c.name); taken && taken != edited) {
					Log::Warn("UpsertTexture: '{}' is taken by another texture - refused", c.name);
					return;
				}
				const TextureHandle* prev = tm->GetTextureHandle(edited);
				const ResourceTag keep = prev ? prev->tags : ResourceTag::None;
				const std::string created = prev ? kDraftName : c.name;
				const TextureHandle* handle = c.cube
					? ctx->CreateCubeMapTexture(created, c.atlas, c.path.c_str(), keep)
					: ctx->CreateTextureFromFile(created, c.atlas, c.path.c_str(), static_cast<ChannelConvention>(c.conv), keep);
				if (!handle) {
					Log::Warn("UpsertTexture '{}': not applied.", c.name);
					return;
				}
				if (prev) {
					tm->MoveTexture(tm->TextureIdOf(kDraftName), edited);
					tm->RenameTexture(edited, c.name);
				}
				ctx->GetBatchBuilder()->SetDirtyBatches(true);
			}
		});

	cmd::Register<CommandId::DeleteTexture>(im,
		[](EngineContext* ctx, const DeleteTextureCmd& c)
		{
			TextureManager* tm = ctx->GetTextureManager();
			const TextureId id = tm->TextureIdOf(c.name);
			tm->DeleteTextureHandle(id, NameSlot::Release);
			tm->ReleasePreview(id);   // реальное удаление → освободить превью-ячейку
			ctx->GetBatchBuilder()->SetDirtyBatches(true);
		});
}

void DefaultCommandSet::SetModelCommands(InputManager& im)
{
	// ModelId у сущностей не протухает: перезагрузка идёт в ту же ячейку реестра, чинить нечего.
	cmd::Register<CommandId::UpsertModel>(im,
		[](EngineContext* ctx, const UpsertModelCmd& c)
		{
			if (!c.name.empty() && !c.model_path.empty() && !c.index_path.empty() && !c.pool.empty()) {
				ModelManager* mm = ctx->GetModelManager();
				GeometryPool* pool = mm->GetPool(c.pool, true);
				if (!pool) {
					Log::Warn("UpsertModel '{}': no geometry pool '{}' - refused.", c.name, c.pool);
					return;
				}
				const ModelId edited = mm->ModelIdOf(c.old_name);
				if (const ModelId taken = mm->ModelIdOf(c.name); taken && taken != edited) {
					Log::Warn("UpsertModel: '{}' is taken by another model - refused", c.name);
					return;
				}
				const AnchorShift anchor = static_cast<AnchorShift>(c.anchor);
				const std::string& created = edited ? c.old_name : c.name;

				for (const ModelLodCmd& lod : c.lods)
					if (!lod.files && lod.model != created && !mm->ModelIdOf(lod.model)) {
						Log::Warn("UpsertModel '{}': no model '{}' for a LOD level - refused.", c.name, lod.model);
						return;
					}

				std::vector<ModelId> drafts(c.lods.size());   // пустой id: уровень — ссылка
				bool loaded = true;
				for (size_t i = 0; loaded && i < c.lods.size(); ++i) {
					const std::optional<ModelLodPaths>& files = c.lods[i].files;
					if (!files) continue;
					const std::string draft = ModelManager::LevelModelName(kDraftName, i + 1);
					loaded = mm->CreateModel(draft, files->vertex_path, files->index_path, anchor, pool, ResourceTag::System) != nullptr;
					drafts[i] = mm->ModelIdOf(draft);
				}
				if (!loaded || !mm->LoadModelFromFile(created, c.model_path, c.index_path, anchor, pool)) {
					for (ModelId draft : drafts) mm->DeleteModel(draft, NameSlot::Keep);
					Log::Warn("UpsertModel '{}': not applied.", c.name);
					return;
				}

				const ModelId id = mm->ModelIdOf(created);
				std::vector<ModelLod> lods;
				for (const ModelLodCmd& lod : c.lods)
					lods.push_back({ lod.files ? ModelId{} : mm->ModelIdOf(lod.model), lod.switch_px });
				// Раньше уровней: прежнее имя модели может совпасть с именем её уровня под новым.
				mm->RenameModel(id, c.name);
				for (size_t i = 0; i < c.lods.size(); ++i) {
					if (!c.lods[i].files) continue;
					lods[i].model = mm->InternModel(ModelManager::LevelModelName(c.name, i + 1));
					lods[i].files = LodFiles{ c.lods[i].files->vertex_path, c.lods[i].files->index_path };
					mm->MoveModel(drafts[i], lods[i].model);
				}
				mm->SetModelLods(id, std::move(lods));

				auto draws = [mm, id](ModelId model) {
					for (uint32_t level = 0; level < mm->LevelCount(model); ++level)
						if (mm->LevelModel(model, level) == id) return true;
					return false;
				};
				ObjectManager* om = ctx->GetObjectManager();
				om->ForEachArchetype<Renderable>(om->GetActiveScene(), [ctx, &draws](ComponentArray<Renderable>* arr) {
					for (size_t i = 0; i < arr->data.size(); ++i)
						if (draws(arr->data.model[i])) ctx->FitRenderableParts(arr->data, i);
				});
				om->BumpEntityRevision();
				ctx->GetBatchBuilder()->SetDirtyBatches(true);
			}
		});
}

void DefaultCommandSet::SetShaderCommands(InputManager& im)
{
	cmd::Register<CommandId::DeleteShader>(im,
		[](EngineContext* ctx, const ShaderProgramNameCmd& c)
		{
			ShaderManager* smgr = ctx->GetShaderManager();
			if (const ShaderProgramId id = smgr->ShaderProgramIdOf(c.shader); smgr->GetShaderProgram(id)) {
				smgr->DeleteShaderProgram(id, NameSlot::Release);
				ctx->GetBatchBuilder()->SetDirtyBatches(true);
			}
		});

	cmd::Register<CommandId::RecreateShader>(im,
		[](EngineContext* ctx, const RecreateShaderCmd& c)
		{
			ShaderManager* sm = ctx->GetShaderManager();
			const ShaderProgramId old_id = sm->ShaderProgramIdOf(c.oldName);
			ShaderProgram* old = sm->GetShaderProgram(old_id);   // nullptr = создание с нуля

			const std::string& finalName = old && c.newName.empty() ? c.oldName : c.newName;
			if (finalName.empty()) return;
			if (const ShaderProgramId taken = sm->ShaderProgramIdOf(finalName); taken && taken != old_id) {
				Log::Warn("RecreateShader: '{}' is taken by another program - refused.", finalName);
				return;
			}

			PassManager* pm = ctx->GetPassManager();
			std::string passName = c.passName;
			if (!pm->RenderPassIdOf(passName) && old) passName = pm->RenderPassNameOf(old->render_pass_id);
			const std::vector<BufferDataName>   vbufs = c.vsBuffers;
			const std::vector<BufferDataName>   fbufs = c.fsBuffers;
			const std::vector<TextureSlotRole>  slots = c.slots;
			const std::string vsName = !c.vsName.empty() ? c.vsName : (old ? sm->VertexShaders().NameOf(old->vs_id) : std::string());
			const std::string fsName = !c.fsName.empty() ? c.fsName : (old ? sm->FragmentShaders().NameOf(old->fs_id) : std::string());

			const ResourceTag keep = old ? old->tags : ResourceTag::None;
			if (!sm->CreateShaderProgram(old ? kDraftName : finalName, c.spd, passName, vsName, vbufs, fsName, fbufs, slots,
				ctx->GetBufferManager(), pm, keep)) {
				Log::Warn("RecreateShader '{}': not applied.", finalName);
				return;
			}
			if (old) {
				sm->MoveShaderProgram(sm->ShaderProgramIdOf(kDraftName), old_id);
				sm->RenameShaderProgram(old_id, finalName);
			}
			sm->SetDirtyGraphicsPipelines(true);
			ctx->GetBatchBuilder()->SetDirtyBatches(true);
		});

	cmd::Register<CommandId::UpsertVertexShader>(im,
		[](EngineContext* ctx, const UpsertVertexShaderCmd& c)
		{
			ShaderManager* sm = ctx->GetShaderManager();
			if (!c.name.empty() && !c.path.empty()) {
				const VertexShaderId edited = sm->VertexShaders().Find(c.oldName);
				if (const VertexShaderId taken = sm->VertexShaders().Find(c.name); taken && taken != edited) {
					Log::Warn("UpsertVertexShader: '{}' is taken by another shader - refused", c.name);
					return;
				}
				const VertexShaderData* prev = sm->GetVertexShader(edited);
				const ResourceTag keep = prev ? prev->tags : ResourceTag::None;
				if (!sm->CreateVertexShader(prev ? c.oldName : c.name, c.path.c_str(), ctx->GetModelManager()->GetPool(c.pool),
					c.fields, ctx->GetPassManager(), c.defines, keep)) {
					Log::Warn("UpsertVertexShader '{}': not applied.", c.name);
					return;
				}
				sm->RenameVertexShader(edited, c.name);
				sm->SetDirtyGraphicsPipelines(true);
				ctx->GetBatchBuilder()->SetDirtyBatches(true);
			}
		});

	cmd::Register<CommandId::UpsertFragmentShader>(im,
		[](EngineContext* ctx, const UpsertFragmentShaderCmd& c)
		{
			ShaderManager* sm = ctx->GetShaderManager();
			if (!c.name.empty() && !c.path.empty()) {
				const FragmentShaderId edited = sm->FragmentShaders().Find(c.oldName);
				if (const FragmentShaderId taken = sm->FragmentShaders().Find(c.name); taken && taken != edited) {
					Log::Warn("UpsertFragmentShader: '{}' is taken by another shader - refused", c.name);
					return;
				}
				const FragmentShaderData* prev = sm->GetFragmentShader(edited);
				const ResourceTag keep = prev ? prev->tags : ResourceTag::None;
				if (!sm->CreateFragmentShader(prev ? c.oldName : c.name, c.path.c_str(), ctx->GetPassManager(), c.defines, keep)) {
					Log::Warn("UpsertFragmentShader '{}': not applied.", c.name);
					return;
				}
				sm->RenameFragmentShader(edited, c.name);
				sm->SetDirtyGraphicsPipelines(true);
				ctx->GetBatchBuilder()->SetDirtyBatches(true);
			}
		});

	cmd::Register<CommandId::UpsertComputeShader>(im,
		[](EngineContext* ctx, const UpsertComputeShaderCmd& c)
		{
			ShaderManager* sm = ctx->GetShaderManager();
			if (!c.name.empty() && !c.path.empty()) {
				const ComputeShaderId edited = sm->ComputeShaders().Find(c.oldName);
				if (const ComputeShaderId taken = sm->ComputeShaders().Find(c.name); taken && taken != edited) {
					Log::Warn("UpsertComputeShader: '{}' is taken by another shader - refused", c.name);
					return;
				}
				const ComputeShaderData* prev = sm->GetComputeShader(edited);
				const ResourceTag keep = prev ? prev->tags : ResourceTag::None;
				if (!sm->CreateComputeShader(prev ? c.oldName : c.name, c.path.c_str(), c.defines, keep)) {
					Log::Warn("UpsertComputeShader '{}': not applied.", c.name);
					return;
				}
				sm->RenameComputeShader(edited, c.name);
				const ComputeShaderId cs_id = sm->ComputeShaders().Find(c.name);
				for (int32_t i = 0; i < sm->ComputePrograms().Count(); ++i)
					if (ComputeShaderProgram* csp = sm->ComputePrograms().At(i).object.get(); csp && csp->cs_id == cs_id)
						csp->pipeline.reset();
				sm->SetDirtyComputePipelines(true);
				sm->SetDirtyComputeBatches(true);
			}
		});

	cmd::Register<CommandId::DeleteVertexShader>(im,
		[](EngineContext* ctx, const ShaderDataNameCmd& c)
		{
			// Dirty-флагов тут нет намеренно: используемый SD менеджер удалить откажется, а
			// неиспользуемый ничего не рисует.
			ShaderManager* sm = ctx->GetShaderManager();
			sm->DeleteVertexShader(sm->VertexShaders().Find(c.name), NameSlot::Release);
		});

	cmd::Register<CommandId::DeleteFragmentShader>(im,
		[](EngineContext* ctx, const ShaderDataNameCmd& c)
		{
			ShaderManager* sm = ctx->GetShaderManager();
			sm->DeleteFragmentShader(sm->FragmentShaders().Find(c.name), NameSlot::Release);
		});

	cmd::Register<CommandId::DeleteComputeShader>(im,
		[](EngineContext* ctx, const ShaderDataNameCmd& c)
		{
			ShaderManager* sm = ctx->GetShaderManager();
			sm->DeleteComputeShader(sm->ComputeShaders().Find(c.name), NameSlot::Release);
		});
}

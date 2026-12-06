#include "PCH.h"
#include "BaseComponents.h"
#include "DefaultCommandSet.h"
#include "InputManager.h"
#include "InputCommands.h"
#include "EngineContext.h"
#include "MaterialParams.h"
#include "PositionStructure.h"
#include "ShaderManager.h"
#include "ModelManager.h"
#include "UI_Manager.h"

using namespace ShaderBase;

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
	cmd::Register<CommandId::SetMaterialTexture>(im,
		[](EngineContext* ctx, const SetMaterialTextureCmd& c)
		{
			ctx->SetMaterialTexture(c.material, static_cast<TextureSlotRole>(c.role), c.variant, c.texture);
		});

	cmd::Register<CommandId::CreateMaterial>(im,
		[](EngineContext* ctx, const CreateMaterialCmd& c)
		{
			if (ctx->GetMaterialManager()->MaterialIdOf(c.name)) {
				Log::Warn("CreateMaterial: '{}' already exists - left unchanged", c.name);
				return;
			}
			if (!ctx->CreateMaterial(c.name, {}, {})) return;
			ctx->AddMaterialShader(c.name, "Lit");
			ctx->SetMaterialParams(c.name, "Lit", OpaqueMaterialParams{});
		});

	cmd::Register<CommandId::AddMaterialShader>(im,
		[](EngineContext* ctx, const MaterialShaderCmd& c)
		{
			ctx->AddMaterialShader(c.material, c.shader);
		});

	cmd::Register<CommandId::RemoveMaterialShader>(im,
		[](EngineContext* ctx, const MaterialShaderCmd& c)
		{
			ctx->RemoveMaterialShader(c.material, c.shader);
		});

	cmd::Register<CommandId::SetMaterialParamsType>(im,
		[](EngineContext* ctx, const MaterialParamsTypeCmd& c)
		{
			ctx->SetMaterialParamsType(c.material, c.shader, c.params_type);
		});

	cmd::Register<CommandId::AddMaterialTextureVariant>(im,
		[](EngineContext* ctx, const MaterialVariantCmd& c)
		{
			ctx->AddMaterialTextureVariant(c.material, static_cast<TextureSlotRole>(c.role));
		});

	cmd::Register<CommandId::RemoveMaterialTextureVariant>(im,
		[](EngineContext* ctx, const MaterialVariantCmd& c)
		{
			ctx->RemoveMaterialTextureVariant(c.material, static_cast<TextureSlotRole>(c.role), c.variant);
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
			ctx->RenameMaterial(c.oldName, c.newName);
		});
}

void DefaultCommandSet::SetTextureCommands(InputManager& im)
{
	cmd::Register<CommandId::UpsertTexture>(im,
		[](EngineContext* ctx, const UpsertTextureCmd& c)
		{
			ctx->UpsertTexture(c.name, c.atlas, c.path, static_cast<ChannelConvention>(c.conv), c.old_name, c.cube);
		});

	cmd::Register<CommandId::DeleteTexture>(im,
		[](EngineContext* ctx, const DeleteTextureCmd& c)
		{
			ctx->DeleteTexture(c.name);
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
			ctx->DeleteShaderProgram(c.shader);
		});

	cmd::Register<CommandId::RecreateShader>(im,
		[](EngineContext* ctx, const RecreateShaderCmd& c)
		{
			ctx->RecreateShaderProgram(c.oldName, c.newName, c.vsName, c.fsName, c.passName, c.spd, c.vsBuffers, c.fsBuffers, c.slots);
		});

	cmd::Register<CommandId::UpsertVertexShader>(im,
		[](EngineContext* ctx, const UpsertVertexShaderCmd& c)
		{
			ctx->UpsertVertexShader(c.name, c.path, c.oldName, c.pool, c.fields, c.defines);
		});

	cmd::Register<CommandId::UpsertFragmentShader>(im,
		[](EngineContext* ctx, const UpsertFragmentShaderCmd& c)
		{
			ctx->UpsertFragmentShader(c.name, c.path, c.oldName, c.defines);
		});

	cmd::Register<CommandId::UpsertComputeShader>(im,
		[](EngineContext* ctx, const UpsertComputeShaderCmd& c)
		{
			ctx->UpsertComputeShader(c.name, c.path, c.oldName, c.defines);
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

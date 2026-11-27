#include "PCH.h"
#include "DefaultUpdateSet.h"
#include "EngineContext.h"
#include "BufferManager.h"
#include "CameraManager.h"
#include "ModelManager.h"
#include "PassManager.h"
#include "LightDataModule.h"
#include "PIB_DataModule.h"
#include "TransformDataModule.h"
#include "InstanceDataModule.h"
#include "TextureStateDataModule.h"
#include "IndirectDataModule.h"
#include "CullingDataModule.h"
#include "UI_DataModule.h"
#include "UI_ClipDataModule.h"
#include "FontManager.h"
#include "ObjectManager.h"
#include "BatchBuilder.h"

using namespace DefaultBuffersNames;

void DefaultUpdateSet::SetDefaultCameraUpdater(EngineContext& ctx)
{
    static bool inited = false;
    if (inited) { Log::Warn("DefaultUpdateSet::SetDefaultCameraUpdater: already initialized"); return; }
    inited = true;

    auto* bm = ctx.GetBufferManager();
    auto* cm = ctx.GetCameraManager();

    bm->CreateUpdateInstruction(DEFAULT_CAMERA_BUFFER,
        [cm](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { cm->StoreActiveCamera(bm, &task); },
        [cm]() -> uint32_t { return cm->CalculateCameraSize(); });
}

void DefaultUpdateSet::SetDefaultPositionUpdater(EngineContext& ctx, TransformDataModule* tdm)
{
    static bool inited = false;
    if (inited) { Log::Warn("DefaultUpdateSet::SetDefaultPositionUpdater: already initialized"); return; }
    inited = true;

    auto* bm = ctx.GetBufferManager();
    auto* om = ctx.GetObjectManager();

    bm->CreateUpdateInstruction(DEFAULT_TRANSFORM_BUFFER,
        [om, tdm](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { if (SceneData* scene = om->GetActiveScene()) tdm->StoreTransforms(bm, &task, om, scene); },
        [om, tdm]() -> uint32_t { SceneData* scene = om->GetActiveScene(); return scene ? tdm->CalculateTransformSize(om, scene) : 0u; });
}

void DefaultUpdateSet::SetDefaultInstanceDataUpdater(EngineContext& ctx, InstanceDataModule* idm)
{
    static bool inited = false;
    if (inited) { Log::Warn("DefaultUpdateSet::SetDefaultInstanceDataUpdater: already initialized"); return; }
    inited = true;

    auto* bm = ctx.GetBufferManager();
    auto* om = ctx.GetObjectManager();

    bm->CreateUpdateInstruction(DEFAULT_INSTANCE_BUFFER,
        [om, idm](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { if (SceneData* scene = om->GetActiveScene()) idm->StoreInstanceData(bm, &task, om, scene); },
        [om, idm]() -> uint32_t { SceneData* scene = om->GetActiveScene(); return scene ? idm->CalculateInstanceSize(om, scene) : 0u; });
}

void DefaultUpdateSet::SetDefaultLightUpdater(EngineContext& ctx, LightDataModule* ldm)
{
    static bool inited = false;
    if (inited) { Log::Warn("DefaultUpdateSet::SetDefaultLightUpdater: already initialized"); return; }
    inited = true;

    auto* bm = ctx.GetBufferManager();
    auto* om = ctx.GetObjectManager();

    bm->CreateUpdateInstruction(DEFAULT_LIGHT_BUFFER,
        [om, ldm](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { if (SceneData* scene = om->GetActiveScene()) ldm->StoreLightData(bm, &task, om, scene); },
        [om, ldm]() -> uint32_t { SceneData* scene = om->GetActiveScene(); return scene ? ldm->CalculateLightSize(om, scene) : 0u; });
}

void DefaultUpdateSet::SetDefaultPositionIndexUpdater(EngineContext& ctx, PIB_DataModule* pib_dm)
{
    static bool inited = false;
    if (inited) { Log::Warn("DefaultUpdateSet::SetDefaultPositionIndexUpdater: already initialized"); return; }
    inited = true;

    auto* bm = ctx.GetBufferManager();
    auto* bb = ctx.GetBatchBuilder();
    const DrawPopulation* population = ctx.GetDrawPopulation();

    bm->CreateUpdateInstruction(DEFAULT_POSITION_INDEX_BUFFER,
        [population, pib_dm, bb](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { pib_dm->StorePIB(bm, &task, population, bb->BatchesRevision(), bm->logic_index.load()); },
        [population, pib_dm, bb, bm]() -> uint32_t { return pib_dm->CalculatePIBSizes(population, bb->BatchesRevision(), bm->logic_index.load()); });
}

void DefaultUpdateSet::SetDefaultLightCamerasUpdater(EngineContext& ctx, LightDataModule* ldm)
{
    static bool inited = false;
    if (inited) { Log::Warn("DefaultUpdateSet::SetDefaultLightCamerasUpdater: already initialized"); return; }
    inited = true;

    auto* bm = ctx.GetBufferManager();
    auto* om = ctx.GetObjectManager();

    bm->CreateUpdateInstruction(DEFAULT_LIGHT_CAMERA_BUFFER,
        [om, ldm](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { if (SceneData* scene = om->GetActiveScene()) ldm->StoreLightCameras(bm, &task, om, scene); },
        [ldm, bm]() -> uint32_t { return ldm->CalculateLightCamerasSize(bm->logic_index.load()); });
}

void DefaultUpdateSet::SetDefaultIndirectUpdater(EngineContext& ctx, IndirectDataModule* idm, LightDataModule* ldm)
{
    static bool inited = false;
    if (inited) { Log::Warn("DefaultUpdateSet::SetDefaultIndirectUpdater: already initialized"); return; }
    inited = true;

    auto* bm = ctx.GetBufferManager();
    auto* pm = ctx.GetPassManager();
    auto* bb = ctx.GetBatchBuilder();

    bm->CreateUpdateInstruction(DEFAULT_INDIRECT_BUFFER,
        [pm, idm, bb](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { const uint8_t slot = bm->logic_index.load(); idm->StoreIndirect(bm, bb->GetPassBatches(), &task, pm->AskRegions(slot), bb->BatchesRevision(), slot); },
        [pm, idm, bb, bm]() -> uint32_t { const uint8_t slot = bm->logic_index.load(); return idm->CalculateIndirectSize(pm->AskRegions(slot), bb->BatchesRevision(), slot); });
}

void DefaultUpdateSet::SetDefaultCullingUpdaters(EngineContext& ctx, CullingDataModule* cdm)
{
    static bool inited = false;
    if (inited) { Log::Warn("DefaultUpdateSet::SetDefaultCullingUpdaters: already initialized"); return; }
    inited = true;

    auto* bm = ctx.GetBufferManager();
    auto* pm = ctx.GetPassManager();
    auto* bb = ctx.GetBatchBuilder();
    auto* mm = ctx.GetModelManager();

    auto stamp = [pm, mm, bb, cdm](uint8_t slot) { cdm->Stamp(pm, mm, bb->GetPassBatches(), bb->BatchesRevision(), slot); };

    bm->CreateUpdateInstruction(DEFAULT_OUT_PIB_BUFFER, nullptr,
        [bm, cdm, stamp]() -> uint32_t { const uint8_t s = bm->logic_index.load(); stamp(s); return cdm->TotalOut(s) * sizeof(int32_t); });
    bm->CreateUpdateInstruction(DEFAULT_CULL_COUNTERS_BUFFER, nullptr,
        [bm, cdm, stamp]() -> uint32_t { const uint8_t s = bm->logic_index.load(); stamp(s); return cdm->TotalCounters(s) * sizeof(uint32_t); });

    using Table = CullingDataModule::Table;
    auto table = [bm, cdm, stamp](BufferDataName name, Table t, auto revision) {
        bm->CreateUpdateInstruction(name,
            [cdm, t, revision](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) {
                cdm->StoreTable(bm, &task, t, revision(), bm->logic_index.load()); },
            [bm, cdm, stamp, t, revision]() -> uint32_t {
                const uint8_t s = bm->logic_index.load(); stamp(s);
                return cdm->TableSize(t, revision(), s); });
    };
    auto tree_revision = [bb]() { return bb->BatchesRevision(); };
    // Убывание любой из двух ревизий повторит прошлую сумму, и таблица моделей молча не перезальётся.
    auto models_revision = [bb, mm]() { return bb->BatchesRevision() + mm->SpheresRevision(); };
    table(DEFAULT_CULL_RECORD_TO_GROUP_BUFFER,         Table::RecordToGroup,       tree_revision);
    table(DEFAULT_CULL_GROUP_LAYOUT_BUFFER,            Table::GroupLayouts,        tree_revision);
    table(DEFAULT_CULL_COMMAND_TO_GROUP_LEVEL_BUFFER,  Table::CommandToGroupLevel, tree_revision);
    table(DEFAULT_CULL_MODEL_BUFFER,                   Table::Models,              models_revision);
}

void DefaultUpdateSet::SetDefaultTexStateChannel(EngineContext& ctx, TextureStateDataModule* tsm)
{
    static bool inited = false;
    if (inited) { Log::Warn("DefaultUpdateSet::SetDefaultTexStateChannel: already initialized"); return; }
    inited = true;

    auto* bm = ctx.GetBufferManager();
    auto* om = ctx.GetObjectManager();
    auto* bb = ctx.GetBatchBuilder();

    bm->CreateUpdateInstruction(DEFAULT_TEX_STATE_RANK_BUFFER,
        [om, tsm, bb](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { if (om->GetActiveScene()) tsm->StoreRank(bm, &task, bb->BatchesRevision(), bm->logic_index.load()); },
        [om, tsm, bb, bm]() -> uint32_t { SceneData* scene = om->GetActiveScene(); return scene ? tsm->CalculateRankSize(om, scene, bb->BatchesRevision(), bm->logic_index.load()) : 0u; });

    bm->CreateUpdateInstruction(DEFAULT_TEX_STATE_INDEX_BUFFER,
        [tsm, bb](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { tsm->StoreIndex(bm, &task, bb->BatchesRevision(), bm->logic_index.load()); },
        [tsm, bb, bm]() -> uint32_t { return tsm->CalculateIndexSize(bb->BatchesRevision(), bm->logic_index.load()); });
}

void DefaultUpdateSet::SetDefaultTexStateUpdater(EngineContext& ctx, TextureStateDataModule* tsm)
{
    static bool inited = false;
    if (inited) { Log::Warn("DefaultUpdateSet::SetDefaultTexStateUpdater: already initialized"); return; }
    inited = true;

    auto* bm = ctx.GetBufferManager();
    auto* om = ctx.GetObjectManager();
    auto* mtm = ctx.GetMaterialManager();

    bm->CreateUpdateInstruction(DEFAULT_TEX_STATE_BUFFER,
        [om, mtm, tsm](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { if (SceneData* scene = om->GetActiveScene()) tsm->StoreState(bm, &task, om, scene, mtm); },
        [om, tsm]() -> uint32_t { SceneData* scene = om->GetActiveScene(); return scene ? tsm->CalculateStateSize(om, scene) : 0u; });
}

void DefaultUpdateSet::SetUITextUpdaters(EngineContext& ctx, UI_DataModule* uidm, FontManager* fm, const std::string& fontName)
{
    static bool inited = false;
    if (inited) { Log::Warn("DefaultUpdateSet::SetUITextUpdaters: already initialized"); return; }
    inited = true;

    auto* bm = ctx.GetBufferManager();
    auto* om = ctx.GetObjectManager();

    // BuildStaging здесь считает размеры ВСЕХ трёх буферов текста разом (UI_DataModule.cpp), а
    // Calc* ниже — геттеры его полей. Поэтому вынести ранг отсюда нельзя: индекс и текст читают
    // то, что построила его size-фаза.
    bm->CreateUpdateInstruction(UI_TEXT_RANK_BUFFER,
        [uidm](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { uidm->StoreRank(bm, &task); },
        [uidm, om]() -> uint32_t { uidm->BuildStaging(om); return uidm->CalcRankSize(); });

    bm->CreateUpdateInstruction(UI_TEXT_INDEX_BUFFER,
        [uidm](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { uidm->StoreIndex(bm, &task); },
        [uidm]() -> uint32_t { return uidm->CalcIndexSize(); });

    bm->CreateUpdateInstruction(UI_TEXT_BUFFER,
        [uidm](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { uidm->StoreText(bm, &task); },
        [uidm]() -> uint32_t { return uidm->CalcTextSize(); });

    // Шрифт создаёт приложение позже: ячейка заводится здесь по имени, и CreateFont ляжет в неё.
    const FontId font = fm->InternFont(fontName);
    bm->CreateUpdateInstruction(UI_FONT_UVL_BUFFER,
        [fm, font](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { fm->StoreGlyphUVL(fm->GetFont(font), bm, &task); },
        [fm, font]() -> uint32_t { return fm->GlyphUvlBytes(fm->GetFont(font)); });
}

void DefaultUpdateSet::SetUIClipUpdaters(EngineContext& ctx, UI_ClipDataModule* ucdm)
{
    static bool inited = false;
    if (inited) { Log::Warn("DefaultUpdateSet::SetUIClipUpdaters: already initialized"); return; }
    inited = true;

    auto* bm = ctx.GetBufferManager();
    auto* om = ctx.GetObjectManager();

    bm->CreateUpdateInstruction(UI_CLIP_RANK_BUFFER,
        [ucdm](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { ucdm->StoreRank(bm, &task); },
        [ucdm, om]() -> uint32_t { ucdm->BuildStaging(om); return ucdm->CalcRankSize(); });

    bm->CreateUpdateInstruction(UI_CLIP_INDEX_BUFFER,
        [ucdm](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { ucdm->StoreIndex(bm, &task); },
        [ucdm]() -> uint32_t { return ucdm->CalcIndexSize(); });

    bm->CreateUpdateInstruction(UI_CLIP_RECT_BUFFER,
        [ucdm](SDL_GPUCopyPass*, BufferManager* bm, UploadTask& task) { ucdm->StoreRect(bm, &task); },
        [ucdm]() -> uint32_t { return ucdm->CalcRectSize(); });
}

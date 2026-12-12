#include "PCH.h"
#include "DefaultShaderSet.h"
#include "EnginePaths.h"
#include "LightDataModule.h"
#include "TransformDataModule.h"
#include "DefaultRenderPassSet.h"
#include "DefaultResourceSet.h"
#include "PositionStructure.h"
#include "EngineContext.h"
#include "BufferManager.h"
#include "ShaderData.h"
#include "ResourceTags.h"
#include "ShaderManager.h"
#include "ParamsSpec.h"
#include "PassManager.h"
#include "BatchBuilder.h"
#include "RenderSnapshot.h"
#include "CullingDataModule.h"
#include "TextureData.h"
#include "FontManager.h"

namespace {
    struct alignas(16) LightCountPushData {
        uint32_t light_count;
    };

    struct alignas(16) UIWindowSizePushData {
        float width = 0.0f;
        float height = 0.0f;
        float pad[2] = { 0.0f, 0.0f };
    };

    struct alignas(16) BloomParams {
        uint32_t useKaris  = 0;
        float    intensity = 0.0f;
        float    threshold = 0.0f;
        float    knee      = 0.0f;
        float    clampMax  = 0.0f;
    };

    struct alignas(16) AOParams {
        float radius    = 0.0f;
        float intensity = 0.0f;
        float power     = 0.0f;
        float bias      = 0.0f;
    };
}

namespace DefaultShaderProgramSet
{
    bool shadow_blur_inited = false;

}

void DefaultShaderProgramSet::SetDefaultPushes(EngineContext* ctx, LightDataModule* ldm)
{
    namespace RP = DefaultRenderPassNamespace;
    ShaderManager* sm = ctx->GetShaderManager();

    sm->RegisterPushKind("light_count", [ldm](const PushConstantBinder& b, const PushInput&) {
        b.Push(LightCountPushData{ ldm->AskNumLights(b.frame) });
    });

    sm->RegisterPushKind("uvl", [](const PushConstantBinder& b, const PushInput& in) {
        if (!in.texture_batch) return;
        const std::vector<UVL_Block>& uvl = in.texture_batch->texture_uvl;
        TextureUVLPush block{};
        block.variants = in.texture_batch->variant_layout;
        std::copy_n(uvl.begin(), std::min<size_t>(uvl.size(), MAX_UVL_BLOCKS), std::begin(block.textures));
        b.Push(block);
    });
    sm->RegisterPushKind("material_params", [](const PushConstantBinder& b, const PushInput& in) {
        std::array<uint8_t, kMaxParamsBlob> block{};
        if (in.texture_batch && in.texture_batch->params) {
            const std::vector<uint8_t>& params = *in.texture_batch->params;
            std::copy_n(params.begin(), std::min(params.size(), block.size()), block.begin());
        }
        b.Push(block);
    });

    sm->RegisterPushKind<RP::UICameraPassState>("ui_camera",
        [](const PushConstantBinder& binder, RP::UICameraPassState camera) { binder.Push(camera); });
    sm->RegisterPushKind("ui_window_size", [ctx](const PushConstantBinder& binder, const PushInput&) {
        binder.Push(UIWindowSizePushData{ ctx->GetWindowWidth(), ctx->GetWindowHeight() });
    });

    sm->RegisterPushKind<RP::ShadowPassState>("shadow_camera",
        [](const PushConstantBinder& b, RP::ShadowPassState data) { b.Push(data.camera_index); });
    sm->RegisterPushKind<RP::ShadowPassState>("shadow",
        [](const PushConstantBinder& b, RP::ShadowPassState data) { b.Push(data); });
    sm->RegisterPushKind<RP::DebugColliderPassState>("debug_collider",
        [](const PushConstantBinder& b, RP::DebugColliderPassState data) { b.Push(data); });
}

void DefaultShaderProgramSet::SetDefaultShaders(EngineContext* ctx, LightDataModule* ldm)
{
	using namespace DefaultBuffersNames;
	namespace RP = DefaultRenderPassNamespace;

	SetDefaultPushes(ctx, ldm);

	// Отдельный вершинник, а не ссылка на main_pass_vs ниже: фолбэк обязан пережить удаление
	// любого шейдера из редактора. Одинаковый байткод дедуплицируется по хэшу SPIR-V.
	ctx->CreateVertexShader("fallback_vs",
		EnginePath("shaders_code/main_pass/main_pass.vert.hlsl").c_str(),
		POS_UV_NORM_POOL, { "POSITION", "UV", "NORMAL", "TANGENT" }, ResourceTag::CodeOwned | ResourceTag::Default | ResourceTag::System);
	ctx->CreateFragmentShader("fallback_fs",
		EnginePath("shaders_code/main_pass/fallback.frag.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default | ResourceTag::System);
	{
		ShaderProgramDescription spd;
		spd.BehavesAsOpaqueGeometry()->DoesNotCull();
		ctx->CreateShaderProgram("Fallback", spd, RP::MAIN_PASS,
			"fallback_vs", { DEFAULT_TRANSFORM_BUFFER, DEFAULT_OUT_PIB_BUFFER, DEFAULT_CAMERA_BUFFER, DEFAULT_INSTANCE_BUFFER, DEFAULT_LIGHT_CAMERA_BUFFER },
			"fallback_fs", { },
			{ }, ResourceTag::CodeOwned | ResourceTag::Default | ResourceTag::System);
		ctx->GetBatchBuilder()->SetFallbackShader(ctx->GetShaderManager()->InternShaderProgram("Fallback"));
	}

	ctx->CreateVertexShader("main_pass_vs", EnginePath("shaders_code/main_pass/main_pass.vert.hlsl").c_str(),
		POS_UV_NORM_POOL, { "POSITION", "UV", "NORMAL", "TANGENT" }, ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateVertexShader("shadow_vs", EnginePath("shaders_code/shadow_pass/shadow_pass.vert.hlsl").c_str(),
		POS_UV_NORM_POOL, { "POSITION" }, ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateVertexShader("lod_quad_vs", EnginePath("shaders_code/main_pass/lod_quad.vert.hlsl").c_str(),
		POS_UV_NORM_POOL, { "POSITION", "UV", "NORMAL", "TANGENT" }, ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateVertexShader("lod_quad_shadow_vs", EnginePath("shaders_code/shadow_pass/lod_quad_shadow.vert.hlsl").c_str(),
		POS_UV_NORM_POOL, { "POSITION" }, ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateVertexShader("lod_splat_vs", EnginePath("shaders_code/main_pass/lod_splat.vert.hlsl").c_str(),
		POS_UV_NORM_POOL, { "POSITION", "UV", "NORMAL", "TANGENT" }, ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateVertexShader("skybox_vs", EnginePath("shaders_code/skybox/skybox.vert.hlsl").c_str(),
		POS_UV_NORM_POOL, { "POSITION" }, ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateVertexShader("debug_collider_vs", EnginePath("shaders_code/debug/debug_collider.vert.hlsl").c_str(),
		POS_UV_NORM_POOL, { "POSITION" }, ResourceTag::CodeOwned | ResourceTag::Default);

	const ShaderDefines kVariantDefines = {
		{ "TEXTURE_VARIANTS", "1" },
	};
	ctx->CreateFragmentShader("main_surface_fs",        EnginePath("shaders_code/main_pass/surface.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default, kVariantDefines);
	ShaderDefines facing_defines = kVariantDefines;
	facing_defines.push_back({ "LIGHT_IGNORES_NORMAL", "1" });
	ctx->CreateFragmentShader("facing_surface_fs",      EnginePath("shaders_code/main_pass/surface.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default, facing_defines);
	ctx->CreateFragmentShader("untextured_surface_fs",  EnginePath("shaders_code/main_pass/untextured/surface.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateFragmentShader("transparent_surface_fs", EnginePath("shaders_code/transparent_pass/surface.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default, kVariantDefines);
	ctx->CreateFragmentShader("shadow_fs",              EnginePath("shaders_code/shadow_pass/shadow_pass.frag.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateFragmentShader("skybox_fs",              EnginePath("shaders_code/skybox/skybox.frag.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateFragmentShader("debug_collider_fs",      EnginePath("shaders_code/debug/debug_collider.frag.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);

	ctx->CreateComputeShader("bloom_prefilter_cs", EnginePath("shaders_code/comp/bloom_prefilter.comp.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateComputeShader("bloom_down_cs",      EnginePath("shaders_code/comp/bloom_down.comp.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateComputeShader("bloom_up_cs",        EnginePath("shaders_code/comp/bloom_up.comp.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateComputeShader("bloom_composite_cs", EnginePath("shaders_code/comp/bloom_composite.comp.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateComputeShader("ssao_cs",            EnginePath("shaders_code/comp/ssao.comp.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateComputeShader("ssao_blur_h_cs",     EnginePath("shaders_code/comp/ssao_blur_h.comp.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateComputeShader("ssao_blur_v_cs",     EnginePath("shaders_code/comp/ssao_blur_v.comp.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateComputeShader("ao_composite_cs",    EnginePath("shaders_code/comp/ao_composite.comp.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateComputeShader("froxel_inject_cs",     EnginePath("shaders_code/comp/froxel_inject.comp.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateComputeShader("froxel_accumulate_cs", EnginePath("shaders_code/comp/froxel_accumulate.comp.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);
	ctx->CreateComputeShader("froxel_apply_cs",      EnginePath("shaders_code/comp/froxel_apply.comp.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default);

	{
		ShaderProgramDescription spd;
		spd.BehavesAsOpaqueGeometry();
		ctx->CreateShaderProgram("Lit", spd, RP::MAIN_PASS,
			"main_pass_vs", { DEFAULT_TRANSFORM_BUFFER, DEFAULT_OUT_PIB_BUFFER, DEFAULT_CAMERA_BUFFER, DEFAULT_INSTANCE_BUFFER, DEFAULT_LIGHT_CAMERA_BUFFER },
			// Буферы вариантов — во ФРАГМЕНТНОМ списке: main_pass_vs общий и с программами игр,
			// а буфер в вершинном списке обязана была бы биндить КАЖДАЯ из них — иначе
			// «Missing vertex storage buffer binding».
			"main_surface_fs", { DEFAULT_LIGHT_BUFFER, DEFAULT_LIGHT_CAMERA_BUFFER, DEFAULT_CAMERA_BUFFER, DEFAULT_TEX_STATE_RANK_BUFFER, DEFAULT_TEX_STATE_INDEX_BUFFER, DEFAULT_TEX_STATE_BUFFER },
			{ TextureSlotRole::Albedo, TextureSlotRole::Normal, TextureSlotRole::ORM, TextureSlotRole::Emissive },
			ResourceTag::CodeOwned | ResourceTag::Default);

		ctx->CreateShaderProgram("LOD_Quad", spd, RP::MAIN_PASS,
			"lod_quad_vs", { DEFAULT_TRANSFORM_BUFFER, DEFAULT_OUT_PIB_BUFFER, DEFAULT_CAMERA_BUFFER, DEFAULT_INSTANCE_BUFFER, DEFAULT_LIGHT_CAMERA_BUFFER },
			"facing_surface_fs", { DEFAULT_LIGHT_BUFFER, DEFAULT_LIGHT_CAMERA_BUFFER, DEFAULT_CAMERA_BUFFER, DEFAULT_TEX_STATE_RANK_BUFFER, DEFAULT_TEX_STATE_INDEX_BUFFER, DEFAULT_TEX_STATE_BUFFER },
			{ TextureSlotRole::Albedo, TextureSlotRole::Normal, TextureSlotRole::ORM, TextureSlotRole::Emissive },
			ResourceTag::CodeOwned | ResourceTag::Default);

		ShaderProgramDescription splat_spd;
		splat_spd.BehavesAsOpaqueGeometry()->AsPointList();
		ctx->CreateShaderProgram("LOD_Splat", splat_spd, RP::MAIN_PASS,
			"lod_splat_vs", { DEFAULT_TRANSFORM_BUFFER, DEFAULT_OUT_PIB_BUFFER, DEFAULT_CAMERA_BUFFER, DEFAULT_INSTANCE_BUFFER, DEFAULT_LIGHT_CAMERA_BUFFER },
			"facing_surface_fs", { DEFAULT_LIGHT_BUFFER, DEFAULT_LIGHT_CAMERA_BUFFER, DEFAULT_CAMERA_BUFFER, DEFAULT_TEX_STATE_RANK_BUFFER, DEFAULT_TEX_STATE_INDEX_BUFFER, DEFAULT_TEX_STATE_BUFFER },
			{ TextureSlotRole::Albedo, TextureSlotRole::Normal, TextureSlotRole::ORM, TextureSlotRole::Emissive },
			ResourceTag::CodeOwned | ResourceTag::Default);

		ctx->CreateShaderProgram("LitColor", spd, RP::MAIN_PASS,
			"main_pass_vs", { DEFAULT_TRANSFORM_BUFFER, DEFAULT_OUT_PIB_BUFFER, DEFAULT_CAMERA_BUFFER, DEFAULT_INSTANCE_BUFFER, DEFAULT_LIGHT_CAMERA_BUFFER },
			"untextured_surface_fs", { DEFAULT_LIGHT_BUFFER, DEFAULT_LIGHT_CAMERA_BUFFER, DEFAULT_CAMERA_BUFFER },
			{ }, ResourceTag::CodeOwned | ResourceTag::Default);
	}
	{
		ShaderProgramDescription spd;
		spd.BehavesAsTransparentGeometry();
		ctx->CreateShaderProgram("LitTransparent", spd, RP::TRANSPARENT_PASS,
			"main_pass_vs", { DEFAULT_TRANSFORM_BUFFER, DEFAULT_OUT_PIB_BUFFER, DEFAULT_CAMERA_BUFFER, DEFAULT_INSTANCE_BUFFER },
			"transparent_surface_fs", { DEFAULT_LIGHT_BUFFER, DEFAULT_TEX_STATE_RANK_BUFFER, DEFAULT_TEX_STATE_INDEX_BUFFER, DEFAULT_TEX_STATE_BUFFER },
			{ TextureSlotRole::Albedo, TextureSlotRole::Normal }, ResourceTag::CodeOwned | ResourceTag::Default);
	}
	{
		ShaderProgramDescription spd;
		spd.BehavesAsShadowCaster();
		ctx->CreateShaderProgram("ShadowCaster", spd, RP::SHADOW_PASS,
			"shadow_vs", { DEFAULT_TRANSFORM_BUFFER, DEFAULT_OUT_PIB_BUFFER, DEFAULT_LIGHT_CAMERA_BUFFER },
			"shadow_fs", { }, { }, ResourceTag::CodeOwned | ResourceTag::Default);
		ctx->CreateShaderProgram("LOD_QuadShadow", spd, RP::SHADOW_PASS,
			"lod_quad_shadow_vs", { DEFAULT_TRANSFORM_BUFFER, DEFAULT_OUT_PIB_BUFFER, DEFAULT_LIGHT_CAMERA_BUFFER },
			"shadow_fs", { }, { }, ResourceTag::CodeOwned | ResourceTag::Default);
	}
	{
		ShaderProgramDescription spd;
		spd.BehavesAsOpaqueGeometry()->IgnoresDepth()->AsLineList();
		ctx->CreateShaderProgram("Wireframe", spd, RP::DEBUG_PASS,
			"debug_collider_vs", { DEFAULT_TRANSFORM_BUFFER, DEFAULT_OUT_PIB_BUFFER, DEFAULT_CAMERA_BUFFER },
			"debug_collider_fs", { }, { }, ResourceTag::CodeOwned | ResourceTag::Default);
	}
	{
		ShaderProgramDescription spd;
		// z=w в вершиннике даёт глубину РОВНО на клире, поэтому LESS не пройдёт.
		spd.BehavesAsOpaqueGeometry()->ReadsDepthOnly()->WithDepthCompare(SDL_GPU_COMPAREOP_LESS_OR_EQUAL);
		ctx->CreateShaderProgram("Skybox", spd, RP::MAIN_PASS,
			"skybox_vs", { DEFAULT_CAMERA_BUFFER },
			"skybox_fs", { }, { }, ResourceTag::CodeOwned | ResourceTag::Default);
	}

	{
		ctx->CreateVertexShader("ui_vs", EnginePath("shaders_code/ui/ui.vert.hlsl").c_str(),
			POS_UV_NORM_POOL, { "POSITION", "UV" }, ResourceTag::CodeOwned | ResourceTag::Default);
		ShaderDefines ui_defines = kVariantDefines;
		ui_defines.push_back({ "UI_LINE_BREAK_CODE", std::to_string(UI_LINE_BREAK_CODE) + "u" });
		ctx->CreateFragmentShader("ui_fs", EnginePath("shaders_code/ui/ui.frag.hlsl").c_str(), ResourceTag::CodeOwned | ResourceTag::Default, ui_defines);

		ShaderProgramDescription spd;
		spd.BehavesAsUIOverlay();
		ctx->CreateShaderProgram("UI", spd, RP::UI_PASS,
			"ui_vs", { DEFAULT_TRANSFORM_BUFFER, DEFAULT_POSITION_INDEX_BUFFER, DEFAULT_INSTANCE_BUFFER,
			           UI_CLIP_RANK_BUFFER, UI_CLIP_INDEX_BUFFER, UI_CLIP_RECT_BUFFER },
			"ui_fs", { UI_TEXT_RANK_BUFFER, UI_TEXT_INDEX_BUFFER, UI_TEXT_BUFFER, UI_FONT_UVL_BUFFER,
			           DEFAULT_TEX_STATE_RANK_BUFFER, DEFAULT_TEX_STATE_INDEX_BUFFER, DEFAULT_TEX_STATE_BUFFER },
			{ TextureSlotRole::Albedo }, ResourceTag::CodeOwned | ResourceTag::Default);

		ctx->CreateFragmentShader("ui_nine_slice_fs", EnginePath("shaders_code/ui/nine_slice_surface.hlsl").c_str(),
			ResourceTag::CodeOwned | ResourceTag::Default);
		ctx->CreateShaderProgram("UINineSlice", spd, RP::UI_PASS,
			"ui_vs", { DEFAULT_TRANSFORM_BUFFER, DEFAULT_POSITION_INDEX_BUFFER, DEFAULT_INSTANCE_BUFFER,
			           UI_CLIP_RANK_BUFFER, UI_CLIP_INDEX_BUFFER, UI_CLIP_RECT_BUFFER },
			"ui_nine_slice_fs", { DEFAULT_TRANSFORM_BUFFER },
			{ TextureSlotRole::Albedo }, ResourceTag::CodeOwned | ResourceTag::Default);
	}

}

void DefaultShaderProgramSet::SetShadowBlurPrograms(EngineContext* ctx, LightDataModule* ldm)
{
    ShaderManager* sm = ctx->GetShaderManager();
    using namespace DefaultRenderPassNamespace;
    if (shadow_blur_inited) {
        Log::Warn("Shadow blur programs already initialized.");
        return;
    }

    auto moments_atlas = ctx->GetTextureAtlas(SHADOW_MOMENTS_ARRAY);
    auto blur_temp_atlas = ctx->GetTextureAtlas(SHADOW_MOMENTS_BLUR_TEMP);
    uint32_t LAYER_COUNT = moments_atlas->tci.layer_count_or_depth;

    for (uint32_t L = 0; L < LAYER_COUNT; ++L) {
        std::string name_h = "csp_shadow_blur_h_" + std::to_string(L);
        ComputeShaderProgram* csp_h = ctx->CreateComputeShaderProgram(name_h, "shadow_blur_h_cs",
            {},
            {},
            { { SHADOW_MOMENTS_BLUR_TEMP, 0, 0 } },
            {},
            { SHADOW_MOMENTS_ARRAY },
            SHADOW_BLUR_PASS, ResourceTag::CodeOwned | ResourceTag::Default);

        sm->CreateComputePushInstruction<ShadowBlurPassState>(name_h, "shadow_blur",
            [L](const PushConstantBinder& binder, ShadowBlurPassState data) {
            data.layerIndex = L;
            binder.Push(data);
        });
        sm->CreateDispatchInstruction<DummyDispatchData>(name_h,
            [L, blur_temp_atlas, ldm](DispatchSizeBinder& binder, DummyDispatchData) {
            if (ldm->IsShadowLayerUsed(binder.frame, L))
                binder.element_count = { blur_temp_atlas->tci.width, blur_temp_atlas->tci.height, 1 };
            else
                binder.element_count = { 0, 0, 0 };
        });

        std::string name_v = "csp_shadow_blur_v_" + std::to_string(L);
        ComputeShaderProgram* csp_v = ctx->CreateComputeShaderProgram(name_v, "shadow_blur_v_cs",
            {},
            {},
            { { SHADOW_MOMENTS_ARRAY, 0, L } },
            {},
            { SHADOW_MOMENTS_BLUR_TEMP },
            SHADOW_BLUR_PASS, ResourceTag::CodeOwned | ResourceTag::Default);

        sm->CreateDispatchInstruction<DummyDispatchData>(name_v,
            [L, moments_atlas, ldm](DispatchSizeBinder& binder, DummyDispatchData) {
            if (ldm->IsShadowLayerUsed(binder.frame, L))
                binder.element_count = { moments_atlas->tci.width, moments_atlas->tci.height, 1 };
            else
                binder.element_count = { 0, 0, 0 };
        });
    }

    shadow_blur_inited = true;
}

void DefaultShaderProgramSet::SetAOPrograms(EngineContext* ctx)
{
    ShaderManager* sm = ctx->GetShaderManager();
    using namespace DefaultRenderPassNamespace;
    using namespace DefaultBuffersNames;
    static bool inited = false;
    if (inited) { Log::Warn("AO shader programs already initialized."); return; }

    ctx->CreateComputeShaderProgram("ssao", "ssao_cs",
        {}, { DEFAULT_CAMERA_BUFFER },
        { { SSAO_TEXTURE, 0, 0 } },
        {},
        { std::string("main_depth") },
        AO_PASS, ResourceTag::CodeOwned | ResourceTag::Default);

    ctx->CreateComputeShaderProgram("ssao_blur_h", "ssao_blur_h_cs",
        {}, { DEFAULT_CAMERA_BUFFER },
        { { SSAO_TEMP, 0, 0 } },
        {},
        { SSAO_TEXTURE, std::string("main_depth") },
        AO_PASS, ResourceTag::CodeOwned | ResourceTag::Default);

    ctx->CreateComputeShaderProgram("ssao_blur_v", "ssao_blur_v_cs",
        {}, { DEFAULT_CAMERA_BUFFER },
        { { SSAO_TEXTURE, 0, 0 } },
        {},
        { SSAO_TEMP, std::string("main_depth") },
        AO_PASS, ResourceTag::CodeOwned | ResourceTag::Default);

    ctx->CreateComputeShaderProgram("ao_composite", "ao_composite_cs",
        {}, {},
        { { std::string("scene_hdr"), 0, 0 } },
        {},
        { SCENE_AMBIENT, SSAO_TEXTURE },
        AO_PASS, ResourceTag::CodeOwned | ResourceTag::Default);

    sm->RegisterPushKind<AOPassState>("ao", [](const PushConstantBinder& b, AOPassState st) {
        b.Push(AOParams{ st.radius, st.intensity, st.power, st.bias });
    });

    {
        TextureAtlas* ao_tex = ctx->GetTextureAtlas(SSAO_TEXTURE);
        TextureAtlas* ao_tmp = ctx->GetTextureAtlas(SSAO_TEMP);
        TextureAtlas* hdr    = ctx->GetTextureAtlas(std::string("scene_hdr"));

        sm->CreateDispatchInstruction<DummyDispatchData>("ssao", [ao_tex](DispatchSizeBinder& b, DummyDispatchData) {
            b.element_count = { ao_tex->tci.width, ao_tex->tci.height, 1 };
        });
        sm->CreateDispatchInstruction<DummyDispatchData>("ssao_blur_h", [ao_tmp](DispatchSizeBinder& b, DummyDispatchData) {
            b.element_count = { ao_tmp->tci.width, ao_tmp->tci.height, 1 };
        });
        sm->CreateDispatchInstruction<DummyDispatchData>("ssao_blur_v", [ao_tex](DispatchSizeBinder& b, DummyDispatchData) {
            b.element_count = { ao_tex->tci.width, ao_tex->tci.height, 1 };
        });
        sm->CreateDispatchInstruction<DummyDispatchData>("ao_composite", [hdr](DispatchSizeBinder& b, DummyDispatchData) {
            b.element_count = { hdr->tci.width, hdr->tci.height, 1 };
        });
    }

    inited = true;
}

void DefaultShaderProgramSet::SetFroxelFogPrograms(EngineContext* ctx)
{
    ShaderManager* sm = ctx->GetShaderManager();
    using namespace DefaultRenderPassNamespace;
    using namespace DefaultBuffersNames;
    static bool inited = false;
    if (inited) { Log::Warn("Froxel fog shader programs already initialized."); return; }

    const ResourceTag tags = ResourceTag::CodeOwned | ResourceTag::Default;

    ctx->CreateComputeShaderProgram("froxel_inject", "froxel_inject_cs",
        {}, { DEFAULT_CAMERA_BUFFER, DEFAULT_LIGHT_BUFFER, DEFAULT_LIGHT_CAMERA_BUFFER },
        { { FROXEL_VOLUME, 0, 0 } },
        {},
        { SHADOW_DEPTH_FLAT_ARRAY },
        FROXEL_FOG_PASS, tags);

    ctx->CreateComputeShaderProgram("froxel_accumulate", "froxel_accumulate_cs",
        {}, {},
        { { FROXEL_VOLUME_ACCUMULATED, 0, 0 } },
        {},
        { FROXEL_VOLUME },
        FROXEL_FOG_PASS, tags);

    ctx->CreateComputeShaderProgram("froxel_apply", "froxel_apply_cs",
        {}, { DEFAULT_CAMERA_BUFFER },
        { { std::string("scene_hdr"), 0, 0 } },
        {},
        { std::string("main_depth"), FROXEL_VOLUME_ACCUMULATED },
        FROXEL_FOG_PASS, tags);

    sm->RegisterPushKind<FroxelFogPassState>("froxel_fog", [](const PushConstantBinder& binder, FroxelFogPassState state) {
        binder.Push(state);
    });

    {
        TextureAtlas* froxel_volume = ctx->GetTextureAtlas(FROXEL_VOLUME);
        TextureAtlas* hdr           = ctx->GetTextureAtlas(std::string("scene_hdr"));

        sm->CreateDispatchInstruction<DummyDispatchData>("froxel_inject", [froxel_volume](DispatchSizeBinder& binder, DummyDispatchData) {
            binder.element_count = { froxel_volume->tci.width, froxel_volume->tci.height, froxel_volume->tci.layer_count_or_depth };
        });
        sm->CreateDispatchInstruction<DummyDispatchData>("froxel_accumulate", [froxel_volume](DispatchSizeBinder& binder, DummyDispatchData) {
            binder.element_count = { froxel_volume->tci.width, froxel_volume->tci.height, 1 };
        });
        sm->CreateDispatchInstruction<DummyDispatchData>("froxel_apply", [hdr](DispatchSizeBinder& binder, DummyDispatchData) {
            binder.element_count = { hdr->tci.width, hdr->tci.height, 1 };
        });
    }

    inited = true;
}

void DefaultShaderProgramSet::SetBloomPrograms(EngineContext* ctx)
{
    ShaderManager* sm = ctx->GetShaderManager();
    using namespace DefaultRenderPassNamespace;
    static bool inited = false;
    if (inited) { Log::Warn("Bloom shader programs already initialized."); return; }

    auto L = [](uint32_t i) { return "bloom_L" + std::to_string(i); };

    ComputeShaderProgram* p = ctx->CreateComputeShaderProgram(
        "bloom_down_0", "bloom_prefilter_cs",
        {}, {},
        { { L(0), 0, 0 } },
        {},
        { std::string("scene_hdr"), std::string("scene_emission") },
        BLOOM_PASS, ResourceTag::CodeOwned | ResourceTag::Default);
    sm->RegisterPushKind<BloomPassState>("bloom_prefilter", [](const PushConstantBinder& b, BloomPassState st) {
        BloomParams d{};
        d.threshold = st.threshold;
        d.knee      = st.knee;
        d.intensity = st.scene_contribution;
        d.clampMax  = st.halo_clamp;
        d.useKaris  = st.karis_prefilter;
        b.Push(d);
    });
    {
        TextureAtlas* dst = ctx->GetTextureAtlas(L(0));
        sm->CreateDispatchInstruction<BloomPassState>("bloom_down_0",[dst](DispatchSizeBinder& b, BloomPassState st) {
            if (st.glow_intensity > 0.0f) b.element_count = { dst->tci.width, dst->tci.height, 1 };
        });
    }

    sm->RegisterPushKind<BloomPassState>("bloom_down", [](const PushConstantBinder& b, BloomPassState st) {
        BloomParams d{}; d.useKaris = st.karis_down; b.Push(d);
    });
    for (uint32_t i = 1; i < BLOOM_LEVELS; ++i) {
        const std::string down_name = "bloom_down_" + std::to_string(i);
        ComputeShaderProgram* p = ctx->CreateComputeShaderProgram(
            down_name, "bloom_down_cs",
            {}, {},
            { { L(i), 0, 0 } },
            {},
            { L(i - 1) },
            BLOOM_PASS, ResourceTag::CodeOwned | ResourceTag::Default);
        TextureAtlas* dst = ctx->GetTextureAtlas(L(i));
        sm->CreateDispatchInstruction<BloomPassState>(down_name,[dst](DispatchSizeBinder& b, BloomPassState st) {
            if (st.glow_intensity > 0.0f) b.element_count = { dst->tci.width, dst->tci.height, 1 };
        });
    }

    for (int i = (int)BLOOM_LEVELS - 2; i >= 0; --i) {
        const std::string up_name = "bloom_up_" + std::to_string(i);
        ComputeShaderProgram* p = ctx->CreateComputeShaderProgram(
            up_name, "bloom_up_cs",
            {}, {},
            { { .texture_atlas = L((uint32_t)i), .need_simultaneous = true } },
            {},
            { L((uint32_t)i + 1) },
            BLOOM_PASS, ResourceTag::CodeOwned | ResourceTag::Default);
        TextureAtlas* dst = ctx->GetTextureAtlas(L((uint32_t)i));
        sm->CreateDispatchInstruction<BloomPassState>(up_name,[dst](DispatchSizeBinder& b, BloomPassState st) {
            if (st.glow_intensity > 0.0f) b.element_count = { dst->tci.width, dst->tci.height, 1 };
        });
    }

    {
        auto dst = ctx->GetTextureAtlas(std::string("scene_hdr"));
        ComputeShaderProgram* p = ctx->CreateComputeShaderProgram(
            "bloom_composite", "bloom_composite_cs",
            {}, {},
            { { std::string("scene_hdr"), 0, 0 } },
            {},
            { L(0) },
            BLOOM_PASS, ResourceTag::CodeOwned | ResourceTag::Default);
        sm->RegisterPushKind<BloomPassState>("bloom_composite", [](const PushConstantBinder& b, BloomPassState st) {
            BloomParams d{};
            d.intensity = st.glow_intensity;
            b.Push(d);
        });
        sm->CreateDispatchInstruction<BloomPassState>("bloom_composite",[dst](DispatchSizeBinder& b, BloomPassState) {
            b.element_count = { dst->tci.width, dst->tci.height, 1 };
        });
    }

    inited = true;
}

namespace {
    struct alignas(16) CullScatterPush {
        uint32_t range_start, range_count, num_blocks, out_base;
        uint32_t out_capacity, cnt_base, group_level_count, target_height;
        float    min_screen_radius_px;
        uint32_t pad[3];
    };

    struct alignas(16) CullFixupPush {
        uint32_t num_blocks, cmd_base, commands, first_cmd;
        uint32_t out_base, out_capacity, cnt_base, group_level_count;
    };

    struct alignas(16) CullClearPush {
        uint32_t total;
        uint32_t pad[3];
    };
}

void DefaultShaderProgramSet::SetCullingPrograms(EngineContext* ctx, CullingDataModule* culling_module)
{
    namespace RP = DefaultRenderPassNamespace;
    using namespace DefaultBuffersNames;
    ShaderManager* shader_manager = ctx->GetShaderManager();
    const ResourceTag tags = ResourceTag::CodeOwned | ResourceTag::Default;

    ctx->CreateComputeShader("culling_clear_cs",   EnginePath("shaders_code/comp/culling_clear.comp.hlsl").c_str(), tags);
    ctx->CreateComputeShader("culling_scatter_cs", EnginePath("shaders_code/comp/culling_scatter.comp.hlsl").c_str(), tags);
    ctx->CreateComputeShader("culling_fixup_cs",   EnginePath("shaders_code/comp/culling_fixup.comp.hlsl").c_str(), tags,
        { { "GROUP_LEVEL_BITS", std::to_string(kGroupLevelBits) } });

    ctx->CreateComputeShaderProgram("csp_cull_clear", "culling_clear_cs", { DEFAULT_CULL_COUNTERS_BUFFER }, {}, {}, {}, {}, RP::CULLING_PASS, tags);
    shader_manager->RegisterPushKind<RP::CullingPassState>("cull_clear",
        [culling_module](const PushConstantBinder& binder, RP::CullingPassState) {
            binder.Push(CullClearPush{ culling_module->TotalCounters(binder.frame), {} });
        });
    shader_manager->CreateDispatchInstruction<RP::DummyDispatchData>("csp_cull_clear",
        [culling_module](DispatchSizeBinder& binder, RP::DummyDispatchData) {
            binder.Dispatch(culling_module->TotalCounters(binder.frame));
        });

    const AtlasName player_target = "scene_hdr";
    AddPassCulling(ctx, culling_module, RP::SHADOW_PASS,      DEFAULT_LIGHT_CAMERA_BUFFER, DEFAULT_CAMERA_BUFFER, player_target, false);
    AddPassCulling(ctx, culling_module, RP::MAIN_PASS,        DEFAULT_CAMERA_BUFFER,       DEFAULT_CAMERA_BUFFER, player_target, true);
    AddPassCulling(ctx, culling_module, RP::TRANSPARENT_PASS, DEFAULT_CAMERA_BUFFER,       DEFAULT_CAMERA_BUFFER, player_target, false);
    AddPassCulling(ctx, culling_module, RP::DEBUG_PASS,       DEFAULT_CAMERA_BUFFER,       DEFAULT_CAMERA_BUFFER, player_target, false);
}

void DefaultShaderProgramSet::AddPassCulling(EngineContext* ctx, CullingDataModule* culling_module,
                                             const RenderPassName& pass_name, BufferDataName camera_buffer,
                                             BufferDataName lod_camera_buffer, const AtlasName& lod_target, bool player_view)
{
    namespace RP = DefaultRenderPassNamespace;
    using namespace DefaultBuffersNames;
    ShaderManager* shader_manager = ctx->GetShaderManager();
    const ResourceTag tags = ResourceTag::CodeOwned | ResourceTag::Default;

    RenderPassStep* render_pass = ctx->GetPassManager()->GetRenderPassStep(pass_name);
    if (!render_pass) return;
    TextureAtlas* lod_atlas = ctx->GetTextureAtlas(lod_target);
    if (!lod_atlas) Log::Error("AddPassCulling: pass '{}': LOD target atlas '{}' not found", pass_name, lod_target);

    const std::string scatter_program = "csp_cull_scatter_" + pass_name;
    const ComputeShaderProgram* scatter = ctx->CreateComputeShaderProgram(scatter_program, "culling_scatter_cs",
        { DEFAULT_OUT_PIB_BUFFER, DEFAULT_CULL_COUNTERS_BUFFER },
        { DEFAULT_POSITION_INDEX_BUFFER, DEFAULT_CULL_RECORD_TO_GROUP_BUFFER, DEFAULT_CULL_GROUP_LAYOUT_BUFFER,
          DEFAULT_CULL_MODEL_BUFFER, DEFAULT_TRANSFORM_BUFFER, camera_buffer, lod_camera_buffer },
        {}, {}, {}, RP::CULLING_PASS, tags);
    shader_manager->CreateComputePushInstruction<RP::CullingPassState>(scatter_program, "cull_scatter",
        [culling_module, render_pass, lod_atlas, player_view](const PushConstantBinder& binder, RP::CullingPassState culling_state) {
            const CullPassLayout& pass_layout = culling_module->Pass(binder.frame, render_pass->ordinal);
            CullScatterPush push{};
            push.range_start = pass_layout.first_pib;
            push.range_count = pass_layout.records;
            push.num_blocks = pass_layout.blocks;
            push.out_base = pass_layout.out_base;
            push.out_capacity = pass_layout.out_capacity;
            push.cnt_base = pass_layout.cnt_base;
            push.group_level_count = pass_layout.group_level_count;
            push.target_height = lod_atlas->tci.height;
            push.min_screen_radius_px = player_view ? culling_state.min_screen_radius_px : 0.0f;
            binder.Push(push);
        });
    shader_manager->CreateDispatchInstruction<RP::DummyDispatchData>(scatter_program,
        [culling_module, render_pass](DispatchSizeBinder& binder, RP::DummyDispatchData) {
            const CullPassLayout& pass_layout = culling_module->Pass(binder.frame, render_pass->ordinal);
            binder.Dispatch(pass_layout.blocks ? pass_layout.records : 0u);
        });

    const std::string fixup_program = "csp_cull_fixup_" + pass_name;
    const ComputeShaderProgram* fixup = ctx->CreateComputeShaderProgram(fixup_program, "culling_fixup_cs",
        { BatchBuilder::INDIRECT_BUFFER },
        { DEFAULT_CULL_COMMAND_TO_GROUP_LEVEL_BUFFER, DEFAULT_CULL_GROUP_LAYOUT_BUFFER, DEFAULT_CULL_COUNTERS_BUFFER },
        {}, {}, {}, RP::CULLING_PASS, tags);
    shader_manager->CreateComputePushInstruction<RP::CullingPassState>(fixup_program, "cull_fixup",
        [culling_module, render_pass](const PushConstantBinder& binder, RP::CullingPassState) {
            const CullPassLayout& pass_layout = culling_module->Pass(binder.frame, render_pass->ordinal);
            binder.Push(CullFixupPush{ pass_layout.blocks, pass_layout.cmd_base, pass_layout.commands, pass_layout.first_cmd,
                                       pass_layout.out_base, pass_layout.out_capacity, pass_layout.cnt_base, pass_layout.group_level_count });
        });
    shader_manager->CreateDispatchInstruction<RP::DummyDispatchData>(fixup_program,
        [culling_module, render_pass](DispatchSizeBinder& binder, RP::DummyDispatchData) {
            const CullPassLayout& pass_layout = culling_module->Pass(binder.frame, render_pass->ordinal);
            binder.Dispatch(pass_layout.blocks * pass_layout.commands);
        });
    if (scatter && fixup) culling_module->MarkCulled(ctx->GetPassManager()->RenderPassIdOf(pass_name));
}

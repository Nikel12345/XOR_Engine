#include "PCH.h"
#include "QueueManager.h"
#include "Engine.h"
#include "EngineProfiler.h"
#include "BufferManager.h"
#include "TextureManager.h"
#include "PipeManager.h"
#include "ModelManager.h"
#include "TransferManager.h"
#include "SlotController.h"
#include "ThreadController.h"
#include "PassManager.h"
#include "ObjectManager.h"
#include "BatchBuilder.h"
#include "EngineContext.h"
#include "UI_Manager.h"
#include "InputManager.h"
#include "CameraManager.h"
#include "CameraStruct.h"
#include "DefaultRenderPassSet.h"
#include "DefaultResourceSet.h"
#include "UI_ImGui.h"
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"
#include "LightDataModule.h"
#include "LightSystem.h"
#include "TransformHierarchySystem.h"

void Engine::TickFunc()
{
	input_manager->StampSDL_Input();
	ui_manager->HandleInput(input_manager, UI_ImGui::WantCaptureMouse());
	ui_manager->ExecuteClicks();
	input_manager->ExecuteCommands(engine_context);
	game_iterate();
	DrainSettings();

	{
		PROF_SCOPE(Sim, " ui_emit");
		ui_manager->ApplyDirtyBindings(font_manager, scene_swap_mutex);
		ui_manager->Emit(engine_context, GetWindowWidth(), GetWindowHeight());
	}

	if (SceneData* scene = object_manager->GetActiveScene()) {
		PROF_SCOPE(Sim, " engine_systems");
		LightSystem::Tick(object_manager, scene);
		transform_hierarchy->Tick(object_manager, scene);
	}
	ui_manager->SaveSettings();
}

void Engine::PrepareFunc(uint8_t slot)
{
	buffer_manager->logic_index = slot;

	if (Camera* cam = camera_manager->GetActiveCamera()) {
		const float h = GetWindowHeight();
		if (h > 0.0f) cam->SetAspect(GetWindowWidth() / h);
	}

	{
		PROF_SCOPE(Sim, " trash+reclaim");
		const uint64_t fences_done = slot_controller->RenderFencesDone();
		buffer_manager->TrashBuffers(fences_done);
		texture_manager->TrashGrownTextures(fences_done);
		model_manager->ReclaimRanges();
	}

	{
		PROF_SCOPE(Sim, " bake_gpu_resources");
		buffer_manager->BakePending();
		texture_manager->BakePending();
	}

	{
		PROF_SCOPE(Sim, " pipelines (create g+c)");
		engine_context->CreateGraphicsPipelines();
		engine_context->CreateComputePipelines();
	}

	{
		PROF_SCOPE(Sim, " request_uploads");
		engine_context->RequestUploads();
	}

	{
		PROF_SCOPE(Sim, " pack_atlases");
		texture_manager->PackAtlases();
	}

	{
		PROF_SCOPE(Sim, " pack_models");
		model_manager->PackModels();
	}

	// Запись идёт на графическую очередь, так что fence этого CB стопит поток рендера
	// Контролируется гейтом
	if (texture_manager->IsDirty()) {
		PROF_SCOPE(Sim, " tex_upload (upload+mips+preview)");
		RenderCommandBuffer tex_cb = queue_manager->GetRenderQueue().AcquireCommandBuffer();
		TextureCopyPass tex_cp = tex_cb.BeginTextureCopyPass();
		texture_manager->GrowAtlases(tex_cp.Raw());
		TransferBufferData* tex_tbd = texture_manager->ExecuteUploadTasks(tex_cp.Raw(), transfer_manager);
		tex_cp.End();
		texture_manager->GenerateMipmaps(tex_cb.Raw());
		texture_manager->BlitPendingPreviews(tex_cb.Raw());

		// Текстурные задачи ставятся в PackAtlases независимо от DISABLE_UPLOAD, и без забора их
		// векторы растут без границ.
		if (DISABLE_UPLOAD) {
			tex_cb.Cancel();
			transfer_manager->ReleaseTB(tex_tbd);
		}
		else {
			pending_texture_tbs[slot] = tex_tbd;
			slot_controller->PushUploadFence(slot, tex_cb.SubmitAndAcquireFence());
		}
	}

	{
		PROF_SCOPE(Sim, " update_render_batches");
		batch_builder->UpdateRenderBatches(pipe_manager, pass_manager, object_manager, texture_manager, shader_manager, buffer_manager,
			model_manager, material_manager, draw_population, object_manager->GetActiveScene());
	}

	{
		PROF_SCOPE(Sim, " build_compute_batches");
		batch_builder->BuildComputeBatches(pass_manager, pipe_manager, shader_manager, buffer_manager, texture_manager);
	}

	{
		PROF_SCOPE(Sim, " stamps (epoch/layout/compute/shadow/regions)");
		slot_controller->StampSlotEpoch(slot, batch_builder->RebuildEpoch());

		batch_builder->StampLayoutSnapshot(slot);
		batch_builder->StampComputeSnapshot(slot);
		light_data_module->StampShadowCameras(object_manager, object_manager->GetActiveScene(), slot);

		pass_manager->StampRegions(slot, batch_builder->AskLayout(slot));
		pass_manager->StampComputeLayout(slot, batch_builder->AskComputeLayout(slot));
	}

	{
		PROF_SCOPE(Sim, " prepass_undepended (submit uploads)");
		PrepareFuncPrepassUndepended(slot);
	}
	//PrepareFuncPrepassDepended(slot);
	//auto r1 = PrepareFuncPrepassDepended_Original(slot);
	//auto r2 = PrepareFuncPrepassDepended_Optimized(slot);
	//g_stats_orig.Add(r1);
	//g_stats_opt.Add(r2);
	//if (++g_stat_calls % PRINT_EVERY == 0) {
	//	g_stats_orig.Print();
	//	g_stats_opt.Print();
	//	auto o = g_stats_orig.TotalAgg();
	//	auto p = g_stats_opt.TotalAgg();
	//	printf("\n▶ avg: %+lld µs (%+.1f%%)   p95: %+lld µs (%+.1f%%)   [%d вызовов]\n",
	//		o.avg - p.avg, 100.0 * (o.avg - p.avg) / o.avg,
	//		o.p95 - p.p95, 100.0 * (o.p95 - p.p95) / o.p95,
	//		g_stat_calls);
	//}
}

void Engine::PrepareFuncPrepassUndepended(uint8_t slot)
{
	if (DISABLE_UPLOAD) {
		UploadCommandBuffer cb = queue_manager->GetUploadQueue().AcquireCommandBuffer();
		UploadCopyPass cp = cb.BeginBufferCopyPass();
		TransferBufferData* tbd;
		{
			PROF_SCOPE(Sim, "  exec_update_instructions (total)");
			tbd = buffer_manager->ExecuteUpdateInstructions(cp.Raw(), transfer_manager);
		}
		if (model_manager->CommitUploadTasks()) batch_builder->SetDirtyBatches(true);
		cp.End();
		cb.Cancel();
		transfer_manager->ReleaseTB(tbd);
		slot_controller->SetSlotState(slot, SlotState::UPLOADING);
		slot_controller->SetSlotState(slot, SlotState::PREPARED);
		return;
	}

	UploadCommandBuffer upload_cb = queue_manager->GetUploadQueue().AcquireCommandBuffer();
	UploadCopyPass upload_cp = upload_cb.BeginBufferCopyPass();

	TransferBufferData* undepended_tbd;
	{
		PROF_SCOPE(Sim, "  exec_update_instructions (total)");
		pending_upload_tbs[slot] = buffer_manager->ExecuteUpdateInstructions(upload_cp.Raw(), transfer_manager);
	}
	if (model_manager->CommitUploadTasks()) batch_builder->SetDirtyBatches(true);
	{
		PROF_SCOPE(Sim, "  exec_upload_tasks (buffers)");
		buffer_manager->ExecuteUploadTasks(upload_cp.Raw(), slot);
		upload_cp.End();

		slot_controller->PushUploadFence(slot, upload_cb.SubmitAndAcquireFence());
	}

	slot_controller->GetSlotsData()[slot].upload.submit_time = Prof::Clock::now();
	slot_controller->SetSlotState(slot, SlotState::UPLOADING);
}

void Engine::UploadFunc(uint8_t slot)
{
	SlotData* slots = slot_controller->GetSlotsData();
	SlotData& sd = slots[slot];

	if (sd.upload.Empty()) return;

	auto t_wait = Prof::Clock::now();
	SDL_WaitForGPUFences(dev, true, sd.upload.items, sd.upload.count);
	double wait_ms = Prof::MsSince(t_wait);
	double upload_ms = Prof::MsSince(sd.upload.submit_time);
	for (uint8_t i = 0; i < sd.upload.count; ++i)
		SDL_ReleaseGPUFence(dev, sd.upload.items[i]);
	sd.upload.Clear();

	transfer_manager->MarkReturnable(pending_upload_tbs[slot]);
	pending_upload_tbs[slot] = nullptr;
	transfer_manager->MarkReturnable(pending_texture_tbs[slot]);
	pending_texture_tbs[slot] = nullptr;

	slot_controller->SetSlotState(slot, SlotState::PREPARED);

	Prof::Upload().Add("upload_gpu (submit->fence, GPU upload)", upload_ms);
	Prof::Upload().Add("upload_fence_wait (CPU blocked)", wait_ms);
	PROF_FRAME(Upload);
}

void Engine::ComputeFunc(uint8_t slot)
{
	slot_controller->SetSlotState(slot, SlotState::COMPUTING);

	{
		ComputeCommandBuffer ccb = queue_manager->GetComputeQueue().AcquireCommandBuffer();
		pass_manager->ExecutePrepassesSteps(ccb.Raw(), slot);
		SDL_GPUFence* cull_fence = ccb.SubmitAndAcquireFence();
		SDL_WaitForGPUFences(dev, true, &cull_fence, 1);
		SDL_ReleaseGPUFence(dev, cull_fence);
	}

	slot_controller->SetSlotState(slot, SlotState::COMPUTED);
}

void Engine::PrepareFuncPrepassDepended(uint8_t slot)
{
	SDL_GPUCommandBuffer* cb0 = SDL_AcquireGPUCommandBuffer(dev);
	SDL_GPUCopyPass* cp0 = SDL_BeginGPUCopyPass(cb0);

	TransferBufferData* prepass_tbd = buffer_manager->ExecutePrePassUpdateInstruction(cp0, transfer_manager);
	buffer_manager->ExecutePrePassUploadTasks(cp0, slot);

	SDL_EndGPUCopyPass(cp0);
	SDL_GPUFence* prepass_task_fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cb0);

	SDL_WaitForGPUFences(dev, true, &prepass_task_fence, 1);
	SDL_ReleaseGPUFence(dev, prepass_task_fence);
	transfer_manager->ReleaseTB(prepass_tbd);


	SDL_GPUCommandBuffer* cb1 = SDL_AcquireGPUCommandBuffer(dev);

	pass_manager->ExecutePrepassesSteps(cb1, slot);

	SDL_GPUFence* prepass_fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cb1);
	SDL_WaitForGPUFences(dev, true, &prepass_fence, 1);
	SDL_ReleaseGPUFence(dev, prepass_fence);


	SDL_GPUCommandBuffer* cb2 = SDL_AcquireGPUCommandBuffer(dev);
	SDL_GPUCopyPass* cp2 = SDL_BeginGPUCopyPass(cb2);

	TransferBufferData* readback_tbd = buffer_manager->ExecuteReadBackInstructionsSize(transfer_manager);
	buffer_manager->ExecuteDownloadTasks(cp2, slot);

	SDL_EndGPUCopyPass(cp2);
	SDL_GPUFence* download_fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cb2);
	SDL_WaitForGPUFences(dev, true, &download_fence, 1);
	SDL_ReleaseGPUFence(dev, download_fence);


	buffer_manager->ExecuteReadBackInstructionsReader();
	transfer_manager->ReleaseTB(readback_tbd);


	SDL_GPUCommandBuffer* cb3 = SDL_AcquireGPUCommandBuffer(dev);
	SDL_GPUCopyPass* cp3 = SDL_BeginGPUCopyPass(cb3);
	TransferBufferData* postreadback_tbd = buffer_manager->ExecutePostReadbackInstructions(cp3, transfer_manager);
	buffer_manager->ExecutePostreadBackUploadTasks(cp3, slot);
	SDL_EndGPUCopyPass(cp3);

	SDL_GPUFence* postreadbackUI_fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cb3);
	SDL_WaitForGPUFences(dev, true, &postreadbackUI_fence, 1);
	SDL_ReleaseGPUFence(dev, postreadbackUI_fence);
	transfer_manager->ReleaseTB(postreadback_tbd);
}

bool Engine::RenderFunc(uint8_t slot)
{
	std::lock_guard<std::mutex> scene_guard(scene_swap_mutex);

	// Ранний выход по свопчейну Pop не выполнит — стек чистит Frame() на границе итерации.
	const size_t prof_render_cpu = Prof::Render().Push("render_cpu (RenderFunc: recording+submit)");
	auto t_frame = Prof::Clock::now();

	if (size_state.present_modes_stale.exchange(false, std::memory_order_relaxed)) {
		uint32_t supported_present_modes = 0;
		for (SDL_GPUPresentMode mode : { SDL_GPU_PRESENTMODE_VSYNC, SDL_GPU_PRESENTMODE_IMMEDIATE, SDL_GPU_PRESENTMODE_MAILBOX })
			if (SDL_WindowSupportsGPUPresentMode(dev, win, mode)) supported_present_modes |= 1u << mode;
		size_state.supported_present_modes.store(supported_present_modes, std::memory_order_relaxed);
	}

	// Отказ режим не откатывает: повтор каждый кадр давал бы Warn на кадр. Если отказ — по поддержке (она
	// сменилась после опроса маски), SDL остался на старом режиме, а переменная до следующей смены
	// показывает новый.
	const SDL_GPUPresentMode present_mode = size_state.present_mode.load(std::memory_order_relaxed);
	if (present_mode != swapchain_present_mode) {
		if (!SDL_SetGPUSwapchainParameters(dev, win, swapchain_composition, present_mode)) {
			Log::Warn("Engine::RenderFunc: present mode '{}' is not applied: {}",
				DefaultSettingsNames::PresentModeName(present_mode), SDL_GetError());
			size_state.present_modes_stale.store(true, std::memory_order_relaxed);
		}
		swapchain_present_mode = present_mode;
	}

	RenderCommandBuffer cb = queue_manager->GetRenderQueue().AcquireCommandBuffer();

	Uint32 w = 0, h = 0;
	SDL_GPUTexture* tex = nullptr;

	if (!cb.AcquireSwapchainTexture(win, &tex, &w, &h)) {
		cb.Cancel();
		return false;
	}
	if (!tex) {
		cb.Cancel();
		return false;
	}

	// Инструкции зовутся безусловно каждый кадр — пересоздание гейтит сам таргет, сравнивая с применённым
	// (TextureManager::RecreateAtlasTexture).
	pass_manager->SetSwapchain(tex, w, h);
	const bool     fullscreen = EngineSizeState::Mode(size_state.window.load(std::memory_order_relaxed)) == WindowMode::Fullscreen;
	const uint64_t frame_size = size_state.frame_size.load(std::memory_order_relaxed);
	texture_manager->ExecuteResizeInstructions(fullscreen ? EngineSizeState::W(frame_size) : w,
	                                           fullscreen ? EngineSizeState::H(frame_size) : h);
	texture_manager->TrashTextures(slot_controller->RenderFencesDone());
	pass_manager->SetRenderFrame(slot, batch_builder->AskLayout(slot));
	pass_manager->ResolveAllTextureTargets();
	{
		PROF_SCOPE(Render, " execute_passes (command recording)");
		pass_manager->ExecutePassesSteps(cb.Raw(), slot);
	}

	{
		PROF_SCOPE(Render, " imgui (new frame + UI + draw)");
		BeginImGuiFrame();
		UI_ImGui::Iterate(engine_context);
		EndImGuiFrame();
		if (imgui_draw_data && imgui_draw_data->CmdListsCount > 0)
		{
			ImGui_ImplSDLGPU3_PrepareDrawData(imgui_draw_data, cb.Raw());

			SDL_GPUColorTargetInfo imgui_color_target = {};
			imgui_color_target.texture = tex;
			imgui_color_target.load_op = SDL_GPU_LOADOP_LOAD;
			imgui_color_target.store_op = SDL_GPU_STOREOP_STORE;
			imgui_color_target.cycle = false;

			SDL_GPURenderPass* imgui_rp = cb.BeginRenderPass(&imgui_color_target, 1, nullptr);
			ImGui_ImplSDLGPU3_RenderDrawData(imgui_draw_data, cb.Raw(), imgui_rp);
			SDL_EndGPURenderPass(imgui_rp);
		}
	}

	{
		auto t = Prof::Clock::now();
		SDL_GPUFence* fence = cb.SubmitAndAcquireFence();
		Prof::Render().Add(" submit_acquire_fence", Prof::MsSince(t));
		slot_controller->GetSlotsData()[slot].render.submit_time = Prof::Clock::now();
		slot_controller->SetRenderFence(slot, fence);
	}

	Prof::Render().Pop(prof_render_cpu, Prof::MsSince(t_frame));
	return true;
}

void Engine::FenceFunc(uint8_t slot) {
	SlotData* slots = slot_controller->GetSlotsData();
	SlotData& sd = slots[slot];

	if (sd.render.Empty()) return;

	SDL_GPUFence* fence = sd.render.items[0];

	auto t_wait = Prof::Clock::now();
	SDL_WaitForGPUFences(dev, true, &fence, 1);
	double wait_ms = Prof::MsSince(t_wait);

	double gpu_ms = Prof::MsSince(sd.render.submit_time);

	SDL_ReleaseGPUFence(dev, fence);
	sd.render.Clear();
	slot_controller->NotifyRenderFenceDone();

	slot_controller->SetSlotState(slot, SlotState::RENDERED);


	auto now = Prof::Clock::now();
	if (last_frame_done_valid) {
		double period_ms = std::chrono::duration<double, std::milli>(now - last_frame_done_time).count();
		Prof::Render().Add("= frame_period (fence->fence = 1/FPS)", period_ms);
	}
	last_frame_done_time = now;
	last_frame_done_valid = true;

	Prof::Render().Add("= gpu_frame (submit->fence, GPU work)", gpu_ms);
	Prof::Render().Add("= fence_wait (CPU blocked on GPU)", wait_ms);
	PROF_FRAME(Render);
}

void Engine::BeginImGuiFrame()
{
	ImGui_ImplSDLGPU3_NewFrame();
	// Main, ждущий этот замок, не прокачивает сообщения окна: вызов SDL, который ждёт main-поток, здесь
	// повесит оба потока.
	std::lock_guard<std::mutex> imgui_guard(imgui_input_mutex);
	ImGui_ImplSDL3_NewFrame();
	ImGui::NewFrame();
}

void Engine::EndImGuiFrame()
{
	ImGui::Render();
	imgui_draw_data = ImGui::GetDrawData();
}

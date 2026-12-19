#include "PCH.h"
#include "Engine.h"
#include "QueueManager.h"
#include "TransferManager.h"
#include "BufferManager.h"
#include "TextureManager.h"
#include "ShaderManager.h"
#include "PipeManager.h"
#include "ModelManager.h"
#include "PassManager.h"
#include "ObjectManager.h"
#include "CameraManager.h"
#include "SlotController.h"
#include "ThreadController.h"
#include "MaterialManager.h"
#include "InputManager.h"
#include "FontManager.h"
#include "TextureLoader.h"
#include "BatchBuilder.h"
#include "DrawPopulation.h"
#include "PIB_DataModule.h"
#include "CullingDataModule.h"
#include "TransformDataModule.h"
#include "InstanceDataModule.h"
#include "TextureStateDataModule.h"
#include "LightDataModule.h"
#include "TransformHierarchySystem.h"
#include "IndirectDataModule.h"
#include "UI_DataModule.h"
#include "UI_ClipDataModule.h"
#include "UI_Manager.h"
#include "EngineContext.h"
#include "DefaultUpdateSet.h"
#include "DefaultRenderPassSet.h"
#include "DefaultShaderSet.h"
#include "DefaultResourceSet.h"
#include "ComponentSerializer.h"
#include "BaseComponents.h"
#include "ParamsSpec.h"
#include "DefaultPoolSet.h"
#include "DefaultCommandSet.h"
#include "UI_ImGui.h"
#include <bit>
#include <charconv>
#include <filesystem>
#include <optional>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

namespace {

// Вложенных списков формат не знает: mat_lodL — список по части на элемент, а состояния — плоские
// списки, где к какой части относится состояние, говорит state_part.
auto MakeSaveRenderable(MaterialManager* mtm, ModelManager* mdm) {
return [mtm, mdm](Archetype& arch, size_t count, sheaf::Writer& w, std::vector<sheaf::Column>& out)
{
    const Renderable& r = arch.get_array<Renderable>()->data;
    const RenderableProxy def;
    auto column = [](std::string name, sheaf::Type type, uint8_t flags, uint32_t def_value) {
        sheaf::Column c;
        c.name = std::move(name); c.type = type; c.flags = flags; c.def = def_value;
        return c;
    };

    sheaf::Column vis = column("visible", sheaf::Type::Bool, 0, def.visible);
    sheaf::Column alp = column("alpha",   sheaf::Type::F32,  0, sheaf::Bits(def.alpha));
    sheaf::Column flg = column("flags",   sheaf::Type::U32,  0, def.flags);
    sheaf::Column mdl = column("model",   sheaf::Type::Str,  0, w.Intern(mdm->ModelNameOf(def.model)));
    for (size_t i = 0; i < count; ++i) {
        vis.values.push_back(r.visible[i] != 0);
        alp.values.push_back(sheaf::Bits(r.alpha[i]));
        flg.values.push_back(r.flags[i]);
        mdl.values.push_back(w.Intern(mdm->ModelNameOf(r.model[i])));
    }
    out.push_back(std::move(vis));
    out.push_back(std::move(alp));
    out.push_back(std::move(flg));
    out.push_back(std::move(mdl));

    for (uint32_t L = 0; L < MAX_MODEL_LODS; ++L) {
        sheaf::Column lod = column("mat_lod" + std::to_string(L), sheaf::Type::Str, sheaf::List | sheaf::Nullable, 0);
        bool any = false;
        for (size_t i = 0; i < count; ++i) {
            const uint32_t n = std::min(mdm->LevelCount(r.model[i]), MAX_MODEL_LODS);
            lod.lengths.push_back(safe_u32(r.materials[i].size()));
            for (const MaterialSlot& part : r.materials[i]) {
                const MaterialId m = L < n ? part.per_lod[L] : MaterialId{};
                lod.values.push_back(m ? w.Intern(mtm->MaterialNameOf(m)) : 0);
                lod.present.push_back(static_cast<bool>(m));
                any = any || static_cast<bool>(m);
            }
        }
        if (any || L == 0) out.push_back(std::move(lod));   // по длинам mat_lod0 загрузка узнаёт число частей
    }

    sheaf::Column st_part  = column("state_part",  sheaf::Type::U32, sheaf::List, 0);
    sheaf::Column st_role  = column("state_role",  sheaf::Type::U32, sheaf::List, 0);
    sheaf::Column st_value = column("state_value", sheaf::Type::U32, sheaf::List, 0);
    bool any_state = false;
    for (size_t i = 0; i < count; ++i) {
        uint32_t n = 0;
        for (size_t p = 0; p < r.materials[i].size(); ++p)
            for (const auto& [role, v] : r.materials[i][p].states) {
                st_part.values.push_back(safe_u32(p));
                st_role.values.push_back(safe_i_u32(static_cast<int>(role)));
                st_value.values.push_back(v);
                ++n;
            }
        st_part.lengths.push_back(n);
        st_role.lengths.push_back(n);
        st_value.lengths.push_back(n);
        any_state = any_state || n > 0;
    }
    if (!any_state) return;
    out.push_back(std::move(st_part));
    out.push_back(std::move(st_role));
    out.push_back(std::move(st_value));
};}

auto MakeLoadRenderable(MaterialManager* mtm, ModelManager* mdm) {
return [mtm, mdm](Archetype& arch, const sheaf::Component* comp, size_t count, std::span<const std::string> strings)
{
    arch.ensure_component<Renderable>();
    arch.get_array<Renderable>()->reserve(arch.entities.size());
    std::vector<RenderableProxy> rows(count);
    auto column = [comp](const std::string& name, sheaf::Type type, uint8_t flags) -> const sheaf::Column* {
        if (!comp) return nullptr;
        for (const sheaf::Column& c : comp->fields) {
            if (c.name != name) continue;
            if (c.type == type && c.flags == flags) return &c;
            Log::Warn("LoadScene: Renderable.{} in file has unexpected type - defaults kept", name);
            return nullptr;
        }
        return nullptr;
    };
    // Номер строки файла → id: одно имя повторяется у тысяч объектов, интернируется оно один раз.
    std::vector<ModelId>    model_of(strings.size());
    std::vector<MaterialId> material_of(strings.size());
    std::vector<uint8_t>    model_done(strings.size()), material_done(strings.size());
    auto model = [&](uint32_t s) {
        if (!model_done[s]) { model_of[s] = mdm->InternModel(strings[s]); model_done[s] = 1; }
        return model_of[s];
    };
    auto material = [&](uint32_t s) {
        if (!material_done[s]) { material_of[s] = mtm->InternMaterial(strings[s]); material_done[s] = 1; }
        return material_of[s];
    };

    if (const sheaf::Column* c = column("visible", sheaf::Type::Bool, 0))
        for (size_t i = 0; i < count; ++i) rows[i].visible = c->values[i] != 0;
    if (const sheaf::Column* c = column("alpha", sheaf::Type::F32, 0))
        for (size_t i = 0; i < count; ++i) rows[i].alpha = std::bit_cast<float>(c->values[i]);
    if (const sheaf::Column* c = column("flags", sheaf::Type::U32, 0))
        for (size_t i = 0; i < count; ++i) rows[i].flags = c->values[i];
    if (const sheaf::Column* c = column("model", sheaf::Type::Str, 0))
        for (size_t i = 0; i < count; ++i) rows[i].model = model(c->values[i]);

    for (uint32_t L = 0; L < MAX_MODEL_LODS; ++L) {
        const sheaf::Column* c = column("mat_lod" + std::to_string(L), sheaf::Type::Str, sheaf::List | sheaf::Nullable);
        if (!c) continue;
        size_t k = 0;
        for (size_t i = 0; i < count; ++i) {
            std::vector<MaterialSlot>& parts = rows[i].materials;
            const uint32_t n = c->lengths[i];
            if (parts.size() < n) parts.resize(n);
            for (uint32_t p = 0; p < n; ++p, ++k)
                if (c->present[k]) parts[p].per_lod[L] = material(c->values[k]);
        }
    }

    const sheaf::Column* st_part  = column("state_part",  sheaf::Type::U32, sheaf::List);
    const sheaf::Column* st_role  = column("state_role",  sheaf::Type::U32, sheaf::List);
    const sheaf::Column* st_value = column("state_value", sheaf::Type::U32, sheaf::List);
    if (st_part && st_role && st_value) {
        size_t kp = 0, kr = 0, kv = 0;
        for (size_t i = 0; i < count; ++i) {
            // Колонки разъехались (файл собран не движком) — лишнее молча отбрасываем.
            const uint32_t n = std::min({ st_part->lengths[i], st_role->lengths[i], st_value->lengths[i] });
            std::vector<MaterialSlot>& parts = rows[i].materials;
            for (uint32_t q = 0; q < n; ++q) {
                const uint32_t p = st_part->values[kp + q];
                if (p >= parts.size()) continue;
                parts[p].states.emplace_back(static_cast<TextureSlotRole>(safe_u32t_i(st_role->values[kr + q])),
                                             st_value->values[kv + q]);
            }
            kp += st_part->lengths[i];
            kr += st_role->lengths[i];
            kv += st_value->lengths[i];
        }
    }

    auto* a = arch.get_array<Renderable>();
    for (size_t i = 0; i < count; ++i) a->add(rows[i]);
};}

} // namespace


static void RegisterResourceComponentSpecs(MaterialManager* mtm, ModelManager* mdm)
{
	using enum FieldKind;
	ComponentSpecRegistry::Get().Register({ .name = "Renderable", .sig_type = typeid(Renderable),
		.add_default = AddDefaultSoA<Renderable, RenderableProxy>,
		.fields = {
			// Прямая запись флага не пометит население батчей, поэтому правка уходит командой.
			FieldSpec::Num("visible", Bool,
				[](Archetype& a, size_t i) -> double { return a.get_array<Renderable>()->data.visible[i]; },
				[](Archetype& a, size_t i, double v) { a.get_array<Renderable>()->data.visible[i] = v != 0.0 ? 1 : 0; },
				nullptr)
				.Cmd(CommandId::HideEntity),
			FieldSpec::Num("alpha", F32,
				[](Archetype& a, size_t i) -> double { return a.get_array<Renderable>()->data.alpha[i]; },
				[](Archetype& a, size_t i, double v) { a.get_array<Renderable>()->data.alpha[i] = static_cast<float>(v); },
				nullptr, 0, 1, 0.01f),
			FieldSpec::Num("flags", U32,
				[](Archetype& a, size_t i) -> double { return a.get_array<Renderable>()->data.flags[i]; },
				[](Archetype& a, size_t i, double v) { a.get_array<Renderable>()->data.flags[i] = static_cast<uint32_t>(v); },
				nullptr),
		},
		.custom_save = MakeSaveRenderable(mtm, mdm), .custom_load = MakeLoadRenderable(mtm, mdm) });
}

template <class Number>
static bool ReadNumber(const std::string& text, Number& number)
{
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
	return error == std::errc{} && end == text.data() + text.size();
}

void Engine::OnWindowChanged(uint64_t shown)
{
	int window_w = 0, window_h = 0;
	SDL_GetWindowSize(win, &window_w, &window_h);
	const SDL_WindowFlags window_flags = SDL_GetWindowFlags(win);
	const WindowMode      mode         = (window_flags & SDL_WINDOW_FULLSCREEN) ? WindowMode::Fullscreen
	                                   : (window_flags & SDL_WINDOW_BORDERLESS) ? WindowMode::Borderless
	                                                                            : WindowMode::Windowed;
	const uint64_t window = EngineSizeState::Pack(safe_i_u32(window_w), safe_i_u32(window_h), mode,
	                                              (window_flags & SDL_WINDOW_MAXIMIZED) != 0);
	size_state.window.store(window | (window != shown ? EngineSizeState::CHANGED : 0), std::memory_order_relaxed);
}

void Engine::DrainSettings()
{
	using namespace DefaultSettingsNames;
	const UIVarId fps_var       = ui_manager->VarIdOf(FPS_LIMIT);
	const UIVarId present_var   = ui_manager->VarIdOf(PRESENT_MODE);
	const UIVarId width_var     = ui_manager->VarIdOf(WINDOW_WIDTH);
	const UIVarId height_var    = ui_manager->VarIdOf(WINDOW_HEIGHT);
	const UIVarId mode_var      = ui_manager->VarIdOf(WINDOW_MODE);
	const UIVarId maximized_var = ui_manager->VarIdOf(WINDOW_MAXIMIZED);

	const uint32_t    fps_limit = thread_controller->FpsLimit();
	const std::string fps_text  = ui_manager->GetVar(fps_var);
	uint32_t fps = 0;
	if (!ReadNumber(fps_text, fps)) {
		Log::Warn("Engine::DrainSettings: {} '{}' is not a number - keeping {}", FPS_LIMIT, fps_text, fps_limit);
		ui_manager->SetVar(fps_var, fps_limit);
	}
	else if (fps != fps_limit) thread_controller->SetFpsLimit(fps);

	const SDL_GPUPresentMode present_mode = size_state.present_mode.load(std::memory_order_relaxed);
	const std::string        present_text = ui_manager->GetVar(present_var);
	if (present_text != PresentModeName(present_mode)) {
		std::optional<SDL_GPUPresentMode> wanted;
		for (SDL_GPUPresentMode mode : { SDL_GPU_PRESENTMODE_VSYNC, SDL_GPU_PRESENTMODE_IMMEDIATE, SDL_GPU_PRESENTMODE_MAILBOX })
			if (present_text == PresentModeName(mode)) wanted = mode;
		if (wanted && (size_state.supported_present_modes.load(std::memory_order_relaxed) & (1u << *wanted)))
			size_state.present_mode.store(*wanted, std::memory_order_relaxed);
		else {
			Log::Warn("Engine::DrainSettings: {} '{}' is not available - keeping '{}'",
				PRESENT_MODE, present_text, PresentModeName(present_mode));
			ui_manager->SetVar(present_var, PresentModeName(present_mode));
		}
	}

	// Пока поручение не выполнено, окно ещё старое или изменено наполовину: переменные сверяются с поручением,
	// а CHANGED ждёт, пока main не очистит ящик.
	const uint64_t request = size_state.window_request.load(std::memory_order_acquire);
	const uint64_t window  = request ? 0 : size_state.window.fetch_and(~EngineSizeState::CHANGED, std::memory_order_relaxed);
	if (window & EngineSizeState::CHANGED) {
		if (EngineSizeState::Mode(window) != WindowMode::Fullscreen) {
			ui_manager->SetVar(width_var,  EngineSizeState::W(window));
			ui_manager->SetVar(height_var, EngineSizeState::H(window));
			size_state.frame_size.store(EngineSizeState::Pack(EngineSizeState::W(window), EngineSizeState::H(window),
			                                                  WindowMode::Windowed, false), std::memory_order_relaxed);
		}
		ui_manager->SetVar(mode_var,      WindowModeName(EngineSizeState::Mode(window)));
		ui_manager->SetVar(maximized_var, EngineSizeState::Maximized(window) ? "on" : "off");
		return;
	}

	const uint64_t   target           = request ? request : window;
	const uint32_t   target_w         = EngineSizeState::W(target);
	const uint32_t   target_h         = EngineSizeState::H(target);
	const WindowMode target_mode      = EngineSizeState::Mode(target);
	const char*      target_maximized = EngineSizeState::Maximized(target) ? "on" : "off";

	const std::string maximized_text = ui_manager->GetVar(maximized_var);
	if (maximized_text != target_maximized) {
		Log::Warn("Engine::DrainSettings: {} is written by the window only - '{}' replaced with '{}'",
			WINDOW_MAXIMIZED, maximized_text, target_maximized);
		ui_manager->SetVar(maximized_var, target_maximized);
	}

	std::optional<WindowMode> mode;
	const std::string         mode_text = ui_manager->GetVar(mode_var);
	for (WindowMode candidate : { WindowMode::Windowed, WindowMode::Borderless, WindowMode::Fullscreen })
		if (mode_text == WindowModeName(candidate)) mode = candidate;
	if (!mode) {
		Log::Warn("Engine::DrainSettings: {} '{}' is not windowed, borderless or fullscreen - keeping '{}'",
			WINDOW_MODE, mode_text, WindowModeName(target_mode));
		ui_manager->SetVar(mode_var, WindowModeName(target_mode));
		mode = target_mode;
	}

	const uint64_t    frame_size  = size_state.frame_size.load(std::memory_order_relaxed);
	const std::string width_text  = ui_manager->GetVar(width_var);
	const std::string height_text = ui_manager->GetVar(height_var);
	uint32_t width = 0, height = 0;
	if (!ReadNumber(width_text, width) || !ReadNumber(height_text, height) || width == 0 || height == 0
		|| width > EngineSizeState::MAX_SIZE || height > EngineSizeState::MAX_SIZE) {
		width  = EngineSizeState::W(frame_size);
		height = EngineSizeState::H(frame_size);
		Log::Warn("Engine::DrainSettings: window size '{}' x '{}' is not two numbers from 1 to {} - keeping {} x {}",
			width_text, height_text, EngineSizeState::MAX_SIZE, width, height);
		ui_manager->SetVar(width_var,  width);
		ui_manager->SetVar(height_var, height);
	}
	if (width != EngineSizeState::W(frame_size) || height != EngineSizeState::H(frame_size))
		size_state.frame_size.store(EngineSizeState::Pack(width, height, WindowMode::Windowed, false),
		                            std::memory_order_relaxed);

	// Против поручения, не против окна: пока ящик не пуст, переменные размера не знают о ресайзе игрока, и
	// сверка с окном откатила бы его.
	const bool mode_changes = *mode != target_mode;
	const bool size_changes = *mode != WindowMode::Fullscreen && (width != target_w || height != target_h);
	if (!mode_changes && !size_changes) return;
	// Разворот — как у цели, без предсказания: предсказанный выход из разворота совпал бы с окном, CHANGED не
	// встал бы, и следующий тик принял бы оставшееся «on» за запись игры.
	size_state.window_request.store(EngineSizeState::Pack(width, height, *mode, EngineSizeState::Maximized(target)),
	                                std::memory_order_relaxed);
}

bool Engine::InitPlatform(const EngineConfig& cfg)
{
	if (!SDL_Init(SDL_INIT_VIDEO)) {
		Log::Warn("SDL_Init failed: {}", SDL_GetError());
		return false;
	}

	using namespace DefaultSettingsNames;
	uint32_t width = 0, height = 0;
	if (!ReadNumber(ui_manager->GetVar(ui_manager->VarIdOf(WINDOW_WIDTH)), width)
		|| !ReadNumber(ui_manager->GetVar(ui_manager->VarIdOf(WINDOW_HEIGHT)), height) || width == 0 || height == 0
		|| width > EngineSizeState::MAX_SIZE || height > EngineSizeState::MAX_SIZE) {
		width  = cfg.width;
		height = cfg.height;
	}
	WindowMode        window_mode = WindowMode::Windowed;
	const std::string mode_text   = ui_manager->GetVar(ui_manager->VarIdOf(WINDOW_MODE));
	for (WindowMode candidate : { WindowMode::Windowed, WindowMode::Borderless, WindowMode::Fullscreen })
		if (mode_text == WindowModeName(candidate)) window_mode = candidate;
	const bool maximized = ui_manager->GetVar(ui_manager->VarIdOf(WINDOW_MAXIMIZED)) == "on";

	SDL_WindowFlags window_flags = cfg.window_flags & ~(SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS | SDL_WINDOW_MAXIMIZED);
	if (maximized)                             window_flags |= SDL_WINDOW_MAXIMIZED;
	if (window_mode == WindowMode::Borderless) window_flags |= SDL_WINDOW_BORDERLESS;
	if (window_mode == WindowMode::Fullscreen) window_flags |= SDL_WINDOW_FULLSCREEN;
	win = SDL_CreateWindow(cfg.title, safe_u32t_i(maximized ? cfg.width : width), safe_u32t_i(maximized ? cfg.height : height),
	                       window_flags);
	if (!win) {
		Log::Warn("SDL_CreateWindow failed: {}", SDL_GetError());
		return false;
	}
	SDL_SyncWindow(win);
	size_state.frame_size.store(EngineSizeState::Pack(width, height, WindowMode::Windowed, false), std::memory_order_relaxed);
	OnWindowChanged(EngineSizeState::Pack(width, height, window_mode, maximized));

	// SDL включает depthBiasClamp только по запросу, а без неё ненулевой depth_bias_clamp у spd - ошибка валидации.
	VkPhysicalDeviceFeatures vk10_features{};
	vk10_features.depthBiasClamp = VK_TRUE;

	SDL_GPUVulkanOptions vk_options{};
	vk_options.vulkan_api_version = (cfg.vulkan_major << 22) | (cfg.vulkan_minor << 12);
	vk_options.vulkan_10_physical_device_features = &vk10_features;

	const SDL_PropertiesID dev_props = SDL_CreateProperties();
	SDL_SetBooleanProperty(dev_props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
	SDL_SetBooleanProperty(dev_props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, cfg.gpu_debug);
	SDL_SetPointerProperty(dev_props, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER, &vk_options);
	dev = SDL_CreateGPUDeviceWithProperties(dev_props);
	SDL_DestroyProperties(dev_props);
	if (!dev) {
		Log::Warn("SDL_CreateGPUDevice failed: {}", SDL_GetError());
		char msg[128];
		SDL_snprintf(msg, sizeof(msg),
			"No suitable GPU found: Vulkan %u.%u is required.\nUpdating the graphics driver may help.",
			cfg.vulkan_major, cfg.vulkan_minor);
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, cfg.title, msg, win);
		return false;
	}
	Log::Info("GPU backend: {}", SDL_GetGPUDeviceDriver(dev));
	if (!SDL_ClaimWindowForGPUDevice(dev, win)) {
		Log::Warn("SDL_ClaimWindowForGPUDevice failed: {}", SDL_GetError());
		return false;
	}
	SDL_SetGPUAllowedFramesInFlight(dev, BUFFERING_LEVEL);

	uint32_t supported_present_modes = 0;
	for (SDL_GPUPresentMode mode : { SDL_GPU_PRESENTMODE_VSYNC, SDL_GPU_PRESENTMODE_IMMEDIATE, SDL_GPU_PRESENTMODE_MAILBOX })
		if (SDL_WindowSupportsGPUPresentMode(dev, win, mode)) supported_present_modes |= 1u << mode;
	size_state.supported_present_modes.store(supported_present_modes, std::memory_order_relaxed);

	SDL_GPUPresentMode desired_mode = cfg.present_mode;
	const std::string  present_text = ui_manager->GetVar(ui_manager->VarIdOf(PRESENT_MODE));
	for (SDL_GPUPresentMode mode : { SDL_GPU_PRESENTMODE_VSYNC, SDL_GPU_PRESENTMODE_IMMEDIATE, SDL_GPU_PRESENTMODE_MAILBOX })
		if (present_text == PresentModeName(mode)) desired_mode = mode;
	SDL_GPUSwapchainComposition desired_comp = cfg.composition;
	if (!(supported_present_modes & (1u << desired_mode))) {
		Log::Warn("Present mode {} not supported - falling back to VSYNC", (int)desired_mode);
		desired_mode = SDL_GPU_PRESENTMODE_VSYNC;
	}
	if (!SDL_WindowSupportsGPUSwapchainComposition(dev, win, desired_comp)) {
		Log::Warn("Composition {} not supported - fallback to SDR", (int)desired_comp);
		desired_comp = SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
	}
	if (!SDL_SetGPUSwapchainParameters(dev, win, desired_comp, desired_mode))
		Log::Warn("Failed to set swapchain parameters: {}", SDL_GetError());
	else {
		swapchain_composition  = desired_comp;
		swapchain_present_mode = desired_mode;
		size_state.present_mode.store(desired_mode, std::memory_order_relaxed);
		Log::Info("Swapchain set: comp={}, mode={}", static_cast<int>(desired_comp), static_cast<int>(desired_mode));
	}

	return true;
}

Engine::Engine(const EngineConfig& cfg)
{
	ui_manager = new UI_Manager();
	ui_manager->LoadSettings(UserPath("config/settings.json"));
	DefaultResourceSet::SetDefaultSettings(ui_manager, cfg);
	if (!InitPlatform(cfg)) return;
	transfer_manager = new TransferManager(dev);
	queue_manager = new QueueManager(dev);
	buffer_manager = new BufferManager(dev);
	texture_manager = new TextureManager(dev);
	DefaultResourceSet::CreateDefaultBuffers(buffer_manager);
	DefaultResourceSet::CreateDefaultTextureResources(texture_manager);
	shader_manager = new ShaderManager(dev, "vulkan" + std::to_string(cfg.vulkan_major) + "." + std::to_string(cfg.vulkan_minor));
	pipe_manager = new PipeManager(dev, win);
	model_manager = new ModelManager();
	pass_manager = new PassManager();
	object_manager = new ObjectManager();
	camera_manager = new CameraManager();
	slot_controller = new SlotController();
	thread_controller = new ThreadController(slot_controller, cfg.frame_skip);
	thread_controller->SetFpsLimit(cfg.fps_limit);
	thread_controller->SetUpsLimit(cfg.ups_limit);
	material_manager = new MaterialManager();
	input_manager = new InputManager();
	texture_loader = new TextureLoader();
	font_manager = new FontManager();

	batch_builder = new BatchBuilder();
	draw_population = new DrawPopulation();

	pib_data_module = new PIB_DataModule();
	culling_data_module = new CullingDataModule();
	transform_data_module = new TransformDataModule();
	instance_data_module = new InstanceDataModule();
	light_data_module = new LightDataModule();
	indirect_data_module = new IndirectDataModule();
	tex_state_data_module = new TextureStateDataModule();
	ui_data_module = new UI_DataModule();
	ui_clip_data_module = new UI_ClipDataModule();
	transform_hierarchy = new TransformHierarchySystem();

	engine_context = new EngineContext(buffer_manager, texture_manager, pass_manager, material_manager, object_manager, shader_manager, model_manager, camera_manager, pipe_manager, batch_builder, texture_loader);
	engine_context->SetInputManager(input_manager);
	engine_context->SetDrawPopulation(draw_population);
	engine_context->SetFontManager(font_manager);
	engine_context->SetUIManager(ui_manager);
	engine_context->SetEngine(this);
	engine_context->CreateGeometryPool<PosUVNormal>(POS_UV_NORM_POOL);
	InitDefaultBufferUpdaters();
	InitPasses();
	DefaultCommandSet::SetAll(*input_manager);
	for (uint32_t id = 0; id < std::to_underlying(CommandId::COUNT); ++id)
		if (static_cast<CommandId>(id) != CommandId::None && !input_manager->HasCommand(static_cast<CommandId>(id)))
			Log::Error("CommandId {} has no handler: ExecuteCommands would drop such commands and leak their payload", id);
	RegisterBuiltinComponentSpecs();
	RegisterResourceComponentSpecs(material_manager, model_manager);
	RegisterBuiltinMaterialParamsSpecs();

	thread_controller->SetPrepareCallback([this](uint8_t slot){this->PrepareFunc(slot);});
	thread_controller->SetUploadCallback([this](uint8_t slot) {this->UploadFunc(slot); });
	thread_controller->SetComputeCallback([this](uint8_t slot) {this->ComputeFunc(slot); });
	thread_controller->SetRenderCallback(
		[this](uint8_t slot) {
			return this->RenderFunc(slot);
		}
	);
	thread_controller->SetFenceCallback([this](uint8_t slot) {this->FenceFunc(slot); });

	std::error_code config_error;
	std::filesystem::create_directories(UserPath("config"), config_error);
	if (config_error)
		Log::Warn("Engine: cannot create '{}': {} - editor layout and player settings will not be saved",
			UserPath("config"), config_error.message());
	UI_ImGui::Init(win, dev);
	DefaultResourceSet::SetDefaultResources(engine_context);
	DefaultShaderProgramSet::SetDefaultShaders(engine_context, light_data_module);
	DefaultShaderProgramSet::SetCullingPrograms(engine_context, culling_data_module);
	DefaultShaderProgramSet::SetBloomPrograms(engine_context);
	DefaultShaderProgramSet::SetAOPrograms(engine_context);
	DefaultShaderProgramSet::SetFroxelFogPrograms(engine_context);
	init_ok = true;
}

void Engine::InitDefaultBufferUpdaters()
{
	using namespace DefaultUpdateSet;

	SetDefaultCameraUpdater(*engine_context);
	SetDefaultPositionUpdater(*engine_context, transform_data_module);
	SetDefaultInstanceDataUpdater(*engine_context, instance_data_module);
	SetDefaultLightUpdater(*engine_context, light_data_module);
	SetDefaultPositionIndexUpdater(*engine_context, pib_data_module);
	SetDefaultLightCamerasUpdater(*engine_context, light_data_module);
	SetDefaultIndirectUpdater(*engine_context, indirect_data_module, light_data_module);
	SetDefaultCullingUpdaters(*engine_context, culling_data_module);

	SetDefaultTexStateChannel(*engine_context, tex_state_data_module);
	SetDefaultTexStateUpdater(*engine_context, tex_state_data_module);

	SetUITextUpdaters(*engine_context, ui_data_module, font_manager);
	SetUIClipUpdaters(*engine_context, ui_clip_data_module);
}

void Engine::InitPasses()
{
	using namespace DefaultRenderPassNamespace;

	{
		_SetDefaultCommonResources(engine_context, safe_f_u32(GetWindowWidth()), safe_f_u32(GetWindowHeight()));
		SetDefaultCullingPass(engine_context);
		SetDefaultShadowPCFRenderPass(engine_context, light_data_module);
		SetDefaultMainRenderPass(engine_context);
		SetDefaultAOPass(engine_context);
		SetTransparentPass(engine_context);
		SetDebugColliderPass(engine_context);
		SetDefaultBloomPass(engine_context);
		// Якорь у тумана тот же, что у bloom (DEBUG_PASS): созданный позже встаёт раньше, то есть до bloom.
		SetDefaultFroxelFogPass(engine_context, light_data_module);
		SetUIPass(engine_context);
		SetPresentPass(engine_context);
	}
}

void Engine::SetGameIterate(std::function<void()> cb)
{
	game_iterate = std::move(cb);
	thread_controller->SetGameIterationCallback([this] { TickFunc(); });
}

void Engine::UpdateTextInput()
{
	const bool wanted = input_manager->TextInputWanted();
	if (wanted && !SDL_TextInputActive(win)) SDL_StartTextInput(win);
	if (!wanted && text_input_was_wanted && !UI_ImGui::WantTextInput()) SDL_StopTextInput(win);
	text_input_was_wanted = wanted;
}

int Engine::Run()
{
	if (!init_ok) {
		Log::Warn("Engine::Run on an invalid engine (platform init failed)");
		return 1;
	}
	pass_manager->FillRenderPasses();
	thread_controller->StartThreads();

	running.store(true, std::memory_order_relaxed);
	while (running.load(std::memory_order_relaxed)) {
		SDL_Event event;
		for (bool has_event = SDL_WaitEventTimeout(&event, 16); has_event; has_event = SDL_PollEvent(&event)) {
			{
				std::lock_guard<std::mutex> imgui_guard(imgui_input_mutex);
				UI_ImGui::ProcessEvent(event);
			}

			if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED || event.type == SDL_EVENT_QUIT) {
				running.store(false, std::memory_order_relaxed);
				break;
			}
			// Слово с неснятым CHANGED не равно никакому окну, и флаг остаётся; эхо выполненного поручения
			// совпадает со словом и флага не ставит.
			if (event.type == SDL_EVENT_WINDOW_RESIZED || event.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN
				|| event.type == SDL_EVENT_WINDOW_LEAVE_FULLSCREEN || event.type == SDL_EVENT_WINDOW_MAXIMIZED
				|| event.type == SDL_EVENT_WINDOW_RESTORED)
				OnWindowChanged(size_state.window.load(std::memory_order_relaxed));
			if (event.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED)
				size_state.present_modes_stale.store(true, std::memory_order_relaxed);

			input_manager->HandleEvent(event);
		}

		uint64_t window_request = size_state.window_request.load(std::memory_order_relaxed);
		if (window_request) {
			const WindowMode      mode         = EngineSizeState::Mode(window_request);
			const int             width        = safe_u32t_i(EngineSizeState::W(window_request));
			const int             height       = safe_u32t_i(EngineSizeState::H(window_request));
			const SDL_WindowFlags window_flags = SDL_GetWindowFlags(win);
			switch (mode) {
			case WindowMode::Fullscreen:
				if (!(window_flags & SDL_WINDOW_FULLSCREEN)) SDL_SetWindowFullscreen(win, true);
				break;
			case WindowMode::Windowed:
			case WindowMode::Borderless: {
				if (window_flags & SDL_WINDOW_FULLSCREEN) SDL_SetWindowFullscreen(win, false);
				SDL_SetWindowBordered(win, mode == WindowMode::Windowed);
				// Размер развёрнутого окна Windows не меняет, а выход из полноэкранного режима мог вернуть разворот.
				SDL_SyncWindow(win);
				int window_w = 0, window_h = 0;
				SDL_GetWindowSize(win, &window_w, &window_h);
				if (window_w != width || window_h != height) {
					if (SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED) SDL_RestoreWindow(win);
					SDL_SyncWindow(win);
					SDL_SetWindowSize(win, width, height);
				}
				if (mode == WindowMode::Borderless) {
					const SDL_DisplayID display = SDL_GetDisplayForWindow(win);
					SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED_DISPLAY(display), SDL_WINDOWPOS_CENTERED_DISPLAY(display));
				}
				break;
			}
			}
			SDL_SyncWindow(win);
			// Не принятое окном поручение события не даёт: без этой публикации с CHANGED переменные так и
			// разошлись бы с окном, и дрейн ставил бы поручение каждый тик.
			OnWindowChanged(window_request);
			// Очищать только после публикации: дрейн, увидев пустой ящик, сверяет переменные с окном и до
			// публикации увидел бы старое окно и поставил бы поручение заново. Не прошёл CAS — дрейн положил
			// новое поручение, оно выполнится на следующей итерации.
			size_state.window_request.compare_exchange_strong(window_request, 0,
				std::memory_order_release, std::memory_order_relaxed);
		}
		UpdateTextInput();
	}

	thread_controller->Shutdown();
	return 0;
}

Engine::~Engine()
{
	if (!init_ok) {
		delete ui_manager;
		SDL_DestroyGPUDevice(dev);
		SDL_DestroyWindow(win);
		SDL_Quit();
		return;
	}
	thread_controller->Shutdown();

	// Фенсы последних кадров отпускают UploadFunc/FenceFunc, а их потоки уже остановлены.
	SlotData* slots = slot_controller->GetSlotsData();
	for (uint8_t i = 0; i < BUFFERING_LEVEL; ++i) {
		for (StageFences* stage : { &slots[i].upload, &slots[i].render }) {
			for (uint8_t f = 0; f < stage->count; ++f)
				SDL_ReleaseGPUFence(dev, stage->items[f]);
			stage->Clear();
		}
	}

	UI_ImGui::Shutdown();

	delete engine_context;

	delete buffer_manager;
	delete texture_manager;
	delete transfer_manager;
	delete queue_manager;
	delete shader_manager;
	delete pipe_manager;
	delete model_manager;
	delete pass_manager;
	delete object_manager;
	delete camera_manager;
	delete thread_controller;
	delete slot_controller;
	delete material_manager;
	delete input_manager;
	delete texture_loader;
	delete font_manager;
	delete batch_builder;
	delete draw_population;
	delete pib_data_module;
	delete culling_data_module;
	delete transform_data_module;
	delete instance_data_module;
	delete light_data_module;
	delete indirect_data_module;
	delete tex_state_data_module;
	delete ui_data_module;
	delete ui_clip_data_module;
	delete transform_hierarchy;
	delete ui_manager;

	SDL_ReleaseWindowFromGPUDevice(dev, win);
	SDL_DestroyGPUDevice(dev);
	SDL_DestroyWindow(win);
	SDL_Quit();

	dev = nullptr;
	win = nullptr;
}

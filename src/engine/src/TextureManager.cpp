#include "PCH.h"
#include "TextureManager.h"
#include "finders_interface.h"

struct AtlasPacker {
    struct Layer {
        std::vector<rectpack2D::space_rect> free_spaces;

        void reset(int width, int height) {
            free_spaces.clear();
            free_spaces.push_back(rectpack2D::rect_xywh(0, 0, width, height));
        }

        bool empty(int width, int height) const {
            return free_spaces.size() == 1 && free_spaces[0].x == 0 && free_spaces[0].y == 0
                && free_spaces[0].w == width && free_spaces[0].h == height;
        }

        std::optional<rectpack2D::rect_xywh> insert(int width, int height) {
            using namespace rectpack2D;
            for (int i = (int)free_spaces.size() - 1; i >= 0; --i) {
                const space_rect candidate = free_spaces[i];
                const auto splits = insert_and_split(rect_wh(width, height), candidate);
                if (!splits) continue;
                free_spaces[i] = free_spaces.back();
                free_spaces.pop_back();
                for (int split = 0; split < splits.count; ++split)
                    free_spaces.push_back(splits.spaces[split]);
                return rect_xywh(candidate.x, candidate.y, width, height);
            }
            return std::nullopt;
        }

        void carve(rectpack2D::rect_xywh occupied) {
            using namespace rectpack2D;
            std::vector<space_rect> remaining;
            remaining.reserve(free_spaces.size() + 3);
            for (const space_rect& free_rect : free_spaces) {
                const int left   = std::max(free_rect.x, occupied.x);
                const int top    = std::max(free_rect.y, occupied.y);
                const int right  = std::min(free_rect.x + free_rect.w, occupied.x + occupied.w);
                const int bottom = std::min(free_rect.y + free_rect.h, occupied.y + occupied.h);
                if (right <= left || bottom <= top) { remaining.push_back(free_rect); continue; }
                if (left > free_rect.x)
                    remaining.push_back(rect_xywh(free_rect.x, free_rect.y, left - free_rect.x, free_rect.h));
                if (right < free_rect.x + free_rect.w)
                    remaining.push_back(rect_xywh(right, free_rect.y, free_rect.x + free_rect.w - right, free_rect.h));
                if (top > free_rect.y)
                    remaining.push_back(rect_xywh(left, free_rect.y, right - left, top - free_rect.y));
                if (bottom < free_rect.y + free_rect.h)
                    remaining.push_back(rect_xywh(left, bottom, right - left, free_rect.y + free_rect.h - bottom));
            }
            free_spaces.swap(remaining);
        }
    };
    std::vector<Layer> layers;
};

TextureManager::TextureManager(SDL_GPUDevice* device): dev(device){
    preview.Create(dev);
}

TextureAtlas* TextureManager::CreateTextureAtlas(const std::string& name, SDL_GPUTextureCreateInfo tci, SDL_GPUSampler* sampler, ResourceTag tags)
{
	const AtlasId id = atlases_data.Intern(name);
    if (!id) {
        Log::Warn("CreateTextureAtlas: empty name - atlas NOT created.");
        return nullptr;
    }
    if (TextureAtlas* existing = atlases_data.Get(id)) {
        Log::Warn("Texture atlas '{}' already exists, returning existing atlas.", name);
        return existing;
	}
	auto atlas = std::make_unique<TextureAtlas>();

    atlas->tci = tci;
    atlas->tags = tags;
    atlas->tci.usage &= SDL_GPU_TEXTUREUSAGE_SAMPLER;
    if (tci.num_levels > 1)
        atlas->tci.usage |= SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;

    atlas->texture_binding.sampler = sampler;
    atlas->padding = (tci.num_levels > 1) ? 16 : 0;

	TextureAtlas* ptr = atlas.get();
	atlases_data.Put(id, std::move(atlas));
	pending_atlas_bakes.push_back(ptr);
	return ptr;
}

TextureAtlas* TextureManager::CreateTextureAtlas(const std::string& name, TextureAtlas* existing_atlas, SDL_GPUSampler* sampler, ResourceTag tags)
{
    if (!existing_atlas) {
        Log::Warn("Invalid existing atlas provided for new atlas '{}'", name);
        return nullptr;
    }
    if (existing_atlas->shares_with) {
        Log::Warn("Atlas '{}': '{}' is itself a view of '{}' - share the original atlas",
            name, AtlasNameOf(existing_atlas), AtlasNameOf(existing_atlas->shares_with));
        return nullptr;
    }
    const AtlasId id = atlases_data.Intern(name);
    if (!id) {
        Log::Warn("CreateTextureAtlas: empty name - atlas NOT created.");
        return nullptr;
    }
    if (TextureAtlas* existing = atlases_data.Get(id)) {
        Log::Warn("Texture atlas '{}' already exists, returning existing atlas.", name);
        return existing;
    }
    auto atlas = std::make_unique<TextureAtlas>();

    atlas->shares_with = existing_atlas;
    atlas->tci = existing_atlas->tci;
    atlas->tags = tags;
    atlas->texture_binding.sampler = sampler;
    atlas->padding = existing_atlas->padding;

    TextureAtlas* ptr = atlas.get();
    atlases_data.Put(id, std::move(atlas));
    pending_atlas_bakes.push_back(ptr);
	return ptr;
}

void TextureManager::BakePending()
{
    if (pending_atlas_bakes.empty()) return;

    const bool gets_body = std::ranges::any_of(pending_atlas_bakes, [](const TextureAtlas* atlas) {
        return atlas && (atlas->tci.usage | (atlas->shares_with ? atlas->shares_with->tci.usage : 0)) != 0;
    });
    if (!gets_body) return;
    while (body_swap_busy.test_and_set(std::memory_order_acquire)) std::this_thread::yield();

    for (TextureAtlas* atlas : pending_atlas_bakes)
        if (atlas && atlas->shares_with)
            atlas->shares_with->tci.usage |= atlas->tci.usage;

    for (TextureAtlas* atlas : pending_atlas_bakes) {
        if (!atlas || atlas->shares_with || atlas->texture_binding.texture) continue;

        if (atlas->tci.usage == 0) continue;
        atlas->texture_binding.texture = CreateGPU_Texture(atlas->tci);
        if (!atlas->texture_binding.texture)
            Log::Warn("TextureManager::BakePending: atlas creation failed: {}", SDL_GetError());
        else {
            atlas->body_usage = atlas->tci.usage;
            SDL_SetGPUTextureName(dev, atlas->texture_binding.texture, AtlasNameOf(atlas).c_str());
        }
    }
    for (TextureAtlas* atlas : pending_atlas_bakes) {
        if (!atlas || !atlas->shares_with || atlas->texture_binding.texture) continue;
        atlas->texture_binding.texture = atlas->shares_with->texture_binding.texture;
        if (!atlas->texture_binding.texture)
            Log::Warn("TextureManager::BakePending: shared atlas has no source texture.");
    }
    body_swap_busy.clear(std::memory_order_release);

    std::erase_if(pending_atlas_bakes, [](TextureAtlas* atlas) { return !atlas || atlas->texture_binding.texture; });
}

TextureHandle* TextureManager::CreateTexture(const std::string& name, const std::string& atlas_name, uint32_t w, uint32_t h, UploadRegion pixels, uint32_t layer_span, ResourceTag tags)
{
	const AtlasId atlas_id = atlases_data.Find(atlas_name);
    if (!atlases_data.Get(atlas_id)) {
        Log::Warn("Texture atlas '{}' not found for texture '{}'", atlas_name, name);
        upload_buffer.Release(pixels);
        return nullptr;
	}
	return CreateTexture(name, atlas_id, w, h, pixels, layer_span, tags);
}

TextureHandle* TextureManager::CreateTexture(const std::string& name, AtlasId atlas_id, uint32_t w, uint32_t h, UploadRegion pixels, uint32_t layer_span, ResourceTag tags)
{
	TextureAtlas* atlas = atlases_data.Get(atlas_id);
	if (!atlas) {
        Log::Warn("Invalid atlas provided for texture '{}'", name);
        upload_buffer.Release(pixels);
        return nullptr;
	}
	if (atlas->shares_with) {
        Log::Warn("Texture '{}': atlas '{}' is a view of '{}' - textures go to the original atlas",
            name, AtlasNameOf(atlas), AtlasNameOf(atlas->shares_with));
        upload_buffer.Release(pixels);
        return nullptr;
	}
	if (layer_span == 0) layer_span = 1;

	const TextureId id = handles_data.Intern(name);
    if (!id) {
        Log::Warn("CreateTexture: empty name - texture NOT created.");
        upload_buffer.Release(pixels);
        return nullptr;
    }
    if (TextureHandle* existing = handles_data.Get(id)) {
        Log::Warn("Texture '{}' already exists, returning existing texture.", name);
        upload_buffer.Release(pixels);
        return existing;
    }

    auto owned_handle = std::make_shared<TextureHandle>();
    owned_handle->atlas_id = atlas_id;

    TextureHandle* handle = owned_handle.get();
    handle->width = w;
    handle->height = h;
    handle->tags = tags;
    handle->texture_data.layer_span = layer_span;
    handles_data.Put(id, std::move(owned_handle));
	atlas->textures.push_back(&handle->texture_data);
	preview.Reserve(id);

	CreateUploadTask(id, handle, w, h, pixels, name, layer_span);

	return handle;
}

SDL_GPUTexture* TextureManager::CreateGPU_Texture(SDL_GPUTextureCreateInfo tci)
{
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(dev, &tci);
    return tex;
}

UploadRegion TextureManager::SurfaceToPixels(SDL_Surface* surface, SDL_PixelFormat format)
{
    if (!surface) return {};

    SDL_Surface* converted = surface->format == format ? surface : SDL_ConvertSurface(surface, format);
    if (!converted) { Log::Warn("TextureManager::SurfaceToPixels: SDL_ConvertSurface failed: {}", SDL_GetError()); return {}; }

    const int    width     = converted->w, height = converted->h;
    const size_t bpp       = SDL_BYTESPERPIXEL(format);
    const size_t row_bytes = static_cast<size_t>(width) * bpp;
    const UploadRegion out = upload_buffer.Reserve(safe_u32(row_bytes * height));
    std::byte* dst = upload_buffer.Bytes(out);
    const std::byte* src = static_cast<const std::byte*>(converted->pixels);
    for (int y = 0; y < height; ++y)   // построчно: pitch поверхности ≥ плотной строки
        SDL_memcpy(dst + static_cast<size_t>(y) * row_bytes,
                   src + static_cast<size_t>(y) * converted->pitch, row_bytes);
    if (converted != surface) SDL_DestroySurface(converted);
    return out;
}

void TextureManager::QueueDeleteTexture(SDL_GPUTexture* texture)
{
    if (!texture) return;   // только render-поток: тела от роста атласа sim кладёт в grown_texture_trash
    texture_trash.push_back({ texture });
}

static void ReleaseReadyTextures(SDL_GPUDevice* dev, std::deque<PendingTextureDestroy>& trash, uint64_t fences_done)
{
    auto it = trash.begin();
    while (it != trash.end()) {
        if (it->ready_at == 0) { it->ready_at = fences_done + BUFFERING_LEVEL; ++it; }
        else if (fences_done >= it->ready_at) {
            SDL_ReleaseGPUTexture(dev, it->tex);
            it = trash.erase(it);
        }
        else ++it;
    }
}

void TextureManager::TrashTextures(uint64_t fences_done)
{
    ReleaseReadyTextures(dev, texture_trash, fences_done);
}

void TextureManager::TrashGrownTextures(uint64_t fences_done)
{
    ReleaseReadyTextures(dev, grown_texture_trash, fences_done);
}

void TextureManager::CreateResizeInstruction(const std::string& key, TextureResizeFunc fn)
{
    while (body_swap_busy.test_and_set(std::memory_order_acquire)) std::this_thread::yield();
    resize_instructions_[key] = std::move(fn);
    body_swap_busy.clear(std::memory_order_release);
}

void TextureManager::ExecuteResizeInstructions(uint32_t w, uint32_t h)
{
    if (w == 0 || h == 0) return;
    if (body_swap_busy.test_and_set(std::memory_order_acquire)) return;
    for (auto& [name, fn] : resize_instructions_)
        if (fn) fn(*this, w, h);
    body_swap_busy.clear(std::memory_order_release);
}

void TextureManager::RecreateAtlasTexture(TextureAtlas* atlas, SDL_GPUTextureCreateInfo tci)
{
    if (!atlas) return;

    tci.usage = atlas->tci.usage;
    // Сравнение с ФАКТОМ, а не со снимком входов: правило вывода размера у каждого таргета своё и
    // живёт в его инструкции, поэтому единственный способ узнать, надо ли пересоздавать, — спросить
    // сам атлас. Инструкции от этого можно звать каждый кадр безусловно, и расхождение выведенного
    // размера с применённым самоисправляется, а не превращается в пересоздание на каждом кадре.
    if (atlas->tci.format == tci.format && atlas->tci.width == tci.width && atlas->tci.height == tci.height
        && atlas->tci.layer_count_or_depth == tci.layer_count_or_depth
        && atlas->tci.num_levels == tci.num_levels
        && atlas->tci.sample_count == tci.sample_count
        && atlas->tci.type == tci.type)
        return;

    if (atlas->shares_with) {
        Log::Warn("RecreateAtlasTexture: atlas '{}' is a view of '{}' - recreate the original atlas",
            AtlasNameOf(atlas), AtlasNameOf(atlas->shares_with));
        return;
    }

    SDL_GPUTexture* old_tex = atlas->texture_binding.texture;
    atlas->texture_binding.texture = CreateGPU_Texture(tci);
    SDL_SetGPUTextureName(dev, atlas->texture_binding.texture, AtlasNameOf(atlas).c_str());
    // Поштучно и без usage: sim доливает флаги в tci.usage без body_swap_busy, и присваивание всей
    // структуры стёрло бы бит, объявленный, пока создавалась текстура. Тогда body_usage его не покажет
    // недостающим, и бинд упадёт ассертом SDL.
    atlas->tci.type = tci.type;
    atlas->tci.format = tci.format;
    atlas->tci.width = tci.width;
    atlas->tci.height = tci.height;
    atlas->tci.layer_count_or_depth = tci.layer_count_or_depth;
    atlas->tci.num_levels = tci.num_levels;
    atlas->tci.sample_count = tci.sample_count;
    atlas->tci.props = tci.props;
    atlas->body_usage = tci.usage;
    _GiveTextureToSharers(atlas);
    QueueDeleteTexture(old_tex);
}

void TextureManager::_GiveTextureToSharers(const TextureAtlas* source)
{
    for (int32_t i = 0; i < atlases_data.Count(); ++i) {
        TextureAtlas* sharer = atlases_data.At(i).object.get();
        if (!sharer || sharer->shares_with != source) continue;
        sharer->texture_binding.texture = source->texture_binding.texture;
        // Без usage — по той же причине, что в RecreateAtlasTexture: свои флаги разделяющего ещё не
        // перенесены владельцу.
        sharer->tci.type = source->tci.type;
        sharer->tci.format = source->tci.format;
        sharer->tci.width = source->tci.width;
        sharer->tci.height = source->tci.height;
        sharer->tci.layer_count_or_depth = source->tci.layer_count_or_depth;
        sharer->tci.num_levels = source->tci.num_levels;
        sharer->tci.sample_count = source->tci.sample_count;
        sharer->tci.props = source->tci.props;
    }
}

void TextureManager::_EnsureAtlasCapacity(SDL_GPUCopyPass* copy_pass, TextureAtlas* atlas, Uint32 required_layers)
{
    const Uint32 old_layers = atlas->tci.layer_count_or_depth;
    SDL_GPUTexture* old_texture = atlas->texture_binding.texture;
    const bool grows = old_layers < required_layers;
    const bool lacks_usage = old_texture && (atlas->tci.usage & ~atlas->body_usage);
    if (!grows && !lacks_usage) return;

    if (!old_texture) {
        atlas->tci.layer_count_or_depth = required_layers;
        _GiveTextureToSharers(atlas);
        return;
    }

    SDL_GPUTextureCreateInfo grown = atlas->tci;
    grown.layer_count_or_depth = SDL_max(old_layers, required_layers);
    Log::Info("TM: Recreating atlas '{}': layers {} -> {}, usage 0x{:x} -> 0x{:x}", AtlasNameOf(atlas),
        old_layers, grown.layer_count_or_depth, atlas->body_usage, grown.usage);

    SDL_GPUTexture* new_texture = CreateGPU_Texture(grown);
    if (!new_texture) {
        if (lacks_usage)
            Log::Error("TM: atlas '{}' can't get usage 0x{:x} (has 0x{:x}): {}", AtlasNameOf(atlas),
                grown.usage, atlas->body_usage, SDL_GetError());
        Log::Warn("TM: atlas '{}' failed to grow to {} layers: {}", AtlasNameOf(atlas), grown.layer_count_or_depth, SDL_GetError());
        return;
    }
    atlas->tci = grown;
    atlas->body_usage = grown.usage;
    SDL_SetGPUTextureName(dev, new_texture, AtlasNameOf(atlas).c_str());

    if (!grows || atlas->resize_behaviour == AtlasResizeBehaviour::RESIZE_AND_COPY) {
        // У 3D-атласа layer_count_or_depth — глубина: слой копии один, глубина — в размере копии.
        const bool volume = atlas->tci.type == SDL_GPU_TEXTURETYPE_3D;
        for (Uint32 layer = 0; layer < (volume ? 1 : old_layers); ++layer)
            for (Uint32 mip = 0; mip < atlas->tci.num_levels; ++mip) {
                SDL_GPUTextureLocation src{ old_texture, mip, layer, 0, 0, 0 };
                SDL_GPUTextureLocation dst{ new_texture, mip, layer, 0, 0, 0 };
                SDL_CopyGPUTextureToTexture(copy_pass, &src, &dst,
                    SDL_max(atlas->tci.width >> mip, 1u), SDL_max(atlas->tci.height >> mip, 1u),
                    volume ? SDL_max(old_layers >> mip, 1u) : 1, false);
            }
    }

    atlas->texture_binding.texture = new_texture;
    _GiveTextureToSharers(atlas);
    grown_texture_trash.push_back({ old_texture });
}

static uint16_t PackUnorm16(float value) {
    return safe_u32_u16(safe_f_u32(std::floor(SDL_clamp(value, 0.0f, 1.0f) * 65535.0f + 0.5f)));
}
static float UnpackUnorm16(uint16_t value) {
    return static_cast<float>(value) / 65535.0f;
}

void TextureManager::CreateUploadTask(TextureId id, TextureHandle* handle, uint32_t w, uint32_t h, UploadRegion pixels, const std::string& name, uint32_t layer_span)
{
    UploadTaskTexture task;
    task.id = id;
    task.name = name;
    task.region = pixels;
    task.target_handle = handle;
    task.width = w;
    task.height = h;
    task.layer_span = layer_span;
    task.size = pixels.size;
    texture_upload_tasks.push_back(std::move(task));
}

bool TextureManager::_PlaceTask(UploadTaskTexture& task) {
    using namespace rectpack2D;
    TextureAtlas* atlas = atlases_data.Get(task.target_handle->atlas_id);
    task.atlas = atlas;
    auto& packer_uptr = atlas_packers[atlas];
    if (!packer_uptr) packer_uptr = std::make_unique<AtlasPacker>();
    AtlasPacker& packer = *packer_uptr;

    const uint32_t src_width = task.width, src_height = task.height;
    // Пустой текстуре нечего ни укладывать, ни заливать: коммит оставит её место нулевым.
    if (src_width == 0 || src_height == 0) { task.stage = UploadStage::Uploaded; return true; }

    if ((atlas->tci.type == SDL_GPU_TEXTURETYPE_CUBE
      || atlas->tci.type == SDL_GPU_TEXTURETYPE_CUBE_ARRAY) && task.layer_span == 1) {
        Log::Warn("Task '{}': single-layer texture rejected from cube atlas '{}' - its layers are cube "
                "FACES; load the file as a cubemap (scene entry needs \"cube\": true)",
                task.name, AtlasNameOf(atlas));
        return false;
    }

    const bool growable = !atlas->shares_with
                       && (atlas->tci.type == SDL_GPU_TEXTURETYPE_2D_ARRAY
                        || atlas->tci.type == SDL_GPU_TEXTURETYPE_CUBE_ARRAY);

    if (task.layer_span > 1) {
        const uint32_t span = task.layer_span;
        if (src_width != atlas->tci.width || src_height != atlas->tci.height) {
            Log::Warn("Task '{}': {}-layer upload must be full-layer sized ({}x{}, atlas layer {}x{})",
                    task.name, span, src_width, src_height, atlas->tci.width, atlas->tci.height);
            return false;
        }

        uint32_t base = UINT32_MAX;
        for (uint32_t first = 0; first + span <= packer.layers.size(); first += span) {
            bool all_free = true;
            for (uint32_t i = 0; i < span && all_free; ++i)
                all_free = packer.layers[first + i].empty((int)atlas->tci.width, (int)atlas->tci.height);
            if (all_free) { base = first; break; }
        }
        if (base == UINT32_MAX) {
            const uint32_t start = safe_u32((packer.layers.size() + span - 1) / span) * span;
            if (growable || start + span <= atlas->tci.layer_count_or_depth) {
                while (packer.layers.size() < start + span) {
                    AtlasPacker::Layer empty_layer;
                    empty_layer.reset((int)atlas->tci.width, (int)atlas->tci.height);
                    packer.layers.push_back(std::move(empty_layer));
                }
                base = start;
            }
        }
        if (base == UINT32_MAX) {
            Log::Warn("Failed to pack task '{}' ({} layers) - atlas '{}' full", task.name, span, AtlasNameOf(atlas));
            return false;
        }
        for (uint32_t i = 0; i < span; ++i)
            packer.layers[base + i].free_spaces.clear();

        TextureData& placement = task.placement;
        placement.uv_offset_x = 0;
        placement.uv_offset_y = 0;
        placement.uv_scale_x  = PackUnorm16(1.0f);
        placement.uv_scale_y  = PackUnorm16(1.0f);
        placement.layer = base;
        placement.layer_span = span;

        task.preview_x = 0;
        task.preview_y = 0;

        task.dst.x         = 0;
        task.dst.y         = 0;
        task.dst.z         = 0;
        task.dst.layer     = base;
        task.dst.mip_level = 0;
        task.dst.w         = src_width;
        task.dst.h         = src_height;
        task.dst.d         = 1;

        task.stage = UploadStage::Placed;
        return true;
    }

    const uint32_t pad_x = (src_width  >= atlas->tci.width)  ? 0 : atlas->padding;
    const uint32_t pad_y = (src_height >= atlas->tci.height) ? 0 : atlas->padding;
    const uint32_t padded_width  = src_width  + pad_x * 2;
    const uint32_t padded_height = src_height + pad_y * 2;

    uint32_t placed_layer = 0;
    rect_xywh outer{};

    auto try_place = [&](uint32_t outer_width, uint32_t outer_height, bool allow_new_layer) -> bool {
        for (uint32_t layer = 0; layer < packer.layers.size(); ++layer)
            if (auto placed = packer.layers[layer].insert((int)outer_width, (int)outer_height)) {
                placed_layer = layer; outer = *placed; return true;
            }
        if (allow_new_layer && (growable || packer.layers.size() < atlas->tci.layer_count_or_depth)) {
            AtlasPacker::Layer empty_layer;
            empty_layer.reset((int)atlas->tci.width, (int)atlas->tci.height);
            if (auto placed = empty_layer.insert((int)outer_width, (int)outer_height)) {
                packer.layers.push_back(std::move(empty_layer));
                placed_layer = (uint32_t)packer.layers.size() - 1;
                outer = *placed;
                return true;
            }
        }
        return false;
    };

    if (!try_place(padded_width, padded_height, /*allow_new_layer=*/true)) {
        Log::Warn("Failed to pack task '{}' ({}x{}) - atlas full", task.name, src_width, src_height);
        return false;
    }

    TextureData& placement = task.placement;
    placement.uv_offset_x = PackUnorm16((float)(outer.x + pad_x) / (float)atlas->tci.width);
    placement.uv_offset_y = PackUnorm16((float)(outer.y + pad_y) / (float)atlas->tci.height);
    placement.uv_scale_x  = PackUnorm16((float)src_width  / (float)atlas->tci.width);
    placement.uv_scale_y  = PackUnorm16((float)src_height / (float)atlas->tci.height);
    placement.layer = placed_layer;
    placement.layer_span = 1;

    task.preview_x = safe_i_u32(outer.x) + pad_x;
    task.preview_y = safe_i_u32(outer.y) + pad_y;

    if (pad_x > 0 || pad_y > 0) {
        const size_t bpp = task.region.size / ((size_t)src_width * src_height);
        task.size = safe_u32((size_t)padded_width * padded_height * bpp);
    }

    task.dst.x         = (Uint32)outer.x;
    task.dst.y         = (Uint32)outer.y;
    task.dst.z         = 0;
    task.dst.layer     = placed_layer;
    task.dst.mip_level = 0;
    task.dst.w         = padded_width;
    task.dst.h         = padded_height;
    task.dst.d         = 1;

    task.stage = UploadStage::Placed;
    return true;
}

static rectpack2D::rect_xywh _DecodeOuterRect(const TextureData& placement, const TextureAtlas* atlas) {
    if (placement.uv_scale_x == 0) return rectpack2D::rect_xywh(0, 0, 0, 0);
    const int inner_width  = (int)(UnpackUnorm16(placement.uv_scale_x)  * atlas->tci.width  + 0.5f);
    const int inner_height = (int)(UnpackUnorm16(placement.uv_scale_y)  * atlas->tci.height + 0.5f);
    const int inner_x      = (int)(UnpackUnorm16(placement.uv_offset_x) * atlas->tci.width  + 0.5f);
    const int inner_y      = (int)(UnpackUnorm16(placement.uv_offset_y) * atlas->tci.height + 0.5f);
    const int pad_x = ((uint32_t)inner_width  >= atlas->tci.width)  ? 0 : atlas->padding;
    const int pad_y = ((uint32_t)inner_height >= atlas->tci.height) ? 0 : atlas->padding;

    const int outer_left   = std::max(0, inner_x - pad_x);
    const int outer_top    = std::max(0, inner_y - pad_y);
    const int outer_right  = std::min((int)atlas->tci.width,  inner_x + inner_width  + pad_x);
    const int outer_bottom = std::min((int)atlas->tci.height, inner_y + inner_height + pad_y);
    return rectpack2D::rect_xywh(outer_left, outer_top,
                                 outer_right - outer_left, outer_bottom - outer_top);
}

void TextureManager::_ReleasePendingRegions() {
    for (const auto& [atlas, layer] : pending_region_release_) {
        auto packer_it = atlas_packers.find(atlas);
        if (packer_it == atlas_packers.end() || !packer_it->second) continue;
        auto& layers = packer_it->second->layers;
        if (layer >= layers.size()) continue;

        auto& layer_space = layers[layer];
        layer_space.reset((int)atlas->tci.width, (int)atlas->tci.height);
        // Диапазон, а не равенство: многослойная запись значится только на своём базовом слое, и
        // по равенству остальные её слои стали бы «свободны» под живыми пикселями.
        for (TextureData* placement : atlas->textures)
            if (layer >= placement->layer && layer < placement->layer + placement->layer_span) {
                const rectpack2D::rect_xywh outer = _DecodeOuterRect(*placement, atlas);
                if (outer.w > 0 && outer.h > 0) layer_space.carve(outer);
            }
    }
    pending_region_release_.clear();
}

void TextureManager::RequestAtlasUploads(const TextureAtlas* atlas)
{
    for (UploadTaskTexture& task : texture_upload_tasks)
        if (task.stage == UploadStage::Waiting && atlases_data.Get(task.target_handle->atlas_id) == atlas)
            task.stage = UploadStage::Requested;
}

void TextureManager::_BuildUploadTasks() {
    for (auto& task : texture_upload_tasks)
        if (task.stage == UploadStage::Requested && !_PlaceTask(task)) {
            task.stage = UploadStage::Rejected;
            upload_buffer.Release(task.region);
        }
    std::erase_if(texture_upload_tasks,
        [](const UploadTaskTexture& task) { return task.stage == UploadStage::Rejected; });

    for (auto& task : texture_upload_tasks) {
        if (task.stage != UploadStage::Placed) continue;
        const TextureAtlas* atlas = task.atlas;
        const uint32_t expected =
            SDL_CalculateGPUTextureFormatSize(atlas->tci.format, task.width, task.height, task.layer_span);
        if (task.region.size != expected)
            Log::Warn("Upload '{}': {} байт, а формат атласа '{}' ждёт {} ({}x{}, {} слоёв)",
                task.name, task.region.size, AtlasNameOf(atlas), expected,
                task.width, task.height, task.layer_span);
    }
}

bool TextureManager::IsDirty() const
{
    if (std::ranges::any_of(texture_upload_tasks,
            [](const UploadTaskTexture& task) { return task.stage != UploadStage::Waiting; })
        || !mip_tasks.empty() || preview.HasPendingBlits())
        return true;
    for (int32_t i = 0; i < atlases_data.Count(); ++i) {
        const TextureAtlas* atlas = atlases_data.At(i).object.get();
        const TextureAtlas* owner = atlas && atlas->shares_with ? atlas->shares_with : atlas;
        if (owner && owner->texture_binding.texture && (atlas->tci.usage & ~owner->body_usage)) return true;
    }
    return false;
}

void TextureManager::GrowAtlases(SDL_GPUCopyPass* copy_pass)
{
    std::unordered_map<TextureAtlas*, Uint32> grows;
    for (const UploadTaskTexture& task : texture_upload_tasks) {
        if (task.stage != UploadStage::Placed) continue;
        const Uint32 layers = safe_u32(atlas_packers[task.atlas]->layers.size());
        if (layers > task.atlas->tci.layer_count_or_depth) grows[task.atlas] = layers;
    }
    for (int32_t i = 0; i < atlases_data.Count(); ++i) {
        TextureAtlas* atlas = atlases_data.At(i).object.get();
        TextureAtlas* owner = atlas && atlas->shares_with ? atlas->shares_with : atlas;
        if (owner && owner->texture_binding.texture && (atlas->tci.usage & ~owner->body_usage))
            grows.try_emplace(owner, owner->tci.layer_count_or_depth);
    }
    if (grows.empty()) return;

    while (body_swap_busy.test_and_set(std::memory_order_acquire)) std::this_thread::yield();
    for (int32_t i = 0; i < atlases_data.Count(); ++i)
        if (const TextureAtlas* atlas = atlases_data.At(i).object.get(); atlas && atlas->shares_with)
            atlas->shares_with->tci.usage |= atlas->tci.usage;
    for (const auto& [atlas, layers] : grows)
        _EnsureAtlasCapacity(copy_pass, atlas, layers);
    body_swap_busy.clear(std::memory_order_release);
}

TransferBufferData* TextureManager::ExecuteUploadTasks(SDL_GPUCopyPass* copy_pass, TransferManager* trm) {
    if (texture_upload_tasks.empty())
        return nullptr;

    auto uploadable = [](const UploadTaskTexture& task) {
        return task.stage == UploadStage::Placed
            && task.dst.layer + task.layer_span <= task.atlas->tci.layer_count_or_depth;
    };

    constexpr SDL_GPUTextureUsageFlags kMipUsage =
        SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;

    uint32_t offset = 0;
    for (auto& task : texture_upload_tasks) {
        if (!uploadable(task)) continue;
        const uint32_t align = SDL_GPUTextureFormatTexelBlockSize(task.atlas->tci.format);
        if (align > 1) offset = (offset + align - 1) / align * align;
        task.offset = offset;
        offset += task.size;
    }
    const uint32_t total = offset;

    TransferBufferData* transfer = total ? trm->AcquireUploadTB(total) : nullptr;
    if (!transfer) {
        _CommitUploadTasks();
        return nullptr;
    }

    std::unordered_set<SDL_GPUTexture*> mip_decided;

    for (auto& task : texture_upload_tasks) {
        if (!uploadable(task)) continue;
        task.dst.texture = task.atlas->texture_binding.texture;
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = transfer->tb;
        src.offset = task.offset;
        src.pixels_per_row = task.dst.w;    // размер ОДНОГО слоя: слои лежат стопкой
        src.rows_per_layer = task.dst.h;

        std::byte* dst = static_cast<std::byte*>(transfer->mapped) + task.offset;
        const std::byte* pixels = upload_buffer.Bytes(task.region);
        if (task.dst.w == task.width && task.dst.h == task.height)
            SDL_memcpy(dst, pixels, task.size);
        else {
            const size_t bpp = task.region.size / ((size_t)task.width * task.height);
            const uint32_t pad_x = (task.dst.w - task.width) / 2, pad_y = (task.dst.h - task.height) / 2;
            for (uint32_t y = 0; y < task.dst.h; ++y) {
                const uint32_t src_y = (uint32_t)SDL_clamp((int)y - (int)pad_y, 0, (int)task.height - 1);
                const std::byte* src_row = pixels + (size_t)src_y * task.width * bpp;
                std::byte* dst_row = dst + (size_t)y * task.dst.w * bpp;
                for (uint32_t x = 0; x < pad_x; ++x)
                    SDL_memcpy(dst_row + (size_t)x * bpp, src_row, bpp);
                SDL_memcpy(dst_row + (size_t)pad_x * bpp, src_row, (size_t)task.width * bpp);
                for (uint32_t x = 0; x < pad_x; ++x)
                    SDL_memcpy(dst_row + ((size_t)pad_x + task.width + x) * bpp,
                               src_row + (size_t)(task.width - 1) * bpp, bpp);
            }
        }

        const uint32_t span = task.layer_span ? task.layer_span : 1;
        const uint32_t layer_bytes = task.size / span;
        for (uint32_t i = 0; i < span; ++i) {
            SDL_GPUTextureTransferInfo layer_src = src;
            layer_src.offset = task.offset + i * layer_bytes;
            SDL_GPUTextureRegion layer_dst = task.dst;
            layer_dst.layer = task.dst.layer + i;
            SDL_UploadToGPUTexture(copy_pass, &layer_src, &layer_dst, false);
        }
        task.stage = UploadStage::Uploaded;

        const TextureAtlas* atlas = task.atlas;
        if (atlas->tci.num_levels <= 1) continue;
        if (!mip_decided.insert(task.dst.texture).second) continue;

        if ((atlas->tci.usage & kMipUsage) != kMipUsage) {
            Log::Warn("TextureManager::ExecuteUploadTasks: atlas has num_levels={} but usage lacks "
                    "SAMPLER|COLOR_TARGET - mip generation skipped (would abort on SDL assert).",
                    atlas->tci.num_levels);
            continue;
        }
        mip_tasks.insert(task.dst.texture);
    };

    _CommitUploadTasks();
    return transfer;
}

void TextureManager::_CommitUploadTasks()
{
    for (UploadTaskTexture& task : texture_upload_tasks) {
        if (task.stage == UploadStage::Uploaded) {
            task.target_handle->texture_data = task.placement;
            if (task.placement.uv_scale_x != 0)
                preview.Request(task.id, task.atlas, task.preview_x, task.preview_y,
                                task.target_handle->width, task.target_handle->height, task.placement.layer);
        }
        else if (task.stage == UploadStage::Placed) {
            _ReleasePlacement(task.atlas, task.placement);
            Log::Warn("Texture '{}': upload failed - placement rolled back, the texture stays empty", task.name);
        }
        if (task.stage != UploadStage::Waiting) upload_buffer.Release(task.region);
    }
    std::erase_if(texture_upload_tasks,
        [](const UploadTaskTexture& task) { return task.stage != UploadStage::Waiting; });
}

void TextureManager::_ReleasePlacement(TextureAtlas* atlas, const TextureData& placement)
{
    for (uint32_t i = 0; placement.uv_scale_x != 0 && i < placement.layer_span; ++i) {
        const std::pair<TextureAtlas*, uint32_t> key{ atlas, placement.layer + i };
        if (std::find(pending_region_release_.begin(), pending_region_release_.end(), key)
            == pending_region_release_.end())
            pending_region_release_.push_back(key);
    }
}

void TextureManager::GenerateMipmaps(SDL_GPUCommandBuffer* cb)
{
    for (SDL_GPUTexture* tex : mip_tasks)
        SDL_GenerateMipmapsForGPUTexture(cb, tex);
    mip_tasks.clear();
}

SDL_GPUSampler* TextureManager::CreateSampler(const std::string& name, SDL_GPUSamplerCreateInfo sci)
{
    SDL_GPUSampler* s = SDL_CreateGPUSampler(dev, &sci);
    samplers_data[name] = s;
    return s;
}

void TextureManager::BindGPUFragmentSamplers(SDL_GPURenderPass* rp, Uint32 first_slot, const std::vector<TextureAtlas*>& atlases) const
{
    if (atlases.empty()) return;
    std::vector<SDL_GPUTextureSamplerBinding> binds;
    binds.reserve(atlases.size());
    for (const TextureAtlas* atlas : atlases) {
        if (!atlas->texture_binding.texture)
            Log::Error("BindGPUFragmentSamplers: atlas '{}' has no GPU texture", AtlasNameOf(atlas));
        binds.push_back(atlas->texture_binding);
    }
    SDL_BindGPUFragmentSamplers(rp, first_slot, binds.data(), safe_u32(binds.size()));
}

SDL_GPUSampler* TextureManager::GetSampler(const std::string& name, bool no_log)
{
    auto it = samplers_data.find(name);
    if (it != samplers_data.end()) {
		return it->second;
        }
    else {
        if (!no_log) Log::Warn("Sampler '{}' not found.", name);
        return nullptr;
    }
}

bool TextureManager::DeleteTextureHandle(TextureId id, NameSlot slot)
{
    TextureHandle* handle = handles_data.Get(id);
    if (!handle) {
        Log::Warn("Texture handle '{}' not found, cannot delete", handles_data.NameOf(id));
        return false;
    }
    TextureData* placement = &handle->texture_data;

    if (TextureAtlas* atlas = atlases_data.Get(handle->atlas_id)) {
        // Немедленно и именно здесь: atlas->textures держит указатель внутрь хэндла, который
        // умрёт ниже.
        auto& placements = atlas->textures;
        placements.erase(std::remove(placements.begin(), placements.end(), placement), placements.end());

        _ReleasePlacement(atlas, *placement);
    }

    for (const UploadTaskTexture& task : texture_upload_tasks)
        if (task.target_handle == handle) upload_buffer.Release(task.region);
    texture_upload_tasks.erase(
        std::remove_if(texture_upload_tasks.begin(), texture_upload_tasks.end(),
                       [handle](const UploadTaskTexture& t) { return t.target_handle == handle; }),
        texture_upload_tasks.end());

    // Превью не трогаем: при замене его ячейка обязана пережить удаление, иначе плитка мигнёт.
    // Настоящее удаление освобождает её отдельным ReleasePreview у вызывающего.
    return slot == NameSlot::Release ? handles_data.Drop(id) : handles_data.Clear(id);
}

bool TextureManager::RenameTexture(TextureId id, const std::string& new_name)
{
    if (!handles_data.Get(id) || new_name.empty()) return false;
    if (!handles_data.Rename(id, new_name)) {
        Log::Warn("RenameTexture: '{}' is already taken", new_name);
        return false;
    }
    return true;
}

bool TextureManager::MoveTexture(TextureId from, TextureId to)
{
    if (!handles_data.Get(from) || !to || from == to) return false;
    if (handles_data.Get(to)) DeleteTextureHandle(to, NameSlot::Keep);

    for (UploadTaskTexture& task : texture_upload_tasks) {
        if (task.id != from) continue;
        task.id = to;
        task.name = handles_data.NameOf(to);
    }
    preview.Release(from);
    preview.Reserve(to);
    return handles_data.Move(from, to);
}

size_t TextureManager::ClearSceneTextures()
{
    std::vector<TextureId> doomed;
    for (int32_t i = handles_data.Count() - 1; i >= 0; --i) {
        const TextureHandle* h = handles_data.At(i).object.get();
        if (h && !HasTag(h->tags, ResourceTag::CodeOwned))
            doomed.push_back(TextureId{ i });
    }
    for (TextureId id : doomed) { DeleteTextureHandle(id, NameSlot::Release); ReleasePreview(id); }
    return doomed.size();
}

size_t TextureManager::LoadSceneTextures(const std::vector<SceneTextureEntry>& entries,
    const std::function<TextureHandle*(const SceneTextureEntry&)>& create_from_file)
{
    size_t created = 0;
    for (const SceneTextureEntry& e : entries) {
        if (e.name.empty() || e.atlas.empty() || e.path.empty()) {
            Log::Warn("LoadSceneTextures: incomplete entry ('{}') - skipped", e.name);
            continue;
        }
        // Имя кодового ресурса сцене не отдаём: он пережил бы снос (ClearScene*), но запись
        // манифеста заняла бы его ячейку и подменила содержимое.
        if (const TextureHandle* live = handles_data.Get(handles_data.Find(e.name));
            live && HasTag(live->tags, ResourceTag::CodeOwned)) {
            Log::Warn("LoadSceneTextures: '{}' is code-owned - entry skipped", e.name);
            continue;
        }
        // Без снятия CreateTexture вернул бы существующий хэндл и заливки не случилось бы.
        if (const TextureId id = handles_data.Find(e.name))
            DeleteTextureHandle(id, NameSlot::Keep);
        if (create_from_file(e)) ++created;
        else Log::Warn("LoadSceneTextures: failed to create '{}' from '{}'", e.name, e.path);
    }
    return created;
}

void TextureManager::DeleteTexture(SDL_GPUTexture* texture)
{
	SDL_ReleaseGPUTexture(dev, texture);
}

TextureManager::~TextureManager()
{
    preview.Destroy(dev);

    for (auto& pending : texture_trash) {
        if (pending.tex) SDL_ReleaseGPUTexture(dev, pending.tex);
    }
    texture_trash.clear();
    for (auto& pending : grown_texture_trash)
        if (pending.tex) SDL_ReleaseGPUTexture(dev, pending.tex);
    grown_texture_trash.clear();

    // Текстурой владеет только атлас без shares_with: разделяющий держит копию указателя владельца.
    for (int32_t i = 0; i < atlases_data.Count(); ++i) {
        const TextureAtlas* atlas = atlases_data.At(i).object.get();
        if (atlas && !atlas->shares_with && atlas->texture_binding.texture)
            SDL_ReleaseGPUTexture(dev, atlas->texture_binding.texture);
    }
    for (auto& [name, sampler] : samplers_data)
        if (sampler) SDL_ReleaseGPUSampler(dev, sampler);
    samplers_data.clear();
}


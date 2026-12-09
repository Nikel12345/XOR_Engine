#pragma once
#include <cstdint>
#include <cstddef>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_surface.h>

class TextureLoader {
public:
	// Поверхность уже в target_format; освобождает вызывающий.
	SDL_Surface* LoadFromFile(const char* path, SDL_PixelFormat target_format);

	// Пишет 6 граней по faceSize x faceSize подряд в out.
	bool LoadCubeMapFromFile(const char* path, uint32_t faceSize, SDL_PixelFormat target_format, std::byte* out);
};

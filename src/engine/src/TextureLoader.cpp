#include "PCH.h"
#include "TextureLoader.h"
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>

SDL_Surface* TextureLoader::LoadFromFile(const char* path, SDL_PixelFormat target_format)
{
	SDL_Surface* surface = IMG_Load(path);
	if (!surface) {
		Log::Warn("TextureLoader: failed to load image '{}': {}", path, SDL_GetError());
		return nullptr;
	}

	SDL_Surface* converted = SDL_ConvertSurface(surface, target_format);
	SDL_DestroySurface(surface);
	if (!converted) {
		Log::Warn("TextureLoader: conversion failed for '{}': {}", path, SDL_GetError());
		return nullptr;
	}
	return converted;
}

bool TextureLoader::LoadCubeMapFromFile(const char* path, uint32_t faceSize, SDL_PixelFormat target_format, std::byte* out)
{
	if (faceSize == 0) { Log::Warn("LoadCubeMapFromFile: zero faceSize for '{}'", path); return false; }

	SDL_Surface* cross = LoadFromFile(path, target_format);
	if (!cross) { Log::Warn("LoadCubeMapFromFile: failed to load '{}'", path); return false; }

	const uint32_t width  = safe_i_u32(cross->w);
	const uint32_t height = safe_i_u32(cross->h);
	const uint32_t cell_width  = width / 4;
	const uint32_t cell_height = height / 3;
	if (cell_width == 0 || cell_height == 0) {
		Log::Warn("LoadCubeMapFromFile: '{}' too small for 4x3 cross ({}x{})", path, width, height);
		SDL_DestroySurface(cross);
		return false;
	}

	const uint32_t bpp = SDL_BYTESPERPIXEL(target_format);
	const std::byte* src = static_cast<const std::byte*>(cross->pixels);
	const size_t src_stride = safe_i_u32(cross->pitch);
	const int cross_cell[6][2] = { {2,1}, {0,1}, {1,0}, {1,2}, {1,1}, {3,1} };
	const size_t face_bytes = (size_t)faceSize * faceSize * bpp;
	for (int face_index = 0; face_index < 6; ++face_index) {
		const uint32_t cell_x = (uint32_t)cross_cell[face_index][0] * cell_width;
		const uint32_t cell_y = (uint32_t)cross_cell[face_index][1] * cell_height;
		std::byte* face = out + (size_t)face_index * face_bytes;
		for (uint32_t dst_y = 0; dst_y < faceSize; ++dst_y) {
			uint32_t src_y = cell_y + (uint32_t)(((dst_y + 0.5f) / faceSize) * cell_height);
			if (src_y >= height) src_y = height - 1;
			for (uint32_t dst_x = 0; dst_x < faceSize; ++dst_x) {
				uint32_t src_x = cell_x + (uint32_t)(((dst_x + 0.5f) / faceSize) * cell_width);
				if (src_x >= width) src_x = width - 1;
				const std::byte* src_pixel = src + (size_t)src_y * src_stride + (size_t)src_x * bpp;
				std::byte* dst_pixel = face + ((size_t)dst_y * faceSize + dst_x) * bpp;
				SDL_memcpy(dst_pixel, src_pixel, bpp);
			}
		}
	}
	SDL_DestroySurface(cross);
	return true;
}

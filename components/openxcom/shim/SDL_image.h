// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The part of SDL_image 1.2 that OpenXcom uses. IMG_Load() is in
// port/sdl12_video.c: it reads BMP files only. The game loads its PNGs with
// its own LodePNG.

#ifndef OXC_TANMATSU_SDL_IMAGE_H
#define OXC_TANMATSU_SDL_IMAGE_H

#include "SDL.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SDL_IMAGE_MAJOR_VERSION 1
#define SDL_IMAGE_MINOR_VERSION 2
#define SDL_IMAGE_PATCHLEVEL    12

#define IMG_SetError SDL_SetError
#define IMG_GetError SDL_GetError

SDL_Surface* IMG_Load(const char* file);

#ifdef __cplusplus
}
#endif

#endif

// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The part of SDL_gfx 2.0's primitives that OpenXcom uses, with the same
// declarations as SDL_gfx 2.0. The functions are in port/sdl_gfx.c, which is
// written for this port and is not SDL_gfx.
//
// Colours are 0xRRGGBBAA (the *Color functions) or r, g, b, a. On an 8-bit
// surface a colour becomes the nearest entry of the surface's palette. Alpha
// 255 draws opaque, 0 draws nothing, anything between blends.

#ifndef _SDL_gfxPrimitives_h
#define _SDL_gfxPrimitives_h

#include "SDL.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SDL_GFXPRIMITIVES_MAJOR 2
#define SDL_GFXPRIMITIVES_MINOR 0
#define SDL_GFXPRIMITIVES_MICRO 25

int lineColor(SDL_Surface* dst, Sint16 x1, Sint16 y1, Sint16 x2, Sint16 y2, Uint32 color);
int lineRGBA(SDL_Surface* dst, Sint16 x1, Sint16 y1, Sint16 x2, Sint16 y2, Uint8 r, Uint8 g, Uint8 b, Uint8 a);

int filledCircleColor(SDL_Surface* dst, Sint16 x, Sint16 y, Sint16 rad, Uint32 color);

int filledPolygonColor(SDL_Surface* dst, const Sint16* vx, const Sint16* vy, int n, Uint32 color);
int texturedPolygon(SDL_Surface* dst, const Sint16* vx, const Sint16* vy, int n, SDL_Surface* texture, int texture_dx,
                    int texture_dy);

int characterRGBA(SDL_Surface* dst, Sint16 x, Sint16 y, char c, Uint8 r, Uint8 g, Uint8 b, Uint8 a);
int stringColor(SDL_Surface* dst, Sint16 x, Sint16 y, const char* s, Uint32 color);
int stringRGBA(SDL_Surface* dst, Sint16 x, Sint16 y, const char* s, Uint8 r, Uint8 g, Uint8 b, Uint8 a);

#ifdef __cplusplus
}
#endif

#endif

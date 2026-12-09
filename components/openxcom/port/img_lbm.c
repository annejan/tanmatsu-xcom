// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// IFF LBM pictures for IMG_Load(), as SDL_image reads them: 8-bit "PBM "
// (one byte a pixel) and "ILBM" (bit planes), plain or ByteRun1 packed. Terror
// from the Deep keeps its backgrounds in LBM files (TFTD/UFOGRAPH/D0.LBM and
// others); all 61 of the GOG data are 320x200 PBM, 8 planes, ByteRun1.

#include <SDL.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }

// ByteRun1 (PackBits) into `out` of `n` bytes. Returns the input used, or 0
// when the input ends first.
static size_t unpack_row(const uint8_t* in, size_t avail, uint8_t* out, size_t n, int packed)
{
    if (!packed) {
        if (avail < n) {
            return 0;
        }
        memcpy(out, in, n);
        return n;
    }
    size_t i = 0, o = 0;
    while (o < n) {
        if (i >= avail) {
            return 0;
        }
        const int8_t c = (int8_t)in[i++];
        if (c >= 0) {
            size_t k = (size_t)c + 1;
            if (i + k > avail || o + k > n) {
                return 0;
            }
            memcpy(out + o, in + i, k);
            i += k;
            o += k;
        } else if (c != -128) {
            size_t k = (size_t)(1 - c);
            if (i >= avail || o + k > n) {
                return 0;
            }
            memset(out + o, in[i++], k);
            o += k;
        }
    }
    return i;
}

SDL_Surface* tanmatsu_load_lbm(const char* file)
{
    FILE* f = fopen(file, "rb");
    if (f == NULL) {
        SDL_SetError("Cannot open %s", file);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* data = size > 12 ? heap_caps_malloc((size_t)size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : NULL;
    if (data == NULL || fread(data, 1, (size_t)size, f) != (size_t)size) {
        fclose(f);
        heap_caps_free(data);
        SDL_SetError("Cannot read %s", file);
        return NULL;
    }
    fclose(f);

    SDL_Surface* s = NULL;
    const int    pbm = memcmp(data + 8, "PBM ", 4) == 0;
    if (memcmp(data, "FORM", 4) != 0 || (!pbm && memcmp(data + 8, "ILBM", 4) != 0)) {
        SDL_SetError("%s is not an LBM picture", file);
        goto done;
    }

    int            w = 0, h = 0, planes = 0, masking = 0, packed = 0, transparent = -1;
    const uint8_t* cmap = NULL;
    size_t         cmap_size = 0;
    const uint8_t* body = NULL;
    size_t         body_size = 0;
    for (size_t i = 12; i + 8 <= (size_t)size;) {
        const uint32_t n = be32(data + i + 4);
        const uint8_t* c = data + i + 8;
        if (n > (size_t)size - i - 8) {
            break;
        }
        if (memcmp(data + i, "BMHD", 4) == 0 && n >= 20) {
            w           = be16(c);
            h           = be16(c + 2);
            planes      = c[8];
            masking     = c[9];
            packed      = c[10];
            transparent = masking == 2 ? be16(c + 12) : -1;
        } else if (memcmp(data + i, "CMAP", 4) == 0) {
            cmap      = c;
            cmap_size = n;
        } else if (memcmp(data + i, "BODY", 4) == 0) {
            body      = c;
            body_size = n;
        }
        i += 8 + n + (n & 1);
    }
    // Masking 1 (a mask plane) and more than 8 planes: not in X-COM's data.
    if (w <= 0 || h <= 0 || planes < 1 || planes > 8 || masking == 1 || packed > 1 || body == NULL) {
        SDL_SetError("%s: LBM kind not supported", file);
        goto done;
    }

    s = SDL_CreateRGBSurface(SDL_SWSURFACE, w, h, 8, 0, 0, 0, 0);
    if (s == NULL) {
        goto done;
    }
    SDL_Color colors[256];
    memset(colors, 0, sizeof(colors));
    const int ncolors = cmap != NULL ? (int)(cmap_size / 3 > 256 ? 256 : cmap_size / 3) : 0;
    for (int i = 0; i < ncolors; i++) {
        colors[i].r = cmap[3 * i];
        colors[i].g = cmap[3 * i + 1];
        colors[i].b = cmap[3 * i + 2];
    }
    SDL_SetColors(s, colors, 0, 256);
    if (transparent >= 0) {
        SDL_SetColorKey(s, SDL_SRCCOLORKEY, (Uint32)transparent);
    }

    // A PBM row is w bytes, an ILBM plane row (w + 15) / 16 * 2 bytes: both
    // rounded up to an even number.
    const size_t row   = pbm ? (size_t)(w + 1) & ~(size_t)1 : (size_t)(w + 15) / 16 * 2;
    const size_t total = pbm ? row : row * (size_t)planes;
    uint8_t*     line  = malloc(total);
    if (line == NULL) {
        SDL_FreeSurface(s);
        s = NULL;
        goto done;
    }
    size_t at = 0;
    for (int y = 0; y < h; y++) {
        for (size_t p = 0; p < total; p += row) {
            const size_t used = unpack_row(body + at, body_size - at, line + p, row, packed);
            if (used == 0) {
                // A short BODY: keep what was read, like SDL_image.
                y = h;
                break;
            }
            at += used;
        }
        if (y >= h) {
            break;
        }
        uint8_t* out = (uint8_t*)s->pixels + (size_t)y * s->pitch;
        if (pbm) {
            memcpy(out, line, (size_t)w);
        } else {
            for (int x = 0; x < w; x++) {
                uint8_t v = 0;
                for (int p = 0; p < planes; p++) {
                    v |= (uint8_t)(((line[(size_t)p * row + x / 8] >> (7 - x % 8)) & 1) << p);
                }
                out[x] = v;
            }
        }
    }
    free(line);

done:
    heap_caps_free(data);
    return s;
}

// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// SDL 1.2 video for OpenXcom, after tanmatsu-devilutionx's and
// tanmatsu-duke3d's port/sdl12_video.c (relicensed from GPL-3.0-or-later to
// MIT by its author).
//
// The game sets an 8-bit mode (320x200 here), draws each frame into an 8-bit
// surface of its own and blits that to the screen surface. SDL_Flip() ends a
// frame. Here that turns the palette indices into an RGB565 picture for
// display.c and hands the picture to the PPA task, which scales and rotates
// it onto the panel while the game draws the next frame. There are two
// pictures: the PPA reads one while the next frame is converted into the
// other. 320x200 was drawn for a 4:3 monitor, so its pixels are shown 1.2
// times as tall as wide: 640x480 in the middle of the panel.
//
// The game's surfaces are plain 8-bit surfaces. A blit copies the palette
// indices, skipping the colour key: the hottest function here, as every
// widget is blitted every frame.
//
// A palette change shows without a new frame, as on a VGA card.

#include <SDL.h>
#include <SDL_image.h>
#include <SDL_syswm.h>

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "crashlog.h"
#include "display.h"
#include "driver/ppa.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "oxc_tanmatsu.h"
#include "sdl12_tanmatsu.h"

static char const TAG[] = "sdl-video";

// The panel is 800x480. Smaller modes are centred, or scaled up by the PPA.
#define MAX_W 800
#define MAX_H 480

// Kept with the screen surface: the palette as RGB565 for the CPU, and as
// ARGB8888 for the PPA.
struct private_hwdata {
    Uint16 lut[256];
    Uint32 clut[256];
};

static ppa_client_handle_t blend_client;  // NULL: the CPU converts

static SDL_Surface* screen;
static Uint16*      pictures[2];  // RGB565, alternating
static unsigned     frame_number;  // counts the frames the game has shown
static int          back;          // index of the picture to convert into
static bool         display_ready;
static bool         presented;  // the game has shown a frame in this mode
static bool         aspect_changed;  // a new picture shape, not shown yet

// A palette change that is not on the panel yet, and since when. One change
// is held back: the game often changes the palette and then draws a frame.
// A second change without a frame in between is a fade, and shows at once.
static bool    palette_pending;
static int64_t palette_pending_since;

static bool    show_fps;
static int     fps_now;  // frames in the last second
static int     fps_count;
static int64_t fps_second_start;

#ifndef OXC_RELEASE
static int64_t stat_convert_us;  // 8-bit to RGB565
static int64_t stat_present_us;  // in display_present_async()
static int64_t stat_start;
static int     stat_frames;
#endif

static IRAM_ATTR void convert(Uint16* out, const Uint8* in, const Uint16* lut, int n)
{
    // Four pixels at a time: one 32-bit read and two 32-bit writes instead
    // of four of each. The pictures are in PSRAM, so the number of accesses
    // is what costs.
    int i = 0;
    if ((((uintptr_t)in | (uintptr_t)out) & 3) == 0) {
        for (; i + 4 <= n; i += 4) {
            const uint32_t p = *(const uint32_t*)(in + i);
            uint32_t*      q = (uint32_t*)(out + i);
            q[0]             = lut[p & 0xFF] | ((uint32_t)lut[(p >> 8) & 0xFF] << 16);
            q[1]             = lut[(p >> 16) & 0xFF] | ((uint32_t)lut[p >> 24] << 16);
        }
    }
    for (; i < n; i++) {
        out[i] = lut[in[i]];
    }
}

// A 3x5 digit font for the frame rate, one bit for each pixel, top row first.
static const Uint16 digit_font[10] = {
    075557, 022222, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717,
};

static void draw_fps(Uint16* picture, int w, int h)
{
    if (w < 40 || h < 20) {
        return;
    }
    char text[8];
    int  len = snprintf(text, sizeof(text), "%d", fps_now);
    for (int c = 0; c < len; c++) {
        const Uint16 glyph = digit_font[text[c] - '0'];
        for (int y = 0; y < 5; y++) {
            for (int x = 0; x < 3; x++) {
                const bool on = (glyph >> (14 - (y * 3 + x))) & 1;
                // Each font pixel is 2x2, on a black box.
                for (int sy = 0; sy < 2; sy++) {
                    Uint16* p = picture + (2 + y * 2 + sy) * w + 2 + c * 8 + x * 2;
                    p[0] = p[1] = on ? 0xFFFF : 0;
                }
            }
        }
    }
}

// The screen into `picture` by the PPA. The blend takes the screen as both
// background and foreground, the foreground opaque, so the output is the
// screen in RGB565. False when the PPA is not there or failed: then the CPU
// converts.
static bool convert_ppa(Uint16* picture)
{
    if (blend_client == NULL) {
        return false;
    }
    const uint32_t                w  = (uint32_t)screen->w;
    const uint32_t                h  = (uint32_t)screen->h;
    const ppa_in_pic_blk_config_t in = {
        .buffer   = screen->pixels,
        .pic_w    = w,
        .pic_h    = h,
        .block_w  = w,
        .block_h  = h,
        .blend_cm = PPA_BLEND_COLOR_MODE_A8,  // read as L8 through the table
    };
    const ppa_blend_oper_config_t op = {
        .in_bg = in,
        .in_fg = in,
        .out =
            {
                .buffer      = picture,
                .buffer_size = ((size_t)w * h * 2 + 63) & ~(size_t)63,  // display_alloc_buffer()
                .pic_w       = w,
                .pic_h       = h,
                .blend_cm    = PPA_BLEND_COLOR_MODE_RGB565,
            },
        .bg_alpha_update_mode = PPA_ALPHA_FIX_VALUE,
        .bg_alpha_fix_val     = 255,
        .fg_alpha_update_mode = PPA_ALPHA_FIX_VALUE,
        .fg_alpha_fix_val     = 255,
        .mode                 = PPA_TRANS_MODE_BLOCKING,
    };
    ppa_blend_set_l8_clut(screen->hwdata->clut);
    const esp_err_t res = ppa_do_blend(blend_client, &op);
    ppa_blend_set_l8_clut(NULL);
    if (res != ESP_OK) {
        ESP_LOGW(TAG, "PPA blend failed (%s), converting with the CPU", esp_err_to_name(res));
        ppa_unregister_client(blend_client);
        blend_client = NULL;
        return false;
    }
#ifndef OXC_RELEASE
    // Once, in the debug build, after a few frames with a palette: convert
    // the same frame with the CPU too and count the pixels that differ.
    static int checked;
    if (checked >= 0 && ++checked == 120) {
        checked = -1;
        const size_t n   = (size_t)w * h;
        Uint16*      cpu = (Uint16*)heap_caps_malloc(n * 2, MALLOC_CAP_SPIRAM);
        if (cpu != NULL) {
            convert(cpu, (const Uint8*)screen->pixels, screen->hwdata->lut, (int)n);
            size_t differ = 0;
            for (size_t i = 0; i < n; i++) {
                differ += cpu[i] != picture[i];
            }
            ESP_LOGI(TAG, "PPA against CPU colour conversion: %u of %u pixels differ", (unsigned)differ, (unsigned)n);
            heap_caps_free(cpu);
        }
    }
#endif
    return true;
}

// Converts the screen into a picture and puts it on the panel.
static void present(void)
{
    if (screen == NULL || !display_ready) {
        return;
    }
#ifndef OXC_RELEASE
    const int64_t t0 = esp_timer_get_time();
#endif
    Uint16* picture = pictures[back];
    if (!convert_ppa(picture)) {
        convert(picture, (const Uint8*)screen->pixels, screen->hwdata->lut, screen->w * screen->h);
    }
    if (show_fps) {
        draw_fps(picture, screen->w, screen->h);
    }
#ifndef OXC_RELEASE
    const int64_t t1 = esp_timer_get_time();
#endif
    // display_present_async() returns once the previous picture is on the
    // panel, so the other picture is free to convert into.
    display_present_async(picture);
    back ^= 1;
    palette_pending = false;
#ifndef OXC_RELEASE
    stat_convert_us += t1 - t0;
    stat_present_us += esp_timer_get_time() - t1;
#endif
}

#ifndef OXC_RELEASE
bool sdl12_video_dump(const char* path)
{
    if (path == NULL || screen == NULL || !presented) {
        return path == NULL && presented;
    }
    const Uint16* picture = pictures[back ^ 1];
    const size_t  bytes   = (size_t)screen->w * screen->h * sizeof(Uint16);
    // The PPA wrote these pixels: the CPU's cache may hold older ones.
    esp_cache_msync((void*)picture, (bytes + 63) & ~(size_t)63, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    FILE* f = fopen(path, "wb");
    if (f == NULL) {
        return false;
    }
    bool ok = fprintf(f, "%d %d\n", screen->w, screen->h) > 0;
    ok      = fwrite(picture, 1, bytes, f) == bytes && ok;
    return fclose(f) == 0 && ok;
}
#endif

void sdl12_video_size(int* w, int* h)
{
    *w = screen ? screen->w : 640;
    *h = screen ? screen->h : 480;
}

void sdl12_video_toggle_fps(void)
{
    show_fps = !show_fps;
}


void sdl12_video_idle(void)
{
    // A single palette change, and no frame for 50 ms: the game is waiting
    // for a key or for a file, with the old colours still on the panel.
    if (aspect_changed && presented) {
        aspect_changed = false;
        present();
        return;
    }
    if (palette_pending && presented && esp_timer_get_time() - palette_pending_since > 50000) {
        present();
    }
}

unsigned sdl12_video_frame_number(void)
{
    return frame_number;
}

// Surfaces

static void set_masks(SDL_PixelFormat* f, int depth, Uint32 r, Uint32 g, Uint32 b, Uint32 a)
{
    f->BitsPerPixel  = (Uint8)depth;
    f->BytesPerPixel = (Uint8)((depth + 7) / 8);
    f->Rmask         = r;
    f->Gmask         = g;
    f->Bmask         = b;
    f->Amask         = a;
    f->alpha         = 255;
    // Shift and loss of each channel, from its mask.
    Uint32  masks[4] = {r, g, b, a};
    Uint8*  shift[4] = {&f->Rshift, &f->Gshift, &f->Bshift, &f->Ashift};
    Uint8*  loss[4]  = {&f->Rloss, &f->Gloss, &f->Bloss, &f->Aloss};
    for (int i = 0; i < 4; i++) {
        Uint32 m = masks[i];
        int    s = 0, bits = 0;
        if (m != 0) {
            while ((m & 1) == 0) {
                m >>= 1;
                s++;
            }
            while (m & 1) {
                m >>= 1;
                bits++;
            }
        }
        *shift[i] = (Uint8)s;
        *loss[i]  = (Uint8)(8 - (bits > 8 ? 8 : bits));
    }
}

// A surface, its format and its palette header in one block of PSRAM. The
// game makes thousands of surfaces (one for each frame of each sprite set),
// so they must not take internal RAM, and one block costs one heap header.
struct surface_block {
    SDL_Surface     surface;  // first: the block is freed through it
    SDL_PixelFormat format;
    SDL_Palette     palette;  // its colors are a shared_palette's
};

// Palettes. Each 8-bit surface has 256 colours of 4 bytes, and nearly all of
// the game's 5,000 (UFO) to 6,500 (TFTD) surfaces have the same few
// palettes: with a copy each that was 4.4 MB for UFO and 6.3 MB for TFTD
// (scout 3), and TFTD did not load (build 5: "Not enough space"). Here a
// palette that SDL_SetColors() makes is looked up among those that exist,
// and shared. A shared palette is never written in place: a change makes or
// finds another. The screen and the pictures from IMG_Load() and
// SDL_LoadBMP() get a private palette instead, because the game and this
// file write their colours directly (Mod.cpp sets colour 255 of an LBM's).
typedef struct shared_palette {
    struct shared_palette* next;
    uint32_t               refs;  // the surfaces that use it
    uint32_t               hash;
    bool                   shared;  // in the list, never written in place
    SDL_Color              colors[256];
} shared_palette;

static shared_palette*   palettes;  // the shared ones
static shared_palette*   gray;      // SDL 1.2's first palette, kept for ever
static SemaphoreHandle_t palette_lock;
static StaticSemaphore_t palette_lock_buf;

__attribute__((constructor)) static void palette_lock_init(void)
{
    palette_lock = xSemaphoreCreateMutexStatic(&palette_lock_buf);
}

static shared_palette* palette_of(const SDL_Palette* p)
{
    return (shared_palette*)((char*)p->colors - offsetof(shared_palette, colors));
}

static uint32_t palette_hash(const SDL_Color* c)
{
    const uint32_t* w = (const uint32_t*)c;
    uint32_t        h = 2166136261u;
    for (int i = 0; i < 256; i++) {
        h = (h ^ w[i]) * 16777619u;
    }
    return h;
}

static shared_palette* palette_new(const SDL_Color* colors, bool shared)
{
    shared_palette* sp = heap_caps_malloc(sizeof(*sp), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (sp == NULL) {
        sp = malloc(sizeof(*sp));
    }
    if (sp == NULL) {
        return NULL;
    }
    memcpy(sp->colors, colors, sizeof(sp->colors));
    sp->refs   = 1;
    sp->shared = shared;
    sp->hash   = shared ? palette_hash(colors) : 0;
    sp->next   = NULL;
    return sp;
}

// A shared palette with these colours, with one more user. NULL: no memory.
static shared_palette* palette_find(const SDL_Color* colors)
{
    const uint32_t h = palette_hash(colors);
    xSemaphoreTake(palette_lock, portMAX_DELAY);
    for (shared_palette* sp = palettes; sp != NULL; sp = sp->next) {
        if (sp->hash == h && memcmp(sp->colors, colors, sizeof(sp->colors)) == 0) {
            sp->refs++;
            xSemaphoreGive(palette_lock);
            return sp;
        }
    }
    shared_palette* sp = palette_new(colors, true);
    if (sp != NULL) {
        sp->next = palettes;
        palettes = sp;
    }
    xSemaphoreGive(palette_lock);
    return sp;
}

static void palette_release(shared_palette* sp)
{
    xSemaphoreTake(palette_lock, portMAX_DELAY);
    if (--sp->refs == 0) {
        if (sp->shared) {
            shared_palette** at = &palettes;
            while (*at != sp) {
                at = &(*at)->next;
            }
            *at = sp->next;
        }
        heap_caps_free(sp);
    }
    xSemaphoreGive(palette_lock);
}

// Give `s` a palette of its own, with the same colours, to write in place.
static bool palette_make_private(SDL_Surface* s)
{
    if (s == NULL || s->format->palette == NULL) {
        return false;
    }
    shared_palette* old = palette_of(s->format->palette);
    if (!old->shared) {
        return true;
    }
    shared_palette* sp = palette_new(old->colors, false);
    if (sp == NULL) {
        return false;
    }
    s->format->palette->colors = sp->colors;
    palette_release(old);
    return true;
}

// Goes up whenever a palette may have changed, so that SDL_MapRGB() knows
// when its last answer is old. The game task and the loader thread both
// change palettes: an atomic add, so that no change is lost. It goes up
// after a change, so that an answer found during the change is old.
static unsigned palette_serial;

static void palette_changed(void)
{
    __atomic_fetch_add(&palette_serial, 1, __ATOMIC_RELEASE);
}

// A surface without pixels: the format, and a palette for 8 bits.
static SDL_Surface* new_surface(int width, int height, int depth, Uint32 r, Uint32 g, Uint32 b, Uint32 a)
{
    if (depth != 8 && depth != 16 && depth != 24 && depth != 32) {
        SDL_SetError("No %d-bit surfaces", depth);
        return NULL;
    }
    const size_t size = sizeof(struct surface_block);
    struct surface_block* block =
        (struct surface_block*)heap_caps_calloc(1, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (block == NULL) {
        block = (struct surface_block*)calloc(1, size);
    }
    if (block == NULL) {
        SDL_SetError("Out of memory");
        return NULL;
    }
    SDL_Surface*     s = &block->surface;
    SDL_PixelFormat* f = &block->format;
    if (depth == 8) {
        // Black to white, as SDL 1.2 starts an 8-bit surface.
        xSemaphoreTake(palette_lock, portMAX_DELAY);
        if (gray != NULL) {
            gray->refs++;
        }
        xSemaphoreGive(palette_lock);
        if (gray == NULL) {
            SDL_Color c[256];
            for (int i = 0; i < 256; i++) {
                c[i] = (SDL_Color){(Uint8)i, (Uint8)i, (Uint8)i, 0};
            }
            shared_palette* g = palette_find(c);
            if (g == NULL) {
                heap_caps_free(block);
                SDL_SetError("Out of memory");
                return NULL;
            }
            g->refs++;  // kept for ever: the next surfaces start with it
            gray = g;
        }
        block->palette.ncolors = 256;
        block->palette.colors  = gray->colors;
        f->palette             = &block->palette;
        palette_changed();
        r = g = b = a = 0;
    }
    set_masks(f, depth, r, g, b, a);
    s->format      = f;
    s->w           = width;
    s->h           = height;
    s->pitch       = (Uint16)(((width * f->BytesPerPixel) + 3) & ~3);
    s->refcount    = 1;
    s->clip_rect.w = (Uint16)width;
    s->clip_rect.h = (Uint16)height;
    return s;
}

SDL_Surface* SDL_CreateRGBSurface(Uint32 flags, int width, int height, int depth, Uint32 Rmask, Uint32 Gmask,
                                  Uint32 Bmask, Uint32 Amask)
{
    SDL_Surface* s = new_surface(width, height, depth, Rmask, Gmask, Bmask, Amask);
    if (s == NULL) {
        return NULL;
    }
    s->flags = flags & (SDL_SWSURFACE | SDL_SRCALPHA);
    const size_t size = (size_t)s->pitch * (height > 0 ? height : 1);
    s->pixels         = heap_caps_calloc(1, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s->pixels == NULL) {
        s->pixels = calloc(1, size);
    }
    if (s->pixels == NULL) {
        ESP_LOGW(TAG, "No memory for a %dx%d surface of %d bits", width, height, depth);
        heap_caps_free(s);
        SDL_SetError("Out of memory");
        return NULL;
    }
    return s;
}

SDL_Surface* SDL_CreateRGBSurfaceFrom(void* pixels, int width, int height, int depth, int pitch, Uint32 Rmask,
                                      Uint32 Gmask, Uint32 Bmask, Uint32 Amask)
{
    SDL_Surface* s = new_surface(width, height, depth, Rmask, Gmask, Bmask, Amask);
    if (s == NULL) {
        return NULL;
    }
    s->flags  = SDL_PREALLOC;
    s->pixels = pixels;
    s->pitch  = (Uint16)pitch;
    return s;
}

void SDL_FreeSurface(SDL_Surface* s)
{
    // The screen stays: SDL_SetVideoMode() changes it.
    if (s == NULL || s == screen) {
        return;
    }
    if (--s->refcount > 0) {
        return;
    }
    if ((s->flags & SDL_PREALLOC) == 0) {
        heap_caps_free(s->pixels);
    }
    if (s->format->palette != NULL) {
        palette_release(palette_of(s->format->palette));
    }
    palette_changed();  // its palette's memory may come back as a new one
    heap_caps_free(s);  // the surface_block
}

SDL_Surface* SDL_ConvertSurface(SDL_Surface* src, SDL_PixelFormat* fmt, Uint32 flags)
{
    if (src == NULL || fmt == NULL) {
        SDL_SetError("SDL_ConvertSurface: no surface");
        return NULL;
    }
    if (fmt->BitsPerPixel != src->format->BitsPerPixel) {
        SDL_SetError("No conversion from %d to %d bits", src->format->BitsPerPixel, fmt->BitsPerPixel);
        return NULL;
    }
    SDL_Surface* s = SDL_CreateRGBSurface(flags, src->w, src->h, fmt->BitsPerPixel, fmt->Rmask, fmt->Gmask,
                                          fmt->Bmask, fmt->Amask);
    if (s == NULL) {
        return NULL;
    }
    if (src->format->palette != NULL && s->format->palette != NULL) {
        const int n = src->format->palette->ncolors < 256 ? src->format->palette->ncolors : 256;
        SDL_SetColors(s, src->format->palette->colors, 0, n);
        s->format->palette->ncolors = n;
    }
    const int row = src->w * src->format->BytesPerPixel;
    for (int y = 0; y < src->h; y++) {
        memcpy((Uint8*)s->pixels + y * s->pitch, (const Uint8*)src->pixels + y * src->pitch, (size_t)row);
    }
    if (src->flags & SDL_SRCCOLORKEY) {
        s->flags |= SDL_SRCCOLORKEY;
        s->format->colorkey = src->format->colorkey;
    }
    return s;
}

SDL_bool SDL_SetClipRect(SDL_Surface* s, const SDL_Rect* rect)
{
    if (s == NULL) {
        return SDL_FALSE;
    }
    if (rect == NULL) {
        s->clip_rect.x = 0;
        s->clip_rect.y = 0;
        s->clip_rect.w = (Uint16)s->w;
        s->clip_rect.h = (Uint16)s->h;
        return SDL_TRUE;
    }
    int x0 = rect->x, y0 = rect->y, x1 = rect->x + rect->w, y1 = rect->y + rect->h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > s->w) x1 = s->w;
    if (y1 > s->h) y1 = s->h;
    if (x1 <= x0 || y1 <= y0) {
        s->clip_rect.x = s->clip_rect.y = 0;
        s->clip_rect.w = s->clip_rect.h = 0;
        return SDL_FALSE;
    }
    s->clip_rect.x = (Sint16)x0;
    s->clip_rect.y = (Sint16)y0;
    s->clip_rect.w = (Uint16)(x1 - x0);
    s->clip_rect.h = (Uint16)(y1 - y0);
    return SDL_TRUE;
}

int SDL_SetColorKey(SDL_Surface* s, Uint32 flag, Uint32 key)
{
    if (s == NULL) {
        return -1;
    }
    if (flag & SDL_SRCCOLORKEY) {
        s->flags |= SDL_SRCCOLORKEY;
        s->format->colorkey = key;
    } else {
        s->flags &= ~SDL_SRCCOLORKEY;
        s->format->colorkey = 0;
    }
    return 0;
}

int SDL_LockSurface(SDL_Surface* s)
{
    (void)s;
    return 0;
}

void SDL_UnlockSurface(SDL_Surface* s)
{
    (void)s;
}

typedef uint32_t __attribute__((may_alias)) word_t;

// One row of an 8-bit blit with a colour key: the pixels that are not `key`.
// Four at a time where the source is word aligned: a word without the key
// is copied whole and a word of only the key is skipped. Most of a widget is
// one or the other.
static void IRAM_ATTR blit_row_key8(Uint8* out, const Uint8* in, int w, Uint8 key)
{
    int x = 0;
    for (; x < w && ((uintptr_t)(in + x) & 3) != 0; x++) {
        if (in[x] != key) {
            out[x] = in[x];
        }
    }
    const uint32_t keys        = key * 0x01010101u;
    const bool     out_aligned = ((uintptr_t)(out + x) & 3) == 0;
    for (; x + 4 <= w; x += 4) {
        const uint32_t v = *(const word_t*)(in + x);
        const uint32_t t = v ^ keys;  // a zero byte where the key is
        if (((t - 0x01010101u) & ~t & 0x80808080u) == 0) {
            if (out_aligned) {
                *(word_t*)(out + x) = v;
            } else {
                out[x]     = (Uint8)v;
                out[x + 1] = (Uint8)(v >> 8);
                out[x + 2] = (Uint8)(v >> 16);
                out[x + 3] = (Uint8)(v >> 24);
            }
        } else if (t != 0) {
            for (int i = 0; i < 4; i++) {
                if (in[x + i] != key) {
                    out[x + i] = in[x + i];
                }
            }
        }
    }
    for (; x < w; x++) {
        if (in[x] != key) {
            out[x] = in[x];
        }
    }
}

// An 8-bit surface onto one of more bits (the game's screenshot): each index
// through the source palette, in the destination's format.
static void blit_8_to_rgb(SDL_Surface* src, int sx, int sy, SDL_Surface* dst, int dx, int dy, int w, int h)
{
    Uint32             map[256];
    const SDL_Palette* pal = src->format->palette;
    for (int i = 0; i < 256; i++) {
        const SDL_Color c = (pal != NULL && i < pal->ncolors) ? pal->colors[i] : (SDL_Color){0, 0, 0, 0};
        map[i]            = SDL_MapRGB(dst->format, c.r, c.g, c.b);
    }
    const bool  keyed = (src->flags & SDL_SRCCOLORKEY) != 0;
    const Uint8 key   = (Uint8)src->format->colorkey;
    const int   bpp   = dst->format->BytesPerPixel;
    for (int y = 0; y < h; y++) {
        const Uint8* in  = (const Uint8*)src->pixels + (sy + y) * src->pitch + sx;
        Uint8*       out = (Uint8*)dst->pixels + (dy + y) * dst->pitch + dx * bpp;
        for (int x = 0; x < w; x++, out += bpp) {
            if (keyed && in[x] == key) {
                continue;
            }
            const Uint32 v = map[in[x]];
            if (bpp == 2) {
                *(Uint16*)out = (Uint16)v;
            } else if (bpp == 4) {
                *(Uint32*)out = v;
            } else {
                out[0] = (Uint8)v;
                out[1] = (Uint8)(v >> 8);
                out[2] = (Uint8)(v >> 16);
            }
        }
    }
}

// SDL 1.2's blit: clipped to the source and to the destination's clip
// rectangle, and `dstrect` gets the rectangle that was drawn. 8-bit pixels
// are copied as they are, without looking at the palettes. Other depths
// must be the same on both sides, except 8 bits onto more.
int SDL_UpperBlit(SDL_Surface* src, SDL_Rect* srcrect, SDL_Surface* dst, SDL_Rect* dstrect)
{
    if (src == NULL || dst == NULL || src->pixels == NULL || dst->pixels == NULL) {
        SDL_SetError("SDL_UpperBlit: passed a NULL surface");
        return -1;
    }
    const int sbits = src->format->BitsPerPixel;
    const int dbits = dst->format->BitsPerPixel;
    if (sbits != dbits && sbits != 8) {
        SDL_SetError("No blit from %d to %d bits", sbits, dbits);
        return -1;
    }
    int dx = dstrect ? dstrect->x : 0;
    int dy = dstrect ? dstrect->y : 0;
    int sx = 0, sy = 0, w = src->w, h = src->h;
    if (srcrect != NULL) {
        sx = srcrect->x;
        sy = srcrect->y;
        w  = srcrect->w;
        h  = srcrect->h;
        // Clip to the source. What is cut off on the left or the top moves
        // the destination too, as in SDL 1.2.
        if (sx < 0) {
            w += sx;
            dx -= sx;
            sx = 0;
        }
        if (sy < 0) {
            h += sy;
            dy -= sy;
            sy = 0;
        }
        if (sx + w > src->w) w = src->w - sx;
        if (sy + h > src->h) h = src->h - sy;
    }
    // Clip to the destination's clip rectangle.
    const SDL_Rect* c = &dst->clip_rect;
    if (dx < c->x) {
        const int d = c->x - dx;
        sx += d;
        w -= d;
        dx = c->x;
    }
    if (dy < c->y) {
        const int d = c->y - dy;
        sy += d;
        h -= d;
        dy = c->y;
    }
    if (dx + w > c->x + c->w) w = c->x + c->w - dx;
    if (dy + h > c->y + c->h) h = c->y + c->h - dy;
    if (dstrect != NULL) {
        dstrect->x = (Sint16)dx;
        dstrect->y = (Sint16)dy;
        dstrect->w = (Uint16)(w > 0 ? w : 0);
        dstrect->h = (Uint16)(h > 0 ? h : 0);
    }
    if (w <= 0 || h <= 0) {
        return 0;
    }
    if (sbits != dbits) {
        blit_8_to_rgb(src, sx, sy, dst, dx, dy, w, h);
        return 0;
    }
    const int    bpp   = src->format->BytesPerPixel;
    const bool   keyed = (src->flags & SDL_SRCCOLORKEY) != 0;
    const Uint8* in    = (const Uint8*)src->pixels + sy * src->pitch + sx * bpp;
    Uint8*       out   = (Uint8*)dst->pixels + dy * dst->pitch + dx * bpp;
    for (int y = 0; y < h; y++, in += src->pitch, out += dst->pitch) {
        if (keyed && bpp == 1) {
            blit_row_key8(out, in, w, (Uint8)src->format->colorkey);
        } else if (keyed && bpp == 4) {
            const Uint32* i32 = (const Uint32*)in;
            Uint32*       o32 = (Uint32*)out;
            for (int x = 0; x < w; x++) {
                if (i32[x] != src->format->colorkey) {
                    o32[x] = i32[x];
                }
            }
        } else if (keyed && bpp == 2) {
            const Uint16* i16 = (const Uint16*)in;
            Uint16*       o16 = (Uint16*)out;
            for (int x = 0; x < w; x++) {
                if (i16[x] != (Uint16)src->format->colorkey) {
                    o16[x] = i16[x];
                }
            }
        } else {
            memmove(out, in, (size_t)w * bpp);
        }
    }
    return 0;
}

// Nearest-neighbour stretch, the same depth on both sides.
int SDL_SoftStretch(SDL_Surface* src, SDL_Rect* srcrect, SDL_Surface* dst, SDL_Rect* dstrect)
{
    if (src == NULL || dst == NULL || src->format->BytesPerPixel != dst->format->BytesPerPixel) {
        SDL_SetError("SDL_SoftStretch: surfaces differ");
        return -1;
    }
    SDL_Rect s = srcrect ? *srcrect : (SDL_Rect){0, 0, (Uint16)src->w, (Uint16)src->h};
    SDL_Rect d = dstrect ? *dstrect : (SDL_Rect){0, 0, (Uint16)dst->w, (Uint16)dst->h};
    if (s.w == 0 || s.h == 0 || d.w == 0 || d.h == 0) {
        return 0;
    }
    const int bpp = src->format->BytesPerPixel;
    for (int y = 0; y < d.h; y++) {
        const int ty = d.y + y;
        if (ty < 0 || ty >= dst->h) {
            continue;
        }
        const int    syy = s.y + (y * s.h) / d.h;
        const Uint8* in  = (const Uint8*)src->pixels + syy * src->pitch;
        Uint8*       out = (Uint8*)dst->pixels + ty * dst->pitch;
        for (int x = 0; x < d.w; x++) {
            const int tx = d.x + x;
            if (tx < 0 || tx >= dst->w) {
                continue;
            }
            const int sxx = s.x + (x * s.w) / d.w;
            memcpy(out + tx * bpp, in + sxx * bpp, (size_t)bpp);
        }
    }
    return 0;
}

int SDL_FillRect(SDL_Surface* dst, SDL_Rect* dstrect, Uint32 color)
{
    if (dst == NULL || dst->pixels == NULL) {
        return 0;
    }
    int x0 = dstrect ? dstrect->x : 0;
    int y0 = dstrect ? dstrect->y : 0;
    int x1 = dstrect ? x0 + dstrect->w : dst->w;
    int y1 = dstrect ? y0 + dstrect->h : dst->h;
    const SDL_Rect* c = &dst->clip_rect;
    if (x0 < c->x) x0 = c->x;
    if (y0 < c->y) y0 = c->y;
    if (x1 > c->x + c->w) x1 = c->x + c->w;
    if (y1 > c->y + c->h) y1 = c->y + c->h;
    const int bpp = dst->format->BytesPerPixel;
    for (int y = y0; y < y1 && x1 > x0; y++) {
        Uint8* row = (Uint8*)dst->pixels + y * dst->pitch + x0 * bpp;
        if (bpp == 1) {
            memset(row, (int)color, (size_t)(x1 - x0));
        } else {
            for (int x = 0; x < x1 - x0; x++) {
                memcpy(row + x * bpp, &color, (size_t)bpp);
            }
        }
    }
    return 0;
}

// Colours

// The last colour asked of a palette, and its index. The game task and the
// loader thread both ask: the lock keeps the four fields together.
static struct {
    const SDL_Palette* palette;
    unsigned           serial;
    Uint32             rgb;
    Uint32             index;
} map_cache;
static portMUX_TYPE map_cache_lock = portMUX_INITIALIZER_UNLOCKED;

// The palette entry nearest to r, g, b, the first one of equal distance:
// as SDL 1.2 does it.
static Uint32 nearest_index(const SDL_Palette* pal, Uint8 r, Uint8 g, Uint8 b)
{
    const Uint32   rgb    = ((Uint32)r << 16) | ((Uint32)g << 8) | b;
    // Read before the search: a change during the search makes the answer
    // old at once.
    const unsigned serial = __atomic_load_n(&palette_serial, __ATOMIC_ACQUIRE);
    taskENTER_CRITICAL(&map_cache_lock);
    const bool   hit       = map_cache.palette == pal && map_cache.serial == serial && map_cache.rgb == rgb;
    const Uint32 hit_index = map_cache.index;
    taskEXIT_CRITICAL(&map_cache_lock);
    if (hit) {
        return hit_index;
    }
    Uint32 best      = 0;
    int    best_dist = 0x7FFFFFFF;
    for (int i = 0; i < pal->ncolors; i++) {
        const SDL_Color c    = pal->colors[i];
        const int       dr   = (int)c.r - r;
        const int       dg   = (int)c.g - g;
        const int       db   = (int)c.b - b;
        const int       dist = dr * dr + dg * dg + db * db;
        if (dist < best_dist) {
            best      = (Uint32)i;
            best_dist = dist;
            if (dist == 0) {
                break;
            }
        }
    }
    taskENTER_CRITICAL(&map_cache_lock);
    map_cache.palette = pal;
    map_cache.serial  = serial;
    map_cache.rgb     = rgb;
    map_cache.index   = best;
    taskEXIT_CRITICAL(&map_cache_lock);
    return best;
}

Uint32 SDL_MapRGB(const SDL_PixelFormat* const format, const Uint8 r, const Uint8 g, const Uint8 b)
{
    if (format->palette != NULL) {
        return nearest_index(format->palette, r, g, b);
    }
    return ((Uint32)(r >> format->Rloss) << format->Rshift) | ((Uint32)(g >> format->Gloss) << format->Gshift) |
           ((Uint32)(b >> format->Bloss) << format->Bshift);
}

Uint32 SDL_MapRGBA(const SDL_PixelFormat* const format, const Uint8 r, const Uint8 g, const Uint8 b, const Uint8 a)
{
    if (format->palette != NULL) {
        return nearest_index(format->palette, r, g, b);
    }
    return SDL_MapRGB(format, r, g, b) | ((((Uint32)a >> format->Aloss) << format->Ashift) & format->Amask);
}

// One channel of a pixel back to 8 bits, the low bits filled from the high.
static Uint8 channel(Uint32 pixel, Uint32 mask, Uint8 shift, Uint8 loss)
{
    if (mask == 0) {
        return 0;
    }
    const Uint32 v = (pixel & mask) >> shift;
    Uint32       c = v << loss;
    if (loss > 0 && loss < 8) {
        c |= v >> (8 - 2 * loss > 0 ? 8 - 2 * loss : 0);
    }
    return (Uint8)(c > 255 ? 255 : c);
}

void SDL_GetRGBA(Uint32 pixel, const SDL_PixelFormat* const fmt, Uint8* r, Uint8* g, Uint8* b, Uint8* a)
{
    if (fmt->palette != NULL) {
        const SDL_Color c = pixel < (Uint32)fmt->palette->ncolors ? fmt->palette->colors[pixel] : (SDL_Color){0, 0, 0, 0};
        *r                = c.r;
        *g                = c.g;
        *b                = c.b;
        if (a != NULL) {
            *a = 255;
        }
        return;
    }
    *r = channel(pixel, fmt->Rmask, fmt->Rshift, fmt->Rloss);
    *g = channel(pixel, fmt->Gmask, fmt->Gshift, fmt->Gloss);
    *b = channel(pixel, fmt->Bmask, fmt->Bshift, fmt->Bloss);
    if (a != NULL) {
        *a = fmt->Amask ? channel(pixel, fmt->Amask, fmt->Ashift, fmt->Aloss) : 255;
    }
}

void SDL_GetRGB(Uint32 pixel, const SDL_PixelFormat* const fmt, Uint8* r, Uint8* g, Uint8* b)
{
    SDL_GetRGBA(pixel, fmt, r, g, b, NULL);
}

int SDL_SetColors(SDL_Surface* s, SDL_Color* colors, int first, int ncolors)
{
    if (s == NULL || s->format->palette == NULL) {
        return 0;
    }
    SDL_Palette* p       = s->format->palette;
    bool         changed = false;
    if (colors == NULL || first < 0) {
        return 0;
    }
    shared_palette* sp = palette_of(p);
    if (sp->shared) {
        // Not in place: find or make the palette with the new colours.
        SDL_Color next[256];
        memcpy(next, sp->colors, sizeof(next));
        for (int i = 0; i < ncolors && first + i < 256; i++) {
            next[first + i] = colors[i];
        }
        if (memcmp(next, sp->colors, sizeof(next)) == 0) {
            return 1;
        }
        shared_palette* found = palette_find(next);
        if (found == NULL) {
            SDL_SetError("Out of memory");
            return 0;
        }
        p->colors = found->colors;
        palette_release(sp);
        palette_changed();
        return 1;
    }
    for (int i = 0; i < ncolors && first + i < p->ncolors; i++) {
        const SDL_Color c    = colors[i];
        p->colors[first + i] = c;
        if (s->hwdata != NULL) {
            s->hwdata->clut[first + i] = 0xFF000000u | ((Uint32)c.r << 16) | ((Uint32)c.g << 8) | c.b;
            const Uint16 rgb = (Uint16)(((c.r >> 3) << 11) | ((c.g >> 2) << 5) | (c.b >> 3));
            if (s->hwdata->lut[first + i] != rgb) {
                s->hwdata->lut[first + i] = rgb;
                changed                   = true;
            }
        }
    }
    palette_changed();
    if (changed && s == screen && presented) {
        if (palette_pending) {
            present();  // the second change without a frame: a fade
        } else {
            palette_pending       = true;
            palette_pending_since = esp_timer_get_time();
        }
    }
    return 1;
}

int SDL_SetPalette(SDL_Surface* s, int flags, SDL_Color* colors, int first, int ncolors)
{
    (void)flags;
    return SDL_SetColors(s, colors, first, ncolors);
}

// The end of a frame. The game always means the whole screen.
void SDL_UpdateRect(SDL_Surface* s, Sint32 x, Sint32 y, Uint32 w, Uint32 h)
{
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    if (s != screen || !display_ready) {
        return;
    }
    present();
    presented = true;
    frame_number++;
    crashlog_progress();

    const int64_t now = esp_timer_get_time();
    fps_count++;
    if (now - fps_second_start >= 1000000) {
        fps_now          = (int)((fps_count * 1000000LL + 500000) / (now - fps_second_start));
        fps_count        = 0;
        fps_second_start = now;
    }
#ifndef OXC_RELEASE
    // The frame rate in the log every 5 s, and where a frame's time goes.
    stat_frames++;
    if (stat_start == 0) {
        stat_start      = now;
        stat_frames     = 0;
        stat_convert_us = 0;
        stat_present_us = 0;
    } else if (now - stat_start >= 5000000) {
        const double frame_ms   = (now - stat_start) / 1000.0 / stat_frames;
        const double convert_ms = stat_convert_us / 1000.0 / stat_frames;
        const double present_ms = stat_present_us / 1000.0 / stat_frames;
        ESP_LOGI(TAG, "%.1f fps at %dx%d: %.1f ms a frame, %.1f game, %.1f colour conversion, %.1f waiting for the panel",
                 1000.0 / frame_ms, screen->w, screen->h, frame_ms, frame_ms - convert_ms - present_ms, convert_ms,
                 present_ms);
        stat_start      = now;
        stat_frames     = 0;
        stat_convert_us = 0;
        stat_present_us = 0;
    }
#endif
}

void SDL_UpdateRects(SDL_Surface* s, int numrects, SDL_Rect* rects)
{
    (void)numrects;
    (void)rects;
    SDL_UpdateRect(s, 0, 0, 0, 0);
}

int SDL_Flip(SDL_Surface* s)
{
    SDL_UpdateRect(s, 0, 0, 0, 0);
    return 0;
}

int SDL_VideoModeOK(int width, int height, int bpp, Uint32 flags)
{
    (void)flags;
    (void)bpp;
    // Small modes too: the PPA scales them up to the panel.
    return (width >= 64 && height >= 64 && width <= MAX_W && height <= MAX_H) ? 8 : 0;
}

// The game's own size last: OpenXcom lists these in its video options.
SDL_Rect** SDL_ListModes(SDL_PixelFormat* format, Uint32 flags)
{
    (void)format;
    (void)flags;
    static SDL_Rect  modes[] = {
        {0, 0, 800, 480}, {0, 0, 640, 480}, {0, 0, 640, 400}, {0, 0, 400, 240}, {0, 0, 320, 200},
    };
    static SDL_Rect* list[]  = {&modes[0], &modes[1], &modes[2], &modes[3], &modes[4], NULL};
    return list;
}

// The picture's shape on the panel, changed with Fn + A and kept in
// ASPECT_FILE. Square pixels unless the player chose otherwise:
//   ASPECT_DOS     the 16:10 modes up to 640x400 (320x200, 480x300 and
//                  640x400 in OpenXcom) as on a 4:3 monitor: pixels 1.2 times
//                  as tall as wide, 320x200 as 640x480. As the DOS game; the
//                  globe, which OpenXcom draws round in square pixels, is
//                  then 20% taller than wide. Other modes: square pixels.
//   ASPECT_SQUARE  square pixels: 320x200 as 760x475, the globe round.
//   ASPECT_FULL    the whole panel: 320x200 as 800x475, pixels 5% wider
//                  than tall.
enum { ASPECT_DOS, ASPECT_SQUARE, ASPECT_FULL, ASPECT_COUNT };
static const char* const aspect_names[ASPECT_COUNT] = {"dos", "square", "full"};
#define ASPECT_FILE OXC_USER_DIR "/tanmatsu-display.txt"
static int  aspect_mode = ASPECT_SQUARE;
static bool aspect_loaded;

// How tall a pixel is shown, as a part of its width.
static float pixel_aspect_of(int width, int height)
{
    if (aspect_mode != ASPECT_DOS) {
        return 1.0f;
    }
    return (width * 10 == height * 16 && width <= 640) ? 1.2f : 1.0f;
}

static void apply_aspect(int width, int height)
{
    display_set_pixel_aspect(pixel_aspect_of(width, height));
    display_set_stretch(aspect_mode == ASPECT_FULL);
}

static void load_aspect(void)
{
    aspect_loaded = true;
    FILE* f = fopen(ASPECT_FILE, "r");
    if (f == NULL) {
        return;  // not chosen yet
    }
    char name[16] = "";
    if (fgets(name, sizeof(name), f) != NULL) {
        name[strcspn(name, "\r\n ")] = '\0';
        for (int i = 0; i < ASPECT_COUNT; i++) {
            if (strcmp(name, aspect_names[i]) == 0) {
                aspect_mode = i;
            }
        }
    }
    fclose(f);
    ESP_LOGI(TAG, "Picture shape: %s", aspect_names[aspect_mode]);
}

void sdl12_video_cycle_aspect(void)
{
    aspect_mode = (aspect_mode + 1) % ASPECT_COUNT;
    ESP_LOGI(TAG, "Picture shape: %s", aspect_names[aspect_mode]);
    if (screen != NULL && display_ready) {
        apply_aspect(screen->w, screen->h);
        display_relayout();
        aspect_changed = true;  // sdl12_video_idle() shows it if the game draws nothing
    }
    FILE* f = fopen(ASPECT_FILE, "w");
    if (f != NULL) {
        fprintf(f, "%s\n", aspect_names[aspect_mode]);
        fclose(f);
    }
}

// Without memory for a new mode the game keeps the mode it has. It stops
// with an error only when there is no mode at all.
SDL_Surface* SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags)
{
    ESP_LOGI(TAG, "Video mode %dx%d, %d bits asked for", width, height, bpp);
    if (!aspect_loaded) {
        load_aspect();
    }
    // 0x0 means: the mode there is, as in SDL 1.2.
    if (width == 0 || height == 0) {
        width  = (screen != NULL && screen->pixels != NULL) ? screen->w : MAX_W;
        height = (screen != NULL && screen->pixels != NULL) ? screen->h : MAX_H;
    }
    if (!SDL_VideoModeOK(width, height, bpp, flags)) {
        if (screen != NULL && screen->pixels != NULL) {
            ESP_LOGW(TAG, "No %dx%d mode: the game stays in %dx%d", width, height, screen->w, screen->h);
            return screen;
        }
        // An options.cfg from a PC can ask for 1920x1080. OpenXcom takes the
        // size of the surface it gets, and scales its picture to it.
        ESP_LOGW(TAG, "No %dx%d mode: %dx%d instead", width, height, MAX_W, MAX_H);
        width  = MAX_W;
        height = MAX_H;
    }

    if (screen == NULL) {
        screen = new_surface(width, height, 8, 0, 0, 0, 0);
        struct private_hwdata* hw =
            (struct private_hwdata*)heap_caps_calloc(1, sizeof(struct private_hwdata), MALLOC_CAP_INTERNAL);
        if (screen == NULL || hw == NULL) {
            SDL_SetError("Out of memory");
            screen = NULL;
            return NULL;
        }
        // The palette starts black, and is the screen's own.
        if (!palette_make_private(screen)) {
            SDL_Surface* s = screen;
            screen         = NULL;  // SDL_FreeSurface() keeps the screen
            SDL_FreeSurface(s);
            heap_caps_free(hw);
            SDL_SetError("Out of memory");
            return NULL;
        }
        memset(screen->format->palette->colors, 0, 256 * sizeof(SDL_Color));
        screen->hwdata = hw;
    }
    const bool had_mode = screen->pixels != NULL;
    if (had_mode && screen->w == width && screen->h == height) {
        return screen;
    }

    // The new screen and pictures, before the old ones go.
    const size_t size            = (size_t)width * height;
    void*        pixels          = heap_caps_aligned_alloc(64, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    Uint16*      new_pictures[2] = {display_alloc_buffer(width, height), display_alloc_buffer(width, height)};

    esp_err_t res = (pixels != NULL && new_pictures[0] != NULL && new_pictures[1] != NULL) ? ESP_OK : ESP_ERR_NO_MEM;
    if (res == ESP_OK) {
        if (display_ready) {
            display_present_wait();
        }
        apply_aspect(width, height);
        res = display_ready ? display_set_picture_size(width, height) : display_init(width, height);
        if (res != ESP_OK && had_mode) {
            apply_aspect(screen->w, screen->h);
            display_set_picture_size(screen->w, screen->h);
        }
    }
    if (res != ESP_OK) {
        heap_caps_free(pixels);
        heap_caps_free(new_pictures[0]);
        heap_caps_free(new_pictures[1]);
        if (had_mode) {
            ESP_LOGW(TAG, "No %dx%d mode (%s): the game stays in %dx%d", width, height, esp_err_to_name(res),
                     screen->w, screen->h);
            return screen;
        }
        SDL_SetError("No %dx%d mode: %s", width, height, esp_err_to_name(res));
        return NULL;
    }

    heap_caps_free(screen->pixels);
    memset(pixels, 0, size);
    screen->pixels = pixels;
    for (int i = 0; i < 2; i++) {
        heap_caps_free(pictures[i]);
        pictures[i] = new_pictures[i];
    }
    if (blend_client == NULL) {
        const ppa_client_config_t config = {
            .oper_type             = PPA_OPERATION_BLEND,
            .max_pending_trans_num = 1,
        };
        if (ppa_register_client(&config, &blend_client) != ESP_OK) {
            ESP_LOGW(TAG, "No PPA blend client, converting with the CPU");
            blend_client = NULL;
        }
    }
    display_ready   = true;
    back            = 0;
    presented       = false;
    palette_pending = false;

    screen->flags       = SDL_HWSURFACE | SDL_HWPALETTE | SDL_FULLSCREEN;
    screen->w           = width;
    screen->h           = height;
    screen->pitch       = (Uint16)width;
    screen->clip_rect.x = 0;
    screen->clip_rect.y = 0;
    screen->clip_rect.w = (Uint16)width;
    screen->clip_rect.h = (Uint16)height;
    ESP_LOGI(TAG, "Video mode %dx%d, pixel aspect %.1f, screen in %s", width, height,
             (double)pixel_aspect_of(width, height), esp_ptr_external_ram(screen->pixels) ? "PSRAM" : "internal RAM");
    return screen;
}

SDL_Surface* SDL_GetVideoSurface(void)
{
    return screen;
}

void SDL_VideoQuit(void)
{
}

const SDL_VideoInfo* SDL_GetVideoInfo(void)
{
    static SDL_PixelFormat format;
    static SDL_VideoInfo   info;
    format.BitsPerPixel  = 8;
    format.BytesPerPixel = 1;
    info.vfmt            = &format;
    info.current_w       = screen ? screen->w : MAX_W;
    info.current_h       = screen ? screen->h : MAX_H;
    return &info;
}

char* SDL_VideoDriverName(char* namebuf, int maxlen)
{
    if (namebuf != NULL && maxlen > 0) {
        strncpy(namebuf, "tanmatsu", maxlen - 1);
        namebuf[maxlen - 1] = '\0';
    }
    return namebuf;
}

// Window manager: there is no window.

static char caption[64];

void SDL_WM_SetCaption(const char* title, const char* icon)
{
    (void)icon;
    snprintf(caption, sizeof(caption), "%s", title ? title : "");
}

void SDL_WM_GetCaption(char** title, char** icon)
{
    if (title != NULL) {
        *title = caption;
    }
    if (icon != NULL) {
        *icon = caption;
    }
}

void SDL_WM_SetIcon(SDL_Surface* icon, Uint8* mask)
{
    (void)icon;
    (void)mask;
}

int SDL_WM_ToggleFullScreen(SDL_Surface* surface)
{
    (void)surface;
    return 1;
}

SDL_GrabMode SDL_WM_GrabInput(SDL_GrabMode mode)
{
    static SDL_GrabMode grab = SDL_GRAB_OFF;
    if (mode != SDL_GRAB_QUERY) {
        grab = mode;
    }
    return grab;
}

// No window system: 0, as SDL 1.2 says when it has no information.
int SDL_GetWMInfo(SDL_SysWMinfo* info)
{
    (void)info;
    SDL_SetError("No window manager");
    return 0;
}

// Pictures

static Uint32 le32(const Uint8* p)
{
    return (Uint32)p[0] | ((Uint32)p[1] << 8) | ((Uint32)p[2] << 16) | ((Uint32)p[3] << 24);
}

// An uncompressed BMP of 1, 4, 8 (as an 8-bit surface with the BMP's
// palette), 24 or 32 bits. OpenXcom has its DOS font as one (Font.cpp).
SDL_Surface* SDL_LoadBMP_RW(SDL_RWops* src, int freesrc)
{
    if (src == NULL) {
        return NULL;  // SDL_RWFromFile() said why
    }
    SDL_Surface* s    = NULL;
    Uint8*       line = NULL;
    Uint8        head[54];
    const int    start = SDL_RWtell(src);
    if (SDL_RWread(src, head, 1, 54) != 54 || head[0] != 'B' || head[1] != 'M') {
        SDL_SetError("Not a BMP file");
        goto done;
    }
    const Uint32 offset = le32(head + 10);
    const Uint32 hsize  = le32(head + 14);
    int          w      = (Sint32)le32(head + 18);
    int          h      = (Sint32)le32(head + 22);
    const int    bits   = head[28] | (head[29] << 8);
    const Uint32 comp   = le32(head + 30);
    Uint32       ncol   = le32(head + 46);
    const bool   top_down = h < 0;
    if (top_down) {
        h = -h;
    }
    if (hsize < 40 || comp != 0 || w <= 0 || h <= 0 || w > 4096 || h > 4096 ||
        (bits != 1 && bits != 4 && bits != 8 && bits != 24 && bits != 32)) {
        SDL_SetError("BMP of a kind this does not read (%d bits, compression %u)", bits, (unsigned)comp);
        goto done;
    }
    if (bits <= 8) {
        s = SDL_CreateRGBSurface(0, w, h, 8, 0, 0, 0, 0);
    } else {
        s = SDL_CreateRGBSurface(0, w, h, bits, 0x00FF0000, 0x0000FF00, 0x000000FF, 0);
    }
    if (s == NULL) {
        goto done;
    }
    if (bits <= 8) {
        if (ncol == 0 || ncol > (1u << bits)) {
            ncol = 1u << bits;
        }
        SDL_Palette* pal = s->format->palette;
        if (!palette_make_private(s)) {
            SDL_SetError("Out of memory");
            goto fail;
        }
        memset(pal->colors, 0, 256 * sizeof(SDL_Color));
        SDL_RWseek(src, start + 14 + (int)hsize, RW_SEEK_SET);
        for (Uint32 i = 0; i < ncol; i++) {
            Uint8 bgrx[4];
            if (SDL_RWread(src, bgrx, 1, 4) != 4) {
                SDL_SetError("BMP palette cut short");
                goto fail;
            }
            pal->colors[i] = (SDL_Color){bgrx[2], bgrx[1], bgrx[0], bgrx[3]};
        }
        pal->ncolors = (int)ncol;
        palette_changed();
    }
    const int stride = ((w * bits + 31) / 32) * 4;
    line             = (Uint8*)malloc((size_t)stride);
    if (line == NULL) {
        SDL_SetError("Out of memory");
        goto fail;
    }
    SDL_RWseek(src, start + (int)offset, RW_SEEK_SET);
    for (int row = 0; row < h; row++) {
        if (SDL_RWread(src, line, 1, stride) != stride) {
            SDL_SetError("BMP cut short");
            goto fail;
        }
        Uint8* out = (Uint8*)s->pixels + (top_down ? row : h - 1 - row) * s->pitch;
        switch (bits) {
            case 1:
                for (int x = 0; x < w; x++) {
                    out[x] = (line[x >> 3] >> (7 - (x & 7))) & 1;
                }
                break;
            case 4:
                for (int x = 0; x < w; x++) {
                    out[x] = (x & 1) ? (line[x >> 1] & 0x0F) : (line[x >> 1] >> 4);
                }
                break;
            default:
                // 8 bits, and BGR(x): the surface's masks read them as they are.
                memcpy(out, line, (size_t)w * (bits / 8));
                break;
        }
    }
    goto done;

fail:
    SDL_FreeSurface(s);
    s = NULL;
done:
    free(line);
    if (freesrc) {
        SDL_RWclose(src);
    }
    return s;
}

// SDL_image: the game loads its PNGs itself (with LodePNG). Only the window
// icon (RGBA) and PNGs that are not 8-bit come here; the vanilla data has
// none of the second kind. BMPs and LBMs (Terror from the Deep's
// backgrounds, port/img_lbm.c) load; anything else is an error, which the
// icon code allows.
SDL_Surface* tanmatsu_load_lbm(const char* file);

SDL_Surface* IMG_Load(const char* file)
{
    const char* dot = file != NULL ? strrchr(file, '.') : NULL;
    if (dot != NULL && strcasecmp(dot, ".bmp") == 0) {
        return SDL_LoadBMP(file);
    }
    if (dot != NULL && strcasecmp(dot, ".lbm") == 0) {
        SDL_Surface* s = tanmatsu_load_lbm(file);
        // Its own palette: Mod.cpp writes colour 255 of it.
        if (s != NULL && !palette_make_private(s)) {
            SDL_FreeSurface(s);
            SDL_SetError("Out of memory");
            return NULL;
        }
        return s;
    }
    SDL_SetError("No image loader for %s", file != NULL ? file : "(null)");
    return NULL;
}

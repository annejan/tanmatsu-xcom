// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The SDL_gfx 2.0 primitives that OpenXcom uses (shim/SDL_gfxPrimitives.h),
// written for this port. They draw on surfaces of 8, 16, 24 or 32 bits and
// keep to the surface's clip rectangle.
//
// The game draws on 8-bit surfaces. It gives each colour as 0xRRGGBBFF, made
// from an entry of the surface's own palette, and SDL_MapRGBA() turns it back
// into that entry (port/sdl12_video.c keeps the last answer).
//
// texturedPolygon() draws the land of the globe, every time the globe moves,
// so it is the fast one: one pass over the rows, and the texture repeats
// across the surface as with SDL_gfx (texture pixel x - dx, y + dy).
//
// The polygons cover the same pixels as SDL_gfx's: the edges are crossed at
// the same 16.16 points and rounded the same way, so that polygons that share
// an edge neither overlap nor leave a gap.

#include <SDL.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "SDL_gfxPrimitives.h"

// What a primitive draws with: the surface, the colour, and the clip
// rectangle with its right and bottom edges inclusive.
typedef struct {
    SDL_Surface* dst;
    Uint32       pixel;  // the colour in the surface's format
    Uint8        r, g, b, a;
    int          bpp;  // bytes per pixel
    int          x0, y0, x1, y1;
} pen_t;

// -1 for a bad surface, 0 when there is nothing to draw (an empty clip
// rectangle or a colour with alpha 0), 1 to draw.
static int pen_start(pen_t* p, SDL_Surface* dst, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{
    if (dst == NULL || dst->pixels == NULL || dst->format == NULL) {
        SDL_SetError("SDL_gfx: no surface");
        return -1;
    }
    const int bpp = dst->format->BytesPerPixel;
    if (bpp < 1 || bpp > 4) {
        SDL_SetError("SDL_gfx: no %d-byte pixels", bpp);
        return -1;
    }
    p->dst = dst;
    p->r   = r;
    p->g   = g;
    p->b   = b;
    p->a   = a;
    p->bpp = bpp;
    p->x0  = dst->clip_rect.x;
    p->y0  = dst->clip_rect.y;
    p->x1  = dst->clip_rect.x + dst->clip_rect.w - 1;
    p->y1  = dst->clip_rect.y + dst->clip_rect.h - 1;
    if (dst->clip_rect.w == 0 || dst->clip_rect.h == 0 || a == 0) {
        return 0;
    }
    p->pixel = SDL_MapRGBA(dst->format, r, g, b, a);
    return 1;
}

static inline Uint8* pixel_at(SDL_Surface* s, int bpp, int x, int y)
{
    return (Uint8*)s->pixels + y * s->pitch + x * bpp;
}

static inline Uint32 read_pixel(const Uint8* q, int bpp)
{
    switch (bpp) {
        case 1:
            return q[0];
        case 2:
            return *(const Uint16*)q;
        case 3:
            return (Uint32)q[0] | ((Uint32)q[1] << 8) | ((Uint32)q[2] << 16);
        default:
            return *(const Uint32*)q;
    }
}

static inline void write_pixel(Uint8* q, int bpp, Uint32 pixel)
{
    switch (bpp) {
        case 1:
            q[0] = (Uint8)pixel;
            break;
        case 2:
            *(Uint16*)q = (Uint16)pixel;
            break;
        case 3:
            q[0] = (Uint8)pixel;
            q[1] = (Uint8)(pixel >> 8);
            q[2] = (Uint8)(pixel >> 16);
            break;
        default:
            *(Uint32*)q = pixel;
            break;
    }
}

// The colour over what is there, by its alpha. Slow, but the game draws
// everything opaque.
static void blend_pixel(const pen_t* p, Uint8* q)
{
    const SDL_PixelFormat* f = p->dst->format;
    Uint8                  r, g, b;
    SDL_GetRGB(read_pixel(q, p->bpp), f, &r, &g, &b);
    r = (Uint8)(r + ((((int)p->r - r) * p->a) >> 8));
    g = (Uint8)(g + ((((int)p->g - g) * p->a) >> 8));
    b = (Uint8)(b + ((((int)p->b - b) * p->a) >> 8));
    write_pixel(q, p->bpp, SDL_MapRGB(f, r, g, b));
}

// Pixels xa..xb (inclusive) of row y.
static void span(const pen_t* p, int xa, int xb, int y)
{
    if (y < p->y0 || y > p->y1) {
        return;
    }
    if (xa < p->x0) xa = p->x0;
    if (xb > p->x1) xb = p->x1;
    if (xa > xb) {
        return;
    }
    const int n = xb - xa + 1;
    Uint8*    q = pixel_at(p->dst, p->bpp, xa, y);
    if (p->a != 255) {
        for (int i = 0; i < n; i++, q += p->bpp) {
            blend_pixel(p, q);
        }
        return;
    }
    switch (p->bpp) {
        case 1:
            memset(q, (int)p->pixel, (size_t)n);
            break;
        case 2:
            for (int i = 0; i < n; i++) {
                ((Uint16*)q)[i] = (Uint16)p->pixel;
            }
            break;
        case 3:
            for (int i = 0; i < n; i++, q += 3) {
                write_pixel(q, 3, p->pixel);
            }
            break;
        default:
            for (int i = 0; i < n; i++) {
                ((Uint32*)q)[i] = p->pixel;
            }
            break;
    }
}

// Lines

static void line(const pen_t* p, int x1, int y1, int x2, int y2)
{
    // Wholly left, right, above or below the clip rectangle.
    if ((x1 < p->x0 && x2 < p->x0) || (x1 > p->x1 && x2 > p->x1) || (y1 < p->y0 && y2 < p->y0) ||
        (y1 > p->y1 && y2 > p->y1)) {
        return;
    }
    if (y1 == y2) {
        span(p, x1 < x2 ? x1 : x2, x1 < x2 ? x2 : x1, y1);
        return;
    }
    // Both ends included. With n pixels along the long axis and m rows (or
    // columns) across, the line steps across after every n/m pixels,
    // counted from the first end, as SDL_gfx draws it.
    const int  ax    = abs(x2 - x1);
    const int  ay    = abs(y2 - y1);
    const int  sx    = x1 < x2 ? 1 : -1;
    const int  sy    = y1 < y2 ? 1 : -1;
    const bool steep = ay > ax;
    const int  n     = (steep ? ay : ax) + 1;
    const int  m     = (steep ? ax : ay) + 1;
    int        e     = 0;
    int        x = x1, y = y1;
    for (int i = 0; i < n; i++) {
        if (x >= p->x0 && x <= p->x1 && y >= p->y0 && y <= p->y1) {
            Uint8* q = pixel_at(p->dst, p->bpp, x, y);
            if (p->a == 255) {
                write_pixel(q, p->bpp, p->pixel);
            } else {
                blend_pixel(p, q);
            }
        }
        e += m;
        if (e >= n) {
            e -= n;
            if (steep) {
                x += sx;
            } else {
                y += sy;
            }
        }
        if (steep) {
            y += sy;
        } else {
            x += sx;
        }
    }
}

int lineRGBA(SDL_Surface* dst, Sint16 x1, Sint16 y1, Sint16 x2, Sint16 y2, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{
    pen_t     p;
    const int res = pen_start(&p, dst, r, g, b, a);
    if (res > 0) {
        line(&p, x1, y1, x2, y2);
    }
    return res < 0 ? -1 : 0;
}

int lineColor(SDL_Surface* dst, Sint16 x1, Sint16 y1, Sint16 x2, Sint16 y2, Uint32 color)
{
    return lineRGBA(dst, x1, y1, x2, y2, (Uint8)(color >> 24), (Uint8)(color >> 16), (Uint8)(color >> 8),
                    (Uint8)color);
}

// Circles

int filledCircleColor(SDL_Surface* dst, Sint16 x, Sint16 y, Sint16 rad, Uint32 color)
{
    if (rad < 0) {
        return -1;
    }
    pen_t     p;
    const int res = pen_start(&p, dst, (Uint8)(color >> 24), (Uint8)(color >> 16), (Uint8)(color >> 8), (Uint8)color);
    if (res <= 0) {
        return res;
    }
    // The midpoint circle, from the top down to 45 degrees: (cx, cy) with
    // cx going up. The rows cy away from the centre get the first (smallest)
    // cx that comes with that cy as their half width, the rows cx away get
    // cy. That is the shape SDL_gfx fills, with one pixel at the top and the
    // bottom.
    int cx = 0, cy = rad, d = 1 - rad, last_cy = -1;
    while (cx <= cy) {
        if (cy != last_cy) {
            span(&p, x - cx, x + cx, y + cy);
            if (cy != 0) {
                span(&p, x - cx, x + cx, y - cy);
            }
            last_cy = cy;
        }
        if (cx != cy) {
            span(&p, x - cy, x + cy, y + cx);
            if (cx != 0) {
                span(&p, x - cy, x + cy, y - cx);
            }
        }
        if (d < 0) {
            d += 2 * cx + 3;
        } else {
            d += 2 * (cx - cy) + 5;
            cy--;
        }
        cx++;
    }
    return 0;
}

// Polygons

typedef void (*span_fn)(const void* ctx, int xa, int xb, int y);

typedef struct {
    int ya, yb;  // ya < yb
    int xa;      // x at ya
    int dx;      // x at yb - xa
} edge_t;

// Calls `fn` for each run of pixels inside the polygon, rows y0..y1 only.
// The rule is SDL_gfx's: a row crosses an edge where ya <= y < yb, and the
// last row of the polygon also where ya < y <= yb; the crossings are 16.16
// numbers, paired from the left, each pair rounded inwards by 1/65536 and
// then to the nearest pixel.
static int scan_polygon(const Sint16* vx, const Sint16* vy, int n, int y0, int y1, span_fn fn, const void* ctx)
{
    if (vx == NULL || vy == NULL || n < 3) {
        return -1;
    }
    edge_t   edge_buf[16];
    int64_t  cross_buf[16];
    edge_t*  edges   = edge_buf;
    int64_t* crosses = cross_buf;
    if (n > 16) {
        edges   = (edge_t*)malloc((size_t)n * sizeof(edge_t));
        crosses = (int64_t*)malloc((size_t)n * sizeof(int64_t));
        if (edges == NULL || crosses == NULL) {
            free(edges);
            free(crosses);
            SDL_SetError("Out of memory");
            return -1;
        }
    }

    int miny = vy[0], maxy = vy[0];
    int ne = 0;
    for (int i = 0; i < n; i++) {
        const int j = i == 0 ? n - 1 : i - 1;
        if (vy[i] < miny) miny = vy[i];
        if (vy[i] > maxy) maxy = vy[i];
        if (vy[j] == vy[i]) {
            continue;
        }
        edge_t* e = &edges[ne++];
        if (vy[j] < vy[i]) {
            e->ya = vy[j];
            e->yb = vy[i];
            e->xa = vx[j];
            e->dx = vx[i] - vx[j];
        } else {
            e->ya = vy[i];
            e->yb = vy[j];
            e->xa = vx[i];
            e->dx = vx[j] - vx[i];
        }
    }

    if (y0 < miny) y0 = miny;
    if (y1 > maxy) y1 = maxy;
    for (int y = y0; y <= y1; y++) {
        int k = 0;
        for (int i = 0; i < ne; i++) {
            const edge_t* e = &edges[i];
            if ((y >= e->ya && y < e->yb) || (y == maxy && y > e->ya && y <= e->yb)) {
                // How far down the edge, in 1/65536, rounded down.
                const unsigned rows = (unsigned)(y - e->ya);
                const unsigned dy   = (unsigned)(e->yb - e->ya);
                const int64_t  f    = rows < 0x8000u ? (int64_t)((rows << 16) / dy)
                                                     : (int64_t)(((uint64_t)rows << 16) / dy);
                const int64_t x = f * e->dx + ((int64_t)e->xa << 16);
                // Sorted as they come: a polygon crosses a row a few times.
                int m = k++;
                while (m > 0 && crosses[m - 1] > x) {
                    crosses[m] = crosses[m - 1];
                    m--;
                }
                crosses[m] = x;
            }
        }
        for (int i = 0; i + 1 < k; i += 2) {
            int xa = (int)((crosses[i] + 1 + 0x8000) >> 16);
            int xb = (int)((crosses[i + 1] - 1 + 0x8000) >> 16);
            if (xa > xb) {
                const int t = xa;
                xa          = xb;
                xb          = t;
            }
            fn(ctx, xa, xb, y);
        }
    }

    if (edges != edge_buf) {
        free(edges);
        free(crosses);
    }
    return 0;
}

static void span_filled(const void* ctx, int xa, int xb, int y)
{
    span((const pen_t*)ctx, xa, xb, y);
}

int filledPolygonColor(SDL_Surface* dst, const Sint16* vx, const Sint16* vy, int n, Uint32 color)
{
    pen_t     p;
    const int res = pen_start(&p, dst, (Uint8)(color >> 24), (Uint8)(color >> 16), (Uint8)(color >> 8), (Uint8)color);
    if (res <= 0) {
        return res;
    }
    return scan_polygon(vx, vy, n, p.y0, p.y1, span_filled, &p);
}

typedef struct {
    SDL_Surface*       dst;
    const SDL_Surface* tex;
    int                bpp;
    int                dx, dy;  // texture offset
    bool               keyed;   // the texture's colour key pixels are not drawn
    Uint32             key;
    int                x0, x1;  // clip, inclusive
} textured_t;

// Pixels xa..xb of row y from the texture, which repeats in both directions.
static void span_textured(const void* ctx, int xa, int xb, int y)
{
    const textured_t* t = (const textured_t*)ctx;
    if (xa < t->x0) xa = t->x0;
    if (xb > t->x1) xb = t->x1;
    if (xa > xb) {
        return;
    }
    const int tw = t->tex->w;
    int       ty = (y + t->dy) % t->tex->h;
    int       tx = (xa - t->dx) % tw;
    if (ty < 0) ty += t->tex->h;
    if (tx < 0) tx += tw;

    const int    bpp  = t->bpp;
    const Uint8* row  = (const Uint8*)t->tex->pixels + ty * t->tex->pitch;
    Uint8*       out  = pixel_at(t->dst, bpp, xa, y);
    int          left = xb - xa + 1;
    while (left > 0) {
        int run = tw - tx;
        if (run > left) run = left;
        const Uint8* in = row + tx * bpp;
        if (!t->keyed) {
            memcpy(out, in, (size_t)run * bpp);
        } else if (bpp == 1) {
            const Uint8 key = (Uint8)t->key;
            for (int i = 0; i < run; i++) {
                if (in[i] != key) {
                    out[i] = in[i];
                }
            }
        } else {
            for (int i = 0; i < run; i++) {
                const Uint32 v = read_pixel(in + i * bpp, bpp);
                if (v != t->key) {
                    write_pixel(out + i * bpp, bpp, v);
                }
            }
        }
        out += run * bpp;
        left -= run;
        tx = 0;
    }
}

int texturedPolygon(SDL_Surface* dst, const Sint16* vx, const Sint16* vy, int n, SDL_Surface* texture, int texture_dx,
                    int texture_dy)
{
    pen_t p;
    if (pen_start(&p, dst, 0, 0, 0, 255) < 0) {
        return -1;
    }
    if (texture == NULL || texture->pixels == NULL || texture->w <= 0 || texture->h <= 0 ||
        texture->format->BytesPerPixel != p.bpp) {
        SDL_SetError("texturedPolygon: no texture of %d-byte pixels", p.bpp);
        return -1;
    }
    if (dst->clip_rect.w == 0 || dst->clip_rect.h == 0) {
        return 0;
    }
    const textured_t t = {
        .dst   = dst,
        .tex   = texture,
        .bpp   = p.bpp,
        .dx    = texture_dx,
        .dy    = texture_dy,
        .keyed = (texture->flags & SDL_SRCCOLORKEY) != 0,
        .key   = texture->format->colorkey,
        .x0    = p.x0,
        .x1    = p.x1,
    };
    return scan_polygon(vx, vy, n, p.y0, p.y1, span_textured, &t);
}

// Text: the 95 printable ASCII characters in 8x8 cells, as SDL_gfx's font.
// The glyphs are 3x5 (small letters as capitals), one bit for each pixel,
// top row first; anything else is a block. The game uses text only in a
// debug picture (BattlescapeState::saveAIMap).

static const Uint16 glyph_digits[10] = {
    075557, 022222, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717,
};

static const Uint16 glyph_letters[26] = {
    025755, 065656, 034443, 065556, 074647, 074644, 034553, 055755, 072227, 011152, 055655, 044447, 057755,
    065555, 025552, 065644, 025563, 065655, 034216, 072222, 055557, 055552, 055775, 055255, 055222, 071247,
};

static Uint16 glyph_of(char c)
{
    if (c >= '0' && c <= '9') {
        return glyph_digits[c - '0'];
    }
    if (c >= 'a' && c <= 'z') {
        c = (char)(c - 'a' + 'A');
    }
    if (c >= 'A' && c <= 'Z') {
        return glyph_letters[c - 'A'];
    }
    switch (c) {
        case ' ': return 0;
        case '!': return 022202;
        case '"': return 055000;
        case '%': return 051245;
        case '\'': return 022000;
        case '(': return 012221;
        case ')': return 042224;
        case '*': return 005250;
        case '+': return 002720;
        case ',': return 000024;
        case '-': return 000700;
        case '.': return 000002;
        case '/': return 011244;
        case ':': return 002020;
        case ';': return 002024;
        case '<': return 012421;
        case '=': return 007070;
        case '>': return 042124;
        case '?': return 071202;
        case '[': return 064446;
        case ']': return 031113;
        case '_': return 000007;
        default: return 077777;
    }
}

static void character(const pen_t* p, int x, int y, char c)
{
    const Uint16 glyph = glyph_of(c);
    for (int row = 0; row < 5; row++) {
        for (int col = 0; col < 3; col++) {
            if ((glyph >> (14 - (row * 3 + col))) & 1) {
                span(p, x + 2 + col, x + 2 + col, y + 1 + row);
            }
        }
    }
}

int characterRGBA(SDL_Surface* dst, Sint16 x, Sint16 y, char c, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{
    pen_t     p;
    const int res = pen_start(&p, dst, r, g, b, a);
    if (res > 0) {
        character(&p, x, y, c);
    }
    return res < 0 ? -1 : 0;
}

int stringRGBA(SDL_Surface* dst, Sint16 x, Sint16 y, const char* s, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{
    pen_t     p;
    const int res = pen_start(&p, dst, r, g, b, a);
    if (res > 0 && s != NULL) {
        for (int i = 0; s[i] != '\0'; i++) {
            character(&p, x + 8 * i, y, s[i]);
        }
    }
    return res < 0 ? -1 : 0;
}

int stringColor(SDL_Surface* dst, Sint16 x, Sint16 y, const char* s, Uint32 color)
{
    return stringRGBA(dst, x, y, s, (Uint8)(color >> 24), (Uint8)(color >> 16), (Uint8)(color >> 8), (Uint8)color);
}

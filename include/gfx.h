/* Small anti-aliased 2D drawing on an ARGB canvas, used by the app and the in-game menu. */
#pragma once
#include <math.h>
#include <stdint.h>

typedef struct { uint32_t *px; int w, h; } Canvas;

/* Source-over with straight alpha; `cov` is the pixel coverage, 0..255. */
static inline void gfx_blend(uint32_t *d, uint32_t c, unsigned cov) {
    unsigned sa = ((c >> 24) * cov + 127) / 255;
    if (!sa) return;
    if (sa == 255) { *d = c | 0xFF000000u; return; }
    unsigned da = *d >> 24, keep = (da * (255 - sa) + 127) / 255, oa = sa + keep;
    uint32_t r = (uint32_t)oa << 24;
    for (int k = 0; k < 24; k += 8) r |= ((((c >> k) & 255) * sa + ((*d >> k) & 255) * keep + oa / 2) / oa) << k;
    *d = r;
}

static inline uint32_t gfx_mix(uint32_t a, uint32_t b, unsigned t) { /* t: 0..255 */
    uint32_t r = 0;
    for (int k = 0; k < 32; k += 8) r |= ((((a >> k) & 255) * (255 - t) + ((b >> k) & 255) * t) / 255) << k;
    return r;
}

/* Rounded rectangle with a vertical gradient and an optional border (bw = 0: none). */
static inline void gfx_box(Canvas *c, int x, int y, int w, int h, int r, uint32_t top, uint32_t bottom, uint32_t edge, float bw) {
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    for (int j = 0; j < h; j++) {
        if (y + j < 0 || y + j >= c->h) continue;
        uint32_t fill = top == bottom ? top : gfx_mix(top, bottom, h > 1 ? (unsigned)(j * 255 / (h - 1)) : 0);
        float py = j + 0.5f, qy = py < r ? r - py : py > h - r ? py - (h - r) : 0.0f;
        float ey = py < h - py ? py : h - py;
        uint32_t *row = c->px + (size_t)(y + j) * c->w;
        for (int i = 0; i < w; i++) {
            if (x + i < 0 || x + i >= c->w) continue;
            float px = i + 0.5f, qx = px < r ? r - px : px > w - r ? px - (w - r) : 0.0f;
            float ex = px < w - px ? px : w - px;
            float inside = qx > 0 && qy > 0 ? r - sqrtf(qx * qx + qy * qy) : ex < ey ? ex : ey;
            if (inside <= -0.5f) continue;
            float cov = inside >= 0.5f ? 1.0f : inside + 0.5f;
            uint32_t col = fill;
            if (bw > 0 && inside < bw + 0.5f) {
                float t = bw + 0.5f - inside;
                col = gfx_mix(fill, edge, t >= 1 ? 255u : (unsigned)(t * 255));
            }
            gfx_blend(row + x + i, col, (unsigned)(cov * 255));
        }
    }
}

/* Draws UTF-8 text with a generated font (tools/gen_assets.py); returns the new x. */
#define GFX_TEXT(name, GlyphType)                                                                          \
static int name(Canvas *c, const GlyphType *f, int n, int h, int x, int y, const char *s, uint32_t col, int maxx) { \
    while (*s) {                                                                                           \
        unsigned cp = (unsigned char)*s++;                                                                 \
        if (cp >= 0xC0) { int k = cp >= 0xE0 ? (cp >= 0xF0 ? 3 : 2) : 1; cp &= 0x3F >> k;                  \
            while (k-- && *s) cp = (cp << 6) | (*s++ & 0x3F); }                                            \
        const GlyphType *g = &f['?' - 32];                                                                 \
        for (int i = 0; i < n; i++) if (f[i].cp == (int)cp) { g = &f[i]; break; }                          \
        if (x + g->w > maxx || x + g->w > c->w) break;                                                     \
        for (int j = 0; j < h; j++) {                                                                      \
            if (y + j < 0 || y + j >= c->h) continue;                                                      \
            for (int i = 0; i < g->w; i++)                                                                 \
                if (g->a[j * g->w + i] && x + i >= 0) gfx_blend(c->px + (size_t)(y + j) * c->w + x + i, col, g->a[j * g->w + i]); \
        }                                                                                                  \
        x += g->w;                                                                                         \
    }                                                                                                      \
    return x;                                                                                              \
}

/* SPDX-License-Identifier: GPL-3.0-or-later
 * FontControl at run time (docs/components.md §FontControl). Addresses are in FontControl.dll:
 * get font 0x100027b0 (vtable +0x24), select 0x10003a00 (+0x4c), draw character 0x10003af0
 * (+0x50), glyph rendering 0x10001c00, glyph blits 0x10008600 (modes 0x10008340, 0x10008280,
 * 0x10008440, 0x100081c0, 0x10008520). */
#include "engine/font.h"

#include "engine/comp.h"

#include <stdlib.h>
#include <string.h>

static int32_t r32(const uint8_t *p) { return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); }

/* The DIB indices GetDIBits gives the black background and the white text [0x100077e0 with the
 * default palette: black is entry 0]. Only "equal to the background" matters afterwards. */
enum { DIB_BLACK = 0, DIB_WHITE = 255 };

void fontctl_init(FontCtl *f, BdfFont *const fonts[BDF_FONT_SLOTS], Raster *raster)
{
    memset(f, 0, sizeof *f);
    f->raster = raster;
    f->surf[2] = FRAME_W;
    f->surf[3] = FRAME_H;
    for (int i = 0; i < BDF_FONT_SLOTS; i++) {
        const BdfFont *b = fonts ? fonts[i] : NULL;
        if (!b || !b->rec)
            continue;
        FontSlot *s = calloc(1, sizeof *s);
        if (!s)
            continue;
        const uint8_t *rec = b->rec;
        for (int g = 0; g < 256; g++) {
            s->glyph[g] = (uint8_t *)b->glyph[g]; /* read only; never freed */
            s->adv[g] = r32(rec + 0x400 + 4 * g);
            s->width[g] = r32(rec + 0x800 + 4 * g);
        }
        s->height = r32(rec + 0xc00);
        s->bg = r32(rec + 0xc04);
        s->blank = r32(rec + 0xc08);
        s->outline = r32(rec + 0xc0c);
        s->ocol = r32(rec + 0xc10);
        s->ink = r32(rec + 0xc14);
        s->owidth = r32(rec + 0xc18);
        s->spacing = r32(rec + 0xc1c);
        s->full = r32(rec + 0xc20);
        raster_font_from_logfont(&s->lf, rec + 0xc48);
        f->slot[i] = s;
    }
}

void fontctl_free(FontCtl *f)
{
    for (int i = 0; i < BDF_FONT_SLOTS; i++) {
        FontSlot *s = f->slot[i];
        if (!s)
            continue;
        for (int g = 0; g < 256; g++)
            if (s->owned[g])
                free(s->glyph[g]);
        free(s);
        f->slot[i] = NULL;
    }
}

FontSlot *fontctl_get(FontCtl *f, int slot)
{
    return slot >= 0 && slot < BDF_FONT_SLOTS ? f->slot[slot] : NULL;
}

/* Glyph rendering [0x10001c00]: the character drawn white on black at the outline offsets into
 * a cell (text extent + 2 * outline width), converted to 8 bits; the space's corner pixel is
 * the background index; ink pixels get the ink colour, an outline ring the outline colour.
 * Port: a glyph whose cell height differs from the slot's (another font than the author's) is
 * cut or padded to the slot height, which the original would overwrite, since stored glyphs
 * are read with the slot height. Returns 0 if no font can render it. */
static int render(FontCtl *f, FontSlot *s, uint32_t ch)
{
    if (s->blank == 1) { /* a blank glyph 4 pixels wide */
        uint8_t *g = malloc((size_t)(s->height > 0 ? s->height : 0) * 4 + 1);
        if (!g)
            return 0;
        memset(g, (uint8_t)s->bg, (size_t)(s->height > 0 ? s->height : 0) * 4);
        s->glyph[ch] = g;
        s->owned[ch] = 1;
        s->width[ch] = 4;
        s->adv[ch] = 4;
        return 1;
    }
    int32_t cx, cy;
    if (!f->raster || raster_extent(f->raster, &s->lf, (uint8_t)ch, &cx, &cy) != 0)
        return 0;
    int ow = s->outline ? s->owidth : 0;
    int w = cx + 2 * ow, h = cy + 2 * ow;
    if (w <= 0 || h <= 0)
        return 0;
    uint8_t *ring = calloc((size_t)w * (size_t)h, 1), *core = calloc((size_t)w * (size_t)h, 1);
    if (!ring || !core) {
        free(ring);
        free(core);
        return 0;
    }
    if (!s->outline) {
        raster_draw(f->raster, &s->lf, (uint8_t)ch, ring, w, h, 0, 0);
    } else if (!s->full) {
        raster_draw(f->raster, &s->lf, (uint8_t)ch, ring, w, h, 0, ow);
        raster_draw(f->raster, &s->lf, (uint8_t)ch, ring, w, h, ow, 0);
        raster_draw(f->raster, &s->lf, (uint8_t)ch, ring, w, h, ow, 2 * ow);
        raster_draw(f->raster, &s->lf, (uint8_t)ch, ring, w, h, 2 * ow, ow);
        if (ow > 1) {
            int hw = ow >> 1;
            raster_draw(f->raster, &s->lf, (uint8_t)ch, ring, w, h, hw, hw);
            raster_draw(f->raster, &s->lf, (uint8_t)ch, ring, w, h, hw + ow, hw);
            raster_draw(f->raster, &s->lf, (uint8_t)ch, ring, w, h, hw, 2 * ow - hw);
            raster_draw(f->raster, &s->lf, (uint8_t)ch, ring, w, h, 2 * ow - hw, 2 * ow - hw);
        }
    } else {
        for (int x = 0; x <= 2 * ow; x++)
            for (int y = 0; y <= 2 * ow; y++)
                raster_draw(f->raster, &s->lf, (uint8_t)ch, ring, w, h, x, y);
    }
    if (ch == 0x20)
        s->bg = ring[0] ? DIB_WHITE : DIB_BLACK;
    else if (!s->glyph[0x20])
        render(f, s, 0x20);
    int gh = ch == 0x20 || s->height <= 0 ? h : s->height;
    size_t stride = ((size_t)(w & 0xffff) + 3) & ~(size_t)3;
    uint8_t *g = malloc(stride * (size_t)gh + 1);
    if (!g) {
        free(ring);
        free(core);
        return 0;
    }
    memset(g, DIB_BLACK, stride * (size_t)gh);
    for (int y = 0; y < gh && y < h; y++)
        for (int x = 0; x < w; x++)
            g[(size_t)(gh - 1 - y) * stride + (size_t)x] = ring[(size_t)y * (size_t)w + (size_t)x] ? DIB_WHITE : DIB_BLACK;
    s->width[ch] = w;
    s->adv[ch] = s->outline ? w - 2 * ow : w;
    if (ch != 0x20) {
        uint8_t bg = (uint8_t)s->bg;
        if ((uint32_t)s->ink == bg)
            s->ink++;
        if (s->outline)
            raster_draw(f->raster, &s->lf, (uint8_t)ch, core, w, h, ow, ow);
        for (int y = 0; y < gh && y < h; y++)
            for (int x = 0; x < w; x++) {
                uint8_t *p = &g[(size_t)(gh - 1 - y) * stride + (size_t)x];
                if (!s->outline) {
                    if (*p != bg)
                        *p = (uint8_t)s->ink;
                } else if ((core[(size_t)y * (size_t)w + (size_t)x] ? DIB_WHITE : DIB_BLACK) == bg) {
                    if (*p != bg)
                        *p = (uint8_t)s->ocol;
                } else {
                    *p = (uint8_t)s->ink;
                }
            }
        if (s->height <= 0)
            s->height = h;
    }
    free(ring);
    free(core);
    s->glyph[ch] = g;
    s->owned[ch] = 1;
    return 1;
}

static int intersect(int32_t out[4], const int32_t a[4], const int32_t b[4])
{
    out[0] = a[0] > b[0] ? a[0] : b[0];
    out[1] = a[1] > b[1] ? a[1] : b[1];
    out[2] = a[2] < b[2] ? a[2] : b[2];
    out[3] = a[3] < b[3] ? a[3] : b[3];
    if (out[0] >= out[2] || out[1] >= out[3]) {
        memset(out, 0, 4 * sizeof out[0]);
        return 0;
    }
    return 1;
}

int fontctl_select(FontCtl *f, int slot, uint8_t *bits, int mode, uint8_t ca, uint8_t cb, const int32_t rect[4],
                   int32_t *h)
{
    *h = 0;
    FontSlot *s = fontctl_get(f, slot);
    if (!s) {
        f->bits = NULL;
        return 1;
    }
    f->bits = bits;
    f->mode = mode;
    f->ca = ca;
    f->cb = cb;
    f->cur = slot;
    memcpy(f->org, rect, sizeof f->org);
    *h = s->height;
    if (s->outline) { /* outline fonts keep their colours: mode 4 with the ink colour */
        f->mode = 4;
        f->ca = (uint8_t)s->ink;
    }
    intersect(f->clip, f->org, f->surf);
    return 0;
}

/* Glyph blit [0x10008600]: the clipped glyph rectangle into the frame, by mode. Mode 4 leaves
 * frame pixels already in the ink colour alone, except in the last (width & 3) pixels of each
 * row, which its loop copies unconditionally. */
static void blit(FontCtl *f, const int32_t r[4], const uint8_t *glyph, const int32_t in[4], uint8_t key)
{
    int32_t l[4];
    if (!intersect(l, in, f->surf))
        return;
    int w = l[2] - l[0], h = l[3] - l[1];
    int gw = (int)(((uint32_t)(uint16_t)r[2] - (uint32_t)r[0] + 3) & ~3u), gh = r[3] - r[1];
    for (int y = 0; y < h; y++) {
        int gy = l[1] - r[1] + y;
        const uint8_t *src = glyph + (size_t)(gh - 1 - gy) * (size_t)gw + (size_t)(l[0] - r[0]);
        uint8_t *dst = f->bits + (size_t)(l[1] + y) * FRAME_W + (size_t)l[0];
        int groups = w & ~3;
        for (int x = 0; x < w; x++) {
            uint8_t s = src[x];
            switch (f->mode) {
            case 0: dst[x] = s == key ? f->cb : f->ca; break;
            case 1: if (s != key) dst[x] = f->ca; break;
            case 2: if (s == key) dst[x] = f->cb; break;
            case 3: if (s != key) dst[x] = s; break;
            case 4:
                if (s != key && (x >= groups || dst[x] != f->ca))
                    dst[x] = s;
                break;
            default: break;
            }
        }
    }
}

int fontctl_char(FontCtl *f, uint32_t ch, int32_t x, int32_t y, int32_t *w)
{
    FontSlot *s = fontctl_get(f, f->cur);
    if (!s || ch > 0xff) {
        *w = 0;
        return 1;
    }
    if (!s->glyph[ch] && !render(f, s, ch)) {
        /* port: no font file for this LOGFONT; the stored width keeps the layout */
        *w = s->width[ch] + s->spacing;
        return 0;
    }
    *w = s->width[ch] + s->spacing;
    if (!f->bits)
        return 0;
    int32_t r[4] = {f->org[0] + x, f->org[1] + y, 0, 0}, in[4];
    r[2] = r[0] + s->width[ch];
    r[3] = r[1] + s->height;
    if (intersect(in, r, f->clip))
        blit(f, r, s->glyph[ch], in, (uint8_t)s->bg);
    return 0;
}

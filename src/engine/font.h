/* FontControl at run time (docs/components.md §FontControl): the fonts TextHolder and EditBox
 * own, drawn glyph by glyph into the 8-bit frame. Glyphs missing from the page data are
 * rendered on demand from the slot's LOGFONT (raster.h stands in for GDI).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef WSM_ENGINE_FONT_H
#define WSM_ENGINE_FONT_H

#include "engine/raster.h"
#include "formats/bdf.h"

#include <stdint.h>

/* One slot: the 0xc84-byte record unpacked [FontControl.dll record layout in bdf.h]. */
typedef struct {
    uint8_t *glyph[256]; /* 8-bit, bottom-up, rows of (width + 3) & ~3 bytes */
    uint8_t owned[256];  /* rendered here (freed with the slot) */
    int32_t adv[256];    /* +0x400 */
    int32_t width[256];  /* +0x800 */
    int32_t height;      /* +0xc00 */
    int32_t bg;          /* +0xc04: background (transparent) index */
    int32_t blank;       /* +0xc08 */
    int32_t outline;     /* +0xc0c */
    int32_t ocol, ink;   /* +0xc10, +0xc14 */
    int32_t owidth;      /* +0xc18 */
    int32_t spacing;     /* +0xc1c */
    int32_t full;        /* +0xc20: outline drawn at every offset */
    RasterFont lf;       /* +0xc48 LOGFONTA */
} FontSlot;

typedef struct {
    FontSlot *slot[BDF_FONT_SLOTS];
    Raster *raster;
    /* selection [0x10003a00]: +0xfc slot, +0x100 bits, +0x104 mode, +0x108/+0x10c colours,
     * +0x110 clip, +0x120 origin rectangle; +0xec surface */
    int cur;
    uint8_t *bits; /* top-down FRAME_W x FRAME_H frame, NULL = measure only */
    int mode;
    uint8_t ca, cb;
    int32_t clip[4], org[4], surf[4];
} FontCtl;

void fontctl_init(FontCtl *f, BdfFont *const fonts[BDF_FONT_SLOTS], Raster *raster);
void fontctl_free(FontCtl *f);
/* vtable +0x24: the slot or NULL. */
FontSlot *fontctl_get(FontCtl *f, int slot);
/* vtable +0x4c: selects a slot for drawing into `bits` (NULL: measure) with blit mode and two
 * colours, glyph positions relative to rect's top left and clipped to it. Height through *h.
 * Returns 1 if the slot does not exist (nothing will be drawn). */
int fontctl_select(FontCtl *f, int slot, uint8_t *bits, int mode, uint8_t ca, uint8_t cb, const int32_t rect[4],
                   int32_t *h);
/* vtable +0x50: draws character `ch` at (x, y) of the selection; width (cell + spacing)
 * through *w (0 if the glyph cannot be had). */
int fontctl_char(FontCtl *f, uint32_t ch, int32_t x, int32_t y, int32_t *w);

#endif

/* Stand-in for the GDI calls FontControl makes to render a glyph it does not have
 * [FontControl.dll 0x10001c00: CreateFontIndirectA, GetTextExtentPoint32A, DrawTextA into a
 * monochrome-looking DIB]. FreeType renders monochrome, hinted glyphs from the player's own
 * copies of the fonts the pages name (Arial, Arial Black, Arial Narrow, Times New Roman) or,
 * failing that, from metric-compatible free fonts (decision D6, PORTING_PLAN.md).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef WSM_ENGINE_RASTER_H
#define WSM_ENGINE_RASTER_H

#include <stddef.h>
#include <stdint.h>

/* LOGFONTA as stored in the font record (+0xc48, 60 bytes). */
typedef struct {
    int32_t height, width, escapement, orientation, weight;
    uint8_t italic, underline, strikeout, charset;
    uint8_t out_precision, clip_precision, quality, pitch_family;
    char face[33];
} RasterFont;

void raster_font_from_logfont(RasterFont *f, const uint8_t lf[60]);

typedef struct Raster Raster;

/* Font directories in search order (each ending without a separator); log may be NULL. */
Raster *raster_new(const char *const *dirs, int ndirs, void (*log)(void *ud, const char *msg), void *ud);
void raster_free(Raster *r);

/* GetTextExtentPoint32A of one CP1250/ANSI character. 0 on success, -1 if no font is available. */
int raster_extent(Raster *r, const RasterFont *f, uint8_t ch, int32_t *cx, int32_t *cy);
/* DrawTextA(DT_SINGLELINE) of one character into the rectangle (ox, oy)-(w, h): the text cell's
 * top left at (ox, oy), ink pixels of `mask` (w x h, rows top-down) set to 1, clipped to the
 * rectangle. 0 on success. */
int raster_draw(Raster *r, const RasterFont *f, uint8_t ch, uint8_t *mask, int w, int h, int ox, int oy);

/* The same, clipped to the mask only (ExtTextOutA with a clip rectangle: the cell origin may lie
 * outside the mask, ink left of or above it is kept). */
int raster_draw_free(Raster *r, const RasterFont *f, uint8_t ch, uint8_t *mask, int w, int h, int ox, int oy);

/* The font file chosen for a LOGFONT (for logs and tests); "" if none. */
const char *raster_file(Raster *r, const RasterFont *f);

#endif

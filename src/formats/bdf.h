/* YDP "Board data file" (DATA/<name>.BDF) reader. Spec: docs/formats/bdf.md.
 * Python reference: tools/bdf.py + tools/components.py (dumps must be byte-identical).
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * All pointers point into the caller's file buffer, which must outlive the BdfPage. */
#ifndef WSM_FORMATS_BDF_H
#define WSM_FORMATS_BDF_H

#include "util/bytes.h"
#include "util/dump.h"

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int32_t width, height; /* biHeight > 0: bottom-up */
    uint16_t bpp;
    uint32_t compression;
    const uint8_t *colours; /* RGBQUAD[] */
    uint32_t ncolours;
    const uint8_t *bits;
    uint32_t bits_len;
} BdfDib;

/* One BitmapHolder item (8-bit, rows padded to 4 bytes, uses the page palette). */
typedef struct {
    char name[13];
    int32_t left, top, width, height;
    const uint8_t *pixels;
} BdfBitmap;

typedef struct {
    char name[64];  /* script-visible name, e.g. "Bitmap_Holder" */
    char cls[32];   /* reader class, e.g. "BitmapHolder" */
} BdfComponent;

typedef struct {
    int32_t width, height;
    const uint8_t *palette; /* 256 x PALETTEENTRY (R, G, B, flags) or NULL */
    int has_dib;
    BdfDib dib;
    BdfComponent *components;
    size_t ncomponents;
    BdfBitmap *bitmaps;
    size_t nbitmaps;
    const uint8_t *script; /* CP1250 source text */
    uint32_t script_len;
} BdfPage;

/* Parses a whole page; every byte must be consumed. dump may be NULL.
 * Returns 0 on success, otherwise fills err. */
int bdf_parse(const uint8_t *data, size_t len, BdfPage *page, Dump *dump, char *err, size_t errlen);
void bdf_free(BdfPage *page);

/* Internal: component payload readers (src/formats/components.c). */
int bdf_read_component(Reader *r, const uint8_t clsid[16], BdfPage *page, Dump *d, const char **cls);

#endif

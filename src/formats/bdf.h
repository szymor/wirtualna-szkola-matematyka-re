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
    const uint8_t *header; /* 0x80 bytes (docs/components.md) */
    uint32_t comp;         /* component index in the list */
} BdfBitmap;

/* SpriteHolder image block (built from a .ydo animation) [code SpriteHolder 0x100024b0]. */
typedef struct {
    const uint8_t *block;
    uint32_t len;
    uint32_t nphases;
    char name[10];
} BdfSpriteImage;

/* One phase: `frames` frames side by side in an 8-bit strip, rows of ((strip_w + 3) & ~3) bytes. */
typedef struct {
    uint32_t frames, key, strip_w, frame_w, height, frame_time;
    const uint8_t *pixels;
} BdfSpritePhase;

/* SpriteHolder sprite record (0x8c bytes) [obs: PAGE3 sprites at these positions match the
 * original's screen]: +0x00 image index, +0x04 depth, +0x08 x, +0x0c y, +0x10 visible. */
typedef struct {
    uint32_t image; /* index into BdfPage.sprite_images */
    int32_t depth, x, y;
    uint32_t visible;
    const uint8_t *rec;
    uint32_t comp;       /* component index in the list */
    uint32_t first_image; /* index of this component's image 0 in BdfPage.sprite_images */
} BdfSprite;

/* TransparentVideoHolder item: embedded Board Video stream, 0x568-byte record, frame-0 bitmap. */
typedef struct {
    const uint8_t *stream;
    uint32_t stream_len;
    const uint8_t *rec;
    const uint8_t *bitmap;
    uint32_t comp, index; /* component index in the list, video index within it */
} BdfTVideo;

/* VideoHolder movie: 0x6c-byte record (+0x20 title) and the AVI file name [code 0x1000336e]. */
typedef struct {
    const uint8_t *rec;
    const uint8_t *file; /* not NUL-terminated */
    uint32_t file_len;
    uint32_t comp, index; /* component index in the list, movie index within it */
} BdfMovie;

/* A sound of AudioHolder (RIFF WAVE stream) or Sound (raw samples + WAVEFORMATEX). */
typedef struct {
    const uint8_t *rec;     /* AudioHolder 0x5c bytes / Sound 0x6c bytes */
    const uint8_t *data;    /* sample data */
    uint32_t data_len;
    const uint8_t *format;  /* WAVEFORMATEX (format tag, channels, rate, ..., bits, [extra]) */
    uint32_t format_len;
    uint32_t comp;
} BdfSound;

/* HotSpotHolder item: 0x64-byte record (docs/components.md) and its string. */
typedef struct {
    const uint8_t *rec;
    const uint8_t *str;
    uint32_t str_len;
    uint32_t comp;    /* component index in the list */
    uint32_t collide; /* component flag (stored after the items): drawn and hit by sprites */
} BdfHotspot;

typedef struct {
    const uint8_t *name; /* event name (not NUL-terminated) */
    uint32_t name_len;
    uint32_t e0; /* handler offset in the script, as stored by the editor's precompiler */
    const uint8_t *arg_types; /* VARTYPE codes, NUL-terminated */
    uint32_t nargs;
} BdfEvent;

typedef struct {
    const uint8_t *name; /* method name (not NUL-terminated) */
    uint32_t name_len;
    const uint8_t *arg_types; /* VARTYPE codes, NUL-terminated */
    uint32_t nargs;
} BdfMethod;

typedef struct {
    char name[64];  /* script-visible name, e.g. "Bitmap_Holder" */
    char cls[32];   /* reader class, e.g. "BitmapHolder" */
    BdfEvent *events;
    uint32_t nevents;
    BdfMethod *methods;
    uint32_t nmethods;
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
    BdfSpriteImage *sprite_images;
    size_t nsprite_images;
    BdfTVideo *tvideos;
    size_t ntvideos;
    BdfMovie *movies;
    size_t nmovies;
    BdfHotspot *hotspots;
    size_t nhotspots;
    BdfSound *sounds;
    size_t nsounds;
    BdfSprite *sprites;
    size_t nsprites;
    const uint8_t *script; /* CP1250 source text */
    uint32_t script_len;
} BdfPage;

/* Parses a whole page; every byte must be consumed. dump may be NULL.
 * Returns 0 on success, otherwise fills err. */
int bdf_parse(const uint8_t *data, size_t len, BdfPage *page, Dump *dump, char *err, size_t errlen);
void bdf_free(BdfPage *page);

/* Phase i of a sprite image (offsets validated by the reader). Returns 0 on success. */
int bdf_sprite_phase(const BdfSpriteImage *img, uint32_t i, BdfSpritePhase *out);

/* Component list as stored in pages (doc+0xa4) and groups (doc+0xa8) [code 0x4257b0]. */
void bdf_read_components(Reader *r, BdfPage *page, Dump *d);

/* Internal: component payload readers (src/formats/components.c). */
int bdf_read_component(Reader *r, const uint8_t clsid[16], BdfPage *page, Dump *d, const char **cls);

#endif

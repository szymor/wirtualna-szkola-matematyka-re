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

/* One FontControl font slot [code FontControl 0x100029d1]: the 0xc84-byte record (+0x000 glyph
 * pointers, +0x400 advance, +0x800 cell width, +0xc00 cell height, +0xc04 background index,
 * +0xc08 blank flag, +0xc0c outline, +0xc10 outline colour, +0xc14 ink colour, +0xc18 outline
 * width, +0xc1c extra spacing, +0xc20 full outline, +0xc28 glyphs follow, +0xc48 LOGFONTA) and the
 * stored glyphs (8-bit, bottom-up, rows of (width + 3) & ~3 bytes; NULL = rendered on demand). */
typedef struct {
    const uint8_t *rec;
    const uint8_t *glyph[256];
} BdfFont;

#define BDF_FONT_SLOTS 50

/* EditBox data [code EditBox 0x1000415a]: caret colour, stored boxes (0x288-byte records with
 * two strings), the on-screen keyboard block (+0x158, 0x74 bytes), its string and key table
 * (12-byte entries), the default style block (+0x114, 0x34 bytes), two words, and the fonts. */
typedef struct {
    const uint8_t *rec;
    const uint8_t *s230, *s238;
    uint32_t s230_len, s238_len;
} BdfEditBoxRec;

typedef struct {
    uint32_t comp;
    uint8_t caret_colour; /* +0x3c */
    BdfEditBoxRec *boxes;
    uint32_t nboxes;
    const uint8_t *kbd;   /* +0x158 */
    const uint8_t *kbd_str;
    uint32_t kbd_str_len;
    const uint8_t *keys;  /* +0x168 table, kbd+0x14 entries */
    uint32_t nkeys;
    const uint8_t *style; /* +0x114 */
    uint32_t u148, u14c;
    BdfFont *fonts[BDF_FONT_SLOTS]; /* NULL = empty slot */
} BdfEdit;

/* MultiBmp picture [code MultiBmp 0x100031fe]: 8-bit, bottom-up rows of
 * ((u16 right - left) + 3) & ~3 bytes, and its 0xc0-byte record (docs/components.md). */
typedef struct {
    const uint8_t *rec;
    const uint8_t *pixels;
    uint32_t pixels_len;
    uint32_t comp;
} BdfMultiBmp;

/* RegionHolder region [code RegionHolder 0x10002993]: 0x74-byte record and its polygon
 * (k pairs of i32 x, y). */
typedef struct {
    const uint8_t *rec;
    const uint8_t *points;
    uint32_t npoints;
    uint32_t comp;
} BdfRegion;

/* Panorama [code Panorama 0x10003a22]: 0x224-byte record, its 8-bit image (rec+4 x rec+8 bytes,
 * bottom-up rows of rec+4 bytes), sprites (0x78-byte record + a strip of sub+0x24 x sub+0x2c
 * bytes) and spots (0x34 bytes each). */
typedef struct {
    const uint8_t *rec;
    const uint8_t *strip;
} BdfPanoSprite;
typedef struct {
    const uint8_t *rec;
    const uint8_t *image;
    BdfPanoSprite *sprites;
    uint32_t nsprites;
    const uint8_t *spots;
    uint32_t nspots;
    uint32_t comp;
} BdfPanorama;

/* SynchroText item [code SynchroText 0x100066ad]: 0x298-byte record, text (CP1250), and the
 * sound part when rec+0x244 is set: samples (inline when rec+0x240 = 0), the 0x74-byte `sub`,
 * WAVEFORMATEX, marker tables (sub+0x14 entries: sample positions, byte positions). */
typedef struct {
    const uint8_t *rec;
    const uint8_t *text;
    uint32_t text_len;
    const uint8_t *samples, *sub, *format, *table10, *table34;
    uint32_t samples_len, format_len, nmarks;
    uint32_t comp;
} BdfSynchro;

/* VirtualRealityHolder world [code VirtualRealityHolder 0x1000fe20]: the world stream (parsed when
 * the world is opened, docs/components.md §VirtualRealityHolder), the 0x50-byte record (stale
 * file offsets) and the name. */
typedef struct {
    const uint8_t *stream;
    uint32_t stream_len;
    uint32_t comp;
} BdfWorld;

/* TextHolder item [code TextHolder 0x10007180]: 0xc4-byte record and its text (CP1250). */
typedef struct {
    const uint8_t *rec;
    const uint8_t *text;
    uint32_t text_len;
} BdfTextItem;

/* TextHolder data [code TextHolder 0x100075a0]: items and fonts. */
typedef struct {
    uint32_t comp;
    BdfTextItem *items;
    uint32_t nitems;
    BdfFont *fonts[BDF_FONT_SLOTS];
} BdfText;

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
    BdfEdit *edits;
    size_t nedits;
    BdfText *texts;
    size_t ntexts;
    BdfMultiBmp *multis;
    size_t nmultis;
    BdfRegion *regions;
    size_t nregions;
    BdfPanorama *panoramas;
    size_t npanoramas;
    BdfSynchro *synchros;
    size_t nsynchros;
    BdfWorld *worlds;
    size_t nworlds;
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

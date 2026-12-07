/* SPDX-License-Identifier: GPL-3.0-or-later
 * GDI glyph stand-in for FontControl (raster.h). With FreeType (WSM_HAVE_FREETYPE): font files
 * are looked up by the LOGFONT's face name in the given directories, the player's own Windows
 * fonts first and metric-compatible free fonts after them; glyphs are hinted and monochrome
 * like Windows 95 GDI text (TrueType interpreter v35, device advances from hdmx, ascent and
 * descent from VDMX when the font has one, as Wine does). Bold that the file does not have is
 * simulated by drawing the glyph twice, one pixel apart; the text extent grows by 2 pixels (the
 * widths of all simulated-bold Arial Black glyphs the pages store, sizes 24-48). */
#include "engine/raster.h"

#include "util/cp1250.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void raster_font_from_logfont(RasterFont *f, const uint8_t lf[60])
{
    memset(f, 0, sizeof *f);
    int32_t v[5];
    for (int i = 0; i < 5; i++)
        v[i] = (int32_t)((uint32_t)lf[4 * i] | (uint32_t)lf[4 * i + 1] << 8 | (uint32_t)lf[4 * i + 2] << 16 |
                         (uint32_t)lf[4 * i + 3] << 24);
    f->height = v[0];
    f->width = v[1];
    f->escapement = v[2];
    f->orientation = v[3];
    f->weight = v[4];
    f->italic = lf[20];
    f->underline = lf[21];
    f->strikeout = lf[22];
    f->charset = lf[23];
    f->out_precision = lf[24];
    f->clip_precision = lf[25];
    f->quality = lf[26];
    f->pitch_family = lf[27];
    memcpy(f->face, lf + 28, 32);
    f->face[32] = 0;
}

/* Face name -> file names: the Windows files (with the spellings the core-fonts packages use),
 * then the free fallback. Index: 0 regular, 1 bold, 2 italic, 3 bold italic. */
typedef struct {
    const char *face;
    const char *win[4][3];
    const char *free[4];
} FaceMap;

static const FaceMap faces[] = {
    {"times new roman",
     {{"times.ttf", "Times_New_Roman.ttf", "Times New Roman.ttf"},
      {"timesbd.ttf", "Times_New_Roman_Bold.ttf", "Times New Roman Bold.ttf"},
      {"timesi.ttf", "Times_New_Roman_Italic.ttf", "Times New Roman Italic.ttf"},
      {"timesbi.ttf", "Times_New_Roman_Bold_Italic.ttf", "Times New Roman Bold Italic.ttf"}},
     {"LiberationSerif-Regular.ttf", "LiberationSerif-Bold.ttf", "LiberationSerif-Italic.ttf",
      "LiberationSerif-BoldItalic.ttf"}},
    {"arial",
     {{"arial.ttf", "Arial.ttf", NULL},
      {"arialbd.ttf", "Arial_Bold.ttf", "Arial Bold.ttf"},
      {"ariali.ttf", "Arial_Italic.ttf", "Arial Italic.ttf"},
      {"arialbi.ttf", "Arial_Bold_Italic.ttf", "Arial Bold Italic.ttf"}},
     {"LiberationSans-Regular.ttf", "LiberationSans-Bold.ttf", "LiberationSans-Italic.ttf",
      "LiberationSans-BoldItalic.ttf"}},
    {"arial narrow",
     {{"arialn.ttf", "Arial_Narrow.ttf", "Arial Narrow.ttf"},
      {"arialnb.ttf", "Arial_Narrow_Bold.ttf", "Arial Narrow Bold.ttf"},
      {"arialni.ttf", "Arial_Narrow_Italic.ttf", "Arial Narrow Italic.ttf"},
      {"arialnbi.ttf", "Arial_Narrow_Bold_Italic.ttf", "Arial Narrow Bold Italic.ttf"}},
     {"LiberationSansNarrow-Regular.ttf", "LiberationSansNarrow-Bold.ttf", "LiberationSansNarrow-Italic.ttf",
      "LiberationSansNarrow-BoldItalic.ttf"}},
    {"arial black",
     {{"ariblk.ttf", "Arial_Black.ttf", "Arial Black.ttf"}, {NULL, NULL, NULL}, {NULL, NULL, NULL}, {NULL, NULL, NULL}},
     /* no metric-compatible free face exists; the heaviest Liberation Sans stands in */
     {"LiberationSans-Bold.ttf", NULL, "LiberationSans-BoldItalic.ttf", NULL}},
};

static int nocase_eq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return 0;
    return *a == *b;
}

#ifdef WSM_HAVE_FREETYPE

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_DRIVER_H
#include FT_MODULE_H
#include FT_TRUETYPE_TABLES_H
#include FT_TRUETYPE_TAGS_H

#ifndef _WIN32
#include <dirent.h>
#endif

#define MAX_DIRS 12
#define MAX_FACES 24

typedef struct {
    char path[600];
    FT_Face face;
    int bold_file; /* the file is a bold face */
} Face;

/* Resolved LOGFONTs (face name, weight, italic) -> face index and bold simulation. */
typedef struct {
    char name[33];
    int bold, italic;
    int face; /* -1 = none */
    int fake_bold;
} Pick;

struct Raster {
    char dirs[MAX_DIRS][512];
    int ndirs;
    void (*log)(void *, const char *);
    void *ud;
    FT_Library lib;
    Face faces[MAX_FACES];
    int nfaces;
    Pick picks[32];
    int npicks;
};

static void rlog(Raster *r, const char *fmt, const char *a, const char *b)
{
    if (!r->log)
        return;
    char buf[800];
    snprintf(buf, sizeof buf, fmt, a, b);
    r->log(r->ud, buf);
}

Raster *raster_new(const char *const *dirs, int ndirs, void (*log)(void *, const char *), void *ud)
{
    Raster *r = calloc(1, sizeof *r);
    if (!r)
        return NULL;
    r->log = log;
    r->ud = ud;
    for (int i = 0; i < ndirs && r->ndirs < MAX_DIRS; i++)
        if (dirs[i] && dirs[i][0])
            snprintf(r->dirs[r->ndirs++], sizeof r->dirs[0], "%s", dirs[i]);
    if (FT_Init_FreeType(&r->lib)) {
        free(r);
        return NULL;
    }
    FT_UInt v35 = TT_INTERPRETER_VERSION_35;
    FT_Property_Set(r->lib, "truetype", "interpreter-version", &v35);
    return r;
}

void raster_free(Raster *r)
{
    if (!r)
        return;
    for (int i = 0; i < r->nfaces; i++)
        FT_Done_Face(r->faces[i].face);
    FT_Done_FreeType(r->lib);
    free(r);
}

/* The file's name in dir as it is spelt there (font packages use Arial.TTF, ARIAL.TTF, arial.ttf);
 * Windows file names are case-insensitive anyway. */
static int find_file(const char *dir, const char *file, char *path, size_t n)
{
#ifdef _WIN32
    snprintf(path, n, "%s/%s", dir, file);
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return 0;
    fclose(fp);
    return 1;
#else
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    struct dirent *de;
    int found = 0;
    while (!found && (de = readdir(d)) != NULL)
        if (nocase_eq(de->d_name, file)) {
            snprintf(path, n, "%s/%s", dir, de->d_name);
            found = 1;
        }
    closedir(d);
    return found;
#endif
}

static int open_face(Raster *r, const char *file)
{
    for (int d = 0; d < r->ndirs; d++) {
        char path[600];
        if (!find_file(r->dirs[d], file, path, sizeof path))
            continue;
        for (int i = 0; i < r->nfaces; i++)
            if (strcmp(r->faces[i].path, path) == 0)
                return i;
        if (r->nfaces >= MAX_FACES)
            return -1;
        FT_Face face;
        if (FT_New_Face(r->lib, path, 0, &face))
            continue;
        Face *f = &r->faces[r->nfaces];
        snprintf(f->path, sizeof f->path, "%s", path);
        f->face = face;
        TT_OS2 *os2 = FT_Get_Sfnt_Table(face, FT_SFNT_OS2);
        f->bold_file = (face->style_flags & FT_STYLE_FLAG_BOLD) || (os2 && os2->usWeightClass >= 600);
        return r->nfaces++;
    }
    return -1;
}

static int open_any(Raster *r, const char *file) { return file ? open_face(r, file) : -1; }

static Pick *pick(Raster *r, const RasterFont *f)
{
    int bold = f->weight > 550, italic = f->italic != 0;
    for (int i = 0; i < r->npicks; i++)
        if (r->picks[i].bold == bold && r->picks[i].italic == italic && nocase_eq(r->picks[i].name, f->face))
            return &r->picks[i];
    if (r->npicks >= (int)(sizeof r->picks / sizeof r->picks[0]))
        return NULL;
    Pick *p = &r->picks[r->npicks++];
    snprintf(p->name, sizeof p->name, "%s", f->face);
    p->bold = bold;
    p->italic = italic;
    p->face = -1;
    const FaceMap *m = NULL;
    for (size_t i = 0; i < sizeof faces / sizeof faces[0]; i++)
        if (nocase_eq(faces[i].face, f->face))
            m = &faces[i];
    if (!m) {
        rlog(r, "font: no mapping for \"%s\"%s", f->face, "");
        return p;
    }
    /* the exact style first, then the regular face (bold simulated), Windows before free */
    int want = (bold ? 1 : 0) + (italic ? 2 : 0);
    int order[2] = {want, italic ? 2 : 0};
    for (int pass = 0; pass < 2 && p->face < 0; pass++) {
        int st = order[pass];
        for (int k = 0; k < 3 && p->face < 0; k++)
            p->face = open_any(r, m->win[st][k]);
        if (p->face < 0)
            p->face = open_any(r, m->free[st]);
    }
    if (p->face < 0 && italic) { /* no italic file: the upright face */
        int st = bold ? 1 : 0;
        for (int k = 0; k < 3 && p->face < 0; k++)
            p->face = open_any(r, m->win[st][k]);
        if (p->face < 0)
            p->face = open_any(r, m->free[st]);
        if (p->face < 0)
            p->face = open_any(r, m->free[0]);
    }
    if (p->face < 0) {
        rlog(r, "font: no file for \"%s\"%s", f->face, "");
        return p;
    }
    p->fake_bold = bold && !r->faces[p->face].bold_file;
    rlog(r, "font: \"%s\" -> %s", f->face, r->faces[p->face].path);
    return p;
}

const char *raster_file(Raster *r, const RasterFont *f)
{
    Pick *p = r ? pick(r, f) : NULL;
    return p && p->face >= 0 ? r->faces[p->face].path : "";
}

static uint32_t rd16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }

/* VDMX [the table GDI uses for TrueType ascent and descent]: the 1:1 (or catch-all) ratio's
 * group, entry for this pixel height. Returns 1 if found. */
static int vdmx(FT_Face face, int ppem, int *asc, int *desc)
{
    FT_ULong len = 0;
    if (FT_Load_Sfnt_Table(face, TTAG_VDMX, 0, NULL, &len) || len < 6)
        return 0;
    uint8_t *t = malloc(len);
    if (!t || FT_Load_Sfnt_Table(face, TTAG_VDMX, 0, t, &len)) {
        free(t);
        return 0;
    }
    int found = 0;
    uint32_t nratios = rd16(t + 4);
    for (uint32_t i = 0; i < nratios && !found; i++) {
        size_t ro = 6 + 4 * (size_t)i, oo = 6 + 4 * (size_t)nratios + 2 * (size_t)i;
        if (oo + 2 > len)
            break;
        uint8_t xr = t[ro + 1], y0 = t[ro + 2], y1 = t[ro + 3];
        if (!(xr == 0 || (xr <= y1 && xr >= y0)))
            continue;
        size_t go = rd16(t + oo);
        if (go + 4 > len)
            break;
        uint32_t recs = rd16(t + go);
        for (uint32_t k = 0; k < recs; k++) {
            size_t e = go + 4 + 6 * (size_t)k;
            if (e + 6 > len)
                break;
            if ((int)rd16(t + e) == ppem) {
                *asc = (int16_t)rd16(t + e + 2);
                *desc = -(int16_t)rd16(t + e + 4);
                found = 1;
                break;
            }
        }
        break; /* the first matching ratio decides */
    }
    free(t);
    return found;
}

/* Sets the face size for the LOGFONT; ascent and descent in pixels. */
static int set_size(FT_Face face, const RasterFont *f, int *asc, int *desc)
{
    TT_OS2 *os2 = FT_Get_Sfnt_Table(face, FT_SFNT_OS2);
    int wa = os2 ? os2->usWinAscent : face->ascender, wd = os2 ? os2->usWinDescent : -face->descender;
    int ppem;
    if (f->height < 0)
        ppem = -f->height;
    else if (f->height > 0 && wa + wd > 0)
        ppem = (int)(((int64_t)f->height * face->units_per_EM + (wa + wd) / 2) / (wa + wd));
    else
        ppem = 12;
    if (ppem <= 0)
        ppem = 1;
    if (FT_Set_Pixel_Sizes(face, 0, (FT_UInt)ppem))
        return -1;
    if (!vdmx(face, ppem, asc, desc)) {
        FT_Fixed ys = face->size->metrics.y_scale;
        *asc = (int)((FT_MulFix(wa, ys) + 32) >> 6);
        *desc = (int)((FT_MulFix(wd, ys) + 32) >> 6);
    }
    return 0;
}

static FT_ULong code_of(const RasterFont *f, uint8_t ch)
{
    if (f->charset == 2) /* SYMBOL_CHARSET */
        return 0xf000u + ch;
    return f->charset == 0 ? cp1252_to_ucs(ch) : cp1250_to_ucs(ch);
}

static FT_GlyphSlot load(Raster *r, const RasterFont *f, uint8_t ch, Pick **pp, int *asc, int *desc)
{
    Pick *p = pick(r, f);
    if (!p || p->face < 0)
        return NULL;
    FT_Face face = r->faces[p->face].face;
    if (set_size(face, f, asc, desc))
        return NULL;
    FT_UInt gi = FT_Get_Char_Index(face, code_of(f, ch));
    if (FT_Load_Glyph(face, gi, FT_LOAD_DEFAULT | FT_LOAD_TARGET_MONO))
        return NULL;
    *pp = p;
    return face->glyph;
}

int raster_extent(Raster *r, const RasterFont *f, uint8_t ch, int32_t *cx, int32_t *cy)
{
    if (!r)
        return -1;
    Pick *p;
    int asc, desc;
    FT_GlyphSlot g = load(r, f, ch, &p, &asc, &desc);
    if (!g)
        return -1;
    *cx = (int32_t)((g->advance.x + 32) >> 6) + (p->fake_bold ? 2 : 0);
    *cy = asc + desc;
    return 0;
}

static int draw_clipped(Raster *r, const RasterFont *f, uint8_t ch, uint8_t *mask, int w, int h, int ox, int oy,
                        int cx0, int cy0)
{
    if (!r)
        return -1;
    Pick *p;
    int asc, desc;
    FT_GlyphSlot g = load(r, f, ch, &p, &asc, &desc);
    if (!g || FT_Render_Glyph(g, FT_RENDER_MODE_MONO))
        return -1;
    const FT_Bitmap *b = &g->bitmap;
    int x0 = ox + g->bitmap_left, y0 = oy + asc - g->bitmap_top;
    for (int pass = 0; pass <= (p->fake_bold ? 1 : 0); pass++)
        for (unsigned y = 0; y < b->rows; y++) {
            int ty = y0 + (int)y;
            if (ty < cy0 || ty < 0 || ty >= h)
                continue;
            const uint8_t *row = b->buffer + (ptrdiff_t)y * b->pitch;
            for (unsigned x = 0; x < b->width; x++) {
                int tx = x0 + (int)x + pass;
                if (tx < cx0 || tx < 0 || tx >= w)
                    continue;
                if (b->pixel_mode == FT_PIXEL_MODE_MONO ? (row[x >> 3] >> (7 - (x & 7))) & 1 : row[x] >= 128)
                    mask[(size_t)ty * (size_t)w + (size_t)tx] = 1;
            }
        }
    return 0;
}

int raster_draw(Raster *r, const RasterFont *f, uint8_t ch, uint8_t *mask, int w, int h, int ox, int oy)
{
    return draw_clipped(r, f, ch, mask, w, h, ox, oy, ox, oy);
}

int raster_draw_free(Raster *r, const RasterFont *f, uint8_t ch, uint8_t *mask, int w, int h, int ox, int oy)
{
    return draw_clipped(r, f, ch, mask, w, h, ox, oy, 0, 0);
}

#else /* no FreeType: glyphs the pages lack are not drawn */

struct Raster {
    int unused;
};

Raster *raster_new(const char *const *dirs, int ndirs, void (*log)(void *, const char *), void *ud)
{
    (void)dirs, (void)ndirs;
    if (log)
        log(ud, "font: built without FreeType; glyphs missing from the pages are not drawn");
    return NULL;
}

void raster_free(Raster *r) { (void)r; }

int raster_extent(Raster *r, const RasterFont *f, uint8_t ch, int32_t *cx, int32_t *cy)
{
    (void)r, (void)f, (void)ch, (void)cx, (void)cy;
    return -1;
}

int raster_draw(Raster *r, const RasterFont *f, uint8_t ch, uint8_t *mask, int w, int h, int ox, int oy)
{
    (void)r, (void)f, (void)ch, (void)mask, (void)w, (void)h, (void)ox, (void)oy;
    return -1;
}

int raster_draw_free(Raster *r, const RasterFont *f, uint8_t ch, uint8_t *mask, int w, int h, int ox, int oy)
{
    (void)r, (void)f, (void)ch, (void)mask, (void)w, (void)h, (void)ox, (void)oy;
    return -1;
}

const char *raster_file(Raster *r, const RasterFont *f)
{
    (void)r, (void)f, (void)faces, (void)nocase_eq;
    return "";
}

#endif

/* Component group files (DATA/<name>.GRP) and the project file (DATA/START.PRJ).
 * Specs: docs/formats/grp.md, docs/formats/prj.md. Python references: tools/grp.py, tools/prj.py.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef WSM_FORMATS_GRP_H
#define WSM_FORMATS_GRP_H

#include "formats/bdf.h"

/* Animated cursor [code 0x406580]: `frames` frames side by side in an 8-bit strip. */
typedef struct {
    char name[13];
    uint32_t frames, key, frame_w, height, hot_x, hot_y, strip_w;
    const uint8_t *pixels; /* height rows of ((strip_w + 3) & ~3) bytes */
} GrpCursor;

typedef struct {
    GrpCursor *cursors;
    size_t ncursors;
    BdfPage comps; /* components, bitmaps, sprites, videos (header fields unused) */
} GrpFile;

int grp_parse(const uint8_t *data, size_t len, GrpFile *g, Dump *d, char *err, size_t errlen);
void grp_free(GrpFile *g);

typedef struct {
    char first_page[64];
    char close_page[64]; /* doc+0x1f4: loaded when the program closes [code 0x4091e0] */
    const uint8_t **pages, **groups; /* CStrings: pointer to length-prefixed data */
    uint32_t *page_len, *group_len;
    uint32_t npages, ngroups;
    const uint8_t *script;
    uint32_t script_len;
} PrjFile;

int prj_parse(const uint8_t *data, size_t len, PrjFile *p, Dump *d, char *err, size_t errlen);
void prj_free(PrjFile *p);

#endif

/* SPDX-License-Identifier: GPL-3.0-or-later
 * BitmapHolder (docs/components.md §BitmapHolder). Addresses are in BitmapHolder.dll.
 * Item header (0x80 bytes): +0x00 transparent flag, +0x04 transparent colour, +0x08 rectangle
 * (l, t, r, b), +0x18 depth, +0x1c initially visible, +0x20 visible, +0x34 name, +0x40/+0x44
 * initial position; the 8-bit rows follow, bottom-up. */
#include "engine/comp.h"

#include <stdlib.h>
#include <string.h>

static int32_t ri32(const uint8_t *p) { return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); }

typedef struct {
    const BdfBitmap *b;
    int32_t r[4]; /* +0x08 */
    int32_t depth;
    int visible;
} Item;

typedef struct {
    Item *it;
    int n;
} BitmapState;

/* Activate [code 0x10002230]: visible = initial, rectangle moved to the initial position. */
static void bm_activate(Engine *e, Comp *c)
{
    (void)e;
    BitmapState *st = c->st;
    for (int i = 0; i < st->n; i++) {
        Item *t = &st->it[i];
        const uint8_t *h = t->b->header;
        int32_t w = ri32(h + 0x10) - ri32(h + 0x08), hh = ri32(h + 0x14) - ri32(h + 0x0c);
        t->visible = ri32(h + 0x1c);
        t->r[0] = ri32(h + 0x40);
        t->r[1] = ri32(h + 0x44);
        t->r[2] = t->r[0] + w;
        t->r[3] = t->r[1] + hh;
        t->depth = ri32(h + 0x18);
    }
}

static void bm_depth_range(const Comp *c, int *lo, int *hi)
{
    const BitmapState *st = c->st;
    *lo = 100000;
    *hi = 0;
    for (int i = 0; i < st->n; i++) {
        if (st->it[i].depth < *lo)
            *lo = st->it[i].depth;
        if (st->it[i].depth > *hi)
            *hi = st->it[i].depth;
    }
    if (*lo == 100000 && *hi == 0)
        *lo = *hi = -1;
}

/* Draw [code 0x10002010] */
static void bm_draw(Engine *e, Comp *c, uint8_t *frame, int level)
{
    (void)e;
    BitmapState *st = c->st;
    for (int i = 0; i < st->n; i++) {
        const Item *t = &st->it[i];
        if (t->depth != level || !t->visible)
            continue;
        const uint8_t *h = t->b->header;
        int key = ri32(h + 0x00) ? ri32(h + 0x04) : 1000;
        int stride = ((t->b->width & 0xffff) + 3) & ~3;
        blit8(frame, t->r[0], t->r[1], t->b->pixels, 0, t->b->width, t->b->height, stride, key);
    }
}

static int bm_call(Engine *e, Comp *c, const char *m, Value *args, int nargs)
{
    (void)e;
    BitmapState *st = c->st;
    int32_t i = nargs > 0 ? value_int(&args[0]) : -1;
    Item *t = i >= 0 && i < st->n ? &st->it[i] : NULL;
    if (strcmp(m, "ShowBitmap") == 0) { /* [code 0x10002bb0] */
        if (t)
            t->visible = 1;
    } else if (strcmp(m, "HideBitmap") == 0) { /* [code 0x10002c20] */
        if (t)
            t->visible = 0;
    } else if (strcmp(m, "MoveTo") == 0) { /* [code 0x100026c0]: keeps the size */
        if (t && nargs >= 3) {
            int32_t w = t->r[2] - t->r[0], h = t->r[3] - t->r[1];
            t->r[0] = value_int(&args[1]);
            t->r[1] = value_int(&args[2]);
            t->r[2] = t->r[0] + w;
            t->r[3] = t->r[1] + h;
        }
    } else {
        return 0; /* GetPixel, EnableDrag, DisableDrag: M5 */
    }
    return 1;
}

static void bm_free(Comp *c)
{
    BitmapState *st = c->st;
    if (st)
        free(st->it);
    free(st);
    c->st = NULL;
}

const CompOps bitmap_ops = {bm_activate, bm_depth_range, bm_draw, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                            bm_call, bm_free, NULL, NULL};

int bitmap_create(Comp *c)
{
    const BdfPage *pg = c->src;
    BitmapState *st = calloc(1, sizeof *st);
    if (!st)
        return -1;
    st->it = calloc(pg->nbitmaps + 1, sizeof *st->it);
    if (!st->it) {
        free(st);
        return -1;
    }
    for (size_t i = 0; i < pg->nbitmaps; i++)
        if (pg->bitmaps[i].comp == c->index && pg->bitmaps[i].header) {
            st->it[st->n].b = &pg->bitmaps[i];
            st->n++;
        }
    c->st = st;
    c->ops = &bitmap_ops;
    bm_activate(NULL, c);
    return 0;
}

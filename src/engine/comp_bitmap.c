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
    int visible;  /* +0x20 */
    int mouse;    /* +0x28 takes clicks */
    int hover;    /* +0x2c hover events */
    int ptest;    /* +0x30 the transparent colour is not hit */
} Item;

typedef struct {
    Item *it;
    int n;
    int hovered; /* +0x1ec */
    int pressed; /* +0x1f0 */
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
        t->mouse = ri32(h + 0x28);
        t->hover = ri32(h + 0x2c);
        t->ptest = ri32(h + 0x30);
    }
    st->hovered = st->pressed = -1;
}

/* Hit test of the hover and the button down: the rectangle (PtInRect: right and bottom
 * excluded), then, with +0x30 and a transparent colour, the pixel under the point (rows
 * bottom-up, the row length from the rectangle) must not be that colour. */
static int hit(const Item *t, int x, int y)
{
    if (x < t->r[0] || x >= t->r[2] || y < t->r[1] || y >= t->r[3])
        return 0;
    const uint8_t *h = t->b->header;
    if (t->ptest && ri32(h + 0x00)) {
        int32_t stride = (((t->r[2] & 0xffff) - t->r[0]) + 3) & ~3;
        int32_t row = (t->r[3] - t->r[1]) - (y - t->r[1]) - 1;
        if (t->b->pixels[(size_t)row * (size_t)stride + (size_t)(x - t->r[0])] == (uint8_t)ri32(h + 0x04))
            return 0;
    }
    return 1;
}

/* Button down [code 0x100024e0]: the last item of the level that is visible, takes clicks and is
 * hit gets MouseClickOnDown(index). In player mode the DLL writes its "handled" 1 into the point's
 * x instead of the flag, so the host goes on routing the click, at x = 1, to the components after
 * it, and no button up ever comes back (MouseClickOnUp is never fired). */
static int bm_button_down(Engine *e, Comp *c, int x, int y, int level)
{
    BitmapState *st = c->st;
    for (int i = st->n - 1; i >= 0; i--) {
        const Item *t = &st->it[i];
        if (t->depth != level || !t->visible || !t->mouse || !hit(t, x, y))
            continue;
        int32_t a = i;
        engine_fire(e, c, "MouseClickOnDown", &a, 1);
        st->pressed = i;
        engine_set_click_x(e, 1);
        return 0;
    }
    return 0;
}

/* Button up [code 0x10002650]: MouseClickOnUp(pressed) (only if the host calls it: see above). */
static void bm_button_up(Engine *e, Comp *c, int x, int y)
{
    (void)x, (void)y;
    BitmapState *st = c->st;
    if (st->pressed >= 0) {
        int32_t a = st->pressed;
        st->pressed = -1;
        engine_fire(e, c, "MouseClickOnUp", &a, 1);
    }
}

/* Mouse move [code 0x100027e0]: the last item of the level that is visible, takes clicks, has
 * hover events and is hit; a new one releases the host's hover (+0x38) and gets MouseMoveIn. */
static int bm_mouse_move(Engine *e, Comp *c, int x, int y, int level)
{
    BitmapState *st = c->st;
    for (int i = st->n - 1; i >= 0; i--) {
        const Item *t = &st->it[i];
        if (!t->mouse || !t->hover || !t->visible || t->depth != level || !hit(t, x, y))
            continue;
        if (i != st->hovered) {
            engine_release_hover(e);
            st->hovered = i;
            int32_t a = i;
            engine_fire(e, c, "MouseMoveIn", &a, 1);
        }
        return 1;
    }
    return 0;
}

/* Mouse leave [code 0x10002940]: MouseMoveOut(hovered). */
static void bm_mouse_leave(Engine *e, Comp *c)
{
    BitmapState *st = c->st;
    if (st->hovered >= 0) {
        int32_t a = st->hovered;
        st->hovered = -1;
        engine_fire(e, c, "MouseMoveOut", &a, 1);
    }
    st->hovered = -1;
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
    } else if (strcmp(m, "GetPixel") == 0) {
        /* [code 0x10002ca0] GetPixel(id, x, y, &ref): the palette index at (x, y) of the item,
         * counted from its top left, with the row length and height of its current rectangle
         * as the hit test (rows bottom-up); 0 for a bad id or a point outside it. */
        int32_t v = 0;
        if (t && nargs >= 4) {
            int32_t x = value_int(&args[1]), y = value_int(&args[2]);
            int32_t w = t->r[2] - t->r[0], h = t->r[3] - t->r[1];
            if (x >= 0 && y >= 0 && x < w && y < h) {
                int32_t stride = (((t->r[2] & 0xffff) - t->r[0]) + 3) & ~3;
                size_t at = (size_t)(h - y - 1) * (size_t)stride + (size_t)x;
                size_t size = (size_t)((((t->b->width & 0xffff) + 3) & ~3)) * (size_t)t->b->height;
                if (at < size)
                    v = t->b->pixels[at];
            }
        }
        if (nargs >= 4)
            value_set_ref(&args[3], v);
    } else {
        return 0; /* EnableDrag, DisableDrag: unused on the disc */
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

const CompOps bitmap_ops = {bm_activate,    bm_depth_range, bm_draw,      NULL, bm_mouse_move, bm_mouse_leave,
                            bm_button_down, bm_button_up,   NULL,         NULL, bm_call,       bm_free,
                            NULL,           NULL};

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

/* SPDX-License-Identifier: GPL-3.0-or-later
 * MultiBmp ("MultiBitmap", docs/components.md §MultiBmp). Addresses are in MultiBmp.dll; host
 * interface table 0x10007910 (+0x20 depth range 0x10002e62, +0x24 draw 0x10002ee5, +0x3c
 * activate 0x100030ca, +0x48 button down 0x10003649, +0x4c button up 0x10003735, +0x54 mouse move
 * 0x10003763, +0x58 leave 0x100038d1, +0x6c hit rectangle 0x10002dfb), script methods ShowBitmap
 * 0x100038fa, HideBitmap 0x10003a0d, MoveTo 0x10003a77.
 *
 * Item record (0xc0 bytes): +0x00 transparent, +0x04 transparent colour, +0x08 rectangle
 * (l, t, r, b), +0x18 depth, +0x1c takes clicks, +0x20 hover events, +0x24 pixel-exact hits,
 * +0x28 name, +0x34 position of the picture in the page file (read when shown), +0x3c the
 * picture while shown. */
#include "engine/comp.h"

#include <stdlib.h>
#include <string.h>

static int32_t ri32(const uint8_t *p) { return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); }

typedef struct {
    int32_t r[4];
    int32_t level, key;
    int trans, mouse, hover, exact, shown;
    const uint8_t *px;
    uint32_t px_len;
} MItem;

typedef struct {
    MItem *it;
    int n;
    int active;  /* +0xfd0 */
    int hovered; /* +0xfdc */
    int pressed; /* +0xfe0 */
} MultiState;

static uint32_t stride(const MItem *m) { return (((uint32_t)(uint16_t)m->r[2] - (uint32_t)m->r[0]) + 3) & ~3u; }

static int inside(const MItem *m, int x, int y) { return x >= m->r[0] && x < m->r[2] && y >= m->r[1] && y < m->r[3]; }

/* Pixel-exact items ignore their transparent colour [0x100036b5]. */
static int pixel_miss(const MItem *m, int x, int y)
{
    if (!m->trans || !m->exact)
        return 0;
    size_t off = (size_t)(m->r[3] - y - 1) * stride(m) + (size_t)(x - m->r[0]);
    return off < m->px_len && m->px[off] == (uint8_t)m->key && (int32_t)m->px[off] == m->key;
}

static void mb_activate(Engine *e, Comp *c) /* [0x100030ca] with 1: every picture released */
{
    (void)e;
    MultiState *st = c->st;
    st->active = 1;
    for (int i = 0; i < st->n; i++)
        st->it[i].shown = 0;
}

static void mb_depth_range(const Comp *c, int *lo, int *hi) /* [0x10002e62] */
{
    const MultiState *st = c->st;
    *lo = 100000;
    *hi = 0;
    for (int i = 0; i < st->n; i++) {
        if (st->it[i].level < *lo)
            *lo = st->it[i].level;
        if (st->it[i].level > *hi)
            *hi = st->it[i].level;
    }
    if (*lo == 100000 && *hi == 0)
        *lo = *hi = -1;
}

static void mb_draw(Engine *e, Comp *c, uint8_t *frame, int level) /* [0x10002ee5] */
{
    (void)e;
    MultiState *st = c->st;
    for (int i = 0; i < st->n; i++) {
        MItem *m = &st->it[i];
        if (!m->shown || m->level != level)
            continue;
        int w = m->r[2] - m->r[0], h = m->r[3] - m->r[1];
        if (w <= 0 || h <= 0 || (size_t)stride(m) * (size_t)h > m->px_len)
            continue;
        blit8(frame, m->r[0], m->r[1], m->px, 0, w, h, (int)stride(m), m->trans ? m->key : 1000);
    }
}

static int mb_button_down(Engine *e, Comp *c, int x, int y, int level) /* [0x10003649] */
{
    MultiState *st = c->st;
    if (!st->active)
        return 0;
    for (int i = st->n - 1; i >= 0; i--) {
        MItem *m = &st->it[i];
        if (!m->shown || m->level != level || !inside(m, x, y) || !m->mouse || pixel_miss(m, x, y))
            continue;
        int32_t a[4] = {i, m->r[0], m->r[1], m->level};
        st->pressed = i;
        engine_fire(e, c, "MouseClickOnDown", a, 4);
        return 1;
    }
    return 0;
}

static void mb_button_up(Engine *e, Comp *c, int x, int y) /* [0x10003735] */
{
    (void)x, (void)y;
    MultiState *st = c->st;
    if (st->pressed >= 0) {
        int32_t a = st->pressed;
        st->pressed = -1;
        engine_fire(e, c, "MouseClickOnUp", &a, 1);
    }
}

static int mb_mouse_move(Engine *e, Comp *c, int x, int y, int level) /* [0x10003763] */
{
    MultiState *st = c->st;
    if (!st->active)
        return 0;
    for (int i = st->n - 1; i >= 0; i--) {
        MItem *m = &st->it[i];
        if (!m->shown || !m->mouse || !m->hover || m->level != level || !inside(m, x, y) || pixel_miss(m, x, y))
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

static void mb_mouse_leave(Engine *e, Comp *c) /* [0x100038d1] */
{
    MultiState *st = c->st;
    if (st->hovered >= 0) {
        int32_t a = st->hovered;
        st->hovered = -1;
        engine_fire(e, c, "MouseMoveOut", &a, 1);
    }
    st->hovered = -1;
}

static int mb_hit_rect(Engine *e, Comp *c, const int32_t r[4], int depth) /* [0x10002dfb] */
{
    (void)e;
    const MultiState *st = c->st;
    for (int i = 0; i < st->n; i++) {
        const MItem *m = &st->it[i];
        if (!m->shown || (depth >= 0 && m->level != depth))
            continue;
        if (r[0] < m->r[2] && m->r[0] < r[2] && r[1] < m->r[3] && m->r[1] < r[3])
            return 1;
    }
    return 0;
}

static void move(MItem *m, int32_t x, int32_t y, int32_t depth)
{
    m->r[2] += x - m->r[0];
    m->r[3] += y - m->r[1];
    m->r[0] = x;
    m->r[1] = y;
    m->level = depth;
}

static int mb_call(Engine *e, Comp *c, const char *meth, Value *a, int n)
{
    (void)e;
    MultiState *st = c->st;
    int id = n > 0 ? value_int(&a[0]) : -1;
    MItem *m = id >= 0 && id < st->n ? &st->it[id] : NULL;
    int32_t x = n > 1 ? value_int(&a[1]) : 0, y = n > 2 ? value_int(&a[2]) : 0, d = n > 3 ? value_int(&a[3]) : 0;
    if (strcmp(meth, "ShowBitmap") == 0) { /* (id, x, y, depth); a shown picture stays where it is */
        if (m && !m->shown) {
            m->shown = 1;
            move(m, x, y, d);
        }
        return 1;
    }
    if (strcmp(meth, "HideBitmap") == 0) {
        if (m)
            m->shown = 0;
        return 1;
    }
    if (strcmp(meth, "MoveTo") == 0) { /* (id, x, y, depth), shown pictures only */
        if (m && m->shown)
            move(m, x, y, d);
        return 1;
    }
    return 0;
}

static void mb_free(Comp *c)
{
    MultiState *st = c->st;
    if (!st)
        return;
    free(st->it);
    free(st);
    c->st = NULL;
}

const CompOps multi_ops = {mb_activate,    mb_depth_range, mb_draw,     NULL,    mb_mouse_move, mb_mouse_leave,
                           mb_button_down, mb_button_up,   NULL,        mb_hit_rect, mb_call,   mb_free,
                           NULL,           NULL};

int multi_create(Comp *c)
{
    MultiState *st = calloc(1, sizeof *st);
    if (!st)
        return -1;
    c->st = st;
    c->ops = &multi_ops;
    st->hovered = st->pressed = -1;
    size_t n = 0;
    for (size_t i = 0; i < c->src->nmultis; i++)
        n += c->src->multis[i].comp == c->index;
    st->it = calloc(n ? n : 1, sizeof *st->it);
    if (!st->it)
        return -1;
    for (size_t i = 0; i < c->src->nmultis; i++) {
        const BdfMultiBmp *b = &c->src->multis[i];
        if (b->comp != c->index)
            continue;
        MItem *m = &st->it[st->n++];
        m->trans = ri32(b->rec + 0x00) != 0;
        m->key = ri32(b->rec + 0x04);
        for (int k = 0; k < 4; k++)
            m->r[k] = ri32(b->rec + 0x08 + 4 * k);
        m->level = ri32(b->rec + 0x18);
        m->mouse = ri32(b->rec + 0x1c) != 0;
        m->hover = ri32(b->rec + 0x20) != 0;
        m->exact = ri32(b->rec + 0x24) != 0;
        m->px = b->pixels;
        m->px_len = b->pixels_len;
    }
    return 0;
}

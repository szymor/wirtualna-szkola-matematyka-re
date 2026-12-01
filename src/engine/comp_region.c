/* SPDX-License-Identifier: GPL-3.0-or-later
 * RegionHolder (docs/components.md §RegionHolder). Addresses are in RegionHolder.dll; host
 * interface table 0x10009540 (+0x20 depth range 0x10002290, +0x24 draw 0x10002350, +0x3c
 * activate 0x10002620, +0x48 button down 0x10002be0, +0x4c button up 0x10002dc0, +0x54 mouse
 * move 0x10002ea0, +0x58 leave 0x10003730), script methods 0x1000951c (EnableCreateRegions
 * 0x10003950, DisableCreateRegions 0x100039c0, PointInRegion 0x100039e0, DeleteAllNewRegions
 * 0x10003a60, DeleteRegion 0x10003b60, OpenDynCreate 0x10003c30, MoveTo 0x10003cf0,
 * CloseDynCreate 0x10003db0); line drawing 0x10006e80 (move) / 0x10006ea0 (line).
 *
 * Region record (0x74 bytes): +0x08 depth, +0x0c outline shown, +0x10 hover events, +0x14
 * outline colour, +0x18 bounding rectangle; the polygon follows in the data (a WINDING region).
 * Regions are also made at run time: by the script (OpenDynCreate, MoveTo…, CloseDynCreate) or
 * by the player drawing a closed loop with the mouse where EnableCreateRegions allows it.
 * Not ported: the editor (dragging regions, the double click). */
#include "engine/comp.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAX_REGIONS 50

static int32_t ri32(const uint8_t *p) { return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); }

typedef struct {
    int32_t (*p)[2];
    int n;
    int32_t level, r[4];
    int shown, hover;
    uint8_t colour;
} Region;

typedef struct {
    Region *g[MAX_REGIONS]; /* +0x14 */
    int n;                  /* +0xdc */
    int nstored;            /* +0x168 */
    int active;             /* +0x118 */
    int enabled;            /* +0x11c */
    int32_t dlevel;         /* +0x120 */
    uint8_t dcolour;        /* +0x124 */
    int32_t snap, minw, minh; /* +0x128 … +0x130 */
    int drawing;            /* +0xf4 */
    int script;             /* +0x16c */
    int32_t (*d)[2];        /* +0xe0 the polyline being made */
    int nd, cap;
    int32_t bx0, bx1, by0, by1; /* +0x134 … +0x140 */
    int hovered, pressed;   /* +0x160, +0x164 */
    int32_t pen_x, pen_y;   /* the line routine's current point (a global in the DLL) */
} RegionState;

/* ------------------------------------------------------------------ lines ------------------- */

static void pen_move(RegionState *st, int32_t x, int32_t y)
{
    st->pen_x = x;
    st->pen_y = y;
}

static int32_t ftol(double v) { return (int32_t)v; } /* _ftol: truncation */

/* [0x10006ea0]: length sqrt(dx² + dy²) (double), steps of dx/len and dy/len stored as floats,
 * ⌊len⌋ + 1 pixels at the truncated positions, from the current point to (x, y). */
static void pen_line(RegionState *st, uint8_t *f, int32_t x, int32_t y, uint8_t c)
{
    int32_t x1 = st->pen_x, y1 = st->pen_y;
    double dx = (double)(x - x1), dy = (double)(y - y1);
    double len = sqrt(dx * dx + dy * dy);
    float sx = (float)(dx / len), sy = (float)(dy / len);
    int32_t n = ftol(len);
    double X = x1, Y = y1;
    int fast = x1 >= 0 && x >= 0 && x1 < FRAME_W && x < FRAME_W && y1 >= 0 && y >= 0 && y1 < FRAME_H && y < FRAME_H;
    for (int32_t i = 0; i <= n; i++) {
        int32_t px = ftol(X), py = ftol(Y);
        if (fast || (py >= 0 && py < FRAME_H && px >= 0 && px < FRAME_W))
            if (px >= 0 && px < FRAME_W && py >= 0 && py < FRAME_H)
                f[py * FRAME_W + px] = c;
        X += (double)sx;
        Y += (double)sy;
    }
    pen_move(st, x, y);
}

/* ------------------------------------------------------------------ regions ----------------- */

/* PtInRegion of a WINDING polygon region: the pixel's centre against the polygon. */
static int in_polygon(const Region *g, int x, int y)
{
    double px = x + 0.5, py = y + 0.5;
    int w = 0;
    for (int i = 0; i < g->n; i++) {
        const int32_t *a = g->p[i], *b = g->p[(i + 1) % g->n];
        if (a[1] <= py) {
            if (b[1] > py && (b[0] - a[0]) * (py - a[1]) - (px - a[0]) * (b[1] - a[1]) > 0)
                w++;
        } else if (b[1] <= py && (b[0] - a[0]) * (py - a[1]) - (px - a[0]) * (b[1] - a[1]) < 0) {
            w--;
        }
    }
    return w != 0;
}

static int point_in(const RegionState *st, int i, int x, int y) /* PointInRegion [0x100039e0] */
{
    const Region *g = i >= 0 && i < st->n ? st->g[i] : NULL;
    return g && x >= g->r[0] && x < g->r[2] && y >= g->r[1] && y < g->r[3] && in_polygon(g, x, y);
}

static void free_region(Region *g)
{
    if (g) {
        free(g->p);
        free(g);
    }
}

static int add_point(RegionState *st, int32_t x, int32_t y)
{
    if (st->nd == st->cap) {
        int c = st->cap ? 2 * st->cap : 64;
        void *p = realloc(st->d, (size_t)c * sizeof st->d[0]);
        if (!p)
            return 0;
        st->d = p;
        st->cap = c;
    }
    st->d[st->nd][0] = x;
    st->d[st->nd][1] = y;
    st->nd++;
    return 1;
}

/* A new region from the polyline points [from, nd) [0x10003df0, 0x10003323]: the creation depth
 * and colour, shown, hover events in the player, bounding box (max + 1), NewRegion. */
static void make_region(Engine *e, Comp *c, RegionState *st, int from)
{
    if (st->n >= MAX_REGIONS)
        return;
    Region *g = calloc(1, sizeof *g);
    int k = st->nd - from;
    if (!g || k < 0 || !(g->p = malloc((size_t)(k ? k : 1) * sizeof g->p[0]))) {
        free(g);
        return;
    }
    g->level = st->dlevel;
    g->shown = 1;
    g->colour = st->dcolour;
    g->hover = st->active;
    g->r[0] = FRAME_W, g->r[1] = FRAME_H, g->r[2] = 0, g->r[3] = 0;
    for (int i = from; i < st->nd; i++) {
        int32_t x = st->d[i][0], y = st->d[i][1];
        if (x < g->r[0])
            g->r[0] = x;
        if (x > g->r[2])
            g->r[2] = x;
        if (y < g->r[1])
            g->r[1] = y;
        if (y > g->r[3])
            g->r[3] = y;
        g->p[g->n][0] = x;
        g->p[g->n][1] = y;
        g->n++;
    }
    g->r[2]++;
    g->r[3]++;
    st->nd = 0;
    st->g[st->n++] = g;
    st->drawing = 0;
    int32_t a = st->n - 1;
    engine_fire(e, c, "NewRegion", &a, 1);
}

static void begin_polyline(Engine *e, Comp *c, RegionState *st, int32_t x, int32_t y)
{
    st->nd = 0;
    add_point(st, x, y);
    st->drawing = 1;
    st->bx0 = st->bx1 = x;
    st->by0 = st->by1 = y;
    int32_t a = st->n;
    engine_fire(e, c, "BeginCreateNewRegion", &a, 1);
}

/* ------------------------------------------------------------------ host interface ---------- */

static void rg_activate(Engine *e, Comp *c) /* [0x10002620] with 1 */
{
    (void)e;
    RegionState *st = c->st;
    st->nd = 0;
    st->script = st->drawing = 0;
    st->snap = 10, st->minw = 100, st->minh = 100; /* +0x144… from the constructor [0x1000204f] */
    st->active = 1;
    st->enabled = 0;
    st->dcolour = 0;
    st->dlevel = 0;
    st->nstored = st->n;
}

static void rg_depth_range(const Comp *c, int *lo, int *hi) /* [0x10002290] */
{
    const RegionState *st = c->st;
    *lo = 100000;
    *hi = 0;
    for (int i = 0; i < st->n; i++)
        if (st->g[i]) {
            if (st->g[i]->level < *lo)
                *lo = st->g[i]->level;
            if (st->g[i]->level > *hi)
                *hi = st->g[i]->level;
        }
    if (st->dlevel > *hi)
        *hi = st->dlevel;
    if (*lo == 100000 && *hi == 0)
        *lo = *hi = -1;
}

static void rg_draw(Engine *e, Comp *c, uint8_t *frame, int level) /* [0x10002350] */
{
    (void)e;
    RegionState *st = c->st;
    for (int i = 0; i < st->n; i++) {
        const Region *g = st->g[i];
        if (!g || g->level != level || g->n == 0 || (!g->shown && st->active))
            continue;
        if (g->r[0] >= FRAME_W || g->r[2] <= 0 || g->r[1] >= FRAME_H || g->r[3] <= 0 || g->r[0] >= g->r[2] ||
            g->r[1] >= g->r[3])
            continue;
        pen_move(st, g->p[0][0], g->p[0][1]);
        for (int k = 1; k < g->n; k++)
            pen_line(st, frame, g->p[k][0], g->p[k][1], g->colour);
        pen_line(st, frame, g->p[0][0], g->p[0][1], g->colour);
    }
    if (st->drawing && st->dlevel == level && st->nd) {
        pen_move(st, st->d[0][0], st->d[0][1]);
        for (int k = 1; k < st->nd; k++)
            pen_line(st, frame, st->d[k][0], st->d[k][1], st->dcolour);
    }
}

static int rg_button_down(Engine *e, Comp *c, int x, int y, int level) /* [0x10002be0] */
{
    RegionState *st = c->st;
    int took = 0;
    if (st->active)
        for (int i = st->n - 1; i >= 0; i--) {
            if (!st->g[i] || st->g[i]->level != level || !point_in(st, i, x, y))
                continue;
            took = 1;
            int32_t a = i;
            engine_fire(e, c, "MouseClickOnDown", &a, 1);
            st->pressed = i;
            break;
        }
    if (!st->script && (st->enabled || !st->active) && level == st->dlevel) {
        begin_polyline(e, c, st, x, y);
        took = 1;
    }
    return took;
}

static void rg_button_up(Engine *e, Comp *c, int x, int y) /* [0x10002dc0]: an open loop is dropped */
{
    (void)x, (void)y;
    RegionState *st = c->st;
    if (!st->script && st->drawing) {
        st->nd = 0;
        st->drawing = 0;
    }
    if (st->pressed >= 0) {
        int32_t a = st->pressed;
        st->pressed = -1;
        engine_fire(e, c, "MouseClickOnUp", &a, 1);
    }
}

static int iabs(int32_t v) { return v < 0 ? -v : v; }

static int rg_mouse_move(Engine *e, Comp *c, int x, int y, int level) /* [0x10002ea0] */
{
    RegionState *st = c->st;
    if (st->drawing && !st->script) {
        if (x < st->bx0)
            st->bx0 = x;
        if (x > st->bx1)
            st->bx1 = x;
        if (y < st->by0)
            st->by0 = y;
        if (y > st->by1)
            st->by1 = y;
        if (st->bx1 - st->bx0 > st->minw && st->by1 - st->by0 > st->minh) {
            /* back along the line: a point near this one, after one that was not, closes it */
            int far = 0;
            int32_t x0 = x, x1 = x, y0 = y, y1 = y;
            for (int j = st->nd - 1; j >= 0; j--) {
                int32_t px = st->d[j][0], py = st->d[j][1];
                if (px < x0)
                    x0 = px;
                if (px > x1)
                    x1 = px;
                if (py < y0)
                    y0 = py;
                if (py > y1)
                    y1 = py;
                if (iabs(x - px) <= st->snap && iabs(y - py) <= st->snap && x1 - x0 > st->minw && y1 - y0 > st->minh) {
                    if (far) {
                        make_region(e, c, st, j);
                        return 0;
                    }
                } else {
                    far = 1;
                }
            }
        }
        add_point(st, x, y);
        return 1;
    }
    if (!st->active)
        return 0;
    for (int i = st->n - 1; i >= 0; i--) {
        const Region *g = st->g[i];
        if (!g || !g->hover || g->level != level || !point_in(st, i, x, y))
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

static void rg_mouse_leave(Engine *e, Comp *c) /* [0x10003730] */
{
    RegionState *st = c->st;
    if (st->hovered >= 0) {
        int32_t a = st->hovered;
        st->hovered = -1;
        engine_fire(e, c, "MouseMoveOut", &a, 1);
    }
    st->hovered = -1;
}

/* ------------------------------------------------------------------ script methods ---------- */

static int rg_call(Engine *e, Comp *c, const char *m, Value *a, int n)
{
    RegionState *st = c->st;
#define ARG(i) (n > (i) ? value_int(&a[i]) : 0)
    if (strcmp(m, "EnableCreateRegions") == 0) { /* (depth, …, colour) */
        st->enabled = 1;
        st->dlevel = ARG(0);
        st->dcolour = (uint8_t)ARG(4);
        return 1;
    }
    if (strcmp(m, "DisableCreateRegions") == 0) {
        st->enabled = 0;
        return 1;
    }
    if (strcmp(m, "PointInRegion") == 0) { /* (id, x, y, &result) */
        if (n > 3)
            value_set_ref(&a[3], point_in(st, ARG(0), ARG(1), ARG(2)));
        return 1;
    }
    if (strcmp(m, "DeleteAllNewRegions") == 0) {
        while (st->n > st->nstored) {
            st->n--;
            free_region(st->g[st->n]);
            st->g[st->n] = NULL;
        }
        return 1;
    }
    if (strcmp(m, "DeleteRegion") == 0) { /* regions made at run time only; the count stays */
        int id = ARG(0);
        if (id >= st->nstored && id < st->n) {
            free_region(st->g[id]);
            st->g[id] = NULL;
        }
        return 1;
    }
    if (strcmp(m, "OpenDynCreate") == 0) { /* (x, y, &id) */
        st->script = 1;
        if (n > 2)
            value_set_ref(&a[2], st->n);
        begin_polyline(e, c, st, ARG(0), ARG(1));
        return 1;
    }
    if (strcmp(m, "MoveTo") == 0) {
        if (st->script)
            add_point(st, ARG(0), ARG(1));
        return 1;
    }
    if (strcmp(m, "CloseDynCreate") == 0) {
        if (st->script) {
            st->script = 0;
            make_region(e, c, st, 0);
        }
        return 1;
    }
#undef ARG
    return 0;
}

static void rg_free(Comp *c)
{
    RegionState *st = c->st;
    if (!st)
        return;
    for (int i = 0; i < st->n; i++)
        free_region(st->g[i]);
    free(st->d);
    free(st);
    c->st = NULL;
}

const CompOps region_ops = {rg_activate,    rg_depth_range, rg_draw, NULL,    rg_mouse_move, rg_mouse_leave,
                            rg_button_down, rg_button_up,   NULL,    NULL,    rg_call,       rg_free,
                            NULL,           NULL};

int region_create(Comp *c)
{
    RegionState *st = calloc(1, sizeof *st);
    if (!st)
        return -1;
    c->st = st;
    c->ops = &region_ops;
    st->hovered = st->pressed = -1;
    for (size_t i = 0; i < c->src->nregions && st->n < MAX_REGIONS; i++) {
        const BdfRegion *b = &c->src->regions[i];
        if (b->comp != c->index)
            continue;
        Region *g = calloc(1, sizeof *g);
        if (!g)
            return -1;
        g->p = malloc((size_t)(b->npoints ? b->npoints : 1) * sizeof g->p[0]);
        if (!g->p) {
            free(g);
            return -1;
        }
        for (uint32_t k = 0; k < b->npoints; k++) {
            g->p[k][0] = ri32(b->points + 8 * k);
            g->p[k][1] = ri32(b->points + 8 * k + 4);
        }
        g->n = (int)b->npoints;
        g->level = ri32(b->rec + 0x08);
        g->shown = ri32(b->rec + 0x0c) != 0;
        g->hover = ri32(b->rec + 0x10) != 0;
        g->colour = b->rec[0x14];
        for (int k = 0; k < 4; k++)
            g->r[k] = ri32(b->rec + 0x18 + 4 * k);
        st->g[st->n++] = g;
    }
    st->snap = 10, st->minw = 100, st->minh = 100;
    return 0;
}

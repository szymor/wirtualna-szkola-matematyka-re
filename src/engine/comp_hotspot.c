/* SPDX-License-Identifier: GPL-3.0-or-later
 * HotSpotHolder (docs/components.md §HotSpotHolder). Addresses are in HotSpotHolder.dll.
 * Record (0x64 bytes): +0x00 rectangle (l, t, r, b), +0x14 hover events, +0x18 id (what scripts
 * and events use), +0x1c depth, +0x20 enabled. */
#include "engine/comp.h"

#include <stdlib.h>
#include <string.h>

static int32_t ri32(const uint8_t *p) { return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); }

typedef struct {
    int32_t r[4];
    int hover;
    int32_t id, depth;
    int enabled;
} Spot;

typedef struct {
    Spot *s;
    int n;
    int collide; /* +0x1c8: frames drawn and sprite hits (0 on the whole disc) */
    int active;  /* +0x1ec player mode */
    int hovered; /* +0x204 index */
    int32_t pressed; /* +0x1cc id */
} HotState;

static int find_id(const HotState *st, int32_t id)
{
    if (id < 0)
        return -1;
    for (int i = 0; i < st->n; i++)
        if (st->s[i].id == id)
            return i;
    return -1;
}

/* Activate [code 0x100031d0]: every hotspot enabled. */
static void hs_activate(Engine *e, Comp *c)
{
    (void)e;
    HotState *st = c->st;
    st->active = 1;
    st->hovered = -1;
    st->pressed = -1;
    for (int i = 0; i < st->n; i++)
        st->s[i].enabled = 1;
}

static void hs_depth_range(const Comp *c, int *lo, int *hi) /* [code 0x10002e60] */
{
    const HotState *st = c->st;
    *lo = 100000;
    *hi = 0;
    for (int i = 0; i < st->n; i++) {
        if (st->s[i].depth < *lo)
            *lo = st->s[i].depth;
        if (st->s[i].depth > *hi)
            *hi = st->s[i].depth;
    }
    if (*lo == 100000 && *hi == 0)
        *lo = *hi = -1;
}

static int inside_incl(const int32_t *r, int x, int y) { return x >= r[0] && x <= r[2] && y >= r[1] && y <= r[3]; }
static int inside_excl(const int32_t *r, int x, int y) { return x >= r[0] && x < r[2] && y >= r[1] && y < r[3]; }

/* Mouse move [code 0x10003b80]: PtInRect (right/bottom exclusive), hover flag, enabled. */
static int hs_mouse_move(Engine *e, Comp *c, int x, int y, int level)
{
    HotState *st = c->st;
    if (!st->active)
        return 0;
    for (int i = st->n - 1; i >= 0; i--) {
        const Spot *s = &st->s[i];
        if (!s->hover || !s->enabled || s->depth != level || !inside_excl(s->r, x, y))
            continue;
        if (i != st->hovered) {
            engine_release_hover(e);
            st->hovered = i;
            int32_t id = s->id;
            engine_fire(e, c, "MouseMoveIn", &id, 1);
        }
        return 1;
    }
    return 0;
}

static void hs_mouse_leave(Engine *e, Comp *c) /* [code 0x10003e30] */
{
    HotState *st = c->st;
    if (st->hovered >= 0) {
        int32_t id = st->s[st->hovered].id;
        st->hovered = -1;
        engine_fire(e, c, "MouseMoveOut", &id, 1);
    }
    st->hovered = -1;
}

/* Button down [code 0x100035c0]: inside including the edges, enabled. */
static int hs_button_down(Engine *e, Comp *c, int x, int y, int level)
{
    HotState *st = c->st;
    if (!st->active)
        return 0;
    for (int i = st->n - 1; i >= 0; i--) {
        const Spot *s = &st->s[i];
        if (s->depth != level || !inside_incl(s->r, x, y) || !s->enabled)
            continue;
        int32_t id = s->id;
        engine_fire(e, c, "LeftButtonClickOn", &id, 1);
        st->pressed = id;
        return 1;
    }
    return 0;
}

static void hs_button_up(Engine *e, Comp *c, int x, int y) /* [code 0x10003720] */
{
    (void)x, (void)y;
    HotState *st = c->st;
    if (st->pressed >= 0) {
        int32_t id = st->pressed;
        st->pressed = -1;
        engine_fire(e, c, "LeftButtonClickOnUp", &id, 1);
    }
}

static int hs_dblclk(Engine *e, Comp *c, int x, int y, int level) /* [code 0x10003e70] */
{
    HotState *st = c->st;
    if (!st->active)
        return 0;
    for (int i = st->n - 1; i >= 0; i--) {
        const Spot *s = &st->s[i];
        if (s->depth != level || !s->enabled || !inside_incl(s->r, x, y))
            continue;
        int32_t id = s->id;
        engine_fire(e, c, "DBLClickOn", &id, 1);
        return 1;
    }
    return 0;
}

static int hs_hit_rect(Engine *e, Comp *c, const int32_t r[4], int depth) /* [code 0x10002d80] */
{
    (void)e;
    HotState *st = c->st;
    if (!st->collide)
        return 0;
    for (int i = 0; i < st->n; i++) {
        const Spot *s = &st->s[i];
        if (!s->enabled || (s->depth != depth && depth >= 0))
            continue;
        if (r[0] < s->r[2] && s->r[0] < r[2] && r[1] < s->r[3] && s->r[1] < r[3])
            return 1;
    }
    return 0;
}

static int hs_call(Engine *e, Comp *c, const char *m, Value *args, int nargs)
{
    (void)e;
    HotState *st = c->st;
    int i = nargs > 0 ? find_id(st, value_int(&args[0])) : -1;
    if (strcmp(m, "EnableHotSpot") == 0) { /* [code 0x10004040] */
        if (i >= 0)
            st->s[i].enabled = 1;
    } else if (strcmp(m, "DisableHotSpot") == 0) { /* [code 0x100040c0] */
        if (i >= 0)
            st->s[i].enabled = 0;
    } else if (strcmp(m, "MoveTo") == 0) { /* [code 0x10004140]: keeps the size */
        if (i >= 0 && nargs >= 3) {
            Spot *s = &st->s[i];
            int32_t w = s->r[2] - s->r[0], h = s->r[3] - s->r[1];
            s->r[0] = value_int(&args[1]);
            s->r[1] = value_int(&args[2]);
            s->r[2] = s->r[0] + w;
            s->r[3] = s->r[1] + h;
        }
    } else if (strcmp(m, "PointInHotSpot") == 0) { /* [code 0x10004240]: only ever sets 1 */
        if (i >= 0 && nargs >= 4 && inside_excl(st->s[i].r, value_int(&args[1]), value_int(&args[2])))
            value_set_ref(&args[3], 1);
    } else {
        return 0;
    }
    return 1;
}

static void hs_free(Comp *c)
{
    HotState *st = c->st;
    if (st)
        free(st->s);
    free(st);
    c->st = NULL;
}

const CompOps hotspot_ops = {hs_activate, hs_depth_range, NULL,         NULL,       hs_mouse_move, hs_mouse_leave,
                             hs_button_down, hs_button_up, hs_dblclk, hs_hit_rect, hs_call,       hs_free, NULL, NULL};

int hotspot_create(Comp *c)
{
    const BdfPage *pg = c->src;
    HotState *st = calloc(1, sizeof *st);
    if (!st)
        return -1;
    st->s = calloc(pg->nhotspots + 1, sizeof *st->s);
    if (!st->s) {
        free(st);
        return -1;
    }
    for (size_t i = 0; i < pg->nhotspots; i++) {
        const BdfHotspot *h = &pg->hotspots[i];
        if (h->comp != c->index)
            continue;
        Spot *s = &st->s[st->n++];
        for (int k = 0; k < 4; k++)
            s->r[k] = ri32(h->rec + 4 * k);
        s->hover = ri32(h->rec + 0x14) != 0;
        s->id = ri32(h->rec + 0x18);
        s->depth = ri32(h->rec + 0x1c);
        s->enabled = ri32(h->rec + 0x20) != 0;
        st->collide = h->collide != 0;
    }
    st->hovered = -1;
    st->pressed = -1;
    c->st = st;
    c->ops = &hotspot_ops;
    return 0;
}

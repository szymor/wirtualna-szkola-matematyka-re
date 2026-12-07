/* SPDX-License-Identifier: GPL-3.0-or-later
 * VirtualRealityHolder (docs/components.md §VirtualRealityHolder): a ray-cast walk through a grid
 * world. Addresses are in VirtualRealityHolder.dll. Object layout: +0x00 host interface 0x1001acf0
 * (+0x20 depth range 0x1000f3e0, +0x24 draw 0x1000f4a0, +0x28 frame 0x1000f440, +0x3c activate
 * 0x1000f770, +0x40 deactivate 0x1000f7c0, +0x44 Serialize 0x1000fe20, +0x48 button down 0x10010b30,
 * +0x4c button up 0x10010bb0, +0x54 mouse move 0x10010d20, +0x5c/+0x60 right button 0x10010a70 /
 * 0x10010af0, +0x64 key down 0x10010bf0, +0x68 key up 0x10010cb0, +0x6c hit rectangle 0x1000f040,
 * +0x74 tick 0x1000f240); +0x04 script methods 0x1001aca8 (Open 0x100110d0, Close 0x100113b0, Go
 * 0x10011410, Back 0x10011450, left 0x10011490, right 0x100114f0, Stop 0x10011550, SetSignalPoint
 * 0x100115a0, MoveToPosition 0x10011610, ShowWorldMap 0x100116c0, HideWorldMap 0x10011740); +0x08
 * events 0x1001ac78 (HotPoint, Crash, Move, Rotate).
 *
 * Object fields: +0x4c next tick time, +0x5c turning, +0x60 moving, +0x6c turning speed, +0x70
 * turning right, +0x74 moving forward, +0x80 open world (-1 none), +0x150 world. The view is a
 * renderer object at +0x58 (fields cited as "r+x"): +0x20 view height, +0x24/+0x28/+0x2c/+0x30
 * quarter, half, three quarters and the whole circle in angle steps (6 per view column), +0x34
 * tan, +0x38 1/tan, +0x3c/+0x40 grid steps (64 tan, 64/tan), +0x44 K/cos per column, +0x48 1/cos,
 * +0x4c 1/sin, +0x50 world, +0x60 view rectangle, +0x70/+0x74 half height and width, +0x78/+0x7c
 * width, height, +0x80/+0x84 position (1/64 cell), +0x88 angle of the left column, +0x8c..+0x9c
 * HotPoint latch, pending, x, y, +0x90 Crash latch, +0xc4 hit list (5 records of 5 words),
 * +0x128 the object.
 *
 * The x87 runs at double precision (Windows' default control word): intermediate values below are
 * doubles and become floats where the original stores them to a float. */
#include "engine/comp.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static int32_t ri32(const uint8_t *p) { return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); }

/* MSVC _ftol (truncation) of an x87 value held at double precision. */
static int32_t ftold(double d)
{
    if (!(d > -2147483649.0 && d < 2147483648.0))
        return INT32_MIN;
    return (int32_t)d;
}

typedef struct {
    int32_t h, key;           /* +0x00 rows (64 texels wide), +0x04 transparent colour */
    const uint8_t *px;        /* +0x08: 64 x h, bottom row first */
    uint32_t len;
} Tex;

typedef struct {
    int32_t trans[4];         /* +0x00..+0x0c per side */
    const Tex *tex[4];        /* +0x20..+0x2c (indices at +0x10..+0x1c) */
    int32_t pass;             /* +0x30 */
} Cell;

typedef struct {
    int32_t w, h, type, trans, key, pass; /* +0x00..+0x14 */
    const uint8_t *px;        /* +0x2c: own pixels (+0x24 = 0) or a texture's (+0x28) */
    uint32_t len;
    int32_t nframes, frame;   /* animated objects: +0x34, +0x38 */
} Obj;

typedef struct {
    int32_t depth;            /* +0x04 */
    int32_t vl, vt, vw, vh;   /* +0x08..+0x14 view rectangle */
    int32_t mw, mh;           /* +0x18, +0x1c map size */
    int32_t px0, py0, ang0;   /* +0x20..+0x28 */
    int32_t sky_w, sky_h;     /* +0x3c, +0x40 */
    uint8_t floor, flat;      /* +0x48, +0x4c */
    int32_t k;                /* +0x50 */
    int32_t enabled;          /* +0x54 */
    int32_t map_depth;        /* +0x68 */
    const uint8_t **rows;
    uint32_t *row_len;
    Tex tex[50];
    int32_t ntex;
    Cell cell[100];
    int32_t ncell;
    Obj stat[100], dyn[50];
    int32_t nstat, ndyn;
    const uint8_t *sky;
    uint32_t sky_len;
} World;

typedef struct {
    float dist;               /* +0x00 */
    int32_t h, trans, key;    /* +0x04..+0x0c */
    const uint8_t *base;      /* +0x10 = base + off (NULL: a flat cell) */
    uint32_t len;
    int64_t off;
} Hit;

typedef struct {
    World *w;                 /* the world of the component's data, parsed on Open */
    int32_t wi;               /* index of the parsed world, -1 none */
    int32_t open;             /* +0x80 */
    int32_t live;             /* +0x150 != 0 (a world was opened; Close keeps it) */
    int32_t drawing;          /* r+0x50 != 0 */
    uint32_t next;            /* +0x4c */
    int32_t moving, fwd, turning, right, speed;
    /* renderer */
    int32_t vl, vt, vr, vb, vw, vh, half_w, half_h;
    int32_t n, q1, q2, q3, vh20;
    float *tan_, *itan, *xs, *ys, *icos, *isin, *costab;
    int32_t px, py, angle;
    int32_t hot_latch, hot_pending, hot_x, hot_y, crash_latch;
    Hit hits[5];
} VrState;

/* ------------------------------------------------------------------ world -------------------- */

typedef struct {
    const uint8_t *p;
    uint32_t len, at;
    int ok;
} Rd;

static const uint8_t *take(Rd *r, uint32_t n)
{
    if (!r->ok || n > r->len - r->at) {
        r->ok = 0;
        return NULL;
    }
    const uint8_t *q = r->p + r->at;
    r->at += n;
    return q;
}

static const uint8_t *take_blob(Rd *r, uint32_t *n)
{
    const uint8_t *l = take(r, 4);
    *n = l ? (uint32_t)ri32(l) : 0;
    return l ? take(r, *n) : NULL;
}

static void obj_rec(Rd *r, Obj *o, const uint8_t *rec, const World *w, int dyn)
{
    o->w = ri32(rec);
    o->h = ri32(rec + 4);
    o->type = ri32(rec + 8);
    o->trans = ri32(rec + 0xc);
    o->key = ri32(rec + 0x10);
    o->pass = ri32(rec + 0x14);
    if (dyn) {
        o->nframes = ri32(rec + 0x34);
        o->frame = ri32(rec + 0x38);
    }
    if (ri32(rec + 0x24) == 0) {
        o->px = take_blob(r, &o->len);
    } else {
        int32_t t = ri32(rec + 0x28);
        if (t >= 0 && t < w->ntex) {
            o->px = w->tex[t].px;
            o->len = w->tex[t].len;
        }
    }
}

/* The world stream [0x10010390]: a 0x584-byte header, the map rows, textures (0x28 + pixels),
 * cells (0x44), static objects (0x40 [+ pixels]), animated objects (0x4c [+ pixels]), the sky. */
static World *parse_world(const uint8_t *s, uint32_t len)
{
    World *w = calloc(1, sizeof *w);
    if (!w)
        return NULL;
    Rd r = {s, len, 0, 1};
    const uint8_t *h = take(&r, 0x584);
    if (!h)
        goto fail;
    w->depth = ri32(h + 4);
    w->vl = ri32(h + 8);
    w->vt = ri32(h + 0xc);
    w->vw = ri32(h + 0x10);
    w->vh = ri32(h + 0x14);
    w->mw = ri32(h + 0x18);
    w->mh = ri32(h + 0x1c);
    w->px0 = ri32(h + 0x20);
    w->py0 = ri32(h + 0x24);
    w->ang0 = ri32(h + 0x28);
    w->nstat = ri32(h + 0x2c);
    w->ndyn = ri32(h + 0x30);
    w->ntex = ri32(h + 0x34);
    w->ncell = ri32(h + 0x38);
    w->sky_w = ri32(h + 0x3c);
    w->sky_h = ri32(h + 0x40);
    w->floor = h[0x48];
    w->flat = h[0x4c];
    w->k = ri32(h + 0x50);
    w->enabled = ri32(h + 0x54);
    w->map_depth = ri32(h + 0x68);
    if (w->mw <= 0 || w->mh <= 0 || w->mh > 4096 || w->vw <= 0 || w->vh <= 0 || w->ntex < 0 || w->ntex > 50 ||
        w->ncell < 0 || w->ncell > 100 || w->nstat < 0 || w->nstat > 100 || w->ndyn < 0 || w->ndyn > 50)
        goto fail;
    w->rows = calloc((size_t)w->mh, sizeof *w->rows);
    w->row_len = calloc((size_t)w->mh, sizeof *w->row_len);
    if (!w->rows || !w->row_len)
        goto fail;
    for (int32_t i = 0; i < w->mh; i++)
        w->rows[i] = take_blob(&r, &w->row_len[i]);
    for (int32_t i = 0; i < w->ntex; i++) {
        const uint8_t *t = take(&r, 0x28);
        if (!t)
            goto fail;
        w->tex[i].h = ri32(t);
        w->tex[i].key = ri32(t + 4);
        w->tex[i].px = take_blob(&r, &w->tex[i].len);
    }
    for (int32_t i = 0; i < w->ncell; i++) {
        const uint8_t *c = take(&r, 0x44);
        if (!c)
            goto fail;
        for (int k = 0; k < 4; k++) {
            int32_t t = ri32(c + 0x10 + 4 * k);
            w->cell[i].trans[k] = ri32(c + 4 * k);
            w->cell[i].tex[k] = t >= 0 && t < w->ntex ? &w->tex[t] : NULL;
        }
        w->cell[i].pass = ri32(c + 0x30);
    }
    for (int32_t i = 0; i < w->nstat; i++) {
        const uint8_t *o = take(&r, 0x40);
        if (!o)
            goto fail;
        obj_rec(&r, &w->stat[i], o, w, 0);
    }
    for (int32_t i = 0; i < w->ndyn; i++) {
        const uint8_t *o = take(&r, 0x4c);
        if (!o)
            goto fail;
        obj_rec(&r, &w->dyn[i], o, w, 1);
    }
    uint32_t sl = 0;
    const uint8_t *sky = take_blob(&r, &sl);
    w->sky = sl ? sky : NULL;
    w->sky_len = sl;
    if (!r.ok)
        goto fail;
    return w;
fail:
    if (w) {
        free(w->rows);
        free(w->row_len);
        free(w);
    }
    return NULL;
}

static void free_world(World *w)
{
    if (!w)
        return;
    free(w->rows);
    free(w->row_len);
    free(w);
}

static int map_at(const World *w, int32_t row, int32_t col)
{
    if (row < 0 || row >= w->mh || col < 0 || !w->rows[row] || (uint32_t)col >= w->row_len[row])
        return 0;
    return w->rows[row][col];
}

/* ------------------------------------------------------------------ tables ------------------- */

static void free_tables(VrState *st)
{
    free(st->tan_);
    free(st->itan);
    free(st->xs);
    free(st->ys);
    free(st->icos);
    free(st->isin);
    free(st->costab);
    st->tan_ = st->itan = st->xs = st->ys = st->icos = st->isin = st->costab = NULL;
}

/* [0x10008040]. fptan/fcos/fsin give extended results that are stored to floats; the divisions
 * round to double first. */
static int make_tables(VrState *st)
{
    free_tables(st);
    int32_t n = st->vw * 6;
    st->n = n;
    st->q2 = n / 2;
    st->q1 = st->q2 / 2;
    st->q3 = st->q1 * 3;
    if (st->angle >= n)
        st->angle = n - 1;
    st->vh20 = st->vh;
    size_t cnt = (size_t)n + 1;
    st->tan_ = malloc(cnt * sizeof(float));
    st->itan = malloc(cnt * sizeof(float));
    st->xs = malloc(cnt * sizeof(float));
    st->ys = malloc(cnt * sizeof(float));
    st->icos = malloc(cnt * sizeof(float));
    st->isin = malloc(cnt * sizeof(float));
    st->costab = malloc(((size_t)st->vw + 1) * sizeof(float));
    if (!st->tan_ || !st->itan || !st->xs || !st->ys || !st->icos || !st->isin || !st->costab) {
        free_tables(st);
        return -1;
    }
    for (int32_t i = 0; i <= n; i++) {
        double a = 0.0003272 - ((double)i * -6.283185308) / (double)n;
        float t = (float)tanl((long double)a);
        st->tan_[i] = t;
        st->itan[i] = (float)(1.0 / (double)t);
        float x64 = (float)fabs((double)t * 64.0);
        st->xs[i] = i < 0 || i >= st->q2 ? -x64 : x64;
        float y64 = (float)fabs((double)st->itan[i] * 64.0);
        st->ys[i] = i < st->q1 || i >= st->q3 ? y64 : -y64;
        st->icos[i] = (float)(double)(1.0L / cosl((long double)a));
        st->isin[i] = (float)(double)(1.0L / sinl((long double)a));
    }
    for (int32_t j = -st->half_w; j <= st->half_w; j++) {
        double a = (double)0.0003272f - ((double)j * (double)-6.2831855f) / (double)n;
        st->costab[j + st->half_w] = (float)(double)((long double)st->w->k / cosl((long double)a));
    }
    return 0;
}

/* ------------------------------------------------------------------ view --------------------- */

static const Obj *hit_obj(const World *w, int v, int64_t *off)
{
    const Obj *o = NULL;
    *off = 0;
    if (v < 200) {
        if (v - 100 < w->nstat)
            o = &w->stat[v - 100];
    } else if (v - 200 < w->ndyn) {
        o = &w->dyn[v - 200];
        *off = (int64_t)o->h * o->frame * o->w;
    }
    return o && o->px ? o : NULL;
}

/* The texture column of an object hit: 0 if the hit misses the object [range checks after each
 * case, e.g. 0x10008d65]. */
static int obj_column(const Obj *o, int32_t *r)
{
    if (*r > o->w || *r < 0)
        return 0;
    if (*r == o->w)
        (*r)--;
    return 1;
}

static uint8_t texel(const Hit *h, uint32_t idx)
{
    int64_t o = h->off + idx;
    return o >= 0 && o < (int64_t)h->len ? h->base[o] : 0;
}

/* The view [0x100082b0], redrawn whole (the original also draws parts of it for other
 * components' updates; the clipped paths are not ported). */
static void render(VrState *st, uint8_t *frame)
{
    const World *w = st->w;
    int32_t cl = st->vl, ct = st->vt, cr = st->vr, cb = st->vb;
    if (cl < 0 || ct < 0 || cr > FRAME_W || cb > FRAME_H || cl >= cr || ct >= cb)
        return;
    int32_t cw = cr - cl;
    /* sky: the picture scrolls with the angle; ground: one colour */
    int32_t mid = st->vt + st->half_h;
    if (cb <= mid)
        mid = cb;
    if (mid - ct > 0) {
        if (w->sky) {
            int32_t rb = (int32_t)(((uint32_t)w->sky_w * 8 + 0x1f) >> 3 & 0x1ffffffc);
            int32_t off = ftold((double)w->sky_w / (double)st->n * (double)st->angle);
            int64_t src = (int64_t)(w->sky_h - ct - 2 + st->vt) * rb + cl + off - st->vl;
            for (int32_t y = ct; y < mid; y++, src -= rb)
                for (int32_t x = 0; x < cw; x++) {
                    int64_t o = src + x;
                    frame[(size_t)y * FRAME_W + cl + x] = o >= 0 && o < (int64_t)w->sky_len ? w->sky[o] : 0;
                }
        } else
            for (int32_t y = ct; y < mid; y++)
                memset(frame + (size_t)y * FRAME_W + cl, 0x2c, (size_t)cw);
    }
    if (cb > mid)
        for (int32_t y = mid < ct ? ct : mid; y < cb; y++)
            memset(frame + (size_t)y * FRAME_W + cl, w->floor, (size_t)cw);

    const int32_t n = st->n, q1 = st->q1, q2 = st->q2, q3 = st->q3;
    const int32_t px = st->px, py = st->py;
    const int32_t horizon = st->vt + st->half_h;
    int32_t col = cl - st->vl, colend = cr - st->vl;
    int32_t c = (st->angle + col) % n;
    for (; col < colend; col++) {
        if (c == q1 - 1 || c == q2 - 1 || c == q3 - 1)
            c++;
        int32_t ystep, yline, xstep, xline;
        int32_t my = py % 64, mx = px % 64;
        float pxf = (float)px;
        double xi, yi;
        if (c >= 0 && c < q2 - 1) {
            ystep = 64;
            yline = py - my + 64;
            xi = (double)(yline - py) * (double)st->itan[c] + (double)pxf;
        } else {
            ystep = -64;
            yline = py - my - 1;
            xi = (double)(-my) * (double)st->itan[c] + (double)pxf;
        }
        if (c >= q1 && c < q3) {
            xstep = -64;
            xline = px - mx - 1;
            yi = (double)(-mx) * (double)st->tan_[c] + (double)py;
        } else {
            xstep = 64;
            xline = px - mx + 64;
            yi = (double)(xline - px) * (double)st->tan_[c] + (double)py;
        }
        const float xsf = st->xs[c], ysf = st->ys[c], is = st->isin[c], ic = st->icos[c];
        int nh = 0;
        Hit *hp = st->hits;
        for (;;) {
            /* along the vertical grid lines */
            float dx = 1e7f;
            int32_t v1 = 0, cy_x = 0;
            for (int i = 0;;) {
                int32_t cx = xline >> 6, cy = ftold(yi) >> 6;
                cy_x = cy;
                if ((xstep > 0 ? cx >= w->mw : cx < 0) || (xsf > 0.0f ? cy >= w->mh : cy < 0)) {
                    v1 = 0;
                    break;
                }
                v1 = map_at(w, cy, cx);
                if (v1 != 0 && v1 != 0xff) {
                    dx = (float)((yi - (double)py) * (double)is);
                    break;
                }
                yi += (double)xsf;
                xline += xstep;
                if (++i >= 100)
                    break;
            }
            /* along the horizontal grid lines */
            double dy = 1e7;
            int32_t v2 = 0, cx_y = 0;
            for (int i = 0;;) {
                int32_t cx = ftold(xi) >> 6, cy = yline >> 6;
                cx_y = cx;
                if ((ysf > 0.0f ? cx >= w->mw : cx < 0) || (ystep > 0 ? cy >= w->mh : cy < 0)) {
                    v2 = 0;
                    break;
                }
                v2 = map_at(w, cy, cx);
                if (v2 != 0 && v2 != 0xff) {
                    dy = (xi - (double)pxf) * (double)ic;
                    break;
                }
                yline += ystep;
                xi += (double)ysf;
                if (++i >= 100)
                    break;
            }
            if ((double)dx < dy) {
                /* a vertical grid line is nearer */
                if (v1 == 0)
                    break;
                if (v1 < 100) {
                    if (v1 - 1 >= w->ncell)
                        goto x_flat;
                    const Cell *ce = &w->cell[v1 - 1];
                    int side3 = c > q1 && c < q3;
                    const Tex *t = ce->tex[side3 ? 3 : 1];
                    if (!t || !t->px)
                        goto x_flat;
                    if (nh && hp[-1].trans == 0 && t->h <= hp[-1].h)
                        goto x_next;
                    hp->h = t->h;
                    hp->dist = dx;
                    hp->trans = ce->trans[side3 ? 3 : 1];
                    hp->key = t->key;
                    int32_t r = side3 ? 64 - (ftold(yi) & 63) : ftold(yi) & 63;
                    if (r > 64 || r < 0)
                        goto x_next;
                    if (r == 64)
                        r = 63;
                    hp->base = t->px;
                    hp->len = t->len;
                    hp->off = r;
                    goto x_add;
                }
                if (v1 >= 0xfe)
                    goto x_flat;
                {
                    int64_t off;
                    const Obj *o = hit_obj(w, v1, &off);
                    if (!o)
                        goto x_flat;
                    hp->base = o->px;
                    hp->len = o->len;
                    hp->off = off;
                    if (nh && hp[-1].trans == 0 && o->h <= hp[-1].h)
                        goto x_next;
                    int32_t r = 0, k, m;
                    double A, B, P, mt;
                    float T;
                    switch (o->type) {
                    case 0: /* across the cell, through its middle [0x10008bf8] */
                        if (c < q2) {
                            k = c <= q1 ? c : q2 - c;
                            A = 1.0 / (double)st->isin[k];
                            B = (double)st->tan_[k] * 32.0;
                            T = (float)((double)(cy_x * 64 + 32) - (B + yi));
                            hp->dist = (float)(A * (double)T + B / A + (double)dx);
                            r = ftold(1.0 / (double)st->icos[k] * (double)T);
                            if (c <= q1)
                                r = -r;
                        } else {
                            k = c < q3 ? c - q2 : n - c;
                            A = 1.0 / (double)st->isin[k];
                            B = (double)st->tan_[k] * 32.0;
                            T = (float)((double)(cy_x * 64 + 32) - (yi - B));
                            hp->dist = (float)(B / A - A * (double)T + (double)dx);
                            r = ftold(1.0 / (double)st->icos[k] * (double)T);
                            if (c >= q3)
                                r = -r;
                        }
                        r += o->w >> 1;
                        break;
                    case 1: /* [0x10008d96] */
                        if (c > q3)
                            k = c - q3;
                        else if (c > q2)
                            k = q3 - c;
                        else
                            goto x_next;
                        m = ftold(yi) & 63;
                        mt = (double)m * (double)st->tan_[k];
                        hp->dist = (float)(mt / (1.0 / (double)st->isin[k]) + (double)dx);
                        r = c > q3 ? o->w - ftold(mt) : ftold(mt);
                        break;
                    case 2: /* [0x10008e58] */
                        if (c < q1 || c > q3) {
                            k = c < q1 ? c : n - c;
                            P = (double)st->tan_[k] * 64.0;
                            hp->dist = (float)(P / (1.0 / (double)st->isin[k]) + (double)dx);
                            m = ftold(yi) & 63;
                            r = c < q1 ? o->w - m - ftold(P) : ftold(P) - m + 64;
                        } else {
                            hp->dist = dx;
                            r = o->w - (ftold(yi) & 63);
                        }
                        break;
                    case 3: /* [0x10008f18] */
                        if (c < q1)
                            k = q1 - c;
                        else if (c < q2)
                            k = c - q1;
                        else
                            goto x_next;
                        m = 64 - (ftold(yi) & 63);
                        mt = (double)m * (double)st->tan_[k];
                        hp->dist = (float)(mt / (1.0 / (double)st->isin[k]) + (double)dx);
                        r = c < q1 ? ftold(mt) : o->w - ftold(mt);
                        break;
                    case 4: /* [0x10008fe3] */
                        if ((c > q2 && c < q3) || (c > q1 && c < q2)) {
                            int hi = c > q2;
                            k = hi ? c - q2 : q2 - c;
                            P = (double)st->tan_[k] * 64.0;
                            hp->dist = (float)(P / (1.0 / (double)st->isin[k]) + (double)dx);
                            m = ftold(yi) & 63;
                            r = hi ? m - ftold(P) + o->w - 64 : m + ftold(P);
                        } else {
                            hp->dist = dx;
                            r = ftold(yi) & 63;
                        }
                        break;
                    default:
                        break;
                    }
                    if (!obj_column(o, &r))
                        goto x_next;
                    hp->off += r;
                    hp->h = o->h;
                    hp->trans = o->trans;
                    hp->key = o->key;
                    goto x_add;
                }
            x_flat:
                hp->base = NULL;
                hp->h = 64;
                hp->dist = dx;
            x_add:
                hp++;
                nh++;
            x_next:
                xline += xstep;
                yi += (double)xsf;
            } else {
                /* a horizontal grid line is nearer (or neither was hit) */
                if (v2 == 0)
                    break;
                if (v2 < 100) {
                    if (v2 - 1 >= w->ncell)
                        goto y_flat;
                    const Cell *ce = &w->cell[v2 - 1];
                    int side2 = c > q2;
                    const Tex *t = ce->tex[side2 ? 2 : 0];
                    if (!t || !t->px)
                        goto y_flat;
                    if (nh && hp[-1].trans == 0 && t->h <= hp[-1].h)
                        goto y_next;
                    hp->dist = (float)dy;
                    hp->h = t->h;
                    hp->trans = ce->trans[side2 ? 2 : 0];
                    hp->key = t->key;
                    int32_t r = side2 ? ftold(xi) & 63 : 64 - (ftold(xi) & 63);
                    if (r > 64 || r < 0)
                        goto y_next;
                    if (r == 64)
                        r = 63;
                    hp->base = t->px;
                    hp->len = t->len;
                    hp->off = r;
                    goto y_add;
                }
                if (v2 >= 0xfe)
                    goto y_flat;
                {
                    int64_t off;
                    const Obj *o = hit_obj(w, v2, &off);
                    if (!o)
                        goto y_flat;
                    hp->base = o->px;
                    hp->len = o->len;
                    hp->off = off;
                    if (nh && hp[-1].trans == 0 && o->h <= hp[-1].h)
                        goto y_next;
                    int32_t r = 0, k, m;
                    double A, B;
                    float T, Pf, Qf;
                    switch (o->type) {
                    case 0: /* [0x10009293] */
                        if (c < q1 || c > q3) {
                            k = c < q1 ? q1 - c : c - q3;
                            A = 1.0 / (double)st->isin[k];
                            B = (double)st->tan_[k] * 32.0;
                            T = (float)((double)(cx_y * 64 + 32) - (B + xi));
                            hp->dist = (float)(A * (double)T + B / A + dy);
                            r = ftold(1.0 / (double)st->icos[k] * (double)T);
                            if (c > q3)
                                r = -r;
                        } else {
                            k = c < q2 ? c - q1 : q3 - c;
                            A = 1.0 / (double)st->isin[k];
                            B = (double)st->tan_[k] * 32.0;
                            T = (float)((double)(cx_y * 64 + 32) - (xi - B));
                            hp->dist = (float)(B / A - A * (double)T + dy);
                            r = ftold(1.0 / (double)st->icos[k] * (double)T);
                            if (c >= q2)
                                r = -r;
                        }
                        r += o->w >> 1;
                        break;
                    case 1: /* [0x1000946d] */
                        if (c > q2) {
                            k = c > q3 ? c - q3 : q3 - c;
                            Pf = (float)((double)st->tan_[k] * 64.0);
                            hp->dist = (float)((double)Pf / (1.0 / (double)st->isin[k]) + dy);
                            m = ftold(xi) & 63;
                            r = c > q3 ? o->w - m - ftold(Pf) : ftold(Pf) - m + 64;
                        } else {
                            hp->dist = (float)dy;
                            r = o->w - (ftold(xi) & 63);
                        }
                        break;
                    case 2: /* [0x10009533] */
                        if (c > q3)
                            k = n - c;
                        else if (c < q1)
                            k = c;
                        else
                            goto y_next;
                        m = 64 - (ftold(xi) & 63);
                        Qf = (float)((double)m * (double)st->tan_[k]);
                        hp->dist = (float)((double)Qf / (1.0 / (double)st->isin[k]) + dy);
                        r = c > q3 ? ftold(Qf) : o->w - ftold(Qf);
                        break;
                    case 3: /* [0x10009606] */
                        if (c < q2) {
                            k = c < q1 ? q1 - c : c - q1;
                            Pf = (float)((double)st->tan_[k] * 64.0);
                            hp->dist = (float)((double)Pf / (1.0 / (double)st->isin[k]) + dy);
                            m = ftold(xi) & 63;
                            r = c < q1 ? m + ftold(Pf) : m + o->w - ftold(Pf) - 64;
                        } else {
                            hp->dist = (float)dy;
                            r = ftold(xi) & 63;
                        }
                        break;
                    case 4: /* [0x100096da] */
                        if (c == q2)
                            goto y_next;
                        k = c > q2 ? c - q2 : q2 - c;
                        m = ftold(xi) & 63;
                        Qf = (float)((double)m * (double)st->tan_[k]);
                        hp->dist = (float)((double)Qf / (1.0 / (double)st->isin[k]) + dy);
                        r = c > q2 ? o->w - ftold(Qf) : ftold(Qf);
                        break;
                    default:
                        break;
                    }
                    if (!obj_column(o, &r))
                        goto y_next;
                    hp->off += r;
                    hp->h = o->h;
                    hp->trans = o->trans;
                    hp->key = o->key;
                    goto y_add;
                }
            y_flat:
                hp->dist = (float)dy;
                hp->base = NULL;
                hp->h = 64;
            y_add:
                hp++;
                nh++;
            y_next:
                yline += ystep;
                xi += (double)ysf;
            }
            if (nh >= 5)
                break;
        }
        /* the hits, farthest first [0x10009800] */
        int32_t x = st->vl + col;
        for (int j = nh - 1; j >= 0; j--) {
            const Hit *h = &st->hits[j];
            if (h->dist < 0.0f)
                continue;
            double hd = (double)st->costab[col] / (double)h->dist;
            int32_t hpx = ftold(hd);
            if (h->base) {
                double s = (double)st->vh20 / hd * (double)0.25f;
                int32_t cnt = ftold((double)h->h / s);
                uint32_t step = (uint32_t)ftold(s * (double)256.0f);
                if (cnt == 0)
                    continue;
                uint32_t e2 = (uint32_t)hpx >> 1, cntu = (uint32_t)cnt;
                int64_t toff = 0;
                if (e2 > (uint32_t)st->half_h) {
                    uint32_t d = e2 - (uint32_t)st->half_h;
                    if (cntu <= d)
                        continue;
                    cntu -= d;
                    toff = (int64_t)((((d << 8) * step) >> 16) << 6);
                    e2 = (uint32_t)st->half_h;
                }
                uint32_t lim = (uint32_t)st->half_h + e2;
                uint32_t rows = cntu > lim ? lim : cntu;
                int32_t y = horizon + (int32_t)e2 - (int32_t)rows;
                Hit hh = *h;
                hh.off += toff;
                uint8_t key = (uint8_t)h->key;
                for (uint32_t i = rows << 8; i != 0; i -= 0x100, y++) {
                    uint8_t p = texel(&hh, (((i * step) >> 16) << 6));
                    if (y >= 0 && y < FRAME_H && (!h->trans || p != key))
                        frame[(size_t)y * FRAME_W + x] = p;
                }
            } else {
                /* a flat cell: one colour [0x10009b04] */
                int32_t hh = hpx > st->vh20 ? st->vh20 : hpx;
                int32_t half = hh >> 1;
                if (half >= st->half_h)
                    half = st->half_h - 1;
                if (hh <= 0)
                    continue;
                uint32_t k2 = (uint32_t)hh + 1;
                if (k2 > (uint32_t)half * 2)
                    k2 = (uint32_t)half * 2 + 1;
                for (int32_t y = horizon + half; k2; k2--, y--)
                    if (y >= 0 && y < FRAME_H)
                        frame[(size_t)y * FRAME_W + x] = w->flat;
            }
        }
        if (++c >= n)
            c = 0;
    }
}

/* ------------------------------------------------------------------ movement ----------------- */

static void fire(Engine *e, Comp *c, const char *ev, const int32_t *a, int n) { engine_fire(e, c, ev, a, n); }
static void fire1(Engine *e, Comp *c, const char *ev, int32_t a) { fire(e, c, ev, &a, 1); }

/* Can the viewer enter the cell [0x10007c90]? A HotPoint cell (0xff) is free and latches a
 * HotPoint at the first contact. */
static int blocked(VrState *st, int32_t row, int32_t col)
{
    const World *w = st->w;
    int v = map_at(w, row, col);
    if (v == 0) {
        st->hot_latch = 0;
        return 0;
    }
    if (v == 0xff) {
        if (!st->hot_latch) {
            st->hot_x = col;
            st->hot_pending = 1;
            st->hot_latch = 1;
            st->hot_y = row;
        }
        return 0;
    }
    st->hot_latch = 0;
    if (v < 100)
        return v - 1 >= w->ncell ? 1 : w->cell[v - 1].pass == 0;
    if (v < 200)
        return v - 100 >= w->nstat ? 1 : w->stat[v - 100].pass == 0;
    if (v < 0xfe)
        return v - 200 >= w->ndyn ? 1 : w->dyn[v - 200].pass == 0;
    return 1;
}

/* One step of 16 units along the middle column [0x10007db0]; walls keep the viewer 20 units
 * away. The direction uses 6.28 per circle (the view uses 2 pi). */
static void step(Engine *e, Comp *c, VrState *st, int fwd)
{
    int32_t ai = (st->half_w + st->angle) % st->n;
    double a = (double)ai * 6.28 / (double)st->n;
    double co = (double)cosl((long double)a) * (fwd ? 16.0 : -16.0);
    float sy = (float)((double)sinl((long double)a) * (fwd ? 16.0 : -16.0));
    int32_t nx = ftold((double)st->px + co);
    st->px = nx;
    int32_t ny = ftold((double)st->py + (double)sy);
    st->py = ny;
    int32_t cx = nx / 64, cy = ny / 64, mx = nx % 64, my = ny % 64;
    int hits = 0;
    int32_t hx = 0, hy = 0;
    if (co > 0.0) {
        if ((cx >= st->w->mw - 1 || blocked(st, cy, cx + 1)) && mx > 44) {
            hits = 1;
            hx = cx + 1;
            hy = cy;
            st->px += 44 - mx;
        }
    } else if ((cx == 0 || blocked(st, cy, cx - 1)) && mx < 20) {
        hits = 1;
        hx = cx - 1;
        hy = cy;
        st->px += 20 - mx;
    }
    if (sy > 0.0f) {
        if ((cy >= st->w->mh - 1 || blocked(st, cy + 1, cx)) && my > 44) {
            hits++;
            hx = cx;
            hy = cy + 1;
            st->py += 44 - my;
        }
    } else if ((cy == 0 || blocked(st, cy - 1, cx)) && my < 20) {
        hits++;
        hx = cx;
        hy = cy - 1;
        st->py += 20 - my;
    }
    if (!hits)
        st->crash_latch = 0;
    else if (!st->crash_latch) {
        int32_t a3[3] = {st->open, hx, hy};
        fire(e, c, "Crash", a3, 3);
        st->crash_latch = 1;
    }
}

/* ------------------------------------------------------------------ host interface ----------- */

static void close_world(VrState *st) /* Close [0x100113b0] */
{
    st->open = -1;
    st->drawing = 0;
    st->moving = st->turning = 0;
}

static void open_world(Engine *e, Comp *c, int32_t i) /* Open [0x100110d0] */
{
    VrState *st = c->st;
    const BdfWorld *b = NULL;
    int32_t k = 0;
    for (size_t j = 0; j < c->src->nworlds; j++)
        if (c->src->worlds[j].comp == c->index && k++ == i)
            b = &c->src->worlds[j];
    if (!b)
        return;
    if (st->wi != i) {
        World *w = parse_world(b->stream, b->stream_len);
        if (!w) {
            engine_log(e, "%s: bad world %d", c->bc->name, i);
            return;
        }
        free_world(st->w);
        st->w = w;
        st->wi = i;
    }
    const World *w = st->w;
    st->open = i;
    st->live = 1;
    st->drawing = 1;
    st->vl = w->vl;
    st->vt = w->vt;
    st->vb = w->vt + w->vh;
    st->vr = w->vl + w->vw;
    st->vh = st->vb - st->vt;
    st->half_h = st->vh / 2;
    st->vw = st->vr - st->vl;
    st->half_w = st->vw / 2;
    st->px = w->px0;
    st->py = w->py0;
    st->angle = w->ang0;
    if (make_tables(st) != 0) {
        st->drawing = 0;
        return;
    }
}

static void vr_activate(Engine *e, Comp *c) /* [0x1000f770] with 1: Close */
{
    (void)e;
    close_world(c->st);
}

static void vr_depth_range(const Comp *c, int *lo, int *hi) /* [0x1000f3e0] */
{
    const VrState *st = c->st;
    if (!st->live || !st->w) {
        *lo = *hi = -1;
        return;
    }
    int a = st->w->depth, b = st->w->map_depth;
    *lo = a < b ? a : b;
    *hi = a > b ? a : b;
}

static void vr_draw(Engine *e, Comp *c, uint8_t *frame, int level) /* [0x1000f4a0] */
{
    (void)e;
    VrState *st = c->st;
    if (st->live && st->w && st->drawing && st->tan_ && st->w->depth == level)
        render(st, frame);
}

static void vr_tick(Engine *e, Comp *c, uint32_t now) /* [0x1000f240] */
{
    VrState *st = c->st;
    if (!st->live || !st->w || now < st->next)
        return;
    st->next = now + 100;
    World *w = st->w;
    for (int32_t i = 0; i < w->ndyn; i++)
        if (++w->dyn[i].frame >= w->dyn[i].nframes)
            w->dyn[i].frame = 0;
    if (st->turning && st->drawing) {
        st->angle += st->right ? st->speed : -st->speed;
        if (st->angle < 0)
            st->angle += st->n;
        st->angle %= st->n;
    }
    if (st->moving && st->drawing)
        step(e, c, st, st->fwd);
    if (st->hot_pending) {
        int32_t a3[3] = {st->open, st->hot_x, st->hot_y};
        st->hot_pending = 0;
        fire(e, c, "HotPoint", a3, 3);
    }
}

static int active(const VrState *st, int level)
{
    return st->open >= 0 && st->live && st->w && st->drawing && level == st->w->depth && st->w->enabled;
}

static int in_view(const VrState *st, int x, int y)
{
    return x >= st->vl && x < st->vr && y >= st->vt && y < st->vb;
}

static void stop_turn(Engine *e, Comp *c, VrState *st)
{
    if (st->turning) {
        st->turning = 0;
        fire1(e, c, "Rotate", 0);
    }
}

static void stop_move(Engine *e, Comp *c, VrState *st)
{
    if (st->moving) {
        st->moving = 0;
        fire1(e, c, "Move", 0);
    }
}

/* Edge zones of an eighth of the view: fast, slow, slowest turning [0x10010d20]. */
static int vr_mouse_move(Engine *e, Comp *c, int x, int y, int level)
{
    VrState *st = c->st;
    if (!active(st, level))
        return 0;
    if (!in_view(st, x, y)) {
        stop_turn(e, c, st);
        return 0;
    }
    int32_t z = st->vw / 8;
    st->right = 0;
    if (x < st->vl + z)
        st->speed = st->half_w / 4;
    else if (x < st->vl + z * 2)
        st->speed = st->half_w / 20;
    else if (x < st->vl + z * 3)
        st->speed = 1;
    else if (x > st->vr - z) {
        st->right = 1;
        st->speed = st->half_w / 4;
    } else if (x > st->vr - z * 2) {
        st->right = 1;
        st->speed = st->half_w / 20;
    } else if (x > st->vr - z * 3) {
        st->right = 1;
        st->speed = 1;
    } else
        st->speed = 0;
    if (st->speed == 0)
        stop_turn(e, c, st);
    else if (!st->turning) {
        st->turning = 1;
        fire1(e, c, "Rotate", st->right + 1);
    }
    return 0;
}

static int vr_button_down(Engine *e, Comp *c, int x, int y, int level) /* [0x10010b30] */
{
    VrState *st = c->st;
    if (!active(st, level) || !in_view(st, x, y))
        return 0;
    st->fwd = 1;
    fire1(e, c, "Move", 1);
    st->moving = 1;
    return 1;
}

static void vr_button_up(Engine *e, Comp *c, int x, int y) /* [0x10010bb0] */
{
    (void)x;
    (void)y;
    VrState *st = c->st;
    if (st->live && st->w && st->w->enabled)
        stop_move(e, c, st);
}

static void go(Engine *e, Comp *c, VrState *st, int fwd) /* Go, Back [0x10011410, 0x10011450] */
{
    if (st->live && !st->moving) {
        st->fwd = fwd;
        st->moving = 1;
        fire1(e, c, "Move", fwd ? 1 : 2);
    }
}

static void turn(Engine *e, Comp *c, VrState *st, int right) /* left, right [0x10011490] */
{
    if (st->live && !st->turning) {
        st->speed = st->half_w / 10;
        st->right = right;
        st->turning = 1;
        fire1(e, c, "Rotate", right + 1);
    }
}

static int vr_key_down(Engine *e, Comp *c, uint32_t key, int level) /* [0x10010bf0] */
{
    VrState *st = c->st;
    if (st->open < 0 || !st->live || !st->w || level != st->w->depth)
        return 0;
    switch (key) {
    case 0x25: turn(e, c, st, 0); return 1;
    case 0x26: go(e, c, st, 1); return 1;
    case 0x27: turn(e, c, st, 1); return 1;
    case 0x28: go(e, c, st, 0); return 1;
    default: return 0;
    }
}

static void vr_key_up(Engine *e, Comp *c, uint32_t key) /* [0x10010cb0] */
{
    VrState *st = c->st;
    if (key == 0x25 || key == 0x27)
        stop_turn(e, c, st);
    else if (key == 0x26 || key == 0x28)
        stop_move(e, c, st);
}

static int vr_hit_rect(Engine *e, Comp *c, const int32_t r[4], int depth) /* [0x1000f040] */
{
    (void)e;
    VrState *st = c->st;
    if (!st->live || !st->w || (depth >= 0 && depth != st->w->depth))
        return 0;
    const World *w = st->w;
    return r[0] < w->vl + w->vw && w->vl < r[2] && r[1] < w->vt + w->vh && w->vt < r[3];
}

static int vr_call(Engine *e, Comp *c, const char *m, Value *a, int n)
{
    VrState *st = c->st;
    if (strcmp(m, "Open") == 0) {
        open_world(e, c, n > 0 ? value_int(&a[0]) : -1);
        return 1;
    }
    if (strcmp(m, "Close") == 0) {
        if (st->live)
            close_world(st);
        return 1;
    }
    if (strcmp(m, "Go") == 0 || strcmp(m, "Back") == 0) {
        go(e, c, st, m[0] == 'G');
        return 1;
    }
    if (strcmp(m, "left") == 0 || strcmp(m, "right") == 0) {
        turn(e, c, st, m[0] == 'r');
        return 1;
    }
    if (strcmp(m, "Stop") == 0) { /* [0x10011550] */
        if (st->live) {
            stop_move(e, c, st);
            stop_turn(e, c, st);
        }
        return 1;
    }
    if (strcmp(m, "MoveToPosition") == 0) { /* [0x10011610] */
        int32_t x = n > 0 ? value_int(&a[0]) : -1, y = n > 1 ? value_int(&a[1]) : -1;
        int32_t deg = n > 2 ? value_int(&a[2]) : -1;
        if (st->live && st->w && st->tan_ && x >= 0 && x < st->w->mw && y >= 0 && y < st->w->mh && deg >= 0 &&
            deg <= 360) {
            st->px = x * 64 + 32;
            st->py = y * 64 + 32;
            st->angle = ftold((double)st->n * (double)(1.0f / 360.0f) * (double)deg);
        }
        return 1;
    }
    return 0; /* SetSignalPoint, ShowWorldMap, HideWorldMap: the world map is unused on the disc */
}

static void vr_free(Comp *c)
{
    VrState *st = c->st;
    if (!st)
        return;
    free_tables(st);
    free_world(st->w);
    free(st);
    c->st = NULL;
}

const CompOps vr_ops = {vr_activate,    vr_depth_range, vr_draw, vr_tick,     vr_mouse_move, NULL,
                        vr_button_down, vr_button_up,   NULL,    vr_hit_rect, vr_call,       vr_free,
                        vr_key_down,    vr_key_up};

int vr_create(Comp *c)
{
    VrState *st = calloc(1, sizeof *st);
    if (!st)
        return -1;
    c->st = st;
    c->ops = &vr_ops;
    st->wi = -1;
    st->open = -1;
    return 0;
}

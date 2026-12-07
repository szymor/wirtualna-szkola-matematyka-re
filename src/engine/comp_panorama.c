/* SPDX-License-Identifier: GPL-3.0-or-later
 * Panorama (docs/components.md §Panorama). Addresses are in Panorama.dll; host interface table
 * 0x1000b2a0 (+0x20 depth range 0x100037db, +0x24 draw 0x10003846, +0x3c activate 0x100039c4,
 * +0x48 button down 0x10003d88, +0x4c button up 0x10003dcc, +0x54 mouse move 0x10003e51, +0x58
 * leave 0x10004006, +0x64 key down 0x10003def, +0x68 key up 0x10003e2e, +0x6c hit rectangle
 * 0x100037cf, +0x74 tick 0x10003f40), script methods 0x1000b274 (OpenPanorama 0x100042bf,
 * ClosePanorama 0x1000441d, RemoveSprite 0x10004460, StartSpriteAnimation 0x10004536, ResetSprite
 * 0x10004679, Enable 0x1000475d, Disable 0x1000477b, SetHorAngle 0x10004578, SetVertOffset
 * 0x100045d3, SetZoom 0x10004633).
 *
 * The view of the open panorama is a renderer object at host +0x104 (fields cited as "r+x").
 * Panorama record (0x224 bytes): +0x00 image, +0x04/+0x08 width, height, +0x0c rectangle,
 * +0x1c depth, +0x20 sprite frame period (ms), +0x24 curvature radius, +0x28 curved, +0x2c
 * zoomable, +0x30 name, +0x3c/+0x40 zoom limits (float), +0x44 a sprite click ends the button
 * down, +0x84 mouse mode (0 edge zones, 1 drag, 2 no zoom), +0x150 sprites, +0x21c spots.
 * Sprite record (0x78 bytes): +0x00 rectangle on the screen (computed), +0x10 frames, +0x14
 * transparent, +0x18 key, +0x1c plays once, +0x20 strip width, +0x24 strip stride, +0x28/+0x2c
 * frame size, +0x30 frame, +0x34/+0x38 position in the image, +0x3c initially visible, +0x4c
 * visible, +0x50 strip, +0x54 the image under the sprite, +0x58 animating, +0x5c takes the
 * mouse. Sprites are drawn into the panorama image itself. */
#include "engine/comp.h"

#include <stdlib.h>
#include <string.h>

static int32_t ri32(const uint8_t *p) { return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); }
static float rf32(const uint8_t *p)
{
    uint32_t u = (uint32_t)ri32(p);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

/* MSVC _ftol (truncation) of an x87 value held at double precision. */
static int32_t ftold(double d)
{
    if (!(d > -2147483649.0 && d < 2147483648.0))
        return INT32_MIN;
    return (int32_t)d;
}

/* The motion of the view advances once per pass of the original's message loop; the port steps
 * it at a fixed rate (docs/components.md §Panorama, deviation). */
#define PANO_STEP_MS 30

typedef struct {
    int32_t r[4];             /* +0x00 on the screen */
    int32_t frames, trans, key, once, stripw, fw, fh;
    int32_t frame;            /* +0x30 */
    int32_t x, y;             /* +0x34, +0x38 */
    int vis0, vis, anim, mouse;
    const uint8_t *strip;
    uint32_t strip_len;
    uint8_t *bg;              /* +0x54 */
} PSprite;

typedef struct {
    const uint8_t *rec;
    uint8_t *img;             /* a copy: sprites are drawn into it */
    int32_t w, h;             /* +0x04, +0x08 */
    int32_t rect[4];          /* +0x0c, aligned when opened */
    int32_t depth, period, radius, curved, zoomable, click_ends, mode;
    float zmax, zmin;
    PSprite *spr;
    int nspr;
} Pano;

typedef struct {
    Pano *p;
    int n;
    int cur;                  /* host +0x1bc */
    int enabled;              /* host +0x34 */
    int running;              /* host +0x2c = r+0x94: 1 after Activate(1) */
    /* renderer */
    float prev_zoom;          /* r+0x14 */
    int32_t *table;           /* r+0x18: horizontal step per row (13-bit fraction) */
    int32_t vx, vy, vw, vh;   /* r+0x1c..+0x28 */
    float vel_h, vel_v;       /* r+0x34, r+0x38 */
    float tgt_h, tgt_v;       /* r+0x3c, r+0x40 */
    float zspeed;             /* r+0x44 */
    float ax, ay, aix, aiy;   /* r+0x48..+0x54 zoom anchor (screen, image) */
    int key_h, key_v, key_z;  /* r+0x58..+0x60 */
    int32_t dx0, dy0;         /* r+0x70, r+0x74 drag start */
    float dh0, dv0;           /* r+0x78, r+0x7c */
    int hstate, vstate, zstate; /* r+0x84, r+0x88, r+0x8c */
    uint32_t next_anim;       /* r+0x90 */
    int hovered;              /* r+0xa0 */
    int32_t ih2, iw;          /* r+0xa4 image height - 2, r+0xa8 width */
    float hpos, vpos, zoom;   /* r+0xac, r+0xb0, r+0xb4 */
    uint64_t step_at;
} PanoState;

static Pano *cur(PanoState *st) { return st->cur >= 0 && st->cur < st->n ? &st->p[st->cur] : NULL; }

/* 8-bit blit, rows bottom-up [0x10009120]: destination (dw x dh, rows of (dw + 3) & ~3 bytes)
 * clipped, source (sw x sh) not; key < 0x100 is transparent. */
static void pblit(uint8_t *dst, size_t dlen, int32_t dw, int32_t dh, int32_t x, int32_t y, const uint8_t *src,
                  size_t slen, int32_t sw, int32_t sh, int32_t sx, int32_t sy, int32_t w, int32_t h, uint32_t key)
{
    int32_t l = x > 0 ? x : 0, t = y > 0 ? y : 0;
    int32_t r = x + w < dw ? x + w : dw, b = y + h < dh ? y + h : dh;
    if (l >= r || t >= b || !dst || !src)
        return;
    uint32_t ds = (((uint32_t)(uint16_t)dw) + 3) & ~3u, ss = (((uint32_t)(uint16_t)sw) + 3) & ~3u;
    for (int32_t yy = t; yy < b; yy++) {
        int64_t drow = (int64_t)(dh - yy - 1) * ds, srow = (int64_t)(sh + y - sy - yy - 1) * ss;
        for (int32_t xx = l; xx < r; xx++) {
            int64_t so = srow + xx - x + sx, d = drow + xx;
            if (so < 0 || (uint64_t)so >= slen || d < 0 || (uint64_t)d >= dlen)
                continue;
            uint8_t v = src[so];
            if (key < 0x100 && v == (uint8_t)key)
                continue;
            dst[d] = v;
        }
    }
}

static size_t img_len(const Pano *p) { return (size_t)p->w * (size_t)p->h; }

/* The renderer's view of the image [r+0x00 rectangle (0, 0, w, h - 2), r+0x10 = image + w]: one
 * row lower in memory than the whole image the host uses (the sprites' draw and restore in the
 * tick land one row away from where Open saved them, as in the original). */
static void blit_r(PanoState *st, Pano *p, int32_t x, int32_t y, const uint8_t *src, size_t slen, int32_t sw,
                   int32_t sh, int32_t sx, int32_t w, int32_t h, uint32_t key)
{
    (void)st;
    if (p->h < 2)
        return;
    pblit(p->img + p->w, img_len(p) - (size_t)p->w, p->w, p->h - 2, x, y, src, slen, sw, sh, sx, 0, w, h, key);
}

static void sprite_restore(PanoState *st, Pano *p, PSprite *s) /* [0x10002498] */
{
    if (s->bg)
        blit_r(st, p, s->x, s->y, s->bg, (size_t)((s->fw + 3) & ~3) * (size_t)s->fh, s->fw, s->fh, 0, s->fw, s->fh, 1000);
}

static void sprite_frame(PanoState *st, Pano *p, PSprite *s) /* [0x100024fc] */
{
    if (s->vis)
        blit_r(st, p, s->x, s->y, s->strip, s->strip_len, s->stripw, s->fh, s->frame * s->fw, s->fw, s->fh,
               s->trans ? (uint32_t)s->key : 1000);
}

static void fire1(Engine *e, Comp *c, const char *ev, int32_t a)
{
    engine_fire(e, c, ev, &a, 1);
}
static void fire2(Engine *e, Comp *c, const char *ev, int32_t a, int32_t b)
{
    int32_t v[2] = {a, b};
    engine_fire(e, c, ev, v, 2);
}

/* Zoom, limits and the row table [0x100011ec]. */
static void set_zoom(Engine *e, Comp *c, float z)
{
    PanoState *st = c->st;
    Pano *p = cur(st);
    if (!p || !st->table)
        return;
    if (!p->zoomable || !st->running)
        z = 1.0f;
    else {
        if (z > p->zmax)
            z = p->zmax;
        if (z < p->zmin)
            z = p->zmin;
    }
    st->zoom = z;
    float fw = (float)st->vw;
    if ((double)fw * st->zoom < 20.0)
        st->zoom = (float)(20.0 / fw);
    if ((double)st->vh * st->zoom < 20.0)
        st->zoom = (float)(20.0 / (double)st->vh);
    int first = 1;
    for (;;) {
        if (st->vpos < 0.0f) {
            st->vpos = 0.0f;
            st->vel_v = 0.0f;
            if (st->vstate) {
                engine_fire(e, c, "VertMoveEnd", NULL, 0);
                st->vstate = 0;
            }
        }
        double W = (double)st->iw;
        if (!(W > st->hpos))
            st->hpos = (float)(st->hpos - W);
        if (st->hpos < 0.0f)
            st->hpos = (float)(W + st->hpos);
        double hz = (double)st->vh * st->zoom;
        float A = (float)st->ih2;
        if (hz + st->vpos > A) {
            st->vel_v = 0.0f;
            st->vpos = (float)(A - hz);
            if (st->vpos < 0.0f) {
                st->vpos = 0.0f;
                st->zoom = (float)((double)A / (double)st->vh);
            }
            if (st->vstate) {
                engine_fire(e, c, "VertMoveEnd", NULL, 0);
                st->vstate = 0;
            }
        }
        if ((st->ax == 0.0f && st->ay == 0.0f) || !first)
            break;
        first = 0;
        st->hpos = (float)(st->aix - (double)st->ax * st->zoom);
        st->vpos = (float)(st->aiy - (double)st->ay * st->zoom);
    }
    if (!cur(st) || !st->table)
        return;
    int curved = p->curved && st->running;
    if (st->prev_zoom != st->zoom || p->curved) {
        double c0 = (double)(st->ih2 >> 1) - ((double)(st->vh >> 1) * st->zoom + st->vpos);
        double k = c0 / (double)p->radius;
        double acc = 0.0, W = (double)st->vw / st->zoom;
        for (int32_t i = 0; i < st->vh; i++) {
            if (curved) {
                st->table[i] = ftold(((double)st->vw - (acc + acc)) / W * 8192.0);
                acc = acc + k;
            } else {
                st->table[i] = ftold((double)st->zoom * 8192.0);
            }
        }
        st->prev_zoom = st->zoom;
    }
    /* sprite rectangles on the screen */
    double cc = (double)st->ih2 - ((double)st->vh * st->zoom + st->vpos);
    for (int i = 0; i < p->nspr; i++) {
        PSprite *s = &p->spr[i];
        if (curved) {
            int32_t half = st->vw / 2;
            double centre = (double)half * st->zoom + st->hpos;
            int32_t xr = s->x + s->fw, rr[2], per[2];
            float s1 = 0.0f;
            double sv[2];
            for (int k2 = 0; k2 < 2; k2++) {
                int32_t yy = k2 ? s->y + s->fh : s->y;
                int32_t row = ftold((double)st->vh - ((double)yy - cc) / st->zoom);
                if (row < 0)
                    row = 0;
                else if (row >= st->vh)
                    row = st->vh - 1;
                double sc = (double)st->table[row] * (1.0 / 8192.0);
                if (!k2)
                    s1 = (float)sc;
                sv[k2] = sc;
                per[k2] = ftold((double)(float)st->iw / sc);
                int32_t L = ftold(centre - sc * half);
                int32_t q = ftold((double)(xr - L) / sc);
                int32_t m = per[k2] ? q % per[k2] : 0;
                if (m < 0)
                    m += per[k2];
                rr[k2] = m;
            }
            s->r[2] = st->vx + (rr[0] > rr[1] ? rr[0] : rr[1]);
            if (rr[0] < rr[1])
                s->r[0] = rr[0] - ftold((double)s->fw / s1) + st->vx;
            else
                s->r[0] = rr[1] - ftold((double)s->fw / sv[1]) + st->vx;
        } else {
            int32_t a = ftold(((double)st->iw - ((double)st->hpos - (double)(s->x + s->fw))) / st->zoom);
            int32_t b = ftold((double)st->iw / st->zoom);
            s->r[2] = (b ? a % b : 0) + st->vx;
            s->r[0] = s->r[2] - ftold((double)s->fw / st->zoom);
        }
        s->r[1] = ftold(((double)s->y - cc) / st->zoom) + st->vy;
        s->r[3] = ftold(((double)(s->y + s->fh) - cc) / st->zoom) + st->vy;
    }
}

/* Saves the image under every sprite [0x1000402d]: whole-image coordinates. */
static void save_bgs(Pano *p)
{
    if (!p->nspr)
        return;
    for (int i = 0; i < p->nspr; i++) {
        PSprite *s = &p->spr[i];
        free(s->bg);
        size_t ss = (size_t)((s->fw + 3) & ~3), len = ss * (size_t)s->fh;
        s->bg = calloc(len ? len : 1, 1);
        if (!s->bg)
            continue;
        int32_t l = s->x > 0 ? s->x : 0, t = s->y > 0 ? s->y : 0;
        int32_t r = s->x + s->fw < p->w ? s->x + s->fw : p->w, b = s->y + s->fh < p->h ? s->y + s->fh : p->h;
        if (l < r && t < b)
            pblit(s->bg, len, s->fw, s->fh, l - s->x, t - s->y, p->img, img_len(p), p->w, p->h, l, t, r - l, b - t, 1000);
    }
}

/* Puts the saved images back and frees them [0x1000418b]. */
static void restore_bgs(Pano *p)
{
    for (int i = 0; i < p->nspr; i++) {
        PSprite *s = &p->spr[i];
        if (!s->bg)
            continue;
        int32_t l = s->x > 0 ? s->x : 0, t = s->y > 0 ? s->y : 0;
        int32_t r = s->x + s->fw < p->w ? s->x + s->fw : p->w, b = s->y + s->fh < p->h ? s->y + s->fh : p->h;
        if (l < r && t < b)
            pblit(p->img, img_len(p), p->w, p->h, l, t, s->bg, (size_t)((s->fw + 3) & ~3) * (size_t)s->fh, s->fw,
                  s->fh, l - s->x, t - s->y, r - l, b - t, 1000);
        free(s->bg);
        s->bg = NULL;
    }
}

static void close_pano(PanoState *st, int i) /* [0x1000441d] */
{
    if (i < 0 || i >= st->n)
        return;
    restore_bgs(&st->p[i]);
    free(st->table);
    st->table = NULL;
    st->cur = -1;
    st->enabled = 0;
}

static void open_pano(Engine *e, Comp *c, int i) /* [0x100042bf] */
{
    PanoState *st = c->st;
    if (i < 0 || i >= st->n)
        return;
    close_pano(st, st->cur);
    st->cur = i;
    Pano *p = &st->p[i];
    /* [0x100010d6] */
    st->iw = p->w;
    st->ih2 = p->h - 2;
    int32_t l = p->rect[0] > 0 ? p->rect[0] : 0, t = p->rect[1] > 0 ? p->rect[1] : 0;
    int32_t r = p->rect[2] < FRAME_W ? p->rect[2] : FRAME_W, b = p->rect[3] < FRAME_H ? p->rect[3] : FRAME_H;
    if (l >= r || t >= b)
        l = t = r = b = 0;
    l &= ~7;
    int32_t w = (r - l) & ~15;
    st->vx = l;
    st->vy = t;
    st->vw = w;
    st->vh = b - t;
    p->rect[0] = l;
    p->rect[1] = t;
    p->rect[2] = l + w;
    p->rect[3] = b;
    st->table = calloc(st->vh > 0 ? (size_t)st->vh : 1, sizeof *st->table);
    st->vel_h = st->vel_v = st->tgt_h = st->tgt_v = st->zspeed = 0.0f;
    st->ax = st->ay = 0.0f;
    st->hpos = st->vpos = 0.0f;
    st->prev_zoom = st->zoom - 1.0f;
    set_zoom(e, c, 1.0f);
    /* [0x10001787] */
    st->prev_zoom = st->zoom - 1.0f;
    set_zoom(e, c, st->zoom);
    if (st->cur != i)
        return;
    save_bgs(p);
    for (int k = 0; k < p->nspr; k++) {
        PSprite *s = &p->spr[k];
        s->frame = 0;
        s->vis = s->vis0;
        s->anim = s->once == 0;
        if (s->vis)
            pblit(p->img, img_len(p), p->w, p->h, s->x, s->y, s->strip, s->strip_len, s->stripw, s->fh, 0, 0, s->fw,
                  s->fh, s->trans ? (uint32_t)s->key : 1000);
    }
    st->enabled = 1;
}

static void pn_activate(Engine *e, Comp *c) /* [0x100039c4] with 1 */
{
    (void)e;
    PanoState *st = c->st;
    st->running = 1;
    close_pano(st, st->cur);
}

static void pn_depth_range(const Comp *c, int *lo, int *hi) /* [0x100037db] */
{
    PanoState *st = c->st;
    Pano *p = cur(st);
    if (!p) {
        *lo = 100000;
        *hi = 0;
    } else
        *lo = *hi = p->depth;
}

/* The view [0x1000289c]: each row of the view samples one image row with its own horizontal
 * step, from the centre column outwards (13-bit fractions). */
static void pn_draw(Engine *e, Comp *c, uint8_t *frame, int level)
{
    (void)e;
    PanoState *st = c->st;
    Pano *p = cur(st);
    if (!p || p->depth != level || !st->table || st->vw <= 0 || st->vh <= 0)
        return;
    const uint8_t *img = p->img;
    int64_t ilen = (int64_t)img_len(p);
    uint32_t vstep = (uint32_t)ftold((double)st->zoom * 8192.0);
    int32_t rowoff = ftold(st->vpos);
    int32_t half = st->vw >> 1;
    int32_t colc = ftold((double)half * st->zoom + st->hpos);
    for (int32_t rr = 0; rr < st->vh; rr++) {
        int32_t y = st->vy + rr;
        if (y < 0 || y >= FRAME_H)
            continue;
        uint32_t idx = (uint32_t)(st->vh - 1 - rr);
        uint32_t s = (uint32_t)st->table[idx];
        int64_t base = (int64_t)st->iw + (int64_t)(((idx * vstep) >> 13) + (uint32_t)rowoff) * st->iw + colc;
        uint8_t *dst = frame + (size_t)y * FRAME_W + st->vx;
        for (int32_t j = 0; j < half; j++) {
            int64_t o = base + (int64_t)(((uint32_t)(j + 1) * s) >> 13);
            if (st->vx + half + j < FRAME_W)
                dst[half + j] = o >= 0 && o < ilen ? img[o] : 0;
            int64_t o2 = base - 1 - (int64_t)(((uint32_t)j * s) >> 13);
            if (st->vx + half - 1 - j >= 0 && st->vx + half - 1 - j < FRAME_W)
                dst[half - 1 - j] = o2 >= 0 && o2 < ilen ? img[o2] : 0;
        }
    }
}

/* One pass of the motion [0x10002575]; 1 if the view changed. */
static int motion(Engine *e, Comp *c, uint32_t now)
{
    PanoState *st = c->st;
    Pano *p = cur(st);
    int changed = 0;
    if (st->tgt_h != st->vel_h) {
        if (st->tgt_h <= st->vel_h) {
            if (st->tgt_h < st->vel_h) {
                st->vel_h = (float)(st->vel_h - 2.0);
                if (st->vel_h < st->tgt_h)
                    st->vel_h = st->tgt_h;
            }
        } else {
            st->vel_h = (float)(st->vel_h + 2.0);
            if (st->tgt_h < st->vel_h)
                st->vel_h = st->tgt_h;
        }
    }
    if (st->tgt_v != st->vel_v) {
        if (st->tgt_v <= st->vel_v) {
            if (st->tgt_v < st->vel_v) {
                st->vel_v = (float)(st->vel_v - 2.0);
                if (st->vel_v < st->tgt_v)
                    st->vel_v = st->tgt_v;
            }
        } else {
            st->vel_v = (float)(st->vel_v + 2.0);
            if (st->tgt_v < st->vel_v)
                st->vel_v = st->tgt_v;
        }
    }
    if (st->vel_v != 0.0f || st->vel_h != 0.0f || st->zspeed != 0.0f) {
        if (st->vel_h != 0.0f)
            st->hpos = (float)((double)st->zoom * st->vel_h + st->hpos);
        if (st->vel_v != 0.0f)
            st->vpos = (float)((double)st->zoom * st->vel_v + st->vpos);
        if (st->zspeed != 0.0f)
            st->zoom = (float)(((double)st->zspeed + 1.0) * st->zoom);
        set_zoom(e, c, st->zoom);
        changed = 1;
    }
    p = cur(st);
    if (!p || !p->nspr || !(st->next_anim < now))
        return changed;
    int32_t pr[4] = {p->rect[0], p->rect[1], p->rect[2], p->rect[3]};
    for (int i = 0; i < p->nspr; i++) {
        PSprite *s = &p->spr[i];
        if (s->frames > 1 && s->bg && s->vis && s->r[0] < pr[2] && pr[0] < s->r[2] && s->r[1] < pr[3] && pr[1] < s->r[3]) {
            sprite_restore(st, p, s);
            changed = 1;
        }
    }
    for (int i = 0; i < p->nspr; i++) {
        PSprite *s = &p->spr[i];
        if (!(s->frames > 1 && s->bg && s->vis && s->r[0] < pr[2] && pr[0] < s->r[2] && s->r[1] < pr[3] && pr[1] < s->r[3]))
            continue;
        sprite_frame(st, p, s);
        if (s->anim) {
            s->frame++;
            if (s->frame >= s->frames) {
                if (!s->once)
                    s->frame = 0;
                else {
                    s->anim = 0;
                    s->frame--;
                    if (st->running) {
                        fire2(e, c, "SpriteEndAnimation", st->cur, i);
                        if (st->cur < 0)
                            return 1;
                    }
                }
            }
        }
        changed = 1;
    }
    st->next_anim = (uint32_t)p->period + now;
    return changed;
}

static void pn_tick(Engine *e, Comp *c, uint32_t now) /* [0x10003f40] */
{
    PanoState *st = c->st;
    uint64_t t = engine_now(e);
    if (!st->enabled || st->cur < 0) {
        st->step_at = t;
        return;
    }
    if (st->step_at > t || t - st->step_at > 1000)
        st->step_at = t;
    while (st->enabled && st->cur >= 0 && st->step_at + PANO_STEP_MS <= t) {
        st->step_at += PANO_STEP_MS;
        motion(e, c, now);
    }
}

static int in_view(const PanoState *st, int x, int y)
{
    return x >= st->vx && x < st->vx + st->vw && y >= st->vy && y < st->vy + st->vh;
}

/* [0x100017af] */
static int pn_button_down(Engine *e, Comp *c, int x, int y, int level)
{
    PanoState *st = c->st;
    Pano *p = cur(st);
    if (!st->enabled || !p || p->depth != level)
        return 0;
    if (st->table && !(in_view(st, x, y) && p->zoomable))
        return 1;
    if (st->running) {
        fire1(e, c, "ClickOnPanorama", st->cur);
        if (st->cur < 0)
            return 1;
    }
    p = cur(st);
    for (int i = p->nspr - 1; i >= 0; i--) {
        PSprite *s = &p->spr[i];
        if (!(s->r[0] <= x && x < s->r[2] && s->r[1] <= y && y < s->r[3]))
            continue;
        if (!st->running) { /* editor: the sprite follows the mouse (not ported) */
            break;
        }
        if (s->vis) {
            if (s->once == 1)
                s->anim = 1;
            fire2(e, c, "ClickOnSprite", st->cur, i);
            if (st->cur < 0)
                return 1;
            p = cur(st);
            if (p->click_ends)
                return 1;
            break;
        }
    }
    if (p->mode == 1 || !st->running) {
        st->dx0 = x;
        st->dy0 = y;
        st->dh0 = st->hpos;
        st->dv0 = st->vpos;
    } else if (p->mode != 2) {
        st->zspeed = -0.02f;
        st->zstate = 1;
        st->ax = (float)(st->vx + x);
        st->ay = (float)(st->vy + st->vh - y);
        st->aix = (float)((double)st->ax * st->zoom + st->hpos);
        st->aiy = (float)((double)st->ay * st->zoom + st->vpos);
        st->tgt_h = st->tgt_v = 0.0f;
        fire1(e, c, "ZoomIn", st->cur);
    }
    return 1;
}

static void pn_button_up(Engine *e, Comp *c, int x, int y) /* [0x100019b1] */
{
    (void)x, (void)y;
    PanoState *st = c->st;
    Pano *p = cur(st);
    if (!st->enabled || !p)
        return;
    st->dx0 = st->dy0 = -1;
    if (st->table && p->mode != 2) {
        st->zspeed = 0.0f;
        st->ay = st->ax = 0.0f;
        if (st->zstate)
            engine_fire(e, c, "ZoomEnd", NULL, 0);
        st->zstate = 0;
    }
}

static void h_end(Engine *e, Comp *c)
{
    engine_fire(e, c, "HorMoveEnd", NULL, 0);
}
static void v_end(Engine *e, Comp *c)
{
    engine_fire(e, c, "VertMoveEnd", NULL, 0);
}

/* [0x10001b0c] */
static int pn_mouse_move(Engine *e, Comp *c, int x, int y, int level)
{
    PanoState *st = c->st;
    Pano *p = cur(st);
    if (!st->enabled || !p || p->depth != level || !st->table)
        return 0;
    if (st->dx0 >= 0 && st->dy0 >= 0) { /* dragging */
        int32_t m = ftold((double)(st->dx0 - x) * st->zoom + st->dh0) % st->iw;
        st->hpos = (float)m;
        if (st->hpos < 0.0f)
            st->hpos = (float)((double)st->iw + m);
        st->vpos = (float)((double)(y - st->dy0) * st->zoom + st->dv0);
        set_zoom(e, c, st->zoom);
        return 0;
    }
    int took = 0;
    if (st->running) {
        for (int i = p->nspr - 1; i >= 0; i--) {
            PSprite *s = &p->spr[i];
            if (!(s->mouse && s->vis && s->r[0] <= x && x < s->r[2] && s->r[1] <= y && y < s->r[3]))
                continue;
            if (i != st->hovered) {
                engine_release_hover(e);
                fire2(e, c, "SpriteMouseMoveIn", st->cur, i);
                st->hovered = i;
                if (st->cur < 0)
                    return 0;
            }
            took = 1;
            break;
        }
    }
    p = cur(st);
    if (!p || p->mode != 0 || !st->running)
        return took;
    st->tgt_h = st->tgt_v = 0.0f;
    if (!in_view(st, x, y)) {
        if (st->hstate) {
            h_end(e, c);
            st->hstate = 0;
        }
        if (st->vstate) {
            v_end(e, c);
            st->vstate = 0;
        }
        return took;
    }
    int32_t L = st->vx, T = st->vy, R = st->vx + st->vw, B = st->vy + st->vh;
    int32_t q = st->vw / 4, qv = st->vh / 4;
    if (x > R - q) {
        st->tgt_h = x > R - q / 4 ? 16.0f : x > R - q / 2 ? 8.0f : x > R - q / 2 - q / 4 ? 1.5f : 0.5f;
        if (st->hstate != 1) {
            if (st->hstate)
                h_end(e, c);
            fire1(e, c, "MoveRight", st->cur);
            st->hstate = 1;
        }
    } else if (x < L + q) {
        st->tgt_h = x < L + q / 4 ? -16.0f : x < L + q / 2 ? -8.0f : x < L + q / 2 + q / 4 ? -1.5f : -0.5f;
        if (st->hstate != -1) {
            if (st->hstate)
                h_end(e, c);
            fire1(e, c, "MoveLeft", st->cur);
            st->hstate = -1;
        }
    } else if (st->hstate) {
        h_end(e, c);
        st->hstate = 0;
    }
    if (y > B - qv) {
        st->tgt_v = y > B - qv / 4 ? -8.0f : y > B - qv / 2 ? -4.0f : y > B - qv / 4 - qv / 2 ? -1.0f : -0.5f;
        if (st->vpos != 0.0f && st->vstate != -1) {
            if (st->vstate)
                v_end(e, c);
            fire1(e, c, "MoveBottom", st->cur);
            st->vstate = -1;
        }
    } else if (y < T + qv) {
        st->tgt_v = y < T + qv / 4 ? 8.0f : y < T + qv / 2 ? 4.0f : y < T + qv / 2 + qv / 4 ? 1.0f : 0.5f;
        if (st->vstate != 1 &&
            ftold((double)st->vpos) != ftold((double)st->ih2 - (double)st->vh * st->zoom)) {
            if (st->vstate)
                v_end(e, c);
            fire1(e, c, "MoveTop", st->cur);
            st->vstate = 1;
        }
    } else if (st->vstate) {
        v_end(e, c);
        st->vstate = 0;
    }
    return took;
}

static void pn_mouse_leave(Engine *e, Comp *c) /* [0x10004006] */
{
    PanoState *st = c->st;
    if (st->hovered >= 0)
        engine_fire(e, c, "SpriteMouseMoveOut", NULL, 0);
    st->hovered = -1;
}

static void zoom_key(Engine *e, Comp *c, float speed, int state, const char *ev) /* [0x100022d5] */
{
    PanoState *st = c->st;
    Pano *p = cur(st);
    if (!p->zoomable)
        return;
    st->zspeed = speed;
    st->key_z = 1;
    st->ax = (float)(st->vw / 2);
    st->ay = (float)(st->vh / 2);
    st->aix = (float)((double)st->ax * st->zoom + st->hpos);
    st->aiy = (float)((double)st->ay * st->zoom + st->vpos);
    st->tgt_h = st->tgt_v = 0.0f;
    if (st->zstate != state) {
        st->zstate = state;
        fire1(e, c, ev, st->cur);
    }
}

/* [0x10002108] */
static int pn_key_down(Engine *e, Comp *c, uint32_t key, int level)
{
    PanoState *st = c->st;
    Pano *p = cur(st);
    if (!st->enabled || !p || p->depth != level)
        return 0;
    if (!st->table)
        return 1;
    switch (key) {
    case 0x25: /* left */
        st->tgt_h = -4.0f;
        st->key_h = 1;
        if (st->hstate != -1) {
            if (st->hstate)
                h_end(e, c);
            fire1(e, c, "MoveLeft", st->cur);
            st->hstate = -1;
        }
        break;
    case 0x27: /* right */
        st->tgt_h = 4.0f;
        st->key_h = 1;
        if (st->hstate != 1) {
            if (st->hstate)
                h_end(e, c);
            fire1(e, c, "MoveRight", st->cur);
            st->hstate = 1;
        }
        break;
    case 0x26: /* up */
        st->tgt_v = 4.0f;
        st->key_v = 1;
        if (st->vstate != 1 && (double)st->ih2 - (double)st->vh * st->zoom != (double)st->vpos) {
            if (st->vstate)
                v_end(e, c);
            fire1(e, c, "MoveTop", st->cur);
            st->vstate = 1;
        }
        break;
    case 0x28: /* down */
        st->tgt_v = -4.0f;
        st->key_v = 1;
        if (st->vpos != 0.0f && st->vstate != -1) {
            if (st->vstate)
                v_end(e, c);
            fire1(e, c, "MoveBottom", st->cur);
            st->vstate = -1;
        }
        break;
    case 'Q':
    case 'q':
        zoom_key(e, c, -0.02f, 1, "ZoomIn");
        break;
    case 'W':
    case 'w':
        zoom_key(e, c, 0.02f, -1, "ZoomOut");
        break;
    default:
        break;
    }
    return 1;
}

static void pn_key_up(Engine *e, Comp *c, uint32_t key) /* [0x100023ff] */
{
    (void)key;
    PanoState *st = c->st;
    if (!st->enabled || st->cur < 0 || !st->table)
        return;
    if (st->key_h) {
        st->key_h = 0;
        st->tgt_h = 0.0f;
        if (st->hstate)
            h_end(e, c);
        st->hstate = 0;
    }
    if (st->key_v) {
        st->key_v = 0;
        st->tgt_v = 0.0f;
        if (st->vstate)
            v_end(e, c);
        st->vstate = 0;
    }
    if (st->key_z) {
        st->key_z = 0;
        st->zstate = 0;
        st->zspeed = 0.0f;
        st->ay = st->ax = 0.0f;
        engine_fire(e, c, "ZoomEnd", NULL, 0);
    }
}

static int pn_hit_rect(Engine *e, Comp *c, const int32_t r[4], int depth) /* [0x100037cf]: never */
{
    (void)e, (void)c, (void)r, (void)depth;
    return 0;
}

static float arg_float(const Value *v)
{
    if (v->type == T_FLOAT) {
        float f;
        memcpy(&f, &v->bits, 4);
        return f;
    }
    return (float)value_int(v);
}

static int pn_call(Engine *e, Comp *c, const char *m, Value *a, int n)
{
    PanoState *st = c->st;
    int32_t v = n > 0 ? value_int(&a[0]) : 0;
    Pano *p = cur(st);
    if (strcmp(m, "OpenPanorama") == 0) {
        open_pano(e, c, v);
        return 1;
    }
    if (strcmp(m, "ClosePanorama") == 0) {
        close_pano(st, v); /* restores the given panorama's image, closes the current one */
        return 1;
    }
    if (strcmp(m, "Enable") == 0 || strcmp(m, "Disable") == 0) {
        if (p)
            st->enabled = m[0] == 'E';
        return 1;
    }
    if (strcmp(m, "SetHorAngle") == 0) {
        if (p)
            st->hpos = (float)((double)st->iw * (double)0.0027777778f * (double)(v % 360));
        return 1;
    }
    if (strcmp(m, "SetVertOffset") == 0) {
        if (p) {
            st->vpos = (float)(st->ih2 - v);
            set_zoom(e, c, st->zoom);
        }
        return 1;
    }
    if (strcmp(m, "SetZoom") == 0) {
        if (p)
            set_zoom(e, c, n > 0 ? arg_float(&a[0]) : 1.0f);
        return 1;
    }
    if (strcmp(m, "RemoveSprite") == 0 || strcmp(m, "ResetSprite") == 0) {
        if (!p || v < 0 || v >= p->nspr || !p->spr[v].bg)
            return 1;
        PSprite *s = &p->spr[v];
        if (m[1] == 'e' && m[2] == 'm') { /* RemoveSprite [0x10004460] */
            if (!s->vis)
                return 1;
            s->vis = 0;
        } else { /* ResetSprite [0x10004679] */
            s->vis = 1;
            s->frame = 0;
        }
        for (int i = 0; i < p->nspr; i++)
            sprite_restore(st, p, &p->spr[i]);
        for (int i = 0; i < p->nspr; i++)
            sprite_frame(st, p, &p->spr[i]);
        return 1;
    }
    if (strcmp(m, "StartSpriteAnimation") == 0) { /* [0x10004536] */
        if (p && v >= 0 && v < p->nspr && p->spr[v].bg && p->spr[v].once)
            p->spr[v].anim = 1;
        return 1;
    }
    return 0;
}

static void pn_free(Comp *c)
{
    PanoState *st = c->st;
    if (!st)
        return;
    for (int i = 0; i < st->n; i++) {
        for (int k = 0; k < st->p[i].nspr; k++)
            free(st->p[i].spr[k].bg);
        free(st->p[i].spr);
        free(st->p[i].img);
    }
    free(st->p);
    free(st->table);
    free(st);
    c->st = NULL;
}

const CompOps panorama_ops = {pn_activate,    pn_depth_range, pn_draw,     pn_tick,     pn_mouse_move, pn_mouse_leave,
                              pn_button_down, pn_button_up,   NULL,        pn_hit_rect, pn_call,       pn_free,
                              pn_key_down,    pn_key_up};

int panorama_create(Comp *c)
{
    PanoState *st = calloc(1, sizeof *st);
    if (!st)
        return -1;
    c->st = st;
    c->ops = &panorama_ops;
    st->cur = -1;
    st->hovered = -1;
    st->dx0 = st->dy0 = -1;
    size_t n = 0;
    for (size_t i = 0; i < c->src->npanoramas; i++)
        n += c->src->panoramas[i].comp == c->index;
    st->p = calloc(n ? n : 1, sizeof *st->p);
    if (!st->p)
        return -1;
    for (size_t i = 0; i < c->src->npanoramas; i++) {
        const BdfPanorama *b = &c->src->panoramas[i];
        if (b->comp != c->index)
            continue;
        Pano *p = &st->p[st->n++];
        const uint8_t *r = b->rec;
        p->rec = r;
        p->w = ri32(r + 4);
        p->h = ri32(r + 8);
        for (int k = 0; k < 4; k++)
            p->rect[k] = ri32(r + 0xc + 4 * k);
        p->depth = ri32(r + 0x1c);
        p->period = ri32(r + 0x20);
        p->radius = ri32(r + 0x24);
        p->curved = ri32(r + 0x28) != 0;
        p->zoomable = ri32(r + 0x2c) != 0;
        p->zmax = rf32(r + 0x3c);
        p->zmin = rf32(r + 0x40);
        p->click_ends = ri32(r + 0x44) != 0;
        p->mode = ri32(r + 0x84);
        p->img = malloc(img_len(p) ? img_len(p) : 1);
        if (!p->img)
            return -1;
        memcpy(p->img, b->image, img_len(p));
        p->spr = calloc(b->nsprites ? b->nsprites : 1, sizeof *p->spr);
        if (!p->spr)
            return -1;
        for (uint32_t k = 0; k < b->nsprites; k++) {
            const uint8_t *s = b->sprites[k].rec;
            PSprite *q = &p->spr[p->nspr++];
            q->frames = ri32(s + 0x10);
            q->trans = ri32(s + 0x14) != 0;
            q->key = ri32(s + 0x18);
            q->once = ri32(s + 0x1c);
            q->stripw = ri32(s + 0x20);
            q->fw = ri32(s + 0x28);
            q->fh = ri32(s + 0x2c);
            q->x = ri32(s + 0x34);
            q->y = ri32(s + 0x38);
            q->vis0 = q->vis = ri32(s + 0x3c) != 0;
            q->mouse = ri32(s + 0x5c) != 0;
            q->strip = b->sprites[k].strip;
            q->strip_len = (uint32_t)ri32(s + 0x24) * (uint32_t)ri32(s + 0x2c);
        }
    }
    return 0;
}

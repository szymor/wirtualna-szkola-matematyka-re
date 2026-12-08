/* SPDX-License-Identifier: GPL-3.0-or-later
 * SpriteHolder (docs/components.md §SpriteHolder). Addresses are in SpriteHolder.dll.
 *
 * The stored 0x8c-byte record is the runtime sprite object of the original [code 0x10006ea0];
 * the port keeps the fields it uses in struct Sprite (record offsets in comments). */
#include "engine/comp.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static int32_t ri32(const uint8_t *p) { return (int32_t)rd32(p); }

/* Image block header [code 0x10006d90, 0x100071e0, 0x100076c0] */
enum {
    IMG_NPHASES = 0x00, IMG_CLICK = 0x10, IMG_COLLIDE = 0x14, IMG_DIRECTIONAL = 0x18, IMG_CLICK_PHASE = 0x1c,
    IMG_HOVER = 0x20, IMG_PIXEL_HIT = 0x24, IMG_PHASE0 = 0x28, IMG_CLICKABLE = 0x2c, IMG_DRAG_TOP = 0x30
};
/* Phase record, 0x4c bytes at block + 0x6c + i * 0x4c */
enum {
    PH_FRAMES = 0x00, PH_KEY = 0x04, PH_TRANSPARENT = 0x08, PH_ANGLE = 0x0c, PH_STRIP_W = 0x10, PH_FRAME_W = 0x14,
    PH_HEIGHT = 0x18, PH_SPEED = 0x1c, PH_FRAME_TIME = 0x20, PH_END = 0x24, PH_STRIP = 0x48
};

typedef struct {
    const uint8_t *img; /* +0x00 */
    uint32_t img_len;
    int32_t depth0;     /* +0x04 */
    int32_t x0, y0;     /* +0x08, +0x0c */
    uint32_t vis0;      /* +0x10 */
    int stopped;        /* +0x14 */
    int32_t depth;      /* +0x18 */
    int32_t click;      /* +0x1c click mode */
    int dirty;          /* +0x50 */
    int32_t frame;      /* +0x54 */
    int32_t angle;      /* +0x58 */
    int32_t phase;      /* +0x5c */
    float dx, dy;       /* +0x60, +0x64 */
    float x, y;         /* +0x68, +0x6c */
    int32_t tx, ty;     /* +0x70, +0x74 */
    int32_t step, steps;/* +0x78, +0x7c */
    uint32_t next;      /* +0x80 */
    int finished;       /* +0x84 */
    int visible;        /* +0x88 */
    int32_t old[4], cur[4]; /* +0x30, +0x40: rectangles for redraws after a move */
} Sprite;

typedef struct {
    Sprite *sp;
    int n;
    int active;        /* +0x518 player mode */
    int timers_off;    /* +0x37c */
    int drag_enabled;  /* +0x380 */
    int hovered;       /* +0x520 */
    int pressed;       /* +0x524 */
    int dragged;       /* +0x36c */
    int drag_ox, drag_oy;
    int querying; /* +0x378: the sprite whose move asks the host */
} SpriteState;

int32_t ftol32(float f)
{
    double d = (double)f;
    if (!(d > -2147483649.0 && d < 2147483648.0))
        return INT32_MIN;
    return (int32_t)d;
}

static int32_t ftold(double d)
{
    if (!(d > -2147483649.0 && d < 2147483648.0))
        return INT32_MIN;
    return (int32_t)d;
}

static const uint8_t *phase_rec(const Sprite *s, int32_t ph)
{
    return s->img + 0x6c + (size_t)ph * 0x4c;
}

static int32_t ph(const Sprite *s, int field) { return ri32(phase_rec(s, s->phase) + field); }
static int32_t img(const Sprite *s, int field) { return ri32(s->img + field); }

static void sprite_rect(const Sprite *s, int32_t r[4])
{
    r[0] = ftol32(s->x);
    r[1] = ftol32(s->y);
    r[2] = r[0] + ph(s, PH_FRAME_W);
    r[3] = r[1] + ph(s, PH_HEIGHT);
}

static int overlap(const int32_t *a, const int32_t *b)
{
    return a[0] < b[2] && b[0] < a[2] && a[1] < b[3] && b[1] < a[3];
}

/* ------------------------------------------------------------------ host interface ----------- */

static void sp_activate(Engine *e, Comp *c)
{
    SpriteState *st = c->st;
    uint32_t now = engine_now(e);
    st->active = 1;
    st->timers_off = 0;
    st->drag_enabled = 1;
    st->hovered = st->pressed = st->dragged = st->querying = -1;
    for (int i = 0; i < st->n; i++) {
        Sprite *s = &st->sp[i];
        s->depth = s->depth0;
        s->phase = img(s, IMG_PHASE0);
        if (s->phase < 0 || s->phase >= img(s, IMG_NPHASES))
            s->phase = 0;
        s->visible = (int)s->vis0;
        s->frame = 0;
        s->angle = 0;
        s->x = (float)s->x0;
        s->y = (float)s->y0;
        s->next = now;
        s->steps = 0;
        s->stopped = 0;
        /* a phase that moves (speed != 0) or has one frame starts finished [code 0x10006e37] */
        s->finished = !(ph(s, PH_SPEED) == 0 && ph(s, PH_FRAMES) > 1);
        s->click = img(s, IMG_CLICK);
        s->dirty = 0;
    }
}

static void sp_depth_range(const Comp *c, int *lo, int *hi)
{
    const SpriteState *st = c->st;
    *lo = 100000;
    *hi = 0;
    for (int i = 0; i < st->n; i++) {
        if (st->sp[i].depth < *lo)
            *lo = st->sp[i].depth;
        if (st->sp[i].depth > *hi)
            *hi = st->sp[i].depth;
    }
    if (*lo == 100000 && *hi == 0)
        *lo = *hi = -1;
}

static void draw_one(const Sprite *s, uint8_t *frame)
{
    if (!s->visible)
        return;
    const uint8_t *p = phase_rec(s, s->phase);
    int32_t fw = ri32(p + PH_FRAME_W), h = ri32(p + PH_HEIGHT);
    int stride = (int)((rd32(p + PH_STRIP_W) & 0xffff) + 3) & ~3;
    const uint8_t *strip = s->img + 0xb8 + rd32(p + PH_STRIP);
    int key = ri32(p + PH_TRANSPARENT) ? (int)rd32(p + PH_KEY) : 1000;
    blit8(frame, ftol32(s->x), ftol32(s->y), strip, s->frame * fw, fw, h, stride, key);
}

/* Draw [code 0x10006860]: sprites at this level in record order; a dragged sprite whose image
 * asks for it (+0x30) last. */
static void sp_draw(Engine *e, Comp *c, uint8_t *frame, int level)
{
    (void)e;
    SpriteState *st = c->st;
    for (int i = 0; i < st->n; i++) {
        const Sprite *s = &st->sp[i];
        if (s->depth != level)
            continue;
        if (i == st->dragged && img(s, IMG_DRAG_TOP))
            continue;
        draw_one(s, frame);
    }
    if (st->dragged >= 0 && st->sp[st->dragged].depth == level && img(&st->sp[st->dragged], IMG_DRAG_TOP))
        draw_one(&st->sp[st->dragged], frame);
}

static void fire1(Engine *e, Comp *c, const char *ev, int32_t a)
{
    engine_fire(e, c, ev, &a, 1);
}

/* Position setter [code 0x10008360] with the collision rule of the image (+0x14):
 * 1 = another visible sprite at the same level, 2 = the host's hit test. */
static int set_pos(Engine *e, Comp *c, int i, float x, float y, int final)
{
    SpriteState *st = c->st;
    Sprite *s = &st->sp[i];
    int32_t nr[4] = {ftol32(x), ftol32(y), 0, 0};
    nr[2] = nr[0] + ph(s, PH_FRAME_W);
    nr[3] = nr[1] + ph(s, PH_HEIGHT);
    memcpy(s->cur, nr, sizeof nr);
    int mode = img(s, IMG_COLLIDE);
    if (i != st->dragged && mode == 1) {
        for (int j = 0; j < st->n; j++) {
            if (j == i || !st->sp[j].visible || st->sp[j].depth != s->depth)
                continue;
            int32_t r[4];
            sprite_rect(&st->sp[j], r);
            if (overlap(nr, r)) {
                s->finished = 1;
                int32_t a[4] = {nr[0], nr[1], s->angle, 0};
                int32_t args[4] = {i, a[0], a[1], a[2]};
                engine_fire(e, c, "Crash", args, 4);
                return 0;
            }
        }
    }
    if (i != st->dragged && mode == 2) {
        st->querying = i;
        int h = engine_hit_rect(e, nr, s->depth);
        st->querying = -1;
        if (h) {
            s->finished = 1;
            int32_t args[4] = {i, nr[0], nr[1], s->angle};
            engine_fire(e, c, "Crash", args, 4);
            return 0;
        }
    }
    sprite_rect(s, s->old);
    s->x = x;
    s->y = y;
    if (!final)
        s->dirty = 1;
    return 1;
}

/* GotoXY [code 0x100086e0]: an animated move towards (tx, ty) at the phase's speed. */
static int goto_xy(Engine *e, Comp *c, int i, int32_t tx, int32_t ty)
{
    (void)c;
    SpriteState *st = c->st;
    Sprite *s = &st->sp[i];
    if (ph(s, PH_SPEED) == 0) {
        s->step = 0;
        s->steps = 0;
        return 1;
    }
    s->stopped = 0;
    double X = s->x, Y = s->y;
    int32_t cx = ftol32(s->x), cy = ftol32(s->y);
    double a = cx > tx ? X - tx : tx - X;
    double b = cy > ty ? Y - ty : ty - Y;
    double d = sqrt(a * a + b * b);
    double f = (cx > tx) == (cy > ty) ? -57.295779513082323 : 57.295779513082323;
    int32_t A = ftold(asin((float)b / (float)d) * f);
    int32_t base = cx > tx ? 270 : 90;
    int32_t angle = (int32_t)((uint32_t)base - (uint32_t)A) % 360;
    if (img(s, IMG_DIRECTIONAL)) {
        int32_t best = 360, sel = 0, n = img(s, IMG_NPHASES);
        if (s->phase != 0) {
            if (s->angle >= 180 && angle == 0)
                angle = 360;
            for (int32_t k = n - 1; k >= 0; k--) {
                int32_t v = ri32(phase_rec(s, k) + PH_ANGLE) - angle;
                if (abs(v) < best)
                    best = abs(v), sel = k;
                if (abs(v + 360) < best)
                    best = abs(v + 360), sel = k;
            }
        } else {
            if (s->angle <= 180 && angle == 360)
                angle = 0;
            for (int32_t k = 0; k < n; k++) {
                int32_t v = ri32(phase_rec(s, k) + PH_ANGLE) - angle;
                if (abs(v) < best)
                    best = abs(v), sel = k;
                if (abs(v + 360) < best)
                    best = abs(v + 360), sel = k;
            }
        }
        if (best >= 360)
            sel = 0;
        if (s->phase != sel) {
            s->frame = 0;
            s->phase = sel;
        }
    }
    float k = 6.2831855f, inv = 0.0027777778f;
    s->dx = (float)sin((double)((float)(180 - angle) * k * inv));
    if (fabsf(s->dx) < 0.001f)
        s->dx = 0;
    s->dy = (float)sin((double)((float)(270 - angle) * k * inv));
    if (fabsf(s->dy) < 0.001f)
        s->dy = 0;
    s->step = 0;
    s->angle = angle;
    int32_t ady = abs(ty - ftol32(s->y)), adx = abs(tx - ftol32(s->x));
    double speed = ph(s, PH_SPEED);
    int32_t steps = adx > ady ? ftold(adx / (speed * s->dx)) : ftold(ady / (speed * s->dy));
    s->steps = steps < 0 ? -steps : steps;
    if (s->steps == 0)
        s->steps = 1;
    s->tx = tx;
    s->ty = ty;
    s->finished = 0;
    s->next = engine_now(e);
    return 1;
}

/* Tick [code 0x10007c00], called from the player's idle loop with the current time. */
static void sp_tick(Engine *e, Comp *c, uint32_t now)
{
    SpriteState *st = c->st;
    if (!st->active || st->timers_off)
        return;
    for (int i = 0; i < st->n; i++) {
        Sprite *s = &st->sp[i];
        if (!s->visible || now <= s->next || s->stopped || s->finished)
            continue;
        s->next += (uint32_t)ph(s, PH_FRAME_TIME);
        int32_t frames = ph(s, PH_FRAMES);
        if (frames >= 2) {
            s->frame++;
            if (s->frame >= frames) {
                int32_t mode = ph(s, PH_END);
                if (mode == 0) {
                    s->frame = 0;
                } else if (mode == 1) {
                    s->frame--;
                    s->finished = 1;
                    fire1(e, c, "EndAnimation", i);
                    continue;
                } else if (mode == 2) {
                    s->frame = 0;
                    s->finished = 1;
                    s->visible = 0;
                    continue;
                }
            }
        }
        if (s->steps) {
            s->step++;
            if (s->step < s->steps) {
                float sp = (float)ph(s, PH_SPEED);
                set_pos(e, c, i, s->dx * sp + s->x, s->dy * sp + s->y, 0);
            } else {
                set_pos(e, c, i, (float)s->tx, (float)s->ty, 1);
                s->finished = 1;
                s->steps = 0;
                int32_t args[3] = {i, s->tx, s->ty};
                engine_fire(e, c, "InPlace", args, 3);
            }
        }
    }
    for (int i = 0; i < st->n; i++)
        st->sp[i].dirty = 0; /* the port redraws whole frames */
}

/* Hit test shared by mouse move and button down: inside the rectangle (edges included), and on
 * an opaque pixel for transparent phases when the image asks for it (+0x24). */
static int hit(const Sprite *s, int x, int y)
{
    int32_t sx = ftol32(s->x), sy = ftol32(s->y);
    const uint8_t *p = phase_rec(s, s->phase);
    int32_t fw = ri32(p + PH_FRAME_W), h = ri32(p + PH_HEIGHT);
    if (x < sx || x > sx + fw || y < sy || y > sy + h)
        return 0;
    if (ri32(p + PH_TRANSPARENT) && img(s, IMG_PIXEL_HIT)) {
        int stride = (int)((rd32(p + PH_STRIP_W) & 0xffff) + 3) & ~3;
        /* [code 0x100072aa] bottom-up rows; the bottom edge (y = sy + h, inside the test above)
         * gives row -1: the original reads the byte one row before the strip (the phase table
         * or the previous phase's strip), which is normally not the transparent colour, so the
         * sprite takes points one pixel below its picture (14_4_4_2: a seed covers the one
         * under it). */
        long row = (long)sy + h - 1 - y;
        long col = (long)s->frame * fw + (x - sx);
        long off = 0xb8 + (long)rd32(p + PH_STRIP) + row * stride + col;
        if (row < -1 || row >= h || off < 0)
            return 0;
        if (s->img[off] == (uint8_t)rd32(p + PH_KEY))
            return 0;
    }
    return 1;
}

/* Mouse move [code 0x100076c0]: hover (MouseMoveIn) and dragging. */
static int sp_mouse_move(Engine *e, Comp *c, int x, int y, int level)
{
    SpriteState *st = c->st;
    int handled = 0;
    if (st->active) {
        for (int i = st->n - 1; i >= 0; i--) {
            const Sprite *s = &st->sp[i];
            if (!s->visible || !img(s, IMG_CLICKABLE) || s->depth != level || !img(s, IMG_HOVER))
                continue;
            if (!hit(s, x, y))
                continue;
            if (i != st->hovered) {
                engine_release_hover(e); /* the previous item (maybe ours) gets MouseMoveOut */
                st->hovered = i;
                fire1(e, c, "MouseMoveIn", i);
            }
            handled = 1;
            break;
        }
    }
    int d = st->dragged;
    if (d >= 0 && st->sp[d].depth == level)
        set_pos(e, c, d, (float)(x - st->drag_ox), (float)(y - st->drag_oy), 1);
    return handled;
}

static void sp_mouse_leave(Engine *e, Comp *c)
{
    SpriteState *st = c->st;
    if (st->hovered >= 0)
        fire1(e, c, "MouseMoveOut", st->hovered);
    st->hovered = -1;
}

/* Button down [code 0x100071e0]: MouseClickOnDown, then the sprite's click mode (+0x1c):
 * 1 drag (if allowed), 2 hide, 3 switch to the image's click phase. */
static int sp_button_down(Engine *e, Comp *c, int x, int y, int level)
{
    SpriteState *st = c->st;
    for (int i = st->n - 1; i >= 0; i--) {
        Sprite *s = &st->sp[i];
        if (s->depth != level || !st->active)
            continue;
        if (!img(s, IMG_CLICKABLE) || !s->visible || !hit(s, x, y))
            continue;
        fire1(e, c, "MouseClickOnDown", i);
        st->pressed = i;
        s = &st->sp[i];
        switch (s->click) {
        case 1:
            if (st->drag_enabled) {
                st->drag_ox = x - ftol32(s->x);
                st->drag_oy = y - ftol32(s->y);
                st->dragged = i;
                s->finished = 1;
            }
            break;
        case 2:
            s->visible = 0;
            s->finished = 1;
            break;
        case 3: {
            int32_t p = img(s, IMG_CLICK_PHASE);
            if (p < img(s, IMG_NPHASES)) {
                s->phase = p;
                /* the step count is recomputed for the remaining distance (not traced in detail) */
                s->step = 0;
            }
            break;
        }
        default:
            break;
        }
        return 1;
    }
    return 0;
}

/* Button up [code 0x10007540]: MouseClickOnUp; the end of a drag fires MouseDrop. */
static void sp_button_up(Engine *e, Comp *c, int x, int y)
{
    (void)x, (void)y;
    SpriteState *st = c->st;
    if (st->pressed >= 0) {
        int p = st->pressed;
        st->pressed = -1;
        fire1(e, c, "MouseClickOnUp", p);
    }
    int d = st->dragged;
    if (d >= 0) {
        Sprite *s = &st->sp[d];
        if (s->click == 1) {
            s->finished = 1;
            int32_t r[4];
            sprite_rect(s, r);
            int32_t args[5] = {d, r[0], r[1], r[2], r[3]};
            engine_fire(e, c, "MouseDrop", args, 5);
        }
        st->dragged = -1;
    }
}

/* ------------------------------------------------------------------ script methods ----------- */

static Sprite *arg_sprite(SpriteState *st, Value *args, int nargs, int *idx)
{
    if (nargs < 1)
        return NULL;
    int32_t i = value_int(&args[0]);
    if (i < 0 || i >= st->n)
        return NULL;
    *idx = i;
    return &st->sp[i];
}

static int sp_call(Engine *e, Comp *c, const char *m, Value *args, int nargs)
{
    SpriteState *st = c->st;
    int i = -1;
    Sprite *s = arg_sprite(st, args, nargs, &i);
    int32_t a1 = nargs > 1 ? value_int(&args[1]) : 0, a2 = nargs > 2 ? value_int(&args[2]) : 0;
    if (strcmp(m, "GotoXY") == 0) {
        if (s)
            goto_xy(e, c, i, a1, a2);
    } else if (strcmp(m, "ChangePhase") == 0) { /* [code 0x10008c00] */
        if (s && a1 < img(s, IMG_NPHASES)) {
            s->frame = 0;
            s->phase = a1;
            if (!s->finished && s->steps)
                goto_xy(e, c, i, s->tx, s->ty);
            s->next = engine_now(e);
            s->finished = 0;
        }
    } else if (strcmp(m, "MoveTo") == 0) { /* immediate [code 0x10008de0] */
        if (s)
            set_pos(e, c, i, (float)a1, (float)a2, 1);
    } else if (strcmp(m, "ShowSprite") == 0) { /* [code 0x10008190]; "finished" stays as it is */
        if (s) {
            s->visible = 1;
            s->frame = 0;
            s->next = engine_now(e);
        }
    } else if (strcmp(m, "HideSprite") == 0) { /* [code 0x10008290] */
        if (s) {
            s->visible = 0;
            s->frame = 0;
        }
    } else if (strcmp(m, "StopAnimation") == 0) { /* [code 0x10008e90] */
        if (s) {
            s->stopped = 1;
            s->next -= engine_now(e);
        }
    } else if (strcmp(m, "ContinueAnimation") == 0) { /* [code 0x10008ef0] */
        if (s && s->stopped) {
            s->stopped = 0;
            s->next += engine_now(e);
        }
    } else if (strcmp(m, "SetDeep") == 0) { /* [code 0x10008f50] */
        if (s)
            s->depth = a1;
    } else if (strcmp(m, "GetPosition") == 0) { /* [code 0x10009040] */
        if (nargs >= 4) {
            value_set_ref(&args[1], s ? ftol32(s->x) : 0);
            value_set_ref(&args[2], s ? ftol32(s->y) : 0);
            value_set_ref(&args[3], s ? s->depth : 0);
        }
    } else if (strcmp(m, "DisableDragMode") == 0) { /* [code 0x10008e30] */
        if (s)
            s->click = 0;
    } else if (strcmp(m, "DisableTimers") == 0) {
        st->timers_off = 1;
    } else if (strcmp(m, "EnableTimers") == 0) {
        st->timers_off = 0;
    } else if (strcmp(m, "SynchronizeTimers") == 0) { /* [code 0x10009110] */
        uint32_t now = engine_now(e);
        for (int k = 0; k < st->n; k++)
            if (st->sp[k].visible && !st->sp[k].stopped && !st->sp[k].finished)
                st->sp[k].next = now;
    } else if (strcmp(m, "CompEnableDrag") == 0) {
        st->drag_enabled = 1;
    } else if (strcmp(m, "CompDisableDrag") == 0) {
        st->drag_enabled = 0;
    } else {
        return 0;
    }
    return 1;
}

static void sp_free(Comp *c)
{
    SpriteState *st = c->st;
    if (st)
        free(st->sp);
    free(st);
    c->st = NULL;
}

static int sp_hit_rect(Engine *e, Comp *c, const int32_t r[4], int depth);

const CompOps sprite_ops = {sp_activate, sp_depth_range, sp_draw, sp_tick, sp_mouse_move, sp_mouse_leave,
                            sp_button_down, sp_button_up, NULL, sp_hit_rect, sp_call, sp_free, NULL, NULL};

/* +0x6c [code 0x10006610]: visible sprites other than the one being moved. */
static int sp_hit_rect(Engine *e, Comp *c, const int32_t r[4], int depth)
{
    (void)e;
    SpriteState *st = c->st;
    for (int i = 0; i < st->n; i++) {
        const Sprite *s = &st->sp[i];
        if (!s->visible || i == st->querying || (s->depth != depth && depth >= 0))
            continue;
        int32_t sr[4];
        sprite_rect(s, sr);
        if (overlap(sr, r))
            return 1;
    }
    return 0;
}

/* For the test harness (wsm --var @NAME.ID.x): a sprite's drawn position and visibility. */
int sprite_position(const Comp *c, int id, int32_t *x, int32_t *y, int *visible)
{
    const SpriteState *st = c->st;
    if (!st || id < 0 || id >= st->n)
        return 0;
    *x = ftol32(st->sp[id].x);
    *y = ftol32(st->sp[id].y);
    *visible = st->sp[id].visible;
    return 1;
}

/* For the test harness (wsm --var @NAME.ID.hx|hy): a point on the sprite's picture to press, in
 * screen coordinates: opaque in the current frame and in the frames before and after it (an
 * animated sprite may change frame between reading and pressing), with a 2-pixel opaque margin,
 * nearest the middle of those points. 0 if there is none. */
int sprite_hit_point(const Comp *c, int id, int32_t *hx, int32_t *hy)
{
    const SpriteState *st = c->st;
    if (!st || id < 0 || id >= st->n)
        return 0;
    const Sprite *s = &st->sp[id];
    const uint8_t *p = phase_rec(s, s->phase);
    int32_t fw = ri32(p + PH_FRAME_W), h = ri32(p + PH_HEIGHT), n = ri32(p + PH_FRAMES);
    int stride = (int)((rd32(p + PH_STRIP_W) & 0xffff) + 3) & ~3;
    const uint8_t *strip = s->img + 0xb8 + rd32(p + PH_STRIP);
    int transparent = ri32(p + PH_TRANSPARENT);
    uint8_t key = (uint8_t)rd32(p + PH_KEY);
    if (n < 1)
        n = 1;
#define OPAQUE(f, x, y) (!transparent || strip[(size_t)(h - 1 - (y)) * (size_t)stride + (size_t)((f) * fw + (x))] != key)
    long sx = 0, sy = 0, cnt = 0;
    for (int pass = 0; pass < 2; pass++) {
        long best = -1;
        for (int y = 2; y < h - 2; y++)
            for (int x = 2; x < fw - 2; x++) {
                int ok = 1;
                for (int df = -1; df <= 1 && ok; df++) {
                    int f = ((s->frame + df) % n + n) % n;
                    for (int dy = -2; dy <= 2 && ok; dy += 2)
                        for (int dx = -2; dx <= 2 && ok; dx += 2)
                            ok = OPAQUE(f, x + dx, y + dy);
                }
                if (!ok)
                    continue;
                if (pass == 0) {
                    sx += x, sy += y, cnt++;
                } else {
                    long d = (x * cnt - sx) * (x * cnt - sx) + (y * cnt - sy) * (y * cnt - sy);
                    if (best < 0 || d < best) {
                        best = d;
                        *hx = ftol32(s->x) + x;
                        *hy = ftol32(s->y) + y;
                    }
                }
            }
        if (pass == 0 && cnt == 0)
            return 0;
    }
#undef OPAQUE
    return 1;
}

int sprite_create(Comp *c)
{
    const BdfPage *pg = c->src;
    SpriteState *st = calloc(1, sizeof *st);
    if (!st)
        return -1;
    int n = 0;
    for (size_t i = 0; i < pg->nsprites; i++)
        if (pg->sprites[i].comp == c->index)
            n++;
    st->sp = calloc((size_t)n + 1, sizeof *st->sp);
    if (!st->sp) {
        free(st);
        return -1;
    }
    for (size_t i = 0; i < pg->nsprites; i++) {
        const BdfSprite *b = &pg->sprites[i];
        if (b->comp != c->index || b->image >= pg->nsprite_images)
            continue;
        Sprite *s = &st->sp[st->n++];
        s->img = pg->sprite_images[b->image].block;
        s->img_len = pg->sprite_images[b->image].len;
        s->depth0 = ri32(b->rec + 0x04);
        s->x0 = ri32(b->rec + 0x08);
        s->y0 = ri32(b->rec + 0x0c);
        s->vis0 = rd32(b->rec + 0x10);
        s->depth = s->depth0;
        s->x = (float)s->x0;
        s->y = (float)s->y0;
        s->visible = (int)s->vis0;
    }
    st->hovered = st->pressed = st->dragged = st->querying = -1;
    c->st = st;
    c->ops = &sprite_ops;
    return 0;
}

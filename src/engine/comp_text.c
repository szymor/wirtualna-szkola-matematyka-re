/* SPDX-License-Identifier: GPL-3.0-or-later
 * TextHolder (docs/components.md §TextHolder). Addresses are in TextHolder.dll; host interface
 * table 0x10011eb8 (+0x20 depth range 0x10006660, +0x24 draw 0x10006720, +0x3c activate
 * 0x10006ef0, +0x48 button down 0x10007c90, +0x4c button up 0x100086c0, +0x54 mouse move
 * 0x100086d0, +0x58 leave 0x10008a90, +0x6c hit rectangle 0x10006580), script methods 0x10011e64
 * (ShowText 0x10008ca0, HideText 0x10008cf0, SetText 0x10008d40, SetTextColor 0x10008e40); the
 * scroll timer (33 ms, a hidden window's WM_TIMER) steps at 0x10007d50.
 *
 * Item record (0xc4 bytes): +0x00 x, y, w, h, +0x10 depth, +0x14 font slot, +0x18 selected '/'
 * segment, +0x1c second font slot, +0x20 its blit mode, +0x24/+0x25 its colours, +0x28 rectangle
 * (l, t, r, b), +0x38/+0x39 colours, +0x48 initially visible, +0x4c visible, +0x50 lines
 * centred, +0x54 background filled, +0x58 blit mode, +0x60/+0x64 text offsets (y, x), +0x68
 * text height less one line (a single line: its height), +0x6c text width, +0x70 a sound
 * (synchronised reading), +0x74 scrolling zones, +0x78 zone speed, +0x7c current scroll speed,
 * +0x5c scroll timer, +0x8c takes the mouse.
 *
 * Not ported yet (logged): synchronised reading (sound marks, PlaySynchroText…), scripted
 * scrolling (StartScroll…, unused on the disc), the editor's dragging. */
#include "engine/comp.h"
#include "engine/font.h"

#include <stdlib.h>
#include <string.h>

static int32_t ri32(const uint8_t *p) { return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); }

typedef struct {
    int32_t r[4];
    int32_t level, font, sel, font2, mode2;
    uint8_t ca2, cb2, ca, cb;
    int vis0, vis, centre, fill, mouse;
    int32_t mode, xoff, yoff, th, tw;
    int zones;                /* +0x74 */
    int32_t zspeed, speed;    /* +0x78, +0x7c */
    int timer;                /* +0x5c != 0 */
    uint32_t next;            /* the timer's next step */
    char *text;
} Item;

/* Scroll zones and their timer step every 33 ms (SetTimer(33)). */
#define SCROLL_MS 33

typedef struct {
    Item *it;
    int n;
    int active;  /* +0x4c */
    int hovered; /* +0x13c */
    int drag;    /* +0x50 editor */
    FontCtl fc;
} TextState;

/* SetText's measurement [0x10008d40]: width, and the height less one line. */
static void measure(TextState *st, Item *it)
{
    int32_t w = 0, h = 0;
    fontctl_measure(&st->fc, it->text ? it->text : "", it->font, &w, &h);
    FontSlot *s = fontctl_get(&st->fc, it->font);
    if (s && h > s->height)
        h -= s->height;
    it->th = h;
    it->tw = w;
}

static void tx_activate(Engine *e, Comp *c) /* [0x10006ef0] with 1 */
{
    (void)e;
    TextState *st = c->st;
    st->active = 1;
    st->hovered = -1;
    for (int i = 0; i < st->n; i++) {
        st->it[i].vis = st->it[i].vis0;
        st->it[i].mouse = 1;
        st->it[i].speed = 0;
        st->it[i].timer = 0;
    }
}

static void tx_depth_range(const Comp *c, int *lo, int *hi) /* [0x10006660] */
{
    const TextState *st = c->st;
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

static void tx_draw(Engine *e, Comp *c, uint8_t *frame, int level) /* [0x10006720] */
{
    (void)e;
    TextState *st = c->st;
    static const int32_t clip[4] = {0, 0, FRAME_W, FRAME_H};
    for (int i = 0; i < st->n; i++) {
        Item *it = &st->it[i];
        if (it->level != level || !it->vis)
            continue;
        FontText t = {it->font, frame, it->r, clip, it->mode, it->ca, it->cb, it->xoff, it->yoff, it->centre,
                      it->fill, it->sel, it->font2, it->mode2, it->ca2, it->cb2};
        fontctl_text(&st->fc, it->text ? it->text : "", &t);
    }
}

static int inside(const Item *it, int x, int y)
{
    return x >= it->r[0] && x < it->r[2] && y >= it->r[1] && y < it->r[3];
}

static int tx_button_down(Engine *e, Comp *c, int x, int y, int level) /* [0x10007c90] */
{
    TextState *st = c->st;
    for (int i = st->n - 1; i >= 0; i--) {
        Item *it = &st->it[i];
        if (it->level != level || !inside(it, x, y))
            continue;
        if (!st->active) { /* editor: the item follows the mouse */
            st->drag = i;
            return 1;
        }
        if (it->mouse && it->vis) {
            int32_t a = i;
            engine_fire(e, c, "ClickOnText", &a, 1);
            return 1;
        }
    }
    return 0;
}

static void tx_button_up(Engine *e, Comp *c, int x, int y) /* [0x100086c0] */
{
    (void)e, (void)x, (void)y;
    ((TextState *)c->st)->drag = -1;
}

static void fire1(Engine *e, Comp *c, const char *ev, int32_t a) { engine_fire(e, c, ev, &a, 1); }

static void stop_scroll(Engine *e, Comp *c, Item *it, int i)
{
    it->timer = 0;
    fire1(e, c, "EndScrollText", i);
}

/* Hover [0x100086d0]: every item under the pointer is visited (no early exit). An item with
 * scroll zones scrolls while the pointer is in the top or bottom third of its height (in ninths:
 * full, half, a fifth of the zone speed; the middle stops). */
static int tx_mouse_move(Engine *e, Comp *c, int x, int y, int level)
{
    TextState *st = c->st;
    int took = 0;
    for (int i = st->n - 1; i >= 0; i--) {
        Item *it = &st->it[i];
        if (it->level != level || !it->mouse)
            continue;
        if (!it->vis || !inside(it, x, y)) {
            if (it->speed) {
                it->speed = 0;
                stop_scroll(e, c, it, i);
            }
            continue;
        }
        if (st->hovered != i) {
            engine_release_hover(e);
            st->hovered = i;
            fire1(e, c, "MouseMoveIn", i);
        }
        took = 1;
        int32_t ninth = (it->r[3] - it->r[1]) / 9;
        if (!it->zones || (it->speed == 0 && it->timer) || ninth <= 0)
            continue;
        int32_t v = it->zspeed;
        switch ((y - it->r[1]) / ninth) {
        case 0: it->speed = -v; break;
        case 1: it->speed = -(v / 2); if (!it->speed) it->speed = -1; break;
        case 2: it->speed = -(v / 5); if (!it->speed) it->speed = -1; break;
        case 7: it->speed = v / 5; if (!it->speed) it->speed = 1; break;
        case 8: it->speed = v / 2; if (!it->speed) it->speed = 1; break;
        case 9: it->speed = v; break;
        default:
            if (it->speed) {
                it->speed = 0;
                if (it->timer)
                    it->timer = 0;
                fire1(e, c, "EndScrollText", i);
            }
            break;
        }
        if (!it->timer && it->speed) {
            if (it->speed < 0) {
                if (it->yoff < 0) {
                    fire1(e, c, "ScrollTextUp", i);
                    it->timer = 1;
                    it->next = engine_now(e) + SCROLL_MS;
                } else
                    it->speed = 0;
            } else if (it->th <= abs(it->yoff))
                it->speed = 0;
            else {
                fire1(e, c, "ScrollTextDown", i);
                it->timer = 1;
                it->next = engine_now(e) + SCROLL_MS;
            }
        }
    }
    return took;
}

/* The timer [0x10007d50]: the text moves by the speed, up to the top (offset 0) or until its
 * last line is at the top (offset −height), then EndScrollText. */
static void tx_tick(Engine *e, Comp *c, uint32_t now)
{
    (void)now;
    TextState *st = c->st;
    uint32_t t = engine_now(e);
    for (int i = 0; i < st->n; i++) {
        Item *it = &st->it[i];
        while (it->timer && (int32_t)(t - it->next) >= 0) {
            it->next += SCROLL_MS;
            it->yoff -= it->speed;
            if (it->yoff > 0) {
                it->yoff = 0;
                stop_scroll(e, c, it, i);
            } else if (abs(it->yoff) > it->th) {
                it->yoff = -it->th;
                stop_scroll(e, c, it, i);
            }
        }
    }
}

static void tx_mouse_leave(Engine *e, Comp *c) /* [0x10008a90] */
{
    TextState *st = c->st;
    if (st->hovered >= 0) {
        int32_t a = st->hovered;
        st->hovered = -1;
        engine_fire(e, c, "MouseMoveOut", &a, 1);
    }
    st->hovered = -1;
}

static int tx_hit_rect(Engine *e, Comp *c, const int32_t r[4], int depth) /* [0x10006580] */
{
    (void)e;
    TextState *st = c->st;
    for (int i = 0; i < st->n; i++) {
        const Item *it = &st->it[i];
        if (!it->vis || (depth >= 0 && depth != it->level))
            continue;
        if (r[0] < it->r[2] && it->r[0] < r[2] && r[1] < it->r[3] && it->r[1] < r[3])
            return 1;
    }
    return 0;
}

static int tx_call(Engine *e, Comp *c, const char *m, Value *a, int n)
{
    (void)e;
    TextState *st = c->st;
    int id = n > 0 ? value_int(&a[0]) : -1;
    Item *it = id >= 0 && id < st->n ? &st->it[id] : NULL;
    if (strcmp(m, "ShowText") == 0 || strcmp(m, "HideText") == 0) {
        if (it)
            it->vis = m[0] == 'S';
        return 1;
    }
    if (strcmp(m, "SetText") == 0) {
        if (it) {
            const char *s = n > 1 && a[1].str ? a[1].str : "";
            size_t l = strlen(s);
            char *p = malloc(l + 1);
            if (p) {
                memcpy(p, s, l + 1);
                free(it->text);
                it->text = p;
            }
            measure(st, it);
            it->yoff = it->xoff = 0;
        }
        return 1;
    }
    if (strcmp(m, "SetTextColor") == 0) {
        if (it)
            it->ca = (uint8_t)(n > 1 ? value_int(&a[1]) : 0);
        return 1;
    }
    if (strcmp(m, "EnableMouse") == 0 || strcmp(m, "DisableMouse") == 0) {
        if (it)
            it->mouse = m[0] == 'E'; /* [guess: +0x8c, which the mouse handlers test] */
        return 1;
    }
    return 0;
}

static void tx_free(Comp *c)
{
    TextState *st = c->st;
    if (!st)
        return;
    for (int i = 0; i < st->n; i++)
        free(st->it[i].text);
    free(st->it);
    fontctl_free(&st->fc);
    free(st);
    c->st = NULL;
}

const CompOps text_ops = {tx_activate, tx_depth_range, tx_draw, tx_tick, tx_mouse_move, tx_mouse_leave, tx_button_down,
                          tx_button_up, NULL, tx_hit_rect, tx_call, tx_free, NULL, NULL};

int text_create(Engine *e, Comp *c)
{
    const BdfText *d = NULL;
    for (size_t i = 0; i < c->src->ntexts; i++)
        if (c->src->texts[i].comp == c->index)
            d = &c->src->texts[i];
    TextState *st = calloc(1, sizeof *st);
    if (!st)
        return -1;
    c->st = st;
    c->ops = &text_ops;
    st->hovered = st->drag = -1;
    if (!d)
        return 0;
    fontctl_init(&st->fc, d->fonts, engine_raster(e));
    st->it = calloc(d->nitems ? d->nitems : 1, sizeof *st->it);
    if (!st->it)
        return -1;
    int sync = 0;
    for (uint32_t i = 0; i < d->nitems; i++) {
        const uint8_t *r = d->items[i].rec;
        Item *it = &st->it[st->n++];
        it->level = ri32(r + 0x10);
        it->font = ri32(r + 0x14);
        it->sel = ri32(r + 0x18);
        it->font2 = ri32(r + 0x1c);
        it->mode2 = ri32(r + 0x20);
        it->ca2 = r[0x24];
        it->cb2 = r[0x25];
        for (int k = 0; k < 4; k++)
            it->r[k] = ri32(r + 0x28 + 4 * k);
        it->ca = r[0x38];
        it->cb = r[0x39];
        it->vis0 = it->vis = ri32(r + 0x48);
        it->centre = ri32(r + 0x50) != 0;
        it->fill = ri32(r + 0x54) != 0;
        it->mode = ri32(r + 0x58);
        it->mouse = ri32(r + 0x8c);
        it->zones = ri32(r + 0x74) != 0;
        it->zspeed = ri32(r + 0x78);
        it->text = malloc(d->items[i].text_len + 1);
        if (it->text) {
            memcpy(it->text, d->items[i].text, d->items[i].text_len);
            it->text[d->items[i].text_len] = 0;
        }
        measure(st, it); /* [0x10006ce0]: every text measured when the component is set up */
        sync |= ri32(r + 0x70) != 0;
    }
    if (sync)
        engine_log(e, "TextHolder: synchronised reading not ported");
    return 0;
}

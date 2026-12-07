/* SPDX-License-Identifier: GPL-3.0-or-later
 * SynchroText (docs/components.md §SynchroText): a text read aloud, the segment being read
 * highlighted. Addresses are in SynchroText.dll; host interface table 0x1000db28 (+0x20 depth
 * range 0x10005854, +0x24 draw 0x100058d2, +0x3c activate 0x1000654a, +0x48 button down
 * 0x10006fe8, +0x4c button up 0x10007163, +0x54 mouse move 0x100072a7, +0x58 leave 0x100076a0,
 * +0x6c hit rectangle 0x10005848, +0x74 tick 0x10007799 → 0x10008281), script methods 0x1000daec
 * (ShowText 0x100088a6, HideText 0x100088e4, GetTextOffsets 0x1000891f, SetTextOffsets
 * 0x10008957, GetTextHeight 0x100089a0, PlayFromMarker 0x10008b6c, GetCurPlayMarker 0x10008bca,
 * GetFirstVisibleMarker 0x10008c04, StopPlay 0x10008cfd, EnableMouse 0x10008d12, DisableMouse
 * 0x10008d3e).
 *
 * Item record (0x298 bytes): +0x00 depth, +0x04 rectangle, +0x14 initially visible, +0x18
 * follows the reading, +0x1c scroll step, +0x20 scrolls under the mouse, +0x24 mouse initially
 * on, +0x2c three colour sets of 12 bytes (transparent, text COLORREF, background COLORREF:
 * plain, `[…]`, the segment being read), +0x50 visible, +0x54/+0x58 text offsets (y, x), +0x1f0
 * LOGFONTA, +0x234 line height, +0x23c segment being read, +0x244 sound, +0x248 scroll target,
 * +0x24c scroll speed, +0x250 text height (scroll limit), +0x254 mouse on, +0x258 first visible
 * marker. Sound record (0x74): +0x14 markers, +0x10 their sample positions, +0x2c samples,
 * +0x30 compressed, +0x34 the markers' byte positions in the data.
 *
 * Text is drawn with GDI in the original (ExtTextOutA through the page's DC); raster.h stands in.
 * Not ported (no data uses them): `[…]` selections (MouseMoveSelect…, LButtonSelect…), the
 * editor, SetText/MoveTextToPosition/SetPosition/SetPlaySoundParameters, uncompressed sounds. */
#include "engine/comp.h"
#include "engine/raster.h"

#include <stdlib.h>
#include <string.h>

static int32_t ri32(const uint8_t *p) { return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); }
static uint16_t ru16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static int32_t ftold(double d)
{
    if (!(d > -2147483649.0 && d < 2147483648.0))
        return INT32_MIN;
    return (int32_t)d;
}

/* Scrolling advances once per pass of the original's message loop; the port steps it at the
 * Panorama's fixed rate (docs/components.md §Panorama, deviation). */
#define SYNCHRO_STEP_MS 30
#define SAMPLES_PER_MS 22.05f /* sound object +0x1c for the decompressed 22 050 Hz stream */

typedef struct {
    int32_t level, r[4];
    int vis0, follow, step, scrolls, mouse0;
    int32_t trans[3];
    uint32_t ink[3];
    int vis, mouse;
    int32_t yoff, xoff, lineh, cur, target, speed, height;
    char *text;
    RasterFont lf;
    /* sound */
    const BdfSynchro *b;
    int16_t *pcm;
    uint32_t frames;
    int decoded, channels, rate, spb, block;
    int32_t nmarks, total;
    int playing;
    uint32_t voice;
    uint32_t start; /* player +0x18 */
    int32_t idx;    /* player +0x20 */
} SItem;

typedef struct {
    SItem *it;
    int n;
    int running;         /* +0x34 */
    int pressed;         /* +0xa0 */
    int hovered;         /* +0xa4 */
    uint32_t ticks;      /* +0xb8 */
    uint32_t avg;        /* +0xb4 */
    uint32_t ticks_from; /* +0xbc */
    uint64_t step_at;
} SynchroState;

static uint32_t mark(const uint8_t *t, int32_t i) { return (uint32_t)ri32(t + 4 * (size_t)i); }

/* Nearest palette entry of a COLORREF (GDI on the page's 8-bit DIB section). */
static uint8_t nearest(const uint8_t *pal, uint32_t cr)
{
    if (!pal)
        return 0;
    int r = (int)(cr & 0xff), g = (int)(cr >> 8 & 0xff), b = (int)(cr >> 16 & 0xff);
    int best = 0;
    long bd = -1;
    for (int i = 0; i < 256; i++) {
        long dr = pal[i * 4] - r, dg = pal[i * 4 + 1] - g, db = pal[i * 4 + 2] - b;
        long d = dr * dr + dg * dg + db * db;
        if (bd < 0 || d < bd) {
            bd = d;
            best = i;
        }
    }
    return (uint8_t)best;
}

static int32_t extent(Raster *ra, const RasterFont *f, const char *s, int32_t n)
{
    int32_t w = 0;
    for (int32_t i = 0; i < n; i++) {
        int32_t cx = 0, cy = 0;
        if (ra && raster_extent(ra, f, (uint8_t)s[i], &cx, &cy) == 0)
            w += cx;
    }
    return w;
}

/* ExtTextOutA(x, y, ETO_CLIPPED, clip, s, n) in transparent mode. */
static void text_out(Raster *ra, const RasterFont *f, uint8_t *frame, const int32_t clip[4], int32_t x, int32_t y,
                     const char *s, int32_t n, uint8_t colour)
{
    int w = clip[2] - clip[0], h = clip[3] - clip[1];
    if (!ra || n <= 0 || w <= 0 || h <= 0)
        return;
    uint8_t *mask = calloc((size_t)w * (size_t)h, 1);
    if (!mask)
        return;
    int32_t cx = x;
    for (int32_t i = 0; i < n; i++) {
        int32_t adv = 0, cy = 0;
        if (raster_extent(ra, f, (uint8_t)s[i], &adv, &cy) != 0)
            continue;
        if (cx - clip[0] < w && cx + adv > clip[0])
            raster_draw_free(ra, f, (uint8_t)s[i], mask, w, h, cx - clip[0], y - clip[1]);
        cx += adv;
    }
    for (int yy = 0; yy < h; yy++) {
        int fy = clip[1] + yy;
        if (fy < 0 || fy >= FRAME_H)
            continue;
        for (int xx = 0; xx < w; xx++) {
            int fx = clip[0] + xx;
            if (mask[(size_t)yy * w + xx] && fx >= 0 && fx < FRAME_W)
                frame[(size_t)fy * FRAME_W + fx] = colour;
        }
    }
    free(mask);
}

/* The first marker on or below the top of the rectangle, as the draw finds it [0x100058d2]. */
static int32_t first_visible(const SItem *it)
{
    int32_t y = it->r[1] + it->yoff, mk = 0;
    for (const char *p = it->text; y < it->r[3]; p++) {
        if (*p == 0)
            break;
        if (*p == '\n')
            y += it->lineh;
        else if (*p == '/' && p[1] != '/') {
            if (it->r[1] <= y)
                return mk;
            mk++;
        }
    }
    return -1;
}

static void sy_draw(Engine *e, Comp *c, uint8_t *frame, int level) /* [0x100058d2] */
{
    SynchroState *st = c->st;
    Raster *ra = engine_raster(e);
    const uint8_t *pal = engine_palette(e);
    for (int i = 0; i < st->n; i++) {
        SItem *it = &st->it[i];
        if (it->level != level || !it->vis || !it->text)
            continue;
        int32_t clip[4] = {it->r[0], it->r[1], it->r[2], it->r[3]};
        int32_t x = it->r[0] + it->xoff, y = it->r[1] + it->yoff, y2 = y + it->lineh;
        int state = 0, in_sel = 0, sel_pending = 0;
        int32_t mk = 0;
        uint8_t ink = nearest(pal, it->ink[0]);
        const char *start = it->text;
        for (const char *p = it->text; y < clip[3]; p++) {
            char ch = *p;
            if (ch == 0 || ch == '\n') {
                if (clip[1] < y2) {
                    int32_t n = (int32_t)(p - start);
                    if (ch == '\n')
                        n--;
                    text_out(ra, &it->lf, frame, clip, x, y, start, n, ink);
                }
                if (ch == 0)
                    break;
                y = y2;
                y2 += it->lineh;
                start = p + 1;
                x = it->r[0] + it->xoff;
            } else if (ch == '/') {
                if (p[1] == '/')
                    continue;
                int32_t n = (int32_t)(p - start);
                if (mk == it->cur) {
                    if (clip[1] < y2) {
                        text_out(ra, &it->lf, frame, clip, x, y, start, n, ink);
                        x += extent(ra, &it->lf, start, n);
                    }
                    state = 2;
                } else {
                    text_out(ra, &it->lf, frame, clip, x, y, start, n, ink);
                    x += extent(ra, &it->lf, start, n);
                    if (state == 2) {
                        state = sel_pending ? 1 : 0;
                        sel_pending = 0;
                    }
                }
                mk++;
                ink = nearest(pal, it->ink[state]);
                start = p + 1;
            } else if (ch == '[' && p[1] != '[' && !in_sel) {
                /* a selection (not used on the disc): its own colours, no region; an id and a
                 * space after the bracket are skipped */
                int32_t n = (int32_t)(p - start);
                text_out(ra, &it->lf, frame, clip, x, y, start, n, ink);
                x += extent(ra, &it->lf, start, n);
                while (p[1] >= '0' && p[1] <= '9')
                    p++;
                if (p[1] == ' ')
                    p++;
                start = p + 1;
                in_sel = 1;
                if (state == 0) {
                    state = 1;
                    ink = nearest(pal, it->ink[state]);
                } else
                    sel_pending = 1;
            } else if (ch == ']' && p[1] != ']') {
                int32_t n = (int32_t)(p - start);
                text_out(ra, &it->lf, frame, clip, x, y, start, n, ink);
                x += extent(ra, &it->lf, start, n);
                sel_pending = 0;
                in_sel = 0;
                start = p + 1;
                if (state == 1) {
                    state = 0;
                    ink = nearest(pal, it->ink[state]);
                }
            }
        }
    }
}

static void sy_depth_range(const Comp *c, int *lo, int *hi) /* [0x10005854] */
{
    const SynchroState *st = c->st;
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

static void stop(Engine *e, Comp *c, int i) /* [0x10008161] */
{
    SynchroState *st = c->st;
    if (i < 0 || i >= st->n || !st->it[i].playing)
        return;
    SItem *it = &st->it[i];
    mixer_stop(engine_mixer(e), it->voice);
    it->voice = 0;
    it->playing = 0;
    if (st->running)
        it->cur = -1;
    int32_t a = i;
    engine_fire(e, c, "EndPlaySound", &a, 1);
}

static void sy_activate(Engine *e, Comp *c) /* [0x1000654a] with 1 */
{
    SynchroState *st = c->st;
    for (int i = 0; i < st->n; i++) {
        stop(e, c, i);
        SItem *it = &st->it[i];
        it->target = -1;
        it->yoff = it->xoff = 0;
        it->vis = it->vis0;
        it->mouse = it->mouse0;
    }
    st->running = 1;
}

/* Follows the reading [0x100077b7]: brings the segment being read to the middle. */
static void follow(SynchroState *st, int i, int at_once)
{
    SItem *it = &st->it[i];
    if (!it->follow)
        return;
    int32_t y = it->yoff, mk = 0;
    int32_t mid = (it->r[3] - it->r[1]) / 2 - it->lineh;
    if (mid < 0)
        mid = 0;
    it->speed = 0;
    it->target = -1;
    int found = 0;
    for (const char *p = it->text; *p; p++) {
        if (*p == '\n')
            y += it->lineh;
        else if (*p == '/' && p[1] != '/') {
            if (mk == it->cur) {
                found = 1;
                break;
            }
            mk++;
        }
    }
    if (!found)
        return;
    if (y > mid) {
        if (at_once) {
            it->yoff += mid - y;
            return;
        }
        int32_t k = it->lineh ? (y - mid) / it->lineh : 0;
        if (k < 0 || k > 6) {
            it->yoff += mid - y;
            return;
        }
        if (k <= 2) {
            if (it->idx >= it->nmarks) {
                it->speed = -1;
            } else {
                /* the next marker; past the last one the original reads the slot after the table
                 * [guess: the sample count] */
                uint32_t nx = it->idx + 1 < it->nmarks ? mark(it->b->table10, it->idx + 1) : (uint32_t)it->total;
                int32_t d = (int32_t)(nx - mark(it->b->table10, it->idx));
                int32_t t = ftold((double)d / (double)SAMPLES_PER_MS);
                double ticks = st->avg ? (double)t / (double)st->avg * (double)0.001f : 0.0;
                int32_t v = ticks != 0.0 ? ftold((double)it->lineh / ticks) : 0;
                it->speed = -1 - v;
            }
        } else {
            it->speed = -it->lineh;
        }
        it->target = it->yoff + mid - y;
    } else if (y >= 0) {
        it->target = it->yoff + mid - y;
    } else {
        it->yoff -= y;
        if (it->yoff > 0)
            it->yoff = 0;
    }
}

/* Decodes the item's sound on first use (MS-ADPCM, the format on the disc). */
static int decode(SItem *it)
{
    if (it->decoded)
        return it->pcm != NULL;
    it->decoded = 1;
    const BdfSynchro *b = it->b;
    if (!b->samples || !b->format || b->format_len < 22 || ru16(b->format) != 2)
        return 0;
    it->pcm = msadpcm_decode(b->samples, b->samples_len, b->format, b->format_len, &it->frames);
    return it->pcm != NULL;
}

static void play_from(Engine *e, Comp *c, int i, int32_t m) /* [0x10008b6c] → [0x10007966] */
{
    SynchroState *st = c->st;
    if (i < 0 || i >= st->n)
        return;
    SItem *it = &st->it[i];
    if (!it->b || !it->b->sub || !it->b->table10 || !it->b->table34 || !ri32(it->b->sub + 0x30))
        return;
    if (m < 0)
        m = 0;
    if (m >= it->nmarks || !engine_dsound(e))
        return;
    stop(e, c, i);
    if (!decode(it))
        return;
    uint32_t off = mark(it->b->table34, m);
    uint32_t frame = it->block ? off / (uint32_t)it->block * (uint32_t)it->spb : 0;
    if (frame >= it->frames)
        return;
    it->voice = mixer_play(engine_mixer(e), it->pcm + (size_t)frame * (size_t)it->channels, it->frames - frame,
                           it->channels, it->rate, 0);
    if (!it->voice)
        return;
    it->playing = 1;
    int32_t a = i;
    engine_fire(e, c, "StartPlaySound", &a, 1);
    if (!it->playing)
        return;
    it->cur = -1;
    it->idx = 0;
    while (it->idx < it->nmarks && mark(it->b->table10, it->idx) < mark(it->b->table10, m)) {
        it->cur++;
        it->idx++;
    }
    uint32_t now = engine_now(e);
    it->start = now - (uint32_t)ftold((double)mark(it->b->table10, m) / (double)SAMPLES_PER_MS);
    st->ticks = 0;
    st->avg = 0;
    st->ticks_from = now;
}

/* Scroll part of the tick [0x10008281], one step. */
static void scroll_step(Engine *e, Comp *c, uint32_t t)
{
    SynchroState *st = c->st;
    st->ticks++;
    st->avg = (t - st->ticks_from) / st->ticks;
    for (int i = 0; i < st->n; i++) {
        SItem *it = &st->it[i];
        if (!it->speed)
            continue;
        it->yoff += it->speed;
        int32_t a = i;
        if (it->speed > 0) {
            if (it->target == -1) {
                if (it->yoff > 0) {
                    it->yoff = 0;
                    it->speed = 0;
                    engine_fire(e, c, "EndScrollText", &a, 1);
                }
            } else if (it->yoff > it->target) {
                it->yoff = it->target;
                it->speed = 0;
            }
        } else if (it->target != -1) {
            if (it->yoff < it->target) {
                it->yoff = it->target;
                it->speed = 0;
            }
        } else if (abs(it->yoff) > it->height) {
            it->yoff = -it->height;
            it->speed = 0;
            engine_fire(e, c, "EndScrollText", &a, 1);
        }
    }
}

/* Sound part of the tick [0x10008281]: markers by the clock, the end of the sound. */
static void sound_tick(Engine *e, Comp *c, uint32_t now)
{
    SynchroState *st = c->st;
    for (int i = 0; i < st->n; i++) {
        SItem *it = &st->it[i];
        if (!it->playing)
            continue;
        int32_t pos = ftold((double)(uint32_t)(now - it->start) * (double)SAMPLES_PER_MS);
        if (it->idx < it->nmarks && (int32_t)mark(it->b->table10, it->idx) < pos) {
            it->idx++;
            it->cur++;
            follow(st, i, 0);
            int32_t a[2] = {i, it->cur - 1};
            engine_fire(e, c, "PlayMarker", a, 2);
        }
        if (it->playing && it->total <= pos)
            stop(e, c, i);
    }
}

static void sy_tick(Engine *e, Comp *c, uint32_t now) /* [0x10007799] */
{
    SynchroState *st = c->st;
    uint64_t t = engine_now(e);
    if (st->step_at > t || t - st->step_at > 1000)
        st->step_at = t;
    while (st->step_at + SYNCHRO_STEP_MS <= t) {
        st->step_at += SYNCHRO_STEP_MS;
        scroll_step(e, c, (uint32_t)st->step_at);
    }
    sound_tick(e, c, now);
}

static int inside(const SItem *it, int x, int y) { return x >= it->r[0] && x < it->r[2] && y >= it->r[1] && y < it->r[3]; }

static int sy_button_down(Engine *e, Comp *c, int x, int y, int level) /* [0x10006fe8] */
{
    SynchroState *st = c->st;
    if (!st->running)
        return 0;
    for (int i = st->n - 1; i >= 0; i--) {
        SItem *it = &st->it[i];
        if (it->level != level || !inside(it, x, y))
            continue;
        if (it->vis && it->mouse) {
            int32_t a = i;
            engine_fire(e, c, "LButtonDown", &a, 1);
            st->pressed = i;
            return 1;
        }
    }
    return 0;
}

static void sy_button_up(Engine *e, Comp *c, int x, int y) /* [0x10007163] */
{
    (void)x, (void)y;
    SynchroState *st = c->st;
    if (st->pressed >= 0) {
        int32_t a = st->pressed;
        st->pressed = -1;
        engine_fire(e, c, "LButtonUp", &a, 1);
    }
}

static int sy_mouse_move(Engine *e, Comp *c, int x, int y, int level) /* [0x100072a7] */
{
    SynchroState *st = c->st;
    if (!st->running)
        return 0;
    int i;
    for (i = st->n - 1; i >= 0; i--) {
        SItem *it = &st->it[i];
        if (it->level == level && it->mouse && it->vis && inside(it, x, y))
            break;
        if (it->speed && it->target == -1) {
            int32_t a = i;
            engine_fire(e, c, "EndScrollText", &a, 1);
            it->speed = 0;
        }
    }
    if (i < 0)
        return 0;
    if (i != st->hovered) {
        engine_release_hover(e);
        st->hovered = i;
        int32_t a = i;
        engine_fire(e, c, "MouseMoveIn", &a, 1);
    }
    SItem *it = &st->it[i];
    if (!it->scrolls || it->playing)
        return 1;
    int32_t ninth = (it->r[3] - it->r[1]) / 9;
    int32_t zone = ninth ? (y - it->r[1]) / ninth : 0, v;
    switch (zone) {
    case 0: v = it->step; break;
    case 1: v = it->step / 2 ? it->step / 2 : 1; break;
    case 2: v = it->step / 5 ? it->step / 5 : 1; break;
    case 7: v = it->step / -5 ? it->step / -5 : -1; break;
    case 8: v = it->step / -2 ? it->step / -2 : -1; break;
    case 9: v = -it->step; break;
    default: v = 0; break;
    }
    if (v > 0 && it->yoff >= 0)
        v = 0;
    if (v < 0 && it->height <= abs(it->yoff))
        v = 0;
    int32_t a = i;
    if (it->speed == 0) {
        if (v > 0)
            engine_fire(e, c, "ScrollTextUp", &a, 1);
        else if (v < 0)
            engine_fire(e, c, "ScrollTextDown", &a, 1);
    } else if (v == 0) {
        engine_fire(e, c, "EndScrollText", &a, 1);
    } else {
        if (it->speed < 0 && v > 0) {
            engine_fire(e, c, "EndScrollText", &a, 1);
            engine_fire(e, c, "ScrollTextUp", &a, 1);
        }
        if (it->speed > 0 && v < 0) {
            engine_fire(e, c, "EndScrollText", &a, 1);
            engine_fire(e, c, "ScrollTextDown", &a, 1);
        }
    }
    it->target = -1;
    it->speed = v;
    return 1;
}

static void sy_mouse_leave(Engine *e, Comp *c) /* [0x100076a0] */
{
    SynchroState *st = c->st;
    if (st->hovered >= 0) {
        int32_t a = st->hovered;
        st->hovered = -1;
        engine_fire(e, c, "MouseMoveOut", &a, 1);
    }
    st->hovered = -1;
}

static int sy_hit_rect(Engine *e, Comp *c, const int32_t r[4], int depth) /* [0x10005848]: never */
{
    (void)e, (void)c, (void)r, (void)depth;
    return 0;
}

static int sy_call(Engine *e, Comp *c, const char *m, Value *a, int n)
{
    SynchroState *st = c->st;
    int id = n > 0 ? value_int(&a[0]) : -1;
    SItem *it = id >= 0 && id < st->n ? &st->it[id] : NULL;
    if (strcmp(m, "ShowText") == 0 || strcmp(m, "HideText") == 0) {
        if (it)
            it->vis = m[0] == 'S';
        return 1;
    }
    if (strcmp(m, "EnableMouse") == 0 || strcmp(m, "DisableMouse") == 0) {
        if (it)
            it->mouse = m[0] == 'E';
        return 1;
    }
    if (strcmp(m, "StopPlay") == 0) {
        stop(e, c, id);
        return 1;
    }
    if (strcmp(m, "PlayFromMarker") == 0) {
        play_from(e, c, id, n > 1 ? value_int(&a[1]) : 0);
        return 1;
    }
    if (strcmp(m, "GetFirstVisibleMarker") == 0 || strcmp(m, "GetCurPlayMarker") == 0) {
        if (n > 1)
            value_set_ref(&a[1], it && it->b && it->b->sub ? (m[3] == 'F' ? first_visible(it) : it->cur) : -1);
        return 1;
    }
    if (strcmp(m, "GetTextOffsets") == 0) {
        if (it && n > 2) {
            value_set_ref(&a[1], it->xoff);
            value_set_ref(&a[2], it->yoff);
        }
        return 1;
    }
    if (strcmp(m, "SetTextOffsets") == 0) {
        if (it && n > 2) {
            it->xoff = value_int(&a[1]);
            it->yoff = value_int(&a[2]);
        }
        return 1;
    }
    if (strcmp(m, "GetTextHeight") == 0) {
        if (it && n > 1)
            value_set_ref(&a[1], it->height);
        return 1;
    }
    return 0;
}

static void sy_free(Comp *c)
{
    SynchroState *st = c->st;
    if (!st)
        return;
    for (int i = 0; i < st->n; i++) {
        free(st->it[i].text);
        free(st->it[i].pcm);
    }
    free(st->it);
    free(st);
    c->st = NULL;
}

const CompOps synchro_ops = {sy_activate,    sy_depth_range, sy_draw,     sy_tick,     sy_mouse_move, sy_mouse_leave,
                             sy_button_down, sy_button_up,   NULL,        sy_hit_rect, sy_call,       sy_free,
                             NULL,           NULL};

int synchro_create(Engine *e, Comp *c)
{
    (void)e;
    SynchroState *st = calloc(1, sizeof *st);
    if (!st)
        return -1;
    c->st = st;
    c->ops = &synchro_ops;
    st->pressed = st->hovered = -1;
    size_t n = 0;
    for (size_t i = 0; i < c->src->nsynchros; i++)
        n += c->src->synchros[i].comp == c->index;
    st->it = calloc(n ? n : 1, sizeof *st->it);
    if (!st->it)
        return -1;
    for (size_t i = 0; i < c->src->nsynchros; i++) {
        const BdfSynchro *b = &c->src->synchros[i];
        if (b->comp != c->index)
            continue;
        SItem *it = &st->it[st->n++];
        const uint8_t *r = b->rec;
        it->b = b;
        it->level = ri32(r);
        for (int k = 0; k < 4; k++)
            it->r[k] = ri32(r + 4 + 4 * k);
        it->vis0 = it->vis = ri32(r + 0x14) != 0;
        it->follow = ri32(r + 0x18) != 0;
        it->step = ri32(r + 0x1c);
        it->scrolls = ri32(r + 0x20) != 0;
        it->mouse0 = it->mouse = ri32(r + 0x24) != 0;
        for (int k = 0; k < 3; k++) {
            it->trans[k] = ri32(r + 0x2c + 12 * k);
            it->ink[k] = (uint32_t)ri32(r + 0x30 + 12 * k);
        }
        raster_font_from_logfont(&it->lf, r + 0x1f0);
        it->lineh = ri32(r + 0x234);
        it->cur = -1;
        it->target = -1;
        it->height = ri32(r + 0x250);
        it->text = malloc(b->text_len + 1);
        if (!it->text)
            return -1;
        memcpy(it->text, b->text, b->text_len);
        it->text[b->text_len] = 0;
        if (b->sub) {
            it->nmarks = b->table10 ? (int32_t)b->nmarks : 0;
            it->total = ri32(b->sub + 0x2c);
        }
        if (b->format && b->format_len >= 22) {
            it->channels = ru16(b->format + 2);
            it->rate = ri32(b->format + 4);
            it->block = ru16(b->format + 12);
            it->spb = ru16(b->format + 18);
        }
    }
    return 0;
}

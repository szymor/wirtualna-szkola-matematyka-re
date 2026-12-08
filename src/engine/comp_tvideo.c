/* SPDX-License-Identifier: GPL-3.0-or-later
 * TransparentVideoHolder (docs/components.md §TransparentVideoHolder). Addresses are in
 * TransparentVideoHolder.dll. Media: Board Video File (docs/formats/bvf.md).
 *
 * Record fields used: +0x70 transparent flag, +0x74 transparent colour, +0x7c frame time (ms),
 * +0x80/+0x84 size, +0x8c frame count, +0x500/+0x504 initial "show last / first frame",
 * +0x508/+0x50c initial position, +0x510 initial depth. */
#include "engine/comp.h"
#include "engine/mixer.h"
#include "formats/bvf.h"

#include <stdlib.h>
#include <string.h>

static int32_t ri32(const uint8_t *p) { return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); }

typedef struct {
    const BdfTVideo *v;
    int32_t x, y, depth;          /* +0x54c, +0x550, +0x554 */
    int show_last, show_first;    /* +0x4e8, +0x4ec */
    int finished;                 /* +0x4f0 */
    uint8_t *last;                /* +0x564: the last picture shown (top-down), or NULL */
} TVid;

typedef struct {
    TVid *t;
    int n;
    int cur;                      /* +0xd8 playing video, -1 */
    BvfDecoder dec;
    int dec_open;
    uint64_t start;
    uint32_t shown, nframes, frame_ms;
    int16_t *audio;
    uint32_t voice;
    int pressed, hovered;         /* +0x374, +0x378: -1 */
} TVState;

static int32_t rec(const TVid *t, int off) { return ri32(t->v->rec + off); }

typedef struct {
    uint8_t *buf;
    size_t len, cap;
} Bytes;

static void append(void *ud, const uint8_t *pcm, size_t n)
{
    Bytes *b = ud;
    if (b->len + n > b->cap) {
        size_t c = b->cap ? b->cap * 2 : 65536;
        while (c < b->len + n)
            c *= 2;
        uint8_t *q = realloc(b->buf, c);
        if (!q)
            return;
        b->buf = q;
        b->cap = c;
    }
    memcpy(b->buf + b->len, pcm, n);
    b->len += n;
}

/* The soundtrack: one-second PCM chunks interleaved with the frames (rec +0x90/+0x94/+0x98). */
static void start_audio(Engine *e, TVState *st, const TVid *t)
{
    int rate = rec(t, 0x90), bits = rec(t, 0x94), ch = rec(t, 0x98);
    if (rate <= 0 || bits != 16 || ch < 1)
        return;
    BvfDecoder d;
    char err[128];
    if (bvf_open(&d, t->v->stream, t->v->stream_len, t->v->rec, err, sizeof err) != 0)
        return;
    Bytes b = {NULL, 0, 0};
    while (bvf_next(&d, append, &b, err, sizeof err) == 1)
        ;
    bvf_close(&d);
    if (!b.len) {
        free(b.buf);
        return;
    }
    st->audio = (int16_t *)b.buf;
    st->voice = mixer_play(engine_mixer(e), st->audio, (uint32_t)(b.len / (2u * (uint32_t)ch)), ch, rate, 0);
    mixer_delay(engine_mixer(e), st->voice, engine_now(e)); /* after a fade: engine.md §Fades */
    engine_logf(e, "sound start video %zu bytes %u ms", b.len,
                (unsigned)((uint64_t)b.len / (2u * (unsigned)ch) * 1000u / (unsigned)rate));
}

static void close_playback(Engine *e, TVState *st)
{
    if (st->voice)
        mixer_stop(engine_mixer(e), st->voice);
    st->voice = 0;
    free(st->audio);
    st->audio = NULL;
    if (st->dec_open)
        bvf_close(&st->dec);
    st->dec_open = 0;
}

/* Stop [code 0x10007570]: the picture shown last stays as the "last frame". Returns 1 if a video
 * was playing. */
static int stop_current(Engine *e, TVState *st)
{
    if (st->cur < 0)
        return 0;
    TVid *t = &st->t[st->cur];
    if (st->dec_open && st->shown) {
        size_t n = (size_t)st->dec.width * st->dec.height;
        uint8_t *c = realloc(t->last, n);
        if (c) {
            memcpy(c, st->dec.canvas, n);
            t->last = c;
        }
    }
    t->finished = 1;
    close_playback(e, st);
    st->cur = -1;
    return 1;
}

static void tv_activate(Engine *e, Comp *c) /* [code 0x10006bf0] */
{
    TVState *st = c->st;
    stop_current(e, st);
    for (int i = 0; i < st->n; i++) {
        TVid *t = &st->t[i];
        t->depth = rec(t, 0x510);
        t->show_last = rec(t, 0x500);
        t->show_first = rec(t, 0x504);
        t->x = rec(t, 0x508);
        t->y = rec(t, 0x50c);
        t->finished = 0;
        free(t->last);
        t->last = NULL;
    }
}

static void tv_depth_range(const Comp *c, int *lo, int *hi) /* [code 0x10006720] */
{
    const TVState *st = c->st;
    *lo = 100000;
    *hi = 0;
    for (int i = 0; i < st->n; i++) {
        if (st->t[i].depth < *lo)
            *lo = st->t[i].depth;
        if (st->t[i].depth > *hi)
            *hi = st->t[i].depth;
    }
    if (*lo == 100000 && *hi == 0)
        *lo = *hi = -1;
}

static void blit_topdown(uint8_t *frame, int dx, int dy, const uint8_t *src, int w, int h, int key)
{
    for (int y = 0; y < h; y++) {
        int ty = dy + y;
        if (ty < 0 || ty >= FRAME_H)
            continue;
        for (int x = 0; x < w; x++) {
            int tx = dx + x;
            uint8_t p = src[(size_t)y * (size_t)w + (size_t)x];
            if (tx >= 0 && tx < FRAME_W && (key >= 0x100 || p != (uint8_t)key))
                frame[ty * FRAME_W + tx] = p;
        }
    }
}

/* Draw [code 0x100067a0]: the playing video's picture; otherwise the first frame (stored bitmap)
 * if "show first" and not finished, or the last picture if finished and "show last". */
static void tv_draw(Engine *e, Comp *c, uint8_t *frame, int level)
{
    (void)e;
    TVState *st = c->st;
    for (int i = 0; i < st->n; i++) {
        const TVid *t = &st->t[i];
        if (t->depth != level)
            continue;
        int w = rec(t, 0x80), h = rec(t, 0x84);
        int key = rec(t, 0x70) ? (int)t->v->rec[0x74] : 1000;
        if (i == st->cur) {
            if (st->dec_open && st->shown)
                blit_topdown(frame, t->x, t->y, st->dec.canvas, (int)st->dec.width, (int)st->dec.height, key);
        } else if (!t->finished) {
            if (t->show_first && t->v->bitmap)
                blit8(frame, t->x, t->y, t->v->bitmap, 0, w, h, (w + 3) & ~3, key);
        } else if (t->show_last && t->last) {
            blit_topdown(frame, t->x, t->y, t->last, w, h, key);
        }
    }
}

static void tv_tick(Engine *e, Comp *c, uint32_t now)
{
    TVState *st = c->st;
    if (st->cur < 0 || !st->dec_open)
        return;
    uint64_t t = now >= st->start ? now - st->start : 0;
    uint32_t want = (uint32_t)(t / (st->frame_ms ? st->frame_ms : 100)) + 1;
    char err[128];
    while (st->shown < want && st->shown < st->nframes) {
        if (bvf_next(&st->dec, NULL, NULL, err, sizeof err) != 1) {
            st->nframes = st->shown;
            break;
        }
        st->shown++;
    }
    if (t >= (uint64_t)st->nframes * st->frame_ms) {
        int i = st->cur;
        stop_current(e, st);
        int32_t a = i;
        engine_fire(e, c, "TheEnd", &a, 1);
    }
}

static int tv_call(Engine *e, Comp *c, const char *m, Value *args, int nargs)
{
    TVState *st = c->st;
    int32_t i = nargs > 0 ? value_int(&args[0]) : -1;
    TVid *t = i >= 0 && i < st->n ? &st->t[i] : NULL;
    if (strcmp(m, "Play") == 0) { /* [code 0x10007490] */
        if (!t)
            return 1;
        stop_current(e, st); /* no TheEnd */
        t->show_last = rec(t, 0x500);
        t->show_first = rec(t, 0x504);
        char err[128];
        if (bvf_open(&st->dec, t->v->stream, t->v->stream_len, t->v->rec, err, sizeof err) != 0) {
            engine_log(e, "%s: video %d: %s", c->bc->name, i, err);
            return 1;
        }
        st->dec_open = 1;
        st->cur = i;
        st->start = engine_now(e);
        st->shown = 0;
        st->nframes = st->dec.nframes;
        st->frame_ms = (uint32_t)(rec(t, 0x7c) > 0 ? rec(t, 0x7c) : 100);
        t->finished = 0;
        start_audio(e, st, t);
        /* the second argument is the soundtrack's volume: IDirectSoundBuffer::SetVolume
         * [code 0x10009730, vtable +0x3c], hundredths of dB. Play(i, -10000) is silent: the robot's
         * talking loop and page16/PAGE5C's videos, whose soundtracks are filled with 0x80 bytes (a
         * constant -32640 as 16-bit samples) and would otherwise push every sound into clipping.
         * DirectSound refuses values outside -10000..0 and keeps full volume. */
        int32_t vol = nargs > 1 ? value_int(&args[1]) : 0;
        if (st->voice && vol < 0 && vol >= -10000)
            mixer_set(engine_mixer(e), st->voice, vol, 0, 0);
    } else if (strcmp(m, "Stop") == 0) { /* [code 0x10007600]: fires TheEnd */
        int cur = st->cur;
        if (stop_current(e, st)) {
            int32_t a = cur;
            engine_fire(e, c, "TheEnd", &a, 1);
        }
    } else if (strcmp(m, "ShowFirsLastVideoFrame") == 0) { /* [code 0x10007f90] */
        if (t) {
            if (!rec(t, 0x500) && t->finished)
                t->finished = 0;
            t->show_last = t->show_first = 1;
        }
    } else if (strcmp(m, "HideFirsLastVideoFrame") == 0) { /* [code 0x10008070] */
        if (t)
            t->show_last = t->show_first = 0;
    } else if (strcmp(m, "ResetVideo") == 0) { /* [code 0x100081b0]: Stop, then the first frame */
        if (t) {
            int cur = st->cur;
            if (stop_current(e, st)) {
                int32_t a = cur;
                engine_fire(e, c, "TheEnd", &a, 1);
            }
            t->show_last = 0;
            t->show_first = 1;
            t->finished = 0;
        }
    } else if (strcmp(m, "MoveTo") == 0) {
        if (t && nargs >= 3) {
            t->x = value_int(&args[1]);
            t->y = value_int(&args[2]);
        }
    } else if (strcmp(m, "SetDeep") == 0) {
        if (t && nargs >= 2)
            t->depth = value_int(&args[1]);
    } else if (strcmp(m, "GetPosition") == 0) {
        if (nargs >= 4) {
            value_set_ref(&args[1], t ? t->x : 0);
            value_set_ref(&args[2], t ? t->y : 0);
            value_set_ref(&args[3], t ? t->depth : 0);
        }
    } else if (strcmp(m, "GetDeep") == 0) {
        if (nargs >= 2)
            value_set_ref(&args[1], t ? t->depth : 0);
    } else {
        return 0;
    }
    return 1;
}

static void tv_free(Comp *c)
{
    TVState *st = c->st;
    if (st) {
        if (st->dec_open)
            bvf_close(&st->dec);
        free(st->audio);
        for (int i = 0; i < st->n; i++)
            free(st->t[i].last);
        free(st->t);
    }
    free(st);
    c->st = NULL;
}

void tvideo_stop_voices(Engine *e, Comp *c)
{
    TVState *st = c->st;
    if (st)
        close_playback(e, st), st->cur = -1;
}

/* ------------------------------------------------------------------ mouse ------------------ */

/* The pixel test of the mouse handlers: with the transparent colour on (rec+0x70) and the pixel
 * test flag (rec+0x4fc), a point on the transparent colour misses. The picture is the one drawn:
 * the playing frame, the last picture once finished (+0x564), else the first frame (+0x560); with
 * no picture the point hits. `playing_hits`: the move handler takes a playing video untested. */
static int tv_pixel(const TVState *st, int i, int x, int y, int playing_hits)
{
    const TVid *t = &st->t[i];
    if (!rec(t, 0x70) || !rec(t, 0x4fc))
        return 1;
    int w = rec(t, 0x80), h = rec(t, 0x84), rx = x - t->x, ry = y - t->y;
    uint8_t key = t->v->rec[0x74], p;
    if (i == st->cur) {
        if (playing_hits || !st->dec_open || !st->shown) /* [+0xa4]->+0x6c: no picture yet */
            return 1;
        p = st->dec.canvas[(size_t)ry * st->dec.width + (size_t)rx];
    } else if (t->finished) {
        if (!t->last)
            return 1;
        p = t->last[(size_t)ry * (size_t)w + (size_t)rx];
    } else {
        if (!t->v->bitmap)
            return 1;
        p = t->v->bitmap[(size_t)(h - 1 - ry) * (size_t)((w + 3) & ~3) + (size_t)rx];
    }
    return p != key;
}

static int in_rect(const TVid *t, int x, int y)
{
    return x >= t->x && x < t->x + rec(t, 0x80) && y >= t->y && y < t->y + rec(t, 0x84);
}

/* Button down [code 0x10007640], player mode: from the last video, one at this depth that is
 * drawn (playing, or its first frame shown, or finished with its last shown), hit (rectangle,
 * then the pixel test) and taking mouse events (rec+0x4f8) gets MouseClickOnDown(i) and takes the
 * click; its button up [0x10007860] gets MouseClickOnUp(i). */
static int tv_button_down(Engine *e, Comp *c, int x, int y, int level)
{
    TVState *st = c->st;
    for (int i = st->n - 1; i >= 0; i--) {
        const TVid *t = &st->t[i];
        if (t->depth != level)
            continue;
        if (i != st->cur && !(t->show_last && t->finished) && !t->show_first)
            continue;
        if (!in_rect(t, x, y) || !rec(t, 0x4f8) || !tv_pixel(st, i, x, y, 0))
            continue;
        st->pressed = i;
        int32_t a = i;
        engine_fire(e, c, "MouseClickOnDown", &a, 1);
        return 1;
    }
    return 0;
}

static void tv_button_up(Engine *e, Comp *c, int x, int y)
{
    (void)x, (void)y;
    TVState *st = c->st;
    if (st->pressed >= 0) {
        int32_t a = st->pressed;
        st->pressed = -1;
        engine_fire(e, c, "MouseClickOnUp", &a, 1);
    }
}

/* Mouse move [code 0x100078c0], player mode: from the last video, one taking mouse events
 * (+0x4f8) at this depth whose first frame is shown or that finished with its last shown, with
 * hover events (+0x4f4), hit (rectangle; the pixel test unless it plays); a new one releases the
 * host's hover and gets MouseMoveIn(i). Leave [0x10007c30]: MouseMoveOut(hovered). */
static int tv_mouse_move(Engine *e, Comp *c, int x, int y, int level)
{
    TVState *st = c->st;
    for (int i = st->n - 1; i >= 0; i--) {
        const TVid *t = &st->t[i];
        if (!rec(t, 0x4f8) || t->depth != level)
            continue;
        if (!t->show_first && !(t->show_last && t->finished))
            continue;
        if (!rec(t, 0x4f4) || !in_rect(t, x, y) || !tv_pixel(st, i, x, y, 1))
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

static void tv_mouse_leave(Engine *e, Comp *c)
{
    TVState *st = c->st;
    if (st->hovered >= 0) {
        int32_t a = st->hovered;
        st->hovered = -1;
        engine_fire(e, c, "MouseMoveOut", &a, 1);
    }
}

const CompOps tvideo_ops = {tv_activate,    tv_depth_range, tv_draw, tv_tick, tv_mouse_move, tv_mouse_leave,
                            tv_button_down, tv_button_up,   NULL,    NULL,    tv_call,       tv_free,
                            NULL,           NULL};

int tvideo_create(Comp *c)
{
    const BdfPage *pg = c->src;
    TVState *st = calloc(1, sizeof *st);
    if (!st)
        return -1;
    st->t = calloc(pg->ntvideos + 1, sizeof *st->t);
    if (!st->t) {
        free(st);
        return -1;
    }
    for (size_t i = 0; i < pg->ntvideos; i++)
        if (pg->tvideos[i].comp == c->index)
            st->t[st->n++].v = &pg->tvideos[i];
    st->cur = -1;
    st->pressed = st->hovered = -1;
    c->st = st;
    c->ops = &tvideo_ops;
    return 0;
}

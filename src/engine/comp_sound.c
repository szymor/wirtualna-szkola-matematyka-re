/* SPDX-License-Identifier: GPL-3.0-or-later
 * AudioHolder ("Sound_Holder", RIFF WAVE sounds) and Sound (raw PCM / MS-ADPCM sounds)
 * (docs/components.md §Sounds). Addresses are in AudioHolder.dll unless noted.
 *
 * One DirectSound buffer per sound: a sound is a single voice. The original polls its buffers
 * on a 100 ms window timer that runs while any sound plays; a buffer that has stopped is released
 * there, which fires EndPlaySound(i). */
#include "engine/comp.h"
#include "engine/mixer.h"

#include <stdlib.h>
#include <string.h>

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

typedef struct {
    int16_t *owned;      /* decoded MS-ADPCM, or NULL */
    const int16_t *pcm;
    uint32_t frames;
    int channels, rate;
    int loop;            /* AudioHolder record +0x00, Sound record +0x04 */
    uint32_t voice;      /* mixer handle while the "buffer" exists */
} Snd;

typedef struct {
    Snd *s;
    int n;
    int events;          /* +0x34 set by Activate */
    int count;           /* +0x230 buffers alive */
    uint64_t timer_next; /* 0 = timer off */
} SoundState;

/* MS-ADPCM (format tag 2) to 16-bit PCM. */
int16_t *msadpcm_decode(const uint8_t *data, uint32_t len, const uint8_t *fmt, uint32_t fl, uint32_t *frames_out)
{
    static const int adapt[16] = {230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230};
    static const int coef_std[7][2] = {{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}};
    int ch = rd16(fmt + 2), block = rd16(fmt + 12);
    if (ch < 1 || ch > 2 || block < 7 * ch || fl < 22)
        return NULL;
    int spb = rd16(fmt + 18); /* samples per block */
    int ncoef = fl >= 22 ? rd16(fmt + 20) : 7;
    int coef[32][2];
    for (int i = 0; i < 32; i++) {
        coef[i][0] = coef_std[i % 7][0];
        coef[i][1] = coef_std[i % 7][1];
    }
    for (int i = 0; i < ncoef && i < 32 && 22u + 4u * (uint32_t)i + 4 <= fl; i++) {
        coef[i][0] = (int16_t)rd16(fmt + 22 + 4 * i);
        coef[i][1] = (int16_t)rd16(fmt + 24 + 4 * i);
    }
    uint32_t nblocks = (len + (uint32_t)block - 1) / (uint32_t)block;
    int16_t *out = malloc((size_t)nblocks * (size_t)spb * (size_t)ch * sizeof *out + 4);
    if (!out)
        return NULL;
    uint32_t total = 0;
    for (uint32_t b = 0; b < nblocks; b++) {
        const uint8_t *p = data + (size_t)b * (size_t)block;
        uint32_t avail = len - b * (uint32_t)block < (uint32_t)block ? len - b * (uint32_t)block : (uint32_t)block;
        if (avail < 7u * (uint32_t)ch)
            break;
        int pred[2], delta[2], s1[2], s2[2];
        for (int c = 0; c < ch; c++)
            pred[c] = p[c] < 32 ? p[c] : 0;
        for (int c = 0; c < ch; c++)
            delta[c] = (int16_t)rd16(p + ch + 2 * c);
        for (int c = 0; c < ch; c++)
            s1[c] = (int16_t)rd16(p + 3 * ch + 2 * c);
        for (int c = 0; c < ch; c++)
            s2[c] = (int16_t)rd16(p + 5 * ch + 2 * c);
        int16_t *o = out + (size_t)total * (size_t)ch;
        for (int c = 0; c < ch; c++)
            o[c] = (int16_t)s2[c];
        for (int c = 0; c < ch; c++)
            o[ch + c] = (int16_t)s1[c];
        uint32_t nf = 2;
        uint32_t nibbles = (avail - 7u * (uint32_t)ch) * 2;
        for (uint32_t k = 0; k < nibbles && nf < (uint32_t)spb; k++) {
            int c = ch == 2 ? (int)(k & 1) : 0;
            int nib = (p[7 * ch + k / 2] >> ((k & 1) ? 0 : 4)) & 15;
            int sn = nib >= 8 ? nib - 16 : nib;
            int pr = (s1[c] * coef[pred[c]][0] + s2[c] * coef[pred[c]][1]) / 256 + sn * delta[c];
            pr = pr > 32767 ? 32767 : pr < -32768 ? -32768 : pr;
            s2[c] = s1[c];
            s1[c] = pr;
            delta[c] = delta[c] * adapt[nib] / 256;
            if (delta[c] < 16)
                delta[c] = 16;
            o[nf * (uint32_t)ch + (uint32_t)c] = (int16_t)pr;
            if (c == ch - 1)
                nf++;
        }
        total += nf;
    }
    *frames_out = total;
    return out;
}

static void release(Engine *e, Comp *c, int i, int fire) /* [code 0x10002cb0] */
{
    SoundState *st = c->st;
    Snd *s = &st->s[i];
    if (!s->voice)
        return;
    mixer_stop(engine_mixer(e), s->voice);
    s->voice = 0;
    if (--st->count == 0)
        st->timer_next = 0;
    if (fire && st->events) {
        int32_t a = i;
        engine_fire(e, c, "EndPlaySound", &a, 1);
    }
}

/* Play [code 0x10002790]: a sound still playing starts again from the beginning; a stopped buffer
 * not yet released by the timer is left alone; otherwise a new buffer plays (looping if the record
 * says so). */
static int play(Engine *e, Comp *c, int i)
{
    SoundState *st = c->st;
    if (i < 0 || i >= st->n || !engine_dsound(e))
        return 0;
    Snd *s = &st->s[i];
    Mixer *m = engine_mixer(e);
    if (s->voice) {
        if (mixer_playing(m, s->voice, engine_now(e))) {
            mixer_rewind(m, s->voice);
            mixer_delay(m, s->voice, engine_now(e));
            engine_logf(e, "sound start %d %u bytes%s (rewound)", i, s->frames * (uint32_t)s->channels * 2u,
                        s->loop ? " loop" : "");
        }
        return 1;
    }
    if (!s->pcm || !s->frames)
        return 0;
    s->voice = mixer_play(m, s->pcm, s->frames, s->channels, s->rate, s->loop);
    if (!s->voice)
        return 0;
    mixer_delay(m, s->voice, engine_now(e)); /* after a fade the handler is on: engine.md §Fades */
    engine_logf(e, "sound start %d %u bytes%s", i, s->frames * (uint32_t)s->channels * 2u, s->loop ? " loop" : "");
    if (st->count++ == 0)
        st->timer_next = (uint64_t)engine_now(e) + 100;
    return 1;
}

static void so_activate(Engine *e, Comp *c) /* [code 0x10002000] */
{
    (void)e;
    SoundState *st = c->st;
    st->events = 1;
}

static void so_tick(Engine *e, Comp *c, uint32_t now)
{
    SoundState *st = c->st;
    while (st->timer_next && now >= st->timer_next) {
        st->timer_next += 100;
        for (int i = 0; i < st->n; i++)
            if (st->s[i].voice && !mixer_playing(engine_mixer(e), st->s[i].voice, now))
                release(e, c, i, 1);
    }
}

static void clamp_params(int32_t *vol, int32_t *pan, int32_t *freq)
{
    if (*freq < 100 || *freq > 100000)
        *freq = 0;
    if (*vol > 0 || *vol < -10000)
        *vol = 0;
    if (*pan < -10000 || *pan > 10000)
        *pan = 0;
}

static int so_call(Engine *e, Comp *c, const char *m, Value *args, int nargs)
{
    SoundState *st = c->st;
    int32_t i = nargs > 0 ? value_int(&args[0]) : -1;
    int32_t vol = nargs > 1 ? value_int(&args[1]) : 0, pan = nargs > 2 ? value_int(&args[2]) : 0,
            freq = nargs > 3 ? value_int(&args[3]) : 0;
    if (strcmp(m, "PlayDSound") == 0) {
        play(e, c, i);
    } else if (strcmp(m, "PlayDSoundEx") == 0) { /* [code 0x10003190]: play, then parameters */
        clamp_params(&vol, &pan, &freq);
        if (play(e, c, i))
            mixer_set(engine_mixer(e), st->s[i].voice, vol, pan, (uint32_t)freq);
    } else if (strcmp(m, "SetPlayDSoundParameters") == 0) { /* [code 0x10003240] */
        clamp_params(&vol, &pan, &freq);
        if (i >= 0 && i < st->n && st->s[i].voice)
            mixer_set(engine_mixer(e), st->s[i].voice, vol, pan, (uint32_t)freq);
    } else if (strcmp(m, "Stop") == 0) { /* [code 0x100032f0] */
        if (i >= 0 && i < st->n)
            release(e, c, i, 1);
    } else if (strcmp(m, "StopAll") == 0) {
        for (int k = 0; k < st->n; k++)
            release(e, c, k, 1);
    } else {
        return 0; /* Sound: PlayExtern, PlayExternEx */
    }
    return 1;
}

static void so_free(Comp *c)
{
    SoundState *st = c->st;
    if (st) {
        for (int i = 0; i < st->n; i++)
            free(st->s[i].owned);
        free(st->s);
    }
    free(st);
    c->st = NULL;
}

/* The voices of a component that goes away are stopped by the engine (engine_stop_voices). */
void sound_stop_voices(Engine *e, Comp *c)
{
    SoundState *st = c->st;
    if (!st)
        return;
    for (int i = 0; i < st->n; i++)
        if (st->s[i].voice) {
            mixer_stop(engine_mixer(e), st->s[i].voice);
            st->s[i].voice = 0;
        }
    st->count = 0;
    st->timer_next = 0;
}

const CompOps sound_ops = {so_activate, NULL, NULL, so_tick, NULL, NULL, NULL, NULL, NULL, NULL, so_call, so_free, NULL, NULL};

int sound_create(Comp *c)
{
    const BdfPage *pg = c->src;
    SoundState *st = calloc(1, sizeof *st);
    if (!st)
        return -1;
    st->s = calloc(pg->nsounds + 1, sizeof *st->s);
    if (!st->s) {
        free(st);
        return -1;
    }
    for (size_t k = 0; k < pg->nsounds; k++) {
        const BdfSound *b = &pg->sounds[k];
        if (b->comp != c->index)
            continue;
        Snd *s = &st->s[st->n++];
        uint16_t tag = rd16(b->format);
        s->channels = rd16(b->format + 2);
        s->rate = (int)rd32(b->format + 4);
        /* the loop flag: AudioHolder +0x00; Sound.dll +0x04, its +0x00 is a stale pointer
         * [Sound.dll 0x10002ec0: IDirectSoundBuffer::Play with DSBPLAY_LOOPING if +0x04] */
        s->loop = rd32(b->rec + (strcmp(c->bc->cls, "Sound") == 0 ? 4 : 0)) != 0;
        if (tag == 1 && rd16(b->format + 14) == 16) {
            s->frames = b->data_len / (2u * (uint32_t)(s->channels ? s->channels : 1));
            s->owned = malloc((size_t)s->frames * (size_t)(s->channels ? s->channels : 1) * 2 + 2);
            if (s->owned) /* copied: the page data may be unaligned; little-endian host assumed */
                memcpy(s->owned, b->data, (size_t)s->frames * (size_t)(s->channels ? s->channels : 1) * 2);
            s->pcm = s->owned;
        } else if (tag == 2) {
            s->owned = msadpcm_decode(b->data, b->data_len, b->format, b->format_len, &s->frames);
            s->pcm = s->owned;
        }
    }
    c->st = st;
    c->ops = &sound_ops;
    return 0;
}

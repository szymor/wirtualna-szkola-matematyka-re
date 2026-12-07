/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "engine/mixer.h"

#include <math.h>
#include <string.h>

static Voice *get(Mixer *m, uint32_t h)
{
    for (int i = 0; i < MIXER_VOICES; i++)
        if (m->v[i].used && m->v[i].serial == h)
            return &m->v[i];
    return NULL;
}

uint32_t mixer_play(Mixer *m, const int16_t *pcm, uint32_t frames, int channels, int rate, int loop)
{
    for (int i = 0; i < MIXER_VOICES; i++) {
        Voice *v = &m->v[i];
        if (v->used)
            continue;
        memset(v, 0, sizeof *v);
        v->used = v->playing = 1;
        v->loop = loop;
        v->pcm = pcm;
        v->frames = frames;
        v->channels = channels < 1 ? 1 : channels;
        v->rate = rate > 0 ? rate : 22050;
        v->serial = ++m->serial ? m->serial : ++m->serial;
        return v->serial;
    }
    return 0;
}

void mixer_stop(Mixer *m, uint32_t h)
{
    Voice *v = get(m, h);
    if (v)
        memset(v, 0, sizeof *v);
}

void mixer_delay(Mixer *m, uint32_t h, uint64_t ms)
{
    Voice *v = get(m, h);
    if (v)
        v->start = ms * MIXER_RATE / 1000;
}

void mixer_stop_all(Mixer *m)
{
    for (int i = 0; i < MIXER_VOICES; i++)
        memset(&m->v[i], 0, sizeof m->v[i]);
}

void mixer_rewind(Mixer *m, uint32_t h)
{
    Voice *v = get(m, h);
    if (v) {
        v->pos = 0;
        v->playing = 1;
        v->end_at = 0;
    }
}

void mixer_set(Mixer *m, uint32_t h, int32_t volume, int32_t pan, uint32_t freq)
{
    Voice *v = get(m, h);
    if (v) {
        v->volume = volume;
        v->pan = pan;
        v->freq = freq;
    }
}

int mixer_playing(const Mixer *m, uint32_t h, uint64_t now_ms)
{
    for (int i = 0; i < MIXER_VOICES; i++) {
        const Voice *v = &m->v[i];
        if (v->used && v->serial == h)
            return v->playing || (v->end_at && now_ms < v->end_at);
    }
    return 0;
}

static double gain_db100(int32_t att) { return att >= 0 ? 1.0 : att <= -10000 ? 0.0 : pow(10.0, att / 2000.0); }

size_t mixer_render(Mixer *m, uint64_t until_ms, int16_t *out, size_t cap)
{
    uint64_t target = until_ms * MIXER_RATE / 1000;
    if (target <= m->cursor)
        return 0;
    size_t n = (size_t)(target - m->cursor);
    if (n > cap)
        n = cap;
    static float acc[2 * 8192];
    size_t done = 0;
    while (done < n) {
        size_t k = n - done < 8192 ? n - done : 8192;
        memset(acc, 0, 2 * k * sizeof acc[0]);
        for (int i = 0; i < MIXER_VOICES; i++) {
            Voice *v = &m->v[i];
            if (!v->used || !v->playing || !v->frames)
                continue;
            double g = gain_db100(v->volume);
            double gl = g * (v->pan > 0 ? gain_db100(-v->pan) : 1.0);
            double gr = g * (v->pan < 0 ? gain_db100(v->pan) : 1.0);
            double step = (double)(v->freq ? v->freq : (uint32_t)v->rate) / MIXER_RATE;
            for (size_t f = 0; f < k; f++) {
                if (m->cursor + done + f < v->start)
                    continue;
                if (v->pos >= v->frames) {
                    if (v->loop) {
                        v->pos -= v->frames;
                    } else {
                        v->playing = 0;
                        v->end_at = (m->cursor + done + f) * 1000 / MIXER_RATE;
                        if (!v->end_at)
                            v->end_at = 1;
                        break;
                    }
                }
                uint32_t p = (uint32_t)v->pos;
                const int16_t *s = v->pcm + (size_t)p * (size_t)v->channels;
                float l = s[0], r = v->channels > 1 ? s[1] : s[0];
                acc[2 * f] += (float)(l * gl);
                acc[2 * f + 1] += (float)(r * gr);
                v->pos += step;
            }
        }
        if (out)
            for (size_t f = 0; f < 2 * k; f++) {
                float x = acc[f];
                out[2 * done + f] = (int16_t)(x > 32767.f ? 32767 : x < -32768.f ? -32768 : x);
            }
        done += k;
    }
    m->cursor += n;
    return n;
}

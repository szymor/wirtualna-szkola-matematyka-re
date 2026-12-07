/* Software mixer standing in for DirectSound (and the MCI movie sound): voices over 16-bit PCM,
 * DirectSound volume/pan/frequency semantics, rendered on the engine's clock.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef WSM_ENGINE_MIXER_H
#define WSM_ENGINE_MIXER_H

#include <stddef.h>
#include <stdint.h>

#define MIXER_RATE 44100 /* output: stereo, signed 16-bit */
#define MIXER_VOICES 64

typedef struct {
    int used, playing, loop;
    const int16_t *pcm; /* interleaved frames */
    uint32_t frames;
    int channels, rate;
    int32_t volume, pan; /* DirectSound: hundredths of a dB (<= 0), -10000..10000 */
    uint32_t freq;       /* 0 = the data's own rate */
    double pos;          /* in source frames */
    uint64_t end_at;     /* engine time when a non-looping voice ran out (0 = not yet) */
    uint64_t start;      /* output frame before which the voice is silent (mixer_delay) */
    uint32_t serial;
} Voice;

typedef struct {
    Voice v[MIXER_VOICES];
    uint64_t cursor; /* engine time (ms * MIXER_RATE / 1000 frames) rendered so far, in frames */
    uint32_t serial;
} Mixer;

/* Returns a handle (> 0) or 0 if no voice is free. */
uint32_t mixer_play(Mixer *m, const int16_t *pcm, uint32_t frames, int channels, int rate, int loop);
void mixer_stop(Mixer *m, uint32_t h);
void mixer_stop_all(Mixer *m);
void mixer_rewind(Mixer *m, uint32_t h);
/* The voice starts no earlier than engine time `ms` (a sound started by a script statement that
 * the original runs after a blocking fade). A time already rendered changes nothing. */
void mixer_delay(Mixer *m, uint32_t h, uint64_t ms);
void mixer_set(Mixer *m, uint32_t h, int32_t volume, int32_t pan, uint32_t freq);
/* Playing as far as the engine clock `now_ms` is concerned. */
int mixer_playing(const Mixer *m, uint32_t h, uint64_t now_ms);
/* Renders frames for engine time up to `until_ms` into out (stereo); returns the frame count.
 * `cap` is the capacity of out in frames. */
size_t mixer_render(Mixer *m, uint64_t until_ms, int16_t *out, size_t cap);

#endif

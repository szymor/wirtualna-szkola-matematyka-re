/* Minimal AVI (RIFF) reader for the disc's movies (V1–V9.AVI): one video stream (Indeo 3, IV32)
 * and one PCM audio stream, chunks listed by the idx1 index. Spec: docs/formats/avi.md.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * All pointers point into the caller's buffer, which must outlive the AviFile. */
#ifndef WSM_MEDIA_AVI_H
#define WSM_MEDIA_AVI_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    const uint8_t *data;
    uint32_t len;
} AviChunk;

typedef struct {
    uint32_t usec_per_frame;     /* avih dwMicroSecPerFrame */
    uint32_t width, height;      /* video BITMAPINFOHEADER */
    char fourcc[5];              /* video compression, e.g. "IV32" */
    const uint8_t *bih;          /* BITMAPINFOHEADER (strf of the video stream) */
    uint32_t bih_len;
    uint32_t audio_rate, audio_channels, audio_bits; /* WAVEFORMATEX (PCM only); rate 0 = none */
    AviChunk *frames;            /* video chunks in order (len 0 = repeat the previous frame) */
    size_t nframes;
    AviChunk *audio;             /* audio chunks in order */
    size_t naudio;
} AviFile;

/* Returns 0 on success; otherwise fills err. */
int avi_open(AviFile *a, const uint8_t *data, size_t len, char *err, size_t errlen);
void avi_close(AviFile *a);

#endif

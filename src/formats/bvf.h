/* "Board Video File": the media of TransparentVideoHolder. Spec: docs/formats/bvf.md.
 * Python reference: tools/bvf.py.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef WSM_FORMATS_BVF_H
#define WSM_FORMATS_BVF_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    const uint8_t *stream;
    size_t len;
    uint32_t width, height, nframes;
    size_t pos;   /* next chunk */
    uint32_t frame; /* frames decoded so far */
    uint8_t *canvas; /* width x height, top-down, persists between frames */
} BvfDecoder;

/* Checks the header against the component record (geometry, frame count). */
int bvf_open(BvfDecoder *v, const uint8_t *stream, size_t len, const uint8_t *rec, char *err, size_t errlen);
/* Decodes up to and including the next video frame; audio chunks met on the way are passed to
 * on_audio (may be NULL). Returns 1 = frame ready in v->canvas, 0 = end of stream, -1 = error. */
int bvf_next(BvfDecoder *v, void (*on_audio)(void *ud, const uint8_t *pcm, size_t n), void *ud,
             char *err, size_t errlen);
void bvf_close(BvfDecoder *v);

#endif

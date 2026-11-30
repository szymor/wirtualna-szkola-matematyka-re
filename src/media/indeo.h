/* Indeo Video 3 (IV32) frames → RGB, through libavcodec (LGPL; docs/PORTING_PLAN.md D3).
 * Without libavcodec (WSM_HAVE_AVCODEC undefined) indeo_new fails and callers show black.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef WSM_MEDIA_INDEO_H
#define WSM_MEDIA_INDEO_H

#include <stddef.h>
#include <stdint.h>

typedef struct IndeoDecoder IndeoDecoder;

IndeoDecoder *indeo_new(uint32_t width, uint32_t height, char *err, size_t errlen);
/* Decodes one chunk into rgb (width*height*3, top-down). A zero-length chunk keeps the previous
 * picture. Returns 0 on success. */
int indeo_decode(IndeoDecoder *d, const uint8_t *chunk, uint32_t len, uint8_t *rgb);
void indeo_free(IndeoDecoder *d);

#endif

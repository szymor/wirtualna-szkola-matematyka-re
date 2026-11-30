/* SPDX-License-Identifier: GPL-3.0-or-later
 * Board Video File decoder. Format from the editor's packer [code TransparentVideoHolder.dll
 * 0x100099b0 stream start, 0x10009c10 per frame, 0x1000a370 frame chunk, 0x1000a710 RLE]. */
#include "formats/bvf.h"

#include "util/bytes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HEADER 0x4e8
#define CHUNK_HDR 0x48
#define VIDEO 0xff000001u
#define AUDIO 0xff000002u

int bvf_open(BvfDecoder *v, const uint8_t *stream, size_t len, const uint8_t *rec, char *err, size_t errlen)
{
    memset(v, 0, sizeof *v);
    static const char magic[] = "Board Video File Ver:";
    if (len < HEADER || memcmp(stream, magic, sizeof magic - 1) != 0) {
        snprintf(err, errlen, "not a Board Video File");
        return -1;
    }
    /* The header is a copy of the record at import time; +0x70..+0x77 may have been edited since
     * [data: 54 of 220 videos]. */
    for (size_t o = 0; o < HEADER; o++)
        if (stream[o] != rec[o] && !(o >= 0x70 && o < 0x78)) {
            snprintf(err, errlen, "stream header differs from the component record at 0x%zx", o);
            return -1;
        }
    v->stream = stream;
    v->len = len;
    v->width = le32(rec + 0x80);
    v->height = le32(rec + 0x84);
    v->nframes = le32(rec + 0x8c);
    v->pos = HEADER;
    if (!v->width || !v->height || v->width > 4096 || v->height > 4096 ||
        !(v->canvas = calloc((size_t)v->width * v->height, 1))) {
        snprintf(err, errlen, "bad video size %ux%u", v->width, v->height);
        return -1;
    }
    return 0;
}

void bvf_close(BvfDecoder *v)
{
    free(v->canvas);
    v->canvas = NULL;
}

/* RLE [code 0x1000a710]: 0x00 n v, 0xFF u16 n v, otherwise a literal of that many bytes; pixels
 * fill the rectangle row by row (top-down). The run must end exactly at the rectangle's end. */
static int rle(BvfDecoder *v, const uint8_t *p, size_t n, uint32_t l, uint32_t t, uint32_t w, uint32_t h)
{
    size_t total = (size_t)w * h, done = 0, i = 0;
    while (done < total) {
        if (i >= n)
            return -1;
        uint8_t b = p[i++];
        size_t cnt;
        int lit = 0;
        uint8_t val = 0;
        if (b == 0) {
            if (i + 2 > n)
                return -1;
            cnt = p[i];
            val = p[i + 1];
            i += 2;
        } else if (b == 0xff) {
            if (i + 3 > n)
                return -1;
            cnt = le16(p + i);
            val = p[i + 2];
            i += 3;
        } else {
            cnt = b;
            lit = 1;
            if (i + cnt > n)
                return -1;
        }
        if (done + cnt > total)
            return -1;
        for (size_t k = 0; k < cnt; k++, done++) {
            size_t x = l + done % w, y = t + done / w;
            v->canvas[y * v->width + x] = lit ? p[i + k] : val;
        }
        if (lit)
            i += cnt;
    }
    return i == n ? 0 : -1;
}

int bvf_next(BvfDecoder *v, void (*on_audio)(void *, const uint8_t *, size_t), void *ud, char *err,
             size_t errlen)
{
    while (v->pos < v->len) {
        const uint8_t *c = v->stream + v->pos;
        if (v->len - v->pos < CHUNK_HDR + 4) {
            snprintf(err, errlen, "truncated chunk header at 0x%zx", v->pos);
            return -1;
        }
        uint32_t size = le32(c), type = le32(c + 4), next = le32(c + 8), num = le32(c + 16);
        if (size < CHUNK_HDR + 4 || size > v->len - v->pos) {
            snprintf(err, errlen, "bad chunk size %u at 0x%zx", size, v->pos);
            return -1;
        }
        if (v->pos + size < v->len && (v->len - v->pos - size < 4 || next != le32(c + size))) {
            snprintf(err, errlen, "next-size link broken at 0x%zx", v->pos);
            return -1;
        }
        const uint8_t *data = c + CHUNK_HDR;
        size_t dlen = size - CHUNK_HDR - 4; /* last 4 bytes: unused allocation */
        v->pos += size;
        if (type == AUDIO) {
            if (on_audio)
                on_audio(ud, data, dlen);
            continue;
        }
        if (type != VIDEO) {
            snprintf(err, errlen, "unknown chunk type 0x%x", type);
            return -1;
        }
        if (num != v->frame) {
            snprintf(err, errlen, "frame number %u != %u", num, v->frame);
            return -1;
        }
        int32_t l = (int32_t)le32(c + 0x14), t = (int32_t)le32(c + 0x18);
        int32_t r = (int32_t)le32(c + 0x1c), b = (int32_t)le32(c + 0x20);
        uint32_t same = le32(c + 0x24);
        if (same) {
            if (dlen) {
                snprintf(err, errlen, "unchanged frame with data");
                return -1;
            }
        } else {
            if (l < 0 || t < 0 || l > r || t > b || (uint32_t)r > v->width || (uint32_t)b > v->height ||
                rle(v, data, dlen, (uint32_t)l, (uint32_t)t, (uint32_t)(r - l), (uint32_t)(b - t)) != 0) {
                snprintf(err, errlen, "bad frame %u", num);
                return -1;
            }
        }
        v->frame++;
        return 1;
    }
    if (v->frame != v->nframes) {
        snprintf(err, errlen, "%u frames, record says %u", v->frame, v->nframes);
        return -1;
    }
    return 0;
}

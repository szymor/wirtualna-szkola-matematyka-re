/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "media/avi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static int push(AviChunk **arr, size_t *n, size_t *cap, const uint8_t *d, uint32_t len)
{
    if (*n == *cap) {
        size_t c = *cap ? *cap * 2 : 1024;
        AviChunk *q = realloc(*arr, c * sizeof *q);
        if (!q)
            return -1;
        *arr = q;
        *cap = c;
    }
    (*arr)[*n].data = d;
    (*arr)[(*n)++].len = len;
    return 0;
}

/* Walks the chunks of [p, end); called for the top level and for LIST hdrl/strl. */
typedef struct {
    AviFile *a;
    int stream;           /* current strl index */
    char type[2][5];      /* fccType of streams 0/1 ("vids"/"auds") */
    const uint8_t *movi;  /* start of the movi list data (offset base of idx1) */
    const uint8_t *movi_end;
    const uint8_t *idx1;
    uint32_t idx1_len;
} Walk;

static int walk(Walk *w, const uint8_t *p, const uint8_t *end, int depth)
{
    while (end - p >= 8) {
        uint32_t n = le32(p + 4);
        const uint8_t *body = p + 8;
        if ((size_t)(end - body) < n)
            return -1;
        if (memcmp(p, "LIST", 4) == 0 && n >= 4) {
            if (memcmp(body, "movi", 4) == 0) {
                w->movi = body; /* idx1 offsets are relative to the "movi" fourcc */
                w->movi_end = body + n;
            } else if (depth < 3) {
                if (memcmp(body, "strl", 4) == 0)
                    w->stream++;
                if (walk(w, body + 4, body + n, depth + 1) != 0)
                    return -1;
            }
        } else if (memcmp(p, "avih", 4) == 0 && n >= 4) {
            w->a->usec_per_frame = le32(body);
        } else if (memcmp(p, "strh", 4) == 0 && n >= 4 && w->stream >= 0 && w->stream < 2) {
            memcpy(w->type[w->stream], body, 4);
        } else if (memcmp(p, "strf", 4) == 0 && w->stream >= 0 && w->stream < 2) {
            if (memcmp(w->type[w->stream], "vids", 4) == 0 && n >= 40) {
                w->a->bih = body;
                w->a->bih_len = n;
                w->a->width = le32(body + 4);
                w->a->height = le32(body + 8);
                memcpy(w->a->fourcc, body + 16, 4);
            } else if (memcmp(w->type[w->stream], "auds", 4) == 0 && n >= 16 && le16(body) == 1) {
                w->a->audio_channels = le16(body + 2);
                w->a->audio_rate = le32(body + 4);
                w->a->audio_bits = le16(body + 14);
            }
        } else if (memcmp(p, "idx1", 4) == 0) {
            w->idx1 = body;
            w->idx1_len = n;
        }
        p = body + n + (n & 1);
    }
    return 0;
}

int avi_open(AviFile *a, const uint8_t *data, size_t len, char *err, size_t errlen)
{
    memset(a, 0, sizeof *a);
    if (len < 12 || memcmp(data, "RIFF", 4) != 0 || memcmp(data + 8, "AVI ", 4) != 0) {
        snprintf(err, errlen, "not an AVI file");
        return -1;
    }
    Walk w = {a, -1, {"", ""}, NULL, NULL, NULL, 0};
    uint32_t riff = le32(data + 4);
    const uint8_t *end = data + (riff + 8 < len ? riff + 8 : len);
    if (walk(&w, data + 12, end, 0) != 0 || !a->bih || !w.movi) {
        snprintf(err, errlen, "AVI structure error");
        return -1;
    }
    size_t vcap = 0, acap = 0;
    const char *vid_tag = memcmp(w.type[0], "vids", 4) == 0 ? "00" : "01";
    const char *aud_tag = vid_tag[1] == '0' ? "01" : "00";
    if (w.idx1) {
        for (uint32_t i = 0; i + 16 <= w.idx1_len; i += 16) {
            const uint8_t *e = w.idx1 + i;
            uint32_t off = le32(e + 8), n = le32(e + 12);
            const uint8_t *c = w.movi + off; /* chunk header */
            if (c < w.movi || c + 8 > w.movi_end || (size_t)(w.movi_end - c - 8) < n) {
                snprintf(err, errlen, "AVI index entry %u out of range", i / 16);
                avi_close(a);
                return -1;
            }
            int r = 0;
            if (memcmp(e, vid_tag, 2) == 0 && (e[2] == 'd' && (e[3] == 'c' || e[3] == 'b')))
                r = push(&a->frames, &a->nframes, &vcap, c + 8, n);
            else if (memcmp(e, aud_tag, 2) == 0 && e[2] == 'w' && e[3] == 'b')
                r = push(&a->audio, &a->naudio, &acap, c + 8, n);
            if (r != 0) {
                snprintf(err, errlen, "out of memory");
                avi_close(a);
                return -1;
            }
        }
    }
    if (!a->nframes) {
        snprintf(err, errlen, "AVI without video frames");
        avi_close(a);
        return -1;
    }
    return 0;
}

void avi_close(AviFile *a)
{
    free(a->frames);
    free(a->audio);
    memset(a, 0, sizeof *a);
}

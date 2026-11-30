/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "media/indeo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef WSM_HAVE_AVCODEC
#include <libavcodec/avcodec.h>

struct IndeoDecoder {
    AVCodecContext *ctx;
    AVPacket *pkt;
    AVFrame *frame;
    uint32_t w, h;
};

IndeoDecoder *indeo_new(uint32_t width, uint32_t height, char *err, size_t errlen)
{
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_INDEO3);
    if (!codec) {
        snprintf(err, errlen, "libavcodec has no Indeo 3 decoder");
        return NULL;
    }
    IndeoDecoder *d = calloc(1, sizeof *d);
    if (!d)
        return NULL;
    d->w = width;
    d->h = height;
    d->ctx = avcodec_alloc_context3(codec);
    d->pkt = av_packet_alloc();
    d->frame = av_frame_alloc();
    if (!d->ctx || !d->pkt || !d->frame) {
        indeo_free(d);
        snprintf(err, errlen, "out of memory");
        return NULL;
    }
    d->ctx->width = (int)width;
    d->ctx->height = (int)height;
    d->ctx->thread_count = 1;
    if (avcodec_open2(d->ctx, codec, NULL) < 0) {
        indeo_free(d);
        snprintf(err, errlen, "cannot open the Indeo 3 decoder");
        return NULL;
    }
    return d;
}

static uint8_t clamp8(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

/* BT.601, limited range (the decoder's YUV410P output). */
static void to_rgb(const AVFrame *f, uint32_t w, uint32_t h, uint8_t *rgb)
{
    int cw = f->width < (int)w ? f->width : (int)w, ch = f->height < (int)h ? f->height : (int)h;
    for (int y = 0; y < ch; y++) {
        const uint8_t *yr = f->data[0] + (size_t)y * (size_t)f->linesize[0];
        const uint8_t *ur = f->data[1] + (size_t)(y >> 2) * (size_t)f->linesize[1];
        const uint8_t *vr = f->data[2] + (size_t)(y >> 2) * (size_t)f->linesize[2];
        uint8_t *o = rgb + (size_t)y * w * 3;
        for (int x = 0; x < cw; x++) {
            int c = 298 * (yr[x] - 16), d = ur[x >> 2] - 128, e = vr[x >> 2] - 128;
            o[0] = clamp8((c + 409 * e + 128) >> 8);
            o[1] = clamp8((c - 100 * d - 208 * e + 128) >> 8);
            o[2] = clamp8((c + 516 * d + 128) >> 8);
            o += 3;
        }
    }
}

int indeo_decode(IndeoDecoder *d, const uint8_t *chunk, uint32_t len, uint8_t *rgb)
{
    if (len == 0)
        return 0;
    d->pkt->data = (uint8_t *)chunk;
    d->pkt->size = (int)len;
    if (avcodec_send_packet(d->ctx, d->pkt) < 0)
        return -1;
    int got = 0;
    while (avcodec_receive_frame(d->ctx, d->frame) == 0) {
        if (d->frame->format == AV_PIX_FMT_YUV410P)
            to_rgb(d->frame, d->w, d->h, rgb);
        av_frame_unref(d->frame);
        got = 1;
    }
    return got ? 0 : -1;
}

void indeo_free(IndeoDecoder *d)
{
    if (!d)
        return;
    avcodec_free_context(&d->ctx);
    av_packet_free(&d->pkt);
    av_frame_free(&d->frame);
    free(d);
}

#else

IndeoDecoder *indeo_new(uint32_t width, uint32_t height, char *err, size_t errlen)
{
    (void)width, (void)height;
    snprintf(err, errlen, "built without libavcodec: Indeo 3 video is not available");
    return NULL;
}

int indeo_decode(IndeoDecoder *d, const uint8_t *chunk, uint32_t len, uint8_t *rgb)
{
    (void)d, (void)chunk, (void)len, (void)rgb;
    return -1;
}

void indeo_free(IndeoDecoder *d) { (void)d; }

#endif

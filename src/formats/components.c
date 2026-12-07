/* SPDX-License-Identifier: GPL-3.0-or-later
 * Component payloads: data each ActiveX component writes with its own Serialize, called by the
 * engine through the board-component interface after the descriptor [code WSMatem.exe 0x42b620].
 * Addresses are in the component DLLs (image base 0x10000000). Field names follow
 * tools/components.py; unknown fields keep positional names. Spec: docs/formats/bdf.md. */
#include "formats/bdf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t at32(const uint8_t *p, size_t off) { return le32(p + off); }

/* Reads n bytes and dumps them; returns pointer (NULL on error). */
static const uint8_t *blob(Reader *r, Dump *d, const char *key, long idx, size_t n)
{
    const uint8_t *p = rd_bytes(r, n);
    if (p)
        d_bytes(d, key, idx, p, n);
    return p;
}

/* u32 length + bytes. */
static const uint8_t *lblob(Reader *r, Dump *d, const char *key, long idx, uint32_t *len)
{
    uint32_t n = rd_u32(r);
    if (len)
        *len = n;
    return rd_ok(r) ? blob(r, d, key, idx, n) : NULL;
}

static void cstr(Reader *r, Dump *d, const char *key, long idx)
{
    uint32_t n;
    const uint8_t *s = rd_cstring(r, &n);
    if (rd_ok(r))
        d_bytes(d, key, idx, s, n);
}

/* Guards a count against the remaining bytes (each element needs at least min_size bytes). */
static uint32_t count(Reader *r, uint32_t n, size_t min_size)
{
    if (rd_ok(r) && min_size && n > (r->len - r->pos) / min_size)
        rd_fail(r, "count %u exceeds remaining data", n);
    return rd_ok(r) ? n : 0;
}

static uint32_t version(Reader *r, Dump *d)
{
    uint32_t v = rd_u32(r);
    d_u32(d, "version", 0, v);
    return v;
}

/* VideoHolder.dll [code 0x1000336e-0x1000342b]. */
static void *grow(void **arr, size_t *n, size_t elem);

static void video_holder(Reader *r, BdfPage *pg, Dump *d)
{
    version(r, d);
    uint32_t n = count(r, rd_u32(r), 0x6c);
    d_open(d, "videos", 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++) {
        d_open(d, NULL, i);
        const uint8_t *rec = blob(r, d, "rec", 0, 0x6c);
        uint32_t flen;
        const uint8_t *file = rd_cstring(r, &flen);
        if (file)
            d_bytes(d, "file", 0, file, flen);
        if (rec && file) {
            BdfMovie *m = grow((void **)&pg->movies, &pg->nmovies, sizeof *m);
            if (!m) {
                rd_fail(r, "out of memory");
            } else {
                m->rec = rec;
                m->file_len = flen;
                m->file = file;
                m->comp = pg->ncomponents ? (uint32_t)pg->ncomponents - 1 : 0;
                m->index = i;
            }
        }
        d_close(d);
    }
    d_close(d);
}

/* Grows an array by one element; returns the new element or NULL. */
static void *grow(void **arr, size_t *n, size_t elem)
{
    void *p = realloc(*arr, (*n + 1) * elem);
    if (!p)
        return NULL;
    *arr = p;
    memset((char *)p + *n * elem, 0, elem);
    return (char *)p + (*n)++ * elem;
}

/* SpriteHolder image block [code SpriteHolder 0x100024b0, data: all 1768 blocks]: +0x00 phase
 * count k, +0x04 name, +0x6c k phase records of 0x4c bytes (+0x00 frames, +0x04 transparent
 * colour, +0x10 strip width, +0x14 frame width, +0x18 height, +0x20 frame time, +0x48 pixel offset
 * from block+0xb8), contiguous strips, then 80 unused bytes plus slack (tail <= 128). */
static void sprite_image(Reader *r, BdfPage *pg, Dump *d, long idx)
{
    uint32_t len = rd_u32(r);
    const uint8_t *b = rd_bytes(r, len);
    if (!b)
        return;
    if (len < 0x6c || at32(b, 0) > (len - 0x6c) / 0x4c) {
        rd_fail(r, "sprite image shorter than its phase table");
        return;
    }
    uint32_t k = at32(b, 0);
    size_t off = 0x6c + 0x4c * (size_t)k;
    d_open(d, NULL, idx);
    d_bytes(d, "header", 0, b, 0x6c);
    d_open(d, "phases", 0);
    for (uint32_t i = 0; i < k; i++) {
        const uint8_t *rec = b + 0x6c + 0x4c * (size_t)i;
        uint64_t size = (uint64_t)(((at32(rec, 0x10) & 0xffff) + 3) & ~3u) * at32(rec, 0x18);
        if (0xb8 + (uint64_t)at32(rec, 0x48) != off || off + size > len) {
            rd_fail(r, "sprite phase strips are not contiguous");
            return;
        }
        d_open(d, NULL, i);
        d_bytes(d, "rec", 0, rec, 0x4c);
        d_bytes(d, "pixels", 0, b + off, (size_t)size);
        d_close(d);
        off += (size_t)size;
    }
    d_close(d);
    if (len - off > 128) {
        rd_fail(r, "sprite image size %u vs used %zu", len, off);
        return;
    }
    d_bytes(d, "tail", 0, b + off, len - off);
    d_close(d);
    BdfSpriteImage *img = grow((void **)&pg->sprite_images, &pg->nsprite_images, sizeof *img);
    if (!img) {
        rd_fail(r, "out of memory");
        return;
    }
    img->block = b;
    img->len = len;
    img->nphases = k;
    memcpy(img->name, b + 4, 9);
}

int bdf_sprite_phase(const BdfSpriteImage *img, uint32_t i, BdfSpritePhase *out)
{
    if (i >= img->nphases)
        return -1;
    const uint8_t *rec = img->block + 0x6c + 0x4c * (size_t)i;
    out->frames = at32(rec, 0);
    out->key = at32(rec, 4);
    out->strip_w = at32(rec, 0x10);
    out->frame_w = at32(rec, 0x14);
    out->height = at32(rec, 0x18);
    out->frame_time = at32(rec, 0x20);
    out->pixels = img->block + 0xb8 + at32(rec, 0x48);
    return 0;
}

/* SpriteHolder.dll [code 0x10006ea0]. */
static void sprite_holder(Reader *r, BdfPage *pg, Dump *d)
{
    version(r, d);
    uint32_t ni = count(r, rd_u32(r), 4);
    uint32_t ns = count(r, rd_u32(r), 0x8c);
    size_t base = pg->nsprite_images;
    d_open(d, "images", 0);
    for (uint32_t i = 0; i < ni && rd_ok(r); i++)
        sprite_image(r, pg, d, i);
    d_close(d);
    d_open(d, "sprites", 0);
    for (uint32_t i = 0; i < ns && rd_ok(r); i++) {
        const uint8_t *rec = blob(r, d, NULL, i, 0x8c);
        if (!rec)
            break;
        if (at32(rec, 0) >= ni) {
            rd_fail(r, "sprite %u uses image %u of %u", i, at32(rec, 0), ni);
            break;
        }
        BdfSprite *s = grow((void **)&pg->sprites, &pg->nsprites, sizeof *s);
        if (!s) {
            rd_fail(r, "out of memory");
            break;
        }
        s->image = (uint32_t)base + at32(rec, 0);
        s->depth = (int32_t)at32(rec, 4);
        s->x = (int32_t)at32(rec, 8);
        s->y = (int32_t)at32(rec, 12);
        s->visible = at32(rec, 16);
        s->rec = rec;
        s->comp = pg->ncomponents ? (uint32_t)pg->ncomponents - 1 : 0;
        s->first_image = (uint32_t)base;
    }
    d_close(d);
}

/* BitmapHolder.dll [code 0x100022c0]. Item layout from the editor's import function
 * [code 0x100043d0]: 0x80-byte header (+0x08..+0x14 rect, +0x34 name), the BMP's 8-bit rows
 * unchanged (bottom-up, 4-byte aligned, stride from the u16 width), then 0x0e unused bytes of the
 * allocation plus allocator slack (written via GlobalSize) [data: tails 16..48 bytes]. */
static void bitmap_holder(Reader *r, BdfPage *pg, Dump *d)
{
    version(r, d);
    uint32_t n = count(r, rd_u32(r), 4 + 0x80);
    BdfBitmap *bm = realloc(pg->bitmaps, (pg->nbitmaps + n + 1) * sizeof *bm);
    if (!bm) {
        rd_fail(r, "out of memory");
        return;
    }
    pg->bitmaps = bm;
    d_open(d, "items", 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++) {
        uint32_t len = rd_u32(r);
        const uint8_t *b = rd_bytes(r, len);
        if (!b)
            break;
        if (len < 0x80) {
            rd_fail(r, "bitmap item shorter than its header");
            break;
        }
        int32_t left = (int32_t)at32(b, 8), top = (int32_t)at32(b, 12);
        int64_t w = (int64_t)(int32_t)at32(b, 16) - left, h = (int64_t)(int32_t)at32(b, 20) - top;
        int64_t end = 0x80 + (((w & 0xffff) + 3) & ~3) * h;
        if (w < 0 || h < 0 || len < end + 0x0e || len - end > 64) {
            rd_fail(r, "bitmap item size %u vs %lldx%lld", len, (long long)w, (long long)h);
            break;
        }
        d_open(d, NULL, i);
        d_bytes(d, "header", 0, b, 0x80);
        d_i32(d, "width", 0, (int32_t)w);
        d_i32(d, "height", 0, (int32_t)h);
        d_bytes(d, "pixels", 0, b + 0x80, (size_t)(end - 0x80));
        d_bytes(d, "tail", 0, b + end, (size_t)(len - end));
        d_close(d);
        BdfBitmap *o = &pg->bitmaps[pg->nbitmaps++];
        memset(o, 0, sizeof *o);
        memcpy(o->name, b + 0x34, 12); /* NUL-padded; o->name[12] stays 0 */
        o->left = left;
        o->top = top;
        o->width = (int32_t)w;
        o->height = (int32_t)h;
        o->pixels = b + 0x80;
        o->header = b;
        o->comp = pg->ncomponents ? (uint32_t)pg->ncomponents - 1 : 0;
    }
    d_close(d);
}

/* HotSpotHolder.dll [code 0x100033fa-0x10003590]. */
static void hotspot_holder(Reader *r, BdfPage *pg, Dump *d)
{
    version(r, d);
    uint8_t c0 = rd_u8(r), c1 = rd_u8(r), c2 = rd_u8(r);
    char buf[16];
    snprintf(buf, sizeof buf, "%u %u %u", c0, c1, c2);
    d_text(d, "colour", 0, buf);
    uint32_t n = count(r, rd_u32(r), 0x65);
    size_t first = pg->nhotspots;
    d_open(d, "hotspots", 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++) {
        d_open(d, NULL, i);
        const uint8_t *rec = blob(r, d, "rec", 0, 0x64);
        uint32_t slen;
        const uint8_t *str = rd_cstring(r, &slen);
        if (str)
            d_bytes(d, "str", 0, str, slen);
        if (rec && str) {
            BdfHotspot *h = grow((void **)&pg->hotspots, &pg->nhotspots, sizeof *h);
            if (!h) {
                rd_fail(r, "out of memory");
            } else {
                h->rec = rec;
                h->str = str;
                h->str_len = slen;
                h->comp = pg->ncomponents ? (uint32_t)pg->ncomponents - 1 : 0;
            }
        }
        d_close(d);
    }
    d_close(d);
    d_u32(d, "h1f0", 0, rd_u32(r));
    uint32_t collide = rd_u32(r);
    d_u32(d, "h1c8", 0, collide);
    for (size_t i = first; i < pg->nhotspots; i++)
        pg->hotspots[i].collide = collide;
}

/* Sound.dll [code 0x10002590]: samples, 0x6c record, WAVEFORMATEX (cbSize + 18 bytes). */
static void sound(Reader *r, BdfPage *pg, Dump *d)
{
    version(r, d);
    uint32_t n = count(r, rd_u32(r), 8 + 0x6c);
    d_open(d, "sounds", 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++) {
        d_open(d, NULL, i);
        uint32_t sl;
        const uint8_t *samples = lblob(r, d, "samples", 0, &sl);
        const uint8_t *rec = blob(r, d, "rec", 0, 0x6c);
        uint32_t fl;
        const uint8_t *f = lblob(r, d, "wave_format", 0, &fl);
        if (f && (fl < 18 || le16(f + 16) + 18u != fl))
            rd_fail(r, "WAVEFORMATEX length mismatch");
        if (samples && rec && f && rd_ok(r)) {
            BdfSound *o = grow((void **)&pg->sounds, &pg->nsounds, sizeof *o);
            if (o) {
                o->rec = rec;
                o->data = samples;
                o->data_len = sl;
                o->format = f;
                o->format_len = fl;
                o->comp = pg->ncomponents ? (uint32_t)pg->ncomponents - 1 : 0;
            }
        }
        d_close(d);
    }
    d_close(d);
}

/* FontControl.dll [code 0x10002930 save, 0x100029d1 load]: 50 font slots; stored glyphs are
 * 8-bit bitmaps, the others are rendered on demand at run time. `out` may be NULL. */
static void font_control(Reader *r, Dump *d, BdfFont **out)
{
    d_open(d, "fonts", 0);
    for (int i = 0; i < BDF_FONT_SLOTS && rd_ok(r); i++) {
        if (!rd_u32(r)) {
            if (rd_ok(r))
                d_none(d, NULL, i);
            continue;
        }
        const uint8_t *rec = rd_bytes(r, 0xc84);
        if (!rec)
            break;
        BdfFont *f = out ? calloc(1, sizeof *f) : NULL;
        if (out && !f) {
            rd_fail(r, "out of memory");
            break;
        }
        if (f) {
            f->rec = rec;
            out[i] = f;
        }
        d_open(d, NULL, i);
        d_bytes(d, "rec", 0, rec, 0xc84);
        d_open(d, "glyphs", 0);
        if (at32(rec, 0xc28)) {
            uint32_t height = at32(rec, 0xc00);
            for (int g = 0; g < 256 && rd_ok(r); g++) {
                if (!at32(rec, 4 * (size_t)g))
                    continue;
                uint32_t w = le16(rec + 0x800 + 4 * (size_t)g);
                char key[8];
                snprintf(key, sizeof key, "%d", g);
                const uint8_t *px = blob(r, d, key, 0, (size_t)((w + 3) & ~3u) * height);
                if (f)
                    f->glyph[g] = px;
            }
        }
        d_close(d);
        d_close(d);
    }
    d_close(d);
}

/* TextHolder.dll [code 0x100075a0], item [code 0x10007180]. */
static void text_holder(Reader *r, BdfPage *pg, Dump *d)
{
    version(r, d);
    uint32_t n = count(r, rd_u32(r), 0xc4);
    blob(r, d, "b148", 0, 4);
    BdfText *t = grow((void **)&pg->texts, &pg->ntexts, sizeof *t);
    if (!t) {
        rd_fail(r, "out of memory");
        return;
    }
    t->comp = pg->ncomponents ? (uint32_t)pg->ncomponents - 1 : 0;
    d_open(d, "items", 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++) {
        d_open(d, NULL, i);
        const uint8_t *rec = blob(r, d, "rec", 0, 0xc4);
        if (rec && at32(rec, 0x70)) {
            int inline_snd = at32(rec, 0x90) == 0;
            if (inline_snd)
                lblob(r, d, "samples", 0, NULL);
            const uint8_t *sub = blob(r, d, "sub", 0, 0x68);
            if (sub && at32(sub, 0xc) && at32(sub, 0x10))
                blob(r, d, "sub_table", 0, 4 * (size_t)count(r, at32(sub, 0x10), 4));
            if (!inline_snd)
                cstr(r, d, "sub_name", 0);
        }
        uint32_t tl;
        const uint8_t *txt = rd_cstring(r, &tl);
        if (rd_ok(r))
            d_bytes(d, "text", 0, txt, tl);
        if (rec && rd_ok(r)) {
            size_t nb = t->nitems;
            BdfTextItem *it = grow((void **)&t->items, &nb, sizeof *it);
            if (!it) {
                rd_fail(r, "out of memory");
            } else {
                it->rec = rec;
                it->text = txt;
                it->text_len = tl;
                t->nitems = (uint32_t)nb;
            }
        }
        d_close(d);
    }
    d_close(d);
    font_control(r, d, t->fonts);
}

/* EditBox.dll [code 0x1000415a-0x10004408]. */
static void edit_box(Reader *r, BdfPage *pg, Dump *d)
{
    version(r, d);
    BdfEdit *e = grow((void **)&pg->edits, &pg->nedits, sizeof *e);
    if (!e) {
        rd_fail(r, "out of memory");
        return;
    }
    e->comp = pg->ncomponents ? (uint32_t)pg->ncomponents - 1 : 0;
    e->caret_colour = rd_u8(r);
    d_u32(d, "b3c", 0, e->caret_colour);
    uint32_t n = count(r, rd_u32(r), 0x28a);
    d_open(d, "boxes", 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++) {
        d_open(d, NULL, i);
        BdfEditBoxRec b;
        memset(&b, 0, sizeof b);
        b.rec = blob(r, d, "rec", 0, 0x288);
        b.s230 = rd_cstring(r, &b.s230_len);
        if (rd_ok(r))
            d_bytes(d, "s230", 0, b.s230, b.s230_len);
        b.s238 = rd_cstring(r, &b.s238_len);
        if (rd_ok(r))
            d_bytes(d, "s238", 0, b.s238, b.s238_len);
        if (rd_ok(r)) {
            size_t nb = e->nboxes;
            BdfEditBoxRec *o = grow((void **)&e->boxes, &nb, sizeof *o);
            if (o) {
                *o = b;
                e->nboxes = (uint32_t)nb;
            } else {
                rd_fail(r, "out of memory");
            }
        }
        d_close(d);
    }
    d_close(d);
    const uint8_t *blk = blob(r, d, "blk158", 0, 0x74);
    e->kbd = blk;
    e->kbd_str = rd_cstring(r, &e->kbd_str_len);
    if (rd_ok(r))
        d_bytes(d, "s164", 0, e->kbd_str, e->kbd_str_len);
    uint32_t k = blk ? count(r, at32(blk, 0x14), 12) : 0;
    e->keys = r->data + r->pos;
    e->nkeys = k;
    d_open(d, "table168", 0);
    for (uint32_t i = 0; i < k && rd_ok(r); i++)
        blob(r, d, NULL, i, 12);
    d_close(d);
    e->style = blob(r, d, "blk114", 0, 0x34);
    e->u148 = rd_u32(r);
    d_u32(d, "u148", 0, e->u148);
    e->u14c = rd_u32(r);
    d_u32(d, "u14c", 0, e->u14c);
    font_control(r, d, e->fonts);
}

/* TransparentVideoHolder.dll [code 0x10006e60]. */
static void transparent_video_holder(Reader *r, BdfPage *pg, Dump *d)
{
    version(r, d);
    uint32_t n = count(r, rd_u32(r), 4 + 0x568);
    d_open(d, "videos", 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++) {
        d_open(d, NULL, i);
        uint32_t slen;
        const uint8_t *stream = lblob(r, d, "stream", 0, &slen);
        const uint8_t *rec = blob(r, d, "rec", 0, 0x568);
        const uint8_t *bm = NULL;
        if (rec) {
            uint64_t w = at32(rec, 0x80), h = at32(rec, 0x84);
            uint64_t sz = ((w * 8 + 31) >> 3 & ~(uint64_t)3) * h;
            if (sz > r->len - r->pos)
                rd_fail(r, "transparent video bitmap too large");
            else
                bm = blob(r, d, "bitmap", 0, (size_t)sz);
        }
        if (stream && rec && bm) {
            BdfTVideo *t = grow((void **)&pg->tvideos, &pg->ntvideos, sizeof *t);
            if (!t) {
                rd_fail(r, "out of memory");
            } else {
                t->stream = stream;
                t->stream_len = slen;
                t->rec = rec;
                t->bitmap = bm;
                t->comp = pg->ncomponents ? (uint32_t)pg->ncomponents - 1 : 0;
                t->index = i;
            }
        }
        d_close(d);
    }
    d_close(d);
}

/* RegionHolder.dll [code 0x10002993-0x10002ba4]. */
static void region_holder(Reader *r, BdfPage *pg, Dump *d)
{
    version(r, d);
    uint32_t n = count(r, rd_u32(r), 0x78);
    d_open(d, "regions", 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++) {
        d_open(d, NULL, i);
        const uint8_t *rec = blob(r, d, "rec", 0, 0x74);
        uint32_t k = count(r, rd_u32(r), 8);
        if (rec && rd_ok(r)) {
            BdfRegion *g = grow((void **)&pg->regions, &pg->nregions, sizeof *g);
            if (!g) {
                rd_fail(r, "out of memory");
            } else {
                g->rec = rec;
                g->points = r->data + r->pos;
                g->npoints = k;
                g->comp = pg->ncomponents ? (uint32_t)pg->ncomponents - 1 : 0;
            }
        }
        d_open(d, "points", 0);
        for (uint32_t j = 0; j < k && rd_ok(r); j++) {
            int32_t x = rd_i32(r), y = rd_i32(r);
            char buf[32];
            snprintf(buf, sizeof buf, "%d %d", x, y);
            d_text(d, NULL, j, buf);
        }
        d_close(d);
        d_close(d);
    }
    d_close(d);
}

/* Panorama.dll [code 0x10003a22]. */
static void panorama(Reader *r, BdfPage *pg, Dump *d)
{
    version(r, d);
    uint32_t n = count(r, rd_u32(r), 0x224);
    d_open(d, "panoramas", 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++) {
        d_open(d, NULL, i);
        const uint8_t *rec = blob(r, d, "rec", 0, 0x224);
        if (!rec)
            break;
        uint64_t sz = (uint64_t)at32(rec, 4) * at32(rec, 8);
        if (sz > r->len - r->pos) {
            rd_fail(r, "panorama image too large");
            break;
        }
        const uint8_t *img = blob(r, d, "image", 0, (size_t)sz);
        BdfPanorama *p = grow((void **)&pg->panoramas, &pg->npanoramas, sizeof *p);
        if (!p) {
            rd_fail(r, "out of memory");
            break;
        }
        memset(p, 0, sizeof *p);
        p->rec = rec;
        p->image = img;
        p->comp = pg->ncomponents ? (uint32_t)pg->ncomponents - 1 : 0;
        uint32_t nl = count(r, at32(rec, 0x150), 0x78);
        p->sprites = calloc(nl ? nl : 1, sizeof *p->sprites);
        if (!p->sprites) {
            rd_fail(r, "out of memory");
            break;
        }
        d_open(d, "layers", 0);
        for (uint32_t j = 0; j < nl && rd_ok(r); j++) {
            d_open(d, NULL, j);
            const uint8_t *sub = blob(r, d, "rec", 0, 0x78);
            if (sub) {
                uint64_t s2 = (uint64_t)at32(sub, 0x24) * at32(sub, 0x2c);
                if (s2 > r->len - r->pos) {
                    rd_fail(r, "panorama layer too large");
                } else {
                    const uint8_t *strip = blob(r, d, "image", 0, (size_t)s2);
                    p->sprites[p->nsprites].rec = sub;
                    p->sprites[p->nsprites].strip = strip;
                    p->nsprites++;
                }
            }
            d_close(d);
        }
        d_close(d);
        uint32_t ns = count(r, at32(rec, 0x21c), 0x34);
        p->spots = r->data + r->pos;
        p->nspots = ns;
        d_open(d, "spots", 0);
        for (uint32_t j = 0; j < ns && rd_ok(r); j++)
            blob(r, d, NULL, j, 0x34);
        d_close(d);
        d_close(d);
    }
    d_close(d);
}

/* MultiBmp.dll [code 0x100031fe]. */
static void multi_bmp(Reader *r, BdfPage *pg, Dump *d)
{
    version(r, d);
    uint32_t n = count(r, rd_u32(r), 4 + 0xc0);
    d_open(d, "items", 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++) {
        d_open(d, NULL, i);
        uint32_t len;
        const uint8_t *px = lblob(r, d, "stream", 0, &len);
        const uint8_t *rec = blob(r, d, "rec", 0, 0xc0);
        if (px && rec) {
            BdfMultiBmp *m = grow((void **)&pg->multis, &pg->nmultis, sizeof *m);
            if (!m) {
                rd_fail(r, "out of memory");
            } else {
                m->rec = rec;
                m->pixels = px;
                m->pixels_len = len;
                m->comp = pg->ncomponents ? (uint32_t)pg->ncomponents - 1 : 0;
            }
        }
        d_close(d);
    }
    d_close(d);
}

/* VirtualRealityHolder.dll [code 0x1000fe20]. */
static void virtual_reality_holder(Reader *r, BdfPage *pg, Dump *d)
{
    version(r, d);
    uint32_t n = count(r, rd_u32(r), 4 + 0x50 + 1);
    d_open(d, "worlds", 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++) {
        d_open(d, NULL, i);
        BdfWorld w = {0};
        w.stream = lblob(r, d, "stream", 0, &w.stream_len);
        blob(r, d, "rec", 0, 0x50);
        cstr(r, d, "name", 0);
        if (w.stream && rd_ok(r)) {
            BdfWorld *q = grow((void **)&pg->worlds, &pg->nworlds, sizeof *q);
            if (!q)
                rd_fail(r, "out of memory");
            else {
                w.comp = pg->ncomponents ? (uint32_t)pg->ncomponents - 1 : 0;
                *q = w;
            }
        }
        d_close(d);
    }
    d_close(d);
}

/* SynchroText.dll [code 0x10006cef], item [code 0x100066ad]. */
static void synchro_text(Reader *r, BdfPage *pg, Dump *d)
{
    version(r, d);
    uint32_t n = count(r, rd_u32(r), 0x299);
    d_open(d, "items", 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++) {
        d_open(d, NULL, i);
        BdfSynchro it;
        memset(&it, 0, sizeof it);
        it.rec = blob(r, d, "rec", 0, 0x298);
        uint32_t tl = 0;
        const uint8_t *t = rd_cstring(r, &tl);
        if (rd_ok(r)) {
            d_bytes(d, "text", 0, t, tl);
            it.text = t;
            it.text_len = tl;
        }
        if (it.rec && at32(it.rec, 0x244)) {
            int inline_snd = at32(it.rec, 0x240) == 0;
            if (inline_snd)
                it.samples = lblob(r, d, "samples", 0, &it.samples_len);
            const uint8_t *sub = blob(r, d, "sub", 0, 0x74);
            it.sub = sub;
            it.format = lblob(r, d, "wave_format", 0, &it.format_len);
            if (sub && at32(sub, 0x10) && at32(sub, 0x14)) {
                it.nmarks = count(r, at32(sub, 0x14), 4);
                it.table10 = blob(r, d, "table10", 0, 4 * (size_t)it.nmarks);
            }
            if (sub && at32(sub, 0x34) && at32(sub, 0x14))
                it.table34 = blob(r, d, "table34", 0, 4 * (size_t)count(r, at32(sub, 0x14), 4));
            if (!inline_snd)
                cstr(r, d, "sound_file", 0);
        }
        if (it.rec && rd_ok(r)) {
            BdfSynchro *q = grow((void **)&pg->synchros, &pg->nsynchros, sizeof *q);
            if (!q)
                rd_fail(r, "out of memory");
            else {
                it.comp = pg->ncomponents ? (uint32_t)pg->ncomponents - 1 : 0;
                *q = it;
            }
        }
        d_close(d);
    }
    d_close(d);
}

/* AudioHolder.dll ("Sound_Holder") [code 0x100021a0]. */
/* Finds the "fmt " and "data" chunks of a RIFF WAVE stream. */
static int wave_chunks(const uint8_t *s, uint32_t n, const uint8_t **fmt, uint32_t *fl, const uint8_t **data,
                       uint32_t *dl)
{
    *fmt = *data = NULL;
    if (n < 12 || memcmp(s, "RIFF", 4) != 0 || memcmp(s + 8, "WAVE", 4) != 0)
        return -1;
    for (uint32_t p = 12; p + 8 <= n;) {
        uint32_t len = at32(s, p + 4);
        if (len > n - p - 8)
            len = n - p - 8;
        if (memcmp(s + p, "fmt ", 4) == 0)
            *fmt = s + p + 8, *fl = len;
        else if (memcmp(s + p, "data", 4) == 0)
            *data = s + p + 8, *dl = len;
        p += 8 + len + (len & 1);
    }
    return *fmt && *data && *fl >= 16 ? 0 : -1;
}

static void audio_holder(Reader *r, BdfPage *pg, Dump *d)
{
    version(r, d);
    uint32_t n = count(r, rd_u32(r), 4 + 0x5c);
    d_open(d, "sounds", 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++) {
        d_open(d, NULL, i);
        uint32_t sl;
        const uint8_t *stream = lblob(r, d, "stream", 0, &sl);
        const uint8_t *rec = blob(r, d, "rec", 0, 0x5c);
        const uint8_t *fmt, *data;
        uint32_t fl = 0, dl = 0;
        if (stream && rec && wave_chunks(stream, sl, &fmt, &fl, &data, &dl) == 0) {
            BdfSound *o = grow((void **)&pg->sounds, &pg->nsounds, sizeof *o);
            if (o) {
                o->rec = rec;
                o->data = data;
                o->data_len = dl;
                o->format = fmt;
                o->format_len = fl;
                o->comp = pg->ncomponents ? (uint32_t)pg->ncomponents - 1 : 0;
            }
        }
        d_close(d);
    }
    d_close(d);
}

typedef enum {
    C_VIDEO, C_SPRITE, C_BITMAP, C_HOTSPOT, C_SOUND, C_TEXT, C_EDIT, C_TVIDEO, C_REGION,
    C_PANORAMA, C_MULTIBMP, C_VR, C_SYNCHRO, C_AUDIO
} Kind;

static const struct {
    const char *guid, *name;
    Kind kind;
} classes[] = {
    {"b2cdc8de-5359-11d0-b445-008048eb5d40", "VideoHolder", C_VIDEO},
    {"b64f3336-5368-11d0-b445-008048eb5d40", "SpriteHolder", C_SPRITE},
    {"0d8a5736-5337-11d0-b444-008048eb5d40", "BitmapHolder", C_BITMAP},
    {"da768116-5341-11d0-b444-008048eb5d40", "HotSpotHolder", C_HOTSPOT},
    {"c20e8bb5-96e5-11d1-9c61-008048eb5d40", "Sound", C_SOUND},
    {"ad45adb6-5290-11d0-b442-008048eb5d40", "TextHolder", C_TEXT},
    {"a407d8b1-d0f5-11d0-b2e5-008048eb5d40", "EditBox", C_EDIT},
    {"2f3c5846-5413-11d0-b447-008048eb5d40", "TransparentVideoHolder", C_TVIDEO},
    {"9dbd6ef1-c6d0-11d0-b2d7-008048eb5d40", "RegionHolder", C_REGION},
    {"8b446b11-0746-11d1-9b09-008048eb5d40", "Panorama", C_PANORAMA},
    {"f7794041-1eb4-11d1-9b25-008048eb5d40", "MultiBmp", C_MULTIBMP},
    {"778a8f56-5757-11d0-b44c-008048eb5d40", "VirtualRealityHolder", C_VR},
    {"4f718875-87f9-11d1-9c3d-008048eb5d40", "SynchroText", C_SYNCHRO},
    {"1720d306-6932-11d0-b468-008048eb5d40", "AudioHolder", C_AUDIO},
};

static void guid_str(const uint8_t g[16], char out[37])
{
    snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", g[3],
             g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13], g[14],
             g[15]);
}

int bdf_read_component(Reader *r, const uint8_t clsid[16], BdfPage *pg, Dump *d, const char **cls)
{
    char s[37];
    guid_str(clsid, s);
    for (size_t i = 0; i < sizeof classes / sizeof classes[0]; i++) {
        if (strcmp(s, classes[i].guid) != 0)
            continue;
        *cls = classes[i].name;
        d_text(d, "class", 0, classes[i].name);
        d_open(d, "data", 0);
        switch (classes[i].kind) {
        case C_VIDEO: video_holder(r, pg, d); break;
        case C_SPRITE: sprite_holder(r, pg, d); break;
        case C_BITMAP: bitmap_holder(r, pg, d); break;
        case C_HOTSPOT: hotspot_holder(r, pg, d); break;
        case C_SOUND: sound(r, pg, d); break;
        case C_TEXT: text_holder(r, pg, d); break;
        case C_EDIT: edit_box(r, pg, d); break;
        case C_TVIDEO: transparent_video_holder(r, pg, d); break;
        case C_REGION: region_holder(r, pg, d); break;
        case C_PANORAMA: panorama(r, pg, d); break;
        case C_MULTIBMP: multi_bmp(r, pg, d); break;
        case C_VR: virtual_reality_holder(r, pg, d); break;
        case C_SYNCHRO: synchro_text(r, pg, d); break;
        case C_AUDIO: audio_holder(r, pg, d); break;
        }
        d_close(d);
        return rd_ok(r) ? 0 : -1;
    }
    rd_fail(r, "no reader for component CLSID %s", s);
    return -1;
}

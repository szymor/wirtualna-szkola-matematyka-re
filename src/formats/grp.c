/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "formats/grp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Group file [code 0x408710 -> 0x406580]: u32 cursor count, cursors (0x2c-byte record + u32 len +
 * block written with GlobalSize), then the group's component list (doc+0xa8, same format as a
 * page's). Cursor record [data, all 62 cursors]: +0x00 frames, +0x04 transparent colour, +0x08
 * frame width, +0x0c height, +0x10/+0x14 hotspot, +0x18 strip width, +0x1c name (12 bytes),
 * +0x28 saved pointer. */
int grp_parse(const uint8_t *data, size_t len, GrpFile *g, Dump *d, char *err, size_t errlen)
{
    memset(g, 0, sizeof *g);
    Reader r;
    rd_init(&r, data, len);
    uint32_t n = rd_u32(&r);
    if (rd_ok(&r) && n > 50)
        rd_fail(&r, "implausible cursor count %u", n);
    if (rd_ok(&r) && !(g->cursors = calloc(n ? n : 1, sizeof *g->cursors)))
        rd_fail(&r, "out of memory");
    d_open(d, "cursors", 0);
    for (uint32_t i = 0; i < n && rd_ok(&r); i++) {
        const uint8_t *rec = rd_bytes(&r, 0x2c);
        uint32_t blen = rd_u32(&r);
        const uint8_t *blk = rd_bytes(&r, blen);
        if (!blk)
            break;
        uint32_t strip = le32(rec + 0x18), h = le32(rec + 0x0c);
        uint64_t end = (uint64_t)((strip + 3) & ~3u) * h;
        if (end > blen || blen - end > 64) {
            rd_fail(&r, "cursor block %u vs strip %u x %u", blen, strip, h);
            break;
        }
        d_open(d, NULL, i);
        d_bytes(d, "rec", 0, rec, 0x2c);
        d_bytes(d, "pixels", 0, blk, (size_t)end);
        d_bytes(d, "tail", 0, blk + end, (size_t)(blen - end));
        d_close(d);
        GrpCursor *c = &g->cursors[g->ncursors++];
        memcpy(c->name, rec + 0x1c, 12);
        c->frames = le32(rec);
        c->key = le32(rec + 4);
        c->frame_w = le32(rec + 8);
        c->height = h;
        c->hot_x = le32(rec + 0x10);
        c->hot_y = le32(rec + 0x14);
        c->strip_w = strip;
        c->pixels = blk;
    }
    d_close(d);
    if (rd_ok(&r))
        bdf_read_components(&r, &g->comps, d);
    if (rd_ok(&r) && r.pos != len)
        rd_fail(&r, "%zu trailing bytes at 0x%zx", len - r.pos, r.pos);
    if (!rd_ok(&r)) {
        snprintf(err, errlen, "%s", r.err);
        grp_free(g);
        return -1;
    }
    return 0;
}

void grp_free(GrpFile *g)
{
    free(g->cursors);
    g->cursors = NULL;
    g->ncursors = 0;
    bdf_free(&g->comps);
}

static const uint8_t *cstr(Reader *r, Dump *d, const char *key, long idx, uint32_t *len)
{
    uint32_t n;
    const uint8_t *s = rd_cstring(r, &n);
    if (rd_ok(r))
        d_bytes(d, key, idx, s, n);
    if (len)
        *len = n;
    return s;
}

static int read_list(Reader *r, Dump *d, const char *key, const uint8_t ***items, uint32_t **lens,
                     uint32_t *count)
{
    uint32_t n = rd_u32(r);
    if (rd_ok(r) && n > (r->len - r->pos))
        rd_fail(r, "list %s too long", key);
    if (!rd_ok(r))
        return -1;
    *items = calloc(n + 1, sizeof **items);
    *lens = calloc(n + 1, sizeof **lens);
    if (!*items || !*lens) {
        rd_fail(r, "out of memory");
        return -1;
    }
    d_open(d, key, 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++)
        (*items)[i] = cstr(r, d, NULL, i, &(*lens)[i]);
    d_close(d);
    *count = n;
    return 0;
}

/* Project file [code 0x408520 -> 0x4060e0]. The product key (each byte + 0x21) must decode to
 * "Matematyka" or the original quits; the port only reports it. */
int prj_parse(const uint8_t *data, size_t len, PrjFile *p, Dump *d, char *err, size_t errlen)
{
    memset(p, 0, sizeof *p);
    Reader r;
    rd_init(&r, data, len);
    uint32_t version = rd_u32(&r);
    d_u32(d, "version", 0, version);
    uint32_t fl;
    const uint8_t *first = cstr(&r, d, "first_page", 0, &fl);
    if (first)
        snprintf(p->first_page, sizeof p->first_page, "%.*s", (int)fl, (const char *)first);
    const uint8_t *close = cstr(&r, d, "page_1f4", 0, &fl);
    if (close)
        snprintf(p->close_page, sizeof p->close_page, "%.*s", (int)fl, (const char *)close);
    d_u32(d, "u_bc20", 0, rd_u32(&r));
    read_list(&r, d, "pages", &p->pages, &p->page_len, &p->npages);
    read_list(&r, d, "groups", &p->groups, &p->group_len, &p->ngroups);
    if (version && rd_ok(&r)) {
        uint32_t kl;
        const uint8_t *key = cstr(&r, d, "key", 0, &kl);
        if (key) {
            uint8_t dec[256];
            size_t n = kl < sizeof dec ? kl : sizeof dec;
            for (size_t i = 0; i < n; i++)
                dec[i] = (uint8_t)(key[i] - 0x21);
            d_bytes(d, "key_decoded", 0, dec, n);
        }
    }
    d_u32(d, "script_version", 0, rd_u32(&r));
    p->script = cstr(&r, d, "script", 0, &p->script_len);
    if (rd_ok(&r) && r.pos != len)
        rd_fail(&r, "%zu trailing bytes at 0x%zx", len - r.pos, r.pos);
    if (!rd_ok(&r)) {
        snprintf(err, errlen, "%s", r.err);
        prj_free(p);
        return -1;
    }
    return 0;
}

void prj_free(PrjFile *p)
{
    free(p->pages);
    free(p->groups);
    free(p->page_len);
    free(p->group_len);
    memset(p, 0, sizeof *p);
}

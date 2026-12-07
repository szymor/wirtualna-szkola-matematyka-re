/* SPDX-License-Identifier: GPL-3.0-or-later
 * Engine-level structure of a page. Addresses: WSMatem.exe (see docs/formats/bdf.md). */
#include "formats/bdf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Page header, CGraphBrdDoc::Serialize load branch [code 0x4067c0]. */
static void read_header(Reader *r, BdfPage *pg, Dump *d)
{
    const uint8_t *sig = rd_bytes(r, 100);
    if (!sig)
        return;
    static const char magic[] = "YDP Board data file. Ver:";
    if (memcmp(sig, magic, sizeof magic - 1) != 0) {
        rd_fail(r, "not a YDP Board data file");
        return;
    }
    const uint8_t *nul = memchr(sig, 0, 100);
    if (!nul) {
        rd_fail(r, "signature not NUL-terminated");
        return;
    }
    for (const uint8_t *p = nul; p < sig + 100; p++)
        if (*p) {
            rd_fail(r, "signature padding is not zero");
            return;
        }
    d_bytes(d, "signature", 0, sig, (size_t)(nul - sig));
    uint32_t version = rd_u32(r);
    d_u32(d, "version", 0, version);
    rd_expect_u32(r, 1, version, "header version");
    d_i32(d, "origin_x", 0, rd_i32(r));
    d_i32(d, "origin_y", 0, rd_i32(r));
    pg->width = rd_i32(r);
    pg->height = rd_i32(r);
    d_i32(d, "width", 0, pg->width);
    d_i32(d, "height", 0, pg->height);
    d_u32(d, "h_100", 0, rd_u32(r));
    d_u32(d, "h_104", 0, rd_u32(r));
    d_u32(d, "h_118", 0, rd_u32(r));
    d_u32(d, "h_11c", 0, rd_u8(r));
    uint32_t n = rd_u32(r);
    if (rd_ok(r) && n != 0 && n != 0x400)
        rd_fail(r, "palette size %u", n);
    if (n) {
        pg->palette = rd_bytes(r, n);
        d_bytes(d, "palette", 0, pg->palette, n);
    } else {
        d_none(d, "palette", 0);
    }
    n = rd_u32(r);
    if (!n) {
        d_none(d, "dib", 0);
        return;
    }
    /* Packed DIB; size checked with the writer's formula [code 0x4067c0 save branch]. */
    const uint8_t *b = rd_bytes(r, n);
    if (!b)
        return;
    if (n < 40 || le32(b) != 40) {
        rd_fail(r, "DIB header");
        return;
    }
    BdfDib *dib = &pg->dib;
    dib->width = (int32_t)le32(b + 4);
    dib->height = (int32_t)le32(b + 8);
    uint16_t planes = le16(b + 12);
    dib->bpp = le16(b + 14);
    dib->compression = le32(b + 16);
    uint32_t size_image = le32(b + 20), clr_used = le32(b + 32);
    int64_t h = dib->height < 0 ? -(int64_t)dib->height : dib->height;
    int64_t image = size_image ? size_image : (((int64_t)dib->width * dib->bpp + 31) >> 3 & ~3) * h;
    uint32_t colours = clr_used ? clr_used : (dib->bpp <= 8 ? 1u << dib->bpp : 0);
    if (40 + (int64_t)colours * 4 + image != n) {
        rd_fail(r, "DIB size %u does not match its header", n);
        return;
    }
    dib->colours = b + 40;
    dib->ncolours = colours;
    dib->bits = b + 40 + colours * 4;
    dib->bits_len = (uint32_t)image;
    pg->has_dib = 1;
    d_open(d, "dib", 0);
    d_i32(d, "width", 0, dib->width);
    d_i32(d, "height", 0, dib->height);
    d_u32(d, "planes", 0, planes);
    d_u32(d, "bpp", 0, dib->bpp);
    d_u32(d, "compression", 0, dib->compression);
    d_u32(d, "size_image", 0, size_image);
    d_i32(d, "xppm", 0, (int32_t)le32(b + 24));
    d_i32(d, "yppm", 0, (int32_t)le32(b + 28));
    d_u32(d, "clr_used", 0, clr_used);
    d_u32(d, "clr_important", 0, le32(b + 36));
    d_bytes(d, "colours", 0, dib->colours, colours * 4);
    d_bytes(d, "bits", 0, dib->bits, dib->bits_len);
    d_close(d);
}

static void dump_cstring(Reader *r, Dump *d, const char *key, long idx)
{
    uint32_t n;
    const uint8_t *s = rd_cstring(r, &n);
    if (rd_ok(r))
        d_bytes(d, key, idx, s, n);
}

/* Component wrapper: event and method tables [code 0x42b620]. */
static void read_descriptor(Reader *r, Dump *d, uint8_t clsid_out[16], BdfComponent *c)
{
    char *name = c->name;
    size_t namelen = sizeof c->name;
    d_u32(d, "descriptor_version", 0, rd_u32(r));
    uint32_t n_events = rd_u32(r);
    uint32_t len;
    const uint8_t *s = rd_cstring(r, &len);
    if (!rd_ok(r))
        return;
    d_bytes(d, "name", 0, s, len);
    snprintf(name, namelen, "%.*s", (int)len, (const char *)s);
    uint32_t n_methods = rd_u32(r);
    const uint8_t *g = rd_bytes(r, 16);
    if (!g)
        return;
    memcpy(clsid_out, g, 16);
    d_guid(d, "descriptor_clsid", 0, g);
    if (n_events > 256) {
        rd_fail(r, "implausible event count %u", n_events);
        return;
    }
    if (!(c->events = calloc(n_events + 1, sizeof *c->events))) {
        rd_fail(r, "out of memory");
        return;
    }
    d_open(d, "events", 0);
    for (uint32_t i = 0; i < n_events && rd_ok(r); i++) {
        d_open(d, NULL, i);
        uint32_t e0 = rd_u32(r);
        d_u32(d, "e0", 0, e0);
        uint32_t n = rd_u32(r);
        const uint8_t *t = rd_bytes(r, (size_t)n + 1);
        if (t)
            d_bytes(d, "arg_types", 0, t, (size_t)n + 1);
        dump_cstring(r, d, "ret", 0);
        uint32_t nl;
        const uint8_t *nm = rd_cstring(r, &nl);
        if (rd_ok(r)) {
            d_bytes(d, "name", 0, nm, nl);
            BdfEvent *ev = &c->events[c->nevents++];
            ev->name = nm;
            ev->name_len = nl;
            ev->e0 = e0;
            ev->arg_types = t;
            ev->nargs = n;
        }
        dump_cstring(r, d, "signature", 0);
        d_u32(d, "e18", 0, rd_u16(r));
        d_close(d);
    }
    d_close(d);
    if (n_methods > 256) {
        rd_fail(r, "implausible method count %u", n_methods);
        return;
    }
    if (!(c->methods = calloc(n_methods + 1, sizeof *c->methods))) {
        rd_fail(r, "out of memory");
        return;
    }
    d_open(d, "methods", 0);
    for (uint32_t i = 0; i < n_methods && rd_ok(r); i++) {
        d_open(d, NULL, i);
        uint32_t n = rd_u32(r);
        const uint8_t *t = rd_bytes(r, (size_t)n + 1);
        if (t)
            d_bytes(d, "arg_types", 0, t, (size_t)n + 1);
        d_u32(d, "m8", 0, rd_u32(r));
        uint32_t nl;
        const uint8_t *nm = rd_cstring(r, &nl);
        if (rd_ok(r)) {
            d_bytes(d, "name", 0, nm, nl);
            BdfMethod *m = &c->methods[c->nmethods++];
            m->name = nm;
            m->name_len = nl;
            m->arg_types = t;
            m->nargs = n;
        }
        d_u32(d, "m10", 0, rd_u16(r));
        d_close(d);
    }
    d_close(d);
}

/* Component list: object at doc+0xa4 [code 0x4257b0]. */
void bdf_read_components(Reader *r, BdfPage *pg, Dump *d)
{
    d_u32(d, "components_version", 0, rd_u32(r));
    uint32_t count = rd_u32(r);
    if (!rd_ok(r))
        return;
    if (count > 64) {
        rd_fail(r, "implausible component count %u", count);
        return;
    }
    pg->components = calloc(count ? count : 1, sizeof *pg->components);
    if (!pg->components) {
        rd_fail(r, "out of memory");
        return;
    }
    d_open(d, "components", 0);
    for (uint32_t i = 0; i < count && rd_ok(r); i++) {
        const uint8_t *g = rd_bytes(r, 16);
        if (!g)
            break;
        d_open(d, NULL, i);
        d_guid(d, "clsid", 0, g);
        BdfComponent *c = &pg->components[pg->ncomponents++];
        uint8_t dclsid[16];
        read_descriptor(r, d, dclsid, c);
        if (!rd_ok(r))
            break;
        if (memcmp(dclsid, g, 16) != 0) {
            rd_fail(r, "descriptor CLSID differs from component CLSID");
            break;
        }
        const char *cls = NULL;
        size_t tv0 = pg->ntvideos;
        /* d_text for "class" must precede "data"; the reader returns the class name first. */
        if (bdf_read_component(r, g, pg, d, &cls) != 0)
            break;
        snprintf(c->cls, sizeof c->cls, "%s", cls);
        for (size_t k = tv0; k < pg->ntvideos; k++) {
            pg->tvideos[k].comp = i;
            pg->tvideos[k].index = (uint32_t)(k - tv0);
        }
        d_close(d);
    }
    d_close(d);
}

/* Script source: object at doc+0x9c [code 0x422e50]. */
static void read_script(Reader *r, BdfPage *pg, Dump *d)
{
    d_u32(d, "script_version", 0, rd_u32(r));
    pg->script = rd_cstring(r, &pg->script_len);
    if (rd_ok(r))
        d_bytes(d, "script", 0, pg->script, pg->script_len);
}

/* Script/variable store: object at doc+0xb4 [code 0x41aa10]. */
static void read_store(Reader *r, Dump *d)
{
    d_open(d, "store", 0);
    uint32_t version = rd_u32(r);
    d_u32(d, "version", 0, version);
    uint32_t n = rd_u32(r);
    d_u32(d, "s38", 0, rd_u32(r));
    d_u32(d, "s3c", 0, rd_u32(r));
    d_u32(d, "s30", 0, rd_u32(r));
    d_u32(d, "s34", 0, rd_u32(r));
    d_open(d, "entries", 0);
    for (uint32_t i = 0; i < n && rd_ok(r); i++) {
        d_open(d, NULL, i);
        d_u32(d, "dup", 0, rd_u32(r));
        d_u32(d, "e0", 0, rd_u32(r));
        uint32_t k = rd_u32(r);
        d_u32(d, "e0c", 0, rd_u32(r));
        d_u32(d, "e10", 0, rd_u32(r));
        if (rd_ok(r) && k > (r->len - r->pos) / 8)
            rd_fail(r, "store pair count %u too large", k);
        d_open(d, "pairs", 0);
        for (uint32_t j = 0; j < k && rd_ok(r); j++) {
            uint32_t a = rd_u32(r), b = rd_u32(r);
            char buf[32];
            snprintf(buf, sizeof buf, "%u %u", a, b);
            d_text(d, NULL, j, buf);
        }
        d_close(d);
        d_close(d);
    }
    d_close(d);
    uint32_t m = rd_u32(r);
    if (rd_ok(r) && m > (r->len - r->pos) / 8)
        rd_fail(r, "store table size %u too large", m);
    const uint8_t *a = rd_bytes(r, 4 * (size_t)m);
    if (a)
        d_bytes(d, "table_a", 0, a, 4 * (size_t)m);
    const uint8_t *b = rd_bytes(r, 4 * (size_t)m);
    if (b)
        d_bytes(d, "table_b", 0, b, 4 * (size_t)m);
    if (version > 1) {
        d_u32(d, "s44", 0, rd_u32(r));
        d_u32(d, "s48", 0, rd_u32(r));
        d_u32(d, "s4c", 0, rd_u32(r));
        d_u32(d, "s50", 0, rd_u32(r));
    }
    if (version > 2)
        d_u32(d, "s54", 0, rd_u32(r));
    if (version > 3)
        d_u32(d, "s58", 0, rd_u32(r));
    d_close(d);
}

int bdf_parse(const uint8_t *data, size_t len, BdfPage *pg, Dump *d, char *err, size_t errlen)
{
    memset(pg, 0, sizeof *pg);
    Reader r;
    rd_init(&r, data, len);
    read_header(&r, pg, d);
    if (rd_ok(&r))
        bdf_read_components(&r, pg, d);
    if (rd_ok(&r))
        read_script(&r, pg, d);
    if (rd_ok(&r))
        read_store(&r, d);
    if (rd_ok(&r)) {
        /* COleDocument::Serialize (MFC) tail: one u32 0 on every page [data]. */
        uint32_t tail = rd_u32(&r);
        d_u32(d, "ole_tail", 0, tail);
        rd_expect_u32(&r, 0, tail, "COleDocument tail");
    }
    if (rd_ok(&r) && r.pos != len)
        rd_fail(&r, "%zu trailing bytes at 0x%zx", len - r.pos, r.pos);
    if (!rd_ok(&r)) {
        snprintf(err, errlen, "%s", r.err);
        bdf_free(pg);
        return -1;
    }
    return 0;
}

void bdf_free(BdfPage *pg)
{
    for (size_t i = 0; pg->components && i < pg->ncomponents; i++) {
        free(pg->components[i].events);
        free(pg->components[i].methods);
    }
    free(pg->components);
    free(pg->bitmaps);
    free(pg->sprite_images);
    free(pg->tvideos);
    free(pg->movies);
    free(pg->hotspots);
    free(pg->sounds);
    free(pg->sprites);
    for (size_t i = 0; pg->edits && i < pg->nedits; i++) {
        free(pg->edits[i].boxes);
        for (int j = 0; j < BDF_FONT_SLOTS; j++)
            free(pg->edits[i].fonts[j]);
    }
    free(pg->edits);
    pg->edits = NULL;
    pg->nedits = 0;
    for (size_t i = 0; pg->texts && i < pg->ntexts; i++) {
        free(pg->texts[i].items);
        for (int j = 0; j < BDF_FONT_SLOTS; j++)
            free(pg->texts[i].fonts[j]);
    }
    free(pg->texts);
    pg->texts = NULL;
    pg->ntexts = 0;
    free(pg->multis);
    pg->multis = NULL;
    pg->nmultis = 0;
    free(pg->regions);
    pg->regions = NULL;
    pg->nregions = 0;
    for (size_t i = 0; pg->panoramas && i < pg->npanoramas; i++)
        free(pg->panoramas[i].sprites);
    free(pg->panoramas);
    pg->panoramas = NULL;
    pg->npanoramas = 0;
    free(pg->synchros);
    pg->synchros = NULL;
    pg->nsynchros = 0;
    free(pg->worlds);
    pg->worlds = NULL;
    pg->nworlds = 0;
    pg->sprites = NULL;
    pg->nsprites = 0;
    pg->components = NULL;
    pg->bitmaps = NULL;
    pg->sprite_images = NULL;
    pg->tvideos = NULL;
    pg->ncomponents = pg->nbitmaps = pg->nsprite_images = pg->ntvideos = 0;
}

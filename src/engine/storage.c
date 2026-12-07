/* SPDX-License-Identifier: GPL-3.0-or-later
 * CVarStorage: the user data file (docs/components.md §CVarStorage). WSMatem.exe backend
 * 0x42bf90 OpenStorage, 0x42c0d0 CloseStorage, 0x42c140 EmptyStorage, 0x42c160 OpenSection,
 * 0x42c410 CloseSection, 0x42c2c0 DeleteSection, 0x42c430 SaveVar, 0x42c9f0 LoadVar.
 *
 * The file is read whole; sections are "[SectionOpen]<name>" … "[SectionClose]"; a record is
 * u32 name length, name, u32 size of the rest, u32 type, u32 count (0 = scalar), data. */
#include "engine/storage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char OPEN[] = "[SectionOpen]", CLOSE[] = "[SectionClose]";
#define OPEN_LEN 13
#define CLOSE_LEN 14

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24); }

static int at(const Store *s, size_t p, const char *m, size_t n) { return p + n <= s->len && memcmp(s->buf + p, m, n) == 0; }

/* Replaces [p, p+del) with `n` bytes from src (src may be NULL: zeros). */
static int splice(Store *s, size_t p, size_t del, const uint8_t *src, size_t n)
{
    size_t len = s->len - del + n;
    if (len > s->cap) {
        size_t c = s->cap ? s->cap : 1024;
        while (c < len)
            c *= 2;
        uint8_t *q = realloc(s->buf, c);
        if (!q)
            return -1;
        s->buf = q;
        s->cap = c;
    }
    memmove(s->buf + p + n, s->buf + p + del, s->len - p - del);
    if (src)
        memcpy(s->buf + p, src, n);
    else
        memset(s->buf + p, 0, n);
    s->len = len;
    return 0;
}

void store_close(Store *s) /* [0x42c0d0]: written back whole */
{
    if (s->open && s->path[0]) {
        FILE *f = fopen(s->path, "wb");
        if (f) {
            fwrite(s->buf, 1, s->len, f);
            fclose(f);
        }
    }
    free(s->buf);
    s->buf = NULL;
    s->len = s->cap = s->cursor = 0;
    s->open = 0;
}

void store_discard(Store *s)
{
    free(s->buf);
    s->buf = NULL;
    s->len = s->cap = s->cursor = 0;
    s->open = 0;
}

int store_open(Store *s, const char *dir, const char *name) /* [0x42bf90] */
{
    store_close(s);
    s->path[0] = 0;
    if (dir)
        snprintf(s->path, sizeof s->path, "%s%s", dir, name);
    s->open = 1;
    if (s->path[0]) {
        FILE *f = fopen(s->path, "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (n > 0 && splice(s, 0, 0, NULL, (size_t)n) == 0 && fread(s->buf, 1, (size_t)n, f) != (size_t)n) {
                fclose(f);
                return 0;
            }
            fclose(f);
        }
    }
    s->cursor = 0;
    return 1;
}

void store_empty(Store *s) /* [0x42c140] */
{
    if (s->open)
        s->len = s->cursor = 0;
}

/* OpenSection [0x42c160]: compares strlen(name) bytes after the marker (a prefix match); appends
 * an empty section when none matches; the cursor ends after the name. */
void store_section(Store *s, const char *name)
{
    size_t n = strlen(name);
    if (!s->open || !n)
        return;
    for (size_t p = 0; p < s->len; p++)
        if (at(s, p, OPEN, OPEN_LEN) && at(s, p + OPEN_LEN, name, n)) {
            s->cursor = p + OPEN_LEN + n;
            return;
        }
    size_t p = s->len;
    if (splice(s, p, 0, (const uint8_t *)OPEN, OPEN_LEN) || splice(s, p + OPEN_LEN, 0, (const uint8_t *)name, n) ||
        splice(s, p + OPEN_LEN + n, 0, (const uint8_t *)CLOSE, CLOSE_LEN))
        return;
    s->cursor = p + OPEN_LEN + n;
}

void store_close_section(Store *s) /* [0x42c410] */
{
    if (s->open)
        s->cursor = 0;
}

void store_delete_section(Store *s, const char *name) /* [0x42c2c0] */
{
    size_t n = strlen(name);
    if (!s->open)
        return;
    for (size_t p = 0; p < s->len; p++) {
        if (!at(s, p, OPEN, OPEN_LEN) || !at(s, p + OPEN_LEN, name, n))
            continue;
        size_t q = p + OPEN_LEN;
        while (q < s->len && !at(s, q, CLOSE, CLOSE_LEN))
            q++;
        q = q + CLOSE_LEN <= s->len ? q + CLOSE_LEN : s->len;
        splice(s, p, q - p, NULL, 0);
        break;
    }
    s->cursor = 0;
}

static size_t data_size(const Var *v)
{
    size_t k = v->count ? (size_t)v->count : 1, n = 0;
    if (v->type >= T_CHAR && v->type <= T_BYTE)
        return 4 * k;
    if (v->type == T_CRECT)
        return 16 * k;
    if (v->type == T_CSTRING)
        for (size_t i = 0; i < k; i++)
            n += 4 + strlen(v->strs[i]);
    return n;
}

static void put_data(uint8_t *p, const Var *v)
{
    size_t k = v->count ? (size_t)v->count : 1;
    for (size_t i = 0; i < k; i++) {
        if (v->type >= T_CHAR && v->type <= T_BYTE) {
            wr32(p, v->count ? v->nums[i] : v->bits);
            p += 4;
        } else if (v->type == T_CRECT) {
            for (int j = 0; j < 4; j++, p += 4)
                wr32(p, (uint32_t)v->rects[i][j]);
        } else if (v->type == T_CSTRING) {
            size_t n = strlen(v->strs[i]);
            wr32(p, (uint32_t)n);
            memcpy(p + 4, v->strs[i], n);
            p += 4 + n;
        }
    }
}

/* Records from the cursor to the next marker: returns the offset of the matching record. */
static int find(const Store *s, const Var *v, size_t *rec)
{
    size_t nl = strlen(v->name);
    for (size_t p = s->cursor; p + 4 <= s->len;) {
        if (at(s, p, OPEN, OPEN_LEN) || at(s, p, CLOSE, CLOSE_LEN))
            return 0;
        uint32_t l = rd32(s->buf + p);
        if (p + 4 + l + 12 > s->len)
            return 0;
        const uint8_t *r = s->buf + p + 4 + l;
        if (l == nl && memcmp(s->buf + p + 4, v->name, nl) == 0 && rd32(r + 4) == (uint32_t)v->type &&
            rd32(r + 8) == (uint32_t)v->count) {
            *rec = p;
            return 1;
        }
        p += 4 + l + rd32(r);
    }
    return 0;
}

int store_save(Store *s, const Var *v) /* [0x42c430] */
{
    if (!s->open)
        return 0;
    size_t nl = strlen(v->name), ds = data_size(v), total = 4 + nl + 12 + ds;
    uint8_t *r = malloc(total);
    if (!r)
        return 0;
    wr32(r, (uint32_t)nl);
    memcpy(r + 4, v->name, nl);
    wr32(r + 4 + nl, (uint32_t)(12 + ds));
    wr32(r + 8 + nl, (uint32_t)v->type);
    wr32(r + 12 + nl, (uint32_t)v->count);
    put_data(r + 16 + nl, v);
    size_t p;
    if (find(s, v, &p)) {
        size_t old = 4 + nl + rd32(s->buf + p + 4 + nl);
        splice(s, p, old, r, total);
        /* A record of another size: the original adds (new - name - rest + 4) to the length where
         * the difference is (new - name - rest - 4) [0x42c5f0], so the file grows by 8 bytes past
         * what it copied: uninitialised heap at the end (zeros under Wine; the port writes zeros). */
        if (old != total)
            splice(s, s->len, 0, NULL, 8);
    } else {
        splice(s, s->cursor, 0, r, total);
    }
    free(r);
    return 1;
}

int store_load(Store *s, Var *v) /* [0x42c9f0]: a missing record clears the variable */
{
    if (!s->open)
        return 0;
    size_t k = v->count ? (size_t)v->count : 1, p;
    int found = find(s, v, &p);
    const uint8_t *d = found ? s->buf + p + 4 + strlen(v->name) + 12 : NULL;
    const uint8_t *end = found ? s->buf + s->len : NULL;
    for (size_t i = 0; i < k; i++) {
        if (v->type >= T_CHAR && v->type <= T_BYTE) {
            uint32_t x = d && d + 4 <= end ? rd32(d) : 0;
            if (v->count)
                v->nums[i] = x;
            else
                v->bits = x;
            if (d)
                d += 4;
        } else if (v->type == T_CRECT) {
            for (int j = 0; j < 4; j++) {
                v->rects[i][j] = d && d + 4 <= end ? (int32_t)rd32(d) : 0;
                if (d)
                    d += 4;
            }
        } else if (v->type == T_CSTRING) {
            size_t n = d && d + 4 <= end ? rd32(d) : 0;
            if (d && d + 4 + n > end)
                n = 0;
            char *str = malloc(n + 1);
            if (str) {
                if (n)
                    memcpy(str, d + 4, n);
                str[n] = 0;
                free(v->strs[i]);
                v->strs[i] = str;
            }
            if (d)
                d += 4 + n;
        }
    }
    return 1;
}

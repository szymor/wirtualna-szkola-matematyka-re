/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "util/bytes.h"

#include <stdarg.h>
#include <stdio.h>

void rd_init(Reader *rd, const uint8_t *data, size_t len)
{
    rd->data = data;
    rd->len = len;
    rd->pos = 0;
    rd->err[0] = 0;
}

int rd_ok(const Reader *rd) { return rd->err[0] == 0; }

void rd_fail(Reader *rd, const char *fmt, ...)
{
    if (rd->err[0])
        return; /* keep the first error */
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(rd->err, sizeof rd->err, fmt, ap);
    va_end(ap);
    if (!rd->err[0])
        rd->err[0] = '?';
}

uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

const uint8_t *rd_bytes(Reader *rd, size_t n)
{
    if (rd->err[0])
        return NULL;
    if (n > rd->len - rd->pos) {
        rd_fail(rd, "read of %zu bytes at 0x%zx past end (0x%zx)", n, rd->pos, rd->len);
        return NULL;
    }
    const uint8_t *p = rd->data + rd->pos;
    rd->pos += n;
    return p;
}

uint8_t rd_u8(Reader *rd)
{
    const uint8_t *p = rd_bytes(rd, 1);
    return p ? p[0] : 0;
}

uint16_t rd_u16(Reader *rd)
{
    const uint8_t *p = rd_bytes(rd, 2);
    return p ? le16(p) : 0;
}

uint32_t rd_u32(Reader *rd)
{
    const uint8_t *p = rd_bytes(rd, 4);
    return p ? le32(p) : 0;
}

int32_t rd_i32(Reader *rd) { return (int32_t)rd_u32(rd); }

const uint8_t *rd_cstring(Reader *rd, uint32_t *len)
{
    uint32_t n = rd_u8(rd);
    if (n == 0xFF) {
        n = rd_u16(rd);
        if (n == 0xFFFF)
            n = rd_u32(rd);
    }
    *len = rd_ok(rd) ? n : 0;
    return rd_bytes(rd, *len);
}

void rd_expect_u32(Reader *rd, uint32_t want, uint32_t got, const char *what)
{
    if (rd_ok(rd) && want != got)
        rd_fail(rd, "%s: expected %u, got %u (before 0x%zx)", what, want, got, rd->pos);
}

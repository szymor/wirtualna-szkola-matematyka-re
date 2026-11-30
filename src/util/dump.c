/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "util/dump.h"

uint32_t crc32_iso(const uint8_t *p, size_t n)
{
    static uint32_t table[256];
    if (!table[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++)
                c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++)
        c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static void head(Dump *d, const char *key, long idx)
{
    for (int i = 0; i < d->depth; i++)
        fputs("  ", d->f);
    if (key)
        fprintf(d->f, "%s:", key);
    else
        fprintf(d->f, "[%ld]", idx);
}

void d_open(Dump *d, const char *key, long idx)
{
    if (!d)
        return;
    head(d, key, idx);
    fputc('\n', d->f);
    d->depth++;
}

void d_close(Dump *d)
{
    if (d)
        d->depth--;
}

void d_text(Dump *d, const char *key, long idx, const char *raw)
{
    if (!d)
        return;
    head(d, key, idx);
    fprintf(d->f, " %s\n", raw);
}

void d_u32(Dump *d, const char *key, long idx, uint32_t v)
{
    char b[16];
    snprintf(b, sizeof b, "%u", v);
    d_text(d, key, idx, b);
}

void d_i32(Dump *d, const char *key, long idx, int32_t v)
{
    char b[16];
    snprintf(b, sizeof b, "%d", v);
    d_text(d, key, idx, b);
}

void d_none(Dump *d, const char *key, long idx) { d_text(d, key, idx, "none"); }

void d_bytes(Dump *d, const char *key, long idx, const uint8_t *p, size_t n)
{
    if (!d)
        return;
    head(d, key, idx);
    if (n > 64) {
        fprintf(d->f, " <%zu crc32:%08x>\n", n, crc32_iso(p, n));
        return;
    }
    int printable = 1;
    for (size_t i = 0; i < n; i++)
        if (p[i] < 0x20 || p[i] >= 0x7f || p[i] == '"' || p[i] == '\\')
            printable = 0;
    fputc(' ', d->f);
    if (printable) {
        fputc('"', d->f);
        fwrite(p, 1, n, d->f);
        fputc('"', d->f);
    } else {
        for (size_t i = 0; i < n; i++)
            fprintf(d->f, "%02x", p[i]);
    }
    fputc('\n', d->f);
}

void d_guid(Dump *d, const char *key, long idx, const uint8_t g[16])
{
    char b[40];
    snprintf(b, sizeof b, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13],
             g[14], g[15]);
    d_text(d, key, idx, b);
}

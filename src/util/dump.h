/* Canonical text dump shared by all format readers; byte-identical to tools/bdf.py `dump`.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 *   key: value     nested values as "key:" followed by children indented two more spaces
 *   [i] value      list items; "[i]" alone opens a nested item
 *   bytes <= 64: "text" if printable ASCII without '"' and '\', otherwise lowercase hex ("" if empty)
 *   bytes > 64:  <len crc32:xxxxxxxx>
 * A NULL Dump disables output, so readers can call these unconditionally. */
#ifndef WSM_UTIL_DUMP_H
#define WSM_UTIL_DUMP_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    FILE *f;
    int depth;
} Dump;

uint32_t crc32_iso(const uint8_t *p, size_t n);

/* key == NULL means "list item": pass the index in idx. */
void d_open(Dump *d, const char *key, long idx);   /* "key:" / "[i]" then depth++ */
void d_close(Dump *d);
void d_u32(Dump *d, const char *key, long idx, uint32_t v);
void d_i32(Dump *d, const char *key, long idx, int32_t v);
void d_bytes(Dump *d, const char *key, long idx, const uint8_t *p, size_t n);
void d_guid(Dump *d, const char *key, long idx, const uint8_t g[16]);
void d_none(Dump *d, const char *key, long idx);
void d_text(Dump *d, const char *key, long idx, const char *raw); /* preformatted value */

#endif
